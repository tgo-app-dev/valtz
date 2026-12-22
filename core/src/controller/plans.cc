// THE MULTI-SHOT PLANNER (DESIGN §4aa): a plan kept as a text asset of
// its document (assist/shot-plan.h), each change a command; its segments'
// prompts built and enhanced, each made as a generation -- a TAKE,
// continued from the take chosen before it -- and the chosen takes put
// together on a timeline.
//
// The document's arithmetic is assist's; what is here needs the project
// and the catalog: the models a plan may use (those that make its rate),
// what Auto runs for a segment, its references' names as the model reads
// them, the generation itself, the composition put together.

#include "valtz/controller/controller.h"

#include "agent-host.h"

#include "valtz/assist/shot-plan.h"
#include "valtz/base/log.h"
#include "valtz/base/message.h"
#include "valtz/base/text.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <tuple>

namespace valtz {

namespace {

using project::AssetKind;

constexpr const char* kPlanFolderRole = "plans";
constexpr const char* kPlanFolderName = "Plans";

std::int64_t
geti(const Json& j, const char* k, std::int64_t fb = 0)
{
  if (!j.is_object() || !j.contains(k) || !j[k].is_number()) {
    return fb;
  }
  return j[k].is_number_integer()
             ? j[k].get<std::int64_t>()
             : static_cast<std::int64_t>(std::llround(j[k].get<double>()));
}

double
rate_of(Rational r)
{
  return r.den > 0 ? static_cast<double>(r.num) / r.den : 24.0;
}

const Json*
segment_of(const Json& doc, const std::string& id, std::size_t* index)
{
  const auto& segs = doc["segments"];
  for (std::size_t i = 0; i < segs.size(); ++i) {
    if (jget<std::string>(segs[i], "id", "") == id) {
      *index = i;
      return &segs[i];
    }
  }
  return nullptr;
}

std::string
kind_word(AssetKind k)
{
  switch (k) {
  case AssetKind::Video:
    return "video";
  case AssetKind::Audio:
    return "audio";
  case AssetKind::RefMod:
    return "refmod";
  default:
    return "image";
  }
}

}  // namespace

// ---- the document --------------------------------------------------------

bool
Controller::is_plan(const project::Asset& a)
{
  return a.kind == AssetKind::Text &&
         std::ranges::find(a.tags, std::string(assist::kPlanTag)) !=
             a.tags.end();
}

Json
Controller::plan_summary(const project::Project& p, AssetId id) const
{
  const auto doc = plan_document_(p, id);
  if (!doc.ok()) {
    return Json();
  }
  // Nothing laid out: as it was made, its row alone.
  bool empty = true;
  for (const char* k : {"subjects", "actions", "camera", "lighting",
                        "dialogue", "foley", "ambience", "music",
                        "subtitles", "segments", "guides", "pins"}) {
    empty = empty && jget(*doc, k, Json::array()).empty();
  }
  // Its look: the first chosen take that is made.
  std::string take;
  for (const auto& s : (*doc)["segments"]) {
    const auto t = AssetId::parse(jget<std::string>(s, "take", ""));
    if (!t) {
      continue;
    }
    if (auto a = p.asset(*t); a.ok() && a->head > 0) {
      take = t->str();
      break;
    }
  }
  const std::int64_t frames = assist::plan_length(*doc);
  return {{"segments", (*doc)["segments"].size()},
          {"frames", frames},
          {"seconds", frames / rate_of(assist::plan_rate(*doc))},
          {"width", jget(*doc, "width", 960)},
          {"height", jget(*doc, "height", 544)},
          {"empty", empty},
          {"take", take}};
}

std::vector<AssetId>
Controller::plan_media_(const project::Project& p, AssetId id) const
{
  std::vector<AssetId> out;
  const auto doc = plan_document_(p, id);
  if (!doc.ok()) {
    return out;
  }
  for (const char* k : {"refs", "guides", "pins"}) {
    for (const auto& x : jget(*doc, k, Json::array())) {
      if (const auto a = AssetId::parse(jget<std::string>(x, "asset", ""))) {
        out.push_back(*a);
      }
    }
  }
  // The clip it was written from (Write Plan from Video): played in its
  // takes' place, so kept with it.
  if (const auto a = AssetId::parse(jget<std::string>(
          jget(*doc, "source", Json::object()), "asset", ""))) {
    out.push_back(*a);
  }
  return out;
}

void
Controller::file_plan_(project::Project& p, AssetId id)
{
  auto folders = p.folders();
  if (!folders.ok()) {
    return;
  }
  std::string folder;
  for (const auto& fo : *folders) {
    if (jget<std::string>(fo, "role", "") == kPlanFolderRole) {
      folder = jget<std::string>(fo, "id", "");
    }
  }
  if (folder.empty()) {
    folder = AssetId::make().str();
    folders->push_back({{"id", folder},
                        {"name", kPlanFolderName},
                        {"role", kPlanFolderRole}});
    if (!p.set_folders(*folders).ok()) {
      return;
    }
  }
  (void)p.set_asset_folder(id, folder);
}

Result<Json>
Controller::plan_document_(const project::Project& p, AssetId id) const
{
  VALTZ_ASSIGN(project::Asset a, p.asset(id));
  if (!is_plan(a)) {
    return make_error(Code::InvalidArgument, msg::kNotAPlan,
                      {{"name", a.name}});
  }
  VALTZ_ASSIGN(std::string text, p.read_text(id));
  Json d = Json::parse(text, nullptr, /*allow_exceptions=*/false);
  if (!d.is_object()) {
    return make_error(Code::InvalidArgument, msg::kNotAPlan,
                      {{"name", a.name}});
  }
  return assist::normalize_plan(std::move(d));
}

Status
Controller::plan_write_(project::Project& p, ProjectId pid, AssetId id,
                        const Json& doc)
{
  const Json was = plan_summary(p, id);
  VALTZ_TRY(p.update_text(id, to_text(doc, 1)));
  // A plan of the project's reads nothing of the scratch tray's: the
  // media in its row, its guides, its pins are the project's with it.
  if (auto a = p.asset(id); a.ok() && !is_scratch(*a)) {
    VALTZ_TRY(unscratch_chain_(p, pid, id, /*inputs_only=*/true));
  }
  post_("plan.changed", JobId{}, {{"project", pid}, {"plan", id.str()}});
  // Its tile says more than its page's words do: the list read again when
  // what it says changed, not at every edit.
  if (plan_summary(p, id) != was) {
    post_("assets.changed", JobId{},
          {{"project", pid}, {"asset", id}, {"reason", "plan"}});
  }
  return ok_status();
}

std::optional<assist::PlanModel>
Controller::plan_model_(const std::string& id) const
{
  const auto* m = _catalog.find(id);
  if (!m) {
    return std::nullopt;
  }
  const Json vp = jget(m->engine, "vpipe", Json::object());
  const Json grid = jget(vp, "frame_grid", Json::object());
  const Json defaults = jget(vp, "defaults", Json::object());
  const Json guide = jget(jget(vp, "continuation", Json::object()), "guide",
                          Json::object());
  assist::PlanModel pm;
  pm.id = id;
  pm.grid_step = std::max(1, jget(grid, "step", 1));
  pm.grid_offset = std::max(1, jget(grid, "offset", 1));
  pm.guide_frames = jget(guide, "frames", 0);
  pm.always_guided = pm.guide_frames > 0 && !jget(guide, "asked", false);
  pm.default_frames = jget(defaults, "frames", 0);
  pm.fps = jget(defaults, "fps", 24.0);
  const Json refs = jget(vp, "references", Json());
  pm.references =
      m->has(models::Capability::ReferenceToVideo) ||
      refs.is_object() || (refs.is_boolean() && refs.get<bool>());
  return pm;
}

std::string
Controller::plan_effective_model_(const Json& doc, std::size_t i) const
{
  const Json& s = doc["segments"][i];
  const std::string chosen = jget<std::string>(s, "model", "");
  if (!chosen.empty() && chosen != "auto") {
    return chosen;
  }
  // As generate_video's Auto: with references its video `edit` pick
  // (Ref2VA); else its `generate` pick (FL2VA) -- which continues a
  // take through its end, redoing its tail from the kept latents (its
  // head the take's at 28-36 dB). A take continued from its last
  // seconds as a reference, or from latents carried, is Ref2VA's.
  const auto models = [this](const std::string& id) {
    return plan_model_(id);
  };
  const std::string method =
      i > 0 ? jget<std::string>(jget(s, "continue", Json::object()),
                                "method", "")
            : "";
  const bool refs =
      !assist::segment_references(doc, jget<std::string>(s, "id", ""),
                                  models)
           .empty() ||
      method == "reference" || method == "latents";
  const std::string op = refs ? "edit" : "generate";
  for (const auto& a : auto_models()) {
    if (a.modality == "video" && a.op == op && !a.chosen.empty()) {
      return a.chosen;
    }
  }
  return "minimax-h3-fl2va";
}

Json
Controller::plan_resolved_(const Json& doc) const
{
  Json d = doc;
  auto& segs = d["segments"];
  for (std::size_t i = 0; i < segs.size(); ++i) {
    if (jget<std::string>(segs[i], "model", "").empty()) {
      segs[i]["model"] = plan_effective_model_(doc, i);
      segs[i]["auto"] = true;
    }
  }
  return d;
}

Result<Json>
Controller::plan_read_(ProjectId pid, AssetId id)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(id));
  VALTZ_ASSIGN(Json doc, plan_document_(*p, id));
  const auto models = [this](const std::string& m) {
    return plan_model_(m);
  };
  const Json resolved = plan_resolved_(doc);
  Json out = {{"plan", id.str()},
              {"name", a.name},
              {"scratch", is_scratch(a)},
              {"doc", doc},
              {"states", assist::plan_states(resolved, models)},
              {"shots", assist::plan_shots(doc)},
              {"length", assist::plan_length(doc)}};
  // Each segment's model as it would run (Auto's resolved).
  Json runs = Json::object();
  for (const auto& s : resolved["segments"]) {
    runs[jget<std::string>(s, "id", "")] =
        jget<std::string>(s, "model", "");
  }
  out["runs_on"] = std::move(runs);
  // Each segment's PREVIEW as Make would run it: its model and size.
  Json previews = Json::object();
  for (const auto& s : resolved["segments"]) {
    const Json pv = jget(s, "preview", Json::object());
    std::string m = jget<std::string>(pv, "model", "");
    if (m.empty()) {
      m = jget<std::string>(s, "model", "");
    }
    int align = 16;
    if (const auto* e = _catalog.find(m)) {
      align = std::max(16, jget(jget(e->engine, "vpipe", Json::object()),
                                "align", 16));
    }
    const auto [w, h] = assist::preview_size(jget(doc, "width", 960),
                                             jget(doc, "height", 544), align);
    previews[jget<std::string>(s, "id", "")] =
        {{"runs_on", m}, {"width", w}, {"height", h}};
  }
  out["previews"] = std::move(previews);
  // The models a segment may use: clip models that make its rate.
  const double fps = rate_of(assist::plan_rate(doc));
  Json offered = Json::array();
  for (const auto& m : _catalog.models()) {
    const bool clip = m.has(models::Capability::TextToVideo) ||
                      m.has(models::Capability::ReferenceToVideo);
    const Json vp = jget(m.engine, "vpipe", Json::object());
    if (!clip || vp.contains("shape") || vp.contains("task")) {
      continue;
    }
    const auto pm = plan_model_(m.id);
    if (!pm || std::abs(pm->fps - fps) > 0.01) {
      continue;
    }
    // How it continues a take: through its end (a guide redone) and,
    // where its guide is asked for, from its last seconds as a
    // reference or from the latents it kept; cleaned, FL2VA's.
    Json methods = Json::array();
    if (!pm->always_guided) {
      methods.push_back("reference");
      methods.push_back("latents");
    }
    if (pm->guide_frames > 0) {
      methods.push_back("through");
    }
    if (pm->always_guided) {
      methods.push_back("cleaned");
    }
    offered.push_back({{"id", m.id},
                       {"name", m.name},
                       {"ready", ready_(m)},
                       {"references", pm->references},
                       {"methods", std::move(methods)},
                       {"grid", {pm->grid_step, pm->grid_offset}},
                       {"guide", pm->guide_frames},
                       {"frames", pm->default_frames}});
  }
  out["models"] = std::move(offered);
  // Each take: made, being made, failed.
  Json takes = Json::object();
  bool running = false;
  for (const auto& s : doc["segments"]) {
    for (const auto& t : s["takes"]) {
      const std::string aid = jget<std::string>(t, "asset", "");
      const auto ta = AssetId::parse(aid);
      Json st = {{"state", "gone"}};
      if (ta) {
        if (auto x = p->asset(*ta); x.ok()) {
          st = {{"name", x->name},
                {"state", x->head > 0 ? "made" : "making"}};
          if (x->head > 0) {
            if (auto v = p->version(*ta); v.ok()) {
              st["frames"] = v->info.frame_count;
            }
          }
        }
      }
      if (const auto jid =
              JobId::parse(jget<std::string>(t, "job", ""))) {
        if (const auto r = _jobs.get(*jid)) {
          st["job"] = jid->str();
          if (r->state == JobState::Failed ||
              r->state == JobState::Cancelled) {
            st["state"] = "failed";
          } else if (r->state != JobState::Finished &&
                     st["state"] != "made") {
            st["state"] = "making";
            running = true;
          }
        }
      }
      if (jget(t, "preview", false)) {
        st["preview"] = true;
      }
      takes[aid] = std::move(st);
    }
  }
  out["takes"] = std::move(takes);
  Json held = Json::array();
  {
    std::lock_guard lk(_plan_mu);
    for (const auto& [j, hs] : _plan_held) {
      for (const auto& h : hs) {
        if (h.plan == id) {
          held.push_back(h.segment);
          running = true;
        }
      }
    }
  }
  out["held"] = std::move(held);
  out["running"] = running;
  out["pins_pictures"] = pins_pictures();
  out["video_attention"] = video_attention();
  return out;
}

