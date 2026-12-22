// User-facing text from the core, localizable.
//
// The core does not translate. Text a PERSON reads -- an error the app
// shows, a reason a job failed -- is a Message: a stable KEY, named
// ARGUMENTS, and the English text as the fallback. It travels with the
// Error (Error::key / args) and in bridge replies and events, and the app
// renders it in the user's language from its String Catalog
// (app/macos/Resources/Localizable.xcstrings), falling back to the English
// here for a key the catalog lacks.
//
// Why keys and not translated strings from the core: one catalog, owned
// by the app and edited with Apple's tools, holds every language; the
// core stays free of locale state and valtzctl stays English.
//
// Rules:
//   * Every key is declared once, below, with its English text, and is
//     listed in all_messages(). A unit test checks each one is in the
//     catalog with the same English text.
//   * Placeholders are `{name}`; the English text and every translation
//     use the same names. Arguments are plain strings (format numbers
//     before passing them).
//   * Logs, valtzctl output and developer diagnostics stay English and
//     are not Messages.

#ifndef VALTZ_BASE_MESSAGE_H
#define VALTZ_BASE_MESSAGE_H

#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace valtz {

struct Message {
  std::string_view key;
  std::string_view english;  // with {name} placeholders
};

using MessageArgs = std::vector<std::pair<std::string, std::string>>;

// `tmpl` with each {name} replaced by its argument; an unknown {name} is
// left as written.
std::string render_message(std::string_view tmpl, const MessageArgs& args);

