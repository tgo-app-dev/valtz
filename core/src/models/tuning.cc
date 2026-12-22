#include "valtz/models/tuning.h"

#include "valtz/base/text.h"
#include "valtz/media/refmod.h"
#include "valtz/models/drawthings.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <utility>
#include <vector>

namespace valtz::models {

namespace {

// Sigmas: a schedule AS RUN, written "1,0.9,...,0" -- "" for none.
enum class Kind { Bool, Int, Real, List, Choice, Sigmas };

// The most GPU cores a Mac without matrix cores has for Fast and Med to
// lend the Neural Engine a share: past it, the GPU alone keeps up.
constexpr std::uint32_t kAneGpuCores = 20;

// One option as `m` offers it.
struct Offer {
  Offer(std::string k, Kind kd, double lo = 0, double hi = 0,
        double st = 0)
      : key(std::move(k)), kind(kd), min(lo), max(hi), step(st)
  {
  }

  std::string key;
  Kind        kind = Kind::Bool;
  double      min = 0, max = 0, step = 0;
  bool        available = true;
  std::string why;            // when not
  Json        preset;         // its value under the preference
  Json        excludes = Json::array();
  Json        fixes = Json::object();
  std::string needs;
  Json        extra = Json::object();  // per-option detail for the panel
  Json        choices = Json::array();  // a Choice's values, in order
  // A Choice's values a switch on WITHHOLDS, by the switch: {"ane_ffn":
  // ["fast"]} -- while it is on, such a value goes back to the first.
  Json        withheld = Json::object();
  // An option SET by a choice while that choice is in force (available,
  // what it needs on) and its own needs are on: `follow` maps the
  // choice's value to this one's; a value it does not map leaves this
  // one as it is. The Neural Engine's int8 following the GPU's tier.
  std::string follows;
  Json        follow = Json::object();
  // A Real -- or an Int -- that takes a SCHEDULE too: a value a denoising
  // step, written "1.0,1.5,1.75" (H3's sol_tau, vpipe's sol_tau_steps;
  // its vdn_range, "2,1,1", vpipe's vdn_range_steps).
  bool        schedule = false;
  // Its value is its preset's whatever the overrides say: a draft's share
  // kept from before it meant this (an older save's).
  bool        deaf = false;
  // An extension's own option (catalog `engine.vpipe.options`): the text
  // the panel shows for it (the app has none of its own), read in the
  // UI's language when the catalog took it.
  bool        declared = false;
  std::string label, note, help, group;
};

const char*
kind_name(Kind k)
{
  switch (k) {
  case Kind::Bool: return "bool";
  case Kind::Int: return "int";
  case Kind::Real: return "real";
  case Kind::List: return "list";
  case Kind::Choice: return "choice";
  case Kind::Sigmas: return "sigmas";
  }
  return "bool";
}

Json
vpipe_block(const ModelEntry& m)
{
  return jget(m.engine, "vpipe", Json::object());
}

bool
takes(const Json& vp, std::string_view tier)
{
  for (const auto& t : jget(vp, "accel", Json::array())) {
    if (t.is_string() && t.get<std::string>() == tier) {
      return true;
    }
  }
  return false;
}

// The catalog's table for `preference` (`presets.<preference>`); {} when
// the model has none.
Json
preset_table(const Json& vp, std::string_view preference)
{
  const Json t = jget(jget(vp, "presets", Json::object()),
                      std::string(preference).c_str(), Json::object());
  return t.is_object() ? t : Json::object();
}

// ...and for a request that CONTINUES a clip, its `continuation` table's
// keys laid over it; on a Mac whose GPU has no matrix cores, its
// `without_matrix_cores` table's. A preset table says what an M5 runs:
// its Sage and int8 stay off before it whatever the table says, and what
// a model runs INSTEAD there -- Sol, which Krea 2's Fast gives up on an
// M5 for the int8 P*V -- is that table's.
Json
preset_table(const Json& vp, std::string_view preference,
             const TuningContext& ctx)
{
  Json t = preset_table(vp, preference);
  const auto lay = [&](const char* key) {
    const Json c = jget(jget(vp, key, Json::object()),
                        std::string(preference).c_str(), Json::object());
    for (auto it = c.begin(); c.is_object() && it != c.end(); ++it) {
      t[it.key()] = it.value();
    }
  };
  if (ctx.continuation) {
    lay("continuation");
  }
  if (!ctx.matrix_cores) {
    lay("without_matrix_cores");
  }
  // ...and on a Mac of less memory than its `small_memory` table's
  // `below_gb`, that table's (RelayVSR's: its weights held in int8 at Per
  // Token, 4.3 GB against 8.4, so a small clip fits a 16 GB Mac).
  const Json sm = jget(vp, "small_memory", Json());
  if (sm.is_object() && ctx.ram_gb > 0 &&
      ctx.ram_gb < jget(sm, "below_gb", 0.0)) {
    const Json c = jget(sm, std::string(preference).c_str(),
                        Json::object());
    for (auto it = c.begin(); c.is_object() && it != c.end(); ++it) {
      t[it.key()] = it.value();
    }
  }
  return t;
}

// Whether `preference` runs TaoMate's method: its table says so (none
// does: it is Custom's alternative, DESIGN §10a), its adapter is here,
// and the Mac has the memory its table asks (`taomate.min_ram_gb`).
bool
taomate_preset(const Json& vp, const TuningContext& ctx,
               std::string_view preference)
{
  const Json tm = jget(vp, "taomate", Json());
  return tm.is_object() && ctx.taomate_installed &&
         jget(preset_table(vp, preference, ctx), "taomate", false) &&
         ctx.ram_gb >= jget(tm, "min_ram_gb", 0u);
}

// A preset's shifts for an adapter with its VERSION's laid over them:
// the version is what was distilled at them.
Json
with_version_config(Json preset, const Json& version)
{
  if (!preset.is_object()) {
    preset = Json::object();
  }
  for (auto it = version.begin(); version.is_object() && it != version.end();
       ++it) {
    preset[it.key()] = it.value();
  }
  return preset;
}

// The few-step adapter a preference runs with: its table's candidates in
// order, the first installed taken (each with its own steps and shifts);
// a model with no table for it, its `turbo` block's LoRA when installed.
struct TurboPick {
  std::string id, name, path;          // path "": none
  int         steps = 0;
  Json        config = Json::object();  // its sigma shifts
  Json        missing = Json::array();  // wanted, none installed
};

TurboPick
pick_turbo(const ModelEntry& m, const TuningContext& ctx,
           std::string_view preference)
{
  const Json vp = vpipe_block(m);
  const Json p = preset_table(vp, preference, ctx);
  TurboPick t;
  if (p.contains("turbo")) {
    const Json c = p["turbo"];
    for (const auto& cand : c.is_array() ? c : Json::array()) {
      const auto id = jget<std::string>(cand, "lora", "");
      const auto it = ctx.loras.find(id);
      if (it != ctx.loras.end() && !it->second.path.empty()) {
        t.id = id;
        t.name = it->second.name;
        t.path = it->second.path;
        t.steps = jget(cand, "steps", 0);
        t.config = with_version_config(jget(cand, "config", Json::object()),
                                       it->second.config);
        t.missing = Json::array();
        return t;
      }
      t.missing.push_back(
          {{"id", id},
           {"name", it != ctx.loras.end() ? it->second.name : id}});
    }
    return t;
  }
  const Json turbo = jget(vp, "turbo", Json());
  if (turbo.is_object() && ctx.turbo_installed && !ctx.turbo_path.empty()) {
    t.id = jget<std::string>(turbo, "lora", "");
    t.name = ctx.turbo_name;
    t.path = ctx.turbo_path;
    t.config = with_version_config(jget(turbo, "config", Json::object()),
                                   ctx.turbo_config);
  }
  return t;
}

// A weight file as one spelling: /tmp and /private/tmp, or a relative
// path, are one file.
std::string
file_key(const std::string& path)
{
  std::error_code ec;
  const auto c = std::filesystem::weakly_canonical(path, ec);
  return ec ? path : c.string();
}

// A folder's largest .safetensors: the weights it holds.
std::filesystem::path
largest_weights(const std::filesystem::path& dir)
{
  std::error_code ec;
  std::filesystem::path biggest;
  std::uintmax_t most = 0;
  for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
    if (e.path().extension() == ".safetensors") {
      const auto sz = e.file_size(ec);
      if (!ec && sz > most) {
        most = sz;
        biggest = e.path();
      }
    }
  }
  return biggest;
}

// The LoRAs a Custom names (its "loras"), as they can be used: each by
// its file, once; a file that is not there kept, marked missing and off
// -- and "wanted" where it was on, so the choice outlives the file's
// absence (on again when it is back) and Start can say what it left out.
// Its strength is held to -2..2: a negative one takes the adapter's
// change away from the model (W x - s B (A x)), as ComfyUI's LoRA loader
// allows -- a slider LoRA turned the other way, a style subtracted.
// vpipe takes any strength and skips an adapter only at exactly 0. How
// many may be on -- vpipe's slots, kLoraSlots -- is settled after
// (settle_loras).
Json
loras_of(const Json& in)
{
  Json out = Json::array();
  if (!in.is_array()) {
    return out;
  }
  std::set<std::string> seen;
  for (const auto& l : in) {
    const auto path = lora_file(jget<std::string>(l, "path", ""));
    if (path.empty() || !seen.insert(path).second) {
      continue;
    }
    std::error_code ec;
    const bool missing = !std::filesystem::exists(path, ec);
    const bool asked = jget(l, "on", false) || jget(l, "wanted", false);
    double scale = jget(l, "scale", 1.0);
    scale = std::isfinite(scale) ? std::clamp(scale, -2.0, 2.0) : 1.0;
    Json e = {{"path", path}, {"scale", scale}, {"on", !missing && asked},
              {"missing", missing}};
    if (missing && asked) {
      e["wanted"] = true;
    }
    // Two passes: the one it runs in, kept while they are off (0: both).
    if (const int pass = jget(l, "pass", 0); pass == 1 || pass == 2) {
      e["pass"] = pass;
    }
    out.push_back(std::move(e));
  }
  return out;
}

// Community checkpoints a Custom names for one part (its "dits" or
// "vaes"): each file or folder, marked missing when it is not there (and
// "wanted" where it was on, as a LoRA); the one on -- at most one, and
// not a missing one -- replaces the model's.
// The DIALS a Custom names, as they can be used: each by its file, on
// (a file not there off, "wanted" while it was asked for), its strength
// held to -2..2, and -- `schedule`, a clip -- its SCHEDULE: points
// [x, strength] over the clip's time (x 0 its first frame, 1 its end),
// sorted, held to the square; one of none or one point is a constant
// (a picture's always).
Json
dials_of(const Json& overrides, bool schedule)
{
  Json out = Json::array();
  const Json in = jget(overrides, "dials", Json::array());
  if (!in.is_array()) {
    return out;
  }
  for (const auto& d : in) {
    const auto path = file_key(jget<std::string>(d, "path", ""));
    if (path.empty()) {
      continue;
    }
    std::error_code ec;
    const bool missing = !std::filesystem::exists(path, ec);
    const bool asked = jget(d, "on", true);
    const double s = std::clamp(jget(d, "strength", 1.0), -3.0, 3.0);
    Json e = {{"path", path}, {"on", asked && !missing},
              {"missing", missing}, {"strength", s}};
    if (missing && asked) {
      e["wanted"] = true;
    }
    Json pts = Json::array();
    if (schedule) {
      std::vector<std::pair<double, double>> p;
      for (const auto& q : jget(d, "points", Json::array())) {
        if (q.is_array() && q.size() == 2 && q[0].is_number() &&
            q[1].is_number()) {
          p.emplace_back(std::clamp(q[0].get<double>(), 0.0, 1.0),
                         std::clamp(q[1].get<double>(), -3.0, 3.0));
        }
      }
      std::stable_sort(p.begin(), p.end(), [](auto& a, auto& b) {
        return a.first < b.first;
      });
      // Strictly increasing times (vpipe's keys): one a time, the last.
      std::vector<std::pair<double, double>> u;
      for (const auto& q : p) {
        if (!u.empty() && q.first - u.back().first < 1e-6) {
          u.back() = q;
        } else {
          u.push_back(q);
        }
      }
      if (u.size() >= 2) {
        for (const auto& q : u) {
          pts.push_back(Json::array({q.first, q.second}));
        }
      }
    }
    if (!pts.empty()) {
      e["points"] = std::move(pts);
    }
    // Its file's own words: the name, what it does, its two sides.
    e["about"] = dial_about(path);
    out.push_back(std::move(e));
  }
  return out;
}

Json
checkpoints_of(const Json& overrides, const char* key)
{
  Json out = Json::array();
  const Json in = jget(overrides, key, Json::array());
  if (!in.is_array()) {
    return out;
  }
  bool one_on = false;
  for (const auto& c : in) {
    const auto path = file_key(jget<std::string>(c, "path", ""));
    if (path.empty()) {
      continue;
    }
    std::error_code ec;
    const bool missing = !std::filesystem::exists(path, ec);
    const bool asked = jget(c, "on", false) || jget(c, "wanted", false);
    const bool on = !missing && asked && !one_on;
    one_on = one_on || on;
    Json e = {{"path", path}, {"on", on}, {"missing", missing}};
    if (missing && asked) {
      e["wanted"] = true;
    }
    out.push_back(std::move(e));
  }
  return out;
}

// A key an option may have: lower_snake, as vpipe spells its own.
bool
snake(std::string_view k)
{
  return !k.empty() && k.size() <= 64 && k.front() >= 'a' &&
         k.front() <= 'z' &&
         std::all_of(k.begin(), k.end(), [](char c) {
           return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                  c == '_';
         });
}

// The options a family declares for itself (catalog
// `engine.vpipe.options`: an extension's knobs for its own stages),
// after Valtz's: each {key, type: bool | int | real | choice (its
// `choices`, strings: VOSR's colour fix), min, max, step,
// default, presets: {speed, balanced, quality}, needs, excludes,
// requires: "matrix-cores", requires_model: <catalog id> (offered
// "not-installed" without it), label, note, help, group, stage}. A key
// Valtz offers itself, or one already declared, is not taken: one key,
// one meaning.
void
declared_offers(const Json& vp, const TuningContext& ctx,
                std::string_view preference, std::vector<Offer>& out)
{
  static const std::set<std::string> kOwn = {
    "steps", "loras", "dits", "vaes", "hyperflow", "pika_flex", "anyflow2",
    "pi_h3",
    "pi_h3_steps", "pi_h3_vae", "hyperflow_flash", "hyperflow_flash_steps",
    "ultraframe", "ultraframe_mode", "ultraframe_upscaler",
    "ultraframe_vae", "ultraframe_noise", "two_pass", "two_pass_scale",
    "two_pass_upscaler", "two_pass_steps", "two_pass_noise",
    "two_pass_sigmas", "two_pass_by", "two_pass_size_by", "two_pass_edge",
    "taomate", "vdn", "vdn_range",
    "sol_attn", "sol_threshold", "spark_attn", "spark_topk", "spark_mode",
    "sol_tau", "sage_attn", "sage_pv8", "sage_pv8_all_rows", "i8_gemm",
    "i8_gemm_tier", "vae_i8_gemm",
    "vae_i8_gemm_tier", "ane_ffn", "ane_qkv", "ane_int8", "ane_int8_tier",
    "motion_cache", "video_shift", "audio_shift", "shift", "turbo",
    "fast_decoder", "refine_start", "preview", "sampler", "sigmas",
    "video_sigmas", "audio_sigmas"};
  for (const auto& d : jget(vp, "options", Json::array())) {
    const auto key = jget<std::string>(d, "key", "");
    const auto type = jget<std::string>(d, "type", "bool");
    const bool taken = std::any_of(out.begin(), out.end(),
                                   [&](const Offer& o) {
                                     return o.key == key;
                                   });
    // Offered only where its request is (`when`: "control", a clip
    // following a control clip).
    if (jget<std::string>(d, "when", "") == "control" && !ctx.control) {
      continue;
    }
    if (!snake(key) || kOwn.contains(key) || taken ||
        (type != "bool" && type != "int" && type != "real" &&
         type != "choice")) {
      continue;
    }
    if (type == "choice") {
      Offer o{key, Kind::Choice};
      for (const auto& c : jget(d, "choices", Json::array())) {
        if (c.is_string() && snake(c.get<std::string>())) {
          o.choices.push_back(c);
        }
      }
      if (o.choices.empty()) {
        continue;
      }
      // Its preference's, else its default, else its first.
      o.preset = jget(jget(d, "presets", Json::object()),
                      std::string(preference).c_str(),
                      jget(d, "default", o.choices.front()));
      if (std::ranges::find(o.choices, o.preset) == o.choices.end()) {
        o.preset = o.choices.front();
      }
      o.needs = jget<std::string>(d, "needs", "");
      // a model it needs that is not here: offered, not taken
      if (const auto rm = jget<std::string>(d, "requires_model", "");
          !rm.empty() && !ctx.models_here.contains(rm)) {
        o.available = false;
        o.why = "not-installed";
      }
      o.declared = true;
      o.label = jget<std::string>(d, "label", key);
      o.note = jget<std::string>(d, "note", "");
      o.help = jget<std::string>(d, "help", "");
      o.group = jget<std::string>(d, "group", "");
      out.push_back(std::move(o));
      continue;
    }
    const Kind kind = type == "int"    ? Kind::Int
                      : type == "real" ? Kind::Real
                                       : Kind::Bool;
    Offer o{key, kind, jget(d, "min", 0.0), jget(d, "max", 1.0),
            jget(d, "step", kind == Kind::Int ? 1.0 : 0.05)};
    if (o.max < o.min) {
      std::swap(o.min, o.max);
    }
    const Json fallback = kind == Kind::Bool ? Json(false) : Json(o.min);
    o.preset = jget(jget(d, "presets", Json::object()),
                    std::string(preference).c_str(),
                    jget(d, "default", fallback));
    if (kind != Kind::Bool && o.preset.is_number()) {
      const double v = std::clamp(o.preset.get<double>(), o.min, o.max);
      o.preset = kind == Kind::Int ? Json(static_cast<int>(std::lround(v)))
                                   : Json(v);
    } else if (kind == Kind::Bool && !o.preset.is_boolean()) {
      o.preset = false;
    } else if (kind != Kind::Bool && !o.preset.is_number()) {
      o.preset = fallback;
    }
    if (jget<std::string>(d, "requires", "") == "matrix-cores" &&
        !ctx.matrix_cores) {
      o.available = false;
      o.why = "needs-matrix-cores";
    }
    if (const auto rm = jget<std::string>(d, "requires_model", "");
        !rm.empty() && !ctx.models_here.contains(rm)) {
      o.available = false;
      o.why = "not-installed";
    }
    o.needs = jget<std::string>(d, "needs", "");
    for (const auto& x : jget(d, "excludes", Json::array())) {
      if (x.is_string()) {
        o.excludes.push_back(x);
      }
    }
    o.declared = true;
    o.label = jget<std::string>(d, "label", key);
    o.note = jget<std::string>(d, "note", "");
    o.help = jget<std::string>(d, "help", "");
    o.group = jget<std::string>(d, "group", "");
    out.push_back(std::move(o));
  }
}

Json coerce(const Offer& o, const Json& v);

// TWO PASSES (catalog `two_pass`, MiniMax H3's): a draft, enlarged, and
// refined at the size -- BY one of three (`two_pass_by`):
//  * "own": the model's own DiT, a ComfyUI graph's two samplers -- the
//    draft by the steps, schedule and LoRAs set here, its latent or its
//    frames enlarged, then `two_pass_steps` from `two_pass_noise` or a
//    schedule of its own, the sound carried through both;
//  * "regenerate", "regenerate-ic": NVIDIA's refiners (catalog
//    `regenerate`, DESIGN §4q), the draft's latent enlarged and refined
//    under theirs, with arithmetic of its own (kRegeneratePrefix).
// Past the model's trained size, its refiner here, that is on by itself.
// DWD UltraFrame, two passes under its adapter, has a switch of its own
// and shares the draft's size (`two_pass_size_by`, `_scale`, `_edge`).
void
two_pass_offers(const Json& vp, const TuningContext& ctx, bool edit,
                const Json& overrides, std::vector<Offer>& out)
{
  const Json tp = jget(vp, "two_pass", Json());
  if (!tp.is_object()) {
    return;
  }
  const auto says = [&](const char* k) {
    return overrides.is_object() && overrides.contains(k);
  };
  const auto flag = [&](const char* k) {
    return overrides.is_object() && jget(overrides, k, false);
  };
  const bool refiners = jget(jget(vp, "regenerate", Json::object()), "with",
                             Json()).is_array();
  const bool none = ctx.two_pass_upscalers.empty();
  const bool own_here = !edit && ctx.two_pass && !none &&
                        !ctx.continuation && !ctx.control;
  const bool refined_here = !edit && !ctx.two_pass_refiners.empty();
  const std::string own_why = edit               ? "not-for-model"
                              : !ctx.two_pass    ? "needs-engine"
                              : ctx.continuation ? "continues"
                              : ctx.control      ? "controlled"
                              : none             ? "not-installed"
                                                 : "";
  // Off is SAID by itself, or beside a refiner it turns off; a whole save
  // holds every value, so its "off, the model's own" -- or, from before
  // there was a choice, off with no `two_pass_by` -- says nothing.
  const bool unsaid =
      says("two_pass") && !flag("two_pass") &&
      (says("two_pass_by") ? overrides["two_pass_by"] == "own"
                           : says("two_pass_scale"));
  const bool off = says("two_pass") && !flag("two_pass") && !unsaid;
  const bool ultra = flag("ultraframe") && ctx.ultraframe_installed &&
                     !ctx.continuation;
  const bool pi = flag("pi_h3") && ctx.pi_dit_installed;
  const bool flash = flag("hyperflow_flash") && ctx.flash_installed;
  // A refine for the clip by itself: past the size, its refiner here --
  // not beside what makes it in one pass (pi-H3's pixel head leaves no
  // latent; Flash's DiT is not the one the refiner was trained on).
  const bool itself = refined_here && ctx.past && !ultra && !flash &&
                      !(pi && !flag("pi_h3_vae"));
  std::string by = itself && !flag("two_pass") ? ctx.refiner_by
                   : own_here || !refined_here ? "own"
                                               : ctx.refiner_by;
  if (!unsaid && says("two_pass_by") &&
      overrides["two_pass_by"].is_string()) {
    const auto& w = overrides["two_pass_by"].get_ref<const std::string&>();
    if (w == "own" ? own_here : ctx.two_pass_refiners.contains(w)) {
      by = w;
    }
  }
  const bool own = by == "own";
  Offer o{"two_pass", Kind::Bool};
  o.available = own_here || refined_here;
  o.why = o.available ? "" : own_why;
  o.deaf = unsaid;
  o.preset = itself && !off;
  o.excludes = Json::array({"ultraframe"});
  // A method whose draft has no second pass: pi-H3's, TaoMate's
  // streaming; and, on an engine without it, one on a grid of its own.
  if (own || !flag("pi_h3_vae")) {
    o.excludes.push_back("pi_h3");
  }
  if (own) {
    if (!flag("taomate_lora")) {
      o.excludes.push_back("taomate");
    }
    if (!ctx.two_pass_grids) {
      for (const char* k : {"hyperflow_flash", "pika_flex", "anyflow2"}) {
        o.excludes.push_back(k);
      }
    }
  }
  const bool available = o.available;
  const std::string why = o.why;
  out.push_back(std::move(o));
  if (refiners) {
    Offer b{"two_pass_by", Kind::Choice};
    b.available = available;
    b.why = why;
    Json gone = Json::array();
    for (const char* k : {"own", "regenerate", "regenerate-ic"}) {
      b.choices.push_back(k);
      if (std::string_view(k) == "own"
              ? !own_here : !ctx.two_pass_refiners.contains(k)) {
        gone.push_back(k);
      }
    }
    if (!gone.empty()) {
      b.withheld = {{"two_pass", gone}};
    }
    b.withheld["hyperflow_flash"] =
        Json::array({"regenerate", "regenerate-ic"});
    b.preset = by;
    // (One not here, or a smaller clip's own, leaves it as it would be.)
    b.deaf = says("two_pass_by") && overrides["two_pass_by"] != by;
    b.needs = "two_pass";
    out.push_back(std::move(b));
  }
  // The draft's size: a share of the clip's, or its short side in pixels
  // (a refiner's 768). UltraFrame's too.
  const Json uf = jget(vp, "ultraframe", Json::object());
  const Json rg = jget(vp, "regenerate", Json::object());
  const bool uf_here = ctx.ultraframe_installed && !edit &&
                       !ctx.continuation;
  // (An older save's share was the model's own two passes'.)
  const bool deaf = unsaid && !(ultra && says("two_pass_size_by"));
  const auto size = [&](Offer x, Json preset) {
    x.available = available || uf_here;
    x.why = x.available ? "" : why;
    x.preset = std::move(preset);
    x.deaf = deaf;
    out.push_back(std::move(x));
  };
  Offer sb{"two_pass_size_by", Kind::Choice};
  sb.choices = Json::array({"ratio", "edge"});
  size(std::move(sb), ultra || own ? "ratio" : "edge");
  size(Offer{"two_pass_scale", Kind::Real, 0.25, 1.0, 0.05},
       ultra ? jget(uf, "draft_scale", 0.5333333)
             : jget(tp, "scale", 0.8));
  size(Offer{"two_pass_edge", Kind::Int, 256, 2160, 32},
       jget(rg, "draft", jget(tp, "edge", 768)));
  const auto add = [&](Offer x, Json preset) {
    x.available = own_here;
    x.why = own_why;
    x.preset = std::move(preset);
    x.needs = "two_pass";
    out.push_back(std::move(x));
  };
  // What enlarges it, the first here by default: the latent upscaler.
  Offer u{"two_pass_upscaler", Kind::Choice};
  std::string first;
  Json gone = Json::array();
  for (const char* k : {"latent", "relayvsr", "relayvsr-x2", "kandinsky",
                        "ultrasharp"}) {
    const bool here = ctx.two_pass_upscalers.contains(k);
    if (here && first.empty()) {
      first = k;
      u.choices.insert(u.choices.begin(), k);  // what a withheld one is
    } else {
      u.choices.push_back(k);
    }
    if (!here) {
      gone.push_back(k);
    }
  }
  if (!gone.empty() && !none) {
    u.withheld = {{"two_pass", gone}};
  }
  add(std::move(u), first.empty() ? "latent" : first);
  // Its steps and noise: a method's own (catalog `methods`), where one on
  // runs a grid that says where its last steps start.
  Json steps = jget(tp, "steps", 3);
  Json grids = Json::array();
  const Json methods = jget(tp, "methods", Json::object());
  for (auto it = methods.begin(); it != methods.end(); ++it) {
    if (jget(it.value(), "grid", false)) {
      grids.push_back(it.key());
    }
    if (flag(it.key().c_str())) {
      steps = jget(it.value(), "steps", steps);
    }
  }
  add(Offer{"two_pass_steps", Kind::Int, 1, 50, 1}, steps);
  Offer z{"two_pass_noise", Kind::Real, 0.05, 1.0, 0.01};
  z.extra = {{"grids", std::move(grids)}};
  add(std::move(z), jget(tp, "noise", 0.64));
  add(Offer{"two_pass_sigmas", Kind::Sigmas, 0.0, 1.0, 0.0}, "");
}

// The options `m` offers, in the order a panel lists them: the steps and
// what sets them, then attention, then the rest of the arithmetic, then
// the schedule.
std::vector<Offer>
offers(const ModelEntry& m, const TuningContext& ctx,
       std::string_view preference, bool edit, const Json& overrides)
{
  const Json vp = vpipe_block(m);
  const Json cfg = jget(vp, "config", Json::object());
  const Json table = preset_table(vp, preference, ctx);
  const TurboPick pick = pick_turbo(m, ctx, preference);
  const bool turbo_on = !pick.path.empty();
  // Its steps on, and off: its own count, else the turbo block's table.
  const int steps_on = pick.steps > 0
      ? pick.steps : preset_steps(m, preference, edit, true);
  const int steps_off = preset_steps(m, preference, edit, false);
  // A song's generator (YuE2) takes no LoRA and no DiT of one's own, and
  // its flow matching schedules itself; its decoder may be another.
  const bool sound = m.role == "audio";
  // An upscaler (FlashVSR, VOSR) restores in its own one step: only its
  // arithmetic is anyone's to choose -- no adapter, no checkpoint in its
  // model's place, no schedule.
  const bool upscale = m.role == "upscale";
  std::vector<Offer> out;
  // A RefMod maker (shape "refmod", DESIGN §4s) runs no model of its own:
  // its knobs -- how a RefMod is made -- are all it offers.
  if (jget<std::string>(vp, "shape", "") == "refmod") {
    declared_offers(vp, ctx, preference, out);
    return out;
  }
  // Nor does a frame interpolator (RIFE, DESIGN §4u): one forward a
  // frame, its knobs declared -- the scale its flow is read at, its
  // scene cut -- and nothing of a denoiser's.
  if (m.role == "interpolate") {
    declared_offers(vp, ctx, preference, out);
    return out;
  }

  // Speech (MOSS-TTS) samples a token a frame: no steps to take; nor
  // does a checkpoint whose schedule is its own (`steps_fixed`).
  if (!jget(vp, "speech", Json()).is_object() &&
      !jget(vp, "steps_fixed", false)) {
    Offer o{"steps", Kind::Int, 1, 100, 1};
    o.preset = turbo_on ? steps_on : steps_off;
    out.push_back(std::move(o));
  }
  // A refiner's START (Open-H3-Regenerate-2K, DESIGN §4q): the noise the
  // enlarged clip is put back to. DRAFT, its `keep_draft_sigma` (0.7),
  // keeps the draft's faces and lettering and adds detail; RELEASE is
  // NVIDIA's own grid, from 0.909 -- about 9% of the draft kept, which
  // drew a 768P draft's Japanese-looking woman as another and garbled its
  // sign's words (measured 2026-10-31 on an M5 Ultra, 1920 x 1088 x 22).
  // The draft's at every preference: what changes there is the arithmetic.
  // A refiner without one (in context: HyperFlow's grid its start) has
  // no choice.
  if (upscale && jget(jget(vp, "regenerate", Json::object()),
                      "keep_draft_sigma", Json()).is_number()) {
    Offer o{"refine_start", Kind::Choice};
    o.choices = Json::array({"draft", "release"});
    o.preset = "draft";
    out.push_back(std::move(o));
  }
  if (const Json hf = jget(vp, "hyperflow", Json()); hf.is_object()) {
    Offer o{"hyperflow", Kind::Bool};
    o.available = ctx.hyperflow_installed;
    o.why = o.available ? "" : "not-installed";
    o.preset = false;
    // It takes a LoRA slot, the Turbo LoRA's (settle_loras).
    o.fixes = {{"steps", jget(hf, "steps", 8)}};
    out.push_back(std::move(o));
  }
  // Pika H3 Flex: Pika Labs' six-step post-training of the DiT, an
  // adapter whose manifest states how it must be sampled -- its own grid
  // at shifts 12 / 3, each step re-noised, which vpipe reads beside the
  // file -- in the Turbo LoRA's slot (settle_loras). Custom's to turn on:
  // no preset does. vpipe refuses it beside another sampler of its own
  // (HyperFlow's); MotionCache has nothing to reuse in six steps.
  if (const Json pk = jget(vp, "pika_flex", Json()); pk.is_object()) {
    Offer o{"pika_flex", Kind::Bool};
    o.available = ctx.pika_installed;
    o.why = o.available ? "" : "not-installed";
    o.preset = false;
    o.fixes = {{"steps", jget(pk, "steps", 6)}};
    const Json fx = jget(pk, "fixes", Json::object());
    for (auto it = fx.begin(); it != fx.end(); ++it) {
      o.fixes[it.key()] = it.value();
    }
    o.excludes = Json::array({"hyperflow", "taomate", "motion_cache",
                              "anyflow2"});
    out.push_back(std::move(o));
  }
  // AnyFlow 2.0: NVlabs' four-step distillation of the DiT, an adapter
  // whose inference.yml beside it states its grid -- Euler at shifts
  // 12 / 3 -- and whose curvature heads vpipe folds a step at a time, in
  // the Turbo LoRA's slot (settle_loras). Custom's to turn on: no preset
  // does. Not beside another sampler of its own (HyperFlow, Pika H3
  // Flex, TaoMate), nor MotionCache, which four steps have nothing to
  // reuse in, nor VDN's branch, which it was not trained beside.
  if (const Json af = jget(vp, "anyflow2", Json()); af.is_object()) {
    Offer o{"anyflow2", Kind::Bool};
    o.available = ctx.anyflow2_installed;
    o.why = o.available ? "" : "not-installed";
    o.preset = false;
    o.fixes = {{"steps", jget(af, "steps", 4)}};
    const Json fx = jget(af, "fixes", Json::object());
    for (auto it = fx.begin(); it != fx.end(); ++it) {
      o.fixes[it.key()] = it.value();
    }
    o.excludes = Json::array({"hyperflow", "pika_flex", "taomate",
                              "motion_cache", "vdn"});
    out.push_back(std::move(o));
  }
  // pi-H3: Lakonik's pi-Flow v2 distillations of FL2VA, two or four
  // steps, each an adapter of a LoRA and whole-tensor overwrites trained
  // on the PRUNED DiT -- which it runs over (the controller names it as
  // generate-video's dit_dir) -- its grid read by vpipe off its header
  // and folder. DWD (on by default, the release's recommendation) also
  // decodes the last step's features to frames by its own pixel head, no
  // VAE decoder. Custom's alone. Not beside another sampler of its own
  // (HyperFlow, Pika H3 Flex, TaoMate) nor MotionCache or VDN, which its
  // two or four steps have nothing to gain from.
  if (const Json pi = jget(vp, "pi_h3", Json()); pi.is_object()) {
    const auto asked = [&](const char* k, const Json& d) {
      return overrides.is_object() && overrides.contains(k)
                 ? overrides[k] : d;
    };
    // Its step count as asked, else the 4-step if it is here.
    const bool four_here = ctx.pi_adapters.contains("4-dwd") ||
                           ctx.pi_adapters.contains("4");
    const Json st = asked("pi_h3_steps", four_here || ctx.pi_adapters.empty()
                                             ? Json("4") : Json("2"));
    const std::string steps =
        st.is_string() ? st.get<std::string>()
        : st.is_number() ? std::to_string(st.get<int>()) : "4";
    Offer o{"pi_h3", Kind::Bool};
    o.available = ctx.pi_dit_installed && !ctx.pi_adapters.empty() && !edit;
    o.why = edit ? "not-for-model"
            : o.available ? "" : "not-installed";
    o.preset = false;
    o.fixes = {{"steps", steps == "2" ? 2 : 4}};
    const Json fx = jget(pi, "fixes", Json::object());
    for (auto it = fx.begin(); it != fx.end(); ++it) {
      o.fixes[it.key()] = it.value();
    }
    o.excludes = Json::array({"hyperflow", "pika_flex", "taomate",
                              "motion_cache", "vdn", "anyflow2"});
    const bool pi_available = o.available;
    const std::string pi_why = o.why;
    out.push_back(std::move(o));
    Offer s{"pi_h3_steps", Kind::Choice};
    s.available = pi_available;
    s.why = pi_why;
    s.choices = Json::array({"4", "2"});
    s.preset = four_here || ctx.pi_adapters.empty() ? "4" : "2";
    s.needs = "pi_h3";
    out.push_back(std::move(s));
    // DWD by default (the release's recommendation): the VAE-decoded
    // adapter is the one asked for, off unless set -- an option whose
    // switch is off settles off.
    Offer d{"pi_h3_vae", Kind::Bool};
    d.available = pi_available;
    d.why = pi_why;
    d.preset = false;
    d.needs = "pi_h3";
    out.push_back(std::move(d));
  }
  // DWD UltraFrame (Relic Studios, Ref2VA's): a pi-Flow-like adapter on
  // the PRUNED Ref2VA DiT -- which the controller names as generate-
  // video's dit_dir -- that makes the clip in TWO STAGES, a draft at
  // about half the size, its latent enlarged by the LMS upscaler and
  // refined at the size (the graph builder lays both), decoded by its
  // pixel head. Its grid is the mode's (vpipe's `two_stage_mode`), so the
  // steps are its own. Custom's alone: not beside another sampler of its
  // own, MotionCache or VDN; not for a clip continued (no extend in its
  // release: the draft would re-noise the clip's tail).
  if (const Json uf = jget(vp, "ultraframe", Json()); uf.is_object()) {
    const auto asked = [&](const char* k, const Json& d) {
      return overrides.is_object() && overrides.contains(k)
                 ? overrides[k] : d;
    };
    const Json md = asked("ultraframe_mode", Json("fast"));
    const std::string mode = md.is_string() ? md.get<std::string>()
                                            : "fast";
    const Json modes = jget(uf, "modes", Json::object());
    Offer o{"ultraframe", Kind::Bool};
    o.available = ctx.ultraframe_installed && !edit && !ctx.continuation;
    o.why = edit || ctx.continuation ? "not-for-model"
            : o.available ? "" : "not-installed";
    o.preset = false;
    o.fixes = {{"steps", jget(modes, mode.c_str(), 3)}};
    const Json fx = jget(uf, "fixes", Json::object());
    for (auto it = fx.begin(); it != fx.end(); ++it) {
      o.fixes[it.key()] = it.value();
    }
    o.excludes = Json::array({"hyperflow", "pika_flex", "pi_h3", "taomate",
                              "motion_cache", "vdn", "hyperflow_flash",
                              "anyflow2"});
    const bool available = o.available;
    const std::string why = o.why;
    out.push_back(std::move(o));
    Offer s{"ultraframe_mode", Kind::Choice};
    s.available = available;
    s.why = why;
    s.choices = Json::array({"fast", "cinema", "draft"});
    s.preset = "fast";
    s.needs = "ultraframe";
    out.push_back(std::move(s));
    // What enlarges the draft: its LMS upscaler, in latent space (the
    // release's), or a pixel upscaler over its frames, encoded back. One
    // not here goes back to the latent's.
    const Json ups = jget(uf, "upscalers", Json::object());
    if (!ups.empty()) {
      const Json up_asked = asked("ultraframe_upscaler", Json("latent"));
      std::string up = up_asked.is_string() ? up_asked.get<std::string>()
                                            : "latent";
      Offer u{"ultraframe_upscaler", Kind::Choice};
      u.available = available;
      u.why = why;
      u.choices = Json::array({"latent"});
      Json gone = Json::array();
      for (const char* k : {"relayvsr", "relayvsr-x2", "kandinsky",
                            "ultrasharp"}) {
        if (!ups.contains(k)) {
          continue;
        }
        u.choices.push_back(k);
        if (!ctx.ultraframe_upscalers.contains(k)) {
          gone.push_back(k);
        }
      }
      if (!gone.empty()) {
        u.withheld = {{"ultraframe", gone}};
      }
      if (!ctx.ultraframe_upscalers.contains(up)) {
        up = "latent";
      }
      u.preset = "latent";
      u.needs = "ultraframe";
      out.push_back(std::move(u));
      // Its frames by H3's VAE in place of the adapter's pixel head: for
      // a pixel upscaler alone.
      Offer d{"ultraframe_vae", Kind::Bool};
      d.available = available && up != "latent";
      d.why = !available ? why : d.available ? "" : "needs-pixel-upscaler";
      d.preset = false;
      d.needs = "ultraframe";
      out.push_back(std::move(d));
      // The refine's noise: the mode's own, the level its adapter was
      // trained at (MEASURED after a pixel upscaler too: less keeps the
      // draft's slips -- its lettering -- and comes out no steadier).
      const Json noise = jget(uf, "noise", Json::object());
      Offer z{"ultraframe_noise", Kind::Real, 0.2, 0.95, 0.01};
      z.available = available;
      z.why = why;
      z.preset = jget(noise, mode.c_str(), 0.72);
      z.needs = "ultraframe";
      out.push_back(std::move(z));
    }
  }
  two_pass_offers(vp, ctx, edit, overrides, out);
  // HyperFlow H3 Flash: Video Rebirth's compressed few-step H3, a DiT of
  // its own (blocks left out, low-rank projections, the two-time
  // embedding built in) -- which the controller names as generate-video's
  // dit_dir -- sampled on its own 4, 6 or 8-step grid, the graph's
  // `steps` choosing; the base's encoder and VAEs. No LoRA slot of its
  // own: the Turbo LoRA off (settle_loras), a flow-map or sampler adapter
  // beside it refused, MotionCache, VDN (trained per block on all 50)
  // and TaoMate's streaming not offered. Custom's alone. Its shifts are
  // the release's 12 / 3.
  if (const Json fl = jget(vp, "hyperflow_flash", Json()); fl.is_object()) {
    const auto asked = [&](const char* k, const Json& d) {
      return overrides.is_object() && overrides.contains(k)
                 ? overrides[k] : d;
    };
    const Json st = asked("hyperflow_flash_steps", Json("6"));
    const std::string steps =
        st.is_string() ? st.get<std::string>()
        : st.is_number() ? std::to_string(st.get<int>()) : "6";
    Offer o{"hyperflow_flash", Kind::Bool};
    o.available = ctx.flash_installed && !edit;
    o.why = edit ? "not-for-model" : o.available ? "" : "not-installed";
    o.preset = false;
    // With pi-H3 (its adapter on Flash's blocks, on the stock curve):
    // pi-H3's sampler and steps; Flash's grids unused.
    const Json pi_asked = asked("pi_h3", Json(false));
    const bool with_pi = pi_asked.is_boolean() && pi_asked.get<bool>();
    if (!with_pi) {
      o.fixes = {{"steps", steps == "4" ? 4 : steps == "8" ? 8 : 6}};
    }
    const Json fx = jget(fl, "fixes", Json::object());
    for (auto it = fx.begin(); it != fx.end(); ++it) {
      o.fixes[it.key()] = it.value();
    }
    o.excludes = Json::array({"hyperflow", "pika_flex", "taomate",
                              "motion_cache", "vdn", "anyflow2"});
    const bool available = o.available;
    const std::string why = o.why;
    out.push_back(std::move(o));
    Offer s{"hyperflow_flash_steps", Kind::Choice};
    s.available = available;
    s.why = why;
    s.choices = Json::array({"6", "4", "8"});
    s.preset = "6";
    s.needs = "hyperflow_flash";
    out.push_back(std::move(s));
  }
  // TaoMate-H3: a streaming METHOD with its own adapter, not a few-step
  // LoRA -- an alternative Custom offers, which no preset picks:
  // measured slower than Fast's 4-step LoRA, and off its prompt.
  // Not for a clip continued THROUGH a tail (catalog `continuation.
  // guide`: FL2VA's, DESIGN §4e): TaoMate streams from the prompt alone,
  // and vpipe drops the guide beside it -- the clip would open on frames
  // of its own where its first 22 were to redo the tail.
  const bool guided =
      ctx.continuation &&
      jget(jget(vp, "continuation", Json::object()), "guide", Json())
          .is_object();
  if (const Json tm = jget(vp, "taomate", Json()); tm.is_object()) {
    Offer o{"taomate", Kind::Bool};
    o.available = ctx.taomate_installed && !guided;
    o.why = !ctx.taomate_installed ? "not-installed"
            : guided               ? "continues-through"
                                   : "";
    o.preset = o.available && taomate_preset(vp, ctx, preference);
    // It takes a LoRA slot, the Turbo LoRA's (settle_loras); three steps
    // a chunk are the method's own.
    o.fixes = {{"steps", jget(tm, "steps", 3)}};
    // ...and its own schedules' shifts (vpipe's kVideoShift / kAudioShift),
    // shown as what runs.
    const Json fx = jget(tm, "fixes", Json::object());
    for (auto it = fx.begin(); it != fx.end(); ++it) {
      o.fixes[it.key()] = it.value();
    }
    o.excludes = Json::array({"hyperflow", "pika_flex", "vdn",
                              "motion_cache", "anyflow2"});
    const bool tm_available = o.available;
    const std::string tm_why = o.why;
    out.push_back(std::move(o));
    // ...or its adapter ALONE, as an ordinary few-step LoRA: three steps
    // over the whole clip, no soundtrack pass, no chunks, no cache
    // (vpipe's `taomate: off`) -- at the shifts TaoMate's own schedule
    // runs at (`lora_only.fixes`), not the model's defaults. Found to
    // look right on FL2VA; vpipe keeps the mode for comparison.
    if (const Json lo = jget(tm, "lora_only", Json()); lo.is_object()) {
      Offer l{"taomate_lora", Kind::Bool};
      l.available = tm_available;
      l.why = tm_why;
      l.preset = false;
      l.needs = "taomate";
      l.fixes = {{"steps", jget(lo, "steps", 3)}};
      const Json lfx = jget(lo, "fixes", Json::object());
      for (auto it = lfx.begin(); it != lfx.end(); ++it) {
        l.fixes[it.key()] = it.value();
      }
      out.push_back(std::move(l));
    }
  }
  const bool vdn_block = jget(vp, "vdn", Json()).is_object();
  if (vdn_block) {
    Offer o{"vdn", Kind::Bool};
    o.available = ctx.vdn_installed;
    o.why = o.available ? "" : "not-installed";
    o.preset = false;
    o.excludes = Json::array({"sol_attn", "spark_attn"});
    out.push_back(std::move(o));
    // ...and how far its SOFTMAX half reaches, in chunks of 5 latent
    // frames either side of the query's (vpipe's `vdn_range`): the
    // softmax / linear split. Preset at what the branch was trained at
    // (its block's `range`); wider is more of the original attention and
    // its cost, narrower more of the delta rule -- outside its training
    // either way, so judged by eye. A window over the whole clip turns
    // the linear half off (vpipe's full cover).
    Offer r{"vdn_range", Kind::Int, 0, 8, 1};
    r.available = ctx.vdn_installed;
    r.why = r.available ? "" : "not-installed";
    r.preset = jget(jget(vp, "vdn", Json::object()), "range", 1);
    r.needs = "vdn";
    // ...a reach a STEP where the model's stage takes one (vpipe's
    // `vdn_range_steps`: MiniMax H3), as Sol's threshold: the first,
    // structure-deciding steps may keep more of the original attention.
    r.schedule = takes(vp, "vdn_range_steps");
    out.push_back(std::move(r));
  }
  {
    Offer o{"sol_attn", Kind::Bool};
    o.available = takes(vp, "sol_attn");
    o.why = o.available ? "" : "not-for-model";
    o.preset = false;
    out.push_back(std::move(o));
    // Its FLAVOUR (vpipe's `sol_threshold`): how the routing estimates
    // the spread of a query block's proxy scores, which the threshold
    // counts in -- DIAG from the key centroids' per-channel variance
    // (vpipe's default, as Sol always ran), EXACT from their full
    // covariance, the published Sol-Attn's (NVlabs' sol-engine, which
    // Open-H3-Regenerate-2K's refine runs). The two keep different
    // fractions at one threshold. MEASURED by vpipe on that refine (2K x
    // 39, M5 Ultra): exact ~5-10% less error than diag at an equal kept
    // fraction. Every stage Sol runs on takes it.
    Offer f{"sol_threshold", Kind::Choice};
    f.available = takes(vp, "sol_attn");
    f.why = f.available ? "" : "not-for-model";
    f.choices = Json::array({"diag", "exact"});
    f.preset = "diag";
    f.needs = "sol_attn";
    out.push_back(std::move(f));
    // ...and the threshold itself -- where the model's stage takes one a
    // STEP (vpipe's `sol_tau_steps`: MiniMax H3), a schedule too: a
    // step's error under one threshold falls as the noise does, so the
    // later steps may keep fewer blocks.
    Offer t{"sol_tau", Kind::Real, 0.0, 4.0, 0.1};
    t.available = takes(vp, "sol_attn");
    t.why = t.available ? "" : "not-for-model";
    t.preset = 1.0;
    t.needs = "sol_attn";
    t.schedule = takes(vp, "sol_tau_steps");
    out.push_back(std::move(t));
  }
  if (takes(vp, "spark_attn")) {
    // SPARK-ATTN (Spark-H3, arXiv 2611.24256; vpipe 8da4aa08): Sol's
    // ALTERNATIVE on the same attention -- the video's queries and keys
    // regrouped per head so a 64-row block holds rows that attend alike,
    // a share of the key blocks attended exactly, each other block one
    // term weighted about the mean query. The prompt's and soundtrack's
    // rows stay exact; a forward under 8,192 rows stays dense, and the
    // first fifth of the steps. It takes memory Sol does not (about five
    // of the attention's q windows: ~1.1 GB at 832 x 480 x 124). One or
    // the other: vpipe refuses both. Measured by vpipe on the M5 Ultra,
    // a 2560 x 1440 x 15 s refine: a forward 3,531 s dense, 553 s under
    // Spark at 10%, 433 with Sage's QK and P*V on its exact half. Off in
    // every preset. Offered where the engine runs it (an older vpipe
    // takes the keys as no error, and runs dense).
    Offer o{"spark_attn", Kind::Bool};
    o.available = ctx.spark;
    o.why = o.available ? "" : "needs-engine";
    o.preset = false;
    o.excludes = Json::array({"sol_attn"});
    out.push_back(std::move(o));
    // Its share of key blocks kept exact (vpipe's `spark_topk`): the
    // exact half's cost is proportional to it.
    Offer k{"spark_topk", Kind::Real, 0.01, 1.0, 0.01};
    k.available = ctx.spark;
    k.why = o.why;
    k.preset = 0.1;
    k.needs = "spark_attn";
    out.push_back(std::move(k));
    // Which of its parts run (vpipe's `spark_mode`): both -- the
    // release's -- or one alone, or neither (block top-k on the plain
    // block means, the baseline the release compares against).
    Offer m{"spark_mode", Kind::Choice};
    m.available = ctx.spark;
    m.why = o.why;
    m.choices = Json::array({"full", "reblock_only", "reweight_only",
                             "topk_only"});
    m.preset = "full";
    m.needs = "spark_attn";
    out.push_back(std::move(m));
  }
  {
    Offer o{"sage_attn", Kind::Bool};
    o.available = takes(vp, "sage_attn") && ctx.matrix_cores;
    o.why = !takes(vp, "sage_attn") ? "not-for-model"
            : o.available           ? ""
                                    : "needs-matrix-cores";
    o.preset = false;
    out.push_back(std::move(o));
  }
  if (takes(vp, "sage_pv8")) {
    // ...and its P*V in int8 too (vpipe's `sage_pv8`): the flash kernel
    // holds the product in int32 across key blocks, P on a uint8 grid.
    // Off unless a table says (Krea 2's and MOSS-Image's Fast, MiniMax
    // H3's Fast and Med). MEASURED on the M5 Ultra, MiniMax H3 at 1344 x
    // 768 x 362 frames, Fine: the denoise 1942 s against 2110 (the
    // attention 1.18x), vpipe keeping its first quarter of the steps on
    // SageAttention alone; a picture model runs it on every step.
    Offer o{"sage_pv8", Kind::Bool};
    o.available = ctx.matrix_cores;
    o.why = o.available ? "" : "needs-matrix-cores";
    o.preset = false;
    o.needs = "sage_attn";
    out.push_back(std::move(o));
  }
  if (takes(vp, "sage_pv8_all_rows")) {
    // ...on the prompt's and the soundtrack's rows as well as the video's
    // (vpipe's `sage_pv8_all_rows`, MiniMax H3's): off, those rows -- under
    // 1% of a clip's -- keep SageAttention alone.
    Offer o{"sage_pv8_all_rows", Kind::Bool};
    o.available = ctx.matrix_cores;
    o.why = o.available ? "" : "needs-matrix-cores";
    o.preset = false;
    o.needs = "sage_pv8";
    out.push_back(std::move(o));
  }
  {
    Offer o{"i8_gemm", Kind::Bool};
    o.available = takes(vp, "i8_gemm") && ctx.matrix_cores;
    o.why = !takes(vp, "i8_gemm") ? "not-for-model"
            : o.available         ? ""
                                  : "needs-matrix-cores";
    // Fast and Med run int8 GEMMs wherever the GPU has matrix cores;
    // Fine as the model's catalog says. A table says otherwise.
    o.preset = o.available &&
               (preference != "quality" ||
                jget(jget(vp, "generate", Json::object()), "i8_gemm",
                     false));
    out.push_back(std::move(o));
  }
  if (takes(vp, "i8_gemm_tier")) {
    // ...and which of vpipe's int8 GEMMs runs (vpipe's `i8_gemm_tier`,
    // which only some families' DiTs implement -- the catalog names
    // them): ACCURATE, both operands in groups of 64, quantized each
    // call; FAST, the block weights held as Hadamard-rotated int8 in
    // groups of 512; TOKEN, int8 a weight row by a token over the whole
    // contraction, rotated in blocks of 256 first; TOKEN_PLAIN, the same
    // unrotated. Faster down the list, further from the dense picture
    // (token_plain visibly). Accurate unless a table says.
    Offer o{"i8_gemm_tier", Kind::Choice};
    o.available = ctx.matrix_cores;
    o.why = o.available ? "" : "needs-matrix-cores";
    o.choices = Json::array({"accurate", "fast", "token", "token_plain"});
    o.preset = "accurate";
    o.needs = "i8_gemm";
    // With the Neural Engine beside the GPU, Fast is not: the ANE has no
    // module of its groups (vpipe's grouped one is internal), and a DiT
    // keeps no fast layout beside the ANE's stagers. The two per-token
    // tiers stay -- the ANE's int8 runs them too (ane_int8_tier).
    if (takes(vp, "ane_ffn")) {
      o.withheld = {{"ane_ffn", Json::array({"fast"})}};
    }
    out.push_back(std::move(o));
  }
  if (takes(vp, "vae_i8_gemm")) {
    // The CODEC's int8 (vpipe's vae-decode / vae-encode `i8_gemm`): its
    // 3x3 convs on the matrix cores' int8 convolution, an activation
    // channel at a step of its own, and its mid-block attention's two
    // GEMMs. Off unless a table says (Qwen-Image 2.1's Fast, its Turbo's:
    // Fast every 3x3), as vpipe ships it: a codec is the last step before
    // the pixels, with nothing after it to absorb an approximation.
    // MEASURED on the M5 Pro, Qwen-Image 2.1 at 1024^2:
    // the decode 1.15x at Accurate, 1.26x at Fast (~0.15-0.26 s), 50-60
    // dB from the f16 picture; the encode 1.1x.
    Offer o{"vae_i8_gemm", Kind::Bool};
    o.available = ctx.matrix_cores;
    o.why = o.available ? "" : "needs-matrix-cores";
    o.preset = false;
    out.push_back(std::move(o));
    // ...and how much of it: ACCURATE the resnet convs alone (their
    // inputs RMS-normed), FAST every 3x3 the residual stream feeds too.
    // vpipe's token tiers measured as Fast does on a codec (its
    // attention is ~1% of a decode), so they are not offered.
    Offer t{"vae_i8_gemm_tier", Kind::Choice};
    t.available = ctx.matrix_cores;
    t.why = t.available ? "" : "needs-matrix-cores";
    t.choices = Json::array({"accurate", "fast"});
    t.preset = "accurate";
    t.needs = "vae_i8_gemm";
    out.push_back(std::move(t));
  }
  {
    // The Neural Engine beside the GPU: the block's feed-forward, and its
    // q|k|v projection with it (which needs the feed-forward's module:
    // vpipe books the two as one).
    //
    // Fast and Med lend it the feed-forward where the GPU has no matrix
    // cores (before M5: no int8 path) and at most kAneGpuCores of them,
    // and there is a Neural Engine -- there the ANE is a real share of
    // the work. A picture model lends it the q|k|v projection too; a
    // model that says how much memory that pair wants
    // (`ane_qkv_min_ram_gb`: MiniMax H3's 24) only with as much.
    const bool lend = preference != "quality" && !ctx.matrix_cores &&
                      ctx.ane_cores > 0 && ctx.gpu_cores > 0 &&
                      ctx.gpu_cores <= kAneGpuCores;
    Offer f{"ane_ffn", Kind::Bool};
    f.available = takes(vp, "ane_ffn");
    f.why = f.available ? "" : "not-for-model";
    f.preset = f.available && lend;
    const bool f_on = f.preset.get<bool>();
    out.push_back(std::move(f));
    Offer q{"ane_qkv", Kind::Bool};
    q.available = takes(vp, "ane_qkv");
    q.why = q.available ? "" : "not-for-model";
    const Json min_ram = jget(vp, "ane_qkv_min_ram_gb", Json());
    const bool qkv_fits = min_ram.is_number()
        ? ctx.ram_gb >= min_ram.get<double>()
        : m.role == "image";
    q.preset = q.available && f_on && qkv_fits;
    q.needs = "ane_ffn";
    out.push_back(std::move(q));
  }
  if (takes(vp, "ane_ffn") && takes(vp, "ane_int8")) {
    // The Neural Engine's modules in INT8 (vpipe's `ane_int8`, W8A8, its
    // `ane_int8_tier`): the GPU's two per-token int8 tiers on the ANE's
    // rows -- TOKEN each weight row and each projection's input rotated
    // per 256 and given one step a row / a token, TOKEN_PLAIN the same
    // unrotated -- each as far from exact as the GPU tier of its name.
    // Lossy, so off in every preset. MEASURED by vpipe on an M4 Pro,
    // MiniMax H3, two real blocks: the feed-forward split 1.26x the GPU
    // alone in fp16, 1.36x in int8; with q|k|v 1.41x / 1.65x; the
    // video 0.0035 from the GPU's in fp16, 0.0048 token, 0.0081
    // token_plain. Where the module cannot run it (macOS before 26, a
    // width it does not take) vpipe builds the fp16 one.
    //
    // Where the GPU's int8 runs a per-token tier, the ANE's runs the same
    // (follows): one arithmetic over the rows. Elsewhere -- a Mac without
    // matrix cores, the GPU's int8 off or Accurate -- it is one's own.
    const bool tiered = takes(vp, "i8_gemm_tier");
    Offer i{"ane_int8", Kind::Bool};
    i.preset = false;
    i.needs = "ane_ffn";
    if (tiered) {
      i.follows = "i8_gemm_tier";
      i.follow = {{"token", true}, {"token_plain", true}};
    }
    out.push_back(std::move(i));
    Offer t{"ane_int8_tier", Kind::Choice};
    t.choices = Json::array({"token", "token_plain"});
    t.preset = "token";
    t.needs = "ane_int8";
    if (tiered) {
      t.follows = "i8_gemm_tier";
      t.follow = {{"token", "token"}, {"token_plain", "token_plain"}};
    }
    out.push_back(std::move(t));
  }
  if (takes(vp, "motion_cache")) {
    Offer o{"motion_cache", Kind::Bool};
    o.preset = false;
    out.push_back(std::move(o));
  }
  // A model that runs no weights of one's own (catalog `weights` false:
  // MAGI-2, whose family binds no adapter or checkpoint) offers none.
  const bool own_weights = jget(vp, "weights", true);
  if (!sound && !upscale && own_weights) {
    // LoRAs, the few-step one among them: a preset's is the catalog's
    // Turbo LoRA (when installed), on; others are one's own. Up to two
    // on -- vpipe's slots, `lora` .. `lora8` (kLoraSlots).
    Offer o{"loras", Kind::List, 0.0, 2.0, 0.05};
    const double scale = jget(jget(vp, "turbo", Json::object()), "scale",
                              1.0);
    // The preset's adapter, on -- or, a preset that runs without one,
    // the model's usual Turbo LoRA when installed, listed off: Custom can
    // turn it on.
    const Json block = jget(vp, "turbo", Json());
    const bool listed_off = !turbo_on && block.is_object() &&
                            ctx.turbo_installed && !ctx.turbo_path.empty();
    const std::string listed = turbo_on     ? lora_file(pick.path)
                               : listed_off ? lora_file(ctx.turbo_path)
                                            : std::string();
    o.preset = Json::array();
    if (!listed.empty()) {
      o.preset.push_back({{"path", listed}, {"scale", scale},
                          {"on", turbo_on}, {"missing", false}});
    }
    // Every installed LoRA of the family by its name, as the list shows.
    Json names = Json::object();
    for (const auto& [id, l] : ctx.loras) {
      if (!l.path.empty()) {
        names[lora_file(l.path)] = l.label.empty() ? l.name : l.label;
      }
    }
    if (turbo_on && !names.contains(lora_file(pick.path))) {
      names[lora_file(pick.path)] = pick.name;
    } else if (listed_off && !names.contains(listed)) {
      names[listed] = ctx.turbo_name;
    }
    // Its ACCELERATION LoRAs, for Custom's quick pick: the `turbo`
    // block's and every preset's candidates, each at the steps and shifts
    // it runs with -- not HyperFlow's, Pika H3 Flex's or TaoMate's
    // adapter, which have switches of their own.
    Json fast = Json::array();
    {
      std::set<std::string> taken;
      for (const char* own : {"hyperflow", "pika_flex", "anyflow2",
                              "taomate"}) {
        taken.insert(
            jget<std::string>(jget(vp, own, Json::object()), "lora", ""));
      }
      taken.insert(jget<std::string>(jget(vp, "ultraframe", Json::object()),
                                     "adapter", ""));
      const Json pi_adapters = jget(jget(vp, "pi_h3", Json::object()),
                                    "adapters", Json::object());
      for (const auto& [k, id] : pi_adapters.items()) {
        (void)k;
        if (id.is_string()) taken.insert(id.get<std::string>());
      }
      auto offer = [&](const std::string& id, int steps, Json config) {
        if (id.empty() || !taken.insert(id).second) {
          return;
        }
        const auto it = ctx.loras.find(id);
        const bool known = it != ctx.loras.end();
        fast.push_back(
            {{"id", id},
             {"name", !known                  ? id
                      : it->second.label.empty() ? it->second.name
                                                 : it->second.label},
             {"path", known && !it->second.path.empty()
                          ? lora_file(it->second.path)
                          : std::string()},
             {"steps", steps},
             {"config", known ? with_version_config(config,
                                                    it->second.config)
                              : config.is_object() ? config
                                                   : Json::object()}});
      };
      if (block.is_object()) {
        const Json st = jget(block, "steps", Json());
        offer(jget<std::string>(block, "lora", ""),
              st.is_object()
                  ? jget(st, std::string(preference).c_str(),
                         jget(st, "balanced", steps_on))
                  : steps_on,
              jget(block, "config", Json::object()));
      }
      for (const char* p : {"speed", "balanced", "quality"}) {
        const Json cands = jget(preset_table(vp, p), "turbo", Json());
        for (const auto& c : cands.is_array() ? cands : Json::array()) {
          offer(jget<std::string>(c, "lora", ""), jget(c, "steps", steps_on),
                jget(c, "config", Json::object()));
        }
      }
      std::stable_sort(fast.begin(), fast.end(),
                       [](const Json& a, const Json& b) {
                         return jget(a, "steps", 0) < jget(b, "steps", 0);
                       });
    }
    // The steps with the preset's few-step LoRA on, and with it off: its
    // counts are what it was distilled for, not a scaling of the model's.
    // An adapter distilled at its own shift (lightx2v's 768p ones: video
    // 6.0) brings it, and gives it back when turned off.
    // A model run under an adapter (catalog `adapter`: P-H3-Image's on
    // FL2VA) has it in the first slot, always: one fewer for Custom.
    o.extra = {{"slots", kLoraSlots - (jget<std::string>(vp, "adapter", "")
                                           .empty() ? 0 : 1)},
               {"shift_on", turbo_on ? pick.config
                                     : jget(block, "config",
                                            Json::object())},
               {"shift_off",
                {{"video_shift", static_cast<int>(std::lround(
                      jget(cfg, "video_shift", 12.0)))},
                 {"audio_shift", static_cast<int>(std::lround(
                      jget(cfg, "audio_shift", 3.0)))}}},
               {"turbo", listed},
               {"turbo_id", turbo_on ? pick.id
                                     : jget<std::string>(block, "lora",
                                                         "")},
               {"turbo_scale", scale},
               {"names", std::move(names)},
               {"steps_on", steps_on},
               {"steps_off", steps_off},
               {"fast", std::move(fast)},
               {"turbo_second", jget(jget(vp, "two_pass", Json::object()),
                                     "turbo_second", 1.0)}};
    out.push_back(std::move(o));
  }
  // Community checkpoints for the DiT and the VAE, in place of the
  // model's own: the one on in each list.
  // Speech has neither: its codec is its own.
  const bool speech = jget(vp, "speech", Json()).is_object();
  for (const char* part : {"dits", "vaes"}) {
    if (speech || upscale || !own_weights ||
        (sound && std::string_view(part) == "dits")) {
      continue;
    }
    Offer o{part, Kind::List};
    o.preset = Json::array();
    out.push_back(std::move(o));
  }
  // DIALS (MiniMax H3: vpipe's `dials` on its config stage): steering
  // files, each at a constant strength or -- a clip -- on a schedule over
  // the clip's time; a picture model (one frame) takes constants alone.
  if (jget<std::string>(vp, "config_stage", "") ==
      "minimax-h3-model-config") {
    Offer o{"dials", Kind::List, -3.0, 3.0, 0.05};
    o.preset = Json::array();
    o.extra = {{"curves",
                jget<std::string>(vp, "shape", "") != "h3-image"}};
    out.push_back(std::move(o));
  }
  if (cfg.contains("video_shift") || cfg.contains("audio_shift")) {
    // Whole numbers: the released schedules' 12 and 3 are, and nothing
    // between them is a setting anyone has validated.
    Offer v{"video_shift", Kind::Int, 1, 30, 1};
    v.preset = static_cast<int>(std::lround(
        turbo_on ? jget(pick.config, "video_shift",
                        jget(cfg, "video_shift", 12.0))
                 : jget(cfg, "video_shift", 12.0)));
    out.push_back(std::move(v));
    Offer a{"audio_shift", Kind::Int, 1, 30, 1};
    a.preset = static_cast<int>(std::lround(jget(cfg, "audio_shift", 3.0)));
    out.push_back(std::move(a));
  } else if (!sound && !upscale) {
    // An image family's scheduler shift. One that schedules itself
    // (no `scheduler` stage: FLUX.2) has none to change -- unless its
    // config stage takes it (`config_shift`, its default: MOSS-Image).
    const Json sched = jget(vp, "scheduler", Json());
    const bool in_config = vp.contains("config_shift");
    Offer s{"shift", Kind::Real, 0.05, 20.0, 0.05};
    s.available = sched.is_object() || in_config;
    s.why = s.available ? "" : "own-schedule";
    // vpipe's scheduler-select default, for one that names none.
    s.preset = in_config ? jget(vp, "config_shift", 5.0)
                         : jget(sched, "shift", 1.15);
    out.push_back(std::move(s));
  }
  // The schedule AS RUN -- ComfyUI's SIGMAS: the noise level at each step,
  // falling to 0 -- in place of the grid the steps and the shift make,
  // where vpipe takes one (catalog `engine.vpipe.sigmas`): "scheduler", a
  // picture's on scheduler-select (Krea 2, FLUX.2 klein, Qwen-Image 2.1,
  // Z-Image), its shift then unused; "config", MiniMax H3's on its model
  // config -- the video's and, apart, the audio's, each in place of its
  // shift's grid (the audio given none follows the video's through the
  // two shifts). Its count less one is the step count. "" for none.
  if (const auto where = jget<std::string>(vp, "sigmas", "");
      !sound && !upscale && (where == "scheduler" || where == "config")) {
    const bool h3 = where == "config";
    for (const char* key : h3 ? std::vector<const char*>{"video_sigmas",
                                                         "audio_sigmas"}
                              : std::vector<const char*>{"sigmas"}) {
      Offer o{key, Kind::Sigmas, 0.0, 1.0, 0.0};
      o.preset = "";
      out.push_back(std::move(o));
    }
  }
  // The SAMPLER -- the integrator that turns each step's prediction into
  // the next latent -- where vpipe's generating stage runs more than one
  // for the family (catalog `engine.vpipe.samplers`, the methods
  // `diffusion-sampler-select` names): Auto first, the model's own
  // (Euler; Pika H3 Flex's re-noising contract), no stage in the graph.
  // MiniMax H3 steps by its own scheduler -- Euler, re-noising (`dmd`),
  // res_multistep -- and a flow-map adapter there (HyperFlow, HyperFlow
  // H3 Flash) jumps by its map, Euler alone; pi-H3's contract and
  // TaoMate's method run their own steps: what they would ignore is
  // withheld.
  if (const Json listed = jget(vp, "samplers", Json::array());
      !sound && !upscale && listed.is_array() && !listed.empty()) {
    Offer o{"sampler", Kind::Choice};
    o.choices = Json::array({"auto"});
    for (const auto& c : listed) {
      if (c.is_string() && snake(c.get<std::string>()) && c != "auto") {
        o.choices.push_back(c);
      }
    }
    o.preset = "auto";
    if (jget<std::string>(vp, "config_stage", "") ==
        "minimax-h3-model-config") {
      Json all = o.choices;
      all.erase(all.begin());
      Json jumps = Json::array();
      for (const auto& c : all) {
        if (c != "euler") { jumps.push_back(c); }
      }
      o.withheld = {{"hyperflow", jumps}, {"hyperflow_flash", jumps},
                    {"pi_h3", all}, {"ultraframe", all},
                    {"taomate", all}};
    }
    out.push_back(std::move(o));
  }
  // A refiner's FAST DECODER (Open-H3-Regenerate-2K's StreamRender-H3
  // decoder, DESIGN §4q; lossy): offered once its download is here.
  if (upscale && jget(vp, "regenerate", Json()).is_object()) {
    Offer f{"fast_decoder", Kind::Bool};
    f.available = ctx.fast_decoder_installed;
    f.why = f.available ? "" : "not-installed";
    f.preset = false;
    out.push_back(std::move(f));
  }
  declared_offers(vp, ctx, preference, out);
  // The preset's table, by key, over the defaults above: an option this
  // Mac or install cannot have stays off.
  for (auto& o : out) {
    // (TaoMate's preset is decided above, against the memory it needs.)
    if (o.kind == Kind::List || o.key == "steps" || o.key == "taomate" ||
        o.key == "taomate_lora" || !table.contains(o.key)) {
      continue;
    }
    // Unavailable, a switch stays off and a choice at its default.
    if (Json v = coerce(o, table[o.key]); !v.is_null()) {
      if (o.available || o.kind == Kind::Int || o.kind == Kind::Real) {
        o.preset = std::move(v);
      } else if (o.kind == Kind::Bool) {
        o.preset = false;
      }
    }
  }
  // Past its trained size the model's clip is REGENERATED by its refiner
  // (DESIGN §4q): the refine's own options, where it runs here, beside
  // the model's under kRegeneratePrefix -- each preset at what the refine
  // runs out of Custom (the refiner's values), what refers to another
  // (needs, excludes, fixes) referring to it so.
  if (ctx.refiner && ctx.refiner != &m) {
    TuningContext rc = ctx;
    rc.refiner = nullptr;
    rc.loras.clear();
    rc.continuation = false;
    const std::string pre(kRegeneratePrefix);
    // An upscaler's values are Med's, as Settings › Upscaling settles
    // them -- and over them the PREFERENCE's own refine (the refiner's
    // `regenerate.presets.<preference>`, a model's own first: Fast's,
    // Med's, Fine's Sol, Sage and int8), what it does not name staying
    // Settings' (the Fast Decoder, the Neural Engine's share).
    const auto refine_table = [&](const Json& v) {
      return jget(jget(jget(v, "regenerate", Json::object()), "presets",
                       Json::object()),
                  std::string(preference).c_str(), Json());
    };
    Json rtable = refine_table(vp);
    if (!rtable.is_object()) {
      rtable = refine_table(vpipe_block(*ctx.refiner));
    }
    for (Offer o : offers(*ctx.refiner, rc, "balanced", false,
                          Json::object())) {
      // Only what the refiner takes (its catalog `accel`, its own).
      if (o.kind == Kind::List || o.key == "steps" ||
          (!o.available && o.why == "not-for-model")) {
        continue;
      }
      if (o.available && ctx.refiner_values.is_object() &&
          ctx.refiner_values.contains(o.key)) {
        if (Json v = coerce(o, ctx.refiner_values[o.key]); !v.is_null()) {
          o.preset = std::move(v);
        }
      }
      // (Unavailable, a switch stays off and a choice at its default, as
      // a model's table is laid.)
      if (rtable.is_object() && rtable.contains(o.key)) {
        if (Json v = coerce(o, rtable[o.key]); !v.is_null()) {
          if (o.available || o.kind == Kind::Int || o.kind == Kind::Real) {
            o.preset = std::move(v);
          } else if (o.kind == Kind::Bool) {
            o.preset = false;
          }
        }
      }
      o.key = pre + o.key;
      if (!o.needs.empty()) {
        o.needs = pre + o.needs;
      }
      Json excludes = Json::array();
      for (const auto& x : o.excludes) {
        excludes.push_back(pre + x.get<std::string>());
      }
      o.excludes = std::move(excludes);
      Json fixes = Json::object();
      for (auto it = o.fixes.begin(); it != o.fixes.end(); ++it) {
        fixes[pre + it.key()] = it.value();
      }
      o.fixes = std::move(fixes);
      Json withheld = Json::object();
      for (auto it = o.withheld.begin(); it != o.withheld.end(); ++it) {
        withheld[pre + it.key()] = it.value();
      }
      o.withheld = std::move(withheld);
      if (!o.follows.empty()) {
        o.follows = pre + o.follows;
      }
      out.push_back(std::move(o));
    }
  }
  // The LIVE PREVIEW (its TAE's frames each step; a clip past 768P, its
  // draft decoded for the stage too), last: on unless switched off --
  // the request's `preview` false, as valtzctl's --no-preview. A model
  // with a TAE (`preview_with`), or a clip model regenerated past its size
  // (its draft shown). No preset turns it off.
  if (((m.role == "video" || m.role == "image") &&
       !m.preview_with.empty()) ||
      (m.role == "video" && jget(vp, "regenerate", Json()).is_object())) {
    Offer p{"preview", Kind::Bool};
    p.preset = true;
    out.push_back(std::move(p));
  }
  return out;
}

// A schedule's text as `o` takes it: comma-separated numbers, each held
// to its range -- an Int's rounded -- written back the shortest way
// ("1,1.5,1.75", "2,1,1") -- vpipe reads it so; one entry is that number.
// Null when any entry is not a number.
Json
schedule_of(const Offer& o, const std::string& text)
{
  std::vector<double> steps;
  std::size_t at = 0;
  while (at <= text.size()) {
    std::size_t end = text.find(',', at);
    if (end == std::string::npos) {
      end = text.size();
    }
    std::string tok = text.substr(at, end - at);
    const auto first = tok.find_first_not_of(" \t");
    const auto last = tok.find_last_not_of(" \t");
    tok = first == std::string::npos ? std::string()
                                     : tok.substr(first, last - first + 1);
    char* rest = nullptr;
    const double d = std::strtod(tok.c_str(), &rest);
    if (tok.empty() || !rest || *rest != '\0' || !std::isfinite(d)) {
      return Json();
    }
    steps.push_back(std::clamp(o.kind == Kind::Int ? std::round(d) : d,
                               o.min, o.max));
    at = end + 1;
  }
  if (steps.empty()) {
    return Json();
  }
  if (steps.size() == 1) {
    if (o.kind == Kind::Int) {
      return static_cast<int>(steps.front());
    }
    return steps.front();
  }
  std::string out;
  for (const double d : steps) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%g", d);
    out += (out.empty() ? "" : ",") + std::string(buf);
  }
  return out;
}