// ---- a segment's prompt ---------------------------------------------------

Result<Json>
Controller::plan_build_prompt_(ProjectId pid, AssetId plan,
                               const std::string& seg, bool for_enhancer)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(Json doc, plan_document_(*p, plan));
  const auto models = [this](const std::string& m) {
    return plan_model_(m);
  };
  const Json resolved = plan_resolved_(doc);
  std::size_t i = 0;
  const Json* s = segment_of(resolved, seg, &i);
  if (!s) {
    return make_error(Code::InvalidArgument, msg::kPlanNothingThere,
                      {{"id", seg}});
  }
  const std::string model = jget<std::string>(*s, "model", "");
  const auto pm = plan_model_(model);
  const std::string method =
      jget<std::string>(jget(*s, "continue", Json::object()), "method", "");
  const bool continuing = i > 0 && !method.empty();
  const bool guided =
      continuing && pm && pm->guide_frames > 0 &&
      (pm->always_guided || method == "through" || method == "cleaned");
  std::vector<AssetId> refs;
  for (const auto& r : assist::segment_references(resolved, seg, models)) {
    if (const auto id = AssetId::parse(r)) {
      refs.push_back(*id);
    }
  }
  assist::SegmentNames names;
  names.guided = guided;
  names.references =
      pm && pm->references && (!refs.empty() || (continuing && !guided));
  if (names.references) {
    std::optional<AssetId> from;
    if (continuing && !guided) {
      from = AssetId::parse(jget<std::string>(
          resolved["segments"][i - 1], "take", ""));
    }
    VALTZ_ASSIGN(Json tags,
                 video_reference_tags(pid, model, refs, from, {}));
    for (const auto& r : refs) {
      names.refs[r.str()] = jget<std::string>(tags, r.str().c_str(), "");
    }
    if (continuing && !guided) {
      int clips = 0;
      int sounds = 0;
      for (const auto& r : refs) {
        if (auto x = p->asset(r); x.ok()) {
          clips += x->kind == AssetKind::Video;
          sounds += x->kind == AssetKind::Audio;
        }
      }
      names.continued =
          from ? jget<std::string>(tags, from->str().c_str(), "") : "";
      if (names.continued.empty()) {
        names.continued = std::format("<Video {}>", clips + 1);
      }
      names.continued_sound = std::format("<Audio {}>", sounds + 1);
    }
  }
  VALTZ_ASSIGN(assist::SegmentPrompt sp,
               assist::build_segment_prompt(resolved, seg, names, models));
  // As the enhancer is asked to write it up: told, not kept -- where its
  // raw words are as built (edited, they are the person's: those).
  if (for_enhancer) {
    const std::string raw = jget<std::string>(
        jget(*s, "prompt", Json::object()), "raw", "");
    if (raw == sp.text) {
      names.head_done = true;
      auto told = assist::build_segment_prompt(resolved, seg, names, models);
      if (told.ok()) {
        return Json{{"text", told->text}};
      }
    }
    return Json{{"text", raw}};
  }
  // The names its references go by, for the page to draw each as its
  // thumbnail: "<Picture 1>" -> the asset; the take continued too.
  Json prompt_names = Json::object();
  for (const auto& [asset, name] : names.refs) {
    if (!name.empty()) {
      prompt_names[name] = asset;
    }
  }
  if (!names.continued.empty() && i > 0) {
    const std::string before =
        jget<std::string>(resolved["segments"][i - 1], "take", "");
    if (!before.empty()) {
      prompt_names[names.continued] = before;
    }
  }
  auto undo = command_(pid, "plan.prompt", plan);
  VALTZ_ASSIGN(assist::PlanEdit e,
               assist::edit_plan(doc,
                                 {{"op", "set_prompt"},
                                  {"segment", seg},
                                  {"raw", sp.text},
                                  {"use", "raw"},
                                  {"names", prompt_names},
                                  {"shown", sp.text},
                                  {"built", sp.digest}},
                                 models));
  VALTZ_TRY(plan_write_(*p, pid, plan, e.doc));
  return Json{{"text", sp.text},
              {"clip_start", sp.clip_start},
              {"clip_frames", sp.clip_frames}};
}

