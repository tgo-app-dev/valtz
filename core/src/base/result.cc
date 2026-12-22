#include "valtz/base/result.h"

#include <algorithm>
#include <array>

namespace valtz {

std::string
render_message(std::string_view tmpl, const MessageArgs& args)
{
  std::string out;
  out.reserve(tmpl.size());
  for (std::size_t i = 0; i < tmpl.size();) {
    if (tmpl[i] == '{') {
      const auto close = tmpl.find('}', i + 1);
      if (close != std::string_view::npos) {
        const std::string_view name = tmpl.substr(i + 1, close - i - 1);
        const auto it = std::find_if(
            args.begin(), args.end(),
            [&](const auto& a) { return a.first == name; });
        if (it != args.end()) {
          out += it->second;
          i = close + 1;
          continue;
        }
      }
    }
    out += tmpl[i++];
  }
  return out;
}

std::span<const Message>
all_messages()
{
  using namespace msg;
  static const std::array kAll = {
    kProjectNotOpen, kProjectUntitled, kProjectBusy,
    kAssetHasNoContent, kNothingToImport, kPromptEmpty,
    kUnknownModel, kModelNotInstalled, kModelPartMissing, kLoraMissing,
    kModelPartsNeedEngine, kModelNeedsTokenizer,
    kWeightsMissing,
    kPromptRefUnbound, kPromptInUse, kNotAPrompt,
    kNotATune, kTuneOtherModel,
    kNotAPlan, kPlanNothingThere, kPlanNeeds, kPlanNoRoom, kPlanBadOp, kPlanModelRate,
    kPlanNoSegments, kPlanNoTake, kPlanNoTakeBefore, kPlanNoPrompt,
    kNoEngineForDownload, kDownloadNeedsToken, kDownloadNotGranted,
    kAwaitedDownloadFailed, kAwaitedDownloadStopped, kNoDownloadRunning,
    kUnknownDownloadSource, kNotOnDownloadSource, kWiredLimitRange,
    kMediaMissing, kProjectMissingMedia, kRefModNeedsMedia, kRefModSource,
    kProjectLocked, kProjectLockEdited, kScratchIsProjects,
    kAgentEmptyRequest, kAgentSkillRefused, kAgentNoSession, kAgentStopped, kAgentAtWork,
    kAgentOneEditor, kAgentStepNotWaiting, kAgentTooManyTurns, kAgentNoKey,
    kGenerateOneText, kGeneratePictureRow, kGenerateSoundRow,
    kGenerateLinked, kGenerateHasRun, kGenerateKeyframes,
    kGenerateNoReferenceModel, kGenerateBoundRow, kGenerateTakesPrompt,
    kGenerateNeedsPrompt, kGenerateNoModelFor,
    kAgentNoCloudModel, kAgentCloudUnreachable, kAgentCloudRefused,
    kAgentCloudError, kAgentKeychain, kAgentContextFull,
    kMarkupNeedsPicture, kMergeAcrossMask,
    kMaskNeedsLayer, kMergeOnClip, kRemoveLastLayer, kRemoveClipOwn,
    kAssetInUse, kFolderUnknown, kAssetNameEmpty, kUnfreezeKind,
    kRecursiveAsset,
    kModifyNeedsMedia,
    kPresetLoraMissing, kOutOfMemory, kUpscaleNotScaled, kUpscaleKeyed,
    kUpscaleKind, kNoUpscaler, kUpscaleFlattenFirst,
    kRegenerateNotPast, kRegenerateNotHere, kNeedsDit,
    kNotComposition, kLayerSourceKind, kSoundOnlyComposition,
    kClipHasNoSound, kDecomposeClipSound,
    kTransitionLayers, kDecomposeNeedsComposition, kDecomposeLook,
    kDecomposeMask, kDecomposeSkew, kDecomposeRate, kDecomposeTimeline,
    kSplitNeedsClip, kSplitOutside,
    kTranscribeNeedsSound, kNoTranscriber, kSummarizeNeedsPicture,
    kBeatsNeedSound, kNotBeats, kBeatsGoOnSound,
    kNotBookmarks, kBookmarksGoOnSound, kShotsNeedPicture,
    kPlanFromVideoNeedsClip, kPlanFromVideoNoShots,
    kNoVideoWatcher, kSeparateNeedsSound, kNoSeparator, kNoLeadSeparator,
    kUnknownOperation,
    kModelNotUnpacked,
    kStretchNeedsStill, kNoKeyToMove, kKeyInTheWay, kNoDrawingThere,
    kLayerLocked,
    kFleetBusy, kFleetNotTaking, kFleetCannotRun, kFleetDeclined, kFleetLost,
    kFleetOff, kFleetNameEmpty, kFleetNeedsSecret, kFleetSecretShort,
    kFleetCopyAway, kFleetCopyNotShared, kFleetCopyNoCompressed,
    kFleetCopyCompressedHere, kFleetNoRoom,
    kFleetOnlyNoMember, kRunOnNoMember, kRunOnNoSplit, kRunOnUnknown,
    kFleetUnknownTask, kFleetUnknownPolicy,
    kFleetNoSuchMember, kSplitPairAway, kSplitNoLink, kSplitCannotHere,
    kSplitCannotThere, kSplitNoModelThere, kSplitBusyHere,
    kSplitNeuralEngine, kSplitNeuralEngineModel, kSplitVdnTaomate,
    kSplitPiH3,
    kSplitUltraFrame, kSplitControl, kSplitPins, kSplitSpark,
    kSplitAttentionMap, kAttentionMapEmpty, kAttentionGroupShort,
    kAttentionMapNotForModel, kAttentionMapNeedsEngine,
    kAttentionMapWithOption,
    kTwoPassEngine, kTwoPassContinues, kSplitTwoPass,
    kPinsNeedEngine, kPinsNotForModel, kPinNeedsPicture, kPinOutside,
    kPinTwice, kPinsTooMany, kPinsWithOption,
    kSplitFlash,
    kSplitSigmas,
    kSplitPack,
    kSplitPackThere,
    kSplitPackMismatch,
    kSplitTrain,
    kSplitTrainModel,
    kTrainDataParallel,
    kSplitTaomateLora, kFleetNoMemory,
    kSplitOwnFiles, kSplitOwnLoras,
    kSplitNoAdapters, kSplitModelHere, kSplitModelThere,
    kSplitContinued, kSplitPeerFailed,
    kProjectCompositionStays,
    kCanvasNeedsPicture,
    kCanvasSizeOutOfRange,
    kTimelineNeedsClip, kTimelineOutOfRange,
    kPagesNeedStill, kRemoveLastPage, kNoSuchPage, kTooManyPages,
    kMergeAcrossPages, kDecomposePages,
    kNoAssistantModel, kNotAnAssistant, kNotAMicroAgent, kNoMicroAgent,
    kModelCannotEdit, kNoEditModel,
    kEditNeedsReference,
    kNoImageModel, kNoVideoModel, kNoAudioModel, kSongNeedsLyrics,
    kSongNeedsStyle,
    kVideoStartsFromPicture,
    kNoSpeechModel, kVoiceKind, kVoiceNeedsWords, kVoiceNoSpeech,
    kHeldInputFailed, kQuantizeNeedsSource, kNotQuantizable,
    kTrimEdgeKeyedSpeed, kTrimEdgeNeedsTimed,
    kTrainNoModel, kTrainModelMissing, kTrainNoPictures, kTrainNoName,
    kTrainRunning,
    kTrainNoEncoder,
    kTrainReferenceMissing,
    kTrainNoCaptioner,
    kTrainCaptionFailed,
    kSizeTooLarge,
    kBatchNotForModel,
    kBatchHereOnly,
    kCheckConfirmed, kCheckWhole, kCheckUnconfirmed, kCheckNotThere,
    kCheckWrongModel, kCheckWrongPart, kCheckWrongTensors, kCheckNoWeights,
    kCheckCutShort, kCheckUnreadable, kCheckPartsMissing,
    kCheckTensorsMissing, kCheckComponentMissing, kCheckFileMissing,
    kCheckUnfinished, kCheckSeveral, kCheckFoundInside, kCheckFoundAbove,
    kCheckDrawThingsDit, kCheckDrawThingsEncoder, kCheckDrawThingsVae,
    kCheckDrawThingsConfigs, kCheckDrawThingsTextureFix, kCheckPartFrom,
    kCheckComfyDit, kCheckComfyPart, kCheckComfyAlso,
    kCheckComfyPartMissing, kCheckComfyNoDit,
    kCheckDrawThingsEightBit,
    kCheckDrawThingsNotForModel, kCheckDrawThingsOther,
    kCheckDrawThingsWrong, kCheckDrawThingsRelease, kCheckDrawThingsRotated,
    kCheckDrawThingsUnnamed, kCheckDrawThingsAmbiguous,
    kCheckDrawThingsUnread, kCheckDrawThingsNeedsModel,
    kNotCompressible, kCompressBits,
    kCompressBitsFor, kAlreadyCompressed, kCompressNotOurs,
    kCompressNoRoom, kCompressBadCopy, kCompressedBesideOriginal,
    kNotBothKept, kOriginalShared, kWeightsBusy,
    kCaptureNeedsSound, kVoiceOverNeedsTime, kCaptureRunning, kNoCapture,
    kNoCamera, kRateNeedsTimeline, kRateOutOfRange,
    kOutputColorUnknown, kIntermediateUnknown,
    kNoReferenceModel, kVideoFirstOrReferences, kVideoReferencesNeedPicture,
    kKeyframesBesideReferences, kAudioGuideNotForModel,
    kAudioGuideNeedsSound, kAudioGuideWithContinue,
    kControlNotForModel, kControlNeedsClip, kControlAlone,
    kSeveralControls, kPixelDraftEngine, kControlStrengths,
    kControlNotInstalled, kControlWithOption, kControlNeedsEngine,
    kInpaintNeedsMask, kInpaintNeedsClip, kInpaintMaskKind,
    kInpaintOnePass,
    kContinueThroughNotForModel,
    kViduNeedsPicture, kViduNeedsSound, kViduSoundTooShort,
    kViduNeedsClip, kViduNotContinued, kViduNeedsEngine,
    kVideoTooManyReferences, kVideoReferenceKind, kContinueNeedsClip,
    kNoKeptLatents, kLatentsDoNotFit, kLatentsNoPort,
    kCleanGuideNeedsLatents, kCleanGuideNoModel,
    kInterpolateKind, kInterpolateFlattenFirst, kNoInterpolator,
    kInterpolateNothing,
    kGuideKind, kNoDepthModel, kNoPoseModel, kNoPoseDetector, kMirrorNeedsTwins,
    kEdgesNeedEngine, kNoNormalModel, kClayNeedsEngine,
    kGrabNeedsClip, kVideoEndsOnPicture,
    kSourceNotBuilt, kRecipeModelUnknown, kEngineCannotRun,
    kImportFailedSome, kImportNeedsRemux, kImportNotCopied,
    kImportNotDecodable,
    kNotScene, kSceneObjectMissing, kSceneSource, kSceneParentLoop,
    kSceneOpUnknown, kSceneExportFormat, kScenePlyEmpty, kSceneGlbEmpty,
    kSceneFileUnreadable, kTo3DKind, kNoSceneModel, kMovingNeedsClip, kPictureOnlyModel,
    kNoMeshModel,
    kNoGaussiansModel,
    kNoCleanUpModel, kNoSubject, kNoTransparency,
    kEnhanceUnreadable, kEnhanceCutAtBudget,
    kEnhanceCutAtContext, kHelperPromptTooLong, kExportFormatUnknown,
    kExportEncodingInvalid,
    kExportNeedsPicture, kExportNeedsVideo, kExportNeedsSound,
    kExportNotSaved,
    kLocationNotWritable, kLocationNested, kModelsBusy, kCacheBusy,
    kLocationMoving, kModelsMoving, kLocationNoRoom, kModelsMoveFailed,
    kCacheMoveFailed, kSlowModelsNone, kSlowModelsNotThere,
    kSlowModelsHoldsModels, kModelNotMovable, kModelInFastAlready,
    kModelInSlowAlready, kModelDownloading, kModelMoveFailed,
  };
  return kAll;
}

const char*
to_str(Code c)
{
  switch (c) {
  case Code::Ok:              return "ok";
  case Code::InvalidArgument: return "invalid argument";
  case Code::NotFound:        return "not found";
  case Code::AlreadyExists:   return "already exists";
  case Code::Io:              return "i/o error";
  case Code::Corrupt:         return "corrupt data";
  case Code::Unsupported:     return "unsupported";
  case Code::Busy:            return "busy";
  case Code::Cancelled:       return "cancelled";
  case Code::OutOfMemory:     return "out of memory";
  case Code::Engine:          return "engine error";
  case Code::Network:         return "network error";
  case Code::Internal:        return "internal error";
  }
  return "?";
}

}