// `v` as `o` takes it, held to its range; null when it is not one.
// A schedule AS RUN as the panel or a recipe gives it -- a string of
// numbers between commas, spaces or [ ] (ComfyUI's SIGMAS pasted), or an
// array -- written back "1,0.9,0.5,0"; "" (none) for an empty one. Null
// when it is not a schedule: not numbers, not strictly falling, no step,
// not starting at exactly 1 or not ending at exactly 0. As vpipe reads
// one (sigmas-as-run/1): a list that stops above 0 is a partial denoise
// in ComfyUI, and one that starts below 1 needs a latent to start from;
// every picture and clip here starts from noise, so neither is
// completed -- both refused.
// `from_one`: a schedule of the whole denoise, from pure noise; a second
// pass's starts where it re-noises the clip to.
Json
sigmas_of(const Json& v, bool from_one = true)
{
  std::vector<double> s;
  if (v.is_string()) {
    std::string t = v.get<std::string>();
    for (char& c : t) {
      if (c == '[' || c == ']' || c == ',' || c == ';' || c == '\t' ||
          c == '\n') {
        c = ' ';
      }
    }
    std::size_t at = 0;
    while (at < t.size()) {
      while (at < t.size() && t[at] == ' ') { ++at; }
      if (at >= t.size()) { break; }
      std::size_t end = t.find(' ', at);
      if (end == std::string::npos) { end = t.size(); }
      const std::string tok = t.substr(at, end - at);
      char* rest = nullptr;
      const double d = std::strtod(tok.c_str(), &rest);
      if (!rest || *rest != '\0' || !std::isfinite(d)) {
        return Json();
      }
      s.push_back(d);
      at = end;
    }
  } else if (v.is_array()) {
    for (const auto& e : v) {
      if (!e.is_number()) {
        return Json();
      }
      s.push_back(e.get<double>());
    }
  } else {
    return Json();
  }
  if (s.empty()) {
    return "";
  }
  if (s.size() < 2 || s.back() != 0.0 || s.front() > 1.0 ||
      (from_one && s.front() != 1.0)) {
    return Json();
  }
  for (std::size_t i = 1; i < s.size(); ++i) {
    if (!(s[i] < s[i - 1]) || s[i] < 0.0) {
      return Json();
    }
  }
  std::string out;
  for (const double d : s) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.6g", d);
    out += (out.empty() ? "" : ",") + std::string(buf);
  }
  return out;
}

