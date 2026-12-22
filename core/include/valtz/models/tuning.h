// A generation's ACCELERATION and QUALITY options: what the Favor
// selector's presets settle for a model, and what its Custom changes.
//
// A preset (speed | balanced | quality -- the app's Fast, Med, Fine) is
// the catalog's per-preference table when the model has one
// (`engine.vpipe.presets.<preference>`): its step count, its few-step
// adapter -- `turbo`, candidate LoRAs in order, the first installed taken,
// each with its own step count and sigma shifts; [] for none -- and any
// option below by its key (sol_attn, sol_tau, sage_attn, i8_gemm,
// motion_cache, ...). What a table leaves out: int8 GEMMs on for speed and
// balanced wherever the GPU has matrix cores (the M5's neural
// accelerators), the catalog's `generate.i8_gemm` for quality; the steps
// and the model's `turbo` block as before; the rest off. A preset whose
// candidates are none of them installed NEEDS one (missing_loras): the
// app asks for it to be downloaded rather than run something else. Custom is every option at a value of the user's, starting
// from a preset's. ONE DEFINITION: the options a family offers, their
// ranges, whether this Mac and this install can have them, and how they
// constrain each other are decided here; the app draws what this says
// and the controller builds the job from the values it settles, so a
// value the panel shows is the value that runs.
//
// The options (keys as vpipe spells them, where it has them):
//   steps          int     denoising steps
//   loras          list    the LoRAs: [{"path", "scale", "on"}] -- the
//                          scale -2..2, a negative one subtracting the
//                          adapter; a preset's is the catalog's few-step
//                          Turbo LoRA (`turbo.lora`, its file), on;
//                          others are one's own. Up to eight on: vpipe's
//                          slots, `lora` .. `lora8` (seven with
//                          HyperFlow, which takes the other). An older
//                          "turbo" override (true / false / the
//                          catalog's id / a file) still reads, into the
//                          list
//   dits, vaes     list    community checkpoints for the DiT and the VAE:
//                          [{"path", "on"}] -- a .safetensors or a folder;
//                          the one on runs in place of the model's own
//   hyperflow      bool    H3: Video Rebirth's 8-step flow-map adapter,
//                          in the first LoRA slot, the Turbo LoRA off;
//                          brings its own grid, so the steps are its 8
//   vdn            bool    H3: the VDN linear attention branch; replaces
//                          Sol-Attn on the blocks it covers
//   vdn_range      int     with vdn: how far its SOFTMAX half reaches --
//                          the query's chunk (5 latent frames) and this
//                          many either side, the linear half beyond
//                          (vpipe's `vdn_range`); the checkpoint's (its
//                          catalog `vdn.range`, 1) by default -- or,
//                          where the model's stage takes one a step
//                          (catalog `accel`: `vdn_range_steps`, MiniMax
//                          H3 FL2VA, its refiner), a SCHEDULE as sol_tau's:
//                          "2,1,1", a reach a denoising step
//   pika_flex      bool    H3: Pika H3 Flex, Pika Labs' six-step
//                          post-training of either partition -- its
//                          adapter in the first LoRA slot, the Turbo LoRA
//                          off -- sampled as its manifest states (its own
//                          grid at shifts 12 / 3, each step re-noised:
//                          vpipe reads it beside the file), so the steps
//                          are its 6; a clip's keyframes shown to the
//                          prompt encoder too, as its release does. No
//                          preset runs it
//   anyflow2       bool    H3: AnyFlow 2.0, NVlabs' four-step
//                          distillation of either partition -- its adapter
//                          in the first LoRA slot, the Turbo LoRA off --
//                          sampled on the grid its inference.yml states
//                          (Euler at shifts 12 / 3: vpipe reads it beside
//                          the file, and folds its curvature heads a step
//                          at a time), so the steps are its 4. No preset
//                          runs it
//   pi_h3          bool    H3 FL2VA: pi-H3, Lakonik's pi-Flow 2- or
//                          4-step distillation -- its adapter in the first
//                          slot, the Turbo LoRA off, over the PRUNED DiT
//                          (catalog `pi_h3.dits`: generate-video's
//                          dit_dir) -- its grid read by vpipe off its
//                          header, so the steps are its own; no preset
//   pi_h3_steps    choice  "4" | "2": which distillation (needs pi_h3)
//   pi_h3_vae      bool    the adapter decoded by the video VAE; off (the
//                          default) its DWD one, the last step decoded to
//                          frames by its pixel head, no VAE decoder (the
//                          release's recommendation)
//   ultraframe     bool    H3 Ref2VA: DWD UltraFrame -- its adapter in the
//                          first slot, the Turbo LoRA off, over the PRUNED
//                          Ref2VA DiT (catalog `ultraframe.dits`), the clip
//                          made in TWO STAGES: drafted at `draft_scale` of
//                          the size, its latent enlarged by the LMS
//                          upscaler, refined at the size and decoded by its
//                          pixel head; its grid its own; no preset
//   ultraframe_mode
//                  choice  "fast" (2 + 1 steps) | "cinema" (3 + 1) |
//                          "draft" (1 + 1): the release's two-stage mode
//   ultraframe_upscaler
//                  choice  what enlarges the draft: "latent" (the LMS
//                          upscaler, the release's) or a PIXEL upscaler of
//                          catalog `ultraframe.upscalers` -- "relayvsr" |
//                          "relayvsr-x2" | "kandinsky" |
//                          "ultrasharp" -- over the draft's
//                          frames, encoded back to a latent by H3's VAE
//   ultraframe_noise
//                  real    the level the enlarged draft is noised to for
//                          the refine: the mode's own, which the adapter
//                          was trained at; lower keeps more of the draft
//   ultraframe_vae bool    (a pixel upscaler) the draft's frames by H3's
//                          VAE in place of the adapter's pixel head:
//                          crisper, with more contrast and some fringes
//   two_pass       bool    H3 FL2VA / Ref2VA: the clip made in TWO PASSES
//                          on the model's own DiT, as a ComfyUI graph's
//                          two samplers: drafted smaller with the steps,
//                          schedule and LoRAs above, enlarged, then
//                          refined at the size, its sound carried through
//                          both; no preset. A LoRA of the list runs in both
//                          or one: its "pass" (0 both | 1 | 2). Or by a
//                          refiner of NVIDIA's (two_pass_by): on by itself
//                          past the size the model was trained at
//   two_pass_by    choice  "own" | "regenerate" (Open-H3-Regenerate-2K) |
//                          "regenerate-ic" (in context): what refines the
//                          enlarged draft; a refiner's own options follow
//                          kRegeneratePrefix
//   two_pass_size_by
//                  choice  "ratio" | "edge": how the draft's size is said
//                          -- UltraFrame's too
//   two_pass_scale real    its side, of the clip's (0.25-1)
//   two_pass_edge  int     its short side in pixels (a refiner's 768)
//   two_pass_upscaler
//                  choice  "latent" | ultraframe_upscaler's pixel ones
//   two_pass_noise real    the noise the second pass starts from
//   two_pass_steps int     and its steps -- under a method with a grid of
//                          its own (catalog `two_pass.methods`: HyperFlow,
//                          Flash, Pika H3 Flex, AnyFlow 2.0), that grid's
//                          last ones, the noise theirs
//   two_pass_sigmas
//                  sigmas  its schedule as run, in place of those two
//                          ("0.636,0.498,0.1579,0")
//   hyperflow_flash
//                  bool    H3 FL2VA / Ref2VA: HyperFlow H3 Flash, Video
//                          Rebirth's compressed few-step DiT (catalog
//                          `hyperflow_flash.dit`: generate-video's
//                          dit_dir) -- its own two-time grid, the Turbo
//                          LoRA off, shifts 12 / 3; no preset
//   hyperflow_flash_steps
//                  choice  "6" | "4" | "8": its grid (needs it)
//   taomate        bool    H3: TaoMate's streaming METHOD -- the base
//                          model writes the soundtrack, its adapter (in
//                          the first LoRA slot, the Turbo LoRA off) the
//                          video in chunks against a clean K/V cache, 3
//                          steps a chunk. A preset runs it from the
//                          catalog's `taomate.min_ram_gb` (its cache
//                          alone is ~18 GB at 480p); text to clip only
//   taomate_lora   bool    H3, with taomate: its adapter run as an
//                          ordinary LoRA instead -- 3 steps, no
//                          soundtrack pass, no chunks, no cache -- at
//                          TaoMate's own shifts (`taomate.lora_only`:
//                          12 / 3); a clip may open on a picture
//   sol_attn       bool    Sol-Attn block routing
//   sol_threshold  choice  its flavour: "diag" (the key centroids'
//                          per-channel variance, vpipe's default) or
//                          "exact" (their full covariance, the published
//                          Sol-Attn's)
//   sol_tau        real    its threshold, in standard deviations -- or,
//                          where the model's stage takes one a step
//                          (catalog `accel`: `sol_tau_steps`, MiniMax
//                          H3), a SCHEDULE: "1,1.5,1.75", a value a
//                          denoising step, the last for the steps after
//   spark_attn     bool    Spark-Attn (Spark-H3), Sol-Attn's alternative
//                          on H3's attention: the video's queries and keys
//                          regrouped per head, a share of key blocks
//                          exact, the rest one reweighted term each.
//                          Excludes sol_attn; where the catalog's `accel`
//                          names it and the engine runs it
//   spark_topk     real    its share of key blocks kept exact, (0, 1]
//   spark_mode     choice  which of its parts run: "full" (the default),
//                          "reblock_only", "reweight_only", "topk_only"
//   motion_cache   bool    H3: MotionCache, reused forwards
//   sage_attn      bool    SageAttention's int8 QK (M5 matrix cores)
//   sage_pv8       bool    ...its P*V in int8 too (needs sage_attn); off
//                          in every preset. Where the catalog's `accel`
//                          names it (MiniMax H3 and the picture models
//                          vpipe gave it)
//   sage_pv8_all_rows bool H3: ...on the prompt's and the soundtrack's
//                          rows too (needs sage_pv8)
//   i8_gemm        bool    int8 block GEMMs (M5 matrix cores)
//   i8_gemm_tier   choice  which: "accurate" (groups of 64, the default),
//                          "fast" (rotated int8 weights in groups of
//                          512), "token" (int8 a row by a token, rotated),
//                          "token_plain" (unrotated) -- faster down the
//                          list, further from the dense picture. Only
//                          where the catalog's `accel` names it (vpipe's
//                          Qwen-Image 2.1 and MiniMax H3 DiTs). With
//                          ane_ffn on, "fast" is withheld (Accurate):
//                          the Neural Engine runs no grouped int8
//   vae_i8_gemm    bool    the VAE's int8 -- its 3x3 convs and its
//                          attention's GEMMs -- as vae-decode / vae-encode
//                          take `i8_gemm` (M5 matrix cores); off in every
//                          preset. Where the catalog's `accel` names it
//                          (vpipe's Qwen-Image codec: Qwen-Image 2.1)
//   vae_i8_gemm_tier choice  which convs: "accurate" (the residual
//                          blocks', the default), "fast" (every 3x3)
//   ane_ffn        bool    the block's feed-forward on the Neural Engine,
//                          rows split with the GPU
//   ane_qkv        bool    its q|k|v projection there too (needs ane_ffn)
//   ane_int8       bool    the Neural Engine's modules in int8, W8A8
//                          (vpipe's `ane_int8`, needs ane_ffn; macOS
//                          26): lossy, off in every preset. Where the
//                          catalog's `accel` names it
//   ane_int8_tier  choice  which: "token" (rotated per 256, a step a
//                          row and a token), "token_plain" (unrotated)
//                          -- the GPU's tiers of those names on the
//                          ANE's rows. Both FOLLOW i8_gemm_tier while
//                          it is in force at one of them (int8 GEMM on,
//                          matrix cores): ane_int8 on, the same tier.
//                          tuning_options' "set_by" names what another
//                          option set so
//   video_shift    int     H3: the video schedule's sigma shift
//   audio_shift    int     H3: the audio schedule's
//   shift          real    an image family's scheduler shift (Krea 2's
//                          is 0.3, so not a whole number) -- or its
//                          config stage's (`config_shift`: MOSS-Image's
//                          5)
//   sampler        choice  the integrator (vpipe's diffusion-sampler-
//                          select on the generating stage's sampler
//                          port): "auto" -- the model's own, no stage --
//                          then the catalog's `engine.vpipe.samplers`
//                          (Krea 2, FLUX.2 klein, Qwen-Image 2.1, Z-Image:
//                          euler, heun, dpmpp_2m, dpmpp_sde, dmd; MiniMax
//                          H3 and its picture models: euler, dmd,
//                          res_multistep). Under H3's flow-map adapters
//                          (HyperFlow, Flash) Euler alone; pi-H3 and
//                          TaoMate withhold all but auto
//   sigmas         sigmas  a picture's schedule AS RUN (ComfyUI's SIGMAS):
//                          "1,0.9,0.5,0" -- a terminal 0 added, strictly
//                          falling from at most 1; "" none -- on
//                          scheduler-select's `sigmas` (catalog
//                          `engine.vpipe.sigmas` "scheduler": Krea 2,
//                          FLUX.2 klein, Qwen-Image 2.1, Z-Image), in
//                          place of the grid the steps and `shift` make
//   video_sigmas,
//   audio_sigmas   sigmas  MiniMax H3's two (`sigmas` "config": its model
//                          config's `sigmas` and `audio_sigmas`), each in
//                          place of its shift's grid; the audio given none
//                          follows the video's through the two shifts.
//                          TaoMate's method clears them (it runs its own).
//                          A list SETS the steps (its sigmas less one: the
//                          video's, else the audio's, else a picture's)
//                          and its shift's place -- tuning_options'
//                          "set_by" names it for "steps" and the shift
//   <declared>            a family's OWN options (catalog
//                          `engine.vpipe.options`, an extension's
//                          knobs): bool / int / real, with the text the
//                          panel shows ("label", "note", "help",
//                          "group"); the graph builder lays the value on
//                          the stage the option names ("generate", or the
//                          family's "config" stage)
// A family offers the ones its catalog `engine.vpipe` block names: the
// acceleration tiers vpipe applies to it (`accel`), its adapters and
// branch (`turbo`, `hyperflow`, `vdn`), its shifts (`config`'s, or a
// `scheduler`). An UPSCALER (role "upscale": FlashVSR, VOSR) offers its
// acceleration tiers alone -- it restores in its own step, with no
// adapter or checkpoint of one's own -- and Settings › Upscaling sets
// them (Controller::upscale_settings), there being no card to.

