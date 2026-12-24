// The execution-engine seam.
//
// An Engine runs JOBS. A job is described entirely as data -- an
// operation, a resolved model, parameters, input FILES and an output
// directory -- never as pointers into the controller, so the same job can
// run in-process on libvpipe today, in a crash-isolated helper process
// tomorrow, and on a peer Mac over the network later. Each of those is
// just another Engine implementation behind this interface.
//
// Results come back as a stream of JobEvents on a sink the caller
// provides: progress, live TAE previews, streamed LLM text, output files,
// and exactly one terminal event (Finished, Failed or Cancelled). Output
// files are written under JobSpec::output_dir, which the controller
// points at the project's blob tmp/ so a finished build is adopted into
// the blob store with a rename.

#ifndef VALTZ_ENGINE_ENGINE_H
#define VALTZ_ENGINE_ENGINE_H

#include "valtz/base/hash.h"
#include "valtz/base/id.h"
#include "valtz/base/json.h"
#include "valtz/base/result.h"
#include "valtz/engine/tensor.h"
#include "valtz/media/format.h"
#include "valtz/models/checkpoint-reader.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace valtz::cache {
class CacheStore;
}

namespace valtz::engine {

// The runtime LoRA slots vpipe applies at once to an image or video DiT:
// its stages' `lora`, `lora2` .. `lora8`, a slot its index in the order
// given (vpipe's stages/lora-slots.h). The tuning's count
// (models::kLoraSlots) is held equal to it.
inline constexpr int kLoraSlots = 8;

// Operations.
inline constexpr std::string_view kOpGenerateImage = "generate-image";
// An image from a prompt and one or more reference pictures (inputs with
// role "reference"); the family's catalog `engine.vpipe.edit` block says
// how its graph takes them.
inline constexpr std::string_view kOpEditImage = "edit-image";
// A clip and its soundtrack from a prompt (MiniMax H3 FL2VA), optionally
// opening on a picture (input role "first") -- and ending on another
// ("last", with a first: FL2VA's two keyframes). Params: prompt, width,
// height, frames (already what the model makes: 17n + 5 for H3), fps,
// steps, seed, and "lora" (the catalog id of the run-time adapter in
// ModelRef::lora) with "lora_scale", and "intermediate" (the project's
// format: media::intermediate_formats). The output is one movie: ProRes
// and 24-bit PCM in a .mov (prores422hq unless named), or HEVC Main10 and
// AAC in an .mp4.
inline constexpr std::string_view kOpGenerateVideo = "generate-video";
// A SONG from words (YuE2): its style and, optionally, its lyrics --
// params "style", "lyrics" (sectioned: [Verse], [Chorus], ...), "cot"
// (the score it plans first: "full", "melody" or "off"), "abc" (a score
// to follow instead), "max_seconds" (0: the model ends it, up to its
// six minutes), "steps" (flow matching), "seed". The decoder is
// ModelRef::vae. The output is a WAV, 16-bit, the decoder's rate (48 kHz
// stereo); the Output event's data carries the "score" it followed
// (ABC), unless it planned none.
inline constexpr std::string_view kOpGenerateAudio = "generate-audio";
// SPEECH from text (MOSS-TTS): params "text" (the words), the prompt's
// whole-utterance fields "instruction", "quality", "sound_event",
// "ambient_sound", "language" ("" unset), "duration_tokens" (about how
// long, 12.5 a second; 0: the model decides), "max_new_tokens", "seed",
// "lm_quant" (how an unquantized LM is held); input "voice" (optional: a
// sound whose voice it speaks in, "voice_start" / "voice_seconds" its
// span). The codec is ModelRef::vae. The output is a WAV, 16-bit, 24 kHz
// mono.
inline constexpr std::string_view kOpGenerateSpeech = "generate-speech";
// A model QUANTIZED (vpipe's model-quantize; catalog `quantize`): the
// source checkpoint is ModelRef::dir, params "output" (the folder made),
// "bits", "group_size". No output file: the folder is the result. A
// COMPRESSED copy (catalog `compress`, DESIGN §8b) adds "parts": a pass
// each ([{"target", "options"}]), its progress counted across them
// (kPhaseQuantize's "pass" of "passes").
inline constexpr std::string_view kOpQuantizeModel = "quantize-model";
// A LoRA TRAINED on a picture model (vpipe's train-lora, DESIGN §8c): the
// model -- model.dir -- and params "dataset" (training-dataset's keys,
// "dir" the folder of pictures and their captions), "optimizer"
// (optimizer-select's) and "train" (train-lora's, "output_dir" and
// "name" where the adapter goes). Its dataset encoded first
// (kPhaseTrainEncode), then trained (kPhaseTrain: optimizer steps of the
// run's); every step's data "metrics" {step, total, loss, lr, grad_norm,
// sec}, every checkpoint's "checkpoint" {path, step, loss, final}. Its
// output the adapter's file. While it trains, job_command's "save" and
// "preview" are its stage's.
inline constexpr std::string_view kOpTrainLora = "train-lora";
// A clip RESTORED at a larger size (FlashVSR, DESIGN §4f): input
// "source" (a clip), params `width`, `height` (the size made), `first`,
// `count` (its span, in its frames), and the catalog's `upscale` block
// (`group`, `overlap`, `ahead`: how it is fed), and "intermediate" as
// generate-video's. The output is a movie of that format, the source's
// sound over the span (PCM with ProRes).
inline constexpr std::string_view kOpUpscaleVideo = "upscale-video";
// ...by RELAYVSR (the `upscale` block's `kind` "relayvsr", DESIGN §4f):
// no job of its own -- an upscale-video whose model is RelayVSR -- but a
// newer vpipe's stage (relayvsr-upscale, §15 0zzzq): supports() says.
inline constexpr std::string_view kOpUpscaleRelay = "upscale-relayvsr";
// ...by SEEDVR2 (`kind` "seedvr2", vpipe d6072790's seedvr2-upscale):
// clips and pictures, the same way.
inline constexpr std::string_view kOpUpscaleSeedVR2 = "upscale-seedvr2";
// ...by KANDINSKY IMAGESR 2.0 (the `upscale` block's `kind` "kandinsky",
// DESIGN §4f): an upscale-image whose model is it, on a vpipe with its
// stage (kandinsky-image-sr, §15 0zzzzu): supports() says.
inline constexpr std::string_view kOpUpscaleKandinsky = "upscale-kandinsky";
// ...a SCENE's 3-D Gaussians (catalog gaussians `scene`: Depth Anything 3,
// DESIGN §6c): a make-gaussians whose model is it, on a vpipe with its
// config stage (depth-anything-3-model-config, vpipe 8d2d6453).
inline constexpr std::string_view kOpSceneGaussians = "scene-gaussians";
// ...a MOVING scene's 4-D Gaussians (catalog gaussians `moving`: NoPo4D,
// DESIGN §6c): on a vpipe with its config stage (nopo4d-model-config,
// vpipe 5312e37a).
inline constexpr std::string_view kOpMovingGaussians = "moving-gaussians";
// ONE PICTURE's depth by Depth Anything 3's single-picture models (Mono,
// Metric: their DPT head and sky) and a given focal length as its camera:
// vpipe's depth-anything3-picture/1.
inline constexpr std::string_view kOpScenePicture = "scene-picture";
// ...by an ESRGAN (the `upscale` block's `kind` "esrgan": 4x-UltraSharp),
// on a vpipe with its stage (esrgan-upscale, §15 0zzzzzzzzzzzzzzzzzzzz).
inline constexpr std::string_view kOpUpscaleEsrgan = "upscale-esrgan";
// ...a VIDU S3 clip (catalog `shape` "vidu-s3", DESIGN §4y): a
// generate-video whose model is Avatar Pro or Editing Pro, on a vpipe
// with its stage (vidu-s3-generate, §15 0zzzzzzz): supports() says.
inline constexpr std::string_view kOpGenerateVidu = "generate-vidu-s3";
// What an engine runs that is no job of its own: a clip REGENERATED at a
// larger size (Open-H3-Regenerate-2K, DESIGN §4q) -- a generate-video
// past 768P drafted and refined, or an upscale-video by the refiner
// (ModelRef::regenerate_lora). supports() says whether this engine can.
inline constexpr std::string_view kOpRegenerateVideo = "regenerate-video";
// ...and one IN CONTEXT (Open-H3-Regenerate-2K-IC: the refiner's
// `in_context`, the draft held clean as a Ref2VA reference clip; DESIGN
// §4q): a newer vpipe's, supports() says.
inline constexpr std::string_view kOpRegenerateInContext =
    "regenerate-in-context";
// A clip FOLLOWING A CONTROL CLIP (MiniMax H3's ControlNet, ModelRef::
// controlnet; vpipe 09df9cab): generate-video's `control_latent` port,
// minimax-h3-model-config's `controlnet` -- a newer vpipe's, supports()
// says.
inline constexpr std::string_view kOpFollowControl = "follow-control";
// A picture RESTORED at a larger size (VOSR, DINOv2 its eyes:
// ModelRef::encoder): input "source", params `width`, `height`. The
// output is a 16-bit PNG.
inline constexpr std::string_view kOpUpscaleImage = "upscale-image";
// The helper ASKED (an enhance, an intent): param "text", pictures
// (inputs, role "image") ahead of it. The Output event's text is the
// reply; its data what it cost, as vpipe's text-chat counts a turn --
// "prefill_ms", "decode_ms", "decoded", "prefilled", "ctx_pos" and a
// drafter's "drafter", "rounds", "drafted", "accepted" (agent::
// turn_stats reads them).
inline constexpr std::string_view kOpChat = "chat";
// One TURN of an AGENT's conversation (DESIGN §9b): param "conversation"
// -- {"messages": [{role, content, name?}], "tools": [{name,
// description, parameters}], "context": key, "context_dir": dir,
// "max_new_tokens"} as vpipe's text-chat takes it -- and the helper's
// own (mtp, sampling, keep_loaded, mtp_model, draft_model, draft_bits).
// The context the turn ends on is kept under its key with the helper
// (in memory while it is warm, saved to `context_dir` when it must go),
// so the next turn prefills only what is new. Pictures (inputs, role
// "image") are shown in the last user message. The Output event's data
// is the turn: {"text" (the reply, raw: sent back as it is), "content",
// "tool_calls": [{name, arguments}], "finish", "reused", "prefilled",
// "restored": memory | disk | new, "ctx_pos", "ctx_bytes"}.
inline constexpr std::string_view kOpAgentTurn = "agent-turn";
// A sound -- a clip's -- transcribed: its speech and the sound events
// heard (DESIGN §4h), a summary written as a text file.
inline constexpr std::string_view kOpTranscribeAudio = "transcribe-audio";
// A clip SUMMARIZED by a vision-language model (DESIGN §4i): input
// "source", read a frame every `every` seconds within `max_width` x
// `max_height`, cut into scenes, each told in a few sentences, the whole
// in a paragraph -- written as a text file (Markdown). The model is the
// helper's, loaded as its chat loads it (`mtp_model`, `draft_model`,
// `keep_loaded`, `sampling`), writing in `language`.
inline constexpr std::string_view kOpSummarizeVideo = "summarize-video";
// A sound SEPARATED into its sources (DESIGN §4j): input "source" (a
// sound), heard as two channels at the model's rate (catalog
// engine.vpipe.separate `rate`), by a source separator (BS-RoFormer:
// the checkpoint ModelRef::dir, param "checkpoint" its file) -- what the
// model takes out of the mix and what is left of it, each a 32-bit float
// WAV (a source may peak past the mix it came from: nothing is clipped).
// An Output event each, data {"output": the catalog's name for it --
// separate's `stem`, then `residual`}.
inline constexpr std::string_view kOpSeparateAudio = "separate-audio";
// A sound's BEATS found (DESIGN §4v): input "source" (a sound, a clip's
// sound, a mix), heard as one channel at 22050 Hz, by vpipe's
// beat-track over the whole of it -- librosa's beat tracker, no model.
// A text file telling them (param "name" the sound's); the Output
// event's data {"beats": media::Beats}.
inline constexpr std::string_view kOpTrackBeats = "track-beats";
// A clip's SHOTS found (DESIGN §4ab): input "source" (a clip), read EVERY
// frame, small, by the plugin's valtz-shot-detect -- where each shot
// begins (a cut, a dissolve, a fade) and how the camera moves in it, no
// model. A text file telling them (param "name" the clip's); the Output
// event's data {"shots": media::Shots}. Its progress phase "shots".
inline constexpr std::string_view kOpDetectShots = "detect-shots";
// A RefMod MADE (DESIGN §4s): inputs "picture", "clip", "sound" -- the
// row's, in order -- each fitted as params "sources" says and encoded by
// MiniMax H3's video or audio VAE (ModelRef::dir, a partition's folder),
// then pooled or kept and stacked as params "refmod" says
// (media::RefModRecipe: "compressed", "pool", "frames", "refine",
// "max_tokens", "resolution", "name", "description", "concept_type") into
// one .safetensors, ComfyUI-MiniMaxH3Mod's version 5. Its refinement is
// counted as phase "refmod".
inline constexpr std::string_view kOpMakeRefMod = "make-refmod";
// A clip's frames BETWEEN its frames made (DESIGN §4u): RIFE, through
// vpipe's temporal-resample -- input "source", its span `first` /
// `count`, made at `fps` (its length kept), its sound kept.
inline constexpr std::string_view kOpInterpolateVideo = "interpolate-video";
// A GUIDE EXTRACTED (DESIGN §4e Guides): what a control clip -- the
// ControlNet's -- is made of, from a picture or a clip (input "source"):
// its DEPTH by Depth Pro 2 (ModelRef::dir; params "look" gray | color,
// "short_side" the size read at, 0 its own, "video_mode", "window"), its
// PEOPLE'S POSES by Sapiens or RTMW drawn as DWPose draws them on black
// (params "detector_path" YOLOX's CoreML package, "style", "body",
// "hands", "face", "feet", "flip_test", "confidence", "keypoint_score",
// "line_scale", "over" black | picture), or its EDGES by vpipe's
// edge-detect -- Canny, OpenCV's to the byte, no model (params
// "low_threshold", "high_threshold", "aperture" 3 | 5, "l2_gradient",
// "channels" color | luma, "invert"). The result a picture or a clip of
// the source's length, its sound left out.
inline constexpr std::string_view kOpEstimateDepth = "estimate-depth";
inline constexpr std::string_view kOpEstimatePose = "estimate-pose";
inline constexpr std::string_view kOpExtractEdges = "extract-edges";
// A 2-D CLAY MODEL of a picture or a clip (DESIGN §4e Guides): grey
// matte clay under one light, by the plugin's valtz-clay -- PEOPLE from a
// normal model's normals (the job's model: Sapiens 2's, vpipe's
// normal-estimate) where Vision finds a person, the REST from a depth
// model's depth (params "depth_dir", its folder: Depth Pro 2's) -- params
// "subject" people | scene | both, "light" left | right | top | front,
// "short_side". The job's model is the depth model's for "scene".
inline constexpr std::string_view kOpExtractClay = "extract-clay";
// TO 3D (DESIGN §6c): one picture (role "source") made an OBJECT -- its
// subject cut out first (media::cut_out_subject: Vision's subject mask;
// a picture already transparent taken as it is) -- a textured MESH by
// vpipe's generate-mesh (TRELLIS.2: params "pipeline" 512 | 1024_cascade,
// "texture" uv | vertex | none, "faces", "texture_size", "steps", "seed",
// "ss_decoder_dir" and "image_encoder_dir" its two companions' folders)
// written as a .glb by save-mesh, or a cloud of GAUSSIANS by
// generate-gaussians (TripoSplat: "steps", "guidance_scale", "gaussians",
// "seed") written as a 3DGS .ply by save-gaussians.
inline constexpr std::string_view kOpMakeMesh = "make-mesh";
inline constexpr std::string_view kOpMakeGaussians = "make-gaussians";
inline constexpr std::string_view kOpFetchModel = "fetch-model";
// One input (role "source") written again in another format: a still as
// a 16-bit PNG / TIFF, OpenEXR, or 8-bit; a movie as ProRes 4444 (with
// its alpha) / 422 HQ, HEVC Main10 (keeping HDR) or H.264 -- as deep as
// the source and tagged with its colour; a sound as WAV or AAC, its trim
// (param "trim") cut to the sample; a still as a PDF (param "pdf", a
// media::PdfDocument: its pages, vectors kept -- every file it reads an
// input, role "file"). Param `format`: one of export_formats(). The
// output is the file, in `output_dir`.
inline constexpr std::string_view kOpExportMedia = "export-media";
// One input (role "source") -- a file AVFoundation cannot open, a
// Matroska (.mkv, .webm) or an AVI -- its video and audio streams copied,
// packets unchanged, into a QuickTime file in `output_dir` (vpipe's
// media-remux, FFmpeg's `-c copy`): what the import then probes. Whether
// they decode is AVFoundation's to say. Runs in the export lane.
inline constexpr std::string_view kOpRemuxMedia = "remux-media";

// A format export-media writes: the name a request uses, the file's
// extension, whether it is for movies or for sounds (else stills), and
// an English description (valtzctl's list; the app labels its own).
struct ExportFormat {
  std::string_view name;
  std::string_view extension;
  bool             video;
  std::string_view description;
  bool             sound = false;
};
std::span<const ExportFormat> export_formats();
const ExportFormat* export_format(std::string_view name);

// How a movie export is ENCODED (export-media's param "video"): H.264's
// and HEVC's rate and structure -- what a delivery spec asks for -- and
// ProRes's flavour. Each left 0, -1 or "" is the encoder's own choice.
struct VideoEncoding {
  std::int64_t bitrate = 0;       // average bits per second
  std::int64_t max_bitrate = 0;   // the most bits in any one second
  double       quality = 0;       // 0..1: a rate of its own, no bitrate
  double       keyframe_seconds = 0;  // the most from one keyframe to the
                                      // next
  int          b_frames = -1;     // 1 allowed, 0 not
  // H.264: baseline | main | high (its level 3.0 .. 5.2, entropy cabac |
  // cavlc). HEVC: main10 (hevc10's own) | main (8-bit).
  std::string  profile;
  std::string  level;
  std::string  entropy;
  // ProRes: 4444 | 4444xq for prores4444; 422hq | 422 | 422lt | 422proxy
  // for prores422hq.
  std::string  prores;

