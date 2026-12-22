// Builds vpipe pipeline specs (the JSON `load_pipeline` accepts) for
// Valtz jobs. Wiring follows vpipe's own reference graphs in
// docs/pipelines -- the text-to-image shape is identical across Z-Image,
// Krea-2 and Qwen-Image-2.1; a family's differences live in its
// catalog `engine.vpipe` block (config stage, scheduler, defaults).
//
// Data leaves a graph through `valtz-sink` stages (the valtz-vpipe
// plugin, see host-exchange.h); a BuiltGraph names the ones the engine
// reads.

#ifndef VALTZ_ENGINE_VPIPE_GRAPH_BUILDER_H
#define VALTZ_ENGINE_VPIPE_GRAPH_BUILDER_H

#include "valtz/base/hash.h"
#include "valtz/base/json.h"
#include "valtz/base/result.h"
#include "valtz/engine/engine.h"
#include "valtz/media/adjust.h"
#include "valtz/media/keyframes.h"
#include "valtz/media/model-input.h"
#include "valtz/media/movie.h"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace valtz::engine::vp {

// A picture an edit draws on (or a clip opens on), and the size it
// DISPLAYS at (EXIF orientation applied) -- measured by the engine, so
// the builder stays free of file I/O. The BASE is the picture being
// edited (first when present); the others are plain REFERENCES --
// components to draw from. An edit may have no base: then it composes
// from the references.
struct RefImage {
  std::filesystem::path path;
  media::PixelSize      size;
  bool                  has_alpha = false;
  bool                  base = false;
  // Its bytes' hash (the job input's): what a kept encoding of it is
  // named by. Zero: not known, nothing made from it is kept.
  ContentHash           hash = {};
};

// A window of a LATENT a clip kept when it was made (MiniMax H3's,
// DESIGN §4e): a save-tensor file of generate-video's `latent` or
// `audio_latent` oport, read back by vpipe's load-tensor -- `count` of
// its time axis (1 a video latent's [z, T, h, w], 2 an audio latent's
// [2, channels, n]) from `start`. Its file's hash names it in a kept
// encoding's key. Empty path: none.
struct LatentWindow {
  std::filesystem::path path;
  std::int64_t          start = 0;
  std::int64_t          count = 0;
  ContentHash           hash = {};
  bool empty() const { return path.empty(); }
};

// A clip's REFERENCE (MiniMax H3 Ref2VA; DESIGN §4e), in the order the
// model reads it: read WHOLE by its file (vpipe's `references` list: a
// picture, a sound) or a SPAN on a reference port (a clip, a trimmed
// sound, a clip's tail) -- cut exactly by vpipe's own stages, from the
// file: load-video, video-to-rgb, temporal-slice and temporal-stack for
// the picture; load-audio, audio-to-pcm at the audio VAE's 32 kHz and
// temporal-stack for the sound, attached to its clip.
struct RefMedia {
  std::filesystem::path path;
  std::string           kind;          // "image" | "video" | "audio"
  bool                  list = true;   // else a span on a port
  bool                  audio = false; // a clip's own sound, attached
  // The clip continued (input role "continue"): what the new clip's
  // seam is matched to.
  bool                  continues = false;
  // Kept whole: not cut to the clip's length by the encoder, which cuts
  // every other clip and sound (its `whole_references`).
  bool                  whole = false;
  int                   width = 0;     // a clip's frame
  int                   height = 0;
  double                fps = 24;
  // A clip's frames [first, first + count); count -1: to its end.
  std::int64_t          first = 0;
  std::int64_t          count = -1;
  // The sound's span, seconds (duration 0: to its end) -- a clip's, its
  // frames'; a sound's, its trim.
  double                start_s = 0;
  double                duration_s = 0;
  ContentHash           hash = {};     // as RefImage's
  // The clip continued, CARRIED: its tail's own latents, kept when it
  // was made, on ports of their own after its pixels -- the video rows
  // folded onto the clip (`latent`, `attach`), whose pixels still feed
  // the encoder's vision tower; the soundtrack's rows in place of its
  // sound (no PCM port then). The VAE round trip skipped either way.
  LatentWindow          latent;
  LatentWindow          audio_latent;
  // A RefMod's MEMBER (DESIGN §4s): `latent` is the whole of its latent,
  // written out for load-tensor (a visual one [24, T, h, w], a sound
  // [2, 32, T]); `kind` the member's. A visual one is DECODED for the
  // vision tower -- the encoder names a picture or a clip by what the
  // tower reads -- on a port of its own, its latent attached after it,
  // so the DiT reads the RefMod's rows and the VAE is skipped; a sound is
  // an audio reference of its own. Kept whole.
  bool                  refmod = false;
  // Given to the video model ALONE (ComfyUI's RefMod "Apply"): its latent
  // on a port of its own, not presented to the prompt encoder (vpipe's
  // `present: false`) -- nothing decoded, no tag, the rows the DiT's.
  bool                  alone = false;
};

