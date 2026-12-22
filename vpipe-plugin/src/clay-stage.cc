// valtz-clay: a picture or a clip's frames drawn as a 2-D CLAY MODEL --
// grey matte clay under one light, the shapes alone (valtz-vpipe/
// exchange.h; the arithmetic in clay.h). People from Sapiens 2's
// normals (normal-estimate), where Vision finds a person; the rest from
// a depth model's depth; either alone, or both.
//
// IN STEP. A frame's picture, its normals and its depth are one beat each
// on their ports, read together: nothing is held, so the reader's frames
// fan out to the models and here alike (a depth model buffering frames
// ahead would wait on this one: its graph reads depth a frame at a time).

#include "stages.h"

#include "clay-mask.h"
#include "clay.h"

#include "valtz-vpipe/exchange.h"

#include "apple-silicon/tensor-beat.h"
#include "common/flex-data.h"
#include "common/job.h"
#include "common/vpipe-format.h"
#include "pipeline/runtime-context.h"
#include "pipeline/typed-stage.h"
#include "plugin/plugin-context.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace valtz::plugin {

namespace {

namespace ex = valtz::exchange;
using vpipe::ConfigKey;
using vpipe::ConfigType;
using vpipe::FlexData;
using vpipe::PortSpec;
using vpipe::StageSpec;
using vpipe::TensorBeat;

const PortSpec kIports[] = {
  {.name = "frames", .doc = "u8 [3, H, W]: the picture, planar RGB",
   .type = &typeid(vpipe::TensorBeatPayload)},
  {.name = "normals",
   .doc = "OPTIONAL: f32 [3, h, w] (normal-estimate's): x right, y up, z "
          "toward the camera -- people's clay, where Vision finds them",
   .type = &typeid(vpipe::TensorBeatPayload)},
  {.name = "depth",
   .doc = "OPTIONAL: f32 [1, h, w] depth (depth-estimate's port 0, its "
          "sideband's focal_length_px): the rest's clay",
   .type = &typeid(vpipe::TensorBeatPayload)},
};
const PortSpec kOports[] = {
  {.name = "frames", .doc = "u8 [3, H, W]: the clay model, grey",
   .type = &typeid(vpipe::TensorBeatPayload)},
};

const ConfigKey kAttrs[] = {
  {.key = ex::kClayLight, .type = ConfigType::String,
   .doc = "where the key light comes from: left (above it), right, top, "
          "front",
   .def_str = "left"},
  {.key = ex::kClayVideo, .type = ConfigType::Bool,
   .doc = "a clip's frames: Vision's person mask steadied across them",
   .def_bool = false},
};

const StageSpec kSpec = {
  .type_name = ex::kClayType,
  .doc = "A picture drawn as a 2-D clay model, u8 [3, H, W]: grey matte "
         "clay under one light from its surface normals -- people's from "
         "a normal model (where Vision finds a person), the rest's from a "
         "depth model's depth; black where neither says.",
  .display_name = "Valtz Clay",
  .category = vpipe::StageCategory::Control,
  .iports = kIports,
  .oports = kOports,
  .attrs = kAttrs,
};

// A beat as planar f32 [c, h, w], or nothing.
struct Planes {
  const float* v = nullptr;
  int c = 0, w = 0, h = 0;
  double focal = 0;
};

std::optional<Planes>
planes_of(const vpipe::BeatPayloadIntf* b, int channels)
{
  const auto* t = dynamic_cast<const vpipe::TensorBeatPayload*>(b);
  if (!t || t->dtype != TensorBeat::DType::F32 || !t->is_contiguous()) {
    return std::nullopt;
  }
  const std::size_t r = t->shape.size();
  if (r < 2 || r > 3 || (r == 3 && t->shape[0] != channels) ||
      (r == 2 && channels != 1)) {
    return std::nullopt;
  }
  Planes p;
  p.v = t->as_f32();
  p.c = channels;
  p.h = static_cast<int>(t->shape[r - 2]);
  p.w = static_cast<int>(t->shape[r - 1]);
  if (t->sideband.is_object()) {
    auto o = t->sideband.as_object();
    if (o.contains("focal_length_px")) {
      p.focal = o.at("focal_length_px").as_real(0.0);
    }
  }
  return p;
}

class ClayStage final : public vpipe::TypedStage<ClayStage> {
public:
  static constexpr const char* kTypeName = ex::kClayType;

  ClayStage(const vpipe::SessionContextIntf* s, std::string id,
            std::vector<vpipe::InEdge> iports, FlexData config)
    : vpipe::TypedStage<ClayStage>(s, std::move(id), std::move(iports),
                                   std::move(config))
  {
    allocate_oports(1);
    _light = clay_light(attr_str(ex::kClayLight));
    _video = attr_bool(ex::kClayVideo);
  }

  const StageSpec& spec() const noexcept override { return kSpec; }

  void
  reset_run_state() override
  {
    _mask.reset();
    _frames = 0;
    _people = 0;
    _ms = _mask_ms = _depth_ms = 0;
  }

