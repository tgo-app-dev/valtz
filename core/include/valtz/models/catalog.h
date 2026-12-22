// The model catalog: which checkpoints Valtz can offer, and for what.
//
// Built from core/resources/model-catalog.json, compiled into the binary
// (a catalog that can go missing from disk is a support problem), with
// each EXTENSION's contribution laid over it (Catalog::add, DESIGN §8a):
// one schema and one reader for both, the built-in catalog read strictly
// (a mistake there is a build mistake), an extension's tolerantly (a
// mistake there costs the entry, not the app).

#ifndef VALTZ_MODELS_CATALOG_H
#define VALTZ_MODELS_CATALOG_H

#include "valtz/base/json.h"
#include "valtz/base/result.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace valtz::models {

enum class Capability : std::uint8_t {
  TextToImage,
  ImageEdit,
  TextToVideo,
  ImageToVideo,
  ReferenceToVideo,
  UpscaleImage,
  UpscaleVideo,
  LivePreview,     // TAE decode of in-flight latents
  PromptEnhance,
  Intent,          // classify what the user is asking for
  Caption,         // describe an image (VLM)
  AlphaOutput,     // generates with transparency
  AudioOutput,     // video with a soundtrack
  TextToAudio,     // a sound -- a song -- from words (YuE2)
  TextToSpeech,    // speech from text, a voice cloned (MOSS-TTS)
  Transcribe,      // speech to text, sound events heard (Qwen3-ASR)
  VideoSummary,    // a clip told scene by scene (a VLM: Qwen3.5)
  AudioSeparate,   // a song split into its sources (BS-RoFormer)
  // Its lead voice taken from the rest -- backing vocals, harmonies, and
  // the accompaniment when a whole song is given (a karaoke model): a
  // capability apart, so Auto's vocals pick is never a karaoke model.
  AudioSeparateLead,
  MicroAgent,      // short text tasks of Valtz's own (LFM3-VL 2B)
  MakeRefMod,      // MiniMax H3 reference latents made (DESIGN §4s)
  InterpolateVideo,  // a clip's frames between frames made (RIFE, §4u)
  EstimateDepth,   // a picture's or clip's depth (Depth Pro 2): a guide
  EstimatePose,    // its people's poses (Sapiens, RTMW): a guide
  EstimateNormals, // its people's surface normals (Sapiens 2): clay
  MakeMesh,        // a picture's object as a textured mesh (TRELLIS.2)
  MakeGaussians,   // ... as a cloud of 3-D Gaussians (TripoSplat)
};

inline constexpr Capability kAllCapabilities[] = {
  Capability::TextToImage,   Capability::ImageEdit,
  Capability::TextToVideo,   Capability::ImageToVideo,
  Capability::ReferenceToVideo, Capability::UpscaleImage,
  Capability::UpscaleVideo,  Capability::LivePreview,
  Capability::PromptEnhance, Capability::Intent,
  Capability::Caption,       Capability::AlphaOutput,
  Capability::AudioOutput,   Capability::TextToAudio,
  Capability::TextToSpeech,  Capability::Transcribe,
  Capability::VideoSummary,  Capability::AudioSeparate,
  Capability::AudioSeparateLead,
  Capability::MicroAgent,    Capability::MakeRefMod,
  Capability::InterpolateVideo,
  Capability::EstimateDepth, Capability::EstimatePose,
  Capability::EstimateNormals,
  Capability::MakeMesh,      Capability::MakeGaussians,
};

const char* to_str(Capability);
const char* label(Capability);  // UI text
std::optional<Capability> capability_from_str(std::string_view);