// A clip continued THROUGH its tail (FL2VA's GUIDE, DESIGN §4e): the
// tail's latent frames and its soundtrack pinned over the new clip's
// first `frames` frames, the new clip generated through them -- kept
// latents (windows), else the tail itself encoded in the graph: its
// frames [first, first + count) of `clip` fitted to the clip's size and
// through the video VAE, its sound's seconds through the audio VAE.
struct GuideMedia {
  LatentWindow          latent;
  LatentWindow          audio_latent;
  std::filesystem::path clip;          // encoded here when no latent
  std::int64_t          first = 0;
  std::int64_t          count = 0;
  int                   width = 0;     // the clip's frame
  int                   height = 0;
  bool                  audio = false; // it has a sound to encode
  double                start_s = 0;
  double                duration_s = 0;
  ContentHash           hash = {};
  // A SOUND alone guides the clip (param "audio_guide", FL2VA): its
  // soundtrack pinned from the clip's first frame, the picture made to
  // it -- lips following a voice -- and kept as the clip's sound. No
  // picture: it lies beside the keyframes and references.
  bool                  sound_only = false;
  // ...HELD as the clip's own soundtrack (param "audio_held", vpipe's
  // minimax-h3-pins/1): its latents in the generated soundtrack's rows,
  // clean at every step (port 19), in place of a guide laid beside a
  // soundtrack still being made (port 13).
  bool                  held = false;
  bool kept() const { return !latent.empty(); }
};

// A PICTURE PINNED at a frame of the clip (params "pins", inputs "pin";
// vpipe's minimax-h3-pins/1): fitted to the clip's frame as a keyframe is,
// VAE-encoded, its latent frame held at `frame` for the denoise's first
// `steps` steps (0: to its end) -- generate-video's `pin_latents` (port
// 18), `pin_frames`, `pin_steps`. Beside references, keyframes or neither.
struct PinMedia {
  RefImage picture;
  int      frame = 0;
  int      steps = 0;
};

// A CONTROL CLIP the clip follows (param "controlnet", input "control":
// MiniMax H3's ControlNet, vpipe 09df9cab) -- an edge map, a depth map, a
// pose -- read from its file, brought to the clip's rate, CUT to its
// frames, fitted to the frame it is made at (filled, centre-cropped: the
// control's geometry kept, not stretched) and encoded by the model's own
// video VAE into generate-video's `control_latent` (port 15). A clip
// shorter than the one made has its last latent frame held by vpipe.
// INPAINTED too (`inpaint`, `mask`): the clip kept outside its mask,
// read and fitted as the control is, and the mask -- a clip, or one
// picture for every frame, white where the clip is made again --
// encoded together by vae-encode's `mask` port into generate-video's
// `inpaint_condition` (port 16). Either part alone, or both.
struct ControlMedia {
  std::filesystem::path clip;        // empty: no control clip
  ContentHash           hash = {};
  // Further control clips (a depth beside a pose): each its own stream
  // through the ControlNet, generate-video's `control_latents` list.
  std::vector<std::filesystem::path> more_clips;
  std::filesystem::path inpaint;     // empty: not inpainted
  std::filesystem::path mask;
  bool                  mask_still = false;   // one picture, every frame
};

// A picture the engine must feed after launch: decode `path` into a
// lease of `valtz-source` stage `stage` as F16 [channels, h, w] at `size`
// (its own size, capped for memory). The graph then fits it with
// Lanczos -- `image-resample` stage `stage`-fit -- to `fitted`, which
// is what BOTH the VAE and the conditioner read (through one list, in
// order: kRefList):
//   base        cropped to fill the output size;
//   reference   kept at its pixels, padded right and bottom to the
//               model's grid -- shrunk first only when it is larger
//               than the model's `reference_area`.
struct RefFeed {
  std::string           stage;
  // 8-bit for a stage that reads bytes (a guide's detector).
  media::Sample         sample = media::Sample::F16;
  std::filesystem::path path;
  media::PixelSize      size;
  int                   channels = 3;
  bool                  base = false;
  media::PixelSize      fitted;
  // The base's pre-generation adjustments (recipe param "base_adjust"),
  // laid on its development as it is decoded: what the stage showed --
  // or an export's image modifier (job param "adjust").
  media::Adjustments    adjust;
  // Decode in extended linear sRGB, unclamped (media::Space::Linear) and
  // tag the beat so: a file that keeps light (OpenEXR).
  bool                  linear = false;
  // The picture's crop (recipe param "base_crop", or an export's image
  // modifier "crop"): laid on after the adjustments, so what is fed is
  // the crop's CANVAS -- `size` is that shape.
  media::Crop           crop;
  // Resized to this size first -- filled, centred, cut -- where an edit
  // made at its picture's own size is asked for another (Ideogram 4.6's
  // `size_from_first`): the picture IS then that size, the edit made and
  // snapped back at it. 0 x 0: not resized.
  media::PixelSize      presized;
};

// An edit's two lists: the fitted pictures (vpipe's tensor-list) and the
// latents vae-encode makes from them, read by the conditioner and the
// DiT through their list ports.
inline constexpr char kRefList[] = "refs";
inline constexpr char kRefLatents[] = "refs-latents";

