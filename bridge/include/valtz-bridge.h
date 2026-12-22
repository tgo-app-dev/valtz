// ValtzBridge -- the only C++ the SwiftUI app sees.
//
// Swift imports this header directly (Swift/C++ interop, module
// "ValtzBridge"). It is deliberately NARROW and FLAT:
//
//   * no core headers: Swift's importer never parses nlohmann/json,
//     LMDB or vpipe, so interop stays fast and a core refactor cannot
//     break the Swift build;
//   * requests and results are JSON strings, decoded with Codable on the
//     Swift side -- the same shapes the event stream uses;
//   * nothing throws (a C++ exception unwinding into Swift is fatal);
//     failures come back as {"ok": false, "code": ..., "message": ...};
//   * nothing calls INTO Swift. The app pulls events with next_event()
//     on its own thread; live preview pixels are fetched by token as a
//     retained CGImage (a video's, as an array of them).

#ifndef VALTZ_BRIDGE_H
#define VALTZ_BRIDGE_H

#include <CoreGraphics/CoreGraphics.h>
#include <CoreVideo/CVPixelBuffer.h>
#include <IOSurface/IOSurfaceRef.h>

#include <cstdint>
#include <string>

#if __has_include(<swift/bridging>)
#include <swift/bridging>
#else
#define SWIFT_IMMORTAL_REFERENCE
#endif

namespace valtz::bridge {

struct Event {
  bool          valid = false;
  std::string   json;          // {"seq", "kind", "job", ...}
  std::uint64_t image_token = 0;  // non-zero: a preview frame is waiting
};

class Core {
public:
  // `config_json`: {"with_engine": bool, "model_roots": [...]} (all
  // optional). Returns nullptr on failure; see create_error().
  static Core* create(const std::string& config_json);
  static std::string create_error();