// The schedules as run, in the order the step count is read off them.
constexpr const char* kSigmaKeys[] = {"video_sigmas", "audio_sigmas",
                                      "sigmas"};

// How many steps a settled schedule as run makes: its sigmas less one;
// 0 for none.
int
sigma_steps(const Json& v)
{
  if (!v.is_string() || v.get<std::string>().empty()) {
    return 0;
  }
  const auto& s = v.get_ref<const std::string&>();
  return static_cast<int>(std::count(s.begin(), s.end(), ','));
}

Json
coerce(const Offer& o, const Json& v)
{
  switch (o.kind) {
  case Kind::Bool:
    return v.is_boolean() ? v : Json();
  case Kind::Int: {
    if (v.is_string() && o.schedule) {
      return schedule_of(o, v.get<std::string>());
    }
    if (!v.is_number()) {
      return Json();
    }
    const double d = std::round(v.get<double>());
    return static_cast<int>(std::clamp(d, o.min, o.max));
  }
  case Kind::Real: {
    if (v.is_string() && o.schedule) {
      return schedule_of(o, v.get<std::string>());
    }
    if (!v.is_number()) {
      return Json();
    }
    const double d = v.get<double>();
    if (!std::isfinite(d)) {
      return Json();
    }
    return std::clamp(d, o.min, o.max);
  }
  case Kind::List:
    return Json();  // settled apart (loras_of)
  case Kind::Choice:
    for (const auto& c : o.choices) {
      if (v == c) {
        return v;
      }
      // A number for a choice that reads as one ("2" of pi-H3's steps):
      // valtzctl's --tune reads `pi_h3_steps=2` as the number. Unmatched,
      // it settled to the preset while the steps it fixes took the 2 --
      // a 4-step adapter run as 2 steps asked (vpipe then ran its 4).
      if (v.is_number_integer() && c.is_string() &&
          c.get<std::string>() == std::to_string(v.get<long long>())) {
        return c;
      }
    }
    return Json();
  case Kind::Sigmas:
    return sigmas_of(v, o.key != "two_pass_sigmas");
  }
  return Json();
}