// KEPT ENCODINGS' stages (EncodingIo): a tap beside an encoder's
// consumer, or a source in the encoder's place. A clip's references
// (video-ref-encoder) take "references-tap-<port>" / "-kept-<port>", a
// keyframe "<first|last>-latent-tap" / "-latent-kept".
inline constexpr char kConditioningTap[] = "conditioning-tap";
inline constexpr char kKeptConditioning[] = "conditioning-kept";
// The conditioner's NEGATIVE (catalog `negative`: MOSS-Image's empty
// prompt, its CFG's), kept beside the conditioning, in one encoding.
inline constexpr char kNegativeTap[] = "negative-tap";
inline constexpr char kKeptNegative[] = "negative-kept";
inline constexpr char kLatentsTap[] = "refs-latents-tap";
inline constexpr char kKeptLatents[] = "refs-latents-kept";

// The base's EXIF, on its way to the result: a valtz-source whose one
// beat is {"exif_tiff_b64": ...} (empty when the base has none), read by
// save-image's `metadata` port -- which writes it into the file and sets
// Software to "Valtz <version> (Vpipe ... with <model>)".
inline constexpr char kExifSource[] = "base-exif";
inline constexpr char kExifKey[] = "exif_tiff_b64";

// An EXPORT's stages (a still's pages "export-read-2", ...): an export
// runs in a lane of its own, beside a generation, and vpipe's log names a
// stage by its id -- whose an error is (VpipeEngine::error_lane_). Its
// writer's report is named kExportReport (job-progress.h).
inline constexpr char kExportRead[] = "export-read";
inline constexpr char kExportWrite[] = "export-write";
inline constexpr char kExportStage[] = "'export-";

// A clip the engine must feed frame by frame -- an export of a clip with
// a look: its frames [first, first + count) decoded by Valtz, each with
// its adjustments and crop at its frame (media::decode_movie), into
// leases of valtz-source `stage` as F16 [3, h, w] at `size`, tagged with
// `tags` (the clip's colour and rate).
struct MovieFeed {
  std::string             stage;
  std::filesystem::path   path;
  media::KeyedAdjustments adjust;
  media::KeyedCrop        crop;
  // A clip with a layer stack, a canvas or a timeline of its own: drawn
  // whole, frame by frame (media::decode_movie_stack), in place of the
  // look above.
  std::optional<media::MovieStack> stack;
  Rational                rate{24, 1};
  std::int64_t            first = 0;
  std::int64_t            count = -1;
  media::PixelSize        size;
  Json                    tags = Json::object();
  // The colour to draw a stack in -- a project's output, an export of the
  // project -- with `tags` to match; none: its bottom clip's.
  std::optional<media::ColorInfo> color;
  // 8-bit for a model that reads bytes (an upscaler's source).
  media::Sample           sample = media::Sample::F16;
  // FED BY WHAT COMES OUT (an upscaler, DESIGN §4f): the graph takes the
  // clip in consecutive groups of `group` frames, the last as
  // short as the clip leaves it -- the restorer cuts its source itself
  // and pads its end -- and gives them back past `tap` (a valtz-tap),
  // holding at most `lag` of the frames it was given before they come
  // out (what it waits for to restore a chunk, or a clip). A group is fed
  // only once the groups before it, but `lag` frames, have come out --
  // but up to `ahead` groups more, while the memory left (reclaimable
  // RAM, sensed at each group) holds twice `group_bytes` per group ahead
  // and a reserve: the next group's frames, rows and decode then overlap
  // the last's, and no more is ever upscaled inside the graph than that.
  // group 0: not gated.
  struct Gate {
    std::string   tap;
    int           group = 0;
    int           lag = 0;
    int           ahead = 0;
    std::uint64_t group_bytes = 0;
  };
  Gate                    gate;
};

// A clip the engine must READ SPARSE into valtz-source `stage` (a video
// summary, DESIGN §4i): the frame at every `every` seconds, upright,
// sRGB, planar u8 [3, h, w] at `size` (media::sample_movie), each beat's
// sideband its time in the clip (`pts_us`).
struct SampleFeed {
  std::string           stage;
  std::filesystem::path path;
  double                every = 1;
  media::PixelSize      size;
};

// ENCODINGS KEPT between jobs (encoding-cache.h, DESIGN §4l): what the
// builder needs to name an encoder's outputs by what they are made from,
// and to know which are kept already. The engine makes it -- the stamps
// read from disk, the cache asked -- so the builder stays free of I/O.
struct EncodingCache {
  std::string engine;  // vpipe's version and build
  std::string model;   // model_stamp(job.model.dir)
  // The parts' weights linked apart (ModelRef::encoder_weights /
  // vae_weights: Draw Things checkpoints), each file_stamp'd -- {"encoder",
  // "vae"}: an encoding made by another encoder or VAE (the one it reads)
  // is another.
  Json        weights = Json::object();
  // An encoding kept and read, ready to feed: the key's.
  std::function<bool(const std::string& key)> kept;
};