  bool empty() const;
};
Json to_json(const VideoEncoding& e);
VideoEncoding video_encoding_from_json(const Json& j);
// Why `e` cannot be written as `format` -- a setting of another codec, a
// profile at a level H.264 has not -- or "" when it can.
std::string video_encoding_problem(const VideoEncoding& e,
                                   std::string_view format);
// Why an H.264 movie of `width` x `height` cannot be written at `level`
// ("" Automatic) -- a frame of more macroblocks than the level holds,
// the smallest level that would hold it named -- or "" when it can.
// VideoToolbox refuses every frame past its level's size (ITU-T H.264
// Table A-1's MaxFS; not its rate): an export of 2560 x 1440 at 4.1 was
// refused frame after frame, and hung until vpipe let a failed writer's
// inputs go (2026-11-05).
std::string h264_level_problem(std::string_view level, std::int64_t width,
                               std::int64_t height);
// The codec vpipe's avf-save-video writes `format` with, `e`'s ProRes
// flavour or HEVC profile taken.
std::string video_codec(std::string_view format, const VideoEncoding& e);

// A model resolved on the machine that runs the job.
struct ModelRef {
  std::string           id;       // catalog id
  std::string           family;
  std::filesystem::path dir;      // checkpoint directory
  // The TAE that decodes live previews, if previewing: its file, or a
  // folder holding one.
  std::filesystem::path preview;
  // A run-time adapter the recipe applies (param "lora": the catalog id
  // of MiniMax H3's Turbo LoRA or HyperFlow), as its file; empty when
  // none.
  std::filesystem::path lora;
  // The LoRA slots after it (params "lora2_file" .. "lora8_file", each
  // with its "_scale": style or identity adapters of one's own), slot 2
  // first: a slot is its index, so one left out is an empty path in its
  // place. At most kLoraSlots - 1.
  std::vector<std::filesystem::path> more_loras;
  // Community checkpoints in place of the model's own parts (params
  // "dit_file", "vae_file"): a .safetensors or a folder; empty when none.
  // A generator decoded by a checkpoint of its own (YuE2: catalog
  // `decoder`, param "decoder") is given it here.
  std::filesystem::path dit;
  // pi-H3 on HyperFlow H3 Flash (param "curve_model"): the stock pruned
  // DiT whose time curve and AdaLN Flash's blocks run under (vpipe's
  // generate-video `curve_dit`); empty otherwise.
  std::filesystem::path curve_dit;
  std::filesystem::path vae;
  // A part's WEIGHTS alone, its config and tokenizer the model's own
  // (params "encoder_weights", "vae_weights": Draw Things checkpoints of
  // its text encoder and VAE, linked in Settings > Capabilities); empty
  // when the model's own. The DiT's is `dit`.
  std::filesystem::path encoder_weights;
  std::filesystem::path vae_weights;
  // A second checkpoint beside the model's (param "branch": H3's VDN
  // linear attention branch), as its folder; empty when none.
  std::filesystem::path branch;
  // A CONTROLNET beside the DiT (param "controlnet": a catalog id --
  // MiniMax H3's VideoX-Fun ControlNet), as its file; empty when none.
  std::filesystem::path controlnet;
  // A vision tower the conditioner reads (VOSR's DINOv2: param "encoder",
  // a catalog id), as its folder; empty when none.
  std::filesystem::path encoder;
  // A clip REGENERATED at a larger size (Open-H3-Regenerate-2K, param
  // "regenerate": the refiner's catalog id; DESIGN §4q): its merged LoRA,
  // the latent upscaler and -- with its Fast Decoder on -- the fast
  // decoder, as their files. The DiT, encoder and VAE are this model's
  // (MiniMax H3 FL2VA). Empty when none.
  std::filesystem::path regenerate_lora;
  std::filesystem::path latent_upscaler;
  std::filesystem::path fast_decoder;
  // ...and -- its VDN on (the refine's tuning `vdn`) -- the VDN branch
  // the refine's DiT runs in place of its dense attention, as its folder
  // (the refiner's catalog `vdn.branch`); the draft's is `branch`.
  std::filesystem::path regenerate_branch;
  // ...and the model the refine runs where it is not this one (the
  // refiner's `base`: a Ref2VA clip is refined by FL2VA, its DiT and
  // its prompt encoder -- the VAE stays this model's, the same codec):
  // its folder, its DiT and text encoder linked apart (Draw Things
  // parts; empty: its own) and its catalog engine block. Empty: this
  // model.
  std::filesystem::path regenerate_base;
  std::filesystem::path regenerate_base_dit;
  std::filesystem::path regenerate_base_encoder;
  Json                  regenerate_base_engine = Json::object();
  // The PARTS a model reads from outside its folder (catalog `shares`:
  // MiniMax H3's text encoder and VAEs, downloads of their own, in
  // another folder, or ComfyUI files), by the share's path --
  // "text_encoder", "video_vae", "audio_vae" -- each its folder or file;
  // and the model folders whose stages are given them (this one's, the
  // refine's base). Empty: every part in the model's own folder.
  std::map<std::string, std::filesystem::path> parts;
  std::vector<std::filesystem::path>           parts_for;
  Json                  engine = Json::object();  // catalog engine block
};

// A model's reference as data, for a job that runs another model inside
// it (a continuation's guide cleaned by an image edit: DESIGN §4e) --
// every file by its path, the catalog block as it is.
Json to_json(const ModelRef& m);
ModelRef model_ref_from_json(const Json& j);

struct JobInput {
  std::string           role;  // "reference", "init_image", ...
  std::filesystem::path path;
  ContentHash           hash;
  media::MediaInfo      info;
};

struct JobSpec {
  JobId                 id;
  std::string           op;
  ModelRef              model;
  Json                  params = Json::object();
  std::vector<JobInput> inputs;
  std::filesystem::path output_dir;
};

// What a running job is doing: a Progress event's PHASE (data "phase").
// An engine names the phase it can see and counts it as finely as it can
// (a denoise per transformer block, a decode per tile, a download per
// byte); the app words it. PREPARE is everything before the first count
// -- loading models, reading the prompt -- and FINISH everything after
// the last: writing the result.
inline constexpr std::string_view kPhasePrepare = "prepare";
// The pictures the job draws on, encoded.
inline constexpr std::string_view kPhaseReferences = "references";
// A song's SCORE, planned before it is sung (ABC), and the SONG itself
// written, a token per 40 ms: uncounted -- the model decides when each
// ends -- with data "made", what it has so far (the score's tokens, the
// song's seconds). Its denoise follows: the flow matching, counted.
inline constexpr std::string_view kPhaseScore = "score";
inline constexpr std::string_view kPhaseSong = "song";
// SPEECH spoken, a frame per 80 ms: counted against the length asked
// for, else uncounted with data "made", its seconds so far. Its codec's
// decode follows (SOUND).
inline constexpr std::string_view kPhaseSpeech = "speech";
inline constexpr std::string_view kPhaseDenoise = "denoise";
// An upscaler's input READ toward its next chunk (SeedVR2's frames
// encoded), counted; its label which frames of the clip's.
inline constexpr std::string_view kPhaseRead = "read";
// The picture, or the clip's frames, out of the latent.
inline constexpr std::string_view kPhaseDecode = "decode";
// A clip's soundtrack out of its latent.
inline constexpr std::string_view kPhaseSound = "sound";
inline constexpr std::string_view kPhaseRestore = "restore";
// A clip's frames made between its frames (DESIGN §4u), counted by its
// writer.
inline constexpr std::string_view kPhaseInterpolate = "interpolate";
// A guide extracted, frame by frame (its writer's count).
inline constexpr std::string_view kPhaseExtract = "extract";
// A clip REGENERATED at a larger size (DESIGN §4q): its latent ENLARGED
// by the latent upscaler, then REGENERATED -- the refine's denoise,
// counted per block as any. A clip made so is drafted first (DENOISE).
inline constexpr std::string_view kPhaseEnlarge = "enlarge";
// A continuation's GUIDE CLEANED before its denoise (DESIGN §4e): the
// guide's frames restored one by one by an image edit, counted a frame
// at a time.
inline constexpr std::string_view kPhaseClean = "clean";
inline constexpr std::string_view kPhaseRegenerate = "regenerate";
// A family that refines in its own denoise (MAGI-2's 1080p refiner):
// the refine's share of the denoise count, counted on its own.
inline constexpr std::string_view kPhaseRefine = "refine";
// A model's files; data "label" names the one being counted (none
// between them: vpipe counts only the big ones).
inline constexpr std::string_view kPhaseDownload = "download";
// An export's frames, written: counted by vpipe's writer, with Preview
// events of the frames going in -- a small picture twice a second, data
// {"frame": the timeline's frame} -- so a long clip's export shows on the
// stage as a generation does.
inline constexpr std::string_view kPhaseExport = "export";
inline constexpr std::string_view kPhaseFinish = "finish";
// A model's weights quantized, counted by tensor -- data "pass" of
// "passes" where it takes several (a pipeline's DiT, then its encoder) --
// and, where a pass is calibrated first (AWQ), its calibration.
inline constexpr std::string_view kPhaseQuantize = "quantize";
inline constexpr std::string_view kPhaseCalibrate = "calibrate";
// A LoRA's training: its dataset's captions and pictures encoded, then
// its optimizer steps.
inline constexpr std::string_view kPhaseTrainEncode = "train-encode";
inline constexpr std::string_view kPhaseTrain = "train";
// Anything else; data "label" is the engine's own words.
inline constexpr std::string_view kPhaseWork = "work";

enum class JobEventKind : std::uint8_t {
  Started,
  Progress,   // the phase: data {"phase", "done", "total" (0 =
              // indeterminate), "detail", "label", "elapsed" (s, the
              // phase's), "estimate" (0..1: the count and the way into
              // its next unit at the recent pace; -1 uncounted), "rate"
              // (of the whole per s; 0 unknown), "made" (an uncounted
              // phase's own measure; absent when none)}; progress =
              // estimate.
              // At least once a second while a phase counts.
  Preview,    // tensor: a TAE decode of the in-flight latent, planar
              // [C,H,W] (or [F,C,H,W] for video: data carries "frames"
              // and "fps"), straight alpha, sRGB
  Text,       // a chunk of streamed LLM output
  Output,     // output file (+ info), or data for text results
  Finished,   // terminal: success
  Failed,     // terminal: error / message
  Cancelled,  // terminal
};

const char* to_str(JobEventKind);

struct JobEvent {
  JobId                         job;
  JobEventKind                  kind = JobEventKind::Progress;
  float                         progress = -1.0f;  // 0..1, -1 unknown
  std::int32_t                  step = 0;
  std::int32_t                  steps = 0;
  std::string                   text;
  TensorPtr                     tensor;
  std::filesystem::path         output;
  media::MediaInfo              output_info;
  Json                          data;
  Code                          error = Code::Ok;