#ifndef VALTZ_MODELS_TUNING_H
#define VALTZ_MODELS_TUNING_H

#include "valtz/base/json.h"
#include "valtz/models/catalog.h"

#include <filesystem>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace valtz::models {

// How many runtime LoRAs vpipe applies at once to an image or video DiT:
// its stages' slots, `lora`, `lora2` .. `lora8` (engine::kLoraSlots, the
// engine's half, is held equal to it).
inline constexpr int kLoraSlots = 8;

// The options of a model's REFINER, offered beside the model's own
// (TuningContext::refiner): each refiner option's key after this.
inline constexpr std::string_view kRegeneratePrefix = "regenerate_";

// pi-H3's adapter chosen by settled values (or overrides): "4-dwd",
// "2-dwd", "4" or "2" -- `pi_h3_steps` (4 by default) and `pi_h3_vae`
// (off: DWD) -- the key of the catalog's `pi_h3.adapters`.
std::string pi_h3_key(const Json& values);

// Two passes on the model's OWN DiT in settled values: on, and not by a
// refiner (`two_pass_by`; a recipe from before it, the model's own).
bool own_two_pass(const Json& values);

// The size a clip of `width` x `height` is DRAFTED at, as settled values
// say (`two_pass_size_by`: a share of it, or its short side in pixels),
// its shape on a grid of `align`; `scale` the share where none is said.
// Never past the clip's own size -- a short side as long as the clip's,
// or longer, is the clip's: nothing to enlarge.
std::pair<int, int> draft_size(const Json& values, int width, int height,
                               int align, double scale = 0.8);