// The LoRA list settled:
//  * an older "turbo" (true / false / the catalog's id / a file) turns the
//    catalog's Turbo LoRA on or off, or puts that file first, on, in its
//    place (a file that is not there is listed, missing);
//  * HyperFlow takes a slot and turns the catalog's Turbo LoRA off (two
//    distillations of one model stack, uselessly);
//  * the first ones on, in list order, take the slots left; the rest are
//    off;
//  * the catalog's Turbo LoRA (or a file in its place) turned the other
//    way with no step count said: the preset's count for it, or for none.
void
settle_loras(const Offer& o, Json& values, const Json& overrides)
{
  Json& ls = values["loras"];
  const auto turbo = jget<std::string>(o.extra, "turbo", "");
  const auto turbo_id = jget<std::string>(o.extra, "turbo_id", "");
  auto find = [&](const std::string& path) -> Json* {
    for (auto& l : ls) {
      if (l["path"] == path) {
        return &l;
      }
    }
    return nullptr;
  };
  // A file named as the few-step one keeps the few-step counts.
  bool fast = false;
  if (overrides.is_object() && overrides.contains("turbo")) {
    const Json t = overrides["turbo"];
    const bool file = t.is_string() &&
                      t.get<std::string>().find('/') != std::string::npos;
    const std::string key = file ? lora_file(t.get<std::string>()) : "";
    if (file) {
      std::error_code ec;
      fast = std::filesystem::exists(key, ec);
      Json* l = find(key);
      if (!l) {
        // (Json::object: insert() would take a braced list as elements.)
        ls.insert(ls.begin(), Json::object({{"path", key}, {"scale", 1.0},
                                            {"on", fast},
                                            {"missing", !fast}}));
      } else if (fast) {
        (*l)["on"] = true;
      }
    }
    // In place of the catalog's: a file that is there, false, or none.
    const bool want = file ? !fast
                      : t.is_boolean()
                          ? t.get<bool>()
                          : t.is_string() && !t.get<std::string>().empty() &&
                                t.get<std::string>() == turbo_id;
    if (!turbo.empty() && turbo != key) {
      if (Json* l = find(turbo)) {
        (*l)["on"] = want;
      } else if (want) {
        ls.insert(ls.begin(),
                  Json::object({{"path", turbo},
                                {"scale", jget(o.extra, "turbo_scale", 1.0)},
                                {"on", true}, {"missing", false}}));
      }
    }
  }
  int slots = jget(o.extra, "slots", kLoraSlots);
  // HyperFlow's adapter, Pika H3 Flex's or TaoMate's takes the first
  // slot -- and the Turbo LoRA's place.
  const bool adapter = jget(values, "hyperflow", false) ||
                       jget(values, "pika_flex", false) ||
                       jget(values, "anyflow2", false) ||
                       jget(values, "pi_h3", false) ||
                       jget(values, "ultraframe", false) ||
                       jget(values, "taomate", false);
  if (adapter) {
    --slots;
    if (Json* l = find(turbo)) {
      (*l)["on"] = false;
    }
  }
  // HyperFlow H3 Flash is a DiT distilled to its own steps: a Turbo
  // LoRA trained on the released one has no place on it.
  if (jget(values, "hyperflow_flash", false)) {
    if (Json* l = find(turbo)) {
      (*l)["on"] = false;
    }
  }
  int used = 0;
  for (auto& l : ls) {
    if (l["on"].get<bool>()) {
      l["on"] = used < slots;
      used += l["on"].get<bool>() ? 1 : 0;
    }
  }
  // A few-step LoRA in BOTH of two passes runs at a share of its strength
  // in the second: at all of it, a second pass that holds a keyframe or
  // a pin comes out under a grid of patches (its noise levels are none
  // the adapter was distilled at). One put in the second alone runs as
  // its strength says.
  const double share = jget(o.extra, "turbo_second", 1.0);
  if (own_two_pass(values) && share != 1.0) {
    const Json quick = jget(o.extra, "fast", Json::array());
    for (auto& l : ls) {
      if (l.contains("pass")) {
        continue;
      }
      for (const auto& f : quick) {
        if (jget<std::string>(f, "path", "") ==
            jget<std::string>(l, "path", "")) {
          l["second_scale"] = l["scale"].get<double>() * share;
          break;
        }
      }
    }
  }
  // (The steps are the first pass's: one that runs in the second alone
  // is off for them.)
  const Json* t = find(turbo);
  const bool second = t && own_two_pass(values) &&
                      jget(*t, "pass", 0) == 2;
  const bool on = (fast || (t && (*t)["on"].get<bool>())) && !second;
  // Whether the preset itself runs it: what "the other way" is from.
  bool preset_on = false;
  for (const auto& l : o.preset) {
    preset_on = preset_on || (l["path"] == turbo && l["on"].get<bool>());
  }
  if (!turbo.empty() && !adapter && on != preset_on &&
      !(overrides.is_object() && overrides.contains("steps"))) {
    values["steps"] = jget(o.extra, on ? "steps_on" : "steps_off",
                           jget(values, "steps", 8));
  }
  // Its own shifts follow it the same way, unless said: on, the ones it
  // was distilled at; off, the model's.
  const Json shifts = jget(o.extra, "shift_on", Json::object());
  if (!turbo.empty() && on != preset_on && shifts.is_object()) {
    for (auto it = shifts.begin(); it != shifts.end(); ++it) {
      if (!values.contains(it.key()) ||
          (overrides.is_object() && overrides.contains(it.key()))) {
        continue;
      }
      if (on) {
        values[it.key()] = static_cast<int>(
            std::lround(it.value().get<double>()));
      } else if (const Json m = jget(o.extra, "shift_off", Json::object());
                 m.contains(it.key())) {
        values[it.key()] = m[it.key()];
      }
    }
  }
}