  bool terminal() const noexcept
  {
    return kind == JobEventKind::Finished || kind == JobEventKind::Failed ||
           kind == JobEventKind::Cancelled;
  }
};

// Called from engine threads, in order per job.
using JobSink = std::function<void(const JobEvent&)>;

class Engine {
public:
  virtual ~Engine() = default;

  // e.g. "vpipe 0.1 (55b66ae2)", recorded in every version it builds.
  virtual std::string description() const = 0;
  // Its line in what a file handed out names as its writer, as vpipe's
  // own provenance writes it -- "Vpipe 0.1 55b66ae2" -- after Valtz's
  // (base/version.h's software_stamp(), media/stamp.h); empty: none.
  virtual std::string software() const { return {}; }
  virtual bool available() const = 0;
  virtual bool supports(std::string_view op) const = 0;
  // A DiT may be SPLIT with another Mac here (DESIGN §11c): vpipe has
  // tensor-parallel/1 and Valtz's plugin its transport, valtz-tp.
  virtual bool splits_dit() const { return false; }
  // ...and its clip's DECODE split alike, each Mac decoding its share of
  // the chunks, the parts exchanged over the same link (vpipe's
  // tensor-parallel-decode/1).
  virtual bool splits_decode() const { return false; }
  // ...and the picture families its vpipe splits besides H3, by the
  // name the catalog's `tensor_parallel.needs` gives each: "flux3"
  // (vpipe's tensor-parallel-flux3/1), "qwen-image-21"
  // (tensor-parallel-qwen-image-21/1).
  virtual std::vector<std::string> split_families() const { return {}; }
  // A MiniMax H3 partition's text encoder and VAEs read from folders of
  // their own (ModelRef::parts: vpipe's minimax-h3-parts/1, each stage's
  // `text_encoder_dir`, `video_vae_dir`, `audio_vae_dir`). Without it a
  // partition runs only with them in its folder.
  virtual bool reads_parts_apart() const { return false; }
  // MiniMax H3's first / last keyframes and a guide BESIDE references
  // (vpipe's minimax-h3-keyframes-with-references/1, generate-video's
  // `keyframes_with_references`): FL2VA reading references (Ref2VA-like)
  // still ends on a picture and continues through a tail. Without it a
  // request with references drops them.
  virtual bool keyframes_with_references() const { return false; }
  // MiniMax H3's ControlNet BESIDE a request's other conditions (vpipe's
  // minimax-h3-control-beside-conditions/1): a control clip with a first
  // or last frame, FL2VA's references, a sound guide or a clip continued
  // through its end -- the control over the whole clip made, the
  // conditions' rows given their frames' control. Without it vpipe runs
  // such a request without the control: refused, from words alone.
  virtual bool control_beside_conditions() const { return false; }
  // MiniMax H3's PICTURES PINNED at frames of a clip, each for the whole
  // denoise or its first steps, and a SOUNDTRACK HELD as the clip's own
  // (vpipe's minimax-h3-pins/1: generate-video's ports 18 and 19).
  // Without it neither can be asked for.
  virtual bool pins_pictures() const { return false; }
  // SEVERAL control clips at once (vpipe's minimax-h3-several-controls/1:
  // generate-video's `control_latents` list) -- a depth and a pose, each
  // its own stream through the ControlNet, their hints summed at their
  // strengths. Without it one control clip a clip.
  virtual bool several_controls() const { return false; }
  // A two-stage draft (DWD UltraFrame's) handed out as FRAMES, enlarged by
  // a pixel upscaler loaded only when they come (vpipe's
  // minimax-h3-pixel-upscale/1).
  virtual bool pixel_upscaled_drafts() const { return false; }
  // A MiniMax H3 refine on any adapters handed its draft's soundtrack is
  // a SECOND PASS of the clip (vpipe's minimax-h3-second-pass/1): its
  // sound denoised again, its keyframes, pins and references kept.
  virtual bool second_passes() const { return false; }
  // ...under a method whose step grid is its own (Pika H3 Flex, AnyFlow
  // 2.0, HyperFlow H3 Flash): the second pass its grid's last steps
  // (vpipe's minimax-h3-second-pass-grid/1). HyperFlow's always did.
  virtual bool second_pass_grids() const { return false; }
  // MiniMax H3's generate-video takes Spark-Attn, Sol's alternative
  // (vpipe's minimax-h3-spark-attn/1). An older vpipe takes its keys as
  // no error and runs dense: it is offered only where this says so.
  virtual bool spark_attention() const { return false; }
  // MiniMax H3's model config takes a VIDEO TOKEN ATTENTION MAP -- which
  // generated frames attend which (vpipe's minimax-h3-video-attention/1).
  // An older vpipe ignores the keys and attends densely: a map is asked
  // for only where this says so.
  virtual bool video_attention() const { return false; }
  // FAR MEMORY MEASURED (valtzctl far-bench; DESIGN §11e): valtz-far
  // opened with `params` -- the lender's links, as a chat's far_memory
  // names them -- `sizes` written, then read back `rounds` times by
  // `parallel` readers at once (as an expert cache's readers ask), the
  // bytes checked. {"setup_ms", "bytes", "sizes": [{"bytes", "write_gbs",
  // "read_gbs", "read_us"}]}.
  virtual Result<Json>
  far_bench(const Json& params, const std::vector<std::size_t>& sizes,
            int rounds, int parallel)
  {
    (void)params;
    (void)sizes;
    (void)rounds;
    (void)parallel;
    return make_error(Code::Unsupported, "this engine has no far memory");
  }
  // A SPLIT's LINK MEASURED, no model loaded (valtzctl tp-bench; DESIGN
  // §11c): valtz-tp opened as a rank opens it -- `tp` the request's
  // tensor_parallel (rank, ranks, params) -- and `rounds` exchanges of
  // each of `sizes` bytes timed, after one of each unmeasured; the
  // other Mac runs the same as the other rank. {"setup_ms", "sizes":
  // [{"bytes", "rounds", "us", "gbs"}]} -- `us` an exchange, `gbs` the
  // bytes each way a second.
  virtual Result<Json>
  tp_bench(const Json& tp, const std::vector<std::size_t>& sizes,
           int rounds)
  {
    (void)tp;
    (void)sizes;
    (void)rounds;
    return make_error(Code::Unsupported, "this engine splits no DiT");
  }