// What decides availability beyond the catalog: this install and Mac.
struct TuningContext {
  bool turbo_installed = false;      // the catalog `turbo.lora` entry
  std::string turbo_name;            //   its name, as listed
  std::string turbo_path;            //   and its file
  Json        turbo_config = Json::object();  // its version's shifts
  bool hyperflow_installed = false;  // `hyperflow.lora`
  bool pika_installed = false;       // `pika_flex.lora`
  bool anyflow2_installed = false;   // `anyflow2.lora`
  // pi-H3 (`pi_h3`): a pruned DiT it runs over (`dits`, the first here)
  // and the adapters here, by their key ("4-dwd", "2-dwd", "4", "2") --
  // each the VERSION of its line in use (1.0, 1.5: Capabilities' pop-up),
  // which `pi_adapter_ids` names for every key, here or not.
  bool pi_dit_installed = false;
  std::set<std::string> pi_adapters;
  std::map<std::string, std::string> pi_adapter_ids;
  // DWD UltraFrame (`ultraframe`, Ref2VA's): its adapter, a pruned DiT
  // it runs over (`dits`) and its LMS latent upscaler, all three here.
  bool ultraframe_installed = false;
  // Its PIXEL upscalers runnable here (`ultraframe.upscalers`' keys whose
  // model is installed, where the engine hands a draft out as frames).
  std::set<std::string> ultraframe_upscalers;
  // TWO PASSES (`two_pass`): the engine carries a clip through a second
  // pass, and what can enlarge its draft here -- "latent", and the pixel
  // upscalers' keys.
  bool two_pass = false;
  std::set<std::string> two_pass_upscalers;
  // The engine runs a second pass under a method with a grid of its own.
  bool two_pass_grids = false;
  // The engine takes Spark-Attn where the model's stage does (catalog
  // `accel`: `spark_attn`; Engine::spark_attention).
  bool spark = false;
  // The refiners running here, as `two_pass_by` names them ("regenerate",
  // "regenerate-ic"), the one a clip takes by itself (`refiner`'s), and
  // whether it does: the clip is PAST the size the model was trained at
  // and is not asked for in one pass.
  std::set<std::string> two_pass_refiners;
  std::string refiner_by = "regenerate";
  bool past = false;
  bool flash_installed = false;      // `hyperflow_flash.dit`
  bool taomate_installed = false;    // `taomate.lora`
  bool vdn_installed = false;        // `vdn.branch`
  // The catalog models installed (or downloading) a declared option
  // names by `requires_model` (RelayVSR's 2x checkpoint): one not here
  // offers its option "not-installed".
  std::set<std::string> models_here;
  // HardwareInfo::gpu_matrix_cores; without them a preset is its table
  // with `without_matrix_cores.<preference>` laid over it.
  bool matrix_cores = false;
  // The rest of the machine (HardwareInfo): what decides whether Fast and
  // Med put the Neural Engine to work beside a GPU without matrix cores.
  std::uint32_t gpu_cores = 0;
  std::uint32_t ane_cores = 0;
  std::uint32_t ram_gb = 0;
  // The request CONTINUES a clip (a Ref2VA continuation): a preset is
  // the catalog's `continuation.<preference>` laid over its
  // `presets.<preference>` -- a few-step adapter that keeps a picture
  // well may not keep a clip's place.
  bool continuation = false;
  // The request FOLLOWS A CONTROL CLIP (FL2VA's ControlNet): a declared
  // option `"when": "control"` (its strength) is offered only then.
  bool control = false;
  // Every LoRA of the model's family the catalog lists, by id: its name,
  // and its file when installed ("" when not) -- what a preset's table
  // picks its adapter from.
  struct Lora {
    std::string name;
    std::string path;
    // As Settings > Capabilities lists it ("8-step Turbo LoRA, FL2VA
    // (lightx2v)"); "": its name.
    std::string label = {};
    // The shifts its VERSION was distilled at (catalog `engine.vpipe.
    // config` on the LoRA: lightx2v's Ref2VA 4-step v0.1 at 12, v1.0 at
    // 6), laid over the preset's for it.
    Json config = Json::object();
  };
  std::map<std::string, Lora> loras;
  // The model's REFINER past the size it was trained at, where it runs
  // here (catalog `regenerate`'s `with`: MiniMax H3 FL2VA's Open-H3-
  // Regenerate-2K; DESIGN §4q): its options -- the refine's Sol, Sage,
  // int8 tier, the Neural Engine's share, its Fast Decoder -- are offered
  // beside the model's, each key after kRegeneratePrefix, preset at what
  // the refine runs out of Custom: `refiner_values`, the refiner's own as
  // Settings › Upscaling keeps them, with the preference's own refine
  // laid over (the model's `regenerate.presets.<preference>`). Null: none
  // offered.
  const ModelEntry* refiner = nullptr;
  Json refiner_values = Json::object();
  // The refiner's fast decoder (its catalog `regenerate.fast_decoder`)
  // is installed or coming: its Fast Decoder can be had.
  bool fast_decoder_installed = false;
};