  std::string version() const;
  std::string engine() const;
  std::string hardware_json() const;
  // The machine's live load, as vpipe's status bar reads it: {"gpu_util_pct",
  // "ane_util_pct", "phys_footprint_bytes", "phys_total_bytes",
  // "sys_used_bytes" (the whole Mac's, as Activity Monitor counts it),
  // "gpu_tflops", "ane_tflops", "peak_tflops" (the arithmetic achieved,
  // and its highest this run), "fleet" (the same for the fleet, with a
  // member connected), ...} (Controller::machine_status; each key absent
  // when unavailable). Poll at a steady pace: the ANE's is a delta since
  // the last call.
  std::string machine_status_json() const;
  // What the engine holds in memory, by what holds it -- the status
  // bar's RAM popover: {"warm": [{"kind", "dir", "bytes", "kv_bytes",
  // "seconds", "model", "name", "role", "estimated"?}], "weights":
  // [{"dir", "bytes", "holders", "parked", "model"?, "name"?}],
  // "kv_bytes", "pooled_bytes", "wired_used", "wired_limit",
  // "gpu_allocated"} (Controller::memory_held; {} without an engine).
  std::string memory_held_json() const;
  // Settings › General › Memory's wired limit (Controller::wired_limit):
  // {"ok": true, "chosen", "automatic", "min", "max", "in_force", "used"
  // -- bytes -- "pending"}; and one set (bytes, 0 Automatic) -> {"ok"}
  // or an error (kWiredLimitRange).
  std::string wired_limit_json() const;
  std::string set_wired_limit(std::uint64_t bytes);
  // Settings › General › Reproducibility (Controller::reproducibility):
  // {"ok": true, "skip_autotune", "lock_ane_split", "ane_share",
  // "ane_share_int8"}; and either of the two switches set ({"skip_autotune":
  // bool, "lock_ane_split": bool}) -> the same document, or an error.
  std::string reproducibility_json() const;
  std::string set_reproducibility(const std::string& request_json);
  // Settings › General › Generations' names of generated assets
  // (Controller::asset_naming): {"ok": true, "generated": "type" |
  // "summary", "summarizer": "micro" | "helper" | "", "model"}; and it
  // set ({"generated": ...}) -> the same document, or an error.
  std::string asset_naming_json() const;
  std::string set_asset_naming(const std::string& request_json);
  // Settings > Capabilities (Controller::capability_tree): the model
  // families, their features and members, where each member is.
  std::string capability_tree_json() const;
  // The extension packages found at launch, as this run took them
  // (Controller::extensions): each one's state, what it brings and what
  // was withheld, and the interface this build offers.
  std::string extensions_json() const;
  // Settings > Storage (Controller::storage_report): the volume, the
  // managed models, the projects, the cache. Walks folders: off the main
  // thread.
  std::string storage_report_json() const;
  // {"model", "path"} -> {"ok", "check"}: a model linked to a file or
  // folder anywhere, its files checked first (Controller::link_model;
  // models/model-check.h: "path" -- the model found in or around what
  // was chosen -- "moved", "confirmed", "usable", "identity", "bytes",
  // "files", "notes" [{"level": "error" | "warning" | "info", message,
  // key, args}], "parts": {part: file} for Draw Things checkpoints of
  // its DiT, text encoder, VAE, linked apart); refused, ok false with the
  // first error's message and the check. {"model", "parts"?} -> {"ok"}:
  // the link undone -- with "parts" true, the parts' alone.
  std::string link_model(const std::string& request_json);
  std::string unlink_model(const std::string& request_json);
  // {"model", "path"?} -> {"ok", "check"}: its files checked as a link's
  // are -- `path`'s, else where it is installed (Controller::check_model).
  std::string check_model(const std::string& request_json) const;
  // {"model", "seconds"?} -> {"ok", "speed"}: how fast its files come
  // off where it is now, past the memory cache (Controller::
  // measure_read_speed: "gbps", "read", "seconds", "cached", "places",
  // "busy", ...). Reads for up to `seconds` (10): off the main thread.
  std::string measure_read_speed(const std::string& request_json) const;
  // Settings > Agentic Helper (Controller::assistants): the helpers, the
  // one chosen ("" Auto), Auto's pick and the one in use; {"model"} ->
  // {"ok"}: that one chosen ("" Auto), kept for later runs;
  // {"keep_loaded": seconds}: how long it stays loaded after a request;
  // {"drafter": "mtp" | "dflash", "drafter_bits": 8 | 4}: what it
  // drafts with; {"context": tokens}: its context at most (0 Auto);
  // {"micro": {"model", "names", "refine", "enhance"}}: the micro agent
  // (its settings in assistants_json's "micro").
  std::string assistants_json() const;
  // The FLEET (Controller::fleet_status, DESIGN §11): this Mac's place in
  // one, its members, the fleets on the network, the job it serves.
  // fleet_configure ({"member_name", "discoverable", "accept",
  // "schedule", "fleet", "secret"}: a fleet made, joined or -- "fleet":
  // "" -- left); fleet_browse ({"on"}: the network looked over for
  // fleets); fleet_answer ({"job", "accept"}: a member's offer, asked).
  // Events: "fleet.changed", "fleet.ask", "fleet.serving",
  // "fleet.progress", "job.runner".
  std::string fleet_status() const;
  std::string fleet_configure(const std::string& request_json);
  std::string fleet_browse(const std::string& request_json);
  std::string fleet_answer(const std::string& request_json);
  std::string choose_assistant(const std::string& request_json);
  // A PROGRAM DRAWN (Controller::render_procedural, DESIGN §4t):
  // {"project", "program"? (its id), "code"?, "drawing"? (drawn again as
  // its next version), "name"?, "width", "height", "seconds", "fps"?,
  // "seed"?, "assets"?: [ids]} -> {"job", "program", "asset"}.
  std::string render_procedural(const std::string& request_json);
  // THE AGENT (Controller::agent_start, DESIGN §9b): agent_start
  // ({"project", "prompt", "composition"?, "row": [ids], "review",
  // "backend"?, "skills"?: full | chat | procedural | none, "render"?:
  // {"width", "height", "seconds", "fps", "card"?}} -> {"agent"});
  // agent_say
  // ({"agent", "text", "stage"?,
  // "row"?: the assets attached to these words, "render"?: a procedural
  // session's card as it is now}); both take "skill_files"?: [paths] --
  // SKILLS loaded with the words (a folder with a SKILL.md, or one), the
  // words then optional; agent_skill_info ({"path"} -> {"name",
  // "description", "files"}, or the reason it is no skill).
  // agent_review ({"agent", "step", "decision": approve | skip |
  // approve_all, "args"?, "note"?}); agent_control ({"agent", "action":
  // pause | resume | stop | review | auto}); agent_state ({"agent"} ->
  // the session); agents ({"project"} -> {"agents": [...]});
  // agent_settings / set_agent_settings (Settings > Agentic Helper >
  // Agent); set_agent_key ({"provider", "key"}: into the Keychain).
  // Events: "agent.changed", "agent.text".
  std::string agent_start(const std::string& request_json);
  std::string agent_say(const std::string& request_json);
  std::string agent_skill_info(const std::string& request_json);
  std::string agent_review(const std::string& request_json);
  std::string agent_control(const std::string& request_json);
  std::string agent_state(const std::string& request_json) const;
  std::string agents(const std::string& request_json) const;
  std::string agent_settings() const;
  std::string set_agent_settings(const std::string& request_json);
  // VALTZ AS A SERVER (Controller::serve_settings, DESIGN §9e; Settings ›
  // Valtz Server): serve_settings -> {"settings", "state"};
  // set_serve_settings (any settings' keys but "token") -> the same, an
  // error carrying them when it could not listen; serve_state;
  // serve_new_token -> {"token"}; serve_front_project ({"project"}: the
  // window in front's, "" none).
  std::string serve_settings() const;
  std::string set_serve_settings(const std::string& request_json);
  std::string serve_state() const;
  std::string serve_new_token();
  std::string serve_front_project(const std::string& request_json);
  std::string set_agent_key(const std::string& request_json);
  // {"seq", "max"?} -> {"ok", "rows", "next", "first"}: the Log view's
  // rows after `seq` (Controller::log_since); clear_log empties it.
  std::string log_since(const std::string& request_json) const;
  void clear_log();
  // {"category", "text"}: a line of the app's in the Log (the intro's
  // steps), as the core's own are written -- never credentials or a
  // project's content.
  void note_log(const std::string& request_json);
  // THE INTRO's SETUP (Controller::onboarding_plan): {"uses": ["image",
  // "video", "voice", "music", "agent"]} -> its plan.
  std::string onboarding_plan(const std::string& request_json) const;
  // Whether the GPU is held back now: {"verdict", "clock_mhz",
  // "ceiling_mhz", "gpu_active_pct", "temp_c", "os_thermal_state"}.
  // Blocks for `window_ms` -- call it off the main thread.
  std::string gpu_thermal_json(int window_ms) const;
  std::string capabilities_json() const;
  // What the model field's Auto picks (Controller::auto_models):
  // {"image": {"generate": {"chosen": id or "", "models": [{"model",
  //  "name", "runs"}]}, "edit": {...}}, "video": {...}}, each list in
  // priority order.
  std::string auto_json() const;
  // The catalog, each model with what runs here: "steps" per preference
  // ({"speed", "balanced", "quality"}; a few-step adapter's when it is
  // installed) and "turbo", that adapter's name ("" without one).
  std::string catalog_json() const;
  std::string jobs_json() const;
  // The TASK QUEUE (Controller::tasks): {"ok", "tasks": [...]}, in the
  // order they run.
  std::string tasks_json() const;
  void rescan_models();