  // Queue a job. Returns once queued; the sink receives its events.
  virtual Status submit(JobSpec, JobSink) = 0;
  // Ask a queued or running job to stop. Its sink still receives a
  // terminal event.
  virtual Status cancel(JobId) = 0;
  // A command to a RUNNING job's stage, its reply: kOpTrainLora's "save"
  // (a checkpoint now) and "preview" (the previews sampled now). Refused
  // for a job not running or an op that takes none.
  virtual Result<Json>
  job_command(JobId, std::string_view name, const Json& args)
  {
    (void)name;
    (void)args;
    return make_error(Code::Unsupported, "this engine takes no commands");
  }
  // An agent's conversation is over: what its turns kept under `key`
  // (kOpAgentTurn's "context") let go of now, rather than when the
  // helper's warm hold ends. A context saved to disk is the caller's.
  virtual void drop_context(const std::string& key) { (void)key; }
  // Stop everything and join engine threads. Idempotent.
  virtual void shutdown() = 0;

  // THE MACHINE, as the engine's own front ends read it (vpipe's web UI
  // status bar and its macOS app's thermal row: vpipe/system-monitor.h),
  // so the status bar shows the same numbers, read the same way. Empty
  // objects from an engine that cannot read them.
  //
  // Its live load: {"gpu_util_pct", "ane_util_pct", "phys_footprint_bytes"
  // (this process: the engine runs in it, models and all),
  // "phys_total_bytes", ...} (the controller adds "sys_used_bytes", the
  // whole Mac's). The ANE's figure is a delta against the
  // previous call: poll at a steady pace. Thread-safe.
  virtual Json machine_status() { return Json::object(); }
  // Whether the GPU is being held back now: {"verdict": unknown | idle |
  // normal | warm | throttled, "clock_mhz", "ceiling_mhz",
  // "gpu_active_pct", "temp_c", "os_thermal_state"}. Samples for
  // `window_ms` -- blocks for it; call it off the UI's thread.
  virtual Json gpu_thermal(int window_ms)
  {
    (void)window_ms;
    return Json::object();
  }
  // THE ARITHMETIC it achieves (vpipe's FLOP/s meter, perf-flops/1):
  // {"gpu_tflops", "ane_tflops" -- TFLOP/s over the last two seconds
  // its credits reach, "peak_tflops" -- the two together at their
  // highest this process has seen}. Work is credited as it retires, so
  // a reading stands up to three seconds behind; an idle unit reads 0.
  // Only the models that report count (vpipe credits the DiTs, not the
  // VAEs or text encoders). Empty from an engine without the meter.
  // Thread-safe.
  virtual Json throughput() { return Json::object(); }
  // What a SPLIT's transport has carried in this process (the plugin's
  // valtz-tp, DESIGN §11c): {"sent_bytes", "received_bytes" -- every
  // exchange's partial out and the peer's in, since the process began --
  // "channels" open now}. Empty where the plugin has no counter.
  // Thread-safe.
  virtual Json split_traffic() { return Json::object(); }
  // What it HOLDS in memory now, by what holds it -- the status bar's RAM
  // popover (vpipe's SessionIntf::memory_report, DESIGN §15 0zz):
  // {"warm": [{"kind" -- "language-model", "krea2-dit",
  // "qwen-text-encoder", "flux2-vae", ... -- "dir", "bytes", "kv_bytes",
  // "seconds" it has left}], "weights": [{"dir", "bytes", "mapped_bytes",
  // "holders", "parked"}], "owned": [{"dir", "kind", "use" -- weights,
  // blocks, experts, kv, scratch -- "bytes"}: every Metal buffer counted
  // for the checkpoint it was made for, as it is made (DESIGN §15 0zzz)],
  // "unowned_bytes", "kv_bytes", "pooled_bytes", "wired_used",
  // "wired_limit", "gpu_allocated"}. A language model loaded unwired
  // reads 0 bytes (vpipe counts none). Empty from an engine that cannot
  // say. Thread-safe.
  virtual Json memory_held() { return Json::object(); }