// The value `o` is SET to by the choice it follows (Offer::follows), or
// null when that choice is not in force -- not offered, not to be had
// here, what it needs off, or a value it does not map -- or `o`'s own
// needs are off.
const Json*
followed(const Offer& o, const std::vector<Offer>& offered,
         const Json& values)
{
  if (o.follows.empty() || !o.available ||
      (!o.needs.empty() && !jget(values, o.needs.c_str(), false))) {
    return nullptr;
  }
  const auto c = std::ranges::find(offered, o.follows, &Offer::key);
  if (c == offered.end() || !c->available ||
      (!c->needs.empty() && !jget(values, c->needs.c_str(), false))) {
    return nullptr;
  }
  const Json v = jget(values, o.follows.c_str(), Json());
  if (!v.is_string() || !o.follow.contains(v.get<std::string>())) {
    return nullptr;
  }
  return &o.follow[v.get<std::string>()];
}

Json
settle(const std::vector<Offer>& offered, const Json& overrides)
{
  Json values = Json::object();
  for (const auto& o : offered) {
    values[o.key] = o.preset;
    if (o.kind == Kind::List) {
      if (o.key == "loras") {
        values[o.key] = overrides.is_object() && overrides.contains("loras")
                            ? loras_of(overrides["loras"])
                            : o.preset;
      } else if (o.key == "dials") {
        values[o.key] = dials_of(overrides,
                                 jget(o.extra, "curves", false));
      } else {
        values[o.key] = checkpoints_of(overrides, o.key.c_str());
      }
      continue;
    }
    if (o.available && !o.deaf && overrides.is_object() &&
        overrides.contains(o.key)) {
      if (Json v = coerce(o, overrides[o.key]); !v.is_null()) {
        values[o.key] = std::move(v);
      }
    }
  }
  for (const auto& o : offered) {
    if (o.key == "loras") {
      settle_loras(o, values, overrides);
    }
  }
  // A switch that refines another is off while that one is (ANE QKV
  // needs the ANE FFN's module).
  for (const auto& o : offered) {
    if (o.kind == Kind::Bool && !o.needs.empty() &&
        !jget(values, o.needs.c_str(), false)) {
      values[o.key] = false;
    }
  }
  // The rules: an option on turns off what it excludes and fixes what it
  // decides (HyperFlow brings its grid; VDN's branch replaces Sol-Attn on
  // its blocks).
  for (const auto& o : offered) {
    if (o.kind != Kind::Bool || !jget(values, o.key.c_str(), false)) {
      continue;
    }
    // (An excluded choice goes back to its first value: the tier to
    // accurate.)
    for (const auto& x : o.excludes) {
      const auto& key = x.get_ref<const std::string&>();
      const auto it = std::ranges::find(offered, key, &Offer::key);
      values[key] = it != offered.end() && it->kind == Kind::Choice &&
                            !it->choices.empty()
                        ? it->choices.front()
                        : Json(false);
    }
    for (auto it = o.fixes.begin(); it != o.fixes.end(); ++it) {
      values[it.key()] = it.value();
    }
  }
  // A choice's value a switch on withholds goes back to its first (the
  // GPU's Fast int8 beside the Neural Engine: Accurate).
  for (const auto& o : offered) {
    for (auto it = o.withheld.begin(); it != o.withheld.end(); ++it) {
      if (!o.choices.empty() && jget(values, it.key().c_str(), false) &&
          std::ranges::find(it.value(), values[o.key]) !=
              it.value().end()) {
        // The first one not withheld too.
        const auto free = std::ranges::find_if(
            o.choices, [&](const Json& c) {
              return std::ranges::none_of(
                  o.withheld.items(), [&](const auto& w) {
                    return jget(values, w.key().c_str(), false) &&
                           std::ranges::find(w.value(), c) !=
                               w.value().end();
                  });
            });
        values[o.key] = free != o.choices.end() ? *free
                                                : o.choices.front();
      }
    }
  }
  // Then what follows a choice in force takes its value: the ANE's int8
  // the GPU's per-token tier. In order, so a follower's needs may be one
  // set just before it (the ANE's tier needs its int8).
  for (const auto& o : offered) {
    if (const Json* v = followed(o, offered, values)) {
      values[o.key] = *v;
    }
  }
  // A schedule AS RUN: TaoMate's method runs its own grid (vpipe reads no
  // sigmas beside it), so it takes none; else its count sets the steps --
  // the video's, else the audio's, else a picture's -- over any switch
  // that fixed them (vpipe's sigmas win over a flow map's grid too).
  if (jget(values, "taomate", false) && !jget(values, "taomate_lora", false)) {
    for (const char* k : {"video_sigmas", "audio_sigmas"}) {
      if (values.contains(k)) {
        values[k] = "";
      }
    }
  }
  if (const int n = sigma_steps(jget(values, "two_pass_sigmas", Json()));
      n > 0) {
    values["two_pass_steps"] = n;
    values["two_pass_noise"] =
        std::atof(values["two_pass_sigmas"].get_ref<const std::string&>()
                      .c_str());
  }
  for (const char* k : kSigmaKeys) {
    if (const int n = sigma_steps(jget(values, k, Json()));
        n > 0 && values.contains("steps")) {
      values["steps"] = n;
      break;
    }
  }
  return values;
}