namespace msg {

inline constexpr Message kProjectNotOpen{
    "core.project_not_open", "The project is not open."};
inline constexpr Message kProjectUntitled{
    "core.project_untitled",
    "This project has no file yet: save it with Save As."};
inline constexpr Message kProjectBusy{
    "core.project_busy",
    "Wait for the project's work in progress to finish."};
inline constexpr Message kAssetHasNoContent{
    "core.asset_has_no_content", "This asset has no content yet."};
inline constexpr Message kNothingToImport{
    "core.nothing_to_import", "There is nothing to import."};
inline constexpr Message kPromptEmpty{
    "core.prompt_empty", "Describe what to create first."};
inline constexpr Message kUnknownModel{
    "core.unknown_model", "Unknown model: {model}."};
inline constexpr Message kPromptRefUnbound{
    "core.prompt_ref_unbound",
    "{tag} names nothing in the reference row yet: put something "
    "there first."};
inline constexpr Message kPromptInUse{
    "core.prompt_in_use",
    "“{name}” has been used to make something, so it stays as it "
    "is. Edit a copy."};
inline constexpr Message kNotAPrompt{
    "core.not_a_prompt", "“{name}” is not a prompt."};
inline constexpr Message kNotATune{
    "core.not_a_tune", "“{name}” is not a saved tune."};
inline constexpr Message kTuneOtherModel{
    "core.tune_other_model",
    "“{name}” was saved for {model}: choose that model to load it."};
// The Multi-shot Planner's (DESIGN §4aa).
inline constexpr Message kNotAPlan{
    "core.not_a_plan", "“{name}” is not a multi-shot plan."};
inline constexpr Message kPlanNothingThere{
    "core.plan_nothing_there", "The plan has no {id}."};
inline constexpr Message kPlanNeeds{
    "core.plan_needs",
    "That plan edit needs “{key}”: the id of what it changes."};
inline constexpr Message kPlanNoRoom{
    "core.plan_no_room", "There is no room for that on its track."};
inline constexpr Message kPlanBadOp{
    "core.plan_bad_op", "A plan cannot do “{op}”."};
inline constexpr Message kPlanModelRate{
    "core.plan_model_rate",
    "{model} makes clips at {model_fps} fps, not the plan's {fps}."};
inline constexpr Message kPlanNoSegments{
    "core.plan_no_segments",
    "The plan has no segments yet: add one on its segment track."};
inline constexpr Message kPlanNoTakeBefore{
    "core.plan_no_take_before",
    "Segment {n} has no take to continue from yet: make it first."};
inline constexpr Message kPlanNoTake{
    "core.plan_no_take",
    "Segment {n} has no take to put together yet."};
inline constexpr Message kPlanNoPrompt{
    "core.plan_no_prompt",
    "Segment {n} has nothing to say yet: give the plan actions there."};
inline constexpr Message kModelNotInstalled{
    "core.model_not_installed",
    "{model} is not installed. Download it from Models."};
// A model made of parts laid in its folder (catalog `shares`: MiniMax
// H3's partitions) one of which is not here yet -- its download still
// under way, or never asked for.
inline constexpr Message kModelPartMissing{
    "core.model_part_missing",
    "{model} needs {part}, which is not here yet. Download it from "
    "Models."};
inline constexpr Message kModelPartsNeedEngine{
    "core.model_parts_need_engine",
    "{model} reads {part} from {path}, outside its folder, and this "
    "engine reads a model's parts only from its folder. Update Valtz."};
inline constexpr Message kModelNeedsTokenizer{
    "core.model_needs_tokenizer",
    "{model} needs its tokenizer: download {tokenizer} from Models, or "
    "MiniMax H3's text encoder, which carries it."};
inline constexpr Message kWeightsMissing{
    "core.weights_missing",
    "The checkpoint {file} is not there any more."};
inline constexpr Message kLoraMissing{
    "core.lora_missing",
    "The LoRA {file} is not there any more."};
inline constexpr Message kMarkupNeedsPicture{
    "core.markup_needs_picture",
    "Markup goes on a composition with a frame."};
inline constexpr Message kMergeAcrossMask{
    "core.merge_across_mask",
    "These layers cannot be merged: a mask ties one of them to a layer "
    "outside the two."};
inline constexpr Message kMaskNeedsLayer{
    "core.mask_needs_layer", "A mask needs a layer beneath it."};
inline constexpr Message kMergeOnClip{
    "core.merge_on_clip",
    "A clip's layers cannot be merged: they change over time."};
inline constexpr Message kRemoveLastLayer{
    "core.remove_last_layer",
    "The only layer is empty already: a composition keeps one."};
inline constexpr Message kRemoveClipOwn{
    "core.remove_clip_own",
    "A clip's own layer stays at the bottom: hide it instead."};
inline constexpr Message kAssetInUse{
    "core.asset_in_use",
    "{name} is still in use: another asset is made from it or shows it "
    "on a layer."};
inline constexpr Message kFolderUnknown{
    "core.folder_unknown", "There is no such folder."};
inline constexpr Message kAssetNameEmpty{
    "core.asset_name_empty", "An asset needs a name."};
inline constexpr Message kUnfreezeKind{
    "core.unfreeze_kind",
    "A picture goes onto a picture or a clip, and a clip onto a clip."};
inline constexpr Message kRecursiveAsset{
    "core.recursive_asset",
    "{name} cannot go into itself, or into anything it shows."};
inline constexpr Message kModifyNeedsMedia{
    "core.modify_needs_media",
    "Only a picture, a clip or a sound can be modified."};
inline constexpr Message kPresetLoraMissing{
    "core.preset_lora_missing",
    "{model} runs this setting with {loras}, which is not downloaded: get "
    "it in Settings › Capabilities, or choose another setting."};
inline constexpr Message kUpscaleNotScaled{
    "core.upscale_not_scaled",
    "{name} is shown at its own size or smaller: scale it up on its layer "
    "to upscale it."};
inline constexpr Message kUpscaleKeyed{
    "core.upscale_keyed",
    "{name}'s scale changes over time: an upscale renders one size, so its "
    "crop may have one keyframe at most."};
inline constexpr Message kUpscaleFlattenFirst{
    "core.upscale_flatten_first",
    "{name} is a composition: an upscaler restores one picture or clip. "
    "Make a flat copy of it first (Flatten First), then upscale that."};
inline constexpr Message kUpscaleKind{
    "core.upscale_kind", "Only a picture or a clip can be upscaled."};
inline constexpr Message kNoUpscaler{
    "core.no_upscaler",
    "No upscaler is installed for this: get one in Settings › "
    "Capabilities."};
inline constexpr Message kRegenerateNotPast{
    "core.regenerate_not_past",
    "A clip is regenerated only at a size past {edge} pixels on its short "
    "side."};
inline constexpr Message kRegenerateNotHere{
    "core.regenerate_not_here",
    "{model} cannot regenerate clips here yet: get Open-H3-Regenerate-2K "
    "and its latent upscaler in Settings › Capabilities."};
inline constexpr Message kNeedsDit{
    "core.needs_dit",
    "{model}'s weights are not here, only its configuration: choose "
    "HyperFlow H3 Flash or pi-H3 in Favor's Custom, or drop a DiT on its "
    "Tune panel -- or download {model} in Settings › Capabilities."};
inline constexpr Message kOutOfMemory{
    "core.out_of_memory",
    "Not enough memory: this needs about {need}, and {have} is "
    "available."};
inline constexpr Message kNotComposition{
    "core.not_composition",
    "{name} is shown as it is: only a composition has layers and looks. "
    "Change an edited copy of it."};
inline constexpr Message kLayerSourceKind{
    "core.layer_source_kind",
    "A still shows pictures, markups and frames of clips; a composition "
    "shows anything but text."};
inline constexpr Message kSoundOnlyComposition{
    "core.sound_only_composition",
    "A composition of sound holds only sounds -- a sound, or a clip's."};
inline constexpr Message kClipHasNoSound{
    "core.clip_has_no_sound",
    "{name} has no sound for a composition of sound to take."};
inline constexpr Message kTransitionLayers{
    "core.transition_layers",
    "A transition -- a cut or a dissolve -- goes between two layers of "
    "one composition."};
inline constexpr Message kDecomposeNeedsComposition{
    "core.decompose_needs_composition",
    "Only a layer showing a composition can be decomposed."};
inline constexpr Message kDecomposeLook{
    "core.decompose_look",
    "This layer has a look, a speed or a sound of its own: reset them to "
    "decompose it."};
inline constexpr Message kDecomposeMask{
    "core.decompose_mask",
    "A mask, or a masked layer, cannot be decomposed: release the mask "
    "first."};
inline constexpr Message kDecomposeSkew{
    "core.decompose_skew",
    "Its layers would come out skewed: a stretched layer under a turn "
    "cannot be carried over."};
inline constexpr Message kDecomposeRate{
    "core.decompose_rate",
    "Its frame rate differs from this composition's."};
inline constexpr Message kDecomposeTimeline{
    "core.decompose_timeline",
    "A timeline's layers cannot go into a still."};
inline constexpr Message kDecomposeClipSound{
    "core.decompose_clip_sound",
    "It holds clips' sound alone: decomposed here, their pictures would "
    "show too."};
// The fleet (DESIGN §11).
inline constexpr Message kFleetBusy{
    "core.fleet_busy", "{member} is busy."};
inline constexpr Message kFleetNotTaking{
    "core.fleet_not_taking", "{member} is not taking fleet jobs now."};
inline constexpr Message kFleetCannotRun{
    "core.fleet_cannot_run", "{member} cannot run this job."};
inline constexpr Message kFleetDeclined{
    "core.fleet_declined", "{member} declined the job."};
inline constexpr Message kFleetLost{
    "core.fleet_lost", "The connection to {member} was lost."};
inline constexpr Message kFleetOff{
    "core.fleet_off", "This Valtz takes part in no fleet."};
inline constexpr Message kFleetNameEmpty{
    "core.fleet_name_empty", "A fleet needs a name."};
inline constexpr Message kFleetNeedsSecret{
    "core.fleet_needs_secret", "Joining a fleet takes its secret."};
inline constexpr Message kFleetSecretShort{
    "core.fleet_secret_short",
    "A fleet's secret has at least 8 characters."};
// A model copied from a member (DESIGN §11d).
inline constexpr Message kFleetCopyAway{
    "core.fleet_copy_away",
    "{member} is not connected: {model} cannot be copied from it."};
inline constexpr Message kFleetCopyNotShared{
    "core.fleet_copy_not_shared", "{member} does not share {model}."};
inline constexpr Message kFleetCopyNoCompressed{
    "core.fleet_copy_no_compressed",
    "{member} shares no {bits}-bit copy of {model}."};
inline constexpr Message kFleetCopyCompressedHere{
    "core.fleet_copy_compressed_here",
    "{model} is here already: its {bits}-bit copy is made here by "
    "Compress."};
inline constexpr Message kFleetNoRoom{
    "core.fleet_no_room", "{member} has no room for the job's weights."};
inline constexpr Message kFleetOnlyNoMember{
    "core.fleet_only_no_member",
    "It is set to run on the fleet only, and no member can take it now."};
inline constexpr Message kRunOnNoMember{
    "core.run_on_no_member",
    "{member} cannot take it now: it is busy, not taking jobs, gone, or "
    "has not got what it needs."};
inline constexpr Message kRunOnNoSplit{
    "core.run_on_no_split",
    "{model} is not split with another Mac."};
inline constexpr Message kRunOnUnknown{
    "core.run_on_unknown",
    "\"{run_on}\" is not where a job runs: here, member:<id> or split."};
inline constexpr Message kFleetUnknownTask{
    "core.fleet_unknown_task", "“{name}” is no fleet task or model."};
inline constexpr Message kFleetUnknownPolicy{
    "core.fleet_unknown_policy",
    "“{policy}” is no offload policy: never, local-first, fleet-first or "
    "always."};
// A clip -- or an H3 picture -- split with the paired member over
// Thunderbolt (DESIGN §11c).
inline constexpr Message kFleetNoSuchMember{
    "core.fleet_no_such_member",
    "No member “{name}” is connected."};
inline constexpr Message kSplitPairAway{
    "core.split_pair_away",
    "{member} is not connected."};
inline constexpr Message kSplitNoLink{
    "core.split_no_link",
    "No Thunderbolt cable joins this Mac and {member} now."};
inline constexpr Message kSplitCannotHere{
    "core.split_cannot_here",
    "This Valtz cannot split a DiT: its vpipe has no tensor "
    "parallelism."};
inline constexpr Message kSplitCannotThere{
    "core.split_cannot_there",
    "{member} cannot split a DiT: its Valtz or vpipe has no tensor "
    "parallelism."};
inline constexpr Message kSplitNoModelThere{
    "core.split_no_model_there",
    "{member} does not have {model}."};
inline constexpr Message kSplitBusyHere{
    "core.split_busy_here",
    "This Mac is busy: made whole -- on a free member where there is "
    "one, else here in its turn."};
inline constexpr Message kFleetNoMemory{
    "core.fleet_no_memory",
    "{member} does not have the memory for this job: it goes to another member, or waits here."};
inline constexpr Message kSplitTaomateLora{
    "core.split_taomate_lora",
    "With TaoMate as a LoRA only where both Macs run an engine that "
    "splits it."};
inline constexpr Message kSplitNeuralEngine{
    "core.split_neural_engine",
    "With the Neural Engine's share only where both Macs run an engine "
    "that splits it."};
inline constexpr Message kSplitNeuralEngineModel{
    "core.split_neural_engine_model",
    "Not with the Neural Engine's share for {model}."};
inline constexpr Message kSplitPiH3{
    "core.split_pi_h3",
    "Made whole: this Mac's vpipe or the paired Mac's does not split "
    "pi-H3 -- update both."};
inline constexpr Message kSplitUltraFrame{
    "core.split_ultraframe",
    "Made whole: DWD UltraFrame's draft and refine run on one Mac."};
inline constexpr Message kSplitControl{
    "core.split_control",
    "Made whole: a clip following a control clip runs its ControlNet on "
    "one Mac."};
inline constexpr Message kSplitPack{
    "core.split_pack",
    "Made whole: {model} runs from its compressed copy here, and this "
    "Mac's vpipe does not split a compressed copy -- update it, or split "
    "from its original."};
inline constexpr Message kSplitPackThere{
    "core.split_pack_there",
    "Made whole: {member} runs {model} from its compressed copy, and one "
    "Mac's vpipe does not split a compressed copy -- update both."};
inline constexpr Message kSplitPackMismatch{
    "core.split_pack_mismatch",
    "Made whole: {model} runs from its compressed copy on one Mac and "
    "its original on {member} -- a split needs the same copy on both."};
inline constexpr Message kSplitFlash{
    "core.split_flash",
    "Made whole: this Mac's vpipe or the paired Mac's does not split "
    "HyperFlow H3 Flash -- update both."};
inline constexpr Message kSplitSigmas{
    "core.split_sigmas",
    "Made whole: this Mac's vpipe or the paired Mac's does not read "
    "Custom's Sigmas on a split -- update both."};
inline constexpr Message kSplitTrain{
    "core.split_train",
    "Trained whole: this Mac's vpipe or the paired Mac's does not train "
    "split -- update both."};
inline constexpr Message kSplitTrainModel{
    "core.split_train_model",
    "Trained whole: {model} does not train split across Macs."};
inline constexpr Message kTrainDataParallel{
    "core.train_data_parallel",
    "Trained on this Mac alone: this Mac's vpipe or the paired Mac's does "
    "not share a training's steps between Macs -- update both."};
inline constexpr Message kSplitVdnTaomate{
    "core.split_vdn_taomate",
    "Not with VDN or TaoMate's streaming (TaoMate as a LoRA only splits)."};
inline constexpr Message kSplitOwnFiles{
    "core.split_own_files",
    "Not with Custom's own DiT, VAE or text encoder: {member} does not "
    "have them."};
inline constexpr Message kSplitOwnLoras{
    "core.split_own_loras",
    "Not with LoRAs of this Mac's own unless they go with the job: turn "
    "on Send Custom Weights With a Job (Settings › Fleet › Offload "
    "Policies) -- {member} must take them and have room for them."};
inline constexpr Message kSplitNoAdapters{
    "core.split_no_adapters",
    "Not with a LoRA on {model} yet."};
inline constexpr Message kSplitModelHere{
    "core.split_model_here",
    "This Valtz's vpipe cannot split {model}."};
inline constexpr Message kSplitModelThere{
    "core.split_model_there",
    "{member}'s Valtz or vpipe cannot split {model}."};
inline constexpr Message kSplitContinued{
    "core.split_continued",
    "Not a clip continued through its end with its guide cleaned, yet."};
inline constexpr Message kSplitPeerFailed{
    "core.split_peer_failed",
    "{member} failed its half: {reason}"};
inline constexpr Message kStretchNeedsStill{
    "core.stretch_needs_still",
    "Only a picture, a markup or a still composition is stretched: a "
    "clip's or a sound's length is its marks'."};
inline constexpr Message kNoDrawingThere{
    "core.no_drawing_there", "Nothing is painted there to lift."};
inline constexpr Message kLayerLocked{
    "core.layer_locked", "{name} is locked: unlock it to change it."};
inline constexpr Message kNoKeyToMove{
    "core.no_key_to_move", "There is no key at that frame to move."};
inline constexpr Message kKeyInTheWay{
    "core.key_in_the_way",
    "Another key is at that frame already: a key moves between its "
    "neighbours."};
inline constexpr Message kTranscribeNeedsSound{
    "core.transcribe_needs_sound",
    "{name} has no sound to transcribe."};
inline constexpr Message kNoTranscriber{
    "core.no_transcriber",
    "No speech model is installed: download Qwen3-ASR and Silero VAD in "
    "Settings › Capabilities › Listening."};
inline constexpr Message kBeatsNeedSound{
    "core.beats_need_sound",
    "{name} has no sound to find beats in."};
inline constexpr Message kNotBeats{
    "core.not_beats",
    "{name} holds no beats: Detect Beats on a sound or a clip makes "
    "them."};
inline constexpr Message kBeatsGoOnSound{
    "core.beats_go_on_sound",
    "Beats go on a sound or a clip: {name} is neither."};
inline constexpr Message kNotBookmarks{
    "core.not_bookmarks",
    "{name} holds no bookmarks: a transcript, a video summary or Detect "
    "Shots makes them."};
inline constexpr Message kShotsNeedPicture{
    "core.shots_need_picture",
    "{name} has no picture to find shots in: a clip does."};
inline constexpr Message kPlanFromVideoNeedsClip{
    "core.plan_from_video_needs_clip",
    "{name} is not a clip: a multi-shot plan is written from a clip."};
inline constexpr Message kPlanFromVideoNoShots{
    "core.plan_from_video_no_shots",
    "No plan was written from {name}: its shots were not found ({why})."};
inline constexpr Message kBookmarksGoOnSound{
    "core.bookmarks_go_on_sound",
    "Bookmarks go on a sound or a clip: {name} is neither."};
inline constexpr Message kSummarizeNeedsPicture{
    "core.summarize_needs_picture",
    "{name} has no picture to summarize: a clip or a timeline does."};
inline constexpr Message kNoVideoWatcher{
    "core.no_video_watcher",
    "No model here can watch a video: download Qwen3.5 9B in Settings › "
    "Capabilities › Agentic helpers."};
inline constexpr Message kSeparateNeedsSound{
    "core.separate_needs_sound",
    "{name} has no sound to separate: a sound or a composition of sound "
    "does."};
inline constexpr Message kNoSeparator{
    "core.no_separator",
    "No source separator is installed: download BS-RoFormer in Settings › "
    "Capabilities › Stem Separation."};
inline constexpr Message kNoLeadSeparator{
    "core.no_lead_separator",
    "No lead vocals separator is installed: download BS-RoFormer Karaoke "
    "in Settings › Capabilities › Stem Separation."};
inline constexpr Message kUnknownOperation{
    "core.unknown_operation", "Valtz has no operation called {operation}."};
inline constexpr Message kModelNotUnpacked{
    "core.model_not_unpacked",
    "{model} was downloaded but not unpacked: download it again."};
inline constexpr Message kSplitNeedsClip{
    "core.split_needs_clip",
    "Only a clip or a sound -- imported or generated, or a part cut from "
    "one -- can be cut in two."};
inline constexpr Message kSplitOutside{
    "core.split_outside",
    "Cut inside the clip, at least a frame from either end."};
inline constexpr Message kProjectCompositionStays{
    "core.project_composition_stays",
    "The project's composition stays: it is what the project is."};
inline constexpr Message kCanvasNeedsPicture{
    "core.canvas_needs_picture",
    "Only a composition with a frame has a canvas."};
inline constexpr Message kCanvasSizeOutOfRange{
    "core.canvas_size_out_of_range",
    "A canvas of {width} × {height} pixels cannot be made."};
inline constexpr Message kTimelineNeedsClip{
    "core.timeline_needs_clip", "Only a composition has a timeline."};
inline constexpr Message kPagesNeedStill{
    "core.pages_need_still", "Only a still composition has pages."};
inline constexpr Message kRemoveLastPage{
    "core.remove_last_page",
    "The last page stays: a still has at least one."};
inline constexpr Message kNoSuchPage{
    "core.no_such_page", "There is no page {page}."};
inline constexpr Message kTooManyPages{
    "core.too_many_pages", "A still holds at most {pages} pages."};
inline constexpr Message kMergeAcrossPages{
    "core.merge_across_pages",
    "These layers cannot be merged: they are on different pages, or "
    "change from page to page."};
inline constexpr Message kDecomposePages{
    "core.decompose_pages",
    "A still with pages cannot be decomposed: its layers are on pages of "
    "their own."};
inline constexpr Message kTimelineOutOfRange{
    "core.timeline_out_of_range", "That timeline is too long."};
inline constexpr Message kNoEngineForDownload{
    "core.no_engine_for_download",
    "Models cannot be downloaded without the engine."};
inline constexpr Message kDownloadNeedsToken{
    "core.download_needs_token",
    "{model} is a gated model: Hugging Face needs your access token to "
    "download it. Accept its license on its page, then download it with a "
    "token that can read."};
inline constexpr Message kDownloadNotGranted{
    "core.download_not_granted",
    "Hugging Face refused the token for {model}: accept its license on its "
    "page with the same account, and check that the token can read."};
inline constexpr Message kAwaitedDownloadFailed{
    "core.awaited_download_failed",
    "It waited for {model} to download, and the download failed."};
inline constexpr Message kAwaitedDownloadStopped{
    "core.awaited_download_stopped",
    "It waited for {model} to download, and the download was stopped."};
inline constexpr Message kNoDownloadRunning{
    "core.no_download_running", "{model} is not downloading."};
inline constexpr Message kUnknownDownloadSource{
    "core.unknown_download_source",
    "Models cannot be downloaded from {source} here."};
inline constexpr Message kNotOnDownloadSource{
    "core.not_on_download_source",
    "{model} is not on {source}: download it from another source."};
// The wired limit (Settings › General › Memory, DESIGN §10a).
inline constexpr Message kWiredLimitRange{
    "core.wired_limit_range",
    "The wired memory limit is between {min} and {max} on this Mac."};
// The agent (DESIGN §9b).
inline constexpr Message kAgentEmptyRequest{
    "core.agent_empty_request", "Say what the agent should do."};
inline constexpr Message kAgentSkillRefused{
    "core.agent_skill_refused",
    "“{name}” is not a skill to load: {why}."};
inline constexpr Message kAgentNoSession{
    "core.agent_no_session", "That agent session is not here any more."};
inline constexpr Message kAgentStopped{
    "core.agent_stopped", "That agent session has stopped: start another."};
// The Atlas's GENERATE NODES (Controller::generate_node_op).
inline constexpr Message kGenerateOneText{
    "core.generate_one_text",
    "A generation takes one text, its prompt: unlink {name} first."};
inline constexpr Message kGeneratePictureRow{
    "core.generate_picture_row",
    "{name} is not a picture: a picture is made from pictures."};
inline constexpr Message kGenerateSoundRow{
    "core.generate_sound_row",
    "{name} is not a sound or a clip: a sound takes a voice to speak in."};
inline constexpr Message kGenerateLinked{
    "core.generate_linked", "{name} is linked to it already."};
inline constexpr Message kGenerateHasRun{
    "core.generate_has_run",
    "It has run: duplicate it to change it or run it again."};
inline constexpr Message kGenerateKeyframes{
    "core.generate_keyframes",
    "{model} reads pictures alone, its first frame and its last: its row "
    "takes {count} at most."};
inline constexpr Message kGenerateBoundRow{
    "core.generate_bound_row",
    "Its references are bound to its prompt, {name}: unlink the prompt to "
    "change them."};
inline constexpr Message kGenerateTakesPrompt{
    "core.generate_takes_prompt",
    "{name} is not a prompt: an enhancement takes a prompt alone."};
inline constexpr Message kGenerateNeedsPrompt{
    "core.generate_needs_prompt",
    "Link a prompt to it first: it has nothing to work on."};
inline constexpr Message kGenerateNoModelFor{
    "core.generate_no_model_for",
    "Choose the model the prompt is written for first."};
inline constexpr Message kGenerateNoReferenceModel{
    "core.generate_no_reference_model",
    "No video model that draws on references is here."};
// A change refused while an agent works on the project (its hold).
// A file a project uses that is not where it should be: a linked
// original moved or on a drive not connected, a blob missing from its
// package (Project::media_path).
// A RefMod made with nothing in the row; one of something not media
// (DESIGN §4s).
inline constexpr Message kRefModNeedsMedia{
    "core.refmod_needs_media",
    "A RefMod is made of pictures, clips and sounds: put some in the "
    "prompt's row."};
inline constexpr Message kRefModSource{
    "core.refmod_source",
    "“{name}” cannot go into a RefMod: only pictures, clips and sounds "
    "can."};
inline constexpr Message kMediaMissing{
    "core.media_missing",
    "The file of “{name}” is missing: {path}"};
// A project whose media are missing opens to be looked at, not changed
// (Controller::write_guard_).
inline constexpr Message kProjectMissingMedia{
    "core.project_missing_media",
    "{count} of the files this project uses are missing, so it can be "
    "looked at but not changed. Reconnect them and open it again."};
// A project whose file is LOCKED (the Finder's Locked: Get Info, or its
// title bar's panel): looked at, not changed, until unlocked
// (Controller::write_guard_; the app asks: Unlock, Duplicate, Cancel).
inline constexpr Message kProjectLocked{
    "core.project_locked",
    "“{name}” is locked: unlock it to change it, or duplicate it."};
// Locked with changes not saved: they could never be.
// The project's own composition asked to go to the Scratch Tray (Gen):
// cleared with the tray, hidden from Assets, left out of a save.
inline constexpr Message kScratchIsProjects{
    "core.scratch_is_projects",
    "The project's own composition stays in the project: it does not go "
    "to the Scratch Tray."};
inline constexpr Message kProjectLockEdited{
    "core.project_lock_edited",
    "“{name}” has changes not saved: save them first, then lock it."};
inline constexpr Message kAgentAtWork{
    "core.agent_at_work",
    "The agent is working on this project: it can be looked at but not "
    "changed until the agent is done, or stopped."};
// A second agent with the editor's tools on one project: one changes it
// at a time (AgentRequest::skills).
inline constexpr Message kAgentOneEditor{
    "core.agent_one_editor",
    "Another chat has Valtz's tools on this project: one agent at a time "
    "may change it. Chat here with Look and Add, or without tools."};
inline constexpr Message kAgentStepNotWaiting{
    "core.agent_step_not_waiting",
    "That step is not waiting for your word any more."};
inline constexpr Message kAgentTooManyTurns{
    "core.agent_too_many_turns",
    "It took {turns} turns without finishing: say “go on” to let it "
    "continue."};
inline constexpr Message kAgentNoKey{
    "core.agent_no_key",
    "No API key for {provider} is kept: add one in Settings › Agentic "
    "Helper."};
inline constexpr Message kAgentNoCloudModel{
    "core.agent_no_cloud_model",
    "Name the cloud model in Settings › Agentic Helper."};
inline constexpr Message kAgentCloudUnreachable{
    "core.agent_cloud_unreachable", "{url} could not be reached: {why}"};
inline constexpr Message kAgentCloudRefused{
    "core.agent_cloud_refused",
    "{provider} refused the request (HTTP {status}): {why}"};
inline constexpr Message kAgentCloudError{
    "core.agent_cloud_error", "{provider} stopped with an error: {why}"};
inline constexpr Message kAgentKeychain{
    "core.agent_keychain", "The Keychain did not keep the key ({status})."};
inline constexpr Message kAgentContextFull{
    "core.agent_context_full",
    "The conversation does not fit the helper's context of {tokens} "
    "tokens."};
inline constexpr Message kNoAssistantModel{
    "core.no_assistant_model", "No assistant model fits this Mac."};
inline constexpr Message kNotAnAssistant{
    "core.not_an_assistant", "{model} is not an agentic helper."};
inline constexpr Message kNotAMicroAgent{
    "core.not_a_micro_agent", "{model} is not a micro agent."};
inline constexpr Message kNoMicroAgent{
    "core.no_micro_agent",
    "No micro agent is here: download LFM3-VL 2B in Settings › "
    "Capabilities, or turn the Micro Agent on in Settings › Agentic "
    "Helper."};
inline constexpr Message kModelCannotEdit{
    "core.model_cannot_edit", "{model} cannot edit images."};
inline constexpr Message kNoEditModel{
    "core.no_edit_model", "No image-editing model is installed."};
inline constexpr Message kEditNeedsReference{
    "core.edit_needs_reference", "An edit needs a reference picture."};
inline constexpr Message kNoImageModel{
    "core.no_image_model", "No image model is selected."};
inline constexpr Message kNoVideoModel{
    "core.no_video_model", "No video model is installed."};
inline constexpr Message kNoAudioModel{
    "core.no_audio_model", "No audio model is installed."};
inline constexpr Message kSongNeedsLyrics{
    "core.song_needs_lyrics",
    "{model} sings lyrics, and this prompt has none: write them after "
    "the description, under [Verse] and [Chorus] headers -- for music "
    "without words, the headers alone ([Intro], [Instrumental], "
    "[Outro])."};
inline constexpr Message kSongNeedsStyle{
    "core.song_needs_style",
    "{model} writes a song from its description, and this prompt has "
    "none: describe the music first -- its genre, mood, instruments and "
    "voice -- then the lyrics under [Verse] and [Chorus] headers, or "
    "none for an instrumental."};
inline constexpr Message kNoSpeechModel{
    "core.no_speech_model",
    "No speech model is ready: Drama 3, or MOSS-TTS and its audio "
    "tokenizer, are needed."};
inline constexpr Message kVoiceKind{
    "core.voice_kind",
    "{name} cannot be a voice: speech clones a sound, or a clip's sound."};
inline constexpr Message kVoiceNeedsWords{
    "core.voice_needs_words",
    "Drama 3 clones {name} from its sound and the words said in it, and "
    "nothing here can hear them: download Qwen3-ASR (Settings › "
    "Capabilities › Listening), or transcribe {name} first."};
inline constexpr Message kVoiceNoSpeech{
    "core.voice_no_speech",
    "No speech was heard in {name}: Drama 3 clones a voice from words "
    "said in it."};
inline constexpr Message kHeldInputFailed{
    "core.held_input_failed",
    "{name} was not made, and this needed it."};
inline constexpr Message kQuantizeNeedsSource{
    "core.quantize_needs_source",
    "{source} is needed first: {model} is quantized from it."};
inline constexpr Message kCaptureNeedsSound{
    "core.capture_needs_sound",
    "Sound is recorded into a composition of sound alone."};
inline constexpr Message kVoiceOverNeedsTime{
    "core.voice_over_needs_time",
    "A voice-over is recorded onto a timeline or a composition of sound."};
inline constexpr Message kCaptureRunning{
    "core.capture_running", "A recording is running already."};
inline constexpr Message kNoCapture{
    "core.no_capture", "No recording is running."};
inline constexpr Message kRateNeedsTimeline{
    "core.rate_needs_timeline",
    "Only a timeline of pictures has a frame rate to set."};
inline constexpr Message kRateOutOfRange{
    "core.rate_out_of_range",
    "{rate} fps is not a frame rate a timeline can run at (1 to 240)."};
inline constexpr Message kOutputColorUnknown{
    "core.output_color_unknown", "{color} is not an output colour space."};
inline constexpr Message kIntermediateUnknown{
    "core.intermediate_unknown",
    "{format} is not an intermediate format: ProRes 4444 XQ, 4444, 422 HQ, "
    "422 or HEVC."};
inline constexpr Message kNoCamera{
    "core.no_camera", "The camera is not on, or not recording."};
inline constexpr Message kSizeTooLarge{
    "core.size_too_large",
    "{model} makes pictures up to {edge} pixels a side, not {size}."};
inline constexpr Message kBatchNotForModel{
    "core.batch_not_for_model",
    "{model} makes one picture at a time: no batch."};
inline constexpr Message kBatchHereOnly{
    "core.batch_here_only",
    "A batch runs on this Mac: start it with This Mac Only."};
inline constexpr Message kNotQuantizable{
    "core.not_quantizable", "{model} is not made by quantizing."};
// A model's files checked (models/model-check.h): a link, a compressed
// copy, or what is installed.
inline constexpr Message kCheckConfirmed{
    "core.check_confirmed",
    "This is {model} ({identity}): {size}, every weight file whole."};
inline constexpr Message kCheckWhole{
    "core.check_whole",
    "Its weight files ({size}) are whole, but Valtz has nothing to tell "
    "{model}'s apart by."};
inline constexpr Message kCheckUnconfirmed{
    "core.check_unconfirmed",
    "Valtz cannot tell that this is {model}: {path} is not laid out as its "
    "download is ({wanted}). It is used as it is."};
inline constexpr Message kCheckNotThere{
    "core.check_not_there",
    "{path} does not hold {model}: no {wanted} in it, nor in the folders "
    "inside it."};
inline constexpr Message kCheckWrongModel{
    "core.check_wrong_model",
    "{path} holds {found}, not {model} ({wanted})."};
inline constexpr Message kCheckWrongPart{
    "core.check_wrong_part", "{path} is {found}, not {model}."};
inline constexpr Message kCheckWrongTensors{
    "core.check_wrong_tensors",
    "{file} is not {model}: none of its tensors is named as {model}'s are "
    "({wanted})."};
inline constexpr Message kCheckNoWeights{
    "core.check_no_weights", "{path} holds no model weights."};
inline constexpr Message kCheckCutShort{
    "core.check_cut_short",
    "{file} is cut short -- {have} of {want}: an unfinished download or "
    "copy."};
inline constexpr Message kCheckUnreadable{
    "core.check_unreadable", "{file} cannot be read as a {format} file."};
inline constexpr Message kCheckPartsMissing{
    "core.check_parts_missing",
    "{count} of the parts {index} lists are not there: {files}."};
inline constexpr Message kCheckTensorsMissing{
    "core.check_tensors_missing",
    "{count} of the tensors {index} lists are in none of its parts: the "
    "parts are from different versions."};
inline constexpr Message kCheckComponentMissing{
    "core.check_component_missing",
    "{path} has no {component} folder, which its pipeline lists."};
inline constexpr Message kCheckFileMissing{
    "core.check_file_missing", "{file} is not in {path}."};
inline constexpr Message kCheckUnfinished{
    "core.check_unfinished",
    "{path} holds an unfinished download: {file}."};
inline constexpr Message kCheckSeveral{
    "core.check_several",
    "{path} holds {count} copies of {model}: choose one of them -- {paths}."};
inline constexpr Message kCheckFoundInside{
    "core.check_found_inside",
    "Found {model} in {path}, inside the folder chosen."};
inline constexpr Message kCheckFoundAbove{
    "core.check_found_above",
    "Found {model} in {path}, the folder the one chosen is part of."};
// A Draw Things checkpoint offered for a part of a model (models/
// drawthings.h).
inline constexpr Message kCheckDrawThingsDit{
    "core.check_drawthings_dit",
    "{file} is {model}'s DiT as Draw Things keeps it ({size}, whole): it "
    "runs in place of the model's own DiT."};
inline constexpr Message kCheckDrawThingsEncoder{
    "core.check_drawthings_encoder",
    "{file} is {model}'s text encoder as Draw Things keeps it ({size}, "
    "whole): it runs in place of the model's own text encoder."};
inline constexpr Message kCheckDrawThingsVae{
    "core.check_drawthings_vae",
    "{file} is {model}'s VAE as Draw Things keeps it ({size}, whole): it "
    "runs in place of the model's own VAE."};
inline constexpr Message kCheckPartFrom{
    "core.check_part_from",
    "Its {component} is {part}'s, used from {path}."};
inline constexpr Message kCheckComfyDit{
    "core.check_comfy_dit",
    "{file} is {model}'s DiT, a ComfyUI file ({size})."};
inline constexpr Message kCheckComfyPart{
    "core.check_comfy_part",
    "{file} is {part}, a ComfyUI file ({size})."};
inline constexpr Message kCheckComfyAlso{
    "core.check_comfy_also",
    "{file} is used; also there: {files}."};
inline constexpr Message kCheckComfyPartMissing{
    "core.check_comfy_part_missing",
    "{model} needs {part}, which the ComfyUI folder does not hold and is "
    "not here: download it from Models."};
inline constexpr Message kCheckComfyNoDit{
    "core.check_comfy_no_dit",
    "{path} holds no DiT of {model}: only another release's ({files})."};
inline constexpr Message kCheckDrawThingsConfigs{
    "core.check_drawthings_configs",
    "Draw Things' files hold no configs or tokenizer: those come from "
    "{model}'s own files."};
inline constexpr Message kCheckDrawThingsTextureFix{
    "core.check_drawthings_texture_fix",
    "Draw Things' Qwen-Image 2.1 VAE is madebyollin's texture-fix "
    "fine-tune, not Qwen's own: pictures decode a little differently."};
inline constexpr Message kCheckDrawThingsEightBit{
    "core.check_drawthings_eight_bit",
    "Its weights are 8-bit: Tune's int8 tier Per Token, Unrotated runs "
    "them as they are stored; the other tiers convert them as it loads."};
inline constexpr Message kCheckDrawThingsNotForModel{
    "core.check_drawthings_not_for_model",
    "{model} cannot run from a Draw Things checkpoint yet."};
inline constexpr Message kCheckDrawThingsOther{
    "core.check_drawthings_other",
    "{file} is a Draw Things checkpoint of nothing Valtz runs from one "
    "(Qwen-Image 2.1's and MiniMax H3's DiTs, text encoders and VAEs)."};
inline constexpr Message kCheckDrawThingsWrong{
    "core.check_drawthings_wrong",
    "{file} is Draw Things' {found}, not {model}'s."};
inline constexpr Message kCheckDrawThingsRelease{
    "core.check_drawthings_release",
    "{file} is named as another release than {model} (\"{word}\")."};
inline constexpr Message kCheckDrawThingsUnnamed{
    "core.check_drawthings_unnamed",
    "{file} is not named as {model}'s (\"{word}\"): its tensors say the "
    "family, not the release, so its name has to."};
inline constexpr Message kCheckDrawThingsAmbiguous{
    "core.check_drawthings_ambiguous",
    "{paths} are each the same part of {model}: none of them is linked. "
    "Choose the one to use as a file."};
inline constexpr Message kCheckDrawThingsRotated{
    "core.check_drawthings_rotated",
    "{file} keeps its 8-bit weights rotated, a Draw Things layout the "
    "engine does not read yet."};
inline constexpr Message kCheckDrawThingsUnread{
    "core.check_drawthings_unread",
    "{file} stores {tensor} in a form the engine does not read."};
inline constexpr Message kCheckDrawThingsNeedsModel{
    "core.check_drawthings_needs_model",
    "{model} is not here yet: download or link it for its configs and "
    "tokenizer, which Draw Things' files do not hold. Until then it does "
    "not run."};
// A download replaced by a smaller copy of itself (DESIGN §8b).
inline constexpr Message kNotCompressible{
    "core.not_compressible", "{model} cannot be compressed."};
inline constexpr Message kCompressBits{
    "core.compress_bits", "A model is compressed to 8 or 4 bits."};
inline constexpr Message kCompressBitsFor{
    "core.compress_bits_for",
    "{model} is compressed to {bits} bits only."};
inline constexpr Message kAlreadyCompressed{
    "core.already_compressed",
    "{model} is compressed already ({bits}-bit): download it again to "
    "compress it otherwise."};
inline constexpr Message kCompressNotOurs{
    "core.compress_not_ours",
    "{model} is used from {path}, which Valtz did not download: Valtz "
    "compresses only its own downloads, which the copy replaces."};
inline constexpr Message kCompressNoRoom{
    "core.compress_no_room",
    "Compressing {model} needs {need} free while both copies are on disk; "
    "{free} is."};
inline constexpr Message kCompressBadCopy{
    "core.compress_bad_copy",
    "The compressed copy of {model} did not pass its check, so the "
    "download was kept: {why}"};
inline constexpr Message kCompressedBesideOriginal{
    "core.compressed_beside_original",
    "{model} already has a copy at {bits} bits beside its original: keep "
    "one of the two first."};
inline constexpr Message kNotBothKept{
    "core.not_both_kept",
    "{model} has no compressed copy kept beside its original."};
inline constexpr Message kOriginalShared{
    "core.original_shared",
    "The original of {model} is not deleted: {other}'s files are in its "
    "folder."};
inline constexpr Message kWeightsBusy{
    "core.weights_busy",
    "The weights of {model} are not deleted while tasks are under way: "
    "try again once they have ended."};
inline constexpr Message kNoReferenceModel{
    "core.no_reference_model",
    "No video model that reads references is installed."};
inline constexpr Message kVideoFirstOrReferences{
    "core.video_first_or_references",
    "A clip opens on a picture or reads references, not both."};
inline constexpr Message kKeyframesBesideReferences{
    "core.keyframes_beside_references",
    "{model} keeps the picture a clip ends on, or the clip it "
    "continues, beside references only on a newer engine: update Valtz."};
inline constexpr Message kAudioGuideNotForModel{
    "core.audio_guide_not_for_model",
    "{model} does not make a clip to a sound."};
inline constexpr Message kAudioGuideNeedsSound{
    "core.audio_guide_needs_sound",
    "“{name}” has no sound to make the clip to."};
inline constexpr Message kAudioGuideWithContinue{
    "core.audio_guide_with_continue",
    "A clip continued through its end keeps that clip's sound: it is "
    "not made to another one too."};
// A clip that FOLLOWS A CONTROL CLIP (MiniMax H3's ControlNet, DESIGN
// §4e): an edge map, a depth map, a pose -- FL2VA's words alone beside it.
inline constexpr Message kControlNotForModel{
    "core.control_not_for_model",
    "{model} does not follow a control clip."};
inline constexpr Message kControlNeedsClip{
    "core.control_needs_clip",
    "“{name}” is not a clip: a control is a clip (an edge map, a depth "
    "map, a pose)."};
inline constexpr Message kControlAlone{
    "core.control_alone",
    "On this engine a clip that follows a control clip is made from "
    "words alone: no first or last frame, reference, sound or "
    "continuation beside it. Update Valtz to use them together."};
inline constexpr Message kSeveralControls{
    "core.several_controls",
    "On this engine a clip follows one control clip at a time. Update "
    "Valtz to follow several together (a depth and a pose)."};
// PICTURES PINNED at frames of a clip (GenerateVideoRequest::pins).
inline constexpr Message kTwoPassEngine{
    "core.two_pass_engine",
    "Two passes need a newer engine: update Valtz."};
inline constexpr Message kTwoPassContinues{
    "core.two_pass_continues",
    "Two passes do not continue a clip: the end it kept is the clip's size, "
    "not a draft's. Turn Two Passes off in Custom."};
inline constexpr Message kSplitTwoPass{
    "core.split_two_pass",
    "Made whole: a clip's two passes run on one Mac."};
inline constexpr Message kPinsNeedEngine{
    "core.pins_need_engine",
    "On this engine a clip is not held to pictures at its frames. Update "
    "Valtz."};
inline constexpr Message kPinsNotForModel{
    "core.pins_not_for_model",
    "{model} does not hold a clip to pictures at its frames. Choose "
    "MiniMax H3."};
inline constexpr Message kPinNeedsPicture{
    "core.pin_needs_picture", "Only a picture is pinned at a frame: {name} "
    "is none."};
inline constexpr Message kPinOutside{
    "core.pin_outside",
    "{name} is pinned at frame {frame}, past the clip's last, {last}."};
inline constexpr Message kPinTwice{
    "core.pin_twice", "Two pictures are pinned at frame {frame}."};
inline constexpr Message kPinsTooMany{
    "core.pins_too_many", "{model} holds at most {count} pinned pictures."};
inline constexpr Message kPinsWithOption{
    "core.pins_with_option",
    "{option} makes a clip without pinned pictures: turn it off in "
    "Tune."};
inline constexpr Message kSplitPins{
    "core.split_pins",
    "Made whole: the paired Mac's vpipe does not pin pictures or hold a "
    "soundtrack -- update it."};
inline constexpr Message kSplitSpark{
    "core.split_spark",
    "Made whole: a vpipe on one of the two Macs does not split a clip with "
    "Spark-Attn -- update both."};
inline constexpr Message kSplitAttentionMap{
    "core.split_attention_map",
    "Made whole: a vpipe on one of the two Macs does not split a clip with "
    "an attention map -- update both."};
// A VIDEO TOKEN ATTENTION MAP (assist/attention-map.h; vpipe's
// minimax-h3-video-attention/1).
inline constexpr Message kAttentionMapEmpty{
    "core.attention_map_empty",
    "The attention map has fewer than two chunks inside the clip."};
inline constexpr Message kAttentionGroupShort{
    "core.attention_group_short",
    "Part {n} of the attention map (from frame {frame}) is too short for "
    "the clip's frames: make it longer, or take fewer chunks."};
inline constexpr Message kAttentionMapNotForModel{
    "core.attention_map_not_for_model",
    "{model} takes no attention map: MiniMax H3 FL2VA and Ref2VA do."};
inline constexpr Message kAttentionMapNeedsEngine{
    "core.attention_map_needs_engine",
    "This engine has no attention map for MiniMax H3. Update Valtz to make "
    "a clip in chunks in one pass."};
inline constexpr Message kAttentionMapWithOption{
    "core.attention_map_with_option",
    "{option} replaces the attention an attention map shapes: turn one of "
    "them off."};
inline constexpr Message kPixelDraftEngine{
    "core.pixel_draft_engine",
    "On this engine DWD UltraFrame's draft is enlarged by its latent "
    "upscaler alone. Update Valtz to enlarge its frames."};
inline constexpr Message kControlStrengths{
    "core.control_strengths",
    "Give a strength for each of the {count} control clips, or none: "
    "then Custom's ControlNet strength is shared between them."};
inline constexpr Message kControlNotInstalled{
    "core.control_not_installed",
    "{model} is not downloaded: get it in Settings › Capabilities › "
    "MiniMax H3."};
inline constexpr Message kControlNeedsEngine{
    "core.control_needs_engine",
    "{model} follows a control clip only on a newer engine: update "
    "Valtz."};
inline constexpr Message kInpaintNeedsMask{
    "core.inpaint_needs_mask",
    "A clip to inpaint needs a mask: a clip or picture white where it is "
    "made again, or a mask drawn over it."};
inline constexpr Message kInpaintNeedsClip{
    "core.inpaint_needs_clip",
    "Which clip does “{name}” mask? Put the clip to inpaint in the row, "
    "or draw the mask over it (Make Inpaint Mask)."};
inline constexpr Message kInpaintMaskKind{
    "core.inpaint_mask_kind",
    "“{name}” is no mask: a mask is a clip, a picture, a markup or a "
    "timeline."};
inline constexpr Message kInpaintOnePass{
    "core.inpaint_one_pass",
    "An inpainted clip is made in one pass: a high-res pass would redraw "
    "what the mask keeps."};
inline constexpr Message kControlWithOption{
    "core.control_with_option",
    "{option} does not run with a control clip: turn it off in Custom."};
// Vidu S3 (DESIGN §4y): what each task makes its clip of.
inline constexpr Message kViduNeedsPicture{
    "core.vidu_needs_picture",
    "{model} makes a picture speak: put the picture in the prompt's row."};
inline constexpr Message kViduNeedsSound{
    "core.vidu_needs_sound",
    "{model} needs what the picture says: put a sound, or a clip with "
    "sound, in the prompt's row."};
inline constexpr Message kViduSoundTooShort{
    "core.vidu_sound_too_short",
    "“{name}” is shorter than half a second: {model} makes a clip as long "
    "as its sound, in half seconds."};
inline constexpr Message kViduNeedsClip{
    "core.vidu_needs_clip",
    "{model} edits a clip: put the clip in the prompt's row."};
inline constexpr Message kViduNotContinued{
    "core.vidu_not_continued",
    "{model} does not continue a clip: choose MiniMax H3 to continue it."};
inline constexpr Message kViduNeedsEngine{
    "core.vidu_needs_engine",
    "{model} needs a newer engine: update Valtz."};
inline constexpr Message kContinueThroughNotForModel{
    "core.continue_through_not_for_model",
    "{model} does not continue a clip through its end: choose MiniMax "
    "H3 FL2VA or Ref2VA."};
inline constexpr Message kVideoReferencesNeedPicture{
    "core.video_references_need_picture",
    "A clip's references need a picture or a clip besides sounds."};
inline constexpr Message kVideoTooManyReferences{
    "core.video_too_many_references",
    "A clip reads at most {pictures} pictures, {clips} clips and "
    "{sounds} sounds, {total} in all."};
inline constexpr Message kVideoReferenceKind{
    "core.video_reference_kind",
    "{name} cannot be a reference: a clip reads pictures, clips and "
    "sounds."};
inline constexpr Message kContinueNeedsClip{
    "core.continue_needs_clip",
    "Only a clip can be continued."};
inline constexpr Message kNoKeptLatents{
    "core.no_kept_latents",
    "{clip} kept no latents to continue from: make clips with Latents › "
    "Keep for continuing on, or continue it from its picture and sound."};
inline constexpr Message kLatentsNoPort{
    "core.latents_no_port",
    "With this many references, the latents {clip} kept have no port "
    "left: take a reference out, or continue it from its picture and "
    "sound."};
inline constexpr Message kLatentsDoNotFit{
    "core.latents_do_not_fit",
    "The latents {clip} kept do not cover this end of it: continue it "
    "from its picture and sound."};
inline constexpr Message kInterpolateKind{
    "core.interpolate_kind",
    "Only a clip's frames can be interpolated."};
inline constexpr Message kInterpolateFlattenFirst{
    "core.interpolate_flatten_first",
    "\"{name}\" is a composition: flatten the layer first (its menu's "
    "Flatten), then interpolate the clip it makes."};
inline constexpr Message kNoInterpolator{
    "core.no_interpolator",
    "No frame interpolation model is here: get RIFE in Settings › "
    "Capabilities › Frame Interpolation."};
inline constexpr Message kGuideKind{
    "core.guide_kind",
    "A guide is extracted from a picture or a clip: \"{name}\" is "
    "neither."};
inline constexpr Message kNoDepthModel{
    "core.no_depth_model",
    "No depth model is here: get Depth Pro 2 in Settings › Capabilities "
    "› Depth Estimation."};
inline constexpr Message kNoPoseModel{
    "core.no_pose_model",
    "No pose model is here: get Sapiens or RTMW, and the person detector "
    "beside it, in Settings › Capabilities › Pose Estimation."};
inline constexpr Message kNoNormalModel{
    "core.no_normal_model",
    "No surface-normal model is here for people's clay: get Sapiens 2 "
    "Normal in Settings › Capabilities › Surface Normals, or make the "
    "scene's clay from its depth alone."};
inline constexpr Message kClayNeedsEngine{
    "core.clay_needs_engine",
    "This engine draws no clay model: update Valtz for a newer one."};
inline constexpr Message kNoPoseDetector{
    "core.no_pose_detector",
    "{model} finds people with the YOLOX person detector: get it in "
    "Settings › Capabilities › Pose Estimation."};
inline constexpr Message kMirrorNeedsTwins{
    "core.mirror_needs_twins",
    "{model}'s keypoints have no mirror twins Valtz holds: a mirror's two "
    "readouts are read as one with RTMW or Sapiens 2."};
inline constexpr Message kEdgesNeedEngine{
    "core.edges_need_engine",
    "This engine has no edge detector (vpipe's edge-detect): update "
    "Valtz for a newer vpipe to extract edges."};
inline constexpr Message kInterpolateNothing{
    "core.interpolate_nothing",
    "\"{name}\" already has the frames its timeline shows ({fps} a "
    "second): nothing to make. Slow it down, or ask for a rate."};
inline constexpr Message kCleanGuideNeedsLatents{
    "core.clean_guide_needs_latents",
    "A continuation is cleaned through the end of a clip that kept its "
    "latents: continue it through its end, from them."};
inline constexpr Message kCleanGuideNoModel{
    "core.clean_guide_no_model",
    "Cleaning a continuation needs {models} to restore its frames: get "
    "one in Settings › Capabilities."};
inline constexpr Message kGrabNeedsClip{
    "core.grab_needs_clip",
    "A frame can only be grabbed from a clip."};
inline constexpr Message kVideoStartsFromPicture{
    "core.video_starts_from_picture",
    "A clip can start from a picture only."};
inline constexpr Message kVideoEndsOnPicture{
    "core.video_ends_on_picture",
    "A clip can end only on a picture, and only with a model that ends "
    "on one, such as MiniMax H3 FL2VA."};
inline constexpr Message kSourceNotBuilt{
    "core.source_not_built", "Imported assets are not built."};
inline constexpr Message kRecipeModelUnknown{
    "core.recipe_model_unknown",
    "This asset was made with {model}, which this version of Valtz does "
    "not know."};
inline constexpr Message kEngineCannotRun{
    "core.engine_cannot_run", "The engine cannot run {operation}."};
inline constexpr Message kImportFailedSome{
    "core.import_failed_some",
    "{failed} of {total} files could not be imported."};
// A Matroska or AVI file (an .mkv, .webm, .avi): read by copying its
// streams into a QuickTime file first (vpipe's media-remux), which an
// engine without it cannot; or copied, and macOS cannot decode them.
inline constexpr Message kImportNeedsRemux{
    "core.import_needs_remux",
    "{name} cannot be imported: its {container} streams are read by "
    "copying them into a QuickTime file, which needs a newer engine."};
inline constexpr Message kImportNotCopied{
    "core.import_not_copied",
    "{name} cannot be imported: its streams could not be copied out of "
    "the {container} file ({why})."};
inline constexpr Message kImportNotDecodable{
    "core.import_not_decodable",
    "{name} cannot be imported: its streams were copied out of the "
    "{container} file, but macOS cannot decode them ({why})."};
inline constexpr Message kEnhanceUnreadable{
    "core.enhance_unreadable",
    "The assistant's answer could not be read. Try again."};
// Its answer stopped by vpipe before it was whole: at its budget (its
// reasoning ran long), or at the end of its context.
inline constexpr Message kEnhanceCutAtBudget{
    "core.enhance_cut_at_budget",
    "The assistant's answer was cut off at its limit of {tokens} tokens. "
    "Try again, or turn its thinking down in Settings › Agentic Helper."};
inline constexpr Message kEnhanceCutAtContext{
    "core.enhance_cut_at_context",
    "The assistant's answer was cut off at the end of its context of "
    "{tokens} tokens. Shorten the request, or give the assistant more "
    "context in Settings › Agentic Helper."};
// Refused before it runs: the request and the least of its answer do not
// fit the helper's context.
inline constexpr Message kHelperPromptTooLong{
    "core.helper_prompt_too_long",
    "This request is too long for the assistant: about {tokens} tokens "
    "and its answer do not fit its context of {context}. Shorten it, or "
    "give the assistant more context in Settings › Agentic Helper."};
inline constexpr Message kExportFormatUnknown{
    "core.export_format_unknown", "Valtz cannot export to {format}."};
inline constexpr Message kExportEncodingInvalid{
    "core.export_encoding_invalid",
    "{format} cannot be written with those settings: {why}."};
inline constexpr Message kExportNeedsPicture{
    "core.export_needs_picture", "{format} is a format for pictures."};
inline constexpr Message kExportNeedsVideo{
    "core.export_needs_video", "{format} is a format for videos."};
inline constexpr Message kExportNeedsSound{
    "core.export_needs_sound", "{format} is a format for sounds."};
inline constexpr Message kExportNotSaved{
    "core.export_not_saved", "The export could not be saved to {path}."};
inline constexpr Message kLocationNotWritable{
    "core.location_not_writable", "Valtz cannot write in {path}."};
inline constexpr Message kLocationNested{
    "core.location_nested",
    "{path} is inside the folder it would replace, or holds it: choose "
    "another folder."};
inline constexpr Message kModelsBusy{
    "core.models_busy",
    "Wait for the work in progress to finish: the models folder cannot "
    "change while Valtz is working."};
inline constexpr Message kCacheBusy{
    "core.cache_busy",
    "Wait for the work in progress to finish: the cache cannot move while "
    "Valtz is working."};
inline constexpr Message kLocationMoving{
    "core.location_moving",
    "A folder is being moved already: wait for it to finish."};
inline constexpr Message kModelsMoving{
    "core.models_moving",
    "The models are being moved: wait for the move to finish."};
inline constexpr Message kLocationNoRoom{
    "core.location_no_room",
    "{path} has {free} free, and the move needs {need}."};
inline constexpr Message kModelsMoveFailed{
    "core.models_move_failed",
    "The models could not be moved to {path}: {why}"};
inline constexpr Message kSlowModelsNone{
    "core.slow_models_none",
    "Set a slow models folder first: Settings › General › Storage."};
inline constexpr Message kSlowModelsNotThere{
    "core.slow_models_not_there",
    "The slow models folder {path} is not there: connect its drive."};
inline constexpr Message kSlowModelsHoldsModels{
    "core.slow_models_holds_models",
    "{path} still holds models: move them to the models folder first."};
inline constexpr Message kModelNotMovable{
    "core.model_not_movable",
    "{model} is not in Valtz's own folders: a linked model, or one in "
    "vpipe's folders, stays where it is."};
inline constexpr Message kModelInFastAlready{
    "core.model_in_fast_already", "{model} is in the models folder already."};
inline constexpr Message kModelInSlowAlready{
    "core.model_in_slow_already",
    "{model} is in the slow models folder already."};
inline constexpr Message kModelDownloading{
    "core.model_downloading",
    "{model} is downloading: wait for it to finish, or pause it first."};
inline constexpr Message kModelMoveFailed{
    "core.model_move_failed", "{model} could not be moved to {path}: {why}"};
inline constexpr Message kTrimEdgeKeyedSpeed{
    "core.trim_edge_keyed_speed",
    "Its speed changes along it: set its marks in the Trim panel."};
inline constexpr Message kTrimEdgeNeedsTimed{
    "core.trim_edge_needs_timed",
    "Only a clip, a sound or a composition has marks to drag."};
inline constexpr Message kTrainNoModel{
    "core.train_no_model",
    "{model} does not train LoRAs: choose a model the trainer offers."};
inline constexpr Message kTrainModelMissing{
    "core.train_model_missing",
    "{model} is not downloaded: download it in Settings › Capabilities to "
    "train on it."};
inline constexpr Message kTrainNoPictures{
    "core.train_no_pictures",
    "Add pictures to train on: drop files or folders on the trainer."};
inline constexpr Message kTrainNoName{
    "core.train_no_name",
    "Name the LoRA: its name is its file's."};
inline constexpr Message kTrainRunning{
    "core.train_running",
    "{name} is training already."};
inline constexpr Message kTrainNoEncoder{
    "core.train_no_encoder",
    "{model} trains with MiniMax H3's text encoder, which is not here: "
    "download MiniMax H3 FL2VA, Ref2VA or its text encoder in Settings › "
    "Capabilities."};
inline constexpr Message kTrainNoCaptioner{
    "core.train_no_captioner",
    "No model here sees pictures to caption them: choose an Agent model "
    "that sees, or download the micro agent (LFM3-VL 2B), in Settings."};
inline constexpr Message kTrainCaptionFailed{
    "core.train_caption_failed",
    "{model} gave no caption for it: try again, or write it."};
inline constexpr Message kTrainReferenceMissing{
    "core.train_reference_missing",
    "{file}'s reference {reference} is not a file."};
inline constexpr Message kCacheMoveFailed{
    "core.cache_move_failed",
    "The cache could not be moved to {path}: {why}"};
// 3-D compositions (DESIGN §6c).
inline constexpr Message kNotScene{
    "core.not_scene",
    "“{name}” is not a 3-D composition."};
inline constexpr Message kSceneObjectMissing{
    "core.scene_object_missing",
    "“{name}” holds no object {id}."};
inline constexpr Message kSceneSource{
    "core.scene_source",
    "“{name}” cannot go into a 3-D scene: only meshes and Gaussians can."};
inline constexpr Message kSceneParentLoop{
    "core.scene_parent_loop",
    "An object cannot be put under itself or one of its children."};
inline constexpr Message kSceneOpUnknown{
    "core.scene_op_unknown",
    "A 3-D scene has no operation “{op}”."};
inline constexpr Message kSceneExportFormat{
    "core.scene_export_format",
    "A 3-D scene is saved as GLB (meshes, cameras, lights) or PLY "
    "(Gaussians)."};
inline constexpr Message kScenePlyEmpty{
    "core.scene_ply_empty",
    "“{name}” holds no Gaussians to save as a PLY: save it as GLB."};
inline constexpr Message kSceneGlbEmpty{
    "core.scene_glb_empty",
    "“{name}” holds nothing GLB can carry (its Gaussians save as a PLY)."};
inline constexpr Message kTo3DKind{
    "core.to3d_kind",
    "“{name}” cannot be made 3-D: To 3D takes one picture, or a clip for "
    "3-D Gaussians."};
inline constexpr Message kNoSceneModel{
    "core.no_scene_model",
    "3-D Gaussians from a clip need a model that rebuilds a scene from "
    "its frames: download NoPo4D or Depth Anything 3 Giant in Settings › "
    "Capabilities › To 3D."};
inline constexpr Message kMovingNeedsClip{
    "core.moving_needs_clip",
    "{model} makes moving 3-D Gaussians from a clip; {name} is a "
    "picture."};
inline constexpr Message kPictureOnlyModel{
    "core.picture_only_model",
    "{model} makes one picture's 3-D cloud; {name} is a clip: use Depth "
    "Anything 3 Giant or NoPo4D for a clip."};
inline constexpr Message kNoMeshModel{
    "core.no_mesh_model",
    "No model here makes a mesh from a picture: download TRELLIS.2 in "
    "Settings › Capabilities › To 3D."};
inline constexpr Message kNoGaussiansModel{
    "core.no_gaussians_model",
    "No model here makes 3-D Gaussians from a picture: download "
    "TripoSplat in Settings › Capabilities › To 3D."};
inline constexpr Message kNoCleanUpModel{
    "core.no_clean_up_model",
    "Cleaning the picture up first needs Qwen-Image 2.1 (or its Turbo): "
    "download one, or make it 3-D without cleaning up."};
inline constexpr Message kNoSubject{
    "core.no_subject",
    "No object stands out in “{name}” to cut out: try Clean Up First, or "
    "a picture with its background already removed."};
inline constexpr Message kNoTransparency{
    "core.no_transparency",
    "{model} makes no transparent background: Qwen-Image 2.1 (or its "
    "Turbo) does."};
inline constexpr Message kSceneFileUnreadable{
    "core.scene_file_unreadable",
    "“{name}” cannot be read as 3-D: {why}"};

}  // namespace msg

// Every Message above, for the catalog check.
std::span<const Message> all_messages();

}

#endif