// An encoder's outputs on their way to the cache or from it: its `key`,
// what it is ("conditioning", "latents", "references", "keyframe"), and
// per output the stage that TAPS it -- a valtz-sink beside the encoder's
// consumer, the job's output kept once it has it -- or, `fed`, FEEDS it:
// a valtz-source in the encoder's place, given what an earlier job kept.
struct EncodingIo {
  std::string key;
  std::string what;
  bool        fed = false;
  struct Port {
    std::string name;   // "conditioning", "latents", "ref_video", ...
    std::string stage;
    bool        list = false;  // a list beat (an edit's latents)
  };
  std::vector<Port> ports;
};

// A RefMod's source encoded (DESIGN §4s): the latent the graph saves for
// the engine to make the RefMod of, and what it was made from.
struct RefModPart {
  std::filesystem::path file;
  bool                  visual = true;   // a picture or a clip; else a sound
  bool                  video = false;   // a clip of several frames
};

// Sink stage ids; empty when the graph has no such output.
struct BuiltGraph {
  Json                  spec;
  // An export's frames, as many as its writer is told to expect (its
  // progress); for a clip vpipe reads itself, where its preview is read
  // from: `preview_from`, frame n at preview_start + n / preview_fps s.
  std::int64_t          frames = 0;
  std::filesystem::path preview_from;
  double                preview_start = 0;
  double                preview_fps = 24;
  std::string           preview_sink;  // live TAE previews (latest only)
  // A regenerated clip's draft, decoded: one [F, 3, H, W] clip, shown in
  // place of the TAE's while the refine runs (DESIGN §4q).
  std::string           draft_sink;
  // UltraFrame's draft enlarged in pixel space, frame by frame: the tap
  // its frames go by once enlarged -- how many are done, of `frames_out`
  // -- for the phase's count (JobProgress::set_frames).
  std::string           frames_tap;
  int                   frames_out = 0;
  // A clip refined in its own denoise (catalog `refine`: MAGI-2 past
  // 544): the preview's steps and the refine's, one vpipe count between
  // them -- the refine's share shown as its own phase (JobProgress).
  int                   preview_steps = 0;
  int                   refine_steps = 0;
  std::string           text_sink;     // streamed text chunks
  std::string           result_sink;   // the final text result
  std::string           score_sink;    // a song's score (ABC text)
  // A sound transcribed (DESIGN §4h): its lines of speech, and the
  // tagger's windows of sound events.
  std::string           transcript_sink;
  std::string           events_sink;
  // A clip summarized (DESIGN §4i): a beat a scene, then the whole's.
  std::string           summary_sink;
  // A sound separated (DESIGN §4j): its two outputs' PCM as they stream
  // out -- what the model takes out, and the rest.
  std::string           stem_sink;
  std::string           residual_sink;
  // A sound's beats (DESIGN §4v): objects of them, {"beats", "tempo"}.
  std::string           beats_sink;
  // A MOVING cloud (NoPo4D, DESIGN §6c): its whole record, as a list
  // beat, kept by the engine as Valtz's moving cloud at `output`.
  std::string           gaussians_sink;
  double                moving_duration = 0;  // its time 0..1, s
  // A scene's cameras (Depth Anything 3's, vpipe.cameras/1): the cloud
  // written at `output` gets the first one's, the viewport opening
  // through it.
  std::string           cameras_sink;
  double                far_keep = 1;   // the nearest share kept
  // A PHOTO'S CLOUD (media/photo-cloud.h): depth-estimate's depth,
  // confidence and cameras a view each, and the views' pixels -- the
  // engine places them and writes the cloud at `output`.
  struct Photo {
    std::string depth_sink, confidence_sink, pixels_sink;
    std::string sky_sink;   // a single-picture model's sky (port 5)
    double      far_keep = 0.85;
    double      drop_confidence = 0.4;  // the least confident share
    // The photo's own lens (EXIF), its focal length in the view's
    // pixels: its depths placed through it. 0: the model's camera.
    double      f_px = 0;
    int         view_width = 0, view_height = 0;
  };
  std::optional<Photo>  photo;
  // A clip's shots (DESIGN §4ab): a beat a shot, and its progress.
  std::string           shots_sink;
  // A LoRA trained (DESIGN §8c): a beat a step, a beat a checkpoint; and
  // the stage that takes its commands while it runs.
  std::string           metrics_sink;
  std::string           checkpoint_sink;
  std::string           command_stage;
  // A BATCH's pictures, in order: save-image numbers them (`output`'s
  // stem, -0, -1, ...); each an output "picture-<i>".
  std::vector<std::filesystem::path> batch_files;
  std::optional<SampleFeed> samples;
  std::filesystem::path output;        // file the graph writes
  // A still's pages exported (DESIGN §6a): every file, `output` the
  // first; empty for anything else.
  std::vector<std::filesystem::path> pages;
  std::vector<RefFeed>  references;    // edit inputs, in port order
  std::filesystem::path exif_from;     // the base, when kExifSource is
                                       // wired; else empty
  int                   width = 0;     // the image the graph makes
  int                   height = 0;
  // A clip's two halves, which the graph writes apart (avf-save-video
  // is video only) and the engine joins into `output`
  // (media::add_soundtrack). Empty for anything but a movie. The
  // picture is always scratch; the sound is too unless
  // `audio_is_source` (an export takes it from the file it reads).
  std::filesystem::path video_part;
  std::filesystem::path audio_part;
  bool                  audio_is_source = false;
  // How the sound is joined in: PCM in a ProRes intermediate.
  media::SoundCodec     sound = media::SoundCodec::Aac;
  // A trimmed export's sound: the span of the source to take, seconds
  // (duration 0: all of it).
  double                audio_start = 0;
  double                audio_duration = 0;
  std::optional<MovieFeed> movie;  // a clip fed frame by frame
  // Encoders' outputs tapped to be kept, or fed from what was (given an
  // EncodingCache): a generation's.
  std::vector<EncodingIo> encodings;
  // A clip's LATENTS as generate-video made them (catalog
  // `vpipe.keeps_latents`: MiniMax H3; asked for by the job's param
  // "keep_latents"), written by save-tensor beside it
  // -- a regenerated clip's its draft's -- for a continuation of it to
  // carry (DESIGN §4e). Empty: none written.
  std::filesystem::path latent;
  std::filesystem::path audio_latent;
  // A rank of a split DiT that does not keep the clip (job param
  // "denoise_only", DESIGN §11c): its video latent, written as the proof
  // its denoise ran -- nothing decoded, no file made -- and deleted.
  std::filesystem::path denoised;
  // A RefMod made (DESIGN §4s): each source's latent as H3's VAE made it,
  // saved for the engine to pool (or keep), stack and write into
  // `output` -- media::make_refmod.
  std::vector<RefModPart> refmod_parts;
  // A continuation's GUIDE CLEANED (DESIGN §4e, guide-clean.h): frames
  // fed from a tensor file -- the cleaned frames, f16 [T, 3, h, w], 0..1
  // -- a beat each through the valtz-source `frames_stage`.
  std::string           frames_stage;
  std::filesystem::path frames_file;
};

