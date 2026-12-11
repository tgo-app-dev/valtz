// valtz-depth-map: an inverse depth drawn grey, as a depth ControlNet
// was trained to read it (valtz-vpipe/exchange.h).
//
// WHY HERE. vpipe's depth-estimate writes depth and inverse depth as
// floats, and a picture of them only through a colour map (Turbo): the
// ControlNets -- MiniMax H3's Fun ControlNet among them -- were trained
// on GREY maps, near light and far dark, as MiDaS and Depth Anything
// draw them. One small pass on the CPU: a frame's worth of floats.
//
// THE SCALE. A frame's inverse depths run from its far end (its 0.5th
// percentile) black to its near end (its 99.5th) white -- as MiDaS and
// Depth Anything draw a map, what the ControlNets were trained on; a
// speck of noise sets neither. A clip's ends are SMOOTHED from frame to
// frame (`smooth`: the share of each new frame's), so it does not flicker
// as things come and go. One scale for a whole clip -- its first frame's
// -- went white wherever the camera came closer than it began.

#include "stages.h"

#include "valtz-vpipe/exchange.h"

#include "apple-silicon/tensor-beat.h"
#include "common/flex-data.h"
#include "common/job.h"
#include "common/vpipe-format.h"
#include "pipeline/runtime-context.h"
#include "pipeline/typed-stage.h"
#include "plugin/plugin-context.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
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
  {.name = "inverse_depth", .doc = "f32 [1, H, W]: 1 / depth, 0 at infinity",
   .type = &typeid(vpipe::TensorBeatPayload)},
};
const PortSpec kOports[] = {
  {.name = "frames", .doc = "u8 [3, H, W]: near white, far black",
   .type = &typeid(vpipe::TensorBeatPayload)},
};

const ConfigKey kAttrs[] = {
  {.key = ex::kDepthMapSmooth, .type = ConfigType::Real,
   .doc = "each frame's share of a clip's far and near ends (1: its own)",
   .def_real = 0.25},
};

const StageSpec kSpec = {
  .type_name = ex::kDepthMapType,
  .doc = "An inverse depth (f32 [1, H, W]) drawn as a grey depth map, "
         "u8 [3, H, W], near white and far black, from a frame's far end "
         "to its near end (smoothed along a clip): what depth ControlNets "
         "read.",
  .display_name = "Valtz Depth Map",
  .category = vpipe::StageCategory::Control,
  .iports = kIports,
  .oports = kOports,
  .attrs = kAttrs,
};

// The far and near ends of `n` inverse depths: their 0.5th and 99.5th
// percentiles among the finite ones (a sample of at most 64k).
std::pair<float, float>
ends(const float* v, std::size_t n)
{
  std::vector<float> s;
  const std::size_t step = std::max<std::size_t>(1, n / 65536);
  s.reserve(n / step + 1);
  for (std::size_t i = 0; i < n; i += step) {
    if (std::isfinite(v[i]) && v[i] >= 0) {
      s.push_back(v[i]);
    }
  }
  if (s.empty()) {
    return {0.0F, 1.0F};
  }
  const auto at = [&](double q) {
    const auto k = static_cast<std::ptrdiff_t>(
        static_cast<double>(s.size() - 1) * q);
    std::nth_element(s.begin(), s.begin() + k, s.end());
    return s[static_cast<std::size_t>(k)];
  };
  const float lo = at(0.005);
  const float hi = at(0.995);
  return {lo, hi};
}

class DepthMapStage final : public vpipe::TypedStage<DepthMapStage> {
public:
  static constexpr const char* kTypeName = ex::kDepthMapType;

  DepthMapStage(const vpipe::SessionContextIntf* s, std::string id,
                std::vector<vpipe::InEdge> iports, FlexData config)
    : vpipe::TypedStage<DepthMapStage>(s, std::move(id), std::move(iports),
                                       std::move(config))
  {
    allocate_oports(1);
    _smooth = std::clamp(attr_real(ex::kDepthMapSmooth), 0.01, 1.0);
  }

  const StageSpec& spec() const noexcept override { return kSpec; }

  void reset_run_state() override { _seen = false; }

  vpipe::Job
  process(vpipe::RuntimeContext& ctx) override
  {
    auto beat = ctx.stop_requested() ? nullptr : co_await ctx.read(0);
    if (!beat) {
      ctx.signal_done();
      co_return;
    }
    const auto* in = dynamic_cast<const vpipe::TensorBeatPayload*>(
        beat.get());
    const std::size_t rank = in ? in->shape.size() : 0;
    if (!in || in->dtype != TensorBeat::DType::F32 || rank < 2 ||
        !in->is_contiguous() ||
        (rank == 3 && in->shape[0] != 1) || rank > 3) {
      if (!_warned) {
        _warned = true;
        session()->warn(vpipe::fmt(
            "{}('{}'): a beat that is not f32 [1, H, W] -- passed over",
            kTypeName, this->id()));
      }
      co_return;
    }
    const std::int64_t h = in->shape[rank - 2];
    const std::int64_t w = in->shape[rank - 1];
    const auto n = static_cast<std::size_t>(h * w);
    const float* v = in->as_f32();
    const auto [lo, hi] = ends(v, n);
    if (!_seen) {
      _lo = lo;
      _hi = hi;
      _seen = true;
    } else {
      const auto a = static_cast<float>(_smooth);
      _lo += a * (lo - _lo);
      _hi += a * (hi - _hi);
    }
    auto out = std::make_unique<vpipe::TensorBeatPayload>();
    out->dtype = TensorBeat::DType::U8;
    out->shape = {3, h, w};
    out->resize_contiguous(3 * n);
    out->sideband = in->sideband;
    std::uint8_t* g = out->as_u8();
    const float k = 255.0F / std::max(_hi - _lo, 1e-6F);
    for (std::size_t i = 0; i < n; ++i) {
      const float x = std::isfinite(v[i]) ? (v[i] - _lo) * k : 0.0F;
      g[i] = static_cast<std::uint8_t>(std::clamp(x + 0.5F, 0.0F, 255.0F));
    }
    std::copy_n(g, n, g + n);
    std::copy_n(g, n, g + 2 * n);
    co_await ctx.write(0, std::move(out));
  }

private:
  double _smooth = 0.25;
  bool   _seen = false;
  float  _lo = 0;
  float  _hi = 1;
  bool   _warned = false;
};

}

void
register_depth_map(vpipe::VpipePluginContext* ctx)
{
  ctx->register_stage<DepthMapStage>(&kSpec);
}

}
