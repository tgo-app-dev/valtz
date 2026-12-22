// valtz-pose-tidy: every pose guide's records on one score scale, a
// sprawled hand taken out (valtz-vpipe/exchange.h; the rules in
// pose-tidy.h). A record in, the same record out, in step: nothing held,
// so the pictures need not pass through it.

#include "stages.h"

#include "mirror-record.h"
#include "pose-tidy.h"

#include "valtz-vpipe/exchange.h"

#include "common/flex-data.h"
#include "common/job.h"
#include "common/vpipe-format.h"
#include "pipeline/runtime-context.h"
#include "pipeline/typed-stage.h"
#include "plugin/plugin-context.h"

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

const PortSpec kIports[] = {
  {.name = "poses", .doc = "pose-estimate's record, one a picture",
   .type = &typeid(vpipe::FlexDataPayload)},
};
const PortSpec kOports[] = {
  {.name = "poses",
   .doc = "the records, scores on 0...1, sprawled hands taken out",
   .type = &typeid(vpipe::FlexDataPayload)},
};

const ConfigKey kAttrs[] = {
  {.key = ex::kPoseTidyScale, .type = ConfigType::Real,
   .doc = "each score multiplied by this, then clamped to 0...1 (RTMW's "
          "raw SimCC peaks: 0.1; Sapiens' heatmap peaks: 1)",
   .def_real = 1.0},
  {.key = ex::kPoseTidySpread, .type = ConfigType::Real,
   .doc = "a hand spread past this share of the body's extent is taken "
          "out",
   .def_real = 0.2},
  {.key = ex::kPoseTidyWeakSpread, .type = ConfigType::Real,
   .doc = "...past this share, if its mean score is weak",
   .def_real = 0.15},
  {.key = ex::kPoseTidyWeakShare, .type = ConfigType::Real,
   .doc = "weak: a mean under this share of the body's median score",
   .def_real = 0.5},
};

const StageSpec kSpec = {
  .type_name = ex::kPoseTidyType,
  .doc = "Pose records on one score scale (0...1, the model's factor), "
         "each hand whose points sprawl past what a hand spans -- a "
         "hidden hand guessed -- taken out (its scores 0). "
         "COCO-WholeBody and Goliath hands; any layout's scores.",
  .display_name = "Valtz Pose Tidy",
  .category = vpipe::StageCategory::Control,
  .iports = kIports,
  .oports = kOports,
  .attrs = kAttrs,
};

class PoseTidyStage final : public vpipe::TypedStage<PoseTidyStage> {
public:
  static constexpr const char* kTypeName = ex::kPoseTidyType;

  PoseTidyStage(const vpipe::SessionContextIntf* s, std::string id,
                std::vector<vpipe::InEdge> iports, FlexData config)
    : vpipe::TypedStage<PoseTidyStage>(s, std::move(id), std::move(iports),
                                       std::move(config))
  {
    allocate_oports(1);
    _opts.score_scale = static_cast<float>(attr_real(ex::kPoseTidyScale));
    _opts.spread = static_cast<float>(attr_real(ex::kPoseTidySpread));
    _opts.weak_spread =
        static_cast<float>(attr_real(ex::kPoseTidyWeakSpread));
    _opts.weak_share = static_cast<float>(attr_real(ex::kPoseTidyWeakShare));
  }

  const StageSpec& spec() const noexcept override { return kSpec; }

  void reset_run_state() override { _frames = _dropped = 0; }

  vpipe::Job
  process(vpipe::RuntimeContext& ctx) override
  {
    auto beat = ctx.stop_requested() ? nullptr : co_await ctx.read(0);
    if (!beat) {
      session()->log_normal(vpipe::fmt(
          "{}: {} frames, {} sprawled hands taken out (scores x{})",
          kTypeName, _frames, _dropped, _opts.score_scale));
      ctx.signal_done();
      co_return;
    }
    auto* in = dynamic_cast<vpipe::FlexDataPayload*>(beat.get());
    if (in != nullptr && in->data.is_object()) {
      std::string skeleton;
      std::size_t count = 0;
      MirrorFrame f = mirror_frame_of(in->data, &skeleton, &count);
      _dropped += tidy_poses(f, skeleton, count, _opts).hands_dropped;
      mirror_rewrite(in->data, f);
    }
    ++_frames;
    co_await ctx.write(0, std::move(beat));
  }

private:
  TidyOptions _opts;
  int _frames = 0;
  int _dropped = 0;
};

}  // namespace

void
register_pose_tidy(vpipe::VpipePluginContext* ctx)
{
  ctx->register_stage<PoseTidyStage>(&kSpec);
}

}  // namespace valtz::plugin