struct ModelEntry {
  std::string              id;
  std::string              name;
  std::string              family;
  // assistant|micro|image|video|audio|upscale|preview|encoder|lora|
  // branch|vae
  std::string              role;
  std::string              hf_path;
  // A folder inside the repo that IS this model (catalog `subdir`): one
  // repo can publish several -- MiniMax-H3's FL2VA and Ref2VA partitions.
  // Installed means weights under <root>/<hf_path>/<subdir>.
  std::string              subdir;
  // The paths in that folder that ARE this model (catalog `only`), where
  // others share it: MiniMax H3's partitions are each their DiT, model
  // index, tokenizer and processor, the VAEs in FL2VA's folder being a
  // model of their own (minimax-h3-vae). Empty: all of it. A path here
  // that is a link (one Valtz laid: `shares`) is never this model's.
  std::vector<std::string> only;
  // Where it may be found besides its own place (catalog `inside`): in
  // the folder of another model, wherever that one is -- `at` a path in
  // it -- as a whole download of that one carries it. MiniMax H3's text
  // encoder and VAEs in a partition downloaded whole (before they were
  // models of their own). Only a real folder there, never a link.
  struct Inside {
    std::string model;
    std::string at;
  };
  std::vector<Inside>      inside;
  // Folders of ANOTHER model this one's folder must hold to be whole for
  // the engine (catalog `shares`): `path` in this one, laid as a link to
  // `at` in that model's folder (Controller::fit_parts_) where it is not
  // there already. MiniMax H3's partitions: text_encoder, video_vae and
  // audio_vae, downloaded once for both. Usually `requires` too.
  struct Share {
    std::string path;
    std::string model;
    std::string at;
    // Other places in the folder the engine reads it from (`also`): a
    // Comfy-Org repack's `text_encoders/` and `vae/`, a diffusers root's
    // `vae/`, a repo root's partition -- there, the part is the folder's.
    std::vector<std::string> also;
  };
  std::vector<Share>       shares;
  // Its FRAME (catalog `frame`): the folder the engine reads it from
  // laid without its weights -- `files` written (path to JSON: a fixed
  // config), `copy` copied from the model `from` (folder to its files) --
  // where it is not here and `from` is (Controller::fit_frames_). MiniMax
  // H3's partitions: their configs, the text encoder's tokenizer and
  // processor -- runnable with a DiT given apart (HyperFlow H3 Flash, a
  // community DiT), refused without one. Empty: none.
  Json                     frame = Json::object();
  // ONE FILE in the repo that IS this model (catalog `file`): a repo can
  // hold several single-file models side by side -- madebyollin/taehv
  // holds taeh3 and taew2_1, a LoRA repo its adapters. Installed means
  // that file exists, and the engine is handed the file, not the folder
  // (which would name more than one).
  std::string              file;
  // vpipe model-fetch's `model_variant` (catalog `fetch_variant`): which
  // of a repo's models a download pulls -- required where one repo
  // publishes several.
  std::string              fetch_variant;
  // What a one-file model needs BESIDE its file (catalog `beside`, paths
  // from the file's folder): Pika H3 Flex's manifest.json, its sampling
  // contract -- without it the adapter runs as a plain LoRA, and a split
  // clip's two ranks sample apart. Missing, the model reads as a download
  // not finished (partial), never installed.
  std::vector<std::string> beside;
  // What a download of it from BEFORE its makers republished it left
  // (catalog `was`: a file of the earlier layout and what it needs beside
  // it -- AtomicChat's AD-Q4_K_M, one file until they split its n-gram
  // table off into a second). Found where `file` is not, it is the model,
  // installed: run from that file as it was, never fetched again.
  struct Earlier {
    std::string file;
    std::vector<std::string> beside;
  };
  std::vector<Earlier> was;
  // A CoreML archive's (vpipe-supplement's: `file` the .tar): the folder
  // model-fetch unpacks it into, beside it, which holds the package the
  // stage loads (catalog `package`).
  std::string              package;
  // Fetched by Valtz from a URL of its makers' own, not from a hub vpipe
  // knows (catalog `source`, DESIGN §4u: Practical-RIFE's zips on Google
  // Drive): {"url", "page", "sha256", "bytes", "archive": "zip", "take":
  // [file names]} -- the archive checked by its hash and only the files
  // `take` names kept, under <root>/<hf_path>/<subdir>. Empty: a hub's.
  Json                     source = Json::object();
  std::vector<Capability>  capabilities;
  double                   disk_gb = 0;
  bool                     disk_measured = false;
  std::uint32_t            min_ram_gb = 16;
  // What of it must stay RESIDENT for a token (catalog `resident_gb`; 0:
  // all of `disk_gb`): a Mixture of Experts whose routed experts run from
  // a cache and whose n-gram table is read from disk -- Qwen3.8
  // Flash-Next's 128.6 GB, of which 6.8 must stay.
  double                   resident_gb = 0;
  // The context a helper is given at most (catalog `context_tokens`; 0:
  // its own as far as the memory holds its K/V, models::helper_context).
  int                      context_tokens = 0;
  // What a token of its context costs as vpipe books it, where its
  // config.json cannot say (catalog `context_bytes_per_token`; 0: its K/V
  // as the config gives it, models::language_context): DeepSeek-V4.1-
  // Flash's compressed latents and index keys (3,200 bytes), its rotary
  // table's 512 and its indexer's scores, which grow with the context --
  // ~7,900, measured on the M5 Ultra between 131,072 and 1,048,576
  // tokens, in place of the 80 KB a token its heads would read as. Its
  // context is then counted against what it holds beside its expert
  // cache (held_beside_cache_gb) and that cache, not its size on disk.
  std::int64_t             context_bytes_per_token = 0;
  // Its routed experts' bytes on disk (catalog `experts_gb`; 0: all of
  // `disk_gb` but its resident part) and the least cache vpipe runs them
  // with (`expert_cache_floor_gb`): DeepSeek V4.1 Flash's oQ4e 288.8 GB
  // and two layers' 14.4 -- its n-gram tables, 122.9 GB, read by row from
  // disk and never cached, the rest.
  double                   experts_gb = 0;
  double                   expert_cache_floor_gb = 0;
  // The share of the GPU's working set Auto's cache is sized within
  // beside the Mac's memory less vpipe's 8 GB of headroom (catalog
  // `expert_cache_gpu_share`; 0: the memory alone): DeepSeek's 0.85, the
  // room vpipe keeps for a forward's transient buffers. A Qwen MoE's Auto
  // is sized by the memory alone, and a cache ASKED FOR may take the
  // whole working set (Controller::asked_budget_); DeepSeek's stays in
  // its share -- past it, a cache paged (46 s a token).
  double                   expert_cache_gpu_share = 0;
  // The working memory vpipe books beside such a model's context, GB --
  // a long prompt's piece, its tower's encode of the largest picture a
  // chat brings (catalog `stream_working_gb`; 0: DeepSeek's measured 7).
  double                   stream_working_gb = 0;
  // A table it reads by row from disk that vpipe may hold in memory
  // instead (catalog `ngram_gb`; vpipe's ngram_resident): Qwen3.8
  // Flash-Next's n-gram embedding, 38.4 GB of its oQ5e pack -- taken only
  // where the model with every expert resident and the table fit. The
  // Agent's N-gram Table (DESIGN §9b). 0: none.
  double                   ngram_gb = 0;
  // What it holds beside its routed experts' cache: `resident_gb` is the
  // least it holds, the cache's floor counted in it -- DeepSeek's 26 GB
  // are ~11.6 of weights and two layers' experts.
  double held_beside_cache_gb() const {
    return resident_gb > expert_cache_floor_gb
               ? resident_gb - expert_cache_floor_gb : 0;
  }
  // Never Auto's pick (catalog `by_name`): chosen by name alone -- an
  // abliterated helper, its makers' alignment taken out; a model too
  // large to be anyone's default.
  bool                     by_name = false;
  int                      rank = 0;
  // Per-capability overrides of `rank` (catalog `rank_for`): one model
  // can be the pick for one job and not another -- FLUX.2-klein is the
  // fast text-to-image model, Qwen-Image 2.1 the better editor.
  std::vector<std::pair<Capability, int>> rank_for;
  std::string              preview_with;  // id of a TAE entry
  std::vector<std::string> requires_models;
  // What it needs ONE of beside it (catalog `requires_one_of`): any of
  // these here will do. MiniMax-H3-Image conditions on MiniMax-H3's text
  // encoder, which FL2VA, Ref2VA and the encoder's own download each
  // carry.
  std::vector<std::string> requires_one_of;
  // What is DOWNLOADED WITH it (catalog `comes_with`): files a model
  // reads that are published as a record of their own -- DeepSeek V4.1's
  // GGUFs read the n-gram table from ISTA-DASLab's repo, 110.6 GB, the
  // backbone's files without it. Usually `requires` too.
  std::vector<std::string> comes_with;
  // What it SEES with where it carries no eyes of its own (catalog
  // `eyes`: a GGUF's vision tower, the release's, beside it): the
  // catalog id -- installed, it sees as a model with `caption` does.
  std::string eyes;
  // Another entry whose files these are (catalog `files_of`): a link of
  // that one's is this one's. The RefMod maker runs on Ref2VA's folder
  // (DESIGN §4s).
  std::string              files_of;
  // VERSIONS of one thing published side by side (catalog `versions`,
  // `version`, `version_of`): lightx2v's Turbo LoRAs come as v1.0 ...
  // v1.3 of one 4-step adapter, each a file of the same repo. Every
  // version is an entry of its own -- downloaded, checked, linked and
  // deleted as any model -- and the LINE is the entry the others name
  // (`version_of`), which presets and families name: its `versions` list
  // them newest first, itself among them. Which one runs is the person's
  // choice, else the newest here (Controller::version_in_use). A recipe
  // records the version it ran, so it is made again with that file.
  std::string              version;      // "v1.3"; "" no versions
  std::string              version_of;   // a version's line; "" a line
  std::vector<std::string> versions;     // a line's, newest first
  std::string              license;
  bool                     gated = false;
  std::string              notes;
  Json                     engine = Json::object();
  // How the model reads a prompt (catalog `prompting`), whatever engine
  // runs it: `reference_tag` -- what the prompt calls an edit's n-th
  // picture ("<image{n}>") -- and `enhance` -- its makers' rewriter
  // instructions, by name, for "generate" and "edit"
  // (assist::rewrite_prompt).
  Json                     prompting = Json::object();
  // The extension it came from (its id and version); "" built in. A
  // recipe made with it records both (params "extension"), so a project
  // opened without it can say what to install.
  std::string              origin;
  std::string              origin_version;
  // A QUANTIZED VARIANT of another model (catalog `quantize`: {"from",
  // "bits", "group_size"}): vpipe's model-quantize makes it from that
  // one, into <download root>/<hf_path> -- nothing to download -- or it
  // is linked where one already is. It runs as its source does: what it
  // leaves out (capabilities, engine, prompting, requires, license, the
  // memory it needs, the family) is its source's.
  std::string              quantize_from;
  int                      quantize_bits = 0;
  int                      quantize_group = 0;
  // COMPRESSIBLE (catalog `compress`: {"parts": [{"target", "options",
  // "options_4bit"}]}): a download of it can be replaced by a copy
  // quantized to 8 or 4 bits, to free disk (Controller::compress_model,
  // DESIGN §8b). Each part is a vpipe model-quantize pass, in order, the
  // first over the download, each next over the one before: `target`
  // the component ("dit", "text_encoder"), `options` the stage's own
  // keys at any width, `options_4bit` those at 4 bits only -- vpipe's
  // own recipes (prepare-klein-9b-4bit's AWQ, H3's quant_modulation).
  // Only models whose engine runs the quantized copy have one. `bits` the
  // widths it is offered at (8 and 4 unless it says: MAGI-2-preview 8
  // alone); a part's `stacks` that its 3-D tensors (MAGI-2's routed
  // experts, [E, 256, I]) are packed too, along their last axis -- for
  // the estimate, never sent to vpipe.
  struct CompressPart {
    std::string target;
    Json        options = Json::object();
    Json        options_4bit = Json::object();
    bool        stacks = false;
  };
  std::vector<CompressPart> compress;
  std::vector<int>          compress_bits;   // offered widths, 8 first
  // What its files ARE, for a folder or file offered for it -- a link,
  // a compressed copy -- to be checked against (catalog `check`;
  // models/model-check.h): `is` {"<file>.json": "<name>" | [names]} --
  // the class, model type or architecture that JSON file names --
  // `files` paths that must be there, `tensors` words some tensor name
  // of a single-file model holds ("lora").
  Json                     check = Json::object();