// ---- a segment made --------------------------------------------------------

Result<std::optional<AssetId>>
Controller::plan_guide_window_(ProjectId pid, project::Project& p,
                               const Json& g, std::int64_t clip_start,
                               std::int64_t clip_frames, Rational rate,
                               bool sound, bool scratch)
{
  const auto src = AssetId::parse(jget<std::string>(g, "asset", ""));
  if (!src) {
    return std::optional<AssetId>{};
  }
  const std::int64_t g_start = geti(g, "start");
  const std::int64_t g_in = geti(g, "in");
  const std::int64_t g_out = geti(g, "out");
  // Its span over the clip's: the medium's frame g_in sits at g_start.
  const std::int64_t from = std::max(clip_start, g_start);
  const std::int64_t to =
      std::min(clip_start + clip_frames, g_start + (g_out - g_in));
  if (to <= from) {
    return std::optional<AssetId>{};
  }
  // Laid exactly over the clip: the medium itself.
  if (g_start == clip_start && g_in == 0 && !sound) {
    // A control is cut to the clip's length by the model's graph.
    return std::optional<AssetId>{*src};
  }
  // A window of its own: a hidden timeline whose frame 0 is the clip's.
  const double fps = rate_of(rate);
  const Rational wrate = sound ? Rational{1000, 1} : rate;
  auto units = [&](std::int64_t frames) {
    return sound ? static_cast<std::int64_t>(
                       std::llround(frames * 1000.0 / fps))
                 : frames;
  };
  const auto size = sound ? media::PixelSize{0, 0}
                          : media::PixelSize{jget(g, "width", 960),
                                             jget(g, "height", 544)};
  VALTZ_ASSIGN(AssetId win,
               new_composition_(pid, p, project::AssetClass::Composition,
                                size, wrate, "Plan guide", ""));
  VALTZ_TRY(p.update_asset(win, [&](project::Asset& x) {
    x.tags.push_back("hidden");
    x.timeline_frames = units(clip_frames);
    return ok_status();
  }));
  if (scratch) {
    // The take's, with it: the tray's until it is accepted.
    VALTZ_TRY(mark_scratch(pid, win, false));
  }
  VALTZ_ASSIGN(auto placed, instantiate(pid, *src, win, std::nullopt,
                                        units(from - clip_start), false));
  project::LayerTime t;
  t.in = g_in + (from - g_start);
  t.out = t.in + (to - from);
  if (sound) {
    t.in = units(t.in);
    t.out = units(t.out);
  }
  t.offset = units(from - clip_start);
  VALTZ_TRY(set_layer_time(pid, win, placed.second, t));
  return std::optional<AssetId>{win};
}

