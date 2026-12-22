// The Multi-shot Planner's document (assist/shot-plan.h, DESIGN §4aa).

#include "valtz/assist/shot-plan.h"

#include "valtz/assist/assistant.h"
#include "valtz/assist/attention-map.h"
#include "valtz/base/hash.h"
#include "valtz/base/message.h"
#include "valtz/base/text.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <initializer_list>
#include <limits>
#include <set>

namespace valtz::assist {

namespace {

using I64 = std::int64_t;

I64
geti(const Json& j, const char* k, I64 fb = 0)
{
  if (!j.is_object()) {
    return fb;
  }
  const auto it = j.find(k);
  if (it == j.end()) {
    return fb;
  }
  if (it->is_number_integer()) {
    return it->get<I64>();
  }
  if (it->is_number()) {
    return static_cast<I64>(std::llround(it->get<double>()));
  }
  return fb;
}

std::string
gets(const Json& j, const char* k, const std::string& fb = "")
{
  return jget<std::string>(j, k, fb);
}

// An array member, by reference (jget copies), or an empty one.
const Json&
arr(const Json& j, const char* k)
{
  static const Json none = Json::array();
  if (!j.is_object()) {
    return none;
  }
  const auto it = j.find(k);
  return it != j.end() && it->is_array() ? *it : none;
}

const Json&
obj(const Json& j, const char* k)
{
  static const Json none = Json::object();
  if (!j.is_object()) {
    return none;
  }
  const auto it = j.find(k);
  return it != j.end() && it->is_object() ? *it : none;
}

Error
nothing_there(const std::string& id)
{
  return make_error(Code::InvalidArgument, msg::kPlanNothingThere,
                    {{"id", id}});
}

// What `op`'s `key` names is not there -- or it names nothing: the key
// itself said, so a model that wrote another can put it right ("The
// plan has no ." told it nothing).
Error
nothing_there(const Json& op, const char* key)
{
  const std::string id = gets(op, key);
  return id.empty() ? make_error(Code::InvalidArgument, msg::kPlanNeeds,
                                 {{"key", key}})
                    : nothing_there(id);
}

std::string
fresh_id(Json& doc, const char* prefix)
{
  const I64 n = std::max<I64>(1, geti(doc, "next", 1));
  doc["next"] = n + 1;
  return std::format("{}{}", prefix, n);
}

double
fps_of(const Json& doc)
{
  const Rational r = plan_rate(doc);
  return r.den > 0 && r.num > 0 ? static_cast<double>(r.num) / r.den : 24.0;
}

// Blocks sorted by start, each at least a frame long.
void
sort_blocks(Json& blocks)
{
  if (!blocks.is_array()) {
    blocks = Json::array();
    return;
  }
  for (auto& b : blocks) {
    const I64 s = std::max<I64>(0, geti(b, "start"));
    b["start"] = s;
    b["end"] = std::max(s + 1, geti(b, "end", s + 1));
  }
  std::stable_sort(blocks.begin(), blocks.end(),
                   [](const Json& a, const Json& b) {
                     return geti(a, "start") < geti(b, "start");
                   });
}

// One track's blocks, no two over each other: a later block starts where
// the one before ends (its length kept: what was written as it was).
void
keep_apart(Json& blocks)
{
  I64 at = 0;
  for (auto& b : blocks) {
    const I64 s = geti(b, "start");
    const I64 len = geti(b, "end") - s;
    if (s < at) {
      b["start"] = at;
      b["end"] = at + len;
    }
    at = geti(b, "end");
  }
}

// The tracks that are ONE track each, their blocks in sequence -- one
// made longer or taken out moves those after it -- by the name an op gives
// them, and their blocks' id prefix. Dialogue to music are the plan's
// SOUND; SUBTITLES (a plan written from a clip: the words burned into it,
// where they show) are told to no model -- a remake's are its own.
struct Sequence {
  const char* track;
  const char* prefix;
};
constexpr std::array<Sequence, 8> kSequences = {{
    {"actions", "a"}, {"camera", "c"}, {"lighting", "l"},
    {"dialogue", "d"}, {"foley", "f"}, {"ambience", "e"}, {"music", "m"},
    {"subtitles", "t"}}};

const Sequence*
sequence_of(std::string_view track)
{
  for (const auto& q : kSequences) {
    if (track == q.track) {
      return &q;
    }
  }
  return nullptr;
}

const char*
block_prefix(std::string_view track)
{
  const auto* q = sequence_of(track);
  return q ? q->prefix : "b";
}

// Where a block is: its track's array, its place there, and what kind of
// track it is (a Sequence's, or a subject's id).
struct BlockAt {
  Json*       blocks = nullptr;
  std::size_t index = 0;
  std::string track;  // a Sequence's, or a subject track's id
  bool        sequence = false;  // a Sequence: shifts follow
};

std::optional<BlockAt>
find_block(Json& doc, const std::string& id)
{
  auto look = [&](Json& blocks, const std::string& track,
                  bool seq) -> std::optional<BlockAt> {
    for (std::size_t i = 0; i < blocks.size(); ++i) {
      if (gets(blocks[i], "id") == id) {
        return BlockAt{&blocks, i, track, seq};
      }
    }
    return std::nullopt;
  };
  for (const auto& q : kSequences) {
    if (auto b = look(doc[q.track], q.track, true)) {
      return b;
    }
  }
  for (auto& t : doc["subjects"]) {
    if (auto b = look(t["blocks"], gets(t, "id"), false)) {
      return b;
    }
  }
  return std::nullopt;
}

Json*
find_track(Json& doc, const std::string& id, std::string* group)
{
  for (const char* g : {"subjects", "guides"}) {
    for (auto& t : doc[g]) {
      if (gets(t, "id") == id) {
        if (group) {
          *group = g;
        }
        return &t;
      }
    }
  }
  return nullptr;
}

Json*
find_segment(Json& doc, const std::string& id, std::size_t* index = nullptr)
{
  auto& segs = doc["segments"];
  for (std::size_t i = 0; i < segs.size(); ++i) {
    if (gets(segs[i], "id") == id) {
      if (index) {
        *index = i;
      }
      return &segs[i];
    }
  }
  return nullptr;
}

const Json*
find_segment(const Json& doc, const std::string& id,
             std::size_t* index = nullptr)
{
  const auto& segs = doc["segments"];
  for (std::size_t i = 0; i < segs.size(); ++i) {
    if (gets(segs[i], "id") == id) {
      if (index) {
        *index = i;
      }
      return &segs[i];
    }
  }
  return nullptr;
}

// Segments laid end to end from 0, in order, each its own length.
void
lay_segments(Json& segs)
{
  I64 at = 0;
  for (auto& s : segs) {
    const I64 len =
        std::max<I64>(1, geti(s, "end", 1) - geti(s, "start", 0));
    s["start"] = at;
    s["end"] = at + len;
    at += len;
  }
}

// What a subject's blocks do as the actions before them shift: those
// from `at` on move by `delta`, one across it grows or shrinks.
void
ripple_subjects(Json& doc, I64 at, I64 delta)
{
  if (delta == 0) {
    return;
  }
  // Time inserted at `at` (delta > 0), or [at + delta, at) taken out.
  auto start_of = [&](I64 x) {
    if (x >= at) {
      return std::max<I64>(0, x + delta);
    }
    return delta < 0 && x >= at + delta ? std::max<I64>(0, at + delta) : x;
  };
  auto end_of = [&](I64 x) {
    if (x > at) {
      return std::max<I64>(0, x + delta);
    }
    return delta < 0 && x > at + delta ? std::max<I64>(0, at + delta) : x;
  };
  for (auto& t : doc["subjects"]) {
    Json kept = Json::array();
    for (auto& b : t["blocks"]) {
      const I64 s = start_of(geti(b, "start"));
      const I64 e = end_of(geti(b, "end"));
      if (e > s) {
        b["start"] = s;
        b["end"] = e;
        kept.push_back(b);
      }
    }
    t["blocks"] = std::move(kept);
    sort_blocks(t["blocks"]);
    keep_apart(t["blocks"]);
  }
}

// The blocks of a sequence track from `from` on moved by `delta` (and,
// rippling, the subjects' from frame `at`).
void
shift_after(Json& doc, Json& blocks, std::size_t from, I64 delta, I64 at,
            bool actions)
{
  for (std::size_t i = from; i < blocks.size(); ++i) {
    const I64 s = geti(blocks[i], "start");
    const I64 len = std::max<I64>(1, geti(blocks[i], "end") - s);
    const I64 ns = std::max<I64>(0, s + delta);
    blocks[i]["start"] = ns;
    blocks[i]["end"] = ns + len;
  }
  if (actions && jget(doc, "ripple", false)) {
    ripple_subjects(doc, at, delta);
  }
}

I64
seconds_frames(const Json& doc, double s)
{
  return std::max<I64>(1, std::llround(s * fps_of(doc)));
}

std::optional<PlanModel>
model_of(const Json& seg, const PlanModels& models)
{
  if (!models) {
    return std::nullopt;
  }
  return models(gets(seg, "model"));
}

// A segment snapped to its model, its length otherwise as it is.
void
snap(Json& seg, const PlanModels& models)
{
  const auto m = model_of(seg, models);
  if (!m) {
    return;
  }
  const int guide = segment_guide_frames(seg, &*m);
  const I64 len = geti(seg, "end") - geti(seg, "start");
  seg["end"] = geti(seg, "start") + snap_segment(len, *m, guide);
}

}  // namespace

// ---- the document --------------------------------------------------------

Json
new_plan(Rational fps, int width, int height)
{
  Json d = {{"valtz_plan", kPlanFormat},
            {"fps", Json::array({fps.num > 0 ? fps.num : 24,
                                 fps.den > 0 ? fps.den : 1})},
            {"width", width > 0 ? width : 960},
            {"height", height > 0 ? height : 544},
            {"refs", Json::array()},
            {"ripple", false},
            {"subjects", Json::array()},
            {"actions", Json::array()},
            {"camera", Json::array()},
            {"lighting", Json::array()},
            {"dialogue", Json::array()},
            {"foley", Json::array()},
            {"ambience", Json::array()},
            {"music", Json::array()},
            {"subtitles", Json::array()},
            {"segments", Json::array()},
            {"guides", Json::array()},
            {"pins", Json::array()},
            {"next", 1}};
  return d;
}

Rational
plan_rate(const Json& doc)
{
  const Json f = arr(doc, "fps");
  if (f.is_array() && f.size() == 2 && f[0].is_number() &&
      f[1].is_number()) {
    const I64 n = f[0].get<I64>();
    const I64 d = f[1].get<I64>();
    if (n > 0 && d > 0) {
      return {n, d};
    }
  }
  if (f.is_number() && f.get<double>() > 0) {
    return {std::llround(f.get<double>() * 1000), 1000};
  }
  return {24, 1};
}

namespace {

// A segment's prompt: its RAW words (built, or edited by hand), the
// ENHANCED words made from them, which of the two is USED -- `text`,
// what generates, is that one -- and the NAMES its references go by
// ("<Picture 1>": an asset). A prompt from before kept `text` and
// `enhanced` alone.
Json
settled_prompt(Json p)
{
  if (!p.contains("raw")) {
    const bool enhanced = jget(p, "enhanced", false);
    p["raw"] = enhanced ? "" : gets(p, "text");
    p["enhanced_text"] = enhanced ? gets(p, "text") : "";
    p["use"] = enhanced ? "enhanced" : "raw";
  }
  const std::string raw = gets(p, "raw");
  const std::string enh = gets(p, "enhanced_text");
  const bool use_enh = gets(p, "use") == "enhanced" && !enh.empty();
  Json names = Json::object();
  if (auto n = p.find("names"); n != p.end() && n->is_object()) {
    for (const auto& [k, v] : n->items()) {
      if (v.is_string()) {
        names[k] = v;
      }
    }
  }
  return Json{{"raw", raw},
              {"enhanced_text", enh},
              {"enhanced_from", gets(p, "enhanced_from")},
              {"use", use_enh ? "enhanced" : "raw"},
              {"text", use_enh ? enh : raw},
              {"enhanced", use_enh},
              {"names", std::move(names)},
              {"shown", gets(p, "shown")},
              {"built", gets(p, "built")},
              {"from", gets(p, "from")}};
}

} // namespace

Json
normalize_plan(Json doc)
{
  if (!doc.is_object()) {
    doc = Json::object();
  }
  doc["valtz_plan"] = kPlanFormat;
  const Rational r = plan_rate(doc);
  doc["fps"] = Json::array({r.num, r.den});
  doc["width"] = std::max<I64>(16, geti(doc, "width", 960));
  doc["height"] = std::max<I64>(16, geti(doc, "height", 544));
  doc["name"] = gets(doc, "name");
  // A plan from before its sound had tracks (2026-12-15): its soundscape
  // and its music, words for the whole, each a block over the whole.
  const std::string old_soundscape = gets(doc, "soundscape");
  const std::string old_music = gets(doc, "music");
  doc.erase("soundscape");
  doc["ripple"] = jget(doc, "ripple", false);
  doc["next"] = std::max<I64>(1, geti(doc, "next", 1));
  for (const char* k :
       {"refs", "subjects", "actions", "camera", "lighting", "dialogue",
        "foley", "ambience", "music", "subtitles", "segments", "guides",
        "pins"}) {
    if (!doc[k].is_array()) {
      doc[k] = Json::array();
    }
  }
  for (const auto& [track, words] :
       {std::pair{"ambience", old_soundscape}, {"music", old_music}}) {
    if (!one_line(words).empty() && doc[track].empty()) {
      const I64 end = std::max(plan_length(doc), seconds_frames(doc, 2));
      doc[track].push_back({{"text", words}, {"start", 0}, {"end", end}});
    }
  }
  // The row: {"asset", "kind"}, an asset once.
  {
    Json row = Json::array();
    std::set<std::string> seen;
    for (auto& r : doc["refs"]) {
      Json e = r.is_string() ? Json{{"asset", r.get<std::string>()}} : r;
      const std::string a = gets(e, "asset");
      if (a.empty() || !seen.insert(a).second) {
        continue;
      }
      row.push_back({{"asset", a}, {"kind", gets(e, "kind")}});
    }
    doc["refs"] = std::move(row);
  }
  auto ids = [&](Json& blocks, const char* prefix) {
    for (auto& b : blocks) {
      if (gets(b, "id").empty()) {
        b["id"] = fresh_id(doc, prefix);
      }
      b["text"] = gets(b, "text");
    }
  };
  for (auto& t : doc["subjects"]) {
    if (gets(t, "id").empty()) {
      t["id"] = fresh_id(doc, "s");
    }
    t["name"] = gets(t, "name");
    t["kind"] = gets(t, "kind") == "environment" ? "environment" : "subject";
    if (!t["blocks"].is_array()) {
      t["blocks"] = Json::array();
    }
    ids(t["blocks"], "b");
    sort_blocks(t["blocks"]);
    keep_apart(t["blocks"]);
  }
  for (const auto& q : kSequences) {
    ids(doc[q.track], q.prefix);
    sort_blocks(doc[q.track]);
    keep_apart(doc[q.track]);
  }
  for (auto& a : doc["actions"]) {
    a["shot"] = gets(a, "shot") == "append" ? "append" : "new";
  }
  for (auto& s : doc["segments"]) {
    if (gets(s, "id").empty()) {
      s["id"] = fresh_id(doc, "g");
    }
    s["model"] = gets(s, "model");
    // Its name, the person's ("" its number: "Segment 2").
    s["name"] = gets(s, "name");
    s["preference"] = gets(s, "preference", "balanced");
    s["custom"] = jget(s, "custom", false);
    if (!s["tuning"].is_object()) {
      s["tuning"] = Json::object();
    }
    s["seed"] = geti(s, "seed", -1);
    // Which of its two settings Make uses: the segment's own ("full") or
    // its PREVIEW's -- a quick look at 384 on the short side, Fast and
    // its own Custom by default, its model "" the segment's.
    s["mode"] = gets(s, "mode") == "preview" ? "preview" : "full";
    {
      const Json pv = obj(s, "preview");
      Json t = obj(pv, "tuning");
      s["preview"] = {{"model", gets(pv, "model")},
                      {"preference", gets(pv, "preference", "speed")},
                      {"custom", jget(pv, "custom", false)},
                      {"tuning", std::move(t)},
                      {"seed", geti(pv, "seed", -1)}};
    }
    Json c = obj(s, "continue");
    const std::string m = gets(c, "method");
    const bool known = m == "reference" || m == "latents" ||
                       m == "through" || m == "cleaned";
    s["continue"] = {{"method", known ? m : ""},
                     {"seconds", std::max(0.0, jget(c, "seconds", 0.0))}};
    // Its latents kept for the next to continue from (the planner's
    // default; the person may turn it off).
    s["keep_latents"] = jget(s, "keep_latents", true);
    s["prompt"] = settled_prompt(obj(s, "prompt"));
    if (!s["takes"].is_array()) {
      s["takes"] = Json::array();
    }
    s["take"] = gets(s, "take");
  }
  lay_segments(doc["segments"]);
  // The first segment continues nothing.
  if (!doc["segments"].empty()) {
    doc["segments"][0]["continue"]["method"] = "";
  }
  // A segment the next continues from its latents keeps them, whatever
  // was asked: a take without them could not be continued so.
  for (std::size_t i = 1; i < doc["segments"].size(); ++i) {
    const std::string m =
        gets(doc["segments"][i]["continue"], "method");
    if (m == "latents" || m == "through" || m == "cleaned") {
      doc["segments"][i - 1]["keep_latents"] = true;
    }
  }
  for (auto& g : doc["guides"]) {
    if (gets(g, "id").empty()) {
      g["id"] = fresh_id(doc, "u");
    }
    g["name"] = gets(g, "name");
    g["kind"] = gets(g, "kind", "sound");
    g["asset"] = gets(g, "asset");
    const I64 len = std::max<I64>(1, geti(g, "length", 1));
    g["length"] = len;
    const I64 in = std::clamp<I64>(geti(g, "in", 0), 0, len - 1);
    g["in"] = in;
    g["out"] = std::clamp<I64>(geti(g, "out", len), in + 1, len);
    g["start"] = std::max<I64>(0, geti(g, "start", 0));
    g["strength"] = std::clamp(jget(g, "strength", 1.0), 0.0, 2.0);
  }
  // The pinned pictures, by frame, one a frame (a later one moved on to
  // the next that is free).
  {
    Json pins = Json::array();
    for (auto& n : doc["pins"]) {
      if (gets(n, "asset").empty()) {
        continue;
      }
      const std::string id = gets(n, "id");
      pins.push_back({{"id", id.empty() ? fresh_id(doc, "n") : id},
                      {"asset", gets(n, "asset")},
                      {"start", std::max<I64>(0, geti(n, "start"))},
                      {"steps", std::max<I64>(0, geti(n, "steps"))},
                      {"reference", jget(n, "reference", true)}});
    }
    std::stable_sort(pins.begin(), pins.end(),
                     [](const Json& a, const Json& b) {
                       return geti(a, "start") < geti(b, "start");
                     });
    I64 free = 0;
    for (auto& n : pins) {
      n["start"] = std::max(free, geti(n, "start"));
      free = geti(n, "start") + 1;
      // Read as a reference: in the row, which names it.
      if (jget(n, "reference", true) &&
          std::ranges::none_of(doc["refs"], [&](const Json& r) {
            return gets(r, "asset") == gets(n, "asset");
          })) {
        doc["refs"].push_back({{"asset", gets(n, "asset")},
                               {"kind", "image"}});
      }
    }
    doc["pins"] = std::move(pins);
  }
  return doc;
}

I64
plan_length(const Json& doc)
{
  const auto& segs = arr(doc, "segments");
  if (!segs.empty()) {
    return geti(segs.back(), "end");
  }
  I64 end = 0;
  for (const auto& q : kSequences) {
    for (const auto& b : jget(doc, q.track, Json::array())) {
      end = std::max(end, geti(b, "end"));
    }
  }
  return end;
}

Json
plan_shots(const Json& doc)
{
  Json shots = Json::array();
  for (const auto& a : arr(doc, "actions")) {
    const bool append = gets(a, "shot") == "append" && !shots.empty();
    if (!append) {
      shots.push_back({{"id", std::format("shot{}", shots.size() + 1)},
                       {"start", geti(a, "start")},
                       {"end", geti(a, "end")},
                       {"actions", Json::array()}});
    }
    auto& s = shots.back();
    s["end"] = std::max(geti(s, "end"), geti(a, "end"));
    s["actions"].push_back(gets(a, "id"));
  }
  return shots;
}

int
segment_guide_frames(const Json& segment, const PlanModel* model)
{
  const std::string m = gets(obj(segment, "continue"),
                             "method");
  if (model == nullptr || m.empty() ||
      (!model->always_guided && m != "through" && m != "cleaned")) {
    return 0;
  }
  return model->guide_frames;
}

I64
snap_segment(I64 frames, const PlanModel& m, int guide)
{
  const I64 step = std::max(1, m.grid_step);
  const I64 off = std::max(1, m.grid_offset);
  const I64 all = std::max<I64>(1, frames) + guide;
  // The nearest k with off + k*step - guide >= 1.
  const I64 lowest_k = std::max<I64>(
      0, (guide + 1 - off + step - 1) / step);
  const double k = static_cast<double>(all - off) / step;
  I64 best = std::max<I64>(lowest_k, std::llround(k));
  return off + best * step - guide;
}

// ---- edits ---------------------------------------------------------------

Result<PlanEdit>
edit_plan(Json doc, const Json& op, const PlanModels& models)
{
  doc = normalize_plan(std::move(doc));
  const I64 before = plan_length(doc);
  PlanEdit out;
  const std::string what = gets(op, "op");
  const I64 two_s = seconds_frames(doc, 2.0);

  if (what == "set") {
    const Json f = obj(op, "fields");
    // Its sound is tracks (since 2026-12-15): an agent or a client that
    // sets the old fields is told where they went.
    for (const char* k : {"soundscape", "music"}) {
      if (f.contains(k)) {
        return make_error(Code::InvalidArgument, std::format(
            "a plan's {0} is a track now: add_block {{track: \"{1}\", "
            "start, end, text}}",
            k, std::string_view(k) == "music" ? "music" : "ambience"));
      }
    }
    if (f.contains("name")) {
      doc["name"] = gets(f, "name");
    }
    for (const char* k : {"width", "height"}) {
      if (f.contains(k)) {
        doc[k] = geti(f, k);
      }
    }
    if (f.contains("ripple")) {
      doc["ripple"] = jget(f, "ripple", false);
    }
    if (f.contains("fps")) {
      doc["fps"] = f["fps"];
    }
    if (f.contains("refs")) {
      doc["refs"] = f["refs"];
    }
  } else if (what == "add_track") {
    const std::string group = gets(op, "group");
    if (group == "subjects") {
      const std::string id = fresh_id(doc, "s");
      const std::string kind = gets(op, "kind", "subject");
      Json t = {{"id", id},
                {"name", gets(op, "name")},
                {"kind", kind},
                {"blocks", Json::array()}};
      // A subject is there for the whole plan, until cut.
      const I64 len =
          std::max(plan_length(doc), seconds_frames(doc, 5.0));
      t["blocks"].push_back({{"id", fresh_id(doc, "b")},
                             {"start", 0},
                             {"end", len},
                             {"text", gets(op, "text")}});
      doc["subjects"].push_back(std::move(t));
      out.made = id;
    } else if (group == "guides") {
      const std::string id = fresh_id(doc, "u");
      const I64 len = std::max<I64>(1, geti(op, "length", two_s));
      doc["guides"].push_back({{"id", id},
                               {"name", gets(op, "name")},
                               {"kind", gets(op, "kind", "sound")},
                               {"asset", gets(op, "asset")},
                               {"length", len},
                               {"in", 0},
                               {"out", len},
                               {"start", std::max<I64>(0,
                                                       geti(op, "start"))},
                               {"strength", jget(op, "strength", 1.0)}});
      out.made = id;
    } else {
      return make_error(Code::InvalidArgument, msg::kPlanBadOp,
                        {{"op", what + " " + group}});
    }
  } else if (what == "set_track") {
    std::string group;
    Json* t = find_track(doc, gets(op, "track"), &group);
    if (!t) {
      return nothing_there(op, "track");
    }
    for (const char* k : {"name", "kind", "asset"}) {
      if (op.contains(k)) {
        (*t)[k] = gets(op, k);
      }
    }
    for (const char* k : {"start", "in", "out", "length"}) {
      if (op.contains(k) && group == "guides") {
        (*t)[k] = geti(op, k);
      }
    }
    if (op.contains("strength")) {
      (*t)["strength"] = jget(op, "strength", 1.0);
    }
  } else if (what == "remove_track") {
    for (const char* g : {"subjects", "guides"}) {
      auto& arr = doc[g];
      for (std::size_t i = 0; i < arr.size(); ++i) {
        if (gets(arr[i], "id") == gets(op, "track")) {
          arr.erase(arr.begin() + static_cast<std::ptrdiff_t>(i));
          return PlanEdit{normalize_plan(std::move(doc)), ""};
        }
      }
    }
    return nothing_there(op, "track");
  } else if (what == "add_pin") {
    if (gets(op, "asset").empty()) {
      return nothing_there(op, "asset");
    }
    const std::string id = fresh_id(doc, "n");
    doc["pins"].push_back({{"id", id},
                           {"asset", gets(op, "asset")},
                           {"start", geti(op, "start")},
                           {"steps", geti(op, "steps")},
                           {"reference", jget(op, "reference", true)}});
    out.made = id;
  } else if (what == "set_pin" || what == "remove_pin") {
    auto& pins = doc["pins"];
    const auto it = std::find_if(pins.begin(), pins.end(),
                                 [&](const Json& n) {
                                   return gets(n, "id") == gets(op, "pin");
                                 });
    if (it == pins.end()) {
      return nothing_there(op, "pin");
    }
    if (what == "remove_pin") {
      pins.erase(it);
    } else {
      if (op.contains("asset")) {
        (*it)["asset"] = gets(op, "asset");
      }
      for (const char* k : {"start", "steps"}) {
        if (op.contains(k)) {
          (*it)[k] = geti(op, k);
        }
      }
      if (op.contains("reference")) {
        (*it)["reference"] = jget(op, "reference", true);
      }
    }
  } else if (what == "add_block") {
    std::string track = gets(op, "track");
    // One of the tracks that are a track alone, named as a group
    // (a planner wrote {"group": "actions"}): read as the track.
    if (const std::string g = gets(op, "group");
        track.empty() && sequence_of(g)) {
      track = g;
    }
    std::optional<BlockAt> after;
    if (op.contains("after")) {
      after = find_block(doc, gets(op, "after"));
      if (!after) {
        return nothing_there(op, "after");
      }
      track = after->track;
    }
    Json* blocks = nullptr;
    bool seq = false;
    if (sequence_of(track)) {
      blocks = &doc[track];
      seq = true;
    } else if (Json* t = find_track(doc, track, nullptr);
               t && t->contains("blocks")) {
      blocks = &(*t)["blocks"];
    } else {
      return track.empty() ? nothing_there(op, "track")
                           : nothing_there(track);
    }
    const std::string id =
        fresh_id(doc, block_prefix(track));
    Json b = {{"id", id}, {"text", gets(op, "text")}};
    if (track == "actions") {
      b["shot"] = gets(op, "shot") == "append" ? "append" : "new";
    }
    I64 start = 0;
    I64 len = two_s;
    std::size_t at = blocks->size();
    if (after) {
      const Json& prev = (*blocks)[after->index];
      start = geti(prev, "end");
      len = geti(prev, "end") - geti(prev, "start");
      at = after->index + 1;
      // A subject's next block copies the one before.
      if (!seq && !op.contains("text")) {
        b["text"] = gets(prev, "text");
      }
    } else if (op.contains("start")) {
      start = std::max<I64>(0, geti(op, "start"));
      at = 0;
      while (at < blocks->size() && geti((*blocks)[at], "start") < start) {
        ++at;
      }
    } else if (!blocks->empty()) {
      start = geti(blocks->back(), "end");
    }
    if (op.contains("end")) {
      len = std::max<I64>(1, geti(op, "end") - start);
    } else if (op.contains("frames")) {
      len = std::max<I64>(1, geti(op, "frames"));
    }
    if (seq) {
      // Room made: the blocks after it move on (rippling).
      if (at < blocks->size()) {
        const I64 need = start + len - geti((*blocks)[at], "start");
        if (need > 0) {
          shift_after(doc, *blocks, at, need, start, track == "actions");
        }
      }
    } else {
      // A subject's: in the gap there, no further.
      const I64 room = at < blocks->size()
                           ? geti((*blocks)[at], "start") - start
                           : len;
      if (room < 1) {
        return make_error(Code::InvalidArgument, msg::kPlanNoRoom);
      }
      len = std::min(len, room);
      if (at > 0 && geti((*blocks)[at - 1], "end") > start) {
        return make_error(Code::InvalidArgument, msg::kPlanNoRoom);
      }
    }
    b["start"] = start;
    b["end"] = start + len;
    blocks->insert(blocks->begin() + static_cast<std::ptrdiff_t>(at),
                   std::move(b));
    out.made = id;
  } else if (what == "set_block" || what == "move_block") {
    auto at = find_block(doc, gets(op, "block"));
    if (!at) {
      return nothing_there(op, "block");
    }
    Json& blocks = *at->blocks;
    Json& b = blocks[at->index];
    Json* prev = at->index > 0 ? &blocks[at->index - 1] : nullptr;
    Json* next = at->index + 1 < blocks.size() ? &blocks[at->index + 1]
                                               : nullptr;
    const I64 s = geti(b, "start");
    const I64 e = geti(b, "end");
    if (what == "move_block") {
      const I64 len = e - s;
      const I64 lo = prev ? geti(*prev, "end") : 0;
      const I64 hi = next ? geti(*next, "start") - len
                          : std::numeric_limits<I64>::max() / 4;
      if (hi < lo) {
        return make_error(Code::InvalidArgument, msg::kPlanNoRoom);
      }
      const I64 ns = std::clamp<I64>(geti(op, "start", s), lo, hi);
      b["start"] = ns;
      b["end"] = ns + len;
    } else {
      if (op.contains("end")) {
        const I64 want = geti(op, "end");
        if (next && geti(*next, "start") == e) {
          // Back to back: the edge between them moves for both.
          const I64 ne = std::clamp<I64>(want, s + 1,
                                         geti(*next, "end") - 1);
          (*next)["start"] = ne;
          b["end"] = ne;
        } else if (at->sequence && at->track == "actions" &&
                   jget(doc, "ripple", false)) {
          const I64 ne = std::max<I64>(want, s + 1);
          b["end"] = ne;
          shift_after(doc, blocks, at->index + 1, ne - e, e, true);
        } else {
          const I64 hi = next ? geti(*next, "start")
                              : std::numeric_limits<I64>::max() / 4;
          b["end"] = std::clamp<I64>(want, s + 1, hi);
        }
      }
      if (op.contains("start")) {
        const I64 want = geti(op, "start");
        const I64 cur_e = geti(b, "end");
        if (prev && geti(*prev, "end") == s) {
          const I64 ns = std::clamp<I64>(want, geti(*prev, "start") + 1,
                                         cur_e - 1);
          (*prev)["end"] = ns;
          b["start"] = ns;
        } else {
          const I64 lo = prev ? geti(*prev, "end") : 0;
          b["start"] = std::clamp<I64>(want, lo, cur_e - 1);
        }
      }
      if (op.contains("text")) {
        b["text"] = gets(op, "text");
      }
      if (op.contains("shot") && at->track == "actions") {
        b["shot"] = gets(op, "shot") == "append" ? "append" : "new";
      }
    }
  } else if (what == "split_block") {
    auto at = find_block(doc, gets(op, "block"));
    if (!at) {
      return nothing_there(op, "block");
    }
    Json& blocks = *at->blocks;
    const I64 s = geti(blocks[at->index], "start");
    const I64 e = geti(blocks[at->index], "end");
    const I64 cut = geti(op, "at");
    if (cut <= s || cut >= e) {
      return make_error(Code::InvalidArgument, msg::kPlanNoRoom);
    }
    Json copy = blocks[at->index];
    blocks[at->index]["end"] = cut;
    copy["id"] = fresh_id(doc, block_prefix(at->track));
    copy["start"] = cut;
    copy["end"] = e;
    if (at->track == "actions") {
      copy["shot"] = "append";
    }
    out.made = gets(copy, "id");
    blocks.insert(blocks.begin() + static_cast<std::ptrdiff_t>(at->index) +
                      1,
                  std::move(copy));
  } else if (what == "remove_block") {
    auto at = find_block(doc, gets(op, "block"));
    if (!at) {
      return nothing_there(op, "block");
    }
    Json& blocks = *at->blocks;
    const I64 s = geti(blocks[at->index], "start");
    const I64 e = geti(blocks[at->index], "end");
    blocks.erase(blocks.begin() + static_cast<std::ptrdiff_t>(at->index));
    if (at->sequence) {
      shift_after(doc, blocks, at->index, s - e, e,
                  at->track == "actions");
    }
  } else if (what == "shift" || what == "insert_before") {
    auto at = find_block(doc, gets(op, "block"));
    if (!at) {
      return nothing_there(op, "block");
    }
    Json& blocks = *at->blocks;
    const bool actions = at->track == "actions";
    const I64 frames = geti(op, "frames");
    const I64 s = geti(blocks[at->index], "start");
    const I64 e = geti(blocks[at->index], "end");
    if (what == "shift") {
      // + / - time: its end, and what follows it.
      const I64 ne = std::max<I64>(s + 1, e + frames);
      blocks[at->index]["end"] = ne;
      if (at->sequence) {
        shift_after(doc, blocks, at->index + 1, ne - e, e, actions);
      } else if (at->index + 1 < blocks.size() &&
                 geti(blocks[at->index + 1], "start") < ne) {
        return make_error(Code::InvalidArgument, msg::kPlanNoRoom);
      }
    } else {
      const I64 len = std::max<I64>(1, frames);
      if (!at->sequence) {
        const I64 lo = at->index > 0 ? geti(blocks[at->index - 1], "end")
                                     : 0;
        if (s - lo < len) {
          return make_error(Code::InvalidArgument, msg::kPlanNoRoom);
        }
      } else {
        shift_after(doc, blocks, at->index, len, s, actions);
      }
      Json b = {{"id", fresh_id(doc, actions          ? "a"
                                   : at->sequence ? "c"
                                                  : "b")},
                {"start", at->sequence ? s : s - len},
                {"end", at->sequence ? s + len : s},
                {"text", gets(op, "text")}};
      if (actions) {
        b["shot"] = gets(op, "shot", "new");
      }
      out.made = gets(b, "id");
      blocks.insert(blocks.begin() + static_cast<std::ptrdiff_t>(at->index),
                    std::move(b));
    }
  } else if (what == "add_segment") {
    auto& segs = doc["segments"];
    std::size_t at = segs.size();
    const Json* like = segs.empty() ? nullptr : &segs.back();
    if (op.contains("after")) {
      std::size_t i = 0;
      if (!find_segment(doc, gets(op, "after"), &i)) {
        return nothing_there(op, "after");
      }
      at = i + 1;
      like = &segs[i];
    }
    const std::string id = fresh_id(doc, "g");
    Json s = {{"id", id},
              {"model", like ? gets(*like, "model") : gets(op, "model")},
              {"preference",
               like ? gets(*like, "preference", "balanced") : "balanced"},
              {"custom", like ? jget(*like, "custom", false) : false},
              {"tuning", like ? obj(*like, "tuning")
                              : Json::object()},
              {"seed", -1},
              {"preview", [&] {
                 Json pv = like ? obj(*like, "preview") : Json::object();
                 pv["seed"] = -1;  // a seed of its own, as its own
                 return pv;
               }()},
              {"mode", like ? gets(*like, "mode", "full") : "full"},
              {"continue", {{"method", ""}, {"seconds", 0.0}}},
              {"takes", Json::array()},
              {"take", ""}};
    I64 len = geti(op, "frames", 0);
    if (len <= 0) {
      const auto m = model_of(s, models);
      len = m && m->default_frames > 0 ? m->default_frames
                                       : seconds_frames(doc, 5.0);
    }
    // Laid where it goes; lay_segments puts the rest after it.
    s["start"] = 0;
    s["end"] = len;
    snap(s, models);
    segs.insert(segs.begin() + static_cast<std::ptrdiff_t>(at),
                std::move(s));
    lay_segments(segs);
    out.made = id;
  } else if (what == "set_segment") {
    std::size_t i = 0;
    Json* s = find_segment(doc, gets(op, "segment"), &i);
    if (!s) {
      return nothing_there(op, "segment");
    }
    bool resnap = false;
    if (op.contains("mode")) {
      (*s)["mode"] = gets(op, "mode") == "preview" ? "preview" : "full";
    }
    // Its model, Favor, Custom and seed: the segment's own, or (`config`
    // "preview") its preview's -- whose model leaves its frames alone.
    const bool pv = gets(op, "config") == "preview";
    if (pv && !(*s)["preview"].is_object()) {
      (*s)["preview"] = Json::object();
    }
    Json& cfg = pv ? (*s)["preview"] : *s;
    for (const char* k : {"model", "preference"}) {
      if (op.contains(k)) {
        cfg[k] = gets(op, k);
        resnap = resnap || (!pv && std::string_view(k) == "model");
      }
    }
    if (op.contains("custom")) {
      cfg["custom"] = jget(op, "custom", false);
    }
    if (op.contains("tuning") && op["tuning"].is_object()) {
      cfg["tuning"] = op["tuning"];
    }
    if (op.contains("seed")) {
      cfg["seed"] = geti(op, "seed", -1);
    }
    if (op.contains("keep_latents")) {
      (*s)["keep_latents"] = jget(op, "keep_latents", true);
    }
    if (op.contains("name")) {
      (*s)["name"] = gets(op, "name");
    }
    if (op.contains("regenerate")) {
      (*s)["regenerate"] = op["regenerate"];
    }
    // Its ATTENTION MAP (attention-map.h): as edited, or null -- dense.
    if (op.contains("attention")) {
      const Json a = normalize_attention(
          op["attention"], static_cast<int>(geti(*s, "end") -
                                            geti(*s, "start")));
      if (a.is_null()) {
        s->erase("attention");
      } else {
        (*s)["attention"] = a;
      }
    }
    if (op.contains("continue") && op["continue"].is_object()) {
      (*s)["continue"] = op["continue"];
      resnap = true;
    }
    // The SEAM between it and the next moved (a drag on the timeline, as
    // two blocks back to back share their edge): the next's end kept,
    // its length taking the change -- each snapped to its model, so a
    // seam between two MiniMax H3 segments moves 17 frames at a time.
    Json& segs = doc["segments"];
    if (op.contains("end") && jget(op, "seam", false) &&
        i + 1 < segs.size()) {
      Json& n = segs[i + 1];
      const I64 far = geti(n, "end");
      (*s)["end"] = std::clamp<I64>(geti(op, "end"), geti(*s, "start") + 1,
                                    std::max<I64>(geti(*s, "start") + 1,
                                                  far - 1));
      snap(*s, models);
      n["start"] = geti(*s, "end");
      n["end"] = std::max<I64>(geti(n, "start") + 1, far);
      snap(n, models);
      resnap = false;
    } else if (op.contains("end")) {
      (*s)["end"] = std::max<I64>(geti(*s, "start") + 1, geti(op, "end"));
      resnap = true;
    }
    if (op.contains("frames")) {
      (*s)["end"] = geti(*s, "start") + std::max<I64>(1, geti(op, "frames"));
      resnap = true;
    }
    doc = normalize_plan(std::move(doc));
    s = find_segment(doc, gets(op, "segment"));
    if (resnap) {
      snap(*s, models);
    }
    lay_segments(doc["segments"]);
  } else if (what == "attention_preset") {
    // A pseudo multi-segment: the segment made in ONE pass as `chunks`
    // continued one from another -- near-equal, or cut where its shots
    // begin ("by": "shots") -- each pair sharing `guide` frames both ways,
    // the first chunk's `opening` frames read by every later one.
    Json* s = find_segment(doc, gets(op, "segment"));
    if (!s) {
      return nothing_there(op, "segment");
    }
    const I64 start = geti(*s, "start");
    const int frames = static_cast<int>(geti(*s, "end") - start);
    std::vector<int> cuts;
    if (gets(op, "by") == "shots") {
      for (const auto& sh : plan_shots(doc)) {
        const I64 at = geti(sh, "start") - start;
        if (at > 0 && at < frames) {
          cuts.push_back(static_cast<int>(at));
        }
      }
    }
    const int chunks = static_cast<int>(geti(op, "chunks", 3));
    if (gets(op, "by") != "shots" && chunks < 2) {
      s->erase("attention");
    } else {
      Json a = attention_preset(frames, chunks,
                                static_cast<int>(geti(op, "guide", 24)),
                                static_cast<int>(geti(op, "opening", 0)),
                                cuts);
      a["pins"] = gets(op, "pins") == "chunk" ? "chunk" : "all";
      a = normalize_attention(std::move(a), frames);
      if (a.is_null()) {
        s->erase("attention");
      } else {
        (*s)["attention"] = std::move(a);
      }
    }
  } else if (what == "remove_segment") {
    std::size_t i = 0;
    Json* s = find_segment(doc, gets(op, "segment"), &i);
    if (!s) {
      return nothing_there(op, "segment");
    }
    auto& segs = doc["segments"];
    const I64 len = geti(*s, "end") - geti(*s, "start");
    // The one before reaches over it; the first's next reaches back.
    if (i > 0) {
      segs[i - 1]["end"] = geti(segs[i - 1], "end") + len;
    } else if (segs.size() > 1) {
      segs[1]["start"] = 0;
    }
    segs.erase(segs.begin() + static_cast<std::ptrdiff_t>(i));
    lay_segments(segs);
  } else if (what == "set_prompt") {
    Json* s = find_segment(doc, gets(op, "segment"));
    if (!s) {
      return nothing_there(op, "segment");
    }
    Json p = settled_prompt(obj(*s, "prompt"));
    for (const char* k : {"raw", "enhanced_text", "enhanced_from", "use",
                          "shown", "built", "from"}) {
      if (op.contains(k)) {
        p[k] = gets(op, k);
      }
    }
    if (op.contains("names") && op["names"].is_object()) {
      p["names"] = op["names"];
    }
    // The words alone, as before: the raw ones, or (`enhanced`) the
    // enhanced ones, used.
    if (op.contains("text") && !op.contains("raw") &&
        !op.contains("enhanced_text")) {
      if (jget(op, "enhanced", false)) {
        p["enhanced_text"] = gets(op, "text");
        p["use"] = "enhanced";
      } else {
        p["raw"] = gets(op, "text");
        p["use"] = "raw";
      }
    } else if (op.contains("enhanced") && !op.contains("use")) {
      p["use"] = jget(op, "enhanced", false) ? "enhanced" : "raw";
    }
    (*s)["prompt"] = settled_prompt(std::move(p));
  } else if (what == "add_take") {
    Json* s = find_segment(doc, gets(op, "segment"));
    if (!s) {
      return nothing_there(op, "segment");
    }
    Json t = {{"asset", gets(op, "asset")},
              {"prompt", gets(op, "prompt")},
              {"settings", gets(op, "settings")},
              {"from", gets(op, "from")},
              {"job", gets(op, "job")}};
    if (jget(op, "preview", false)) {
      t["preview"] = true;
    }
    (*s)["takes"].push_back(std::move(t));
    (*s)["take"] = gets(op, "asset");
  } else if (what == "choose_take" || what == "remove_take") {
    Json* s = find_segment(doc, gets(op, "segment"));
    if (!s) {
      return nothing_there(op, "segment");
    }
    const std::string a = gets(op, "asset");
    auto& takes = (*s)["takes"];
    auto it = std::ranges::find_if(takes, [&](const Json& t) {
      return gets(t, "asset") == a;
    });
    if (it == takes.end()) {
      return nothing_there(a);
    }
    if (what == "choose_take") {
      (*s)["take"] = a;
    } else {
      takes.erase(it);
      if (gets(*s, "take") == a) {
        (*s)["take"] = takes.empty() ? "" : gets(takes.back(), "asset");
      }
    }
  } else {
    return make_error(Code::InvalidArgument, msg::kPlanBadOp,
                      {{"op", what}});
  }
  // The plan grown: a subject that held to its end holds to the new one.
  out.doc = normalize_plan(std::move(doc));
  const I64 after = plan_length(out.doc);
  if (after > before) {
    for (auto& t : out.doc["subjects"]) {
      if (!t["blocks"].empty() &&
          geti(t["blocks"].back(), "end") >= before) {
        t["blocks"].back()["end"] =
            std::max(after, geti(t["blocks"].back(), "end"));
      }
    }
  }
  return out;
}

// ---- prompts -------------------------------------------------------------

std::string
guide_time(double seconds)
{
  const I64 ms = std::max<I64>(0, std::llround(seconds * 1000));
  return std::format("{:02}:{:02}.{:03}", ms / 60000, (ms / 1000) % 60,
                     ms % 1000);
}

std::string
text_digest(const std::string& text)
{
  return ContentHash::of(text).short_hex();
}

namespace {

struct Span {
  I64 clip_start = 0;
  I64 end = 0;
  int guide = 0;
};

Span
span_of(const Json& seg, const PlanModels& models)
{
  const auto m = model_of(seg, models);
  const int guide = segment_guide_frames(seg, m ? &*m : nullptr);
  return {geti(seg, "start") - guide, geti(seg, "end"), guide};
}

bool
overlaps(const Json& b, const Span& sp)
{
  return geti(b, "start") < sp.end && geti(b, "end") > sp.clip_start;
}

// The row's tag of each place: "<valtz_ref_img_0>" -> its asset.
std::map<std::string, std::string>
row_tags(const Json& doc)
{
  std::map<std::string, std::string> tags;
  int img = 0;
  int vid = 0;
  int aud = 0;
  for (const auto& r : arr(doc, "refs")) {
    const std::string k = gets(r, "kind");
    const std::string a = gets(r, "asset");
    if (k == "video") {
      tags[ref_tag(RefKind::Video, vid++)] = a;
    } else if (k == "audio") {
      tags[ref_tag(RefKind::Audio, aud++)] = a;
    } else {
      tags[ref_tag(RefKind::Image, img++)] = a;
    }
  }
  return tags;
}

// The row assets a text names, in the order it names them.
void
named_in(const std::string& text,
         const std::map<std::string, std::string>& tags,
         std::set<std::string>& out)
{
  for (const auto& t : find_ref_tags(text)) {
    const auto it = tags.find(text.substr(t.pos, t.len));
    if (it != tags.end()) {
      out.insert(it->second);
    }
  }
}

constexpr std::string_view kSubjectTag = "<valtz_subject_";

// The subject mentions in a text: (pos, len, id).
struct SubjectMention {
  std::size_t pos;
  std::size_t len;
  std::string id;
};
std::vector<SubjectMention>
subject_mentions(const std::string& text)
{
  std::vector<SubjectMention> out;
  for (std::size_t at = text.find(kSubjectTag); at != std::string::npos;
       at = text.find(kSubjectTag, at + 1)) {
    const auto close = text.find('>', at);
    if (close == std::string::npos) {
      break;
    }
    out.push_back({at, close - at + 1,
                   text.substr(at + kSubjectTag.size(),
                               close - at - kSubjectTag.size())});
  }
  return out;
}

std::string
sentence(std::string s)
{
  s = one_line(s);
  while (!s.empty() && (s.back() == ' ' || s.back() == ',')) {
    s.pop_back();
  }
  if (!s.empty() && s.back() != '.' && s.back() != '!' && s.back() != '?' &&
      s.back() != '"') {
    s += '.';
  }
  return s;
}

// Whether a block is the clip's: anything going on there -- but a LINE
// spoken over a cut is ONE segment's, or it would be said twice: the one
// it begins in, unless that leaves it less than a second there (or half of
// it), then the next one's. (A line in the tail a continuation redoes is
// that continuation's too: it is heard again there.)
bool
in_clip(std::string_view track, const Json& b, const Span& sp, double fps)
{
  if (track != "dialogue") {
    return overlaps(b, sp);
  }
  const I64 s = geti(b, "start");
  const I64 e = geti(b, "end");
  const I64 room = std::min<I64>((e - s + 1) / 2,
                                 std::max<I64>(1, std::llround(fps)));
  if (s >= sp.clip_start) {
    return s < sp.end && (e <= sp.end || sp.end - s >= room);
  }
  // Begun before it: left over by the segment before, whose end is where
  // this one's own frames start.
  return e > sp.clip_start && sp.clip_start + sp.guide - s < room;
}

// What is heard over a clip, from tracks of sounds, as one paragraph: a
// block over the whole of it its words alone, one over a part of it when,
// in the clip's own time.
std::string
sounds_over(const Json& doc, std::initializer_list<const char*> tracks,
            const Span& sp)
{
  const double fps = fps_of(doc);
  std::vector<std::string> parts;
  bool whole = true;
  for (const char* k : tracks) {
    for (const auto& b : arr(doc, k)) {
      const std::string words = gets(b, "text");
      if (!overlaps(b, sp) || one_line(words).empty()) {
        continue;
      }
      const bool late = geti(b, "start") > sp.clip_start;
      const bool early = geti(b, "end") < sp.end;
      const auto at = [&](const char* edge) {
        return guide_time(static_cast<double>(geti(b, edge) -
                                              sp.clip_start) / fps);
      };
      whole = whole && !late && !early;
      parts.push_back(late && early ? std::format("From {} to {}, {}",
                                                  at("start"), at("end"),
                                                  words)
                      : late  ? std::format("From {}, {}", at("start"), words)
                      : early ? std::format("Until {}, {}", at("end"), words)
                              : words);
    }
  }
  if (parts.size() == 1 && whole) {
    return parts.front();
  }
  std::string out;
  for (const auto& p : parts) {
    out += (out.empty() ? "" : " ") + sentence(p);
  }
  return out;
}

// The language a line is in, told by its script, as the guide tags it: a
// Latin one is taken for English (its person's tag says another).
std::string_view
spoken_language(std::string_view t)
{
  bool han = false;
  for (std::size_t i = 0; i + 2 < t.size(); ++i) {
    const auto c = [&](std::size_t k) {
      return static_cast<unsigned char>(t[i + k]);
    };
    if ((c(0) & 0xf0) == 0xe0) {
      const unsigned u = ((c(0) & 0x0fu) << 12) | ((c(1) & 0x3fu) << 6) |
                         (c(2) & 0x3fu);
      if (u >= 0x3040 && u <= 0x30ff) {
        return "Japanese";
      }
      if (u >= 0xac00 && u <= 0xd7a3) {
        return "Korean";
      }
      han = han || (u >= 0x4e00 && u <= 0x9fff);
      i += 2;
    } else if (c(0) == 0xd0 || c(0) == 0xd1) {
      return "Russian";
    }
  }
  return han ? "Chinese" : "English";
}

// THE LINES SPOKEN, in MiniMax's form -- `<Fox> (S1) says: <d>[English]
// Wait!</d>` -- from however the person wrote them: in that form already
// (kept as it is), `Fox: "Wait!"`, `Fox, out of breath: Wait!`, `Fox
// whispers: "Wait!"`, or the words alone. Each speaker is numbered as the
// guide asks, in the order they first speak in the clip -- unless the plan
// numbers its own anywhere.
class Speakers {
public:
  explicit Speakers(const Json& doc)
  {
    for (const char* k : {"actions", "dialogue"}) {
      for (const auto& b : arr(doc, k)) {
        const std::string t = gets(b, "text");
        for (auto at = t.find("(S"); at != std::string::npos;
             at = t.find("(S", at + 1)) {
          _numbered = _numbered ||
                      (at + 2 < t.size() &&
                       std::isdigit(static_cast<unsigned char>(t[at + 2])));
        }
      }
    }
    for (const auto& t : arr(doc, "subjects")) {
      if (const auto n = one_line(gets(t, "name")); !n.empty()) {
        _names.push_back(n);
      }
    }
  }

