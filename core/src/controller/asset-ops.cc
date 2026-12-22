#include "valtz/controller/asset-ops.h"

#include "valtz/engine/engine.h"

#include <algorithm>
#include <array>

namespace valtz {

namespace {

using models::Capability;
using project::AssetKind;

// A sound, or a clip's sound: its speech and the sounds heard (§4h).
constexpr std::array<AssetOpTake, 2> kTranscribe = {{
  {AssetKind::Audio, engine::kOpTranscribeAudio, Capability::Transcribe},
  {AssetKind::Video, engine::kOpTranscribeAudio, Capability::Transcribe},
}};
constexpr std::array<std::string_view, 1> kTranscript = {"transcript"};

// A clip, told scene by scene and whole (§4i).
constexpr std::array<AssetOpTake, 1> kSummarize = {{
  {AssetKind::Video, engine::kOpSummarizeVideo, Capability::VideoSummary},
}};
constexpr std::array<std::string_view, 1> kSummary = {"summary"};

// A layer's picture (VOSR) or clip (FlashVSR), at its scale (§4f).
constexpr std::array<AssetOpTake, 2> kUpscale = {{
  {AssetKind::Image, engine::kOpUpscaleImage, Capability::UpscaleImage},
  {AssetKind::Video, engine::kOpUpscaleVideo, Capability::UpscaleVideo},
}};
constexpr std::array<std::string_view, 1> kUpscaled = {"upscaled"};

// A layer's clip at the rate its timeline shows it (§4u): RIFE.
constexpr std::array<AssetOpTake, 1> kInterpolate = {{
  {AssetKind::Video, engine::kOpInterpolateVideo,
   Capability::InterpolateVideo},
}};
constexpr std::array<std::string_view, 1> kInterpolated = {"interpolated"};

// A sound -- a song -- split into its voice and the rest (§4j).
constexpr std::array<AssetOpTake, 2> kSeparate = {{
  {AssetKind::Audio, engine::kOpSeparateAudio, Capability::AudioSeparate},
  // A clip's sound (its voice taken from the music before a plan's
  // transcription hears it: DESIGN §4ab).
  {AssetKind::Video, engine::kOpSeparateAudio, Capability::AudioSeparate},
}};
constexpr std::array<std::string_view, 2> kStems = {"vocals",
                                                    "accompaniment"};

// A voice -- a song's vocals, or a whole song -- its lead taken from the
// rest: the backing vocals (and, given a whole song, its accompaniment).
constexpr std::array<AssetOpTake, 1> kSeparateLead = {{
  {AssetKind::Audio, engine::kOpSeparateAudio,
   Capability::AudioSeparateLead},
}};
constexpr std::array<std::string_view, 2> kVoices = {"lead vocals",
                                                     "backing vocals"};

// A sound -- a clip's, a composition's mix -- its beats found (§4v): no
// model, vpipe's beat-track.
constexpr std::array<AssetOpTake, 2> kBeats = {{
  {AssetKind::Audio, engine::kOpTrackBeats, std::nullopt},
  {AssetKind::Video, engine::kOpTrackBeats, std::nullopt},
}};
constexpr std::array<std::string_view, 1> kBeatTimes = {"beats"};

// A clip's shots and the camera in each (§4ab): no model, the plugin's
// valtz-shot-detect.
constexpr std::array<AssetOpTake, 1> kShots = {{
  {AssetKind::Video, engine::kOpDetectShots, std::nullopt},
}};
constexpr std::array<std::string_view, 1> kShotsMade = {"shots"};

// GUIDES (§4e): a picture's or a clip's depth, its people's poses -- what
// a ControlNet follows -- and, reserved for an engine that has it, its
// edges (no model: an engine op alone).
constexpr std::array<AssetOpTake, 2> kDepth = {{
  {AssetKind::Image, engine::kOpEstimateDepth, Capability::EstimateDepth},
  {AssetKind::Video, engine::kOpEstimateDepth, Capability::EstimateDepth},
}};
constexpr std::array<std::string_view, 1> kDepthMade = {"depth"};
constexpr std::array<AssetOpTake, 2> kPose = {{
  {AssetKind::Image, engine::kOpEstimatePose, Capability::EstimatePose},
  {AssetKind::Video, engine::kOpEstimatePose, Capability::EstimatePose},
}};
constexpr std::array<std::string_view, 1> kPoseMade = {"pose"};
constexpr std::array<AssetOpTake, 2> kEdges = {{
  {AssetKind::Image, engine::kOpExtractEdges, std::nullopt},
  {AssetKind::Video, engine::kOpExtractEdges, std::nullopt},
}};
constexpr std::array<std::string_view, 1> kEdgesMade = {"edges"};
// A 2-D CLAY MODEL: people by a normal model (Sapiens 2), the rest by a
// depth model -- which it takes is the person's choice (its `subject`),
// so no one capability is its readiness: the engine's op.
constexpr std::array<AssetOpTake, 2> kClay = {{
  {AssetKind::Image, engine::kOpExtractClay, std::nullopt},
  {AssetKind::Video, engine::kOpExtractClay, std::nullopt},
}};
constexpr std::array<std::string_view, 1> kClayMade = {"clay"};

// TO 3D (§6c): a picture's object made a textured mesh (TRELLIS.2) or a
// cloud of 3-D Gaussians (TripoSplat), its subject cut out first.
constexpr std::array<AssetOpTake, 1> kMesh = {{
  {AssetKind::Image, engine::kOpMakeMesh, Capability::MakeMesh},
}};
constexpr std::array<std::string_view, 1> kMeshMade = {"mesh"};
// A clip too: a model that rebuilds a scene from views (Depth Anything
// 3), its frames spread over it.
constexpr std::array<AssetOpTake, 2> kGaussians = {{
  {AssetKind::Image, engine::kOpMakeGaussians, Capability::MakeGaussians},
  {AssetKind::Video, engine::kOpMakeGaussians, Capability::MakeGaussians},
}};
constexpr std::array<std::string_view, 1> kGaussiansMade = {"gaussians"};

constexpr std::array<AssetOperation, 14> kOperations = {{
  {"transcribe", "Transcribe", kTranscribe, false, kTranscript},
  {"summarize", "Summarize Video", kSummarize, false, kSummary},
  {"separate", "Separate Vocals and Accompaniment", kSeparate, false,
   kStems, "vocals"},
  {"separate-lead", "Separate Lead and Backing Vocals", kSeparateLead,
   false, kVoices, "lead"},
  {"beats", "Detect Beats", kBeats, false, kBeatTimes},
  {"shots", "Detect Shots", kShots, false, kShotsMade},
  {"upscale", "Render Upscaled", kUpscale, true, kUpscaled},
  {"interpolate", "Render Interpolated", kInterpolate, true,
   kInterpolated},
  {"depth", "Extract Depth", kDepth, false, kDepthMade},
  {"pose", "Extract Pose", kPose, false, kPoseMade},
  {"edges", "Extract Edges", kEdges, false, kEdgesMade},
  {"clay", "Extract Clay", kClay, false, kClayMade},
  {"mesh", "Make a Textured Mesh", kMesh, false, kMeshMade},
  {"gaussians", "Make 3-D Gaussians", kGaussians, false, kGaussiansMade},
}};

}

std::span<const AssetOperation>
asset_operations()
{
  return kOperations;
}

const AssetOperation*
find_asset_operation(std::string_view name)
{
  const auto it = std::ranges::find(kOperations, name,
                                    &AssetOperation::name);
  return it == kOperations.end() ? nullptr : &*it;
}

const AssetOperation*
asset_operation_of(std::string_view op, std::string_view split)
{
  for (const auto& o : kOperations) {
    if (!split.empty() && !o.split.empty() && o.split != split) {
      continue;
    }
    for (const auto& t : o.takes) {
      if (t.op == op) {
        return &o;
      }
    }
  }
  return nullptr;
}

const AssetOpTake*
asset_op_take(const AssetOperation& op, project::AssetKind kind)
{
  for (const auto& t : op.takes) {
    if (t.kind == kind) {
      return &t;
    }
  }
  return nullptr;
}

}