  // THE WIRED LIMIT: the most memory the engine makes UNSWAPPABLE -- its
  // models' weights, a streaming DiT's kept blocks, their scratch, the
  // helper's weights as they load (vpipe's wired pool, DESIGN §15 0zzc).
  // `mb` 0: the engine's own. A limit lower than the one in force waits
  // while any graph runs -- vpipe cannot give back what a running model
  // holds wired -- and is made as the last one ends. Thread-safe.
  virtual void set_wired_limit_mb(std::uint64_t mb) { (void)mb; }
  // {"asked_mb" (0: its own), "auto_mb" (what its own is here),
  // "limit_mb" (in force now), "pending" (a lower one waiting)}; empty
  // from an engine that wires nothing. Thread-safe.
  virtual Json wired_limit() const { return Json::object(); }

  // WHERE models are downloaded from (vpipe's model sources, DESIGN §15
  // 0zzb): [{"name" -- "huggingface", "modelscope" -- "label"}], with
  // "default" -- the one vpipe fetches from unless told
  // ($VPIPE_MODEL_SOURCE) -- true on one. Empty from an engine that
  // downloads nothing. Thread-safe.
  virtual Json download_sources() const { return Json::array(); }
  // `repo` (a Hugging Face owner/repo: a catalog model's hf_path) as
  // `source` carries it: its path there -- the same, or a mirror's own
  // name -- or "" where the source is known not to carry it. A source
  // that says nothing of a repo is taken to carry it under its own name.
  virtual std::string
  source_path(std::string_view source, std::string_view repo) const
  {
    (void)source;
    return std::string(repo);
  }