  bool has(Capability c) const;
  int rank_in(Capability c) const;
};

// A FAMILY, as Settings > Capabilities lists models (catalog
// `families`): what it makes -- its FEATURES, each a kind of work a
// person asks for -- and everything it runs with, each listed by a
// label of its own ("FL2VA", "6-step Turbo LoRA (larryvrh)"). Every
// catalog model is a member of one family.
struct Family {
  // "video-gen", "video-edit", "image-gen", "image-edit", "audio-gen",
  // "speech-gen", "helper", "video-upscale", "image-upscale".
  static constexpr const char* kFeatures[] = {
    "video-gen", "video-edit", "image-gen", "image-edit", "audio-gen",
    "speech-gen", "helper", "video-upscale", "image-upscale"};

  struct Member {
    std::string model;  // a catalog id
    std::string label;
  };
  std::string              id;
  std::string              name;
  std::vector<std::string> features;
  std::vector<Member>      members;
  // The attribution its license asks a product to show (catalog
  // `credit`: ACE Music's "ACE Music" linked to acemusic.ai), shown in
  // Capabilities beside the family's name; empty where none is asked.
  std::string              credit_name, credit_url;
};

// The longest side a picture model makes, by its engine block
// (`engine.vpipe.max_edge`: FLUX.3 Image Klein's 4096); 0 when it says
// nothing -- the size is then the engine's to refuse.
int max_edge(const ModelEntry& e);