// Each option set by another as `values` stand, by the one setting it
// (the panel shows it so, not to be changed there).
Json
set_by(const std::vector<Offer>& offered, const Json& values)
{
  Json out = Json::object();
  for (const auto& o : offered) {
    if (followed(o, offered, values) != nullptr) {
      out[o.key] = o.follows;
    }
  }
  // A schedule as run sets its shift's place -- the shift unused -- and
  // the step count.
  for (const auto& [sig, shift] :
       {std::pair{"sigmas", "shift"}, std::pair{"video_sigmas", "video_shift"},
        std::pair{"audio_sigmas", "audio_shift"}}) {
    if (sigma_steps(jget(values, sig, Json())) > 0 && values.contains(shift)) {
      out[shift] = sig;
    }
  }
  for (const char* k : kSigmaKeys) {
    if (sigma_steps(jget(values, k, Json())) > 0 && values.contains("steps")) {
      out["steps"] = k;
      break;
    }
  }
  // A second pass under a method with a step grid of its own runs that
  // grid's last steps: where it starts is the grid's.
  for (const auto& o : offered) {
    if (o.key == "two_pass_noise" && jget(values, "two_pass", false)) {
      for (const auto& k : jget(o.extra, "grids", Json::array())) {
        if (jget(values, k.get_ref<const std::string&>().c_str(), false)) {
          out["two_pass_noise"] = k;
        }
      }
    }
  }
  // A second pass's own: its steps and where it starts.
  if (sigma_steps(jget(values, "two_pass_sigmas", Json())) > 0) {
    out["two_pass_steps"] = "two_pass_sigmas";
    out["two_pass_noise"] = "two_pass_sigmas";
  }
  return out;
}

}

