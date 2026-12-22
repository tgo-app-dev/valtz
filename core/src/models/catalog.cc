#include "valtz/models/catalog.h"

#include <algorithm>
#include <functional>
#include <array>
#include <format>
#include <fstream>
#include <iterator>
#include <set>

namespace valtz::resources {
extern const char kModelCatalogJson[];
}

namespace valtz::models {

namespace {

struct CapName {
  Capability  cap;
  const char* id;
  const char* label;
};

constexpr std::array<CapName, 27> kCapNames = {{
  {Capability::TextToImage, "text-to-image", "Text to image"},
  {Capability::ImageEdit, "image-edit", "Image edit"},
  {Capability::TextToVideo, "text-to-video", "Text to video"},
  {Capability::ImageToVideo, "image-to-video", "Image to video"},
  {Capability::ReferenceToVideo, "reference-to-video", "Reference to video"},
  {Capability::UpscaleImage, "upscale-image", "Image upscale"},
  {Capability::UpscaleVideo, "upscale-video", "Video upscale"},
  {Capability::LivePreview, "live-preview", "Live preview"},
  {Capability::PromptEnhance, "prompt-enhance", "Prompt enhancement"},
  {Capability::Intent, "intent", "Intent detection"},
  {Capability::Caption, "caption", "Image captioning"},
  {Capability::AlphaOutput, "alpha-output", "Transparent output"},
  {Capability::AudioOutput, "audio-output", "Video with audio"},
  {Capability::TextToAudio, "text-to-audio", "Text to audio"},
  {Capability::TextToSpeech, "text-to-speech", "Text to speech"},
  {Capability::Transcribe, "audio-transcribe", "Transcribe audio"},
  {Capability::VideoSummary, "video-summary", "Video summary"},
  {Capability::AudioSeparate, "audio-separate", "Separate audio"},
  {Capability::AudioSeparateLead, "audio-separate-lead",
   "Separate lead vocals"},
  {Capability::MicroAgent, "micro-agent", "Micro agent"},
  {Capability::MakeRefMod, "make-refmod", "Make a RefMod"},
  {Capability::InterpolateVideo, "interpolate-video",
   "Frame interpolation"},
  {Capability::EstimateDepth, "depth-estimate", "Depth estimation"},
  {Capability::EstimatePose, "pose-estimate", "Pose estimation"},
  {Capability::EstimateNormals, "normal-estimate", "Surface normals"},
  {Capability::MakeMesh, "image-to-mesh", "Picture to mesh"},
  {Capability::MakeGaussians, "image-to-gaussians",
   "Picture to 3-D Gaussians"},
}};

}

const char*
to_str(Capability c)
{
  for (const auto& n : kCapNames) {
    if (n.cap == c) {
      return n.id;
    }
  }
  return "?";
}

const char*
label(Capability c)
{
  for (const auto& n : kCapNames) {
    if (n.cap == c) {
      return n.label;
    }
  }
  return "?";
}

std::optional<Capability>
capability_from_str(std::string_view s)
{
  for (const auto& n : kCapNames) {
    if (s == n.id) {
      return n.cap;
    }
  }
  return std::nullopt;
}

bool
ModelEntry::has(Capability c) const
{
  return std::find(capabilities.begin(), capabilities.end(), c) !=
         capabilities.end();
}

int
ModelEntry::rank_in(Capability c) const
{
  for (const auto& [cap, r] : rank_for) {
    if (cap == c) {
      return r;
    }
  }
  return rank;
}

namespace {

// Where a contribution's file is: inside its package, or nowhere (a path
// that climbs out of it, or an absolute one, is not the package's).
std::filesystem::path
inside(const std::filesystem::path& dir, const std::string& rel)
{
  const std::filesystem::path p(rel);
  if (rel.empty() || p.is_absolute()) {
    return {};
  }
  const auto n = p.lexically_normal();
  if (n.empty() || *n.begin() == "..") {
    return {};
  }
  return dir / n;
}

// The text of a tuning option a contribution declares, read in its
// language now: the panel shows what the core settled.
Json
localized_options(Json engine, const std::string& lang)
{
  if (!engine.is_object() || !engine.contains("vpipe") ||
      !engine["vpipe"].is_object() ||
      !engine["vpipe"].contains("options") ||
      !engine["vpipe"]["options"].is_array()) {
    return engine;
  }
  for (auto& o : engine["vpipe"]["options"]) {
    for (const char* k : {"label", "note", "help"}) {
      if (o.is_object() && o.contains(k)) {
        o[k] = text_in(o[k], lang);
      }
    }
  }
  return engine;
}

// One model as the catalog lists it; false (and `w`) when it cannot be
// one.
bool
read_entry(const Json& m, const Contributor& who, ModelEntry& e,
           Withheld& w)
{
  e.id = jget<std::string>(m, "id", "");
  e.hf_path = jget<std::string>(m, "hf_path", "");
  w.item = "model:" + e.id;
  if (e.id.empty() || e.hf_path.empty()) {
    w.why = "bad-entry";
    w.detail = "entry without id or hf_path";
    return false;
  }
  const std::string& lang = who.language;
  e.name = m.contains("name") ? text_in(m["name"], lang) : e.id;
  if (e.name.empty()) {
    e.name = e.id;
  }
  e.subdir = jget<std::string>(m, "subdir", "");
  for (const auto& o : jget(m, "only", Json::array())) {
    if (o.is_string()) { e.only.push_back(o.get<std::string>()); }
  }
  for (const auto& i : jget(m, "inside", Json::array())) {
    if (i.is_object() && !jget<std::string>(i, "model", "").empty()) {
      e.inside.push_back({jget<std::string>(i, "model", ""),
                          jget<std::string>(i, "at", "")});
    }
  }
  for (const auto& sh : jget(m, "shares", Json::array())) {
    if (sh.is_object() && !jget<std::string>(sh, "path", "").empty() &&
        !jget<std::string>(sh, "model", "").empty()) {
      e.shares.push_back({jget<std::string>(sh, "path", ""),
                          jget<std::string>(sh, "model", ""),
                          jget<std::string>(sh, "at", ""),
                          jget(sh, "also", std::vector<std::string>{})});
    }
  }
  e.frame = jget(m, "frame", Json::object());
  e.file = jget<std::string>(m, "file", "");
  e.fetch_variant = jget<std::string>(m, "fetch_variant", "");
  for (const auto& b : jget(m, "beside", Json::array())) {
    if (b.is_string()) { e.beside.push_back(b.get<std::string>()); }
  }
  for (const auto& w : jget(m, "was", Json::array())) {
    if (w.is_object() && !jget<std::string>(w, "file", "").empty()) {
      e.was.push_back({jget<std::string>(w, "file", ""),
                       jget(w, "beside", std::vector<std::string>{})});
    }
  }
  e.package = jget<std::string>(m, "package", "");
  if (const Json src = jget(m, "source", Json()); src.is_object()) {
    e.source = src;
  }
  e.family = jget<std::string>(m, "family", "");
  e.role = jget<std::string>(m, "role", "");
  for (const auto& c : jget(m, "capabilities",
                            std::vector<std::string>{})) {
    auto cap = capability_from_str(c);
    if (!cap) {
      w.why = "unknown-capability";
      w.detail = std::format("{} has unknown capability '{}'", e.id, c);
      return false;
    }
    e.capabilities.push_back(*cap);
  }
  e.disk_gb = jget(m, "disk_gb", 0.0);
  e.disk_measured = jget(m, "disk_measured", false);
  e.min_ram_gb = jget<std::uint32_t>(m, "min_ram_gb", 16);
  e.resident_gb = std::max(0.0, jget(m, "resident_gb", 0.0));
  e.context_tokens = std::max(0, jget(m, "context_tokens", 0));
  e.context_bytes_per_token = std::max<std::int64_t>(
      0, jget<std::int64_t>(m, "context_bytes_per_token", 0));
  e.experts_gb = std::max(0.0, jget(m, "experts_gb", 0.0));
  e.expert_cache_floor_gb =
      std::max(0.0, jget(m, "expert_cache_floor_gb", 0.0));
  e.expert_cache_gpu_share =
      std::clamp(jget(m, "expert_cache_gpu_share", 0.0), 0.0, 1.0);
  e.stream_working_gb = std::max(0.0, jget(m, "stream_working_gb", 0.0));
  e.ngram_gb = std::max(0.0, jget(m, "ngram_gb", 0.0));
  e.by_name = jget(m, "by_name", false);
  e.rank = jget(m, "rank", 0);
  const Json rf = jget(m, "rank_for", Json::object());
  for (auto it = rf.begin(); it != rf.end(); ++it) {
    auto cap = capability_from_str(it.key());
    if (!cap || !it->is_number_integer()) {
      w.why = "bad-entry";
      w.detail = std::format("{} has a bad rank_for '{}'", e.id, it.key());
      return false;
    }
    e.rank_for.emplace_back(*cap, it->get<int>());
  }
  e.preview_with = jget<std::string>(m, "preview_with", "");
  e.requires_models = jget(m, "requires", std::vector<std::string>{});
  e.requires_one_of = jget(m, "requires_one_of", std::vector<std::string>{});
  e.comes_with = jget(m, "comes_with", std::vector<std::string>{});
  e.eyes = jget<std::string>(m, "eyes", "");
  e.files_of = jget<std::string>(m, "files_of", "");
  e.version = jget<std::string>(m, "version", "");
  e.version_of = jget<std::string>(m, "version_of", "");
  e.versions = jget(m, "versions", std::vector<std::string>{});
  e.license = jget<std::string>(m, "license", "");
  e.gated = jget(m, "gated", false);
  e.notes = m.contains("notes") ? text_in(m["notes"], lang) : "";
  e.engine = localized_options(jget(m, "engine", Json::object()), lang);
  e.prompting = jget(m, "prompting", Json::object());
  if (const Json q = jget(m, "quantize", Json()); q.is_object()) {
    e.quantize_from = jget<std::string>(q, "from", "");
    e.quantize_bits = jget(q, "bits", 8);
    e.quantize_group = jget(q, "group_size", 64);
    if (e.quantize_from.empty() || e.quantize_from == e.id ||
        (e.quantize_bits != 4 && e.quantize_bits != 8) ||
        e.quantize_group <= 0) {
      w.why = "bad-entry";
      w.detail = std::format("{} has a bad quantize block", e.id);
      return false;
    }
    // What it leaves out is its source's (Catalog::merge_).
    e.min_ram_gb = jget<std::uint32_t>(m, "min_ram_gb", 0);
  }
  if (const Json c = jget(m, "compress", Json()); !c.is_null()) {
    const Json parts = jget(c, "parts", Json());
    bool good = parts.is_array() && !parts.empty() &&
                e.file.empty() && e.quantize_from.empty();
    for (const auto& p : good ? parts : Json::array()) {
      ModelEntry::CompressPart part;
      part.target = jget<std::string>(p, "target", "");
      part.options = jget(p, "options", Json::object());
      part.options_4bit = jget(p, "options_4bit", Json::object());
      part.stacks = jget(p, "stacks", false);
      if (part.target.empty() || !part.options.is_object() ||
          !part.options_4bit.is_object()) {
        good = false;
        break;
      }
      e.compress.push_back(std::move(part));
    }
    const Json bits = jget(c, "bits", Json::array({8, 4}));
    for (const auto& b : bits.is_array() ? bits : Json::array()) {
      const int v = b.is_number_integer() ? b.get<int>() : 0;
      if (v != 8 && v != 4) {
        good = false;
        break;
      }
      e.compress_bits.push_back(v);
    }
    good = good && !e.compress_bits.empty();
    std::ranges::sort(e.compress_bits, std::greater<>());
    if (!good) {
      w.why = "bad-entry";
      w.detail = std::format("{} has a bad compress block", e.id);
      return false;
    }
  }
  e.check = jget(m, "check", Json::object());
  if (!e.check.is_object()) {
    w.why = "bad-entry";
    w.detail = std::format("{} has a bad check block", e.id);
    return false;
  }
  e.origin = who.id;
  e.origin_version = who.version;
  return true;
}

// A quantized variant takes from its source what it leaves out: it runs
// as that one does (ModelEntry::quantize_from).
void
inherit_from_source(ModelEntry& e, const ModelEntry& src)
{
  if (e.capabilities.empty()) {
    e.capabilities = src.capabilities;
  }
  if (e.engine.empty()) {
    e.engine = src.engine;
  }
  if (e.prompting.empty()) {
    e.prompting = src.prompting;
  }
  if (e.requires_models.empty()) {
    e.requires_models = src.requires_models;
  }
  if (e.requires_one_of.empty()) {
    e.requires_one_of = src.requires_one_of;
  }
  if (e.license.empty()) {
    e.license = src.license;
  }
  if (e.family.empty()) {
    e.family = src.family;
  }
  if (e.role.empty()) {
    e.role = src.role;
  }
  if (e.min_ram_gb == 0) {
    e.min_ram_gb = src.min_ram_gb;
  }
  // Quantized, it is still that model: its files are checked as its
  // source's are.
  if (e.check.empty()) {
    e.check = src.check;
  }
}

// The first model `e` names that the catalog lacks: its preview, what it
// requires, the supplements it runs with (few-step adapters, a VDN
// branch) and its decoder (YuE2's VAE); "" when all are there.
std::string
missing_reference(const Catalog& cat, const ModelEntry& e,
                  std::string* what)
{
  if (!e.preview_with.empty() && !cat.find(e.preview_with)) {
    *what = "previews with";
    return e.preview_with;
  }
  for (const auto& r : e.requires_models) {
    if (!cat.find(r)) {
      *what = "requires";
      return r;
    }
  }
  for (const auto& r : e.requires_one_of) {
    if (!cat.find(r)) {
      *what = "requires one of";
      return r;
    }
  }
  for (const auto& r : e.comes_with) {
    if (!cat.find(r)) {
      *what = "comes with";
      return r;
    }
  }
  if (!e.eyes.empty() && !cat.find(e.eyes)) {
    *what = "eyes";
    return e.eyes;
  }
  if (!e.version_of.empty()) {
    const ModelEntry* line = cat.find(e.version_of);
    if (!line || std::ranges::find(line->versions, e.id) ==
                     line->versions.end()) {
      *what = "is a version of";
      return e.version_of;
    }
  }
  for (const auto& v : e.versions) {
    const ModelEntry* ve = cat.find(v);
    if (!ve || (v != e.id && ve->version_of != e.id)) {
      *what = "lists the version";
      return v;
    }
  }
  const Json vp = jget(e.engine, "vpipe", Json::object());
  for (const auto& [block, key] :
       {std::pair{"turbo", "lora"}, std::pair{"hyperflow", "lora"},
        std::pair{"vdn", "branch"}}) {
    const auto t = jget<std::string>(jget(vp, block, Json::object()), key,
                                     "");
    if (!t.empty() && !cat.find(t)) {
      *what = std::format("runs with {}", block);
      return t;
    }
  }
  if (const auto d = jget<std::string>(vp, "decoder", "");
      !d.empty() && !cat.find(d)) {
    *what = "decodes with";
    return d;
  }
  for (const auto& [key, says] : {std::pair{"dit_from", "runs the DiT of"},
                                  std::pair{"adapter", "runs under"}}) {
    if (const auto d = jget<std::string>(vp, key, "");
        !d.empty() && !cat.find(d)) {
      *what = says;
      return d;
    }
  }
  if (!e.quantize_from.empty() && !cat.find(e.quantize_from)) {
    *what = "is quantized from";
    return e.quantize_from;
  }
  return {};
}

// The longest skill an extension may bring: instructions, not a book.
constexpr std::uintmax_t kMaxSkillBytes = 256 * 1024;

}

Result<Catalog>
Catalog::parse(const Json& doc)
{
  if (!doc.is_object() || !doc.contains("models") ||
      !doc["models"].is_array()) {
    return make_error(Code::Corrupt, "model catalog: no models array");
  }
  Catalog cat;
  VALTZ_TRY(cat.merge_(doc, Contributor{}, /*strict=*/true));
  return cat;
}

std::vector<Withheld>
Catalog::add(const Json& contribution, const Contributor& who)
{
  auto r = merge_(contribution, who, /*strict=*/false);
  return r.ok() ? std::move(*r) : std::vector<Withheld>{};
}

std::vector<std::string>&
Catalog::auto_list_(const std::string& modality, const std::string& op)
{
  for (auto& [key, ids] : _auto) {
    if (key.first == modality && key.second == op) {
      return ids;
    }
  }
  _auto.push_back({{modality, op}, {}});
  return _auto.back().second;
}

Result<std::vector<Withheld>>
Catalog::merge_(const Json& doc, const Contributor& who, bool strict)
{
  std::vector<Withheld> out;
  // Strict: the first problem is the catalog's error, worded as before.
  auto withhold = [&](Withheld w) -> Status {
    if (strict) {
      return make_error(Code::Corrupt,
                        std::format("model catalog: {}", w.detail));
    }
    out.push_back(std::move(w));
    return {};
  };
  if (!doc.is_object()) {
    VALTZ_TRY(withhold({"catalog", "bad-entry", "not a map"}));
    return out;
  }

  // Models: each read, its id unique across everything here.
  const std::size_t first_new = _models.size();
  for (const auto& m : jget(doc, "models", Json::array())) {
    ModelEntry e;
    Withheld w;
    if (!read_entry(m, who, e, w)) {
      VALTZ_TRY(withhold(std::move(w)));
      continue;
    }
    if (find(e.id)) {
      VALTZ_TRY(withhold({"model:" + e.id, "duplicate-id",
                          std::format("duplicate id {}", e.id)}));
      continue;
    }
    _models.push_back(std::move(e));
  }
  // A quantized variant runs as its source: what it leaves out, taken.
  for (std::size_t i = first_new; i < _models.size(); ++i) {
    if (_models[i].quantize_from.empty()) {
      continue;
    }
    if (const ModelEntry* src = find(_models[i].quantize_from)) {
      const ModelEntry copy = *src;
      inherit_from_source(_models[i], copy);
    }
  }
  // Every cross-reference must resolve -- against the whole catalog, so
  // an extension's model may preview with a built-in TAE. One withheld
  // can strand another that named it: until nothing changes.
  for (bool changed = true; changed;) {
    changed = false;
    for (std::size_t i = first_new; i < _models.size(); ++i) {
      std::string what;
      const std::string id = missing_reference(*this, _models[i], &what);
      if (id.empty()) {
        continue;
      }
      VALTZ_TRY(withhold({"model:" + _models[i].id, "unknown-reference",
                          std::format("{} {} unknown {}", _models[i].id,
                                      what, id)}));
      _models.erase(_models.begin() + static_cast<std::ptrdiff_t>(i));
      changed = true;
      break;
    }
  }

  // auto: {"image": {"generate": [ids] | {"add": [ids], "before": id}}}
  const Json au = jget(doc, "auto", Json::object());
  for (auto mo = au.begin(); mo != au.end(); ++mo) {
    if (!mo->is_object()) {
      continue;
    }
    for (auto op = mo->begin(); op != mo->end(); ++op) {
      const Json add = op->is_object() ? jget(*op, "add", Json::array())
                                       : *op;
      const auto before = op->is_object()
                              ? jget<std::string>(*op, "before", "")
                              : std::string();
      auto& list = auto_list_(mo.key(), op.key());
      for (const auto& id : add.is_array() ? add : Json::array()) {
        const std::string s = id.is_string() ? id.get<std::string>() : "";
        const std::string item =
            std::format("auto:{}/{}:{}", mo.key(), op.key(), s);
        if (!find(s)) {
          VALTZ_TRY(withhold({item, "unknown-reference", std::format(
              "auto {} {} names unknown model '{}'", mo.key(), op.key(),
              s)}));
          continue;
        }
        if (std::find(list.begin(), list.end(), s) != list.end()) {
          continue;
        }
        auto at = std::find(list.begin(), list.end(), before);
        list.insert(before.empty() ? list.end() : at, s);
      }
    }
  }

  // families: each model in one at most, every feature a known one. A
  // family already here takes the new members and features.
  std::set<std::string> placed;
  for (const auto& f : _families) {
    for (const auto& mem : f.members) {
      placed.insert(mem.model);
    }
  }
  for (const auto& f : jget(doc, "families", Json::array())) {
    const auto id = jget<std::string>(f, "id", "");
    if (id.empty()) {
      VALTZ_TRY(withhold({"family:", "bad-entry", "family without id"}));
      continue;
    }
    auto it = std::find_if(_families.begin(), _families.end(),
                           [&](const Family& x) { return x.id == id; });
    Family fresh;
    Family& fam = it != _families.end() ? *it : fresh;
    if (it == _families.end()) {
      fam.id = id;
      fam.name = f.contains("name") ? text_in(f["name"], who.language)
                                    : id;
    }
    if (const Json cr = jget(f, "credit", Json()); cr.is_object()) {
      fam.credit_name = jget<std::string>(cr, "name", "");
      fam.credit_url = jget<std::string>(cr, "url", "");
    }
    for (const auto& ft : jget(f, "features", Json::array())) {
      const std::string s = ft.is_string() ? ft.get<std::string>() : "";
      if (feature_capabilities(s).empty()) {
        VALTZ_TRY(withhold({"family:" + id, "unknown-feature",
                            std::format("family {} has unknown feature "
                                        "'{}'", id, s)}));
        continue;
      }
      if (std::find(fam.features.begin(), fam.features.end(), s) ==
          fam.features.end()) {
        fam.features.push_back(s);
      }
    }
    for (const auto& m : jget(f, "members", Json::array())) {
      Family::Member mem;
      mem.model = m.is_string() ? m.get<std::string>()
                                : jget<std::string>(m, "model", "");
      const ModelEntry* e = find(mem.model);
      if (!e) {
        VALTZ_TRY(withhold({"family:" + id, "unknown-reference",
                            std::format("family {} names unknown model "
                                        "'{}'", id, mem.model)}));
        continue;
      }
      if (!placed.insert(mem.model).second) {
        VALTZ_TRY(withhold({"family:" + id, "two-families",
                            std::format("{} is in two families",
                                        mem.model)}));
        continue;
      }
      mem.label = m.is_object() && m.contains("label")
                      ? text_in(m["label"], who.language)
                      : e->name;
      fam.members.push_back(std::move(mem));
    }
    if (it == _families.end()) {
      _families.push_back(std::move(fresh));
    }
  }

  // recognize: rules that file a dropped weight file, ahead of those
  // already here (an extension knows its own checkpoints better than any
  // heuristic); in a contribution, in its own order.
  Json rules = Json::array();
  std::size_t n = 0;
  for (const auto& r : jget(doc, "recognize", Json::array())) {
    const auto kind = jget<std::string>(r, "kind", "");
    if (!r.is_object() || (kind != "lora" && kind != "dit" &&
                           kind != "vae")) {
      VALTZ_TRY(withhold({std::format("recognize:{}", n), "bad-entry",
                          std::format("rule {} files as '{}'", n, kind)}));
    } else {
      Json rule = r;
      rule["origin"] = who.id;
      rules.push_back(std::move(rule));
    }
    ++n;
  }
  for (auto& r : _recognize) {
    rules.push_back(std::move(r));
  }
  _recognize = std::move(rules);

  // skills: enhancement instructions, read from the package now (a
  // package is read once, at launch).
  for (const auto& s : jget(doc, "skills", Json::array())) {
    const auto id = jget<std::string>(s, "id", "");
    const auto file = inside(who.dir, jget<std::string>(s, "file", ""));
    const std::string item = "skill:" + id;
    if (id.empty() || skill(id)) {
      VALTZ_TRY(withhold({item, id.empty() ? "bad-entry" : "duplicate-id",
                          std::format("skill '{}' unnamed or taken", id)}));
      continue;
    }
    std::error_code ec;
    if (file.empty()) {
      VALTZ_TRY(withhold({item, "bad-path",
                          std::format("skill {} is not in its package",
                                      id)}));
      continue;
    }
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) {
      VALTZ_TRY(withhold({item, "missing-file",
                          std::format("skill {}: {} is missing", id,
                                      file.string())}));
      continue;
    }
    if (size > kMaxSkillBytes) {
      VALTZ_TRY(withhold({item, "too-large",
                          std::format("skill {} is {} bytes", id, size)}));
      continue;
    }
    std::ifstream in(file, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
    _skills.emplace_back(id, std::move(text));
  }
  return out;
}

const std::string*
Catalog::skill(std::string_view id) const
{
  for (const auto& [k, text] : _skills) {
    if (k == id) {
      return &text;
    }
  }
  return nullptr;
}

std::vector<Capability>
feature_capabilities(std::string_view f)
{
  using C = Capability;
  if (f == "video-gen") { return {C::TextToVideo, C::ImageToVideo}; }
  if (f == "video-edit") { return {C::ReferenceToVideo}; }
  if (f == "image-gen") { return {C::TextToImage}; }
  if (f == "image-edit") { return {C::ImageEdit}; }
  if (f == "audio-gen") { return {C::TextToAudio}; }
  if (f == "speech-gen") { return {C::TextToSpeech}; }
  if (f == "audio-transcribe") { return {C::Transcribe}; }
  if (f == "helper") { return {C::PromptEnhance, C::Intent}; }
  if (f == "video-summary") { return {C::VideoSummary}; }
  if (f == "audio-separate") { return {C::AudioSeparate}; }
  if (f == "audio-separate-lead") { return {C::AudioSeparateLead}; }
  if (f == "micro-agent") { return {C::MicroAgent}; }
  if (f == "video-upscale") { return {C::UpscaleVideo}; }
  if (f == "image-upscale") { return {C::UpscaleImage}; }
  if (f == "frame-interpolation") { return {C::InterpolateVideo}; }
  if (f == "depth-estimate") { return {C::EstimateDepth}; }
  if (f == "pose-estimate") { return {C::EstimatePose}; }
  if (f == "normal-estimate") { return {C::EstimateNormals}; }
  if (f == "image-to-mesh") { return {C::MakeMesh}; }
  if (f == "image-to-gaussians") { return {C::MakeGaussians}; }
  return {};
}

const std::vector<std::string>&
Catalog::auto_order(std::string_view modality, std::string_view op) const
{
  static const std::vector<std::string> kNone;
  for (const auto& [key, ids] : _auto) {
    if (key.first == modality && key.second == op) { return ids; }
  }
  return kNone;
}

Result<Catalog>
Catalog::builtin()
{
  Json doc = Json::parse(resources::kModelCatalogJson, nullptr,
                         /*allow_exceptions=*/false);
  if (doc.is_discarded()) {
    return make_error(Code::Corrupt, "built-in model catalog is not JSON");
  }
  return parse(doc);
}

const ModelEntry*
Catalog::find(std::string_view id) const
{
  for (const auto& m : _models) {
    if (m.id == id) {
      return &m;
    }
  }
  return nullptr;
}

const ModelEntry*
Catalog::find_by_hf_path(std::string_view p) const
{
  for (const auto& m : _models) {
    if (m.hf_path == p) {
      return &m;
    }
  }
  return nullptr;
}

std::vector<const ModelEntry*>
Catalog::serving(Capability c) const
{
  std::vector<const ModelEntry*> out;
  for (const auto& m : _models) {
    if (m.has(c)) {
      out.push_back(&m);
    }
  }
  std::stable_sort(out.begin(), out.end(),
                   [c](const ModelEntry* a, const ModelEntry* b) {
                     return a->rank_in(c) > b->rank_in(c);
                   });
  return out;
}

int
max_edge(const ModelEntry& e)
{
  return std::max(0, jget(jget(e.engine, "vpipe", Json::object()),
                          "max_edge", 0));
}

int
reasoning_room(const ModelEntry& e, std::string_view level)
{
  const Json vp = jget(e.engine, "vpipe", Json::object());
  const int floor = std::max(0, jget(vp, "reasoning_tokens", 0));
  const std::string lv = level == "xhigh" ? "high" : std::string(level);
  if (lv.empty() || lv == "off") {
    return floor;
  }
  const int dflt = lv == "low" ? 4096 : lv == "high" ? 16384 : 8192;
  const Json own = jget(jget(vp, "thinking", Json::object()), "room",
                        Json::object());
  return std::max(floor, std::max(0, jget(own, lv.c_str(), dflt)));
}

std::vector<std::filesystem::path>
places_in(const ModelEntry& e, const std::filesystem::path& root)
{
  std::filesystem::path place = root / e.hf_path;
  if (!e.subdir.empty()) {
    place /= e.subdir;
  }
  if (!e.file.empty()) {
    return {(place / e.file).lexically_normal()};
  }
  if (e.only.empty()) {
    return {place.lexically_normal()};
  }
  std::vector<std::filesystem::path> out;
  for (const auto& o : e.only) {
    out.push_back((place / o).lexically_normal());
  }
  return out;
}

bool
needs_met(const Catalog& cat, const ModelEntry& e,
          const std::function<bool(const ModelEntry&)>& here)
{
  const auto is_here = [&](const std::string& id) {
    const ModelEntry* r = cat.find(id);
    return r && here(*r);
  };
  return std::ranges::all_of(e.requires_models, is_here) &&
         (e.requires_one_of.empty() ||
          std::ranges::any_of(e.requires_one_of, is_here));
}

void
to_json(Json& j, const ModelEntry& e)
{
  std::vector<std::string> caps;
  for (auto c : e.capabilities) {
    caps.emplace_back(to_str(c));
  }
  j = {
    {"id", e.id},
    {"name", e.name},
    {"family", e.family},
    {"role", e.role},
    {"hf_path", e.hf_path},
    {"capabilities", caps},
    {"disk_gb", e.disk_gb},
    {"disk_measured", e.disk_measured},
    {"min_ram_gb", e.min_ram_gb},
    {"rank", e.rank},
    {"preview_with", e.preview_with},
    {"requires", e.requires_models},
    {"requires_one_of", e.requires_one_of},
    {"license", e.license},
    {"gated", e.gated},
    {"notes", e.notes},
    {"version", e.version},
    {"version_of", e.version_of},
    {"versions", e.versions},
    // The grid the model makes pictures on (the engine rounds a size to
    // it): the app shows a typed size as it will be made.
    {"size_align",
     std::max(16, jget(jget(e.engine, "vpipe", Json::object()), "align",
                       16))},
    // What its prompts call an edit's n-th picture: the app puts a
    // suggested prompt's pictures back where the tags are.
    {"reference_tag", jget<std::string>(e.prompting, "reference_tag", "")},
    // How a continuation's prompt opens (Ref2VA): the app starts one so.
    {"continuation", jget<std::string>(e.prompting, "continuation", "")},
    // It has a prompt outline: an empty box can start from it.
    {"has_outline", !jget(e.prompting, "outline", Json()).is_null()},
    // What Enhance may be asked to write in (the Prompt Editor's
    // ( EN | ZH ), ( JSON | Plain )), for a model that reads both.
    {"prompt_languages", jget(e.prompting, "languages", Json::array())},
    {"prompt_formats", jget(e.prompting, "formats", Json::array())},
    // A clip model that ends on a picture too (FL2VA's last keyframe).
    {"last_frame",
     jget(jget(e.engine, "vpipe", Json::object()), "last_frame", false)},
    // A clip model that reads pictures as references beside its
    // keyframes (FL2VA's Ref2VA-like `references.with_keyframes`), and
    // one made to a sound (`audio_guide`).
    {"references_beside",
     jget(jget(jget(e.engine, "vpipe", Json::object()), "references",
               Json::object()),
          "with_keyframes", false)},
    {"audio_guide",
     jget(jget(e.engine, "vpipe", Json::object()), "audio_guide", false)},
    // ...held as its own soundtrack, and pictures pinned at its frames,
    // where the engine does (the bridge says).
    {"soundtrack",
     jget(jget(e.engine, "vpipe", Json::object()), "soundtrack", false)},
    {"pins", jget(jget(jget(e.engine, "vpipe", Json::object()), "pins",
                       Json::object()),
                  "most", 0)},
    // A clip model that follows a CONTROL CLIP (FL2VA's ControlNet): its
    // ControlNet's catalog id, "" for none.
    {"controlnet",
     jget<std::string>(jget(jget(e.engine, "vpipe", Json::object()),
                            "controlnet", Json::object()),
                       "model", "")},
  };
  // A Vidu S3 task (DESIGN §4y): "avatar" (a picture made to speak its
  // sound) or "editing" (a clip edited) -- the card says which.
  if (const Json vp = jget(e.engine, "vpipe", Json::object());
      jget<std::string>(vp, "shape", "") == "vidu-s3") {
    j["vidu_task"] = jget<std::string>(vp, "task", "");
  }
  // How many references the prompt's row may hold for it: an edit's
  // pictures (`edit.max_references`, the base among them), a clip's
  // references by kind and in all (`references`). The app fills the row
  // from a folder up to them; the core still refuses past them at Start.
  {
    const Json vp = jget(e.engine, "vpipe", Json::object());
    const Json ed = jget(vp, "edit", Json::object());
    if (ed.contains("max_references")) {
      j["max_references"] = std::max(1, jget(ed, "max_references", 1));
    }
    const Json rf = jget(vp, "references", Json::object());
    if (rf.contains("max_total")) {
      j["reference_limits"] = {
          {"pictures", jget(rf, "max_pictures", 9)},
          {"clips", jget(rf, "max_clips", 3)},
          {"sounds", jget(rf, "max_sounds", 3)},
          {"total", jget(rf, "max_total", 12)}};
    }
  }
  // A clip model's LARGE on its short side (catalog `large_short_side`:
  // MAGI-2's 1088, 1920 x 1088 at 16:9; else the app's 768P).
  if (const int side = jget(jget(e.engine, "vpipe", Json::object()),
                            "large_short_side", 0);
      side > 0) {
    j["large_short_side"] = side;
  }
  // The longest side it makes (FLUX.3: 4096): the app offers its 4K size.
  if (const int edge = max_edge(e); edge > 0) {
    j["max_edge"] = edge;
  }
  // It continues a clip THROUGH its tail (FL2VA's guide, DESIGN §4e):
  // the frames of the tail its first ones redo -- the app keeps it
  // chosen for Continue and counts the length after them.
  if (const Json g = jget(jget(jget(e.engine, "vpipe", Json::object()),
                               "continuation", Json::object()),
                          "guide", Json());
      g.is_object()) {
    j["continues_through"] = jget(g, "frames", 22);
    // ...only where asked (Ref2VA: its continuations read the clip as a
    // reference unless the request says through).
    if (jget(g, "asked", false)) {
      j["continues_through_asked"] = true;
    }
    // ...its guide CLEANED where it can be (catalog `continuation.clean`:
    // FL2VA's).
    if (jget(jget(jget(e.engine, "vpipe", Json::object()), "continuation",
                  Json::object()),
             "clean", Json())
            .is_object()) {
      j["cleans_guide"] = true;
    }
  }
  // Its pictures may be made on a TRANSPARENT background (catalog
  // prompting.transparent, Qwen-Image 2.1's own wrapper words): the
  // generation card's Background row.
  if (!jget<std::string>(e.prompting, "transparent", "").empty()) {
    j["transparent"] = true;
  }
  // It KEEPS its clip's latents when asked (DESIGN §4e): the generation
  // card's Latents row, a continuation from them.
  if (jget(jget(e.engine, "vpipe", Json::object()), "keeps_latents",
           false)) {
    j["keeps_latents"] = true;
  }
  // Its REFINER past the size it was trained at (MiniMax H3 FL2VA: Open-
  // H3-Regenerate-2K past 768 on the short side, a draft at 768; DESIGN
  // §4q): the app offers its 2K size and says the clip is regenerated.
  if (const Json rg = jget(jget(e.engine, "vpipe", Json::object()),
                           "regenerate", Json());
      rg.is_object() && rg.contains("with")) {
    // Its refiners, Auto's order (the plain refine, then in context).
    Json with = jget(rg, "with", Json());
    if (!with.is_array()) {
      with = Json::array({with});
    }
    j["regenerate"] = {{"with", std::move(with)},
                       {"above", jget(rg, "above", 768)},
                       {"draft", jget(rg, "draft", 768)}};
  }
  // A clip's lengths: frames = offset + n * step (17n + 5 for H3), at the
  // model's own rate -- the app offers what will be made.
  const Json vp = jget(e.engine, "vpipe", Json::object());
  // Speech: how many voices a text may carry (Drama 3's speakers; one,
  // MOSS-TTS), and whether it is paced to a length asked for.
  if (const Json sp = jget(vp, "speech", Json()); sp.is_object()) {
    j["speakers"] = jget(sp, "speakers", 1);
    j["speech_length"] = sp.contains("tokens_per_second");
  }
  if (const Json g = jget(vp, "frame_grid", Json()); g.is_object()) {
    const Json d = jget(vp, "defaults", Json::object());
    j["frame_grid"] = {{"step", jget(g, "step", 1)},
                       {"offset", jget(g, "offset", 1)}};
    j["fps"] = jget(d, "fps", 24.0);
    j["frames"] = jget(d, "frames", 0);
    j["max_frames"] = jget(vp, "max_frames", 0);
  }
  // A sound's longest: the model decides a song's length, up to this.
  if (const double s = jget(vp, "max_seconds", 0.0); s > 0) {
    j["max_seconds"] = s;
  }
  // How a song model reads its prompt (engine.vpipe.song): MiniMax-
  // Music3's description in lines, its lyrics needed, no score planned
  // -- the card shows no Score row for it. Absent: YuE2's ways.
  if (const Json sb = jget(vp, "song", Json()); sb.is_object()) {
    j["song_caption"] = jget<std::string>(sb, "style", "tags") == "caption";
    j["lyrics_required"] = jget(sb, "lyrics_required", false);
    j["plans_score"] = jget(sb, "score", true);
    j["style_required"] = jget(sb, "style_required", false);
    // A sound effect (MOSS-SoundEffect): the whole prompt its caption,
    // as long as asked -- the Length row's seconds and its Auto.
    if (jget<std::string>(sb, "kind", "song") == "effect") {
      j["sound_effect"] = true;
      j["song_lengths"] = jget(sb, "lengths", Json::array());
      j["default_seconds"] = jget(sb, "default_seconds", 10.0);
    }
    // The plans it tells apart (ACE Music: a score or none -- no
    // melody-only plan); absent, all three.
    if (const Json sp = jget(sb, "score_plans", Json()); sp.is_array()) {
      j["score_plans"] = sp;
    }
  }
  // A quantized variant of another model: the app lists the two as one
  // (Favor picks the file: Controller::weights_variant_).
  if (!e.quantize_from.empty()) {
    j["quantize_from"] = e.quantize_from;
    j["quantize_bits"] = e.quantize_bits;
  }
  // The extension it came from.
  if (!e.origin.empty()) {
    j["origin"] = e.origin;
    j["origin_version"] = e.origin_version;
  }
}

}