Result<Json>
Controller::plan_generate_(ProjectId pid, AssetId plan,
                           const std::string& seg, bool scratch,
                           const std::string& run, bool preview,
                           const std::string& run_on)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  auto undo = command_(pid, "plan.generate", plan);
  VALTZ_ASSIGN(project::Asset pa, p->asset(plan));
  VALTZ_ASSIGN(Json doc, plan_document_(*p, plan));
  const auto models = [this](const std::string& m) {
    return plan_model_(m);
  };
  Json resolved = plan_resolved_(doc);
  std::size_t i = 0;
  if (!segment_of(resolved, seg, &i)) {
    return make_error(Code::InvalidArgument, msg::kPlanNothingThere,
                      {{"id", seg}});
  }
  // A preview's model: its own, else the segment's.
  const Json pvc =
      jget(resolved["segments"][i], "preview", Json::object());
  const std::string model =
      preview && !jget<std::string>(pvc, "model", "").empty()
          ? jget<std::string>(pvc, "model", "")
          : jget<std::string>(resolved["segments"][i], "model", "");
  const auto pm = plan_model_(model);
  const Rational rate = assist::plan_rate(doc);
  const auto* entry = _catalog.find(model);
  if (!pm || !entry) {
    return make_error(Code::NotFound, msg::kUnknownModel,
                      {{"model", model}});
  }
  if (std::abs(pm->fps - rate_of(rate)) > 0.01) {
    return make_error(Code::InvalidArgument, msg::kPlanModelRate,
                      {{"model", entry->name},
                       {"model_fps", std::format("{:g}", pm->fps)},
                       {"fps", std::format("{:g}", rate_of(rate))}});
  }
  // Its prompt, built where it is not (or no longer) what it says.
  const Json states = assist::plan_states(resolved, models);
  const Json st = jget(states, seg.c_str(), Json::object());
  if (jget<std::string>(st, "prompt", "") != "built") {
    VALTZ_TRY(plan_build_prompt_(pid, plan, seg));
    VALTZ_ASSIGN(doc, plan_document_(*p, plan));
    resolved = plan_resolved_(doc);
  }
  const Json& s = resolved["segments"][i];
  const std::string text =
      jget<std::string>(jget(s, "prompt", Json::object()), "text", "");
  const Json cont = jget(s, "continue", Json::object());
  const std::string method = jget<std::string>(cont, "method", "");

  GenerateVideoRequest req;
  req.project = pid;
  req.model = model;
  req.prompt = text;
  const std::string named = jget<std::string>(s, "name", "");
  req.name = named.empty()
                 ? std::format("{} · Segment {}", pa.name, i + 1)
                 : std::format("{} · {}", pa.name, named);
  if (preview) {
    req.name += " · Preview";
  }
  req.width = jget(doc, "width", 960);
  req.height = jget(doc, "height", 544);
  // A preview: 384 on the short side, the plan's shape on the model's
  // grid; its own Favor, Custom and seed; one pass (no 2K refine).
  const Json& cfg = preview ? pvc : s;
  if (preview) {
    const int align = std::max(
        16, jget(jget(entry->engine, "vpipe", Json::object()), "align", 16));
    std::tie(req.width, req.height) =
        assist::preview_size(req.width, req.height, align);
    req.regenerate = false;
  }
  req.fps = rate_of(rate);
  req.frames = static_cast<std::int32_t>(geti(s, "end") - geti(s, "start"));
  req.preference = jget<std::string>(cfg, "preference",
                                     preview ? "speed" : "balanced");
  if (jget(cfg, "custom", false)) {
    req.tuning = jget(cfg, "tuning", Json::object());
    req.preference = "custom";
  }
  req.seed = geti(cfg, "seed", -1);
  if (!preview && s.contains("regenerate") && s["regenerate"].is_boolean()) {
    req.regenerate = s["regenerate"].get<bool>();
  }
  req.run_on = run_on;
  req.keep_latents = jget(s, "keep_latents", true);
  req.scratch = scratch;
  // A pseudo multi-segment: one pass, its chunks by its attention map
  // (its preview's too -- a look at the same clip, smaller).
  if (const Json a = jget(s, "attention", Json()); a.is_object()) {
    req.video_attention = a;
  }
  for (const auto& r : assist::segment_references(resolved, seg, models)) {
    if (const auto id = AssetId::parse(r)) {
      req.references.push_back(*id);
    }
  }
  std::string from;
  if (i > 0 && !method.empty()) {
    from = jget<std::string>(resolved["segments"][i - 1], "take", "");
    const auto fid = AssetId::parse(from);
    if (!fid) {
      return make_error(Code::InvalidArgument, msg::kPlanNoTakeBefore,
                        {{"n", std::to_string(i)}});
    }
    // The take before still being made: held until it lands.
    if (auto fa = p->asset(*fid); fa.ok() && fa->head == 0) {
      VALTZ_ASSIGN(Json now, plan_read_(pid, plan));
      const auto job = JobId::parse(jget<std::string>(
          jget(now["takes"], from.c_str(), Json::object()), "job", ""));
      if (job && jget<std::string>(jget(now["takes"], from.c_str(),
                                        Json::object()),
                                   "state", "") == "making") {
        std::lock_guard lk(_plan_mu);
        _plan_held[*job].push_back(
            {pid, plan, seg, scratch, run, preview, run_on});
        if (auto r = _plan_runs.find(run); r != _plan_runs.end()) {
          ++r->second.waiting;
        }
        post_("plan.changed", JobId{},
              {{"project", pid}, {"plan", plan.str()}});
        return Json{{"held", true}, {"after", job->str()}};
      }
      return make_error(Code::InvalidArgument, msg::kPlanNoTakeBefore,
                        {{"n", std::to_string(i)}});
    }
    req.continue_from = fid;
    req.tail_seconds = jget(cont, "seconds", 0.0);
    // Through its end: from the latents the take kept where they fit, else
    // its tail encoded (a pi-H3 DWD take keeps none, a preview is of
    // another size) -- `continue_latents` would refuse those. A preview of
    // a cleaned continuation is made uncleaned: a look.
    const bool cleaned = method == "cleaned" && !preview;
    req.continue_latents = method == "latents" || cleaned;
    req.continue_through = method == "through" || method == "cleaned";
    req.clean_guide = cleaned;
  }
  // Its guides over the clip's span: a sound it is made to, controls.
  const int guide = assist::segment_guide_frames(s, &*pm);
  const std::int64_t clip_start = geti(s, "start") - guide;
  const std::int64_t clip_frames = geti(s, "end") - clip_start;
  for (auto g : doc["guides"]) {
    const bool sound = jget<std::string>(g, "kind", "") == "sound";
    if (sound && req.continue_through) {
      continue;  // a continuation through its end keeps its own sound
    }
    g["width"] = req.width;
    g["height"] = req.height;
    VALTZ_ASSIGN(auto win, plan_guide_window_(pid, *p, g, clip_start,
                                              clip_frames, rate, sound,
                                              scratch));
    if (!win) {
      continue;
    }
    if (sound) {
      if (!req.audio_guide) {
        req.audio_guide = *win;
      }
    } else if (!req.control) {
      req.control = *win;
      req.control_strengths.push_back(jget(g, "strength", 1.0));
    } else {
      req.more_controls.push_back(*win);
      req.control_strengths.push_back(jget(g, "strength", 1.0));
    }
  }
  // The pictures pinned in its span: frames of what it makes, after the
  // tail it redoes.
  for (const auto& n : assist::segment_pins(resolved, seg)) {
    if (const auto a = AssetId::parse(jget<std::string>(n, "asset", ""))) {
      req.pins.push_back({*a, static_cast<std::int32_t>(geti(n, "frame")),
                          static_cast<std::int32_t>(geti(n, "steps"))});
    }
  }
  if (req.control_strengths.size() == 1 && req.more_controls.empty() &&
      req.control_strengths[0] == 1.0) {
    req.control_strengths.clear();
  }
  auto sent = generate_video(req);
  // Its model here as its configuration alone, no DiT chosen for it: the
  // one the segment before ran on, else the first here -- said -- rather
  // than refused segment by segment.
  std::string on_dit;
  if (!sent.ok() && sent.error().key == msg::kNeedsDit.key) {
    auto dits = dits_for_frame(_catalog, *_store, *entry);
    if (i > 0) {
      const Json& b = resolved["segments"][i - 1];
      const Json bt = jget(b, "custom", false)
                          ? jget(b, "tuning", Json::object())
                          : Json::object();
      std::ranges::stable_partition(dits, [&](const std::string& k) {
        return jget(bt, k.c_str(), false);
      });
    }
    if (!dits.empty()) {
      if (!req.tuning.is_object()) {
        req.tuning = Json::object();
      }
      req.tuning[dits.front()] = true;
      sent = generate_video(req);
      on_dit = dit_switch_label(dits.front());
    }
  }
  VALTZ_ASSIGN(JobId job, std::move(sent));
  const auto rec = _jobs.get(job);
  const std::string take = rec ? rec->asset.str() : std::string();
  VALTZ_ASSIGN(assist::PlanEdit e,
               assist::edit_plan(
                   doc,
                   {{"op", "add_take"},
                    {"segment", seg},
                    {"asset", take},
                    {"prompt", assist::text_digest(text)},
                    {"settings",
                     assist::segment_settings_digest(resolved, seg,
                                                     preview)},
                    {"from", from},
                    {"job", job.str()},
                    {"preview", preview}},
                   models));
  VALTZ_TRY(plan_write_(*p, pid, plan, e.doc));
  Json out = {{"job", job.str()}, {"asset", take}};
  if (!on_dit.empty()) {
    out["runs_on_dit"] = {{"model", entry->name}, {"dit", on_dit}};
  }
  return out;
}