int
preset_steps(const ModelEntry& m, std::string_view preference, bool edit,
             bool turbo)
{
  const Json vp = vpipe_block(m);
  const std::string p(preference);
  // A checkpoint whose schedule is its own (`steps_fixed`) runs its own
  // count whatever is preferred: Favor moves its arithmetic, not steps.
  if (jget(vp, "steps_fixed", false)) {
    const Json d = jget(vp, "defaults", Json::object());
    return jget(edit ? jget(jget(vp, "edit", Json::object()), "defaults", d)
                     : d,
                "steps", 8);
  }
  // The preset's own count, without its adapter.
  if (!turbo) {
    if (const int n = jget(preset_table(vp, preference), "steps", 0);
        n > 0) {
      return n;
    }
  }
  // A per-preference table says it outright: a few-step adapter's counts
  // are what it was distilled for, not a scaling of the model's.
  Json table = jget(vp, "steps", Json());
  if (turbo) {
    table = jget(jget(vp, "turbo", Json::object()), "steps", table);
  }
  if (table.is_object()) {
    if (const int n = jget(table, p.c_str(), jget(table, "balanced", 0));
        n > 0) {
      return n;
    }
  }
  // An edit's defaults (catalog `edit.defaults`) fall back to the
  // model's own.
  Json defaults = jget(vp, "defaults", Json::object());
  if (edit) {
    defaults = jget(jget(vp, "edit", Json::object()), "defaults", defaults);
  }
  const int base = jget(defaults, "steps", 8);
  if (p == "speed") {
    return std::max(2, (base + 1) / 2);
  }
  if (p == "quality") {
    return (base * 3 + 1) / 2;
  }
  return base;
}

std::vector<std::string>
left_out(const Json& values)
{
  std::vector<std::string> out;
  for (const char* list : {"loras", "dits", "vaes", "dials"}) {
    for (const auto& e : jget(values, list, Json::array())) {
      if (jget(e, "wanted", false)) {
        out.push_back(jget<std::string>(e, "path", ""));
      }
    }
  }
  return out;
}

bool
own_two_pass(const Json& values)
{
  return jget(values, "two_pass", false) &&
         jget<std::string>(values, "two_pass_by", "own") == "own";
}

std::pair<int, int>
draft_size(const Json& values, int width, int height, int align,
           double scale)
{
  align = std::max(1, align);
  const auto grid = [&](double v) {
    return std::max(align,
                    static_cast<int>(std::lround(v / align)) * align);
  };
  const bool by_edge =
      jget<std::string>(values, "two_pass_size_by", "ratio") == "edge";
  if (!by_edge) {
    const double s =
        std::clamp(jget(values, "two_pass_scale", scale), 0.25, 1.0);
    return {grid(width * s), grid(height * s)};
  }
  const int edge = jget(values, "two_pass_edge", 768);
  if (edge >= std::min(width, height)) {
    return {width, height};
  }
  return width >= height
             ? std::pair{grid(static_cast<double>(edge) * width / height),
                         grid(edge)}
             : std::pair{grid(edge),
                         grid(static_cast<double>(edge) * height / width)};
}

std::string
pi_h3_key(const Json& values)
{
  const Json st = jget(values, "pi_h3_steps", Json("4"));
  const std::string steps =
      st.is_string() ? st.get<std::string>()
      : st.is_number() ? std::to_string(st.get<int>()) : "4";
  return (steps == "2" ? "2" : "4") +
         std::string(jget(values, "pi_h3_vae", false) ? "" : "-dwd");
}