  // A checkpoint FILE as this engine reads it as it loads a model
  // (models/checkpoint-reader.h): a model's read speed is measured
  // through it (DESIGN §8b). Null where it reads the file no such way --
  // or reads none -- and the measure reads it raw. No session asked;
  // thread-safe.
  virtual std::unique_ptr<models::CheckpointReader>
  checkpoint_reader(const std::filesystem::path& file) const
  {
    (void)file;
    return nullptr;
  }

  // The EXTENSIONS' backends (EngineConfig::backends), as this engine
  // took them: [{"extension", "file", "state": "loaded" | "refused" (kept
  // out of the session) | "not-loaded" (vpipe did not register its
  // stages), "why", "args"}]. Settled when the engine starts: a plugin
  // loads once per process.
  virtual Json backends() const { return Json::array(); }
};

// A vpipe plugin an EXTENSION carries (ext/extension.h, DESIGN §8a): its
// backend, loaded into the engine's session beside Valtz's own. The
// engine checks it first against the vpipe it runs on -- the plugin ABI
// window and the host features the plugin requires -- so a plugin vpipe
// would refuse is named, and kept out of the session; vpipe makes the
// final check, from the file. Then it asks for each stage the plugin says
// it registers, as it does for valtz-vpipe.so: vpipe reports a failed
// load only in its log.
struct BackendPlugin {
  std::string              extension;  // the package's id
  std::filesystem::path    file;
  int                      abi = 0;    // the vpipe plugin ABI it targets
  std::vector<std::string> required;   // vpipe host features it needs
  std::vector<std::string> stages;     // stage types it registers
};

struct EngineConfig {
  std::filesystem::path state_dir;  // engine-private state (vpipe's LMDB)
  std::filesystem::path temp_dir;
  std::string           log_level = "info";
  std::string           language;   // UI language (BCP-47); "" = English
  // valtz-vpipe.so, the plugin data crosses through; empty = find it
  // (the app bundle's PlugIns, beside the executable, the build tree).
  std::filesystem::path vpipe_plugin;
  // Every line the engine reports -- its stages' errors, warnings and
  // info, its log at or above `log_level` -- as it reports it, on its
  // own threads: `level` 0 error, 1 warn, 2 info, 3..6 the log's
  // normal, verbose, debug, always. Quick and thread-safe.
  std::function<void(int level, std::string_view text)> on_log;
  // The extensions' vpipe plugins (Engine::backends says how each went).
  std::vector<BackendPlugin> backends;
  // The managed cache, where a generation's ENCODINGS are kept between
  // jobs -- a prompt's conditioning, pictures' latents (DESIGN §4l) -- and
  // read back for a job made from the same. The caller's, outliving the
  // engine; null: nothing kept.
  cache::CacheStore* cache = nullptr;
  // The wired limit at start (Engine::set_wired_limit_mb), MB; 0 the
  // engine's own.
  std::uint64_t wired_limit_mb = 0;
};

// An engine that runs nothing; used when Valtz is built without libvpipe.
std::unique_ptr<Engine> make_null_engine();
// The in-process libvpipe engine (valid only when VALTZ_HAVE_VPIPE).
std::unique_ptr<Engine> make_vpipe_engine(const EngineConfig&);
// The best engine this build has.
std::unique_ptr<Engine> make_default_engine(const EngineConfig&);
// The engine this build links, as a file it writes names it ("Vpipe 0.1
// 29ef2378*0": Engine::software()) -- without a session, for a file
// written by a Valtz that started none (valtzctl's flatten). Empty
// without libvpipe.
std::string linked_engine_software();

}

#endif