  vpipe::Job
  process(vpipe::RuntimeContext& ctx) override
  {
    auto pic = ctx.stop_requested() ? nullptr : co_await ctx.read(0);
    std::unique_ptr<vpipe::BeatPayloadIntf> nb, db;
    if (pic && ctx.iport_connected(1)) { nb = co_await ctx.read(1); }
    if (pic && ctx.iport_connected(2)) { db = co_await ctx.read(2); }
    if (!pic) {
      session()->log_normal(vpipe::fmt(
          "{}: {} frames, people found in {}; {:.1f} ms a frame here "
          "(mask {:.1f}, depth's normals {:.1f})",
          kTypeName, _frames, _people,
          _frames ? _ms / _frames : 0.0,
          _frames ? _mask_ms / _frames : 0.0,
          _frames ? _depth_ms / _frames : 0.0));
      ctx.signal_done();
      co_return;
    }
    const auto* in = dynamic_cast<const vpipe::TensorBeatPayload*>(
        pic.get());
    if (!in || in->dtype != TensorBeat::DType::U8 || in->shape.size() != 3 ||
        in->shape[0] < 3 || !in->is_contiguous()) {
      warn_once("a picture that is not u8 [3, H, W]");
      co_return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const auto since = [](std::chrono::steady_clock::time_point t) {
      return std::chrono::duration<double, std::milli>(
                 std::chrono::steady_clock::now() - t)
          .count();
    };
    const int h = static_cast<int>(in->shape[1]);
    const int w = static_cast<int>(in->shape[2]);
    const std::size_t n = static_cast<std::size_t>(w) * h;
    const auto normals = nb ? planes_of(nb.get(), 3) : std::nullopt;
    const auto depth = db ? planes_of(db.get(), 1) : std::nullopt;
    if (nb && !normals) { warn_once("normals that are not f32 [3, H, W]"); }
    if (db && !depth) { warn_once("a depth that is not f32 [1, H, W]"); }

    // Where people are (Vision), where their normals are taken.
    std::vector<float> mask;
    if (normals) {
      if (!_mask) { _mask.emplace(_video); }
      mask = _mask->of(in->as_u8(), w, h);
      _mask_ms += since(t0);
    }
    // The scene's clay from its depth (black where none is).
    std::vector<std::uint8_t> clay(3 * n, 0);
    if (depth) {
      const auto z = resample_planes(
          {depth->v, static_cast<std::size_t>(depth->w) * depth->h}, 1,
          depth->w, depth->h, w, h);
      // The focal length scales as the depth was resized.
      const double f = depth->focal > 0 ? depth->focal * w / depth->w : 0;
      // VALTZ_CLAY_DUMP=<file>: the depth as resampled, raw f32 (to
      // study), its size in the log.
      if (const char* at = std::getenv("VALTZ_CLAY_DUMP")) {
        if (std::FILE* fp = std::fopen(at, "wb")) {
          std::fwrite(z.data(), sizeof(float), z.size(), fp);
          std::fclose(fp);
          session()->log_normal(vpipe::fmt("{}: depth {}x{} f {} -> {}",
                                           kTypeName, w, h, f, at));
        }
      }
      const auto td = std::chrono::steady_clock::now();
      clay = shade_clay(normals_from_depth(z, w, h, f, mask), w, h, _light);
      _depth_ms += since(td);
    }
    // People's from their normals, where Vision finds them.
    if (normals) {
      if (!mask.empty()) {
        const auto nv = resample_planes(
            {normals->v, 3 * static_cast<std::size_t>(normals->w) *
                             normals->h},
            3, normals->w, normals->h, w, h);
        const auto people = shade_clay(nv, w, h, _light);
        blend_clay(clay, people, mask);
        _people += std::any_of(mask.begin(), mask.end(),
                               [](float m) { return m > 0.5F; })
                       ? 1 : 0;
      }
    }
    ++_frames;
    _ms += since(t0);
    auto out = std::make_unique<vpipe::TensorBeatPayload>();
    out->dtype = TensorBeat::DType::U8;
    out->shape = {3, h, w};
    out->resize_contiguous(3 * n);
    out->sideband = in->sideband;
    std::copy(clay.begin(), clay.end(), out->as_u8());
    co_await ctx.write(0, std::move(out));
  }

private:
  void
  warn_once(const char* what)
  {
    if (_warned) { return; }
    _warned = true;
    session()->warn(vpipe::fmt("{}('{}'): {} -- passed over", kTypeName,
                               this->id(), what));
  }

  ClayLight _light{};
  bool _video = false;
  std::optional<PersonMask> _mask;
  int _frames = 0;
  int _people = 0;
  double _ms = 0, _mask_ms = 0, _depth_ms = 0;
  bool _warned = false;
};

}  // namespace

void
register_clay(vpipe::VpipePluginContext* ctx)
{
  ctx->register_stage<ClayStage>(&kSpec);
}

}  // namespace valtz::plugin