// The steps `preference` runs on `m`: with `turbo`, its turbo block's
// table; without, the preset's own count (`presets.<preference>.steps`),
// else the catalog's per-preference table, else the model's default
// scaled x0.5 / x1 / x1.5. An edit's defaults (`edit.defaults`) come first.
int preset_steps(const ModelEntry& m, std::string_view preference,
                 bool edit, bool turbo);

// The LoRAs `preference` needs on `m` and does not have: its table's
// candidates, when none of them is installed -- [{"id", "name"}], in the
// table's order; [] when it needs none, or has one. TaoMate or Pika H3
// Flex in the adapter's place needs none -- as the preset runs it, or as
// `overrides` say: turned off there, the preset's LoRA is needed again.
Json missing_loras(const ModelEntry& m, const TuningContext& ctx,
                   std::string_view preference,
                   const Json& overrides = Json());

// The weights Custom had on that are not there, so left out: each
// LoRA's, DiT's and VAE's file marked "wanted" in settled `values`
// (resolve_tuning), in list order.
std::vector<std::string> left_out(const Json& values);

// The options `m` offers, as the app draws them:
//   {"family", "preference",
//    "values": {key: value, ...},      settled (see resolve_tuning)
//    "turbo": the preset's adapter, {"id", "name", "steps"} or null,
//    "missing": missing_loras,
//    "set_by": {key: the choice that set it, as values stand -- the
//      ANE's int8 by the GPU's tier: not changed in the panel},
//    "options": [{"key", "type": "bool" | "int" | "real" | "list" |
//                   "choice",
//                 "available": bool, "why": "" | "not-installed" |
//                   "needs-matrix-cores" | "own-schedule",
//                 "min", "max", "step" (numbers),
//                 "choices": [a choice's values, in order],
//                 "schedule": true where a real or an int takes a
//                   value a step too (its value then a number or
//                   "1,1.5,1.75"),
//                 "excludes": [keys turned off with it on],
//                 "fixes": {key: value while it is on},
//                 "needs": key it refines (sol_tau: sol_attn),
//                 "withheld": {switch: [a choice's values withheld
//                   while it is on]} (i8_gemm_tier: {"ane_ffn":
//                   ["fast"]}),
//                 "follows": the choice that sets it while in force,
//                 "extra": the loras list's {"slots", "turbo" (the
//                   catalog Turbo LoRA's file), "names" (file: name),
//                   "steps_on", "steps_off", "shift_off", "fast": the
//                   model's ACCELERATION LoRAs -- its `turbo` block's
//                   and its presets' candidates, not HyperFlow's, Pika
//                   H3 Flex's or TaoMate's (switches of their own) --
//                   each {"id",
//                   "name", "path" ("" not installed), "steps",
//                   "config": the shifts it runs at}, fewest steps
//                   first: Custom's quick pick}}, ...]}
// in the order a panel lists them.
Json tuning_options(const ModelEntry& m, const TuningContext& ctx,
                    std::string_view preference, bool edit,
                    const Json& overrides = Json::object());