// interpolate-video (DESIGN §4u): a clip -- input "source", its span
// `first`, `count` -- at `fps` frames a second, its length kept: the
// frames between its own made by RIFE (vpipe's temporal-resample,
// `method: rife`, the model's train_log/ its `hf_dir`) and the ones that
// fall on its own passed through; its sound joined back as it was. Fed
// 8-bit, as the stage takes them; written in the project's intermediate.
Result<BuiltGraph> build_interpolate_video(const JobSpec& job);

// estimate-depth / -pose, extract-edges (DESIGN §4e Guides): a picture or a clip
// -- input "source", read 8-bit at its short side `short_side` at most (0:
// its own; a picture then at 4 MP at most) -- made a GUIDE of that size:
// its depth by Depth Pro 2's depth-estimate (one focal length a clip, none
// estimated: a ControlNet reads the shape), drawn grey by valtz-depth-map
// (`look` gray) or through vpipe's colour map (`look` color); or its
// people's poses -- YOLOX's boxes (yolo-detection, `detector_path`),
// byte-track's ids on a clip, Sapiens or RTMW (`family`) -- drawn by
// skeleton-to-video as DWPose draws them, on black or over the picture;
// or its EDGES, no model: vpipe's edge-detect, Canny as cv2.Canny; or
// (extract-clay) a 2-D CLAY MODEL by the plugin's valtz-clay: people's
// normals by the job's model (normal-estimate), the rest's by a depth
// model's (`depth_dir`; `subject` "scene": the job's model) --
// `subject` people | scene | both, `light`.
// A picture's a PNG; a clip's in the project's intermediate, no sound.
Result<BuiltGraph> build_guide(const JobSpec& job);

// TO 3D (DESIGN §6c): the picture CUT OUT (param "picture", an RGBA PNG
// the engine made -- media::cut_out_subject) read by vpipe's load-image,
// alpha kept, into generate-mesh -> save-mesh (a .glb: TRELLIS.2, its
// companions' folders "ss_decoder_dir", "image_encoder_dir") or
// triposplat-model-config + generate-gaussians -> save-gaussians (a 3DGS
// .ply in OpenCV's frame, as viewers and media/splats.h read it). Files
// in, a file out: nothing through Valtz.
Result<BuiltGraph> build_to_3d(const JobSpec& job);

// A continuation's GUIDE CLEANED (DESIGN §4e, guide-clean.h): its two
// graphs, ops of the engine's own run inside the continuation's job.
// CLEAN-DECODE: the kept latents' window -- param "latent" their file,
// "start" and "count" along its time -- decoded by the model's video
// VAE, its frames stacked and written as one f16 [T, 3, h, w] tensor
// (0..1, sRGB-encoded) to `output`. CLEAN-ENCODE: such frames -- param
// "frames" their tensor file -- fed through a valtz-source, stacked and
// encoded by the video VAE, the latents written to `output`.
inline constexpr std::string_view kOpCleanDecode = "clean-decode";
inline constexpr std::string_view kOpCleanEncode = "clean-encode";
Result<BuiltGraph> build_clean_decode(const JobSpec& job);
Result<BuiltGraph> build_clean_encode(const JobSpec& job);

