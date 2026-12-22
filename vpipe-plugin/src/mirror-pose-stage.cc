// valtz-mirror-pose: a dancer and their reflection read as one
// (valtz-vpipe/exchange.h; the rules in mirror-pose.h).
//
// WHY A STAGE. pose-estimate reads the reflection as a second person;
// skeleton-to-video would draw both. Between them this keeps the one
// facing the camera most of the time, filled from the other. Its records
// are vpipe's pose records, FlexData, rewritten in place: a person's
// other keys -- a family's own -- go on untouched.
//
// WHY THE FRAMES PASS THROUGH IT. A frame is decided a window AHEAD (the
// whole clip where it can): its record waits. Where the skeleton is
// drawn over the picture, the picture comes from the same reader as the
// poses -- held back on the drawing's side alone, that reader would stop
// with the poses waiting behind it. So the pictures wait here too, as
// long as the poses, and the window is what memory takes (`window`
// frames); without them every record waits to the clip's end.

#include "stages.h"

#include "mirror-pose.h"
#include "mirror-record.h"

#include "valtz-vpipe/exchange.h"

#include "apple-silicon/tensor-beat.h"
#include "common/flex-data.h"
#include "common/job.h"
#include "common/vpipe-format.h"
#include "pipeline/runtime-context.h"
#include "pipeline/typed-stage.h"
#include "plugin/plugin-context.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <deque>
#include <memory>
#include <optional>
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

const PortSpec kIports[] = {
  {.name = "poses", .doc = "pose-estimate's record, one a picture",
   .type = &typeid(vpipe::FlexDataPayload)},
  {.name = "frames",
   .doc = "OPTIONAL: the pictures the poses were read from, passed on "
          "in step (wired where the skeleton is drawn over them)",
   .type = &typeid(vpipe::TensorBeatPayload)},
};
const PortSpec kOports[] = {
  {.name = "poses", .doc = "the records, a reflection's readout taken out",
   .type = &typeid(vpipe::FlexDataPayload)},
  {.name = "frames", .doc = "the pictures, in step with the records",
   .type = &typeid(vpipe::TensorBeatPayload)},
};

const ConfigKey kAttrs[] = {
  {.key = ex::kMirrorPoseWindow, .type = ConfigType::Int,
   .doc = "frames ahead a frame is decided with, while its picture is "
          "held (the frames port wired); unwired: the whole clip",
   .def_int = 90},
  {.key = ex::kMirrorPoseScore, .type = ConfigType::Real,
   .doc = "a keypoint at this score or more is read",
   .def_real = 0.3},
  {.key = ex::kMirrorPoseFit, .type = ConfigType::Real,
   .doc = "a map fits at this rms residual (of the figure's spread) or "
          "less",
   .def_real = 0.2},
};

const StageSpec kSpec = {
  .type_name = ex::kMirrorPoseType,
  .doc = "A dancer filmed with a mirror: of the two readouts of one body "
         "-- the dancer and the reflection -- the one facing the camera "
         "most of the time kept, its keypoints filled and steadied from "
         "the other's through the mirror's map; COCO-WholeBody or COCO "
         "records (RTMW, Sapiens' COCO checkpoints).",
  .display_name = "Valtz Mirror Pose",
  .category = vpipe::StageCategory::Control,
  .iports = kIports,
  .oports = kOports,
  .attrs = kAttrs,
};

class MirrorPoseStage final : public vpipe::TypedStage<MirrorPoseStage> {
public:
  static constexpr const char* kTypeName = ex::kMirrorPoseType;

  MirrorPoseStage(const vpipe::SessionContextIntf* s, std::string id,
                  std::vector<vpipe::InEdge> iports, FlexData config)
    : vpipe::TypedStage<MirrorPoseStage>(s, std::move(id),
                                         std::move(iports),
                                         std::move(config))
  {
    allocate_oports(2);
    _window = std::max<std::int64_t>(1, attr_int(ex::kMirrorPoseWindow));
    _opts.min_score = static_cast<float>(attr_real(ex::kMirrorPoseScore));
    _opts.good_fit = static_cast<float>(attr_real(ex::kMirrorPoseFit));
  }

  const StageSpec& spec() const noexcept override { return kSpec; }

  void
  reset_run_state() override
  {
    _mirror.reset();
    _records.clear();
    _frames.clear();
    _ended = false;
    _layout_warned = false;
  }