  // {"projects", "default_project", "models", "model_roots", "cache",
  //  "cache_bytes", "cache_budget_bytes", "cache_internal", "engine"}
  std::string paths_json() const;
  // Where the projects, models and cache are kept (Controller::locations)
  // -> {"ok", "projects", "models", "cache", "moving"}.
  std::string locations_json() const;
  // One put elsewhere (Controller::set_location): {"what": "projects" |
  // "models" | "cache", "path", "how": "move" | "keep" | "drop"} ->
  // {"ok", "job"}: a move's job, null when it is done already. "what":
  // "models_slow" sets the SLOW models folder (Controller
  // ::set_slow_models; "path" "" none) -> {"ok", "job": null}.
  std::string set_location(const std::string& request_json);
  // A model moved between the models folder and the slow one
  // (Controller::move_model): `to` "fast" | "slow" -> {"ok", "job"}.
  std::string move_model(const std::string& model_id, const std::string& to);

  // Results: {"ok": true, ...} or {"ok": false, "code", "message"}.
  std::string default_project_path() const;
  std::string create_project(const std::string& path,
                             const std::string& name);
  // {"project", "name", "untitled", "recovered", "legacy",
  //  "missing_extensions"}: a project opened in its working copy
  //  (DESIGN §5b) -- resumed when it was left with unsaved changes.
  std::string open_project(const std::string& path);
  // An untitled project (the anonymous session): a working copy at
  // `dir`, no package.
  std::string create_untitled(const std::string& dir,
                              const std::string& name);
  // Closed: its working copy goes when it is clean (kept dirty, to be
  // resumed); discarded, its unsaved changes go too.
  std::string close_project(const std::string& project_id);
  std::string discard_project(const std::string& project_id);
  // Saving, reverting, undoing: {"project": id[, "path"]} (save_as).
  std::string save_project(const std::string& project_id);
  std::string save_project_as(const std::string& project_id,
                              const std::string& path);
  std::string revert_project(const std::string& project_id);
  // Its FILE (the title bar's panel): {"op": "move", "path"} renamed or
  // moved, {"op": "tags", "tags": [...]}, {"op": "lock", "locked"};
  // {"op": "duplicate", "path"} a copy of its own beside it;
  // {"op": "info"} -> {"file": {"path", "folder", "tags", "locked"}}.
  std::string project_file(const std::string& project_id,
                           const std::string& request_json);
  std::string undo(const std::string& project_id);
  std::string redo(const std::string& project_id);
  // {"dirty", "untitled", "package", "name", "busy", "undo": {"kind",
  //  "args"} | null, "redo": ...}: Controller::project_state.
  std::string project_state(const std::string& project_id) const;
  // Keep everything of the project inside its package (the anonymous
  // session): Controller::set_ephemeral.
  std::string set_project_ephemeral(const std::string& project_id,
                                    bool ephemeral);
  // A markup asset's "markup" carries its objects' "stamp" and "count",
  // and the objects themselves only up to a few hundred (asset_op
  // "markup-objects" {"asset"} -> {"objects", "stamp"} has the rest).
  // "revision": what the project had written as the list was read.
  std::string assets_json(const std::string& project_id) const;
  // {"revision"}: what the project has written now (Project::revision).
  // The same as a list's: that list is the project's still (but for its
  // linked originals' states on disk).
  std::string assets_revision(const std::string& project_id) const;
  // The ATLAS (Controller::atlas): {"nodes", "edges", "columns",
  // "height", "revision"} -- the project as a graph, laid out.
  std::string atlas_json(const std::string& project_id) const;
  // {"entries": [{"id", "created", "role" (base|result), "path", "width",
  //  "height", "asset", "version", "generation", "generation_version",
  //  "label", "rendered"}]}: the generation history, oldest first
  //  (Controller::history).
  std::string history_json(const std::string& project_id) const;
  // How the project was last looked at (Controller::view_state): {"ok",
  // "view": {"window": {"width", "height"}}}; set with {"project",
  // "view"}, saved with the project.
  std::string view_state(const std::string& project_id) const;
  std::string set_view_state(const std::string& request_json);
  std::string versions_json(const std::string& project_id,
                            const std::string& asset_id) const;
  // {"ok", "path"} -- where an asset version's media is on disk.
  std::string media_path(const std::string& project_id,
                         const std::string& asset_id,
                         std::uint32_t version) const;