  std::string said(const std::string& text)
  {
    const std::string t = one_line(text);
    if (t.empty() || t.find("<d>") != std::string::npos) {
      return t;
    }
    // Who, then what: parted at the first colon (words in quotes alone
    // name nobody).
    std::string who, words = unquoted(t);
    std::size_t at = words == t ? t.find(':') : std::string::npos;
    std::size_t len = 1;
    if (const auto wide = t.find("\xef\xbc\x9a"); words == t && wide < at) {
      at = wide;
      len = 3;
    }
    if (at != std::string::npos) {
      who = one_line(t.substr(0, at));
      words = one_line(t.substr(at + len));
    }
    words = unquoted(words);
    if (words.empty()) {
      return "";
    }
    const std::string line =
        words.front() == '['
            ? "<d>" + words + "</d>"
            : std::format("<d>[{}] {}</d>", spoken_language(words), words);
    if (who.empty()) {
      return "A voice says: " + line;
    }
    // The speaker in it: a subject named, else a name of the plan's,
    // else what stands before a comma.
    std::size_t end = who.find(',');
    if (who.starts_with("<")) {
      end = who.find('>') == std::string::npos ? end : who.find('>') + 1;
    } else {
      for (const auto& n : _names) {
        if (who.starts_with(n)) {
          end = n.size();
        }
      }
    }
    end = std::min(end, who.size());
    const std::string name = who.substr(0, end);
    const std::string rest = one_line(who.substr(end));
    std::string out = name;
    if (!_numbered) {
      const auto n = _ids.try_emplace(name, _ids.size() + 1).first->second;
      out += std::format(" (S{})", n);
    }
    // "whispers" is the verb; ", out of breath" wants one.
    if (rest.empty()) {
      return out + " says: " + line;
    }
    return rest.front() == ',' ? out + rest + ", says: " + line
                               : out + " " + rest + ": " + line;
  }

private:
  static std::string unquoted(std::string t)
  {
    for (const auto& [a, b] :
         {std::pair<std::string_view, std::string_view>{"\"", "\""},
          {"\xe2\x80\x9c", "\xe2\x80\x9d"},
          {"\xe3\x80\x8c", "\xe3\x80\x8d"}}) {
      if (t.size() > a.size() + b.size() && t.starts_with(a) &&
          t.ends_with(b)) {
        return one_line(t.substr(a.size(), t.size() - a.size() - b.size()));
      }
    }
    return t;
  }

