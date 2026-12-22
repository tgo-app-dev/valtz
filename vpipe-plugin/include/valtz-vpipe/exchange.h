// The contract between Valtz and its vpipe plugin, valtz-vpipe.so.
//
// The plugin adds two stages that move data across the boundary through
// vpipe's STAGE COMMANDS (vpipe docs/STAGE-COMMANDS.md), by reference in
// both directions:
//
//   valtz-source  Valtz -> graph. `lease` hands Valtz a writable beat in
//                 the engine's own memory (a Metal shared buffer, so a
//                 GPU writer can fill it too); closing the lease emits it
//                 with no copy. `push` copies a Valtz tensor into a beat,
//                 `emit` sends a JSON beat, `finish` ends the stream.
//   valtz-sink    graph -> Valtz. Every beat that reaches it is queued
//                 and handed out by `next`, IN PLACE: the reply's buffer
//                 is the beat's own bytes, kept alive by the buffer's
//                 owner. A sink has no downstream, so nothing waits on
//                 the caller -- the reply never holds the pipeline, and
//                 the sink never writes or reuses a beat it handed out.
//                 Its bytes stay as replied for as long as any owner
//                 lives: after close, after stop, after unload.
//
// Beside them, valtz-tap (frames counted as they go by, so a host feeds
// by what has come out) and valtz-video-summary (a clip watched by a
// vision-language model, scene by scene) -- stages of Valtz's own that
// need nothing vpipe does not export.
//
// Both sides compile this header -- the plugin declaring and serving the
// commands, Valtz's engine sending them -- so a renamed key is a compile
// error on both sides instead of a silent default on one. It includes
// nothing from vpipe on purpose: it is vocabulary, not API.

#ifndef VALTZ_VPIPE_EXCHANGE_H
#define VALTZ_VPIPE_EXCHANGE_H