// ---- put together ----------------------------------------------------------

bool
Controller::plan_scratch_(const project::Asset& plan, const Json& req)
{
  if (req.contains("scratch") && req["scratch"].is_boolean()) {
    return req["scratch"].get<bool>();
  }
  return is_scratch(plan) || jget<std::string>(req, "landing", "") == "tray";
}

Result<AssetId>
Controller::plan_assemble_(ProjectId pid, AssetId plan, const Json& landing,
                           std::optional<JobId> job)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset pa, p->asset(plan));
  VALTZ_ASSIGN(Json doc, plan_document_(*p, plan));
  const Json resolved = plan_resolved_(doc);
  const auto& segs = resolved["segments"];
  if (segs.empty()) {
    return make_error(Code::InvalidArgument, msg::kPlanNoSegments);
  }
  std::vector<AssetId> takes;
  for (std::size_t i = 0; i < segs.size(); ++i) {
    const auto t = AssetId::parse(jget<std::string>(segs[i], "take", ""));
    const bool made = t && [&] {
      auto ta = p->asset(*t);
      return ta.ok() && ta->head > 0;
    }();
    if (!made) {
      return make_error(Code::InvalidArgument, msg::kPlanNoTake,
                        {{"n", std::to_string(i + 1)}});
    }
    takes.push_back(*t);
  }
  auto undo = job ? join_(pid, *job) : command_(pid, "plan.assemble", plan);
  const Rational rate = assist::plan_rate(doc);
  VALTZ_ASSIGN(AssetId comp,
               new_composition_(pid, *p, project::AssetClass::Composition,
                                {jget(doc, "width", 960),
                                 jget(doc, "height", 544)},
                                rate, pa.name, ""));
  for (std::size_t i = 0; i < segs.size(); ++i) {
    const auto pm = plan_model_(jget<std::string>(segs[i], "model", ""));
    const int guide =
        assist::segment_guide_frames(segs[i], pm ? &*pm : nullptr);
    VALTZ_ASSIGN(auto placed,
                 instantiate(pid, takes[i], comp, std::nullopt,
                             geti(segs[i], "start"), false));
    // Its redone guide cut: the take before shows those frames.
    project::LayerTime t;
    t.in = guide;
    t.offset = geti(segs[i], "start");
    VALTZ_TRY(set_layer_time(pid, comp, placed.second, t));
    const std::string named = jget<std::string>(segs[i], "name", "");
    (void)rename_layer(pid, comp, placed.second,
                       named.empty() ? std::format("Segment {}", i + 1)
                                     : named);
  }
  VALTZ_TRY(p->update_asset(comp, [&](project::Asset& x) {
    // The blank it was made with goes; its length the plan's.
    std::erase_if(x.layers, [](const project::Layer& l) {
      return !l.source.has_value();
    });
    x.timeline_frames = assist::plan_length(doc);
    x.extra["plan"] = plan.str();
    return ok_status();
  }));
  const std::string where = jget<std::string>(landing, "landing", "");
  if (plan_scratch_(pa, landing)) {
    VALTZ_TRY(mark_scratch(pid, comp, true));
  } else {
    // The project's, and so are its takes -- one made on Gen too.
    VALTZ_TRY(unscratch_chain_(*p, pid, comp, /*inputs_only=*/true));
    if (where == "timeline") {
      const auto onto = AssetId::parse(jget<std::string>(landing, "onto", ""));
      (void)place_result(pid, comp, onto, std::nullopt,
                         geti(landing, "offset"), job);
    }
  }
  post_("assets.changed", JobId{}, {{"project", pid},
                                    {"asset", comp},
                                    {"reason", "added"}});
  post_("plan.assembled", job.value_or(JobId{}),
        {{"project", pid}, {"plan", plan.str()}, {"composition", comp}});
  return comp;
}

void
Controller::plan_job_finished_(JobId job, JobState st)
{
  // Segments held for this take: made now -- or, it failed, not at all.
  std::vector<PlanHeld> held;
  {
    std::lock_guard lk(_plan_mu);
    if (auto it = _plan_held.find(job); it != _plan_held.end()) {
      held = std::move(it->second);
      _plan_held.erase(it);
    }
  }
  for (const auto& h : held) {
    std::optional<JobId> made;
    Json said = {{"project", h.project}, {"plan", h.plan.str()}};
    if (st == JobState::Finished) {
      CoreWrites core;
      auto g = plan_generate_(h.project, h.plan, h.segment, h.scratch,
                              h.run, h.preview, h.run_on);
      if (g.ok()) {
        made = JobId::parse(jget<std::string>(*g, "job", ""));
        if (!made && jget(*g, "held", false)) {
          VALTZ_LOG_WARN("plan", "held again: {}", to_text(*g));
          continue;  // held again (its run counted it)
        }
      } else {
        VALTZ_LOG_WARN("plan", "a held segment not made: {}",
                       g.error().message);
        said["segment"] = h.segment;
        said["refused"] = message_fields(g.error());
      }
    }
    std::lock_guard lk(_plan_mu);
    if (auto r = _plan_runs.find(h.run); r != _plan_runs.end()) {
      --r->second.waiting;
      if (made) {
        r->second.jobs.insert(*made);
      } else {
        // The run cannot be put together: its segment was never made.
        r->second.jobs.insert(job);
        st = JobState::Failed;
      }
    }
    post_("plan.changed", JobId{}, std::move(said));
  }
  std::optional<PlanRun> done;
  bool failed = false;
  {
    std::lock_guard lk(_plan_mu);
    for (auto it = _plan_runs.begin(); it != _plan_runs.end(); ++it) {
      if (!it->second.jobs.contains(job)) {
        continue;
      }
      if (st != JobState::Finished) {
        failed = true;
        done = it->second;
        _plan_runs.erase(it);
        break;
      }
      it->second.jobs.erase(job);
      if (it->second.jobs.empty() && it->second.waiting == 0) {
        done = it->second;
        _plan_runs.erase(it);
      }
      break;
    }
  }
  if (!done) {
    return;
  }
  if (failed) {
    post_("plan.failed", job, {{"project", done->project},
                               {"plan", done->plan.str()}});
    return;
  }
  CoreWrites core;
  auto made = plan_assemble_(done->project, done->plan, done->landing, job);
  if (!made.ok()) {
    VALTZ_LOG_WARN("plan", "not put together: {}", made.error().message);
    post_("plan.failed", job, {{"project", done->project},
                               {"plan", done->plan.str()},
                               {"message", made.error().message}});
  }
}