// The values `m` runs with: `preference`'s, with `overrides` (keys of
// the list above) laid on -- held to their ranges, an option this
// install or Mac cannot have back at its preset value, and the rules
// applied (HyperFlow: a LoRA slot, not the Turbo LoRA, its 8 steps; VDN:
// no Sol-Attn; the steps following the Turbo LoRA turned the other way).
// Only the keys the family offers.
Json resolve_tuning(const ModelEntry& m, const TuningContext& ctx,
                    std::string_view preference, bool edit,
                    const Json& overrides = Json::object());

// What a dropped weight file (or folder) is, read from it: "lora" (its
// tensors are low-rank pairs), "vae" (encoder / decoder tensors, a VAE
// config, or a Comfy-Org VAE component), "dit" (another model -- or a
// Draw Things checkpoint of a DiT vpipe reads, models/drawthings.h),
// "refmod" (not weights at all: MiniMax H3 reference latents, told by its
// tensors and metadata -- media/refmod.h; a reference for the prompt's
// row), or "" (not weights this can read). A guess the panel files it by;
// vpipe decides whether it can run it.
std::string checkpoint_kind(const std::filesystem::path& path);

// What a dropped weight file is, by the catalog's recognition rules
// first (Catalog::recognize_rules: an extension knows its own
// checkpoints), then by checkpoint_kind:
//   {"kind": "lora" | "dit" | "vae" | "", "family": the family a rule
//    names ("" by the heuristics; a Draw Things checkpoint's by its
//    tensors), "origin": the extension whose rule
//    matched}.
// A rule: {"kind", "family", "class_name": [a diffusers folder's
// _class_name, any of], "keys_any": [a tensor name contains one],
// "keys_all": [each is in some tensor name], "metadata": {key: glob of
// its value in the header's __metadata__, '*' any run}} -- every
// condition it states must hold, and one that states none never does.
// A DIAL file's own words (ComfyUI-Dials' metadata): {"name",
// "family", "description"?, "negative"? / "positive"? (its two sides),
// "notes"?, "neg_useful"? / "pos_useful"? (strengths found useful)}.
Json dial_about(const std::filesystem::path& file);

Json classify_checkpoint(const std::filesystem::path& path,
                         const Json& rules);

// A LoRA as the file vpipe loads, as the LoRA list spells it: a folder (a
// PEFT export, a Hub repo) by its adapter_model.safetensors, else its
// largest .safetensors; one spelling for one file.
std::string lora_file(const std::filesystem::path& path);

}

#endif