// The room a helper's REASONING is given past its reply's own budget, by
// how hard it is asked to think: off nothing, low 4,096, medium and on
// 8,192, high (vpipe's xhigh) 16,384 tokens -- or the model's own
// (`engine.vpipe.thinking.room`: {"low": n, ...}). Never below what a
// model that always reasons writes (`engine.vpipe.reasoning_tokens`:
// Inkling 2's 4,096, its "off" too). A flat 8,192 at every level had a
// high-effort reply of a long clip's prompt spill its reasoning into the
// answer's budget: 10,906 of 12,288 written, Bonsai 2 27B.
int reasoning_room(const ModelEntry& e, std::string_view level);

// The capabilities that make a feature: video-gen is text- or
// image-to-video, video-edit reference-to-video, and so on.
std::vector<Capability> feature_capabilities(std::string_view feature);

// A part of a contribution the catalog did not take: `item`
// ("model:acme-v1", "family:acme", "auto:image/generate:acme-v1",
// "skill:acme-t2v", "recognize:2", "plugin:plugins/acme.so"), `why` a
// stable code ("duplicate-id", "unknown-capability",
// "unknown-reference", "two-families", "unknown-feature", "needs-feature",
// "needs-shape", "bad-entry", "bad-path", "missing-file", "too-large"),
// `detail` English for the log.
struct Withheld {
  std::string item;
  std::string why;
  std::string detail;
};