  bool                               _numbered = false;
  std::vector<std::string>           _names;
  std::map<std::string, std::size_t> _ids;
};

}  // namespace

Json
segment_pins(const Json& doc, const std::string& segment)
{
  Json out = Json::array();
  const Json* seg = find_segment(doc, segment);
  if (!seg) {
    return out;
  }
  const I64 s = geti(*seg, "start");
  for (const auto& n : arr(doc, "pins")) {
    const I64 at = geti(n, "start");
    if (at >= s && at < geti(*seg, "end")) {
      out.push_back({{"asset", gets(n, "asset")},
                     {"frame", at - s},
                     {"steps", geti(n, "steps")},
                     {"reference", jget(n, "reference", true)}});
    }
  }
  return out;
}

std::vector<std::string>
segment_references(const Json& doc, const std::string& segment,
                   const PlanModels& models)
{
  const Json* seg = find_segment(doc, segment);
  if (!seg) {
    return {};
  }
  const Span sp = span_of(*seg, models);
  const auto tags = row_tags(doc);
  std::set<std::string> named;
  for (const auto& t : arr(doc, "subjects")) {
    for (const auto& b : arr(t, "blocks")) {
      if (overlaps(b, sp)) {
        named_in(gets(b, "text"), tags, named);
      }
    }
  }
  for (const auto& q : kSequences) {
    for (const auto& b : jget(doc, q.track, Json::array())) {
      if (in_clip(q.track, b, sp, fps_of(doc))) {
        named_in(gets(b, "text"), tags, named);
      }
    }
  }
  for (const auto& n : segment_pins(doc, segment)) {
    if (jget(n, "reference", true)) {
      named.insert(gets(n, "asset"));
    }
  }
  std::vector<std::string> out;
  for (const auto& r : arr(doc, "refs")) {
    if (named.contains(gets(r, "asset"))) {
      out.push_back(gets(r, "asset"));
    }
  }
  return out;
}

std::string
segment_digest(const Json& doc, const std::string& segment,
               const PlanModels& models)
{
  const Json* seg = find_segment(doc, segment);
  if (!seg) {
    return "";
  }
  const Span sp = span_of(*seg, models);
  Json slice = {{"start", geti(*seg, "start")},
                {"end", sp.end},
                {"guide", sp.guide},
                {"model", gets(*seg, "model")},
                {"continue", obj(*seg, "continue")},
                {"fps", doc["fps"]},
                // As its prompt says them: one block over the whole clip
                // reads as the plan's words for the whole did, so a
                // prompt built from those stays current.
                {"soundscape", sounds_over(doc, {"ambience", "foley"}, sp)},
                {"music", sounds_over(doc, {"music"}, sp)},
                {"refs", segment_references(doc, segment, models)}};
  Json subs = Json::array();
  for (const auto& t : arr(doc, "subjects")) {
    Json bs = Json::array();
    for (const auto& b : arr(t, "blocks")) {
      if (overlaps(b, sp)) {
        bs.push_back({geti(b, "start"), geti(b, "end"), gets(b, "text")});
      }
    }
    if (!bs.empty()) {
      subs.push_back({gets(t, "id"), gets(t, "name"), gets(t, "kind"), bs});
    }
  }
  slice["subjects"] = std::move(subs);
  for (const char* k :
       {"actions", "camera", "lighting", "dialogue", "foley"}) {
    Json bs = Json::array();
    for (const auto& b : jget(doc, k, Json::array())) {
      if (in_clip(k, b, sp, fps_of(doc))) {
        bs.push_back({geti(b, "start"), geti(b, "end"), gets(b, "text"),
                      gets(b, "shot")});
      }
    }
    // The later tracks named only where they have blocks: a prompt built
    // before the track was stays current.
    if (std::string_view(k) == "actions" || std::string_view(k) == "camera" ||
        !bs.empty()) {
      slice[k] = std::move(bs);
    }
  }
  // The pictures pinned there that it reads, named alike.
  Json pinned = Json::array();
  for (const auto& n : segment_pins(doc, segment)) {
    if (jget(n, "reference", true)) {
      pinned.push_back({gets(n, "asset"), geti(n, "frame")});
    }
  }
  if (!pinned.empty()) {
    slice["pins"] = std::move(pinned);
  }
  return text_digest(to_text(slice));
}

std::pair<int, int>
preview_size(int width, int height, int align)
{
  constexpr int kShort = 384;
  const int g = std::max(16, align);
  if (width <= 0 || height <= 0) {
    return {kShort, kShort};
  }
  const bool wide = width >= height;
  const double ratio = wide ? double(width) / height
                            : double(height) / width;
  const int lng = std::max(
      g, static_cast<int>(std::lround(kShort * ratio / g)) * g);
  return wide ? std::pair{lng, kShort} : std::pair{kShort, lng};
}

std::string
segment_settings_digest(const Json& doc, const std::string& segment,
                        bool preview)
{
  const Json* seg = find_segment(doc, segment);
  if (!seg) {
    return "";
  }
  const Json& c = preview ? obj(*seg, "preview") : *seg;
  Json slice = {{"model", preview ? gets(c, "model").empty()
                                        ? gets(*seg, "model")
                                        : gets(c, "model")
                                  : gets(*seg, "model")},
                {"preference", gets(c, "preference")},
                {"custom", jget(c, "custom", false)},
                {"tuning", obj(c, "tuning")},
                {"seed", geti(c, "seed", -1)},
                {"frames", geti(*seg, "end") - geti(*seg, "start")},
                {"continue", obj(*seg, "continue")},
                {"width", doc["width"]},
                {"height", doc["height"]},
                {"fps", doc["fps"]}};
  if (preview) {
    slice["preview"] = true;
  }
  Json gs = Json::array();
  const I64 s = geti(*seg, "start");
  const I64 e = geti(*seg, "end");
  for (const auto& g : arr(doc, "guides")) {
    const I64 gs0 = geti(g, "start");
    const I64 ge = gs0 + geti(g, "out") - geti(g, "in");
    if (gs0 < e && ge > s) {
      gs.push_back({gets(g, "kind"), gets(g, "asset"), gs0, geti(g, "in"),
                    geti(g, "out"), jget(g, "strength", 1.0)});
    }
  }
  slice["guides"] = std::move(gs);
  if (Json pins = segment_pins(doc, segment); !pins.empty()) {
    slice["pins"] = std::move(pins);
  }
  // Its latents named only when not kept: a take made before the
  // switch (always kept) stays current, one made without them is made
  // again once the next segment needs them.
  if (!jget(*seg, "keep_latents", true)) {
    slice["keep_latents"] = false;
  }
  // Its attention map, where it has one: groups, map, pins.
  if (const Json a = obj(*seg, "attention"); !a.empty()) {
    slice["attention"] = {{"groups", a.value("groups", Json::array())},
                          {"map", a.value("map", Json::array())},
                          {"pins", a.value("pins", "all")}};
  }
  return text_digest(to_text(slice));
}

namespace {

// A block that is the segment BEFORE's, or the one AFTER's, for all it
// touches this one: a model's frame grid moves a segment's ends off its
// actions', and a few frames of the neighbour's (under half a second of
// it) are no action of this segment's.
bool
before_segment(const Json& b, const Json& seg, double fps)
{
  const I64 start = geti(seg, "start");
  return geti(b, "start") < start &&
         geti(b, "end") - start < std::llround(fps / 2);
}

bool
after_segment(const Json& b, I64 end, double fps)
{
  return geti(b, "end") > end &&
         end - geti(b, "start") < std::llround(fps / 2);
}

}  // namespace

Result<SegmentPrompt>
build_segment_prompt(const Json& doc, const std::string& segment,
                     const SegmentNames& names, const PlanModels& models)
{
  const Json* seg = find_segment(doc, segment);
  if (!seg) {
    return nothing_there(segment);
  }
  const double fps = fps_of(doc);
  const Span sp = span_of(*seg, models);
  const auto tags = row_tags(doc);
  auto at_time = [&](I64 f) {
    return static_cast<double>(std::max<I64>(0, f - sp.clip_start)) / fps;
  };

  // The subjects there, numbered in track order.
  struct Sub {
    std::string id;
    std::string name;
    std::string label;      // "<Subject 1>", or its name
    std::string definition; // its first block's words there
    bool        environment = false;
    bool        mentioned = false;
  };
  std::vector<Sub> subs;
  std::map<std::string, std::size_t> sub_of;
  struct Event {
    double      t;
    int         order;  // action, dialogue, foley, camera, lighting,
                        // subject change, pin
    std::string text;
    bool        cut = false;
  };
  std::vector<Event> events;
  // A ref tag made the model's name (or dropped, words alone).
  auto names_of_refs = [&](std::string text) {
    std::vector<std::pair<std::string, std::string>> swap;
    for (const auto& t : find_ref_tags(text)) {
      const std::string tag = text.substr(t.pos, t.len);
      const auto a = tags.find(tag);
      std::string to;
      if (names.references && a != tags.end()) {
        const auto n = names.refs.find(a->second);
        to = n != names.refs.end() ? n->second : "";
      }
      swap.emplace_back(tag, to);
    }
    for (const auto& [from, to] : swap) {
      for (auto at = text.find(from); at != std::string::npos;
           at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
      }
    }
    return one_line(text);
  };
  for (const auto& t : arr(doc, "subjects")) {
    bool first = true;
    for (const auto& b : arr(t, "blocks")) {
      if (!overlaps(b, sp)) {
        continue;
      }
      const std::string words = names_of_refs(gets(b, "text"));
      if (first) {
        Sub s;
        s.id = gets(t, "id");
        s.name = one_line(gets(t, "name"));
        s.environment = gets(t, "kind") == "environment";
        s.definition = words;
        while (!s.definition.empty() &&
               std::string_view(",;: ").find(s.definition.back()) !=
                   std::string_view::npos) {
          s.definition.pop_back();
        }
        sub_of[s.id] = subs.size();
        s.label = names.references
                      ? std::format("<Subject {}>", subs.size() + 1)
                      : (s.name.empty() ? std::format("subject {}",
                                                      subs.size() + 1)
                                        : s.name);
        subs.push_back(std::move(s));
        first = false;
      } else if (!words.empty()) {
        const auto& s = subs[sub_of[gets(t, "id")]];
        events.push_back({at_time(geti(b, "start")), 5,
                          sentence(std::format("{} is now {}", s.label,
                                               words)),
                          false});
      }
    }
  }
  // Subject mentions: the label (with its words the first time, where
  // the model reads no definitions).
  auto mentions_made = [&](std::string text) {
    auto ms = subject_mentions(text);
    for (auto it = ms.rbegin(); it != ms.rend(); ++it) {
      std::string to;
      const auto s = sub_of.find(it->id);
      if (s != sub_of.end()) {
        Sub& sub = subs[s->second];
        to = sub.label;
        if (!names.references && !sub.mentioned &&
            !sub.definition.empty()) {
          to += " (" + sub.definition + ")";
        }
        sub.mentioned = true;
      } else {
        // Named but not in this segment: its track's name.
        for (const auto& t : arr(doc, "subjects")) {
          if (gets(t, "id") == it->id) {
            to = one_line(gets(t, "name"));
          }
        }
      }
      text.replace(it->pos, it->len, to);
    }
    return text;
  };
  const auto in_head = [&](const Json& b) {
    return names.head_done && before_segment(b, *seg, fps);
  };
  // Mentions are numbered in reading order, so the events are made
  // before their words are put in.
  for (const auto& a : arr(doc, "actions")) {
    if (!overlaps(a, sp) ||
        (names.head_done && after_segment(a, sp.end, fps))) {
      continue;
    }
    if (in_head(a)) {
      // Who is there, not what they did: told at all, it is told again.
      std::string who;
      for (const auto& m : subject_mentions(gets(a, "text"))) {
        const std::string tag = "<valtz_subject_" + m.id + ">";
        if (who.find(tag) == std::string::npos) {
          who += (who.empty() ? "" : ", ") + tag;
        }
      }
      events.push_back({at_time(geti(a, "start")), 0,
                        (who.empty() ? std::string("The scene") : who) +
                            ", as the moment before left "
                            "it, going straight on into what follows",
                        gets(a, "shot") != "append"});
      continue;
    }
    events.push_back({at_time(geti(a, "start")), 0,
                      gets(a, "text"), gets(a, "shot") != "append"});
  }
  for (const auto& c : arr(doc, "camera")) {
    if (overlaps(c, sp) && !in_head(c) &&
        !(names.head_done && after_segment(c, sp.end, fps))) {
      events.push_back({at_time(geti(c, "start")), 3,
                        "Camera: " + gets(c, "text"), false});
    }
  }
  for (const auto& l : arr(doc, "lighting")) {
    if (overlaps(l, sp) && !in_head(l) &&
        !(names.head_done && after_segment(l, sp.end, fps))) {
      events.push_back({at_time(geti(l, "start")), 4,
                        "Lighting: " + gets(l, "text"), false});
    }
  }
  // What is SAID, where it begins; and each sound made to the picture,
  // where it is heard (the soundscape sums them up too: MiniMax's guide).
  {
    Speakers who(doc);
    for (const auto& b : arr(doc, "dialogue")) {
      if (in_clip("dialogue", b, sp, fps)) {
        events.push_back({at_time(geti(b, "start")), 1,
                          who.said(gets(b, "text")), false});
      }
    }
    for (const auto& b : arr(doc, "foley")) {
      if (overlaps(b, sp) && !one_line(gets(b, "text")).empty()) {
        events.push_back({at_time(geti(b, "start")), 2,
                          "Sound: " + gets(b, "text"), false});
      }
    }
  }
  // A picture pinned there and read as a reference: where it is matched,
  // as Viggle-Remake's prompts say it.
  if (names.references) {
    for (const auto& n : segment_pins(doc, segment)) {
      const auto it = names.refs.find(gets(n, "asset"));
      if (jget(n, "reference", true) && it != names.refs.end() &&
          !it->second.empty()) {
        const double t = at_time(geti(*seg, "start") + geti(n, "frame"));
        events.push_back({t, 6,
                          (t > 0.0005 ? "the frame matches "
                                      : "The frame matches ") + it->second,
                          false});
      }
    }
  }
  std::ranges::stable_sort(events, [](const Event& a, const Event& b) {
    return a.t != b.t ? a.t < b.t : a.order < b.order;
  });
  std::string description;
  int shot = 0;
  // Words alone (no definitions read): every shot opens in its
  // environments -- an action seldom names one, and a segment left
  // without it is set anywhere (a snowy forest made a meadow).
  std::string setting;
  if (!names.references) {
    for (Sub& s : subs) {
      if (s.environment && !s.definition.empty()) {
        std::string d = s.definition;
        d[0] = static_cast<char>(std::toupper(
            static_cast<unsigned char>(d[0])));
        setting += sentence(d) + " ";
        s.mentioned = true;
      }
    }
  }
  for (auto& e : events) {
    std::string words = sentence(mentions_made(names_of_refs(e.text)));
    if (words.empty() || words == "Camera:.") {
      continue;
    }
    // A line spoken ends with its tag, as the guide writes it.
    if (e.order == 1 && words.ends_with("</d>.")) {
      words.pop_back();
    }
    const bool timed = e.t > 0.0005;
    if (shot == 0 || (e.cut && e.order == 0 && timed)) {
      ++shot;
      description += (description.empty() ? "" : "\n") +
                     std::format("[Shot {}] ", shot) + setting;
      if (shot > 1) {
        description += std::format("At {}, ", guide_time(e.t));
      }
      description += words;
      continue;
    }
    description += timed ? std::format(" At {}, {}", guide_time(e.t), words)
                         : " " + words;
  }
  // Words alone: a subject there that no action names is still seen.
  if (!names.references && !description.empty()) {
    for (const Sub& s : subs) {
      if (!s.mentioned && !s.environment && !s.definition.empty()) {
        description += " " + sentence(std::format(
            "{} ({}) is there too", s.label, s.definition));
      }
    }
  }
  if (description.empty()) {
    return make_error(Code::InvalidArgument, msg::kPlanNoPrompt,
                      {{"n", std::to_string(
                                 [&] {
                                   std::size_t i = 0;
                                   find_segment(doc, segment, &i);
                                   return i + 1;
                                 }())}});
  }
  ShotText t;
  t.description = description;
  t.soundscape = mentions_made(names_of_refs(
      sounds_over(doc, {"ambience", "foley"}, sp)));
  t.music = mentions_made(names_of_refs(sounds_over(doc, {"music"}, sp)));
  if (names.references) {
    std::string defs;
    for (const auto& s : subs) {
      std::string d = s.definition.empty() ? s.name : s.definition;
      if (s.environment) {
        d = "the environment: " + d;
      }
      defs += (defs.empty() ? "" : "\n") +
              sentence(std::format("{} is {}", s.label, d));
    }
    t.subjects = defs;
    for (const auto& r : segment_references(doc, segment, models)) {
      const auto n = names.refs.find(r);
      if (n == names.refs.end()) {
        continue;
      }
      std::string kind;
      for (const auto& e : arr(doc, "refs")) {
        if (gets(e, "asset") == r) {
          kind = gets(e, "kind");
        }
      }
      (kind == "video"   ? t.clips
       : kind == "audio" ? t.sounds
                         : t.pictures)
          .push_back(n->second);
    }
    t.continued = names.continued;
    t.continued_sound = names.continued_sound;
  }
  SegmentPrompt out;
  out.text = shot_prompt(t);
  out.digest = segment_digest(doc, segment, models);
  out.clip_start = sp.clip_start;
  out.clip_frames = sp.end - sp.clip_start;
  return out;
}

std::string
segment_scope(const Json& doc, const std::string& segment,
              const PlanModels& models)
{
  std::size_t at = 0;
  const Json* seg = find_segment(doc, segment, &at);
  const auto& segs = arr(doc, "segments");
  if (!seg || segs.size() < 2) {
    return "";
  }
  const double fps = fps_of(doc);
  const Span sp = span_of(*seg, models);
  const I64 start = geti(*seg, "start");
  const I64 total = geti(segs.back(), "end");
  const auto secs = [&](I64 f) {
    return std::format("{:.2f}", static_cast<double>(f) / fps);
  };
  // An action as the request words it, short: its subjects by name.
  const auto quoted = [&](const Json& b) {
    std::string t = gets(b, "text");
    auto ms = subject_mentions(t);
    for (auto it = ms.rbegin(); it != ms.rend(); ++it) {
      std::string name;
      for (const auto& s : arr(doc, "subjects")) {
        if (gets(s, "id") == it->id) { name = one_line(gets(s, "name")); }
      }
      t.replace(it->pos, it->len, name);
    }
    auto tags = find_ref_tags(t);
    for (auto it = tags.rbegin(); it != tags.rend(); ++it) {
      t.erase(it->pos, it->len);
    }
    t = one_line(t);
    if (t.size() > 160) {
      t = std::string(utf8_prefix(t, 160)) + "...";
    }
    return "\"" + t + "\"";
  };
  std::string s = std::format(
      "This video is SEGMENT {} of {} of a longer film made one segment at "
      "a time: seconds {} to {} of the film's {}. Write this segment ONLY. "
      "The other segments have prompts of their own: nothing that happens "
      "before or after it is told, summed up or hinted at here.",
      at + 1, segs.size(), secs(start), secs(sp.end), secs(total));
  for (const auto& b : arr(doc, "actions")) {
    if (sp.guide > 0 && geti(b, "end") > sp.clip_start &&
        before_segment(b, *seg, fps)) {
      // The redone head's: over as this segment's own frames begin.
      s += std::format(
          "\n- Its first {} seconds repeat the END of the segment before, "
          "so the two join: open [Shot 1] with ONE short clause on who and "
          "where, inventing no action for it, and give the words to what "
          "follows.",
          secs(sp.guide));
      break;
    }
  }
  for (const auto& b : arr(doc, "actions")) {
    const I64 bs = geti(b, "start");
    const I64 be = geti(b, "end");
    if (bs < sp.end && be > start && (bs < start || be > sp.end) &&
        !before_segment(b, *seg, fps) && !after_segment(b, sp.end, fps)) {
      const I64 from = std::max(bs, start) - bs;
      const I64 to = std::min(be, sp.end) - bs;
      s += std::format(
          "\n- {} lasts {} seconds of the film and runs past this "
          "segment: only its seconds {} to {} are here -- {}. Tell that "
          "part of it alone.",
          quoted(b), secs(be - bs), secs(from), secs(to),
          bs < start && be > sp.end ? "the middle of it, begun before and "
                                      "not finished here"
          : bs < start              ? "the end of it, begun before"
                                    : "the beginning of it, not finished "
                                      "here");
    }
  }
  return s;
}

Json
plan_states(const Json& doc, const PlanModels& models)
{
  Json out = Json::object();
  const auto& segs = arr(doc, "segments");
  for (std::size_t i = 0; i < segs.size(); ++i) {
    const Json& s = segs[i];
    const std::string id = gets(s, "id");
    const Span sp = span_of(s, models);
    const Json p = obj(s, "prompt");
    const std::string text = gets(p, "text");
    Json st = {{"clip_start", sp.clip_start},
               {"clip_frames", sp.end - sp.clip_start},
               {"guide", sp.guide},
               {"enhanced", jget(p, "enhanced", false)},
               {"take", gets(s, "take")}};
    // The enhanced words: none, made from the raw as they are, or from
    // raw words since changed.
    st["enhanced_prompt"] =
        gets(p, "enhanced_text").empty() ? "none"
        : gets(p, "enhanced_from").empty() ||
                gets(p, "enhanced_from") == text_digest(gets(p, "raw"))
            ? "current"
            : "stale";
    st["prompt"] = text.empty() ? "none"
                   : gets(p, "built") == segment_digest(doc, id, models)
                       ? "built"
                       : "stale";
    const std::string take = gets(s, "take");
    const Json* chosen = nullptr;
    for (const auto& t : arr(s, "takes")) {
      if (gets(t, "asset") == take) {
        chosen = &t;
      }
    }
    if (!chosen) {
      st["generation"] = "none";
    } else if (jget(*chosen, "preview", false)) {
      // A preview: a look, never the segment made -- Start makes it.
      st["generation"] = "preview";
    } else {
      st["generation"] =
          gets(*chosen, "prompt") == text_digest(text) &&
                  gets(*chosen, "settings") ==
                      segment_settings_digest(doc, id)
              ? "current"
              : "stale";
    }
    const std::string method =
        gets(obj(s, "continue"), "method");
    if (method.empty() || i == 0) {
      st["continuation"] = "none";
    } else if (!chosen) {
      st["continuation"] = "none";
    } else {
      const std::string before = gets(segs[i - 1], "take");
      st["continuation"] =
          !before.empty() && gets(*chosen, "from") == before ? "current"
                                                              : "stale";
    }
    out[id] = std::move(st);
  }
  return out;
}

}  // namespace valtz::assist