// A RefMod MADE (DESIGN §4s), as ComfyUI-MiniMaxH3Mod's creators make one:
// each input -- role "picture", "clip" or "sound", in the row's order --
// fitted as its `params.sources` entry says ({"width", "height", "fit":
// stretch | crop}; a clip's frames {"first", "step", "count"}; a sound's
// {"start_s", "duration_s"}) and encoded by MiniMax H3's video or audio
// VAE (the job's model folder's), each latent saved for the engine.
Result<BuiltGraph> build_make_refmod(const JobSpec& job);

// Given an EncodingCache, a generation KEEPS what its encoders make: each
// encoder whose output is kept already is left out -- its inputs too,
// when nothing else reads them -- and a valtz-source takes its place;
// each other is tapped (BuiltGraph::encodings). The picture's or clip's
// own graph is otherwise the same.
Result<BuiltGraph> build_text_to_image(const JobSpec&,
                                       const EncodingCache* = nullptr);
// upscale-video (DESIGN §4f): a clip -- input "source", its span `first`,
// `count` -- restored at `width` x `height` by FlashVSR 1.1 or FlashVSR+,
// as vpipe's own graphs do it (docs/pipelines/flashvsr-upscale-*,
// flashvsr-plus-upscale-*): resampled to the model's grid, stacked
// `group` frames at a time (no overlap: the source encoder carries one
// stream across the groups, or cuts overlapping clips itself), projected,
// denoised, decoded -- FlashVSR+ by its tiny decoder, which reads the
// source pictures beside each latent -- fitted to the size. The
// frames go in 8-bit through a valtz-source GATED by a valtz-tap before
// the writer (MovieFeed::Gate). The sound, the source's own span, is
// joined after.
Result<BuiltGraph> build_upscale_video(const JobSpec&);
// upscale-video by Open-H3-Regenerate-2K (DESIGN §4q; ModelRef's
// `regenerate_lora` set, the model MiniMax H3 FL2VA): the clip -- input
// "source", its span `first`, `count` -- fitted to `encode` {width,
// height} (its short side at most 768), VAE-encoded whole with its
// posterior sampled, its latent enlarged to `width` x `height`, refined
// in three steps under the release's merged LoRA against `prompt`,
// decoded (the fast decoder with the refiner's Fast Decoder on), cut at
// its frames. The frames go in 8-bit through a valtz-source, not gated;
// the sound, the source's own span, is joined after.
Result<BuiltGraph> build_regenerate_video(const JobSpec&);
// upscale-image (DESIGN §4f): a picture -- input "source" -- restored at
// `width` x `height` by VOSR, as vpipe's own graph does it
// (docs/pipelines/vosr-2-restore): resampled bicubic to its grid (16),
// read by DINOv2 (ModelRef::encoder) and the VAE, restored in one step
// -- tiled at its trained grid, or one pass -- decoded in F16, its
// colour fixed against the resampled picture as the release does
// (vosr-model-config's color_fix), fitted to the size, written as a
// 16-bit PNG. The
// picture goes in through a valtz-source, F16 at its own size.
Result<BuiltGraph> build_upscale_image(const JobSpec&);
// Sizes (DESIGN §4b / the catalog's `engine.vpipe.edit` block): the
// output defaults to the BASE's shape at the model's default area (the
// model's default size when there is no base), aligned to `vpipe.align`;
// see RefFeed for how each picture is fitted.
Result<BuiltGraph> build_image_edit(const JobSpec&,
                                    const std::vector<RefImage>&,
                                    const EncodingCache* = nullptr);