// Who contributes: an extension ("" = the built-in catalog), where its
// files are (skills), and the language its text is read in (the UI's;
// it is fixed for a run).
struct Contributor {
  std::string           id;
  std::string           version;
  std::filesystem::path dir;
  std::string           language;
};

class Catalog {
public:
  static Result<Catalog> builtin();
  static Result<Catalog> parse(const Json&);

  // An EXTENSION's contribution laid over what is here (its manifest
  // upgraded to the current interface, ext/extension.h): models,
  // families (new ones, or members and features added to one that is
  // here), Auto's lists (appended, or each id `before` another), weight
  // recognition rules (`recognize`, ahead of those already here) and
  // enhancement skills (`skills`, read from the package). Each is checked
  // as the built-in catalog is; what does not hold is withheld and the
  // rest taken -- a capability from a newer Valtz, a broken reference or
  // a taken id costs that entry, not the package. Text (names, notes, a
  // tuning option's label) is read in `who.language`.
  std::vector<Withheld> add(const Json& contribution,
                            const Contributor& who);

  // An enhancement skill's instructions (catalog `skills`, a model's
  // `prompting.enhance`); null when there is none of that id.
  const std::string* skill(std::string_view id) const;
  // The rules that file a dropped weight file (models/tuning.h
  // classify_checkpoint), first match wins: an extension's, in load
  // order. Each carries its "origin".
  const Json& recognize_rules() const noexcept { return _recognize; }

  const std::vector<ModelEntry>& models() const noexcept { return _models; }
  const ModelEntry* find(std::string_view id) const;
  const ModelEntry* find_by_hf_path(std::string_view) const;
  // Entries serving `c`, best rank first.
  std::vector<const ModelEntry*> serving(Capability c) const;

  // AUTO: the models a modality ("image" | "video" | "audio") tries for
  // an op ("generate" | "edit"), in priority order (catalog `auto`). The
  // first that this machine can run is the pick (Controller::
  // auto_models). A list, not a ranking, so it can say what a person
  // would choose; an LLM may choose later.
  const std::vector<std::string>& auto_order(std::string_view modality,
                                             std::string_view op) const;

  const std::vector<Family>& families() const noexcept { return _families; }

private:
  // `strict`: the first problem fails the whole (the built-in catalog).
  Result<std::vector<Withheld>> merge_(const Json& doc,
                                       const Contributor& who,
                                       bool strict);
  std::vector<std::string>& auto_list_(const std::string& modality,
                                       const std::string& op);

  std::vector<ModelEntry> _models;
  std::vector<Family>     _families;
  // {modality, op} -> ids
  std::vector<std::pair<std::pair<std::string, std::string>,
                        std::vector<std::string>>> _auto;
  std::vector<std::pair<std::string, std::string>> _skills;  // id, text
  Json                    _recognize = Json::array();
};

void to_json(Json&, const ModelEntry&);

// Where `e`'s OWN files go in a models folder `root`: <root>/<hf_path>
// [/<subdir>][/<file>] -- or, a folder it shares (catalog `only`), each
// of its paths there. What another model's download, move or delete must
// leave alone.
std::vector<std::filesystem::path>
places_in(const ModelEntry& e, const std::filesystem::path& root);

// What `e` needs beside it is here: every model of its `requires`, and
// one of its `requires_one_of` -- `here` says whether a model is.
bool needs_met(const Catalog& cat, const ModelEntry& e,
               const std::function<bool(const ModelEntry&)>& here);

}

#endif