Json
missing_loras(const ModelEntry& m, const TuningContext& ctx,
              std::string_view preference, const Json& overrides)
{
  // TaoMate in the Turbo LoRA's place needs none -- the preset's choice,
  // unless Custom says otherwise; nor does Pika H3 Flex or AnyFlow 2.0,
  // Custom's alone.
  const Json vp = vpipe_block(m);
  bool taomate = taomate_preset(vp, ctx, preference);
  if (overrides.is_object() && overrides.contains("taomate") &&
      overrides["taomate"].is_boolean() &&
      jget(vp, "taomate", Json()).is_object() && ctx.taomate_installed) {
    taomate = overrides["taomate"].get<bool>();
  }
  const bool pika = overrides.is_object() &&
                    jget(overrides, "pika_flex", false) &&
                    jget(vp, "pika_flex", Json()).is_object() &&
                    ctx.pika_installed;
  const bool anyflow2 = overrides.is_object() &&
                        jget(overrides, "anyflow2", false) &&
                        jget(vp, "anyflow2", Json()).is_object() &&
                        ctx.anyflow2_installed;
  // pi-H3: the chosen adapter itself, where it is not here (its pruned
  // DiT is what makes it offered).
  if (overrides.is_object() && jget(overrides, "pi_h3", false) &&
      ctx.pi_dit_installed) {
    const Json pi = jget(vp, "pi_h3", Json::object());
    const std::string key = pi_h3_key(overrides);
    if (!ctx.pi_adapters.contains(key)) {
      const auto v = ctx.pi_adapter_ids.find(key);
      const auto id = v != ctx.pi_adapter_ids.end()
          ? v->second
          : jget<std::string>(jget(pi, "adapters", Json::object()),
                              key.c_str(), "");
      return id.empty() ? Json::array() : Json::array({id});
    }
    return Json::array();
  }
  // DWD UltraFrame: offered only with its adapter here.
  if (overrides.is_object() && jget(overrides, "ultraframe", false) &&
      ctx.ultraframe_installed) {
    return Json::array();
  }
  // HyperFlow H3 Flash: a DiT of its own, no LoRA over it.
  const bool flash = overrides.is_object() &&
                     jget(overrides, "hyperflow_flash", false) &&
                     ctx.flash_installed;
  // HyperFlow's adapter, Custom's: in the Turbo LoRA's slot, which it
  // turns off (settle_loras) -- nothing of the preset's to download.
  const bool hyperflow = overrides.is_object() &&
                         jget(overrides, "hyperflow", false) &&
                         jget(vp, "hyperflow", Json()).is_object() &&
                         ctx.hyperflow_installed;
  if (taomate || pika || anyflow2 || flash || hyperflow) {
    return Json::array();
  }
  return pick_turbo(m, ctx, preference).missing;
}

Json
resolve_tuning(const ModelEntry& m, const TuningContext& ctx,
               std::string_view preference, bool edit,
               const Json& overrides)
{
  return settle(offers(m, ctx, preference, edit, overrides), overrides);
}

Json
tuning_options(const ModelEntry& m, const TuningContext& ctx,
               std::string_view preference, bool edit,
               const Json& overrides)
{
  const auto offered = offers(m, ctx, preference, edit, overrides);
  Json values = settle(offered, overrides);
  Json opts = Json::array();
  for (const auto& o : offered) {
    Json j = {{"key", o.key}, {"type", kind_name(o.kind)},
              {"available", o.available}, {"why", o.why}};
    if (o.kind == Kind::Int || o.kind == Kind::Real || o.kind == Kind::List) {
      j["min"] = o.min;
      j["max"] = o.max;
      j["step"] = o.step;
    }
    if (o.kind == Kind::Choice) {
      j["choices"] = o.choices;
    }
    if (o.schedule) {
      j["schedule"] = true;
    }
    if (!o.excludes.empty()) {
      j["excludes"] = o.excludes;
    }
    if (!o.fixes.empty()) {
      j["fixes"] = o.fixes;
    }
    if (!o.needs.empty()) {
      j["needs"] = o.needs;
    }
    if (!o.withheld.empty()) {
      j["withheld"] = o.withheld;
    }
    if (!o.follows.empty()) {
      j["follows"] = o.follows;
    }
    for (auto it = o.extra.begin(); it != o.extra.end(); ++it) {
      j[it.key()] = it.value();
    }
    if (o.declared) {
      j["declared"] = true;
      j["label"] = o.label;
      j["note"] = o.note;
      j["help"] = o.help;
      j["group"] = o.group;
    }
    opts.push_back(std::move(j));
  }
  const TurboPick pick = pick_turbo(m, ctx, preference);
  Json turbo;
  if (!pick.path.empty()) {
    turbo = {{"id", pick.id}, {"name", pick.name},
             {"steps", jget(values, "steps", 0)}};
  }
  // TaoMate or Pika H3 Flex in the Turbo LoRA's place needs none. (Read
  // before `values` is moved into the result.)
  Json missing = missing_loras(m, ctx, preference, overrides);
  Json by = set_by(offered, values);
  return {{"family", m.family}, {"preference", std::string(preference)},
          {"values", std::move(values)}, {"options", std::move(opts)},
          {"turbo", std::move(turbo)}, {"missing", std::move(missing)},
          {"set_by", std::move(by)}};
}


namespace {

// A .safetensors file's header: its tensor names and its metadata.
bool
read_header(const std::filesystem::path& file, Json& out)
{
  std::ifstream in(file, std::ios::binary);
  std::uint64_t n = 0;
  if (!in.read(reinterpret_cast<char*>(&n), 8) || n == 0 ||
      n > (64u << 20)) {
    return false;
  }
  std::string text(n, '\0');
  if (!in.read(text.data(), static_cast<std::streamsize>(n))) {
    return false;
  }
  out = Json::parse(text, nullptr, false);
  return out.is_object();
}

std::string
kind_of_file(const std::filesystem::path& file)
{
  // A RefMod (media/refmod.h) is reference latents, not weights: told by
  // its tensors and its metadata before the heuristics below call its
  // one `latent` a DiT.
  if (media::is_refmod(file)) {
    return "refmod";
  }
  Json h;
  if (!read_header(file, h)) {
    return "";
  }
  const Json meta = jget(h, "__metadata__", Json::object());
  // A DIAL (MiniMax H3's steering, ComfyUI-Dials): exactly one tensor,
  // `token_refiner.dials_shift` or `condition_proj.diff_b`.
  {
    std::vector<std::string> keys;
    for (auto it = h.begin(); it != h.end(); ++it) {
      if (it.key() != "__metadata__") {
        keys.push_back(it.key());
      }
    }
    if (keys.size() == 1 &&
        (keys[0].ends_with("token_refiner.dials_shift") ||
         keys[0].ends_with("condition_proj.diff_b"))) {
      return "dial";
    }
  }
  std::size_t lora = 0, vae = 0, tensors = 0;
  for (auto it = h.begin(); it != h.end(); ++it) {
    if (it.key() == "__metadata__") {
      continue;
    }
    ++tensors;
    const std::string& k = it.key();
    if (k.find("lora_") != std::string::npos ||
        k.find(".lora.") != std::string::npos ||
        k.find("lora_down") != std::string::npos) {
      ++lora;
    }
    if (k.starts_with("decoder.") || k.starts_with("encoder.") ||
        k.find("post_quant_conv") != std::string::npos ||
        k.starts_with("vae.")) {
      ++vae;
    }
  }
  if (tensors == 0) {
    return "";
  }
  if (lora * 2 >= tensors) {
    return "lora";
  }
  // A Comfy-Org component names itself in its metadata.
  for (auto it = meta.begin(); it != meta.end(); ++it) {
    if (it.key().find("vae") != std::string::npos) {
      return "vae";
    }
  }
  return vae * 2 >= tensors ? "vae" : "dit";
}

}

std::string
lora_file(const std::filesystem::path& path)
{
  namespace fs = std::filesystem;
  std::error_code ec;
  if (!fs::is_directory(path, ec)) {
    return file_key(path.string());
  }
  if (fs::is_regular_file(path / "adapter_model.safetensors", ec)) {
    return file_key((path / "adapter_model.safetensors").string());
  }
  const auto f = largest_weights(path);
  return file_key(f.empty() ? path.string() : f.string());
}

std::string
checkpoint_kind(const std::filesystem::path& path)
{
  namespace fs = std::filesystem;
  std::error_code ec;
  if (fs::is_regular_file(path, ec)) {
    // A Draw Things checkpoint of a DiT vpipe reads (models/drawthings.h);
    // its text encoder or VAE is none of Custom's weights (they replace
    // a whole model's folder there).
    if (looks_like_drawthings(path)) {
      return read_drawthings(path).part == "dit" ? "dit" : "";
    }
    return path.extension() == ".safetensors" ? kind_of_file(path) : "";
  }
  if (!fs::is_directory(path, ec)) {
    return "";
  }
  // A diffusers folder says what it is.
  std::ifstream cfg(path / "config.json");
  if (cfg) {
    const Json c = Json::parse(cfg, nullptr, false);
    const auto cls = jget<std::string>(c, "_class_name", "");
    if (cls.find("Autoencoder") != std::string::npos ||
        cls.find("VAE") != std::string::npos) {
      return "vae";
    }
    if (cls.find("Transformer") != std::string::npos) {
      return "dit";
    }
  }
  if (fs::exists(path / "adapter_config.json", ec) ||
      fs::exists(path / "adapter_model.safetensors", ec)) {
    return "lora";
  }
  // Else what its largest .safetensors is.
  const auto biggest = largest_weights(path);
  return biggest.empty() ? "" : kind_of_file(biggest);
}

}

namespace valtz::models {

namespace {

// `s` against `pat`, where '*' stands for any run of characters.
bool
glob(std::string_view s, std::string_view pat)
{
  std::size_t si = 0, pi = 0, star = std::string_view::npos, mark = 0;
  while (si < s.size()) {
    if (pi < pat.size() && pat[pi] == '*') {
      star = pi++;
      mark = si;
    } else if (pi < pat.size() && pat[pi] == s[si]) {
      ++pi;
      ++si;
    } else if (star != std::string_view::npos) {
      pi = star + 1;
      si = ++mark;
    } else {
      return false;
    }
  }
  while (pi < pat.size() && pat[pi] == '*') {
    ++pi;
  }
  return pi == pat.size();
}

std::vector<std::string>
names(const Json& v)
{
  std::vector<std::string> out;
  for (const auto& s : v.is_array() ? v : Json::array()) {
    if (s.is_string()) {
      out.push_back(s.get<std::string>());
    }
  }
  return out;
}

// What a rule can be tested against: a folder's diffusers class, and the
// header of the weights file it holds (or is).
struct Evidence {
  std::string class_name;
  Json        header;  // null when there is no weights file to read
};

// Whether every condition `rule` states holds; a rule that states none
// matches nothing.
bool
matches(const Json& rule, const Evidence& ev)
{
  bool said = false;
  if (const auto cls = names(jget(rule, "class_name", Json::array()));
      !cls.empty()) {
    said = true;
    if (std::find(cls.begin(), cls.end(), ev.class_name) == cls.end()) {
      return false;
    }
  }
  const auto any = names(jget(rule, "keys_any", Json::array()));
  const auto all = names(jget(rule, "keys_all", Json::array()));
  const Json meta_rule = jget(rule, "metadata", Json::object());
  if (!any.empty() || !all.empty() || !meta_rule.empty()) {
    said = true;
    if (!ev.header.is_object()) {
      return false;
    }
  }
  auto some_key = [&](const std::string& part) {
    for (auto it = ev.header.begin(); it != ev.header.end(); ++it) {
      if (it.key() != "__metadata__" &&
          it.key().find(part) != std::string::npos) {
        return true;
      }
    }
    return false;
  };
  if (!any.empty() &&
      std::none_of(any.begin(), any.end(), some_key)) {
    return false;
  }
  if (!std::all_of(all.begin(), all.end(), some_key)) {
    return false;
  }
  const Json meta = jget(ev.header, "__metadata__", Json::object());
  for (auto it = meta_rule.begin(); it != meta_rule.end(); ++it) {
    const auto have = jget<std::string>(meta, it.key().c_str(), "");
    if (!it->is_string() || !meta.contains(it.key()) ||
        !glob(have, it->get<std::string>())) {
      return false;
    }
  }
  return said;
}

}

Json
classify_checkpoint(const std::filesystem::path& path, const Json& rules)
{
  namespace fs = std::filesystem;
  std::error_code ec;
  Evidence ev;
  fs::path weights;
  if (fs::is_directory(path, ec)) {
    std::ifstream cfg(path / "config.json");
    if (cfg) {
      ev.class_name = jget<std::string>(
          Json::parse(cfg, nullptr, false), "_class_name", "");
    }
    weights = fs::is_regular_file(path / "adapter_model.safetensors", ec)
                  ? path / "adapter_model.safetensors"
                  : largest_weights(path);
  } else if (path.extension() == ".safetensors") {
    weights = path;
  }
  if (!weights.empty()) {
    Json h;
    if (read_header(weights, h)) {
      ev.header = std::move(h);
    }
  }
  for (const auto& r : rules.is_array() ? rules : Json::array()) {
    if (matches(r, ev)) {
      return {{"kind", jget<std::string>(r, "kind", "")},
              {"family", jget<std::string>(r, "family", "")},
              {"origin", jget<std::string>(r, "origin", "")}};
    }
  }
  // A Draw Things checkpoint names its family by its tensors.
  if (fs::is_regular_file(path, ec) && looks_like_drawthings(path)) {
    const DrawThingsStore s = read_drawthings(path);
    return {{"kind", s.part == "dit" ? "dit" : ""},
            {"family", s.part == "dit" ? s.family : std::string()},
            {"origin", ""}};
  }
  return {{"kind", checkpoint_kind(path)}, {"family", ""},
          {"origin", ""}};
}


Json
dial_about(const std::filesystem::path& file)
{
  Json h;
  Json out = {{"name", file.stem().string()}};
  if (!read_header(file, h)) {
    return out;
  }
  const Json meta = jget(h, "__metadata__", Json::object());
  if (const auto n = jget<std::string>(meta, "name", ""); !n.empty()) {
    out["name"] = n;
  }
  out["family"] = jget<std::string>(meta, "model_family", "MiniMax H3");
  // ComfyUI-Dials' dial_info: what it does, its two sides, the strengths
  // its makers found useful.
  const Json info = Json::parse(jget<std::string>(meta, "dial_info", ""),
                                nullptr, false);
  if (info.is_object()) {
    for (const char* k : {"description", "negative", "positive", "notes"}) {
      if (info.contains(k) && info[k].is_string()) {
        out[k] = utf8_prefix(info[k].get<std::string>(), 2000);
      }
    }
    for (const char* side : {"neg", "pos"}) {
      const Json v = jget(jget(info, side, Json::object()), "useful", Json());
      if (v.is_number()) {
        out[std::string(side) + "_useful"] = v.get<double>();
      }
    }
  }
  return out;
}

}