  // {"project": id, "paths": [...], "placement"?: "auto"|"copy"|"link"}
  // auto = link video in place, copy everything else.
  std::string import_files(const std::string& request_json);
  // {"ok", "path"} -- a cached JPEG thumbnail of the asset as it looks;
  // `plain`: its own file alone. Blocking on a cache miss: call off the
  // main thread.
  std::string thumbnail(const std::string& project_id,
                        const std::string& asset_id, std::int32_t max_px,
                        bool plain = false);
  // {"project", "prompt", "negative"?, "model"?, "width"?, "height"?,
  //  "steps"?, "preference"?: "speed"|"balanced"|"quality", "seed"?,
  //  "base"?: asset id (the picture to edit), "base_adjust"?:
  //  {"exposure": 0.4, ...} (laid on the base before the model sees it),
  //  "base_crop"?: {...} (then its crop), "references"?: [asset ids]}
  std::string generate_image(const std::string& request_json);
  // {"project", "prompt", "model"?, "width"?, "height"?, "frames"?,
  //  "fps"?, "steps"?, "preference"?, "seed"?, "turbo"?: bool,
  //  "first"?: asset id (a picture the clip opens on), "first_adjust"?,
  //  "first_crop"?, "last"?: asset id (a picture it ends on: after
  //  "first" -- FL2VA -- or alone, L2VA), "references"?: [asset ids:
  //  pictures, clips, sounds,
  //  in order], "whole"?: [those clips and sounds kept whole, not cut
  //  to the clip's length], "latents_only"?: [those RefMods given to the
  //  video model alone, unseen by the prompt encoder],
  //  "continue"?: a clip to carry on from (its tail), "audio_guide"?: a
  //  sound (or a clip's) the clip is made to -- FL2VA: lips follow it,
  //  "control"?: a clip it FOLLOWS -- an edge map, a depth map, a pose --
  //  through MiniMax H3's ControlNet, cut to its length (FL2VA, words
  //  alone),
  //  "tail_seconds"?, "continue_latents"?: bool (from the latents it
  //  kept), "continue_through"?: bool (through its end, on a model
  //  whose guide is asked for -- Ref2VA), "keep_latents"?: bool (this
  //  clip's kept with it),
  //  "reference_sound"?: bool (the first sound's own as
  //  the soundtrack), "inline"?: [asset ids mentioned in the prompt]}:
  // a clip with its soundtrack (Controller::generate_video). Its
  // job.preview events are clips too (take_preview_clip).
  std::string generate_video(const std::string& request_json);
  // {"project", "prompt" (its style, then its lyrics under section
  //  headers), "lyrics"?, "model"?, "plan"?: "full"|"melody"|"off",
  //  "score"?: ABC to follow, "max_seconds"?, "steps"?, "preference"?,
  //  "tuning"?, "seed"?}: a song (Controller::generate_audio). Its
  //  result lists the "score" it followed (assets_json). With a model
  //  that speaks (MOSS-TTS) -- or Auto and a sound in "row" -- SPEECH:
  //  the prompt its fields then its words, "voice"?: a sound to clone
  //  (none: the row's first), "seconds"?: about how long.
  std::string generate_audio(const std::string& request_json);
  // An ASSET OPERATION (Controller::run_asset_operation, DESIGN §4j):
  // {"project", "operation" (transcribe | summarize | separate |
  //  separate-lead | beats | upscale | interpolate), "asset" (an
  //  on-layer operation's composition), "layer"?, "model"?,
  //  "options"?: its own -- transcribe {"language"}, summarize {"every"},
  //  separate {"split"}, upscale {"seed"}} -> {"assets": [what it makes,
  //  in order], "asset" (the first), "job"}.
  std::string run_asset_operation(const std::string& request_json);
  // -> {"operations": [...]}: every operation as this Mac can run it
  // (Controller::asset_operations_json).
  std::string asset_operations();
  // A PROMPT as an asset (Controller::capture_prompt; DESIGN §10c):
  // {"project", "prompt", "inline"?: [ids], "row"?: [ids],
  //  "prompt_asset"?, "prompt_name"?: the person's name for it} ->
  //  {"ok", "asset"}; and {"project", "asset", "text"} -> {"ok"}: its
  //  words changed in place, refused once something has been made from
  //  it. Every generate_* request takes "row" (the reference row, in
  //  order), "prompt_asset" and "prompt_name" too;
  //  assets_json lists a prompt's "text" and "uses".
  std::string capture_prompt(const std::string& request_json);
  std::string set_prompt_text(const std::string& request_json);
  // {"project"} -> {"ok", "asset"}: a new EMPTY prompt ("Prompt 1");
  // {"project", "asset"} -> {"ok", "asset"}: that prompt's COPY, its
  // words its own to change (Controller::new_prompt, duplicate_prompt).
  std::string new_prompt(const std::string& request_json);
  std::string duplicate_prompt(const std::string& request_json);
  // {"project", "model"?, "references": [ids], "continue"?,
  //  "latents_only"?: [ids]} -> {"ok", "tags": {asset: "<Picture 1>"}}:
  //  what a clip's references are called -- "" a RefMod of latents only
  //  (Controller::video_reference_tags).
  std::string video_reference_tags(const std::string& request_json) const;
  // {"model", "row": ["image" | "video" | "audio", ...], "first"?,
  //  "last"?: a clip's keyframes, by their places in the row (-1 or
  //  absent: as the model takes them; -2: none), "seconds"?: its
  //  length} -> {"ok", "text"}: the model's prompt outline for a row
  //  holding those kinds, "" without one (Controller::prompt_outline).
  std::string prompt_outline(const std::string& request_json) const;
  // {"text"} -> {"style", "lyrics", "sections", "lines"}: a prompt as a
  // song's words, as generate_audio reads it (assist::split_song).
  std::string song_text(const std::string& request_json) const;
  // {"project", "asset", "adjust": {"exposure": 0.4, ...}, "layer"?}:
  // the Adjust panel's values recorded on the image as its modifier
  // (applied when a file is made from it, not to its bytes); an empty
  // "adjust" removes it. assets_json lists an asset's "modifiers".
  std::string set_adjustments(const std::string& request_json);
  // {"project", "asset", "crop": {"scale", "offset_x", ...}, "layer"?}:
  // the Crop panel's crop and rotation (media/crop.h) recorded on the
  // picture as its "crop" modifier; an empty "crop" removes it.
  std::string set_crop(const std::string& request_json);
  // {"project", "asset", "layer", "time": {"in", "out", "rate_num",
  // "rate_den", "offset", "duration"}}: a composition layer's place in
  // time -- its marks in its source, where it starts, how long it runs.
  std::string set_layer_time(const std::string& request_json);
  // {"project", "asset"} -> {"path"}: the file an asset is drawn from --
  // a composition's or a markup's rendering, made and cached as needed
  // (an audio timeline's mix, a still's picture). Blocking.
  std::string rendered_path(const std::string& request_json);
  // {"project", "asset", "live"?: {"layer", "adjust", "crop"},
  //  "hidden"?: [markup object ids]}: a clip's stack, ready to draw for
  // the player (media::StackRenderer) -- the layer being edited with its
  // tracks as the panels hold them, the markup objects being edited left
  // out (the app draws them, live).
  // {"plan": token, "width", "height", "frames", "rate_num", "rate_den",
  //  "seconds", "clips": [the video layers' files, in order],
  //  "segments": [per clip: [[at, length, source, source_length]...]]
  //  -- where its spans play on the timeline, seconds --, "audio":
  //  [{"file", "segments", "volume": [[second, gain]...]}] -- what the
  //  player sounds, ramped -- or "mix": the mixer's file, when a pitch
  //  is shifted (media/sound.h)}. stack_render draws with it;
  //  release_stack_plan ({"plan"}) lets it go.
  std::string stack_plan(const std::string& request_json);
  std::string release_stack_plan(const std::string& request_json);
  // {"project", "asset", "width", "height", "anchor_x", "anchor_y" (0,
  //  0.5, 1)}: Canvas Size (media::StackCanvas), anchored; {"project",
  //  "asset", "reset": true}: back to its own frame.
  std::string set_canvas(const std::string& request_json);
  // {"project", "asset", "frames"}: a clip's timeline length; 0 is its
  //  own.
  std::string set_timeline(const std::string& request_json);
  // {"project", "asset", "kind": "adjust" | "crop", "keys": {"keys":
  // [{"frame", ...}], "rate_num", "rate_den"}, "layer"?}: a clip's
  // adjustment or crop track (media/keyframes.h) -- a layer's, on a clip
  // with a stack; all identity removes it.
  std::string set_keys(const std::string& request_json);
  // {"crop": {...}, "width", "height"} -> {"ok", "canvas": [w, h],
  // "transform": [a, b, c, d, tx, ty]}: where the crop puts the content,
  // decoded at width x height, on its canvas -- Core Image's frame (y
  // up). The app renders a crop from this, as the engine does.
  std::string crop_placement(const std::string& request_json) const;
  // {"exposure": 0.4, ...} -> {"ok", "chain": [{"filter", "params"}]}:
  // the Core Image filters the adjustments ARE (media/adjust.h). The app
  // renders its preview from this, so the stage shows what the engine
  // will hand the model.
  std::string adjustment_chain(const std::string& adjustments_json) const;
  // The COLOR MIXER as the core defines it (media/adjust.h): {"ok",
  // "kernel" (its Core Image kernel's Metal source, compiled by the app
  // as the engine compiles it), "kernel_name", "filter" (its step's name
  // in a chain), "samples" (its curves' samples in a step: one more),
  // "bands": [{"key", "degrees"}] (the hues named), "hue_degrees",
  // "luminance_stops"}.
  std::string color_mix() const;
  // A colour's hue as the mixer reads it (sRGB as encoded, straight,
  // 0...1) -- the target tool's colour pressed on: {"ok", "grey",
  // "hue" (degrees), "saturation"}.
  std::string color_mix_hue(double r, double g, double b) const;
  // The COLOR GRADE as the core defines it (media/adjust.h): {"ok",
  // "kernel" (its Core Image colour kernel's Metal source), "kernel_name",
  // "filter" (its step's name in a chain), "balance_reach", "strength"}.
  std::string color_grade() const;
  // {"model", "preference", "edit"?, "tuning"?: {Custom's values},
  // "continues"?: a clip continued, "width"?, "height"?: a clip's size
  // (past its model's trained size its two passes are a refiner's),
  // "regenerate"?: false, none by itself there} -> {"ok", "family", "preference",
  // "values", "options": [...]}: Favor's options for the model
  // (models/tuning.h) -- what the preference settles, with Custom's laid
  // on; each option's range and whether this Mac can have it.
  // generate_image / generate_video take "tuning".
  std::string tuning(const std::string& request_json) const;
  // Settings > Upscaling (Controller::upscale_settings): each upscaler's
  // acceleration options, as tuning() gives a model's; {"model",
  // "values": {key: value}, "reset"?} -> the same, with those laid on
  // the ones kept ("reset": on its defaults). Event "upscale.changed".
  std::string upscale_settings() const;
  std::string set_upscale_tuning(const std::string& request_json);
  // {"kind": "video" | "image", "model": id | "" (Auto)} -> the same as
  // upscale_settings: the upscaler Render Upscaled runs for that kind
  // (Controller::use_upscaler). Event "upscale.changed".
  std::string use_upscaler(const std::string& request_json);
  // Settings > Temporal Resampling (Controller::interpolate_settings):
  // the frame interpolators (RIFE), each one's flow scale and scene cut,
  // and which one Render Interpolated runs; set_interpolate_tuning takes
  // {"model", "values", "reset"?}, use_interpolator {"model": id | ""
  // (Auto)} -- each answering the same. Event "interpolate.changed".
  std::string interpolate_settings() const;
  std::string set_interpolate_tuning(const std::string& request_json);
  std::string use_interpolator(const std::string& request_json);
  // {"path"} -> {"ok", "kind": "lora" | "dit" | "vae" | "", "family",
  // "origin"}: what a dropped weight file or folder is -- an extension's
  // recognition rules first (Controller::classify_weights) -- so the
  // Custom panel files it in the right list.
  std::string checkpoint_kind(const std::string& request_json) const;
  // A composition's layers (project::Layer): {"project", "asset", "op":
  // "add" ("above"), "move" ("layer", "by": +1 up / -1 down), "show" /
  // "hide" ("layer"), "rename" ("layer", "name"), "source" ("layer",
  // "source": an asset), "remove" ("layer"), "decompose" ("layer": one
  // showing a composition), "speed" / "sound" ("layer", "keys": a track
  // of {"frame", "rate"} / {"frame", "volume", "pitch"}), "transition"
  // ("layer": from, "to", "kind": "cut" | "dissolve" | "dip-black" |
  // "dip-white" | "" none)} ->
  // {"ok", "layer" (an added one's id)}. Assets list their "layers".
  // A still's PAGES (DESIGN §6a; from 0): "page-add" ("after"?: none,
  // after the last) -> {"page"}; "page-remove" ("page"); "pages"
  // ("layer", "first", "count": 0 to the last page); "add" and
  // "markup-target" take the "page" shown (a new layer on it alone).
  // Assets list a still's "pages" (absent: one). On a timeline
  // "markup-target" takes the player's "frame" (a new layer from it, a
  // second long); "slide" ("layer", "offset"), "stretch" ("layer",
  // "length": a still's, in frames -- or pages) and "move-key" ("layer",
  // "from", "to": frames -- pages -- from the layer's start, every track
  // keyed there) are the timeline's drags.
  // Markup (media/markup.h): "markup-target" ("selected": [layer ids])
  // -> {"layer"}: the layer to draw on, made when there is none;
  // "canvas" -> {"width", "height"}; "stroke" ("layer", "stroke");
  // "objects" ("layer", "objects": the whole list); "patch-objects"
  // ("layer", "upsert": objects, "remove": ids -> {"objects": those that
  // changed, as kept, "removed", "stamp", "count"}: the app's edits);
  // "arrange" ("layer",
  // "objects": ids, "how": media::arrange_objects's); "connectors"
  // ("layer", "objects": ids, "add": their default connectors, or
  // false: none); "materialize"
  // ("layer", "objects": ids); "merge" ("layer", "with"); "mask" /
  // "unmask" ("layer").
  std::string layer_op(const std::string& request_json);
  // The asset list: {"project", "op", ...} -> {"ok", ...}.
  // "create-folder" ("name") -> {"folder"}; "rename-folder" ("folder",
  // "name"); "delete-folder" ("folder"); "move" ("asset", "folder": ""
  // the top); "output" -> {"output": {"color", "fps": [n, d],
  // "channels", "sample_rate"}}: the project's output; "set-output"
  // ("output"); "set-up-project" ("still", "width", "height", "output")
  // -> {"asset"}; "rename" ("asset", "name"); "remove" ("asset"); "modify"
  // ("asset", "name"?) -> {"asset"}: an edited copy to change instead (a
  // composition around it); "capture" ("asset", "layers"?: [ids], "name"?) -> {"asset"};
  // "instantiate" ("asset", "onto"?, "at"?: a layer, "" layer 0,
  // "offset"?: a timeline's frame) -> {"asset", "layer"}: a new layer
  // showing it; "place-result" ("asset", "onto"?, "at"?, "offset"?,
  // "join"?, "at_end"?: a clip after a timeline's content, not at
  // `offset`; "fit"?: "center" | "fit" | "canvas", a size other than the
  // canvas's -- Controller::LandingFit) -> {"asset", "layer"}: a generation's result landing -- a
  // new layer of `onto`, else a composition of its own; "place" ("asset",
  // "layer"?) -> {"placed", "asset"?}: the
  // project's composition with the asset as its new take (or on
  // `layer`) -- not placed when it is another kind; "flatten" ("asset",
  // "name"?) -> {"asset"}: a flat asset of it as drawn; "project"
  // ("asset"): that composition the project's; "new-composition"
  // ("still", "width", "height" -- 0 x 0 sound alone --, "rate_num"?,
  // "rate_den"?, "as_project"?, "name"?) -> {"asset"}; "guide" ("asset":
  // a clip, "seconds", "model"?, "name"?) -> {"asset", "frames",
  // "seconds", "fps"}: its last seconds as a continuation reads them;
  // "latents" ("asset", "tails"?: [frames]) -> {"kept", "clip"?, "fits":
  // [bool]}: the latents a clip kept (Controller::kept_latents);
  // "grab" ("asset", "frame", "name"?) -> {"asset"}: a still of its frame.
  // "insert-mark" ("onto"?, "offset"?) -> {"asset", "layer", "mark"}: File
  // › Insert Valtz Mark (a hidden asset, on a new layer of onto).
  // assets_json lists
  // the "folders" too, and marks the project's composition "project".
  std::string asset_op(const std::string& request_json);
  // {"project", "asset", "path", "look"?: {"layer", "adjust", "crop"},
  // "only"?: layer, "hidden"?: [markup object ids], "page"?: a still's,
  // from 0} -> {"ok"}: the
  // picture's stack (or the picture with its look) flattened into a
  // 16-bit PNG at path -- with one layer's values as the panel holds
  // them, or that layer alone; without the markup objects the app is
  // drawing itself. Stamped with its writer (Controller::stamp_file).
  std::string flatten(const std::string& request_json);
  // {"path", "project"?, "asset"?} -> {"ok"}: a file handed out -- a
  // picture shared or dragged out -- stamped with Valtz's and vpipe's
  // versions (media/stamp.h): as a picture of that asset, with the one
  // model it was made with or none (Controller::made_with); else with
  // the model the file names. "prompt_and_seed": true -- the asset's
  // one generation's prompt and seed written beside it (made_from).
  std::string stamp_file(const std::string& request_json);
  // {"project", "asset"} -> {"ok", "prompt"?, "seed"?}: the words and seed
  // of the ONE generation the asset shows (Controller::made_from) -- what
  // an export's Prompt and Seed writes; neither when it shows none, or
  // several.
  std::string made_from(const std::string& request_json);
  // {"prompt", "target"?: "image"|"video", "style"?, "base"?, "last"?:
  //  a picture a clip ends on, "base" the one it opens on (FL2VA), ...}
  std::string enhance_prompt(const std::string& request_json);
  // {"project", "asset", "format" (png16|tiff16|exr|png|tiff|jpeg|
  //  prores4444|prores422hq|hevc10|h264), "path", "quality"? (a JPEG's,
  //  1..100), "video"? (a movie's encoding: {"bitrate", "max_bitrate"
  //  -- bits per second -- "quality" 0..1, "keyframe_seconds",
  //  "b_frames", "profile", "level", "entropy", "prores"},
  //  engine::VideoEncoding)}: the asset written out; job.finished
  //  carries the "path".
  //  A still with pages: a file a page, numbered beside "path"
  //  ("Doc-1.png"), job.finished listing them all ("paths").
  std::string export_asset(const std::string& request_json);
  // {"text", "attachments"?: [{"kind", "name"}], "use_model"?: false}
  std::string detect_intent(const std::string& request_json);
  // A catalog model downloaded -> {"ok", "job"}. `hf_token`: the
  // person's Hugging Face access token for a GATED model (the capability
  // tree's member "gated"), "" none -- passed to the job in memory, never
  // kept (Controller::download_model). `source`: where from -- a name of
  // download_sources_json's, "" the one chosen. `storage`: "slow" into
  // the slow models folder, "" the models folder.
  std::string download_model(const std::string& model_id,
                             const std::string& hf_token,
                             const std::string& source,
                             const std::string& storage);
  // Where downloads come from (Controller::download_sources) ->
  // {"ok", "sources": [{"name", "label", "default"}], "chosen"}; and the
  // one chosen from now on -> {"ok"}.
  std::string download_sources_json() const;
  std::string set_download_source(const std::string& name);
  // A line of versions' (Controller::set_model_version): the version
  // that runs from now on, "" Auto -> {"ok"}.
  std::string set_model_version(const std::string& line,
                                const std::string& version);
  // A model's download stopped (Controller::stop_download) -> {"ok"}:
  // PAUSED (`discard` false), what came down kept -- download_model
  // again goes on from there; CANCELLED, that deleted too (as the job
  // ends; at once for one paused before). Its job's events say when it
  // has stopped, and models.changed when the files have gone.
  std::string stop_download(const std::string& model_id, bool discard);
  // A quantized variant made from its source (Controller::quantize_model:
  // capability_tree_json lists a member's "quantize" -- "from",
  // "from_name", "bits", "group_size", "ready") -> {"ok", "job"}; its
  // events are a job's, purpose "quantize".
  std::string quantize_model(const std::string& model_id);
  // {"model", "bits": 8 | 4, "keep_original"} -> {"ok", "job"}: its
  // download replaced by a compressed copy -- or, `keep_original`, the
  // copy in use beside it (Controller::compress_model; the capability
  // tree's member "compress": "ready", "why", "widths" [{"bits", "bytes",
  // "saves"}], and "compressed": {"bits", "bytes", "original_bytes",
  // "in_use", "original_kept"}); its events a job's, purpose "compress",
  // "freed" and "kept_original" when it finishes.
  std::string compress_model(const std::string& request_json);
  // LoRA TRAINING (Controller::train_lora, DESIGN §8c). {} -> {"ok",
  // "trainer": trainer_info}; a request -> {"ok", "job"} (its events a
  // job's, purpose "train"); {} -> {"ok", "runs"}; {"name"} -> {"ok"},
  // its folder deleted; {"job", "name": "save" | "preview", "args"} ->
  // {"ok", "reply"}.
  std::string trainer_info(const std::string& request_json);
  std::string train_lora(const std::string& request_json);
  std::string trained_loras(const std::string& request_json);
  std::string remove_trained(const std::string& request_json);
  // {"name"} -> {"ok"}: a run ended, its resume state deleted.
  std::string finish_trained(const std::string& request_json);
  std::string train_command(const std::string& request_json);
  // {"path", "trigger", "meaning"} -> {"ok", "caption", "model"}: a
  // training sample captioned (Controller::caption_training_sample).
  // Blocking: call it off the main thread.
  std::string caption_training_sample(const std::string& request_json);
  // A copy and its original both kept: {"model", "compressed"} -> {"ok"},
  // which one its jobs load (Controller::use_compressed); and the same ->
  // {"ok", "freed"}, that one kept and the other deleted
  // (Controller::keep_compressed).
  std::string use_compressed(const std::string& request_json);
  std::string keep_compressed(const std::string& request_json);
  // Sound CAPTURED (Controller::capture_*; DESIGN §7b): {"sources":
  // [{"id", "name", "kind": "microphone" | "system", "preferred"}],
  // "microphone": "granted" | "denied" | "undetermined"}; and
  // {"op": "start", "project", "asset" (a composition of sound alone; ""
  // none: the asset list alone), "source"} | {"op": "state"} ->
  // {"recording", "seconds", "level", "source", "name", ...} | {"op":
  // "stop"} -> {"asset": the recording, on the composition if any} |
  // {"op": "cancel"}.
  std::string capture_sources_json() const;
  std::string capture_op(const std::string& request_json);
  // The CAMERA (Controller::*camera*; DESIGN §7b): {"op": "sources"} ->
  // {"cameras", "camera", "microphone"} | {"op": "start", "project",
  // "camera"?, "sound"?} | {"op": "state"} -> {"on", "recording",
  // "seconds", "width", "height", "frames", ...} | {"op": "snap"} ->
  // {"asset": a still} | {"op": "record"} | {"op": "stop-recording"} ->
  // {"asset": the clip} | {"op": "stop"}: off. Its frames: camera_frame.
  std::string camera_op(const std::string& request_json);
  std::string cancel(const std::string& job_id);