void
Controller::plan_enhance_done_(JobId job, const std::string& words)
{
  PlanEnhanceJob e;
  {
    std::lock_guard lk(_plan_mu);
    auto it = _plan_enhances.find(job);
    if (it == _plan_enhances.end()) {
      return;
    }
    e = it->second;
    _plan_enhances.erase(it);
  }
  project::Project* p = project(e.project);
  if (!p) {
    return;
  }
  // Its words back in the model's names: the enhancer gives the row's
  // tags back.
  std::vector<std::pair<std::string, std::string>> names(e.names.begin(),
                                                          e.names.end());
  const std::string text = assist::retag(words, names);
  CoreWrites core;
  auto undo = command_(e.project, "plan.enhance", e.plan);
  auto doc = plan_document_(*p, e.plan);
  if (!doc.ok()) {
    return;
  }
  auto ed = assist::edit_plan(*doc,
                              {{"op", "set_prompt"},
                               {"segment", e.segment},
                               {"enhanced_text", text},
                               {"enhanced_from", e.from},
                               {"use", "enhanced"}},
                              {});
  if (ed.ok()) {
    (void)plan_write_(*p, e.project, e.plan, ed->doc);
  }
}

// ---- the one entry ---------------------------------------------------------

Result<Json>
Controller::plan_op(ProjectId pid, const Json& req)
{
  const std::string action = jget<std::string>(req, "action", "");
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  const auto models = [this](const std::string& m) {
    return plan_model_(m);
  };

  if (action == "create") {
    auto undo = command_(pid, "plan.create");
    const Json f = jget(req, "fps", Json::array({24, 1}));
    Rational fps{24, 1};
    if (f.is_array() && f.size() == 2) {
      fps = {f[0].get<std::int64_t>(), f[1].get<std::int64_t>()};
    } else if (f.is_number()) {
      fps = {std::llround(f.get<double>() * 1000), 1000};
    }
    Json doc = assist::new_plan(fps, jget(req, "width", 960),
                                jget(req, "height", 544));
    if (req.contains("refs") && req["refs"].is_array()) {
      Json row = Json::array();
      for (const auto& r : req["refs"]) {
        const auto id = AssetId::parse(r.is_string() ? r.get<std::string>()
                                                     : std::string());
        if (!id) {
          continue;
        }
        VALTZ_ASSIGN(project::Asset ra, p->asset(*id));
        row.push_back({{"asset", id->str()}, {"kind", kind_word(ra.kind)}});
      }
      doc["refs"] = std::move(row);
    }
    std::string name = jget<std::string>(req, "name", "");
    if (name.empty()) {
      name = "Multi-shot Plan";
    }
    VALTZ_ASSIGN(project::Asset made,
                 p->add_text(AssetId::make().str(),
                             to_text(assist::normalize_plan(doc), 1),
                             {assist::kPlanTag}));
    (void)p->rename_unique(made.id, name, 120);
    if (jget(req, "scratch", false)) {
      VALTZ_TRY(mark_scratch(pid, made.id, true));
    } else {
      VALTZ_TRY(unscratch_chain_(*p, pid, made.id, /*inputs_only=*/true));
      file_plan_(*p, made.id);
    }
    post_("assets.changed", JobId{}, {{"project", pid},
                                      {"asset", made.id},
                                      {"reason", "added"}});
    return plan_read_(pid, made.id);
  }
  if (action == "list") {
    VALTZ_ASSIGN(auto assets, p->assets());
    Json out = Json::array();
    for (const auto& a : assets) {
      if (!is_plan(a)) {
        continue;
      }
      auto d = plan_document_(*p, a.id);
      if (!d.ok()) {
        continue;
      }
      out.push_back({{"asset", a.id.str()},
                     {"name", a.name},
                     {"scratch", is_scratch(a)},
                     {"segments", (*d)["segments"].size()},
                     {"length", assist::plan_length(*d)}});
    }
    return Json{{"plans", std::move(out)}};
  }

  const auto plan = AssetId::parse(jget<std::string>(req, "plan", ""));
  if (!plan) {
    return make_error(Code::InvalidArgument, msg::kPlanNothingThere,
                      {{"id", jget<std::string>(req, "plan", "")}});
  }
  const std::string seg = jget<std::string>(req, "segment", "");

  if (action == "read") {
    return plan_read_(pid, *plan);
  }
  // Worked on outside Gen (`scratch` false): nothing there is the tray's
  // -- a plan begun on Gen is the project's from its first change.
  if (req.contains("scratch") && !jget(req, "scratch", true)) {
    VALTZ_ASSIGN(project::Asset pa, p->asset(*plan));
    if (is_scratch(pa)) {
      VALTZ_TRY(accept_scratch(pid, *plan));
    }
  }
  if (action == "edit") {
    auto undo = command_(pid, "plan.edit", *plan);
    VALTZ_ASSIGN(Json doc, plan_document_(*p, *plan));
    Json ops = req.contains("ops") && req["ops"].is_array()
                   ? req["ops"]
                   : Json::array({jget(req, "op", Json::object())});
    Json made = Json::array();
    for (auto op : ops) {
      // A row given by id: each asset's kind read here.
      if (jget<std::string>(op, "op", "") == "set" &&
          op.contains("fields") && op["fields"].contains("refs")) {
        Json row = Json::array();
        for (const auto& r : op["fields"]["refs"]) {
          const std::string s = r.is_string()
                                    ? r.get<std::string>()
                                    : jget<std::string>(r, "asset", "");
          const auto id = AssetId::parse(s);
          if (!id) {
            continue;
          }
          VALTZ_ASSIGN(project::Asset ra, p->asset(*id));
          row.push_back({{"asset", s}, {"kind", kind_word(ra.kind)}});
        }
        op["fields"]["refs"] = std::move(row);
      }
      // A guide's medium: its length in the plan's frames.
      if (jget<std::string>(op, "op", "") == "add_track" &&
          jget<std::string>(op, "group", "") == "guides" &&
          !op.contains("length")) {
        if (const auto ga =
                AssetId::parse(jget<std::string>(op, "asset", ""))) {
          if (auto v = p->version(*ga); v.ok()) {
            const double secs = v->info.duration.seconds();
            op["length"] = std::max<std::int64_t>(
                1, std::llround(secs * rate_of(assist::plan_rate(doc))));
          }
        }
      }
      // A pinned medium is a picture.
      if (const auto w = jget<std::string>(op, "op", "");
          (w == "add_pin" || w == "set_pin") && op.contains("asset")) {
        const auto na = AssetId::parse(jget<std::string>(op, "asset", ""));
        if (!na) {
          return make_error(Code::InvalidArgument, msg::kPlanNothingThere,
                            {{"id", jget<std::string>(op, "asset", "")}});
        }
        VALTZ_ASSIGN(project::Asset ia, p->asset(*na));
        if (ia.kind != AssetKind::Image) {
          return make_error(Code::InvalidArgument, msg::kPinNeedsPicture,
                            {{"name", ia.name}});
        }
      }
      VALTZ_ASSIGN(assist::PlanEdit e,
                   assist::edit_plan(std::move(doc), op,
                                     [&](const std::string& m) {
                                       // Auto's: what it would run.
                                       return plan_model_(
                                           m.empty() ? "minimax-h3-ref2va"
                                                     : m);
                                     }));
      doc = std::move(e.doc);
      made.push_back(e.made);
    }
    VALTZ_TRY(plan_write_(*p, pid, *plan, doc));
    VALTZ_ASSIGN(Json out, plan_read_(pid, *plan));
    out["made"] = std::move(made);
    return out;
  }
  if (action == "build_prompt") {
    VALTZ_ASSIGN(Json built, plan_build_prompt_(pid, *plan, seg));
    VALTZ_ASSIGN(Json out, plan_read_(pid, *plan));
    out["prompt"] = std::move(built);
    return out;
  }
  if (action == "enhance_prompt") {
    VALTZ_ASSIGN(Json doc, plan_document_(*p, *plan));
    Json resolved = plan_resolved_(doc);
    std::size_t i = 0;
    if (!segment_of(resolved, seg, &i)) {
      return make_error(Code::InvalidArgument, msg::kPlanNothingThere,
                        {{"id", seg}});
    }
    const Json st = jget(assist::plan_states(resolved, models), seg.c_str(),
                         Json::object());
    if (jget<std::string>(st, "prompt", "") != "built") {
      VALTZ_TRY(plan_build_prompt_(pid, *plan, seg));
      VALTZ_ASSIGN(doc, plan_document_(*p, *plan));
      resolved = plan_resolved_(doc);
    }
    const Json& s = resolved["segments"][i];
    EnhancePromptRequest er;
    // The raw words enhanced (not an enhanced prompt again).
    er.prompt = jget<std::string>(s["prompt"], "raw", "");
    er.target = "video";
    er.model = jget<std::string>(s, "model", "");
    er.project = pid;
    er.frames = static_cast<int>(geti(st, "clip_frames"));
    er.fps = rate_of(assist::plan_rate(doc));
    er.size = std::format("{}x{}", jget(doc, "width", 960),
                          jget(doc, "height", 544));
    PlanEnhanceJob pe{pid, *plan, seg,
                      jget<std::string>(s["prompt"], "built", ""), {},
                      assist::text_digest(er.prompt)};
    if (auto told = plan_build_prompt_(pid, *plan, seg, true); told.ok()) {
      er.prompt = jget<std::string>(*told, "text", er.prompt);
    }
    for (const auto& r : assist::segment_references(resolved, seg, models)) {
      if (const auto id = AssetId::parse(r)) {
        er.references.push_back(*id);
        er.row.push_back(*id);
      }
    }
    er.language = jget<std::string>(req, "language", "");
    // This segment's alone: which part of the plan it is.
    er.scope = assist::segment_scope(resolved, seg, models);
    // The take it continues: shown where it ends, as a clip continued in
    // the prompt row is -- read as a reference, or (a model without them)
    // told of. Redone on a model of references, it is none of them.
    const std::string method = jget<std::string>(
        jget(s, "continue", Json::object()), "method", "");
    if (i > 0 && !method.empty()) {
      const auto pm = plan_model_(er.model);
      const bool guided = geti(st, "guide") > 0;
      const auto take = AssetId::parse(jget<std::string>(
          resolved["segments"][i - 1], "take", ""));
      if (take && pm && (pm->always_guided || !guided)) {
        if (auto x = p->version(*take); x.ok()) {
          er.continue_from = *take;
          if (!guided) { er.row.push_back(*take); }
        }
      }
    }
    // The row's tags back to the names the built prompt gave them.
    if (!er.row.empty()) {
      auto tags = video_reference_tags(
          pid, er.model, er.references,
          er.row.size() > er.references.size() ? er.continue_from
                                               : std::nullopt,
          {});
      int img = 0;
      int vid = 0;
      int aud = 0;
      for (const auto& r : er.row) {
        auto x = p->asset(r);
        if (!x.ok() || !tags.ok()) {
          continue;
        }
        const std::string name =
            jget<std::string>(*tags, r.str().c_str(), "");
        const auto k = x->kind == AssetKind::Video   ? assist::RefKind::Video
                       : x->kind == AssetKind::Audio ? assist::RefKind::Audio
                                                     : assist::RefKind::Image;
        const int n = k == assist::RefKind::Video   ? vid++
                      : k == assist::RefKind::Audio ? aud++
                                                    : img++;
        pe.names[assist::ref_tag(k, n)] = name;
      }
    }
    VALTZ_ASSIGN(JobId job, enhance_prompt(std::move(er)));
    {
      std::lock_guard lk(_plan_mu);
      _plan_enhances[job] = std::move(pe);
    }
    return Json{{"job", job.str()}};
  }
  if (action == "generate") {
    // Make: as the segment's mode says (or `mode` given), where Make's
    // menu sends it (`run_on`).
    std::string mode = jget<std::string>(req, "mode", "");
    if (mode.empty()) {
      VALTZ_ASSIGN(Json d, plan_document_(*p, *plan));
      std::size_t at = 0;
      if (segment_of(d, seg, &at)) {
        mode = jget<std::string>(d["segments"][at], "mode", "full");
      }
    }
    VALTZ_ASSIGN(project::Asset pa, p->asset(*plan));
    return plan_generate_(pid, *plan, seg, plan_scratch_(pa, req), "",
                          mode == "preview",
                          jget<std::string>(req, "run_on", ""));
  }
  if (action == "assemble") {
    VALTZ_ASSIGN(AssetId comp, plan_assemble_(pid, *plan, req));
    return Json{{"composition", comp.str()}};
  }
  if (action == "start") {
    VALTZ_ASSIGN(Json doc, plan_document_(*p, *plan));
    if (doc["segments"].empty()) {
      return make_error(Code::InvalidArgument, msg::kPlanNoSegments);
    }
    auto undo = command_(pid, "plan.start", *plan);
    // Where it all goes, settled now: every take, then the timeline.
    VALTZ_ASSIGN(project::Asset pa, p->asset(*plan));
    Json landing = req;
    landing["scratch"] = plan_scratch_(pa, req);
    const bool scratch = landing["scratch"].get<bool>();
    // The run first: a segment held for the one before counts in it.
    const std::string run = AssetId::make().str();
    {
      std::lock_guard lk(_plan_mu);
      _plan_runs[run] = {pid, *plan, {}, landing, 0};
    }
    std::set<JobId> jobs;
    Json made = Json::array();
    const std::size_t n = doc["segments"].size();
    auto drop_run = [&] {
      std::lock_guard lk(_plan_mu);
      _plan_runs.erase(run);
    };
    for (std::size_t i = 0; i < n; ++i) {
      auto now = plan_read_(pid, *plan);
      if (!now.ok()) {
        drop_run();
        return now.error();
      }
      const Json& s = (*now)["doc"]["segments"][i];
      const std::string id = jget<std::string>(s, "id", "");
      const Json st = jget((*now)["states"], id.c_str(), Json::object());
      const std::string take = jget<std::string>(s, "take", "");
      const Json tk = jget((*now)["takes"], take.c_str(), Json::object());
      const std::string made_state = jget<std::string>(tk, "state", "");
      const bool current =
          !take.empty() && (made_state == "made" || made_state == "making") &&
          jget<std::string>(st, "generation", "") == "current" &&
          jget<std::string>(st, "continuation", "") != "stale";
      if (current) {
        if (made_state == "making") {
          if (const auto j =
                  JobId::parse(jget<std::string>(tk, "job", ""))) {
            jobs.insert(*j);
          }
        }
        continue;
      }
      auto g = plan_generate_(pid, *plan, id, scratch, run);
      if (!g.ok()) {
        drop_run();
        return g.error();
      }
      if (const auto j = JobId::parse(jget<std::string>(*g, "job", ""))) {
        jobs.insert(*j);
      }
      made.push_back(std::move(*g));
    }
    bool none = false;
    {
      std::lock_guard lk(_plan_mu);
      auto& r = _plan_runs[run];
      r.jobs.insert(jobs.begin(), jobs.end());
      none = r.jobs.empty() && r.waiting == 0;
      if (none) {
        _plan_runs.erase(run);
      }
    }
    if (none) {
      VALTZ_ASSIGN(AssetId comp, plan_assemble_(pid, *plan, landing));
      return Json{{"composition", comp.str()}, {"made", made}};
    }
    Json js = Json::array();
    for (const auto& j : jobs) {
      js.push_back(j.str());
    }
    return Json{{"run", run}, {"jobs", js}, {"made", made}};
  }
  return make_error(Code::InvalidArgument, msg::kPlanBadOp,
                    {{"op", action}});
}