namespace valtz::exchange {

// ---- the plugin -----------------------------------------------------------

inline constexpr char kPluginName[] = "valtz";
inline constexpr char kPluginFile[] = "valtz-vpipe.so";

inline constexpr char kSourceType[] = "valtz-source";
inline constexpr char kSinkType[] = "valtz-sink";

// The one buffer every command names.
inline constexpr char kBufData[] = "data";

// ---- valtz-sink ------------------------------------------------------------

// Config. `policy`:
//   queue   keep every beat. At `depth` queued the sink stops reading,
//           so the producer backs up and nothing is lost (results,
//           streamed text, video frames).
//   latest  keep the newest `depth`; an older beat is dropped as a newer
//           one arrives, and the producer never waits (live previews).
// `drain` (default true): at the end of the stream, hand out what is
// queued, and end only once a `next` has been ANSWERED with `eos` -- so a
// reader always learns the end from a reply, never from a refusal by a
// stage that already ended. false: drop the queue and end with the
// input (a graph no host reads).
inline constexpr char kSinkPolicy[] = "policy";
inline constexpr char kSinkPolicyQueue[] = "queue";
inline constexpr char kSinkPolicyLatest[] = "latest";
inline constexpr char kSinkDepth[] = "depth";
inline constexpr char kSinkDrain[] = "drain";

// `next`: the oldest queued beat, waiting for one when the queue is
// empty. Replied with `eos` once the stream has ended and the queue is
// drained. Result keys below; the tensor, if any, is buffer `data`. A
// LIST beat (vpipe's TensorListPayload: an edit's reference latents, one
// a picture) is handed out an ITEM a `next`, in order: kind "list",
// `item` its place, `items` how many, `list_sideband` the list's own,
// the item's tensor as any tensor's; an empty list is one reply, items
// 0. A tensor with no bytes ([0, 96]: no reference rows) comes with its
// type and shape and no buffer.
inline constexpr char kCmdNext[] = "next";
// `stats`: counters, for diagnostics and tests.
inline constexpr char kCmdStats[] = "stats";

// ---- valtz-tap -------------------------------------------------------------
// A passthrough that COUNTS the frames going by -- a [F, C, H, W] tensor
// beat is F of them, any other tensor beat one, anything else none -- so
// the host can feed a graph by what has COME OUT of it (an upscaler
// holding one chunk at a time, DESIGN §4f), and that CUTS the stream at
// `max_frames` (0: never): a beat past it is dropped, not passed. Beats
// go on by reference, never copied; the tap's own port backpressures as
// its consumer does.
inline constexpr char kTapType[] = "valtz-tap";

// A DEPTH MAP drawn as a ControlNet reads one (DESIGN §4e Guides): an
// inverse depth -- f32 [1, H, W] (or [H, W]), 1/m, 0 at infinity, as
// Depth Pro 2's depth-estimate writes it -- to u8 planar grey [3, H, W],
// near white, far black: from a frame's far end to its near end, as MiDaS
// and Depth Anything draw a map, the ends smoothed along a clip (`smooth`:
// a new frame's share). The sideband (its time) goes on with each frame.
inline constexpr char kDepthMapType[] = "valtz-depth-map";
inline constexpr char kDepthMapSmooth[] = "smooth";

// A dancer and their MIRROR read as one (DESIGN §4e Guides, the plugin's
// mirror-pose.h): pose-estimate's records -- vpipe.pose/1, COCO-WholeBody
// or COCO -- in, the same out, a reflection's readout taken out and the
// figure kept (the one facing the camera most of the time) filled from
// it. Its second ports pass the pictures through in step (wired where the
// skeleton is drawn over them): a frame is decided `window` frames ahead,
// the whole clip where they are not wired.
inline constexpr char kMirrorPoseType[] = "valtz-mirror-pose";
inline constexpr char kMirrorPoseWindow[] = "window";
inline constexpr char kMirrorPoseScore[] = "min_keypoint_score";
inline constexpr char kMirrorPoseFit[] = "good_fit";

// Every pose guide's records TIDIED (DESIGN §4e Guides, the plugin's
// pose-tidy.h), right after pose-estimate: each keypoint's score scaled
// onto 0...1 by its model's `score_scale` (RTMW's raw SimCC peaks run
// to ~10, Sapiens' heatmap peaks to ~1: one Confidence for both), and a
// SPRAWLED hand -- its points spread wider than a hand can be, a hidden
// hand guessed -- given scores of 0, so nothing draws it.
inline constexpr char kPoseTidyType[] = "valtz-pose-tidy";
inline constexpr char kPoseTidyScale[] = "score_scale";
inline constexpr char kPoseTidySpread[] = "hand_spread";
inline constexpr char kPoseTidyWeakSpread[] = "weak_hand_spread";
inline constexpr char kPoseTidyWeakShare[] = "weak_hand_share";

// A picture drawn as a 2-D CLAY MODEL (DESIGN §4e Guides, the plugin's
// clay.h): grey matte clay under one light, from surface normals --
// people's from a normal model (vpipe's normal-estimate, Sapiens 2)
// where Vision finds a person, the rest's from a depth model's depth.
// Its ports: the picture (u8 [3, H, W]), the normals, the depth.
inline constexpr char kClayType[] = "valtz-clay";
inline constexpr char kClayLight[] = "light";
inline constexpr char kClayVideo[] = "video";

// The tensor-parallel transport the plugin registers (vpipe's
// generative-models/tensor-parallel.h): a split DiT's partial sums
// between two Macs, over TCP a link each (DESIGN §11c).
inline constexpr char kTpTransport[] = "valtz-tp";
// What the transport has carried in this process, read by the engine
// for the status bar's Fleet popover: the plugin exports a C function of
// this name and type (`dlsym` on the loaded plugin), filling
// {bytes sent, bytes received, channels open}. Counted as each exchange
// completes -- a partial out, the peer's in -- whichever rank this is.
inline constexpr char kTpTrafficSymbol[] = "valtz_tp_traffic";
using TpTrafficFn = void (*)(unsigned long long out[3]);
inline constexpr char kTapMaxFrames[] = "max_frames";
// `wait` {frames} -> replied once that many frames have gone by, or the
// stream ended first (`eos`): {passed, cut, eos}. Never holds the
// pipeline: the reply waits, the beats do not.
inline constexpr char kCmdWait[] = "wait";
inline constexpr char kFrames[] = "frames";
inline constexpr char kPassed[] = "passed";   // uint: frames gone by
inline constexpr char kCut[] = "cut";         // uint: frames dropped
// (`stats`, as the sink's: {passed, cut, eos}.)

// ---- valtz-video-summary ---------------------------------------------------
// A clip SUMMARIZED by a vision-language model (DESIGN §4i), scene by
// scene. Its frames come in as Valtz decodes them -- planar 8-bit RGB
// [3, h, w], sparse and small, each with its time in the clip (sideband
// `pts_us`, vpipe's own key). They are cut into SCENES where the picture
// changes (src/scene-cut.h) or a scene runs `scene_frames` long; each
// scene's frames go through the model as one video, and what it says
// leaves as a beat. At the end of the stream, the clip in a paragraph,
// written from the scenes' words. Port 1 (optional): a sampler-select's
// spec; unwired, greedy.
inline constexpr char kSummaryType[] = "valtz-video-summary";
// Config: the model (as text-chat takes it: its directory, a drafter
// shipped apart, a DFlash drafter and its bits -- the same as the helper's
// chat, so a model kept warm by one is handed to the other), how long it
// stays loaded after (s), its buffers wired as they load, the most it may
// hold (MB, 0 none: vpipe's load_spec::kMemoryLimitMb -- the agent's
// Memory, where it is the agent's model), its experts' cache (MB, 0
// the model's own sizing: load_spec::kExpertCacheMb -- the agent's Expert
// Cache), its n-gram table held in memory (load_spec::kNgramResident --
// the agent's N-gram Table: Flash-Next's, where it fits) and the dtype it
// computes in (bf16; Ternary-Bonsai's f16, its scales' own: the
// catalog's engine.vpipe.compute_dtype).
inline constexpr char kSummaryModel[] = "hf_dir";
inline constexpr char kSummaryMtpModel[] = "mtp_model";
inline constexpr char kSummaryDraftModel[] = "draft_model";
inline constexpr char kSummaryDraftBits[] = "draft_bits";
inline constexpr char kSummaryKeepLoaded[] = "keep_loaded";
inline constexpr char kSummaryWireWeights[] = "wire_weights";
inline constexpr char kSummaryMemoryLimitMb[] = "memory_limit_mb";
inline constexpr char kSummaryExpertCacheMb[] = "expert_cache_mb";
inline constexpr char kSummaryNgramResident[] = "ngram_resident";
inline constexpr char kSummaryComputeDtype[] = "compute_dtype";
// The K/V pages, as the chat sizes them (the cache key: shared only
// alike).
inline constexpr char kSummaryPageTokens[] = "page_tokens";
inline constexpr char kSummaryMaxPages[] = "max_pages";
// What the model is told. `scene_prompt` follows a scene's frames,
// `overall_prompt` the scenes' words; in them {start} {end} (m:ss),
// {every} (seconds between frames), {language} and -- the overall's --
// {scenes} (a line each: "[m:ss-m:ss] words") are filled in.
inline constexpr char kSummaryScenePrompt[] = "scene_prompt";
inline constexpr char kSummaryOverallPrompt[] = "overall_prompt";
inline constexpr char kSummaryLanguage[] = "language";  // "English", ...
inline constexpr char kSummaryEvery[] = "every";        // s between frames
// A scene's frames at most (a longer one goes on in the next, its last
// frame shown again first) and at least (but at the end), and the
// distance that may cut (scene-cut.h).
inline constexpr char kSummarySceneFrames[] = "scene_frames";
inline constexpr char kSummaryMinFrames[] = "min_frames";
// A scene's frames' PIXELS at most, summed (0: none): past it every frame
// of a scene cut at given shots is shrunk alike to fit, as Qwen3-VL's
// video processor sizes a clip (frame-fit.h) -- every frame kept.
inline constexpr char kSummaryScenePixels[] = "scene_pixels";
inline constexpr char kSummaryCutAt[] = "cut_threshold";
// Or CUTS GIVEN (seconds of the clip, in order): a scene a shot, as the
// shot stage found them (DESIGN §4ab) -- the first frame at or past each
// begins the next, whatever the picture and `min_frames` say.
inline constexpr char kSummaryCuts[] = "cuts";
inline constexpr char kSummaryMaxTokens[] = "max_new_tokens";
inline constexpr char kSummaryOverall[] = "overall";    // bool
// Out: a data beat a scene, {kind: "scene", index, start, end (s), frames,
// at_cut (it ended where the picture changed), text}; then, for a clip of
// two scenes or more, one {kind: "overall", text}.
inline constexpr char kSummaryKindScene[] = "scene";
inline constexpr char kSummaryKindOverall[] = "overall";
inline constexpr char kIndex[] = "index";
inline constexpr char kStart[] = "start";
inline constexpr char kEnd[] = "end";
inline constexpr char kAtCut[] = "at_cut";
inline constexpr char kText[] = "text";

// A clip's SHOTS (DESIGN §4ab): where each begins -- a cut, a dissolve,
// a fade -- and how the camera moves in it, from every frame, small
// (planar 8-bit RGB [3, h, w], each with its time: sideband `pts_us`).
// No model: src/shot-detect.h, src/camera-motion.h.
inline constexpr char kShotType[] = "valtz-shot-detect";
// Config: a cut's step at least (0..1; shot-detect.h's `hard`), the
// frames between two boundaries at least, and the optical flow's frame
// width (pixels).
inline constexpr char kShotCutAt[] = "cut_threshold";
inline constexpr char kShotMinFrames[] = "min_shot_frames";
inline constexpr char kShotFlowWidth[] = "flow_width";
// The PICTURE's area of the frame (shares, 0..1; a letterbox's or a
// pillarbox's bars left out): signatures and flow read it alone -- bars
// a third of the frame made every step a third smaller, and subtitles in
// them changed it. Person boxes stay the whole frame's.
inline constexpr char kShotAreaX0[] = "area_x0";
inline constexpr char kShotAreaY0[] = "area_y0";
inline constexpr char kShotAreaX1[] = "area_x1";
inline constexpr char kShotAreaY1[] = "area_y1";
// In (port 1, optional): a person record a frame -- vpipe's person-reid
// (or byte-track's, yolo-detection's): {frame_width, frame_height,
// detections: [{x1, y1, x2, y2, score, class_name, person_id?,
// track_id?}]} -- their boxes left out of the camera's fit, who is in
// each shot told.
// Out: a data beat a shot, {kind: "shot", index, start, end (s),
// first_frame, frames, transition: "start" | "cut" | "dissolve" | "fade"
// | "wipe" | "whip pan" (how it began), transition_frames, strength,
// camera: {words: [...], pan, tilt, zoom, roll, shake, local, parallax,
// measured}, phases: [{start, end, words}] (the camera's, two or more),
// people: [{id, frames, share, at (s), box: [x1, y1, x2, y2] (shares of
// the frame: their largest)}]}; and now and then {kind: "progress",
// end}: how far into the clip it has read.
inline constexpr char kShotKindShot[] = "shot";
inline constexpr char kShotKindProgress[] = "progress";
inline constexpr char kShotFirstFrame[] = "first_frame";
inline constexpr char kShotTransition[] = "transition";
inline constexpr char kShotTransitionFrames[] = "transition_frames";
inline constexpr char kShotStrength[] = "strength";
inline constexpr char kShotCamera[] = "camera";
inline constexpr char kShotPhases[] = "phases";
inline constexpr char kShotPeople[] = "people";

// ---- valtz-source ----------------------------------------------------------

// `lease` {type, shape, sideband?, storage?} -> writable buffer `data`;
// the beat is emitted when the command is closed (dropped if the
// pipeline stops first).
inline constexpr char kCmdLease[] = "lease";
// `push` {sideband?, storage?} + buffer `data` -> a copy emitted as one
// beat, in a Metal shared buffer or -- `storage` "cpu" -- CPU memory (a
// stage reading a beat's CPU bytes alone: H3's generate-video). With no
// buffer, {type, shape} of a tensor with no bytes. With `list` true,
// the tensor is item `item` of a LIST of `items`, pushed in order and
// emitted as one TensorListPayload (its sideband `list_sideband`) once
// all are in -- `items` 0: an empty list, at once.
inline constexpr char kCmdPush[] = "push";
// `emit` {data} -> the JSON value emitted as one data beat.
inline constexpr char kCmdEmit[] = "emit";
// `finish` -> end of stream.
inline constexpr char kCmdFinish[] = "finish";

// ---- argument and result keys -----------------------------------------------

inline constexpr char kEos[] = "eos";            // bool: stream ended
inline constexpr char kSeq[] = "seq";            // uint: 1-based index
inline constexpr char kKind[] = "kind";          // see kKind* below
inline constexpr char kDropped[] = "dropped";    // uint: see below
inline constexpr char kType[] = "type";          // "u8", "f16", ...
inline constexpr char kShape[] = "shape";        // [int]
inline constexpr char kStrides[] = "strides";    // [int] BYTES; [] = C order
inline constexpr char kSideband[] = "sideband";  // the beat's sideband
inline constexpr char kData[] = "data";          // a data beat's value
inline constexpr char kDescribe[] = "describe";  // any other beat's name
inline constexpr char kStorage[] = "storage";    // kStorage* below
// In-process only: the MTL::Buffer* holding the bytes (as an integer)
// and the byte offset of buffer `data` in it; 0 when the bytes are not
// in a Metal buffer. Valid exactly as long as the buffer's owner is.
inline constexpr char kMtlBuffer[] = "mtl_buffer";
inline constexpr char kMtlOffset[] = "mtl_offset";

// `dropped` on a `next` reply: beats the sink dropped (policy `latest`)
// since the previous reply. On `stats`: in total.
inline constexpr char kReceived[] = "received";
inline constexpr char kDelivered[] = "delivered";
inline constexpr char kQueued[] = "queued";

inline constexpr char kKindTensor[] = "tensor";
inline constexpr char kKindData[] = "data";
inline constexpr char kKindList[] = "list";
inline constexpr char kKindOther[] = "other";

// A list beat's item (see `next`, `push`).
inline constexpr char kList[] = "list";                  // bool: a push's
inline constexpr char kItem[] = "item";                  // uint: its place
inline constexpr char kItems[] = "items";                // uint: how many
inline constexpr char kListSideband[] = "list_sideband"; // the list's own

inline constexpr char kStorageCpu[] = "cpu";
inline constexpr char kStorageShared[] = "shared";

}

#endif