// generate-video (DESIGN §4c): a prompt -- and, when the family takes
// one (`vpipe.first_frame`), a picture to open on, cropped to fill the
// frame; one that takes a second (`vpipe.last_frame`: H3's FL2VA
// partition), a picture to END on as well, or only (L2VA: shown to the
// prompt encoder too), fitted the same -- into a clip and its
// soundtrack. The family's config stage
// carries its shifts, the Turbo LoRA (job.model.lora) and the preview
// TAE; the clip is decoded in F16 and written as HEVC Main10, the sound
// as a WAV, joined afterwards. Width and height go up to `vpipe.align`,
// as vpipe takes them; the frame count is the caller's (the controller
// rounds it to what the model makes).
//
// With REFERENCES (Ref2VA: the catalog's `vpipe.references` block), the
// prompt and the references go through a `video-ref-encoder` in place of
// the diffusion-conditioner -- its conditioning to generate-video's port
// 0, its reference video and audio rows to ports 7 and 8 -- and, with
// param "reference_sound", the clip's soundtrack is the first sound
// reference's own (joined over the clip's length), not a generated one.
//
// REGENERATED (param "draft" {width, height}, ModelRef's
// `regenerate_lora`: a clip past 768P, DESIGN §4q): the model makes the
// clip at the draft's size -- its keyframes fitted to it -- and its
// latent, never decoded, goes straight into the latent upscaler, a
// refine at `width` x `height` under Open-H3-Regenerate-2K's merged LoRA
// (its arithmetic param "regenerate_tuning") and the decode; the
// soundtrack is the draft's.
//
// A family that keeps its latents (`vpipe.keeps_latents`) writes them
// beside the clip when its job asks (param "keep_latents";
// BuiltGraph::latent / audio_latent): the draft's, regenerated. A
// Ref2VA continuation from them CARRIES the clip's own
// (RefMedia::latent); an FL2VA one is GUIDED through the clip's tail
// (`guide`: generate-video's ports 12 and 13), its latents kept or
// encoded here. FOLLOWING A CONTROL CLIP (`control`, ModelRef::
// controlnet): the ControlNet named on the config stage, its strength
// Custom's `controlnet_scale`, the control's latent on port 15 -- from
// words alone; a 2K clip's draft follows it, its refine runs without.
Result<BuiltGraph> build_video(const JobSpec&,
                               const std::optional<RefImage>& first,
                               const std::vector<RefMedia>& refs = {},
                               const std::optional<RefImage>& last = {},
                               const EncodingCache* = nullptr,
                               const GuideMedia* guide = nullptr,
                               const ControlMedia* control = nullptr,
                               const std::vector<PinMedia>& pins = {});
// A VIDU S3 clip's media (DESIGN §4y), every one a file vpipe reads:
// Avatar's picture that speaks and the sound it says, its pictures
// brought in from the start; Editing's clip and its reference pictures.
struct ViduMedia {
  std::filesystem::path image;              // Avatar
  std::filesystem::path audio;              // Avatar
  std::filesystem::path video;              // Editing
  bool                  video_sound = false; // Editing: its own kept
  std::vector<std::filesystem::path> pictures;
  double                duration = 0;       // seconds; 0: the source's
};
// generate-video on Vidu S3 Avatar Pro or Editing Pro (catalog `shape`
// "vidu-s3", vpipe's vidu-s3-generate, docs/VIDU-S3.md): one stage, the
// prompt (param "prompt"), the area preset ("resolution"), the seed and
// Favor's tiers its config; its frames (u8, 24 fps, marked) written as
// the project's intermediate. Avatar's soundtrack is the stage's own
// (the sound it was given, a frame late, as the release muxes it), as a
// WAV; Editing's the clip's own sound over its length.
Result<BuiltGraph> build_vidu(const JobSpec&, const ViduMedia&);
// generate-audio (DESIGN §4d): a song from words, in the shapes of
// vpipe's YuE2 graphs (docs/pipelines/yue2-text-to-music,
// yue2-songs-from-lyrics). The style, the score's plan, the seed and the
// flow matching's steps and tiers are generate-audio's config; LYRICS go
// in as a prompt beat (text-prompt, one beat: one song), as the
// songs-from-lyrics graph feeds them -- without lyrics the port is
// unwired and the stage makes one song from its config. The latents are
// decoded by the model's decoder (job.model.vae) and written as a WAV;
// the score the song followed comes back through a sink.
Result<BuiltGraph> build_audio(const JobSpec&);
// generate-speech: the words spoken by MOSS-TTS (vpipe's text-to-speech,
// the moss-tts-v1.5-speak graph) -- the prompt's fields its config, the
// codec job.model.vae, a voice to clone read from its file (input
// "voice") into its reference port -- written as a WAV. Or a script
// performed by DRAMA 3 (catalog speech.format "drama3", vpipe's
// drama3-scene graph): its voices -- `voices`, each a file cut to the
// words said in it (params "voices"[i].text) -- cloned in its config,
// speaker 0 first, the text spoken in parts as Fish Audio's server cuts
// a long one.
Result<BuiltGraph> build_speech(const JobSpec&,
                                const std::vector<std::filesystem::path>&
                                    voices = {});
// quantize-model: vpipe's model-quantize, job.model.dir into params
// "output" ("bits", "group_size"). With "parts" (a COMPRESSED copy,
// DESIGN §8b: [{"target", "options"}]) a pass a part, chained -- the
// first over the model, each next over the pass before, written beside
// the output as "<output>.pass<n>" (the caller removes them), the last
// into the output: vpipe's prepare-*-4bit recipes.
Result<BuiltGraph> build_quantize_model(const JobSpec&);
Result<BuiltGraph> build_chat(const JobSpec&);
// Why a chat's reply ended, where vpipe's record says none: text-chat
// writes `finish` for a CONVERSATION alone (the agent's turns), and a
// plain prompt's -- Enhance's -- came back without it, so a reply cut at
// its budget read as one that "could not be read", never asked again
// without thinking. "length" where it decoded its whole budget (the
// answer's and the reasoning's room: within a token of it), else "stop".
// `turn` as vpipe's result record has it; one with a `finish` keeps it.
std::string chat_finish(const JobSpec&, const Json& turn);
// REPRODUCIBILITY (Settings › General › Reproducibility, DESIGN §10a): a
// job whose tuning says `autotune` false has every stage of `graph` that
// builds a model with kernel tuners told so -- vpipe's `autotune` key
// (accel-keys.h kAutotune), the stages' config: the generating stages and
// the VAE, conditioning, reference and upscaling stages beside them. A
// job without it is left as it was, so its graph is the one it always had.
void untune_stages(const JobSpec& job, Json& graph);