// ---- the agent's tools (and MCP's) ----------------------------------------

namespace {

// What an agent is told of a plan: its read, the doc's prompts cut short
// (a built prompt is long; get_plan's segment shows it whole).
Json
told(Json r)
{
  r.erase("models");
  for (auto& s : r["doc"]["segments"]) {
    auto& p = s["prompt"];
    const std::string t = jget<std::string>(p, "text", "");
    if (t.size() > 600) {
      p["text"] = utf8_truncate(t, 600);
      p["cut"] = true;
    }
    // Its words once: the ones used (`text`) -- the other told by its
    // size.
    p["raw_bytes"] = jget<std::string>(p, "raw", "").size();
    p["enhanced_bytes"] = jget<std::string>(p, "enhanced_text", "").size();
    p.erase("shown");
    p.erase("raw");
    p.erase("enhanced_text");
  }
  return r;
}

}  // namespace

Result<Json>
Controller::AgentHost::t_create_plan(Session& s, Step&, const Json& args,
                                     std::vector<std::filesystem::path>&)
{
  Json req = {{"action", "create"},
              {"name", jget<std::string>(args, "name", "")},
              {"width", jget(args, "width", 960)},
              {"height", jget(args, "height", 544)}};
  if (args.contains("fps") && args["fps"].is_number()) {
    req["fps"] = args["fps"];
  }
  if (args.contains("references")) {
    req["refs"] = args["references"];
  }
  // Asked from Gen (its card says): the tray's, as what is made there.
  if (jget(s.render, "scratch", false)) {
    req["scratch"] = true;
  }
  VALTZ_ASSIGN(Json r, _c.plan_op(s.project, req));
  {
    std::lock_guard lk(s.mu);
    s.plan = jget<std::string>(r, "plan", "");
  }
  return told(std::move(r));
}