  vpipe::Job
  process(vpipe::RuntimeContext& ctx) override
  {
    const bool frames = ctx.iport_connected(1);
    if (!_ended) {
      auto beat = ctx.stop_requested() ? nullptr : co_await ctx.read(0);
      std::unique_ptr<vpipe::BeatPayloadIntf> pic;
      if (beat && frames) { pic = co_await ctx.read(1); }
      if (!beat) {
        _ended = true;
      } else {
        take(std::move(beat), std::move(pic));
      }
    }
    // A frame decided once `window` more are in (the frames held), else
    // at the clip's end; everything left at the end.
    const std::size_t hold = frames ? static_cast<std::size_t>(_window)
                                    : static_cast<std::size_t>(-1);
    while (!_records.empty() && (_ended || _records.size() > hold)) {
      co_await ctx.write(0, next());
      if (frames) {
        auto pic = std::move(_frames.front());
        _frames.pop_front();
        if (pic) { co_await ctx.write(1, std::move(pic)); }
      }
    }
    if (_ended) {
      said();
      ctx.signal_done();
    }
  }

private:
  void
  take(std::unique_ptr<vpipe::BeatPayloadIntf> beat,
       std::unique_ptr<vpipe::BeatPayloadIntf> pic)
  {
    auto* in = dynamic_cast<vpipe::FlexDataPayload*>(beat.get());
    FlexData rec = in ? std::move(in->data) : FlexData::make_object();
    std::string skeleton;
    std::size_t count = 0;
    MirrorFrame f = mirror_frame_of(rec, &skeleton, &count);
    if (!_mirror && rec.is_object()) {
      const auto twins = mirror_twins(skeleton, count);
      if (twins.empty()) {
        if (!_layout_warned) {
          _layout_warned = true;
          session()->warn(vpipe::fmt(
              "{}('{}'): a '{}' record of {} keypoints -- no mirror twins "
              "known (COCO-WholeBody, COCO): passed on as read",
              kTypeName, this->id(), skeleton, count));
        }
      } else {
        _mirror.emplace(twins, _opts);
      }
    }
    if (_dump) {
      // VALTZ_MIRROR_DUMP: each frame's readouts, a JSON line (to study).
      std::string line = "[";
      for (const auto& m : f.persons) {
        line += std::format("{}{{\"track\":{},\"kp\":[", line.size() > 1
                                                           ? "," : "",
                            m.track);
        for (std::size_t k = 0; k < m.keypoints.size(); ++k) {
          line += std::format("{}{:.2f}", k ? "," : "", m.keypoints[k]);
        }
        line += "]}";
      }
      std::fprintf(_dump, "%s]\n", line.c_str());
    }
    if (_mirror) { _mirror->push(std::move(f)); }
    _records.push_back(std::move(rec));
    _frames.push_back(std::move(pic));
  }

  // The oldest record, its persons as decided.
  std::unique_ptr<vpipe::BeatPayloadIntf>
  next()
  {
    FlexData rec = std::move(_records.front());
    _records.pop_front();
    if (_mirror) {
      MirrorFrame f = _mirror->pop();
      if (_dump_out) {
        std::string line = "[";
        for (const auto& m : f.persons) {
          line += std::format("{}{{\"track\":{},\"kp\":[",
                              line.size() > 1 ? "," : "", m.track);
          for (std::size_t k = 0; k < m.keypoints.size(); ++k) {
            line += std::format("{}{:.2f}", k ? "," : "", m.keypoints[k]);
          }
          line += "]}";
        }
        std::fprintf(_dump_out, "%s]\n", line.c_str());
      }
      if (_trace) {
        session()->log_normal(vpipe::fmt("{}: f{} {} persons -> {}: {}",
                                         kTypeName, _popped,
                                         f.persons.size(), f.note.empty()
                                             ? "unpaired" : "paired",
                                         f.note));
      }
      ++_popped;
      mirror_rewrite(rec, f);
    }
    return vpipe::make_payload<vpipe::FlexDataPayload>(std::move(rec));
  }

  void
  said()
  {
    if (!_mirror) { return; }
    const MirrorStats& s = _mirror->stats();
    session()->log_normal(vpipe::fmt(
        "{}: {} of {} frames paired (kept track {}, its reflection track "
        "{}), {} frames turned (its face left out), {} keypoints filled, "
        "{} spikes mended, {} frames made from the other",
        kTypeName, s.paired_frames, s.frames, s.front_track, s.back_track,
        s.frames_turned, s.keypoints_filled, s.keypoints_corrected,
        s.made_frames));
  }

  std::int64_t  _window = 90;
  MirrorOptions _opts;
  std::optional<MirrorPoses> _mirror;
  std::deque<FlexData> _records;
  std::deque<std::unique_ptr<vpipe::BeatPayloadIntf>> _frames;
  bool _ended = false;
  bool _layout_warned = false;
  // VALTZ_MIRROR_TRACE: each frame's decision in the log.
  bool _trace = std::getenv("VALTZ_MIRROR_TRACE") != nullptr;
  std::FILE* _dump = std::getenv("VALTZ_MIRROR_DUMP")
      ? std::fopen(std::getenv("VALTZ_MIRROR_DUMP"), "w") : nullptr;
  std::FILE* _dump_out = std::getenv("VALTZ_MIRROR_DUMP")
      ? std::fopen((std::string(std::getenv("VALTZ_MIRROR_DUMP")) +
                    ".out").c_str(), "w") : nullptr;
  int  _popped = 0;
};

}  // namespace

void
register_mirror_pose(vpipe::VpipePluginContext* ctx)
{
  ctx->register_stage<MirrorPoseStage>(&kSpec);
}

}  // namespace valtz::plugin