// A MiniMax H3 partition's PARTS outside its folder (ModelRef::parts:
// its text encoder and VAEs where they are -- downloads of their own,
// ComfyUI files): each stage that reads them from the model -- by its
// `hf_dir`, or the model-select it is wired to -- of a folder in
// `parts_for` given `<part>_dir` (vpipe's minimax-h3-parts/1). Nothing
// where the parts are the model's own.
void lay_parts_apart(const JobSpec& job, Json& graph);
// agent-turn (DESIGN §9b): the conversation so far into vpipe's text-chat
// as its conversation beat (text-prompt's `value`), the helper loaded and
// decoding as a chat's; the turn record out of result-sink, the reply as
// it is written out of text-sink.
Result<BuiltGraph> build_agent_turn(const JobSpec&);
// A sound TRANSCRIBED (DESIGN §4h) from `wav` -- one channel at 16 kHz,
// the engine's (media::mono_sound): its speech line by line, and its
// sound events when the job names a tagger. `voice`, when given: the
// voice apart (a separator's vocals, the same rate), what the voice
// detector and the speech model hear -- the music out of their way --
// the tagger hearing the whole (DESIGN §4ab).
Result<BuiltGraph> build_transcribe(const JobSpec&,
                                    const std::filesystem::path& wav,
                                    const std::filesystem::path& voice = {});
// separate-audio (DESIGN §4j): `wav` -- two channels at the model's rate
// (catalog engine.vpipe.separate `rate`), the engine's
// (media::stereo_sound) -- through vpipe's audio-separate, the checkpoint
// job.model.dir with param "checkpoint" its file there (and the catalog's
// `config` its YAML there, when named); the model's own target to
// g.stem_sink, the mix without it to g.residual_sink, planar f32 [2, n]
// as they stream out.
Result<BuiltGraph> build_separate(const JobSpec&,
                                  const std::filesystem::path& wav);
// track-beats (DESIGN §4v): `wav` -- one channel at 22050 Hz, the
// engine's (media::mono_sound), the rate beat-track hears -- through
// vpipe's beat-track over the whole of it (`whole`: librosa's answer,
// beat for beat), its beats in seconds, a few hundred an object, to
// g.beats_sink.
Result<BuiltGraph> build_track_beats(const JobSpec&,
                                     const std::filesystem::path& wav);
// train-lora (DESIGN §8c): vpipe's training graph -- the model's
// training-dataset, its conditioner and VAE encoding it, optimizer-select,
// train-lora -- its previews decoded and written beside the adapter
// (<output_dir>/previews/<param run>-NNNN.png), its metrics and
// checkpoints to sinks.
Result<BuiltGraph> build_train_lora(const JobSpec&);
// summarize-video (DESIGN §4i): the clip -- input "source" -- read sparse
// at `size` (a frame every param `every` s: g.samples) into Valtz's
// valtz-video-summary, which cuts it into scenes and has the model
// (job.model: the helper, loaded as its chat loads it -- `mtp_model`,
// `draft_model`, `draft_bits`, `keep_loaded`; its `sampling` on a
// sampler-select) tell each in `language`, then the whole. Its beats
// reach g.summary_sink.
Result<BuiltGraph> build_summarize_video(const JobSpec&,
                                         media::PixelSize size);
// detect-shots (DESIGN §4ab): the clip -- input "source" -- read EVERY
// frame (g.samples at `every`, the clip's own frame time) at `size`
// (small: the shots' signatures and the optical flow need ~160 pixels)
// into the plugin's valtz-shot-detect; its beats reach g.shots_sink.
// Params: "cut_threshold", "min_shot_frames" (the stage's own defaults
// where absent).
Result<BuiltGraph> build_detect_shots(const JobSpec&, media::PixelSize size,
                                      double every);
Result<BuiltGraph> build_fetch_model(const JobSpec&);
// export-media: the job's one input file read by vpipe's own Apple-native
// readers and written by its writers -- a still through load-image (F16,
// its colour as declared, its EXIF carried) and save-image; a movie
// through avf-load-video and avf-save-video, its soundtrack joined back
// afterwards (those stages are video only). Files in, files out: no
// pixel crosses into Valtz. The asset's image modifiers go into the file
// as it is made (params "adjust", "crop": the still decoded through a
// valtz-source; "trim": the movie read from its mark-in to its
// mark-out, frame for frame, and its sound with it).
Result<BuiltGraph> build_export(const JobSpec&);
// remux-media: vpipe's media-remux alone, the input's streams copied into
// `output_dir`/<its stem>.mov (g.output).
Result<BuiltGraph> build_remux(const JobSpec&);

}

#endif