Result<Json>
Controller::AgentHost::t_get_plan(Session& s, Step&, const Json& args,
                                  std::vector<std::filesystem::path>&)
{
  const std::string plan = jget<std::string>(args, "plan", "");
  if (plan.empty()) {
    return _c.plan_op(s.project, {{"action", "list"}});
  }
  VALTZ_ASSIGN(Json r, _c.plan_op(s.project,
                                  {{"action", "read"}, {"plan", plan}}));
  return told(std::move(r));
}

Result<Json>
Controller::AgentHost::t_edit_plan(Session& s, Step&, const Json& args,
                                   std::vector<std::filesystem::path>&)
{
  Json ops = jget(args, "ops", Json::array());
  if (ops.is_object()) {
    ops = Json::array({ops});
  }
  VALTZ_ASSIGN(Json r, _c.plan_op(s.project,
                                  {{"action", "edit"},
                                   {"plan", jget<std::string>(args, "plan",
                                                              "")},
                                   {"ops", ops}}));
  return told(std::move(r));
}

Result<Json>
Controller::AgentHost::t_build_segment_prompt(
    Session& s, Step& step, const Json& args,
    std::vector<std::filesystem::path>& pics)
{
  Json a = args;
  a["do"] = "build";
  return t_plan_segment(s, step, a, pics);
}

Result<Json>
Controller::AgentHost::t_plan_segment(Session& s, Step& step,
                                      const Json& args,
                                      std::vector<std::filesystem::path>&)
{
  const std::string what = jget<std::string>(args, "do", "build");
  const std::string plan = jget<std::string>(args, "plan", "");
  const std::string seg = jget<std::string>(args, "segment", "");
  const std::string action = what == "enhance" ? "enhance_prompt"
                             : what == "make"  ? "generate"
                                               : "build_prompt";
  VALTZ_ASSIGN(Json r, _c.plan_op(s.project, {{"action", action},
                                              {"plan", plan},
                                              {"segment", seg}}));
  if (action == "build_prompt") {
    return Json{{"prompt", r["prompt"]},
                {"states", r["states"]},
                {"note", "built: edit_plan's set_prompt is not offered -- "
                         "change the blocks and build again, or enhance "
                         "it"}};
  }
  if (const auto job = JobId::parse(jget<std::string>(r, "job", ""))) {
    book_(s, step, *job);
  }
  if (jget(r, "held", false)) {
    r["note"] = "held until the take it continues from is made; "
                "get_plan says when it is under way";
  }
  return r;
}

Result<Json>
Controller::AgentHost::t_start_plan(Session& s, Step& step, const Json& args,
                                    std::vector<std::filesystem::path>&)
{
  Json req = {{"action", "start"},
              {"plan", jget<std::string>(args, "plan", "")},
              {"landing", jget<std::string>(args, "landing", "library")}};
  if (jget<std::string>(req, "landing", "") == "timeline") {
    if (auto comp = composition_(s, args); comp.ok()) {
      req["onto"] = comp->str();
    }
  }
  VALTZ_ASSIGN(Json r, _c.plan_op(s.project, req));
  for (const auto& j : jget(r, "jobs", Json::array())) {
    if (const auto job = JobId::parse(j.get<std::string>())) {
      book_(s, step, *job);
    }
  }
  r["note"] = r.contains("composition")
                  ? "every segment was made: put together at once"
                  : "its takes are being made in order; put together as "
                    "the last lands (get_plan, then get_composition)";
  return r;
}

}  // namespace valtz