  // Blocks up to `timeout_ms`. Call from ONE background thread.
  Event next_event(std::int32_t timeout_ms);

  void shutdown();

private:
  Core() = default;
  struct Impl;
  Impl* _impl = nullptr;

  friend CGImageRef take_preview(Core*, std::uint64_t);
  friend CFArrayRef take_preview_clip(Core*, std::uint64_t);
  friend IOSurfaceRef flatten_surface(Core*, const std::string&);
  friend IOSurfaceRef camera_frame(Core*);
  friend bool stack_render(Core*, std::uint64_t, std::int64_t, CFArrayRef,
                           CVPixelBufferRef);
  friend CGImageRef stack_still(Core*, std::uint64_t, std::int64_t);
} SWIFT_IMMORTAL_REFERENCE;

// The preview frame behind an Event's image_token, as an sRGB CGImage
// (a clip's last frame); null if it was superseded or already taken.
// Caller owns the result.
CGImageRef take_preview(Core* core, std::uint64_t token)
    CF_RETURNS_RETAINED;

// A VIDEO's live preview -- the job.preview event says "frames" -- as
// every frame of the clip, in order: an array of sRGB CGImages, played
// at the event's "fps". Null if superseded or already taken. Caller
// owns the result.
CFArrayRef take_preview_clip(Core* core, std::uint64_t token)
    CF_RETURNS_RETAINED;

// A picture's stack, as Core::flatten takes it ({"project", "asset",
// "look"?, "only"?, "hidden"?, "page"?}; no "path"), drawn by the GPU into an
// 8-bit sRGB surface the stage's layer shows as it is: no file made and
// read back each time the stage composes it. "scale" (< 1): drawn that
// much smaller -- the viewport's size, while a slider moves
// (media::flatten_layers_surface). Null on a failure (the log says why).
// Caller owns the result.
IOSurfaceRef flatten_surface(Core* core, const std::string& request_json)
    CF_RETURNS_RETAINED;

// The camera's newest frame (Core::camera_op "start"): the IOSurface it
// came into, BGRA, which a layer shows as it is. Null with the camera off
// or before its first frame. Caller owns the result.
IOSurfaceRef camera_frame(Core* core) CF_RETURNS_RETAINED;

// Frame `frame` of a clip's stack (a stack_plan token) drawn into `out`
// on the GPU: `clips` holds the video layers' frames as the player
// decoded them, in order (kCFNull where a clip has none there). Safe on
// any thread. False if the plan is gone or the draw failed.
bool stack_render(Core* core, std::uint64_t plan, std::int64_t frame,
                  CFArrayRef clips, CVPixelBufferRef out);

// Frame `frame` of the stack as a picture -- a poster, for the stage's
// layout. Caller owns the result.
CGImageRef stack_still(Core* core, std::uint64_t plan, std::int64_t frame)
    CF_RETURNS_RETAINED;

}

#endif
