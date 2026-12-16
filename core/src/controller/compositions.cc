// The Controller's COMPOSITIONS (DESIGN §6a): layers, their looks and
// time, markup, the project's composition, instantiation and decomposing,
// and the RENDERINGS everything else draws from -- an asset as a file,
// made once and cached under its render key.

#include "valtz/controller/controller.h"

#include "valtz/base/hash.h"
#include "valtz/base/log.h"
#include "valtz/base/text.h"
#include "valtz/media/layers.h"
#include "valtz/media/markup.h"
#include "valtz/media/model-input.h"
#include "valtz/media/probe.h"
#include "valtz/media/sound.h"

#include <algorithm>
#include <tuple>
#include <cmath>
#include <ctime>
#include <format>
#include <fstream>
#include <numbers>

namespace valtz {

namespace fs = std::filesystem;
using project::AssetClass;
using project::AssetKind;

namespace {

// Drawn AROUND a missing file (a project copied without its media, an
// original on a drive not connected): the layer that shows it draws as
// nothing, counted here on this thread, so a drawing made so is never
// kept as what its sources make (cached_). Project::media_path names a
// missing file with msg::kMediaMissing.
thread_local int t_partial = 0;

bool
missing_media(const Error& e)
{
  return e.key == msg::kMediaMissing.key;
}

// A file found, else nothing in its place where it is missing (counted);
// any other failure is the caller's.
Result<fs::path>
or_nothing(Result<fs::path> r)
{
  if (!r.ok() && missing_media(r.error())) {
    ++t_partial;
    VALTZ_LOG_INFO("compose", "drawn without it: {}", r.error().message);
    return fs::path();
  }
  return r;
}

// A markup's raster where it is; none (counted) where it is missing.
fs::path
raster_or_nothing(const fs::path& raster)
{
  std::error_code ec;
  if (raster.empty() || fs::exists(raster, ec)) {
    return raster;
  }
  ++t_partial;
  VALTZ_LOG_INFO("compose", "a markup drawn without its raster: {}",
                 raster.string());
  return fs::path();
}

// A file as what its content is for a key: its path, size and time.
std::string
file_stamp(const fs::path& f)
{
  std::error_code ec;
  const auto size = fs::file_size(f, ec);
  const auto t = fs::last_write_time(f, ec);
  return std::format("{}:{}:{}", f.string(), ec ? 0 : size,
                     ec ? 0 : t.time_since_epoch().count());
}

// A sound plan's key: what it plays and its files as they are.
ContentHash
sound_key(const media::SoundPlan& plan)
{
  std::string s = "mix|" + to_text(media::to_json(plan));
  for (const auto& l : plan.layers) {
    if (!l.file.empty()) {
      s += "|" + file_stamp(l.file);
    }
  }
  return ContentHash::of(s);
}


bool
is_comp(const project::Asset& a)
{
  return a.cls == AssetClass::Still || a.cls == AssetClass::Composition;
}

bool
is_timeline(const project::Asset& a)
{
  return a.cls == AssetClass::Composition;
}

// A flat or generated clip or sound with content: what the scissors cut.
bool
raw_timed(const project::Asset& a)
{
  return (a.cls == AssetClass::Flat || a.cls == AssetClass::Generated) &&
         (a.kind == AssetKind::Video || a.kind == AssetKind::Audio) &&
         a.head != 0;
}

// A PART the scissors made: a timeline of one plain layer showing a raw
// clip or sound from its start -- no look, no canvas of its own, no
// length set -- so a cut in it is a cut in that source.
const project::Layer*
part_layer(project::Project& p, const project::Asset& a)
{
  if (!is_timeline(a) || a.layers.size() != 1 || !a.modifiers.empty() ||
      a.canvas.set() || a.timeline_frames > 0 || !a.transitions.empty()) {
    return nullptr;
  }
  const project::Layer& l = a.layers.front();
  if (!l.source || !l.visible || l.mask || l.time.offset != 0 ||
      l.time.duration != 0) {
    return nullptr;
  }
  auto s = p.asset(*l.source);
  return s.ok() && raw_timed(*s) ? &l : nullptr;
}

// What it is when shown: a clip (a clip, a composition with a frame), a
// sound (a sound, a composition of sound alone) -- else a picture.
bool
clip_like(const project::Asset& s)
{
  return s.kind == AssetKind::Video;
}

bool
sound_like(const project::Asset& s)
{
  return s.kind == AssetKind::Audio;
}

std::vector<project::Layer>::iterator
find_layer(std::vector<project::Layer>& ls, const std::string& id)
{
  return std::find_if(ls.begin(), ls.end(),
                      [&](const project::Layer& l) { return l.id == id; });
}

// A new layer's id: one past the largest.
std::string
next_layer_id(const std::vector<project::Layer>& ls)
{
  int next = 1;
  for (const auto& l : ls) {
    next = std::max(next, std::atoi(l.id.c_str()) + 1);
  }
  return std::to_string(next);
}

// How long a source runs: a clip shown as a clip its PICTURE's frames --
// a movie's duration is its longest track, and a soundtrack running on
// past the last frame held the layer a frame longer than its frames (a
// 124-frame clip still showing at frame 124, where the next one starts);
// a sound, or a clip heard alone, its whole duration.
double
seconds_of(const project::AssetVersion& v, bool picture = false)
{
  const double fps = v.info.frame_rate.to_double();
  const double frames = fps > 0 && v.info.frame_count > 0
                            ? static_cast<double>(v.info.frame_count) / fps
                            : 0.0;
  if (picture && frames > 0) {
    return frames;
  }
  if (v.info.duration.valid() && v.info.duration.seconds() > 0) {
    return v.info.duration.seconds();
  }
  return frames;
}

// The modifiers of one layer, renamed to another.
std::vector<project::Modifier>
layer_mods(const project::Asset& a, const std::string& from,
           const std::string& to)
{
  std::vector<project::Modifier> out;
  for (const auto& m : a.modifiers) {
    if (m.layer == from) {
      project::Modifier mm = m;
      mm.layer = to;
      out.push_back(std::move(mm));
    }
  }
  return out;
}

void
drop_layer_mods(std::vector<project::Modifier>& mods, const std::string& id)
{
  std::erase_if(mods, [&](const project::Modifier& m) {
    return m.layer == id;
  });
}

// ---- pages (a still's; DESIGN §6a) ------------------------------------

// A still with PAGES: drawn a page at a time, its layers' time in pages.
bool
paged(const project::Asset& a)
{
  return a.cls == AssetClass::Still && a.pages > 1;
}

// Is the layer on page `page` of `pages`? It starts at its offset and
// runs its duration, 0 to the last page.
bool
on_page(const project::LayerTime& t, std::int64_t page, std::int64_t pages)
{
  if (page < t.offset || page >= pages) {
    return false;
  }
  return t.duration <= 0 || page < t.offset + t.duration;
}

// A key at `f` with the value the track has there, unless one is.
template <class T>
void
pin_key(media::Keyed<T>& k, std::int64_t f)
{
  if (f < 0 || std::ranges::any_of(k.keys, [&](const auto& x) {
        return x.frame == f;
      })) {
    return;
  }
  const auto at = static_cast<double>(f);
  k.keys.push_back({f, k.at(at), k.interp_at(at)});
  std::ranges::sort(k.keys, {}, &media::Keyframe<T>::frame);
}

// A page made at local frame `at`: every page there and after one later,
// each showing what it showed -- the new one between its neighbours.
template <class T>
void
insert_key_frame(media::Keyed<T>& k, std::int64_t at)
{
  if (k.keys.size() < 2 || at > k.keys.back().frame) {
    return;
  }
  if (at > k.keys.front().frame) {
    pin_key(k, at - 1);
    pin_key(k, at);
  }
  for (auto& x : k.keys) {
    if (x.frame >= at) {
      ++x.frame;
    }
  }
}

// The page at local frame `at` gone: every page after one earlier, each
// showing what it showed.
template <class T>
void
remove_key_frame(media::Keyed<T>& k, std::int64_t at)
{
  if (k.keys.size() < 2 || at > k.keys.back().frame) {
    return;
  }
  if (at >= k.keys.front().frame) {
    pin_key(k, at - 1);
    pin_key(k, at + 1);
    std::erase_if(k.keys, [&](const auto& x) { return x.frame == at; });
  }
  for (auto& x : k.keys) {
    if (x.frame > at) {
      --x.frame;
    }
  }
}

// A layer's look keyed by page, a page made (`by` +1) or gone (-1) at its
// local frame `at`.
void
shift_layer_keys(std::vector<project::Modifier>& mods,
                 const std::string& layer, std::int64_t at, int by)
{
  for (auto& m : mods) {
    if (m.layer != layer) {
      continue;
    }
    // Written back only when it changed: a picture's flat value stays one.
    if (m.kind == "adjust") {
      const auto was = media::keyed_adjustments_from_json(m.params);
      auto k = was;
      by > 0 ? insert_key_frame(k, at) : remove_key_frame(k, at);
      if (!(k == was)) {
        m.params = media::to_json(k);
      }
    } else if (m.kind == "crop") {
      const auto was = media::keyed_crop_from_json(m.params);
      auto k = was;
      if (by > 0) {
        insert_key_frame(k.place, at);
        insert_key_frame(k.turn, at);
        insert_key_frame(k.edge, at);
      } else {
        remove_key_frame(k.place, at);
        remove_key_frame(k.turn, at);
        remove_key_frame(k.edge, at);
      }
      if (!(k == was)) {
        m.params = media::to_json(k);
      }
    }
  }
  std::erase_if(mods, [&](const project::Modifier& m) {
    return m.layer == layer && m.params.is_object() && m.params.empty();
  });
}

// ---- placements composed (Decompose) ---------------------------------

// A layer's placement on a frame: content pixels -> frame pixels (Core
// Image's frame, y up), as compose_images draws it -- through its crop,
// or centred at its own size.
media::Affine
placement(const media::Crop& c, media::PixelSize content,
          media::PixelSize frame)
{
  media::Crop k = c;
  if (k.identity()) {
    media::Affine m;
    m.tx = (frame.width - content.width) / 2.0;
    m.ty = (frame.height - content.height) / 2.0;
    return m;
  }
  if (k.canvas.width == 0 || k.canvas.height == 0) {
    k.canvas = frame;
  }
  if (k.content.width == 0) {
    k.content = content;
  }
  return media::crop_placement(k, content.width, content.height).transform;
}

media::Affine
then(const media::Affine& first, const media::Affine& second)
{
  media::Affine o;
  o.a = second.a * first.a + second.c * first.b;
  o.b = second.b * first.a + second.d * first.b;
  o.c = second.a * first.c + second.c * first.d;
  o.d = second.b * first.c + second.d * first.d;
  o.tx = second.a * first.tx + second.c * first.ty + second.tx;
  o.ty = second.b * first.tx + second.d * first.ty + second.ty;
  return o;
}

// The crop that places `content` on `frame` by `m` -- none when `m`
// skews (a stretch under a turn): a crop scales its own axes, then
// turns. A flip is a zoom down of -1 (one across is that turned half
// round).
std::optional<media::Crop>
crop_for(const media::Affine& m, media::PixelSize content,
         media::PixelSize frame)
{
  const double sx = std::hypot(m.a, m.b);
  if (sx <= 0) {
    return std::nullopt;
  }
  // Columns (a, b) = sx (cos, -sin) and (c, d) = sy (sin, cos), sy
  // negative for a flip.
  const double co = m.a / sx;
  const double si = -m.b / sx;
  const double sy = m.c * si + m.d * co;
  if (std::abs(sy) <= 0 || std::abs(m.c - sy * si) > 1e-6 * std::abs(sy) ||
      std::abs(m.d - sy * co) > 1e-6 * std::abs(sy)) {
    return std::nullopt;
  }
  media::Crop c;
  c.content = content;
  c.canvas = frame;
  c.scale_x = sx;
  c.scale_y = sy;
  c.rotate = std::atan2(si, co) * 180 / std::numbers::pi;
  const double cx = m.a * content.width / 2 + m.c * content.height / 2 +
                    m.tx;
  const double cy = m.b * content.width / 2 + m.d * content.height / 2 +
                    m.ty;
  c.offset_x = (cx - frame.width / 2.0) / frame.width;
  c.offset_y = -(cy - frame.height / 2.0) / frame.height;
  c.pad = {0, 0, 0, 0};
  return c;
}

}

// ---- modifiers -----------------------------------------------------------

// A LOCKED layer refuses a change (DESIGN §6a): kLayerLocked, the layer
// named as the app names it. One not there is not this check's to refuse.
Status
Controller::unlocked_(const project::Asset& comp, const std::string& id)
{
  for (const auto& l : comp.layers) {
    if (l.id == id && l.locked) {
      const std::string name = !l.name.empty() ? l.name
                               : id.empty()    ? std::string("Layer 0")
                                               : "Layer " + id;
      return make_error(Code::InvalidArgument, msg::kLayerLocked,
                        {{"name", name}});
    }
  }
  return ok_status();
}

Status
Controller::set_modifier_(ProjectId pid, AssetId aid, const std::string& kind,
                          const std::string& layer, Json params)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (!is_comp(a)) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", a.name}});
  }
  if (std::ranges::none_of(a.layers, [&](const project::Layer& l) {
        return l.id == layer;
      })) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  VALTZ_TRY(unlocked_(a, layer));
  std::vector<project::Modifier> mods;
  for (auto& m : a.modifiers) {
    if (!(m.kind == kind && m.layer == layer)) {
      mods.push_back(std::move(m));
    }
  }
  if (params.is_object() && !params.empty()) {
    mods.push_back({kind, layer, std::move(params)});
  }
  VALTZ_TRY(p->set_modifiers(aid, std::move(mods)));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "modified"}});
  return ok_status();
}

Json
Controller::modifier_of_(const project::Asset& a, const std::string& kind,
                         const std::string& layer)
{
  for (const auto& m : a.modifiers) {
    if (m.kind == kind && m.layer == layer) {
      return m.params;
    }
  }
  return Json::object();
}

Status
Controller::set_adjustments(ProjectId pid, AssetId aid,
                            const media::Adjustments& adj,
                            const std::string& layer)
{
  auto undo = command_(pid, "adjust", aid, layer);
  return set_modifier_(pid, aid, "adjust", layer, media::to_json(adj));
}

media::Adjustments
Controller::adjustments_of(const project::Asset& a, const std::string& layer)
{
  // A track's first key, for a picture.
  const auto k = adjustment_keys_of(a, layer);
  return k.keys.empty() ? media::Adjustments{} : k.keys.front().value;
}

Status
Controller::set_crop(ProjectId pid, AssetId aid, const media::Crop& c,
                     const std::string& layer)
{
  auto undo = command_(pid, "crop", aid, layer);
  return set_modifier_(pid, aid, "crop", layer, media::to_json(c));
}

media::Crop
Controller::crop_of(const project::Asset& a, const std::string& layer)
{
  return crop_keys_of(a, layer).at(0);
}

Status
Controller::set_adjustment_keys(ProjectId pid, AssetId aid,
                                const media::KeyedAdjustments& k,
                                const std::string& layer)
{
  auto undo = command_(pid, "keys", aid, layer);
  return set_modifier_(pid, aid, "adjust", layer, media::to_json(k));
}

Status
Controller::set_crop_keys(ProjectId pid, AssetId aid,
                          const media::KeyedCrop& k, const std::string& layer)
{
  auto undo = command_(pid, "keys", aid, layer);
  return set_modifier_(pid, aid, "crop", layer, media::to_json(k));
}

Status
Controller::remove_adjustment(ProjectId pid, AssetId aid,
                              const std::string& layer,
                              const std::string& step)
{
  const bool card = step == "adjust" || step == "color" || step == "grade";
  const char* kind = step == "look" || card ? "adjust"
                     : step == "place" ? "crop"
                     : step == "sound" ? "audio"
                     : step == "speed" ? "speed"
                                       : nullptr;
  if (kind == nullptr) {
    return make_error(Code::InvalidArgument,
                      "an adjustment is look, place, sound or speed");
  }
  auto undo = command_(pid, "remove-adjustment", aid, layer);
  if (!card) {
    return set_modifier_(pid, aid, kind, layer, Json::object());
  }
  // One card's keys out of the look, flat and in each key; what is left
  // kept (nothing left: the modifier goes).
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  Json params = modifier_of_(a, "adjust", layer);
  if (!params.is_object()) {
    return ok_status();
  }
  bool left = false;
  auto strip = [&](Json& o) {
    Json out = Json::object();
    for (const auto& [k, v] : o.items()) {
      const bool meta = k == "keys" || k == "frame" || k == "interp" ||
                        k == "rate_num" || k == "rate_den";
      if (meta || look_card(k) != step) {
        out[k] = v;
        left = left || !meta;
      }
    }
    o = std::move(out);
  };
  strip(params);
  if (auto ks = params.find("keys"); ks != params.end() && ks->is_array()) {
    for (auto& k : *ks) {
      strip(k);
    }
  }
  return set_modifier_(pid, aid, "adjust", layer,
                       left ? std::move(params) : Json::object());
}

std::string
Controller::look_card(const std::string& key)
{
  if (key.starts_with("mix_")) {
    return "color";
  }
  if (key.starts_with("grade_")) {
    return "grade";
  }
  return "adjust";
}

Status
Controller::set_speed_keys(ProjectId pid, AssetId aid,
                           const media::KeyedSpeed& k,
                           const std::string& layer)
{
  auto undo = command_(pid, "keys", aid, layer);
  return set_modifier_(pid, aid, "speed", layer, media::to_json(k));
}

Status
Controller::set_sound_keys(ProjectId pid, AssetId aid,
                           const media::KeyedSound& k,
                           const std::string& layer,
                           std::optional<bool> follow_speed,
                           std::optional<media::ReverbRoom> room,
                           std::optional<media::SoundField> field)
{
  auto undo = command_(pid, "keys", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  // Beside the keys, numbers (the app reads a modifier's numbers): kept
  // while they are set, even with every key the identity.
  Json j = media::to_json(k);
  if (follow_speed.value_or(pitch_follows_speed(a, layer))) {
    j["follow_speed"] = 1;
  }
  const media::ReverbRoom r = room.value_or(reverb_room_of(a, layer));
  const media::ReverbRoom rest;
  if (r.pre_delay != rest.pre_delay) {
    j["reverb_pre_delay"] = std::clamp(r.pre_delay, 0.0,
                                       media::kMaxPreDelay);
  }
  if (r.size != rest.size) {
    j["reverb_size"] = std::clamp(r.size, 0.0, 1.0);
  }
  const media::SoundField f = field.value_or(sound_field_of(a, layer));
  if (f.bass_mono > 0) {
    j["bass_mono"] = std::clamp(f.bass_mono, 0.0, media::kMaxBassMono);
  }
  if (f.crossfeed > 0) {
    j["crossfeed"] = std::clamp(f.crossfeed, 0.0, 1.0);
  }
  return set_modifier_(pid, aid, "audio", layer, std::move(j));
}

media::KeyedAdjustments
Controller::adjustment_keys_of(const project::Asset& a,
                               const std::string& layer)
{
  return media::keyed_adjustments_from_json(
      modifier_of_(a, "adjust", layer));
}

media::KeyedCrop
Controller::crop_keys_of(const project::Asset& a, const std::string& layer)
{
  return media::keyed_crop_from_json(modifier_of_(a, "crop", layer));
}

media::KeyedSpeed
Controller::speed_keys_of(const project::Asset& a, const std::string& layer)
{
  return media::keyed_speed_from_json(modifier_of_(a, "speed", layer));
}

media::KeyedSound
Controller::sound_keys_of(const project::Asset& a, const std::string& layer)
{
  return media::keyed_sound_from_json(modifier_of_(a, "audio", layer));
}

media::ReverbRoom
Controller::reverb_room_of(const project::Asset& a, const std::string& layer)
{
  const Json m = modifier_of_(a, "audio", layer);
  media::ReverbRoom r;
  r.pre_delay = std::clamp(jget(m, "reverb_pre_delay", r.pre_delay), 0.0,
                           media::kMaxPreDelay);
  r.size = std::clamp(jget(m, "reverb_size", r.size), 0.0, 1.0);
  return r;
}

media::SoundField
Controller::sound_field_of(const project::Asset& a, const std::string& layer)
{
  const Json m = modifier_of_(a, "audio", layer);
  media::SoundField f;
  f.bass_mono = std::clamp(jget(m, "bass_mono", 0.0), 0.0,
                           media::kMaxBassMono);
  f.crossfeed = std::clamp(jget(m, "crossfeed", 0.0), 0.0, 1.0);
  return f;
}

bool
Controller::pitch_follows_speed(const project::Asset& a,
                                const std::string& layer)
{
  const Json m = modifier_of_(a, "audio", layer);
  const auto it = m.find("follow_speed");
  if (it == m.end()) {
    return false;
  }
  return it->is_boolean() ? it->get<bool>()
         : it->is_number() ? it->get<double>() != 0
                           : false;
}

Status
Controller::move_layer_key(ProjectId pid, AssetId aid,
                           const std::string& layer, std::int64_t from,
                           std::int64_t to)
{
  auto undo = command_(pid, "keys.move", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  if (find_layer(a.layers, layer) == a.layers.end()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  to = std::max<std::int64_t>(0, to);
  auto adjust = adjustment_keys_of(a, layer);
  auto crop = crop_keys_of(a, layer);
  auto speed = speed_keys_of(a, layer);
  auto sound = sound_keys_of(a, layer);
  // The tracks the timeline draws keys of: those changing something (the
  // panels keep a track at its default as one key at the start, which
  // stays there).
  bool any = false;
  bool blocked = false;
  auto check = [&](const auto& k) {
    if (!k.identity() && k.has_key(from)) {
      any = true;
      blocked = blocked || (to != from && k.has_key(to));
    }
  };
  check(adjust);
  check(crop.place);
  check(crop.turn);
  check(crop.edge);
  check(speed);
  check(sound);
  if (!any) {
    return make_error(Code::InvalidArgument, msg::kNoKeyToMove);
  }
  if (blocked) {
    return make_error(Code::InvalidArgument, msg::kKeyInTheWay);
  }
  if (to == from) {
    return ok_status();
  }
  auto move = [&](auto& k) {
    return !k.identity() && k.move_key(from, to);
  };
  // Each track written joins this command.
  if (move(adjust)) {
    VALTZ_TRY(set_adjustment_keys(pid, aid, adjust, layer));
  }
  const bool place = move(crop.place);
  const bool edge = move(crop.edge);
  if (move(crop.turn) || place || edge) {
    VALTZ_TRY(set_crop_keys(pid, aid, crop, layer));
  }
  if (move(speed)) {
    VALTZ_TRY(set_speed_keys(pid, aid, speed, layer));
  }
  if (move(sound)) {
    VALTZ_TRY(set_sound_keys(pid, aid, sound, layer));
  }
  return ok_status();
}

Status
Controller::set_layer_time(ProjectId pid, AssetId aid,
                           const std::string& layer,
                           const project::LayerTime& t)
{
  auto undo = command_(pid, "time", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  if (!is_comp(a)) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", a.name}});
  }
  auto ls = a.layers;
  auto it = find_layer(ls, layer);
  if (it == ls.end()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  project::LayerTime n = t;
  n.offset = std::max<std::int64_t>(0, n.offset);
  n.duration = std::max<std::int64_t>(0, n.duration);
  if (n.in >= 0 && n.out >= 0 && n.out < n.in) {
    std::swap(n.in, n.out);
  }
  it->time = n;
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::set_transition(ProjectId pid, AssetId aid,
                           const std::string& from, const std::string& to,
                           const std::string& kind)
{
  auto undo = command_(pid, "transition", aid, from);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, from));
  VALTZ_TRY(unlocked_(a, to));
  if (!is_timeline(a)) {
    return make_error(Code::InvalidArgument, msg::kTimelineNeedsClip);
  }
  auto has = [&](const std::string& id) {
    return std::ranges::any_of(a.layers, [&](const project::Layer& l) {
      return l.id == id;
    });
  };
  if (from == to || !has(from) || !has(to)) {
    return make_error(Code::InvalidArgument, msg::kTransitionLayers);
  }
  if (!kind.empty() && !media::transition_kind(kind)) {
    return make_error(Code::InvalidArgument, msg::kTransitionLayers);
  }
  VALTZ_TRY(p->update_asset(aid, [&](project::Asset& x) -> Status {
    auto pair = [&](const project::Transition& t) {
      return (t.from == from && t.to == to) ||
             (t.from == to && t.to == from);
    };
    // The pair's changed where it is (the timeline's arrows keep their
    // order); a new one last; "" takes it away.
    auto it = std::ranges::find_if(x.transitions, pair);
    if (kind.empty()) {
      std::erase_if(x.transitions, pair);
    } else if (it != x.transitions.end()) {
      it->from = from;
      it->to = to;
      it->kind = kind;
    } else {
      project::Transition t;
      t.from = from;
      t.to = to;
      t.kind = kind;
      x.transitions.push_back(std::move(t));
    }
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

// ---- layers ------------------------------------------------------------

Status
Controller::check_source_(project::Project& p, const project::Asset& comp,
                          const project::Asset& src)
{
  if (src.kind == AssetKind::Text || src.kind == AssetKind::Other) {
    return make_error(Code::InvalidArgument, msg::kLayerSourceKind);
  }
  if (src.cls == AssetClass::Flat || src.cls == AssetClass::Generated) {
    if (src.head == 0) {
      return make_error(Code::NotFound, msg::kAssetHasNoContent);
    }
  }
  if (comp.cls == AssetClass::Still) {
    // A picture, or a frame of a clip; no sound.
    if (sound_like(src)) {
      return make_error(Code::InvalidArgument, msg::kLayerSourceKind);
    }
  } else if (comp.kind == AssetKind::Audio && !sound_like(src)) {
    // A clip's sound: what a composition of sound takes of a clip.
    if (!clip_like(src)) {
      return make_error(Code::InvalidArgument, msg::kSoundOnlyComposition);
    }
    if (!sounds_(p, src, 0)) {
      return make_error(Code::InvalidArgument, msg::kClipHasNoSound,
                        {{"name", src.name}});
    }
  }
  // Never itself, nor anything that shows it.
  if (src.id == comp.id) {
    return make_error(Code::InvalidArgument, msg::kRecursiveAsset,
                      {{"name", src.name}});
  }
  std::set<AssetId> seen;
  std::vector<AssetId> todo{src.id};
  while (!todo.empty()) {
    const AssetId x = todo.back();
    todo.pop_back();
    if (!seen.insert(x).second) {
      continue;
    }
    if (x == comp.id) {
      return make_error(Code::InvalidArgument, msg::kRecursiveAsset,
                        {{"name", src.name}});
    }
    if (auto xa = p.asset(x); xa.ok()) {
      for (const auto& l : xa->layers) {
        if (l.source) {
          todo.push_back(*l.source);
        }
      }
    }
  }
  return ok_status();
}

Result<std::string>
Controller::add_layer(ProjectId pid, AssetId aid, const std::string& above,
                      std::optional<std::int64_t> page)
{
  auto undo = command_(pid, "layer.add", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (!is_comp(a)) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", a.name}});
  }
  auto ls = a.layers;
  project::Layer added;
  added.id = ls.empty() ? std::string() : next_layer_id(ls);
  if (paged(a) && page) {
    // Made on a page: on that page alone.
    added.time.offset = std::clamp<std::int64_t>(*page, 0, a.pages - 1);
    added.time.duration = 1;
  }
  const std::string id = added.id;
  auto at = find_layer(ls, above);
  // Above a layer in a folder: in it too.
  if (at != ls.end()) {
    added.folder = at->folder;
  }
  ls.insert(at == ls.end() ? ls.end() : at + 1, std::move(added));
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return id;
}

Status
Controller::move_layer(ProjectId pid, AssetId aid, const std::string& layer,
                       int by)
{
  auto undo = command_(pid, "layer.move", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  auto ls = a.layers;
  auto it = find_layer(ls, layer);
  // On a frame of its own every layer moves; a stack from before keeps
  // its bottom one -- the frame -- where it is.
  const bool any = a.canvas.framed() || a.kind == AssetKind::Audio;
  if (it == ls.end() || (it == ls.begin() && !any && by < 0) ||
      (layer.empty() && !any)) {
    return make_error(Code::InvalidArgument, "no such layer to move");
  }
  const auto i = std::distance(ls.begin(), it);
  const auto to = std::clamp<std::ptrdiff_t>(
      i + by, any ? 0 : 1, static_cast<std::ptrdiff_t>(ls.size()) - 1);
  if (to != i) {
    project::Layer l = std::move(ls[i]);
    ls.erase(ls.begin() + i);
    ls.insert(ls.begin() + to, std::move(l));
    VALTZ_TRY(p->set_layers(aid, std::move(ls)));
    post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                      {"reason", "layers"}});
  }
  return ok_status();
}

Status
Controller::set_layer_visible(ProjectId pid, AssetId aid,
                              const std::string& layer, bool visible)
{
  auto undo = command_(pid, visible ? "layer.show" : "layer.hide", aid,
                         layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  auto ls = a.layers;
  auto it = find_layer(ls, layer);
  if (it == ls.end()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  it->visible = visible;
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::set_layers_visible(ProjectId pid, AssetId aid,
                               const std::vector<std::string>& layers,
                               bool visible)
{
  // Each layer's own command joins this one.
  auto undo = command_(pid, visible ? "layer.show" : "layer.hide", aid,
                       layers.empty() ? "" : layers.front());
  for (const auto& l : layers) {
    VALTZ_TRY(set_layer_visible(pid, aid, l, visible));
  }
  return ok_status();
}

Status
Controller::set_layers_locked(ProjectId pid, AssetId aid,
                              const std::vector<std::string>& layers,
                              bool locked)
{
  auto undo = command_(pid, locked ? "layer.lock" : "layer.unlock", aid,
                       layers.empty() ? "" : layers.front());
  for (const auto& l : layers) {
    VALTZ_TRY(set_layer_locked(pid, aid, l, locked));
  }
  return ok_status();
}

Status
Controller::set_layer_separator(ProjectId pid, AssetId aid,
                                const std::string& layer, bool on)
{
  auto undo = command_(pid, "layer.separator", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  auto it = find_layer(a.layers, layer);
  if (it == a.layers.end()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  if (it->track_separator == on) {
    return ok_status();
  }
  it->track_separator = on;
  VALTZ_TRY(p->set_layers(aid, std::move(a.layers)));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::set_layer_locked(ProjectId pid, AssetId aid,
                             const std::string& layer, bool locked)
{
  auto undo = command_(pid, locked ? "layer.lock" : "layer.unlock", aid,
                       layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  auto it = find_layer(a.layers, layer);
  if (it == a.layers.end()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  if (it->locked == locked) {
    return ok_status();
  }
  // A drawing floating on it, laid down: nothing is left to place once
  // it is locked.
  if (locked && markup_at_(*p, a, layer).ok()) {
    VALTZ_TRY(place_drawings(pid, aid, layer));
    VALTZ_ASSIGN(a, p->asset(aid));
  }
  auto ls = a.layers;
  find_layer(ls, layer)->locked = locked;
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::rename_layer(ProjectId pid, AssetId aid,
                         const std::string& layer, std::string name)
{
  auto undo = command_(pid, "layer.rename", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  auto ls = a.layers;
  auto it = find_layer(ls, layer);
  if (it == ls.end()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  it->name = utf8_prefix(name, 200);
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::set_layer_source(ProjectId pid, AssetId aid,
                             const std::string& layer, AssetId source,
                             std::optional<JobId> job)
{
  auto undo = job ? join_(pid, *job)
                  : command_(pid, "layer.source", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  if (!is_comp(a)) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", a.name}});
  }
  VALTZ_ASSIGN(project::Asset src, p->asset(source));
  VALTZ_TRY(check_source_(*p, a, src));
  auto ls = a.layers;
  auto it = find_layer(ls, layer);
  if (it == ls.end()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  // A clip dropped on a blank layer of a timeline: after what is there.
  const bool append = !job && !it->source && sequenced_(a, src);
  bool was_still = false;
  if (it->source) {
    auto old = p->asset(*it->source);
    was_still = old.ok() && old->kind == AssetKind::Image;
  }
  // A blank layer never named (its name empty: "Layer N" to the app)
  // takes its first content's name, as a new layer showing it does.
  if (it->empty() && it->name.empty()) {
    it->name = utf8_prefix(one_line(src.name), 64);
  }
  // What it shows now: marks were the old one's; where it starts stays.
  it->source = source;
  it->source_version = 0;
  it->time.in = -1;
  it->time.out = -1;
  it->time.rate = {0, 1};
  // On a timeline a still's length is its own -- a second, unless it has
  // one -- and a clip's its marks': a still's length is not a clip's.
  const bool still = is_timeline(a) && src.kind == AssetKind::Image;
  if (append) {
    VALTZ_ASSIGN(it->time.offset, content_end_(pid, aid));
    it->time.duration = 0;
  } else if (still && it->time.duration <= 0) {
    it->time.duration = second_of_(rate_of_(*p, a));
  } else if (is_timeline(a) && !still && was_still) {
    it->time.duration = 0;
  }
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  if (append || still) {
    VALTZ_TRY(grow_to_content_(pid, *p, aid));
  }
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::remove_layer(ProjectId pid, AssetId aid,
                         const std::string& layer)
{
  auto undo = command_(pid, "layer.remove", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  auto ls = a.layers;
  auto it = find_layer(ls, layer);
  if (it == ls.end()) {
    return make_error(Code::InvalidArgument, "no such layer to remove");
  }
  // The ONLY layer goes too -- a timeline's last clip, from the Layers
  // section, the timeline or the Atlas -- a blank one put in its place
  // first, so the composition keeps a layer for what comes next. Its
  // frame stays: one from before, which that layer set, is framed where
  // it is. An only layer already blank stays.
  if (ls.size() < 2) {
    if (!it->source) {
      return make_error(Code::InvalidArgument, msg::kRemoveLastLayer);
    }
    if (!a.canvas.framed() && a.kind != AssetKind::Audio) {
      VALTZ_ASSIGN(media::PixelSize own, own_frame_(*p, a, 0));
      if (own.width <= 0 || own.height <= 0) {
        return make_error(Code::InvalidArgument, msg::kRemoveLastLayer);
      }
      a.canvas.frame_w = own.width;
      a.canvas.frame_h = own.height;
      VALTZ_TRY(p->set_canvas(aid, a.canvas));
    }
    project::Layer blank;
    blank.id = next_layer_id(ls);
    ls.push_back(std::move(blank));
    it = find_layer(ls, layer);
  }
  // On a frame of its own any layer goes, and the frame stays; a stack
  // from before has its bottom one set the frame.
  const bool any = a.canvas.framed() || a.kind == AssetKind::Audio;
  if (it == ls.begin() && !any) {
    return remove_bottom_(*p, pid, a);
  }
  ls.erase(it);
  std::vector<project::Modifier> mods = a.modifiers;
  drop_layer_mods(mods, layer);
  VALTZ_TRY(p->set_modifiers(aid, std::move(mods)));
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  VALTZ_TRY(p->update_asset(aid, [&](project::Asset& x) -> Status {
    std::erase_if(x.transitions, [&](const project::Transition& t) {
      return t.from == layer || t.to == layer;
    });
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::remove_bottom_(project::Project& p, ProjectId pid,
                           const project::Asset& a)
{
  if (is_timeline(a)) {
    return make_error(Code::InvalidArgument, msg::kRemoveClipOwn);
  }
  // The canvas as it is: what everything above was placed on.
  VALTZ_ASSIGN(media::PixelSize canvas, own_frame_(p, a, 0));
  auto ls = a.layers;
  const std::string bottom = ls.front().id;
  ls.erase(ls.begin());
  project::Layer& up = ls.front();
  const std::string was = up.id;
  // Nothing beneath it to mask.
  up.mask = false;
  media::PixelSize content;
  if (up.source) {
    VALTZ_ASSIGN(content, shown_size_(p, *up.source, up.source_version, 0));
  }
  // Where it showed, as the bottom's crop: an upper layer with no crop is
  // centred at its own size, with one is placed on the canvas -- both
  // the same as a crop onto a canvas of that size. Clear around it.
  media::Crop c = crop_of(a, was);
  if (c.canvas.width == 0 || c.canvas.height == 0) {
    c.canvas = canvas;
  }
  if ((c.content.width == 0 || c.content.height == 0) &&
      content.width > 0) {
    c.content = content;
  }
  c.pad = {0, 0, 0, 0};
  const bool fits = c.content == canvas && c.canvas == canvas &&
                    c.scale_x == 1 && c.scale_y == 1 && c.offset_x == 0 &&
                    c.offset_y == 0 && c.rotate == 0;
  // Its modifiers become the bottom's; the old bottom's go.
  std::vector<project::Modifier> mods;
  for (auto m : a.modifiers) {
    if (m.layer == bottom) {
      continue;
    }
    if (m.layer == was) {
      if (m.kind == "crop") {
        continue;
      }
      m.layer = bottom;
    }
    mods.push_back(std::move(m));
  }
  if (!fits) {
    mods.push_back({"crop", bottom, media::to_json(c)});
  }
  up.id = bottom;
  VALTZ_TRY(p.set_modifiers(a.id, std::move(mods)));
  VALTZ_TRY(p.set_layers(a.id, std::move(ls)));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", a.id},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::set_layer_mask(ProjectId pid, AssetId aid,
                           const std::string& layer, bool mask)
{
  auto undo = command_(pid, mask ? "layer.mask" : "layer.unmask", aid,
                         layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  auto ls = a.layers;
  auto it = find_layer(ls, layer);
  if (it == ls.end()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  if (mask && it == ls.begin()) {
    return make_error(Code::InvalidArgument, msg::kMaskNeedsLayer);
  }
  it->mask = mask;
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::merge_layers(ProjectId pid, AssetId aid, const std::string& a_id,
                         const std::string& b_id)
{
  auto undo = command_(pid, "layer.merge", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, a_id));
  VALTZ_TRY(unlocked_(a, b_id));
  // A timeline's layers change over time: two are not one picture.
  if (is_timeline(a)) {
    return make_error(Code::InvalidArgument, msg::kMergeOnClip);
  }
  if (!is_comp(a)) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", a.name}});
  }
  VALTZ_ASSIGN(media::PixelSize frame, own_frame_(*p, a, 0));
  auto ls = a.layers;
  auto ia = find_layer(ls, a_id);
  auto ib = find_layer(ls, b_id);
  if (ia == ls.end() || ib == ls.end() || ia == ib) {
    return make_error(Code::InvalidArgument, "two layers to merge");
  }
  const std::size_t lo = std::min(ia, ib) - ls.begin();
  const std::size_t hi = std::max(ia, ib) - ls.begin();
  if (paged(a)) {
    // One picture for both: on the same pages, looking the same on each.
    auto keyed = [&](const std::string& id) {
      const auto k = crop_keys_of(a, id);
      return adjustment_keys_of(a, id).keys.size() > 1 ||
             k.place.keys.size() > 1 || k.turn.keys.size() > 1 ||
             k.edge.keys.size() > 1;
    };
    if (ls[lo].time.offset != ls[hi].time.offset ||
        ls[lo].time.duration != ls[hi].time.duration ||
        keyed(ls[lo].id) || keyed(ls[hi].id)) {
      return make_error(Code::InvalidArgument, msg::kMergeAcrossPages);
    }
  }
  // A mask may join them -- the upper one masking the lower, right
  // above it -- but not tie either to a layer outside the two.
  auto masks_below = [&](std::size_t i) {
    return i + 1 < ls.size() && ls[i + 1].mask;
  };
  const bool joined = ls[hi].mask && hi == lo + 1;
  if ((ls[hi].mask && !joined) || ls[lo].mask ||
      (masks_below(lo) && !joined) || masks_below(hi)) {
    return make_error(Code::InvalidArgument, msg::kMergeAcrossMask);
  }
  auto picture = [&](const project::Layer& l) -> Result<media::LayerPicture> {
    media::LayerPicture pic;
    pic.visible = l.visible;
    pic.mask = l.mask;
    pic.adjust = adjustments_of(a, l.id);
    pic.crop = crop_of(a, l.id);
    VALTZ_TRY(layer_picture_(pid, *p, a, l, frame, {}, pic, 0));
    return pic;
  };
  std::vector<media::LayerPicture> pics;
  media::StackCanvas sc;
  if (a.canvas.framed()) {
    // On the frame, as they lie on it.
    sc.frame_w = frame.width;
    sc.frame_h = frame.height;
  } else if (lo > 0) {
    // Over nothing: a clear canvas sets the size.
    media::LayerPicture clear;
    VALTZ_ASSIGN(clear.drawn,
                 media::render_markup_picture({}, frame, Json::array(), {}));
    pics.push_back(std::move(clear));
  }
  VALTZ_ASSIGN(media::LayerPicture lower, picture(ls[lo]));
  VALTZ_ASSIGN(media::LayerPicture upper, picture(ls[hi]));
  pics.push_back(std::move(lower));
  pics.push_back(std::move(upper));
  const fs::path out = p->blobs().make_tmp_path("png");
  VALTZ_TRY(media::flatten_layers(pics, out, sc));
  // The pixels: a flat picture of the project's, which the lower layer
  // shows now -- in its place, at its id.
  project::ImportOptions io;
  io.placement = project::Placement::Copy;
  io.name = std::format("{} (merged)", ls[lo].name.empty()
                                            ? a.name : ls[lo].name);
  VALTZ_ASSIGN(project::Asset merged, p->import_file(out, io));
  std::error_code ec;
  fs::remove(out, ec);
  VALTZ_TRY(p->update_asset(merged.id, [&](project::Asset& x) -> Status {
    x.cls = AssetClass::Flat;
    x.source_path.clear();
    x.folder = a.folder;
    x.from = Json{{"asset", a.id.str()}};
    return ok_status();
  }));
  const std::string lo_id = ls[lo].id, hi_id = ls[hi].id;
  project::Layer& m = ls[lo];
  m.source = merged.id;
  m.source_version = 0;
  m.mask = false;
  m.visible = true;
  ls.erase(ls.begin() + static_cast<std::ptrdiff_t>(hi));
  // Their looks are in the pixels now.
  std::vector<project::Modifier> mods = a.modifiers;
  drop_layer_mods(mods, lo_id);
  drop_layer_mods(mods, hi_id);
  VALTZ_TRY(p->set_modifiers(aid, std::move(mods)));
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

// ---- sizes and rates ----------------------------------------------------

Result<media::PixelSize>
Controller::shown_size_(project::Project& p, AssetId id,
                        std::uint32_t version, int depth)
{
  if (depth > kMaxNesting) {
    return make_error(Code::InvalidArgument, msg::kRecursiveAsset,
                      {{"name", id.str()}});
  }
  VALTZ_ASSIGN(project::Asset a, p.asset(id));
  if (is_comp(a)) {
    if (a.canvas.set()) {
      return media::PixelSize{a.canvas.width, a.canvas.height};
    }
    return own_frame_(p, a, depth + 1);
  }
  if (a.cls == AssetClass::Markup) {
    return media::PixelSize{a.markup ? a.markup->width : 0,
                            a.markup ? a.markup->height : 0};
  }
  VALTZ_ASSIGN(project::AssetVersion v, p.version(id, version));
  return media::PixelSize{v.info.frame.width, v.info.frame.height};
}

Result<media::PixelSize>
Controller::own_frame_(project::Project& p, const project::Asset& a,
                       int depth)
{
  if (a.canvas.framed()) {
    return a.canvas.frame();
  }
  if (!is_comp(a)) {
    return shown_size_(p, a.id, 0, depth);
  }
  // A stack from before: its bottom layer's picture, through its crop.
  const project::Layer* b = a.layers.empty() ? nullptr : &a.layers.front();
  media::PixelSize size;
  if (b && b->source) {
    VALTZ_ASSIGN(size, shown_size_(p, *b->source, b->source_version,
                                   depth + 1));
  }
  const std::string bottom = b ? b->id : std::string();
  const media::Crop c = crop_keys_of(a, bottom).at(0);
  // A bottom with no picture of its own -- empty, or markup alone -- is
  // its crop's canvas.
  if ((size.width <= 0 || size.height <= 0) && c.canvas.width > 0 &&
      c.canvas.height > 0) {
    return c.canvas;
  }
  if (size.width <= 0 || size.height <= 0) {
    return make_error(Code::Corrupt, "the picture has no size");
  }
  if (!c.identity()) {
    const auto pl = media::crop_placement(c, size.width, size.height);
    size = {static_cast<std::int32_t>(std::lround(pl.canvas_w)),
            static_cast<std::int32_t>(std::lround(pl.canvas_h))};
  }
  return size;
}

Rational
Controller::rate_of_(project::Project& p, const project::Asset& a)
{
  if (a.rate.num > 0) {
    return a.rate;
  }
  // From before: its bottom clip's.
  for (const auto& l : a.layers) {
    if (!l.source) {
      continue;
    }
    if (auto s = p.asset(*l.source); s.ok() && s->kind == AssetKind::Video) {
      if (s->cls == AssetClass::Composition) {
        return rate_of_(p, *s);
      }
      if (auto v = p.version(*l.source, l.source_version); v.ok() &&
          v->info.frame_rate.num > 0) {
        return v->info.frame_rate;
      }
    }
  }
  return a.kind == AssetKind::Audio ? Rational{1000, 1} : Rational{24, 1};
}

Result<media::PixelSize>
Controller::canvas_size(ProjectId pid, AssetId aid)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  return own_frame_(*p, a, 0);
}

Result<media::PixelSize>
Controller::own_frame(ProjectId pid, AssetId aid)
{
  return canvas_size(pid, aid);
}

media::StackCanvas
Controller::canvas_setting_(ProjectId pid, AssetId aid)
{
  project::Project* p = project(pid);
  if (!p) {
    return {};
  }
  auto a = p->asset(aid);
  return a.ok() ? a->canvas : media::StackCanvas{};
}

Status
Controller::set_canvas(ProjectId pid, AssetId aid, media::PixelSize size,
                       double anchor_x, double anchor_y)
{
  auto undo = command_(pid, "canvas", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (!is_comp(a) || a.kind == AssetKind::Audio) {
    return make_error(Code::InvalidArgument, msg::kCanvasNeedsPicture);
  }
  if (size.width <= 0 || size.height <= 0 || size.width > 32768 ||
      size.height > 32768) {
    return make_error(Code::InvalidArgument, msg::kCanvasSizeOutOfRange,
                      {{"width", std::to_string(size.width)},
                       {"height", std::to_string(size.height)}});
  }
  VALTZ_ASSIGN(media::PixelSize own, own_frame_(*p, a, 0));
  VALTZ_TRY(p->set_canvas(aid, media::resize_canvas(a.canvas, own, size,
                                                    anchor_x, anchor_y)));
  // A composition's frame is its size: the resize is made its frame.
  VALTZ_TRY(fold_canvas_(pid, *p, aid));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "canvas"}});
  return ok_status();
}

Status
Controller::fold_canvas_(ProjectId pid, project::Project& p, AssetId aid)
{
  VALTZ_ASSIGN(project::Asset a, p.asset(aid));
  const media::StackCanvas c = a.canvas;
  if (!c.framed() || !c.set() ||
      (c.width == c.frame_w && c.height == c.frame_h && c.x == 0 &&
       c.y == 0)) {
    return ok_status();
  }
  // The old frame, and where it lies on the canvas (its top left, y
  // down); the new frame is the canvas.
  const double fw = c.frame_w, fh = c.frame_h;
  const double cw = c.width, ch = c.height;
  std::vector<project::Modifier> mods;
  for (const auto& m : a.modifiers) {
    if (m.kind != "crop") {
      mods.push_back(m);
    }
  }
  for (const auto& l : a.layers) {
    media::PixelSize shown;
    if (l.source) {
      if (auto s = shown_size_(p, *l.source, l.source_version, 0); s.ok()) {
        shown = *s;
      }
    }
    media::KeyedCrop k = crop_keys_of(a, l.id);
    // Where a key puts the layer's centre on the canvas, as a crop on
    // the new frame (media/crop.h crop_placement): its old canvas -- its
    // own, else the old frame -- scaled with a decode at another size.
    auto moved = [&](media::Crop key) {
      const double s = key.content.width > 0 && shown.width > 0
          ? double(shown.width) / key.content.width : 1.0;
      const double kw = (key.canvas.width > 0 ? key.canvas.width : fw) * s;
      const double kh = (key.canvas.height > 0 ? key.canvas.height : fh) *
                        s;
      // Core Image's y is up, from the old frame's bottom.
      const double x = c.x + kw / 2 + key.offset_x * kw;
      const double y = c.y + fh - (kh / 2 - key.offset_y * kh);
      key.canvas = {};
      if (shown.width > 0) {
        key.content = shown;
      }
      key.offset_x = (x - cw / 2) / cw;
      key.offset_y = (y - ch / 2) / ch;
      return key;
    };
    if (k.place.keys.empty()) {
      // Centred at its own size on the old frame: placed there now.
      const double ox = (c.x + fw / 2 - cw / 2) / cw;
      const double oy = (c.y + fh / 2 - ch / 2) / ch;
      if (std::abs(ox) < 1e-9 && std::abs(oy) < 1e-9) {
        // As it was: its modifier kept whole.
        for (const auto& m : a.modifiers) {
          if (m.kind == "crop" && m.layer == l.id) {
            mods.push_back(m);
          }
        }
        continue;
      }
      media::Crop at;
      at.content = shown;
      at.offset_x = ox;
      at.offset_y = oy;
      k.place.keys.push_back({0, at});
      if (k.rate.num <= 0) {
        k.rate = rate_of_(p, a);
      }
      k.place.rate = k.turn.rate = k.edge.rate = k.rate;
    } else {
      for (auto& key : k.place.keys) {
        key.value = moved(key.value);
      }
    }
    // A still's crop is one value, as set_crop writes it; a timeline's
    // or a paged still's, its tracks.
    const bool flat = a.cls == AssetClass::Still && a.pages <= 1 &&
                      k.place.keys.size() <= 1 && k.turn.keys.size() <= 1 &&
                      k.edge.keys.size() <= 1;
    const Json j = flat ? media::to_json(k.at(0)) : media::to_json(k);
    if (j.is_object() && !j.empty()) {
      mods.push_back({"crop", l.id, j});
    }
  }
  VALTZ_TRY(p.set_modifiers(aid, std::move(mods)));
  // The frame the canvas, which stays SET -- the same size, at no
  // offset: it draws the same, and it says the composition was resized,
  // so a new take lies on it rather than sizing it again
  // (place_in_project).
  media::StackCanvas framed{c.width, c.height, 0, 0};
  framed.frame_w = c.width;
  framed.frame_h = c.height;
  VALTZ_TRY(p.set_canvas(aid, framed));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "canvas"}});
  return ok_status();
}

Status
Controller::reset_canvas(ProjectId pid, AssetId aid)
{
  auto undo = command_(pid, "canvas", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  // Back to the own frame -- which a composition keeps.
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  media::StackCanvas own;
  own.frame_w = a.canvas.frame_w;
  own.frame_h = a.canvas.frame_h;
  VALTZ_TRY(p->set_canvas(aid, own));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "canvas"}});
  return ok_status();
}

Status
Controller::set_timeline(ProjectId pid, AssetId aid, std::int64_t frames)
{
  auto undo = command_(pid, "timeline", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (!is_timeline(a)) {
    return make_error(Code::InvalidArgument, msg::kTimelineNeedsClip);
  }
  if (frames < 0 || frames > 1000 * 60 * 60 * 24) {
    return make_error(Code::InvalidArgument, msg::kTimelineOutOfRange);
  }
  VALTZ_TRY(p->set_timeline(aid, frames));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "timeline"}});
  return ok_status();
}

Status
Controller::set_composition_rate(ProjectId pid, AssetId aid, Rational rate)
{
  auto undo = command_(pid, "composition.rate", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (!is_timeline(a) || a.kind != AssetKind::Video) {
    return make_error(Code::InvalidArgument, msg::kRateNeedsTimeline);
  }
  const double fps = rate.to_double();
  if (rate.num <= 0 || rate.den <= 0 || fps < 1 || fps > 240) {
    return make_error(Code::InvalidArgument, msg::kRateOutOfRange,
                      {{"rate", std::format("{:g}", fps)}});
  }
  const Rational was = rate_of_(*p, a);
  if (!(was == rate)) {
    VALTZ_TRY(retime_composition_(*p, aid, was, rate));
  }
  // The project's timeline: the project's output runs at its rate.
  if (project_composition(pid) == aid) {
    VALTZ_ASSIGN(project::OutputSettings o, p->output());
    if (!(o.fps == rate)) {
      o.fps = rate;
      VALTZ_TRY(p->set_output(o));
    }
  }
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "rate"}});
  return ok_status();
}

Status
Controller::retime_composition_(project::Project& p, AssetId aid,
                                Rational was, Rational rate)
{
  const double from = was.to_double(), to = rate.to_double();
  if (from <= 0 || to <= 0) {
    return ok_status();
  }
  // A frame at `from` -- a count of them from the timeline's start, or
  // from a layer's -- the nearest at `to`.
  const auto at = [&](std::int64_t f, double fr) {
    return static_cast<std::int64_t>(
        std::llround(static_cast<double>(f) * to / fr));
  };
  // A track's keys -- a look's, a crop's three, a speed's, a sound's,
  // all {"frame"} in "keys" / "rotate_keys" / "clip_keys" -- at the rate
  // it was keyed at (the timeline's where it says none), then at `to`.
  const auto rekey = [&](Json& params) {
    const auto num = jget<std::int64_t>(params, "rate_num", 0);
    const auto den = jget<std::int64_t>(params, "rate_den", 0);
    const double kr = num > 0 && den > 0
                          ? static_cast<double>(num) /
                                static_cast<double>(den)
                          : from;
    for (const char* k : {"keys", "rotate_keys", "clip_keys"}) {
      auto it = params.find(k);
      if (it == params.end() || !it->is_array()) {
        continue;
      }
      for (auto& key : *it) {
        if (key.is_object() && key.contains("frame") &&
            key["frame"].is_number()) {
          key["frame"] =
              std::max<std::int64_t>(0, at(key["frame"].get<std::int64_t>(),
                                           kr));
        }
      }
    }
    if (params.contains("rate_num")) {
      params["rate_num"] = rate.num;
      params["rate_den"] = rate.den;
    }
  };
  VALTZ_TRY(p.update_asset(aid, [&](project::Asset& x) -> Status {
    for (auto& l : x.layers) {
      // Its start, and its end where it is set (0: its own span, which
      // its marks and speed measure in seconds already).
      const std::int64_t start = at(l.time.offset, from);
      if (l.time.duration > 0) {
        const std::int64_t end = at(l.time.offset + l.time.duration, from);
        l.time.duration = std::max<std::int64_t>(1, end - start);
      }
      l.time.offset = start;
    }
    if (x.timeline_frames > 0) {
      x.timeline_frames =
          std::max<std::int64_t>(1, at(x.timeline_frames, from));
    }
    for (auto& m : x.modifiers) {
      if (m.params.is_object()) {
        rekey(m.params);
      }
    }
    x.rate = rate;
    return ok_status();
  }));
  // Shown elsewhere with marks read at its rate: kept at the old one.
  VALTZ_ASSIGN(auto all, p.assets());
  for (const auto& c : all) {
    if (c.id == aid || c.layers.empty()) {
      continue;
    }
    const bool pins = std::ranges::any_of(c.layers, [&](const auto& l) {
      return l.source == aid && l.time.rate.num <= 0 &&
             (l.time.in >= 0 || l.time.out >= 0);
    });
    if (!pins) {
      continue;
    }
    VALTZ_TRY(p.update_asset(c.id, [&](project::Asset& x) -> Status {
      for (auto& l : x.layers) {
        if (l.source == aid && l.time.rate.num <= 0 &&
            (l.time.in >= 0 || l.time.out >= 0)) {
          l.time.rate = was;
        }
      }
      return ok_status();
    }));
  }
  return ok_status();
}

// ---- pages ---------------------------------------------------------------

Result<std::int64_t>
Controller::add_page(ProjectId pid, AssetId aid,
                     std::optional<std::int64_t> after)
{
  auto undo = command_(pid, "page.add", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (a.cls != AssetClass::Still) {
    return make_error(Code::InvalidArgument, msg::kPagesNeedStill);
  }
  if (a.pages >= kMaxPages) {
    return make_error(Code::InvalidArgument, msg::kTooManyPages,
                      {{"pages", std::to_string(kMaxPages)}});
  }
  // The new page's index: after `after`, else after the last.
  const std::int64_t at =
      std::clamp<std::int64_t>(after ? *after + 1 : a.pages, 0, a.pages);
  // Pages share one frame: a stack from before has its bottom layer set
  // it, which a page's look could move -- framed where it is now.
  media::StackCanvas canvas = a.canvas;
  if (!canvas.framed()) {
    VALTZ_ASSIGN(media::PixelSize own, own_frame_(*p, a, 0));
    canvas.frame_w = own.width;
    canvas.frame_h = own.height;
  }
  auto ls = a.layers;
  auto mods = a.modifiers;
  for (auto& l : ls) {
    project::LayerTime& t = l.time;
    if (t.offset >= at) {
      ++t.offset;  // later: it moves with its pages
    } else if (t.duration <= 0 || t.offset + t.duration > at) {
      // Across it: one page longer, its keys where its pages went.
      if (t.duration > 0) {
        ++t.duration;
      }
      shift_layer_keys(mods, l.id, at - t.offset, +1);
    }
  }
  VALTZ_TRY(p->update_asset(aid, [&](project::Asset& x) -> Status {
    x.layers = std::move(ls);
    x.modifiers = std::move(mods);
    x.canvas = canvas;
    x.pages = a.pages + 1;
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "pages"}});
  return at;
}

Status
Controller::remove_page(ProjectId pid, AssetId aid, std::int64_t page)
{
  auto undo = command_(pid, "page.remove", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (a.cls != AssetClass::Still) {
    return make_error(Code::InvalidArgument, msg::kPagesNeedStill);
  }
  if (page < 0 || page >= a.pages) {
    return make_error(Code::InvalidArgument, msg::kNoSuchPage,
                      {{"page", std::to_string(page + 1)}});
  }
  if (a.pages < 2) {
    return make_error(Code::InvalidArgument, msg::kRemoveLastPage);
  }
  std::vector<project::Layer> ls;
  auto mods = a.modifiers;
  std::set<std::string> gone;
  for (auto l : a.layers) {
    project::LayerTime& t = l.time;
    if (t.offset > page) {
      --t.offset;  // later: it moves with its pages
    } else if (on_page(t, page, a.pages)) {
      // On it: one page shorter -- gone with it, when it was its only.
      const std::int64_t end = t.duration > 0
          ? std::min(t.offset + t.duration, a.pages) : a.pages;
      if (end - t.offset <= 1) {
        gone.insert(l.id);
        continue;
      }
      if (t.duration > 0) {
        --t.duration;
      }
      shift_layer_keys(mods, l.id, page - t.offset, -1);
    }
    ls.push_back(std::move(l));
  }
  // A locked layer is not removed with its page.
  for (const auto& id : gone) {
    VALTZ_TRY(unlocked_(a, id));
  }
  for (const auto& id : gone) {
    drop_layer_mods(mods, id);
  }
  VALTZ_TRY(p->update_asset(aid, [&](project::Asset& x) -> Status {
    x.layers = std::move(ls);
    x.modifiers = std::move(mods);
    std::erase_if(x.transitions, [&](const project::Transition& t) {
      return gone.count(t.from) || gone.count(t.to);
    });
    x.pages = a.pages - 1;
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "pages"}});
  return ok_status();
}

Status
Controller::set_layer_pages(ProjectId pid, AssetId aid,
                            const std::string& layer, std::int64_t first,
                            std::int64_t count)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (a.cls != AssetClass::Still) {
    return make_error(Code::InvalidArgument, msg::kPagesNeedStill);
  }
  if (first < 0 || first >= a.pages) {
    return make_error(Code::InvalidArgument, msg::kNoSuchPage,
                      {{"page", std::to_string(first + 1)}});
  }
  auto it = std::ranges::find(a.layers, layer, &project::Layer::id);
  if (it == a.layers.end()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  project::LayerTime t = it->time;
  t.offset = first;
  t.duration = std::max<std::int64_t>(0, count);  // 0: to the last page
  return set_layer_time(pid, aid, layer, t);
}

// ---- markup ---------------------------------------------------------------

Result<std::string>
Controller::markup_layer(ProjectId pid, AssetId aid,
                         const std::vector<std::string>& selected,
                         std::optional<std::int64_t> page)
{
  // `page`: a still's page, or a timeline's frame.
  auto undo = command_(pid, "markup.layer", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (!is_comp(a) || a.kind == AssetKind::Audio) {
    return make_error(Code::InvalidArgument, msg::kMarkupNeedsPicture);
  }
  VALTZ_ASSIGN(media::PixelSize frame, own_frame_(*p, a, 0));
  auto ls = a.layers;
  // A still with pages draws on the page shown: a layer elsewhere is not
  // drawn on, and a new one is that page's alone. A timeline draws at the
  // player's frame: on a still showing there; a new one runs a second.
  const bool pages = paged(a) && page.has_value();
  const bool timed = is_timeline(a) && page.has_value();
  const std::int64_t at =
      pages ? std::clamp<std::int64_t>(*page, 0, a.pages - 1)
      : timed ? std::max<std::int64_t>(0, *page) : 0;
  const std::int64_t second = second_of_(rate_of_(*p, a));
  auto here = [&](const project::Layer& l) {
    if (timed) {
      // A markup or a blank: from its start, for its length (a blank's
      // none: on to the end).
      return l.time.offset <= at &&
             (l.time.duration <= 0 || at < l.time.offset + l.time.duration);
    }
    return !pages || on_page(l.time, at, a.pages);
  };
  auto shows_markup = [&](const project::Layer& l) {
    if (!l.source || !here(l)) {
      return false;
    }
    auto s = p->asset(*l.source);
    return s.ok() && s->cls == AssetClass::Markup;
  };
  // A markup of the composition's frame, new.
  auto new_markup = [&]() -> Result<AssetId> {
    project::Asset m;
    m.name = std::format("{} markup", a.name);
    m.kind = AssetKind::Image;
    m.cls = AssetClass::Markup;
    m.folder = a.folder;
    project::Markup mk;
    mk.width = frame.width;
    mk.height = frame.height;
    m.markup = std::move(mk);
    VALTZ_ASSIGN(project::Asset made, p->add_asset(std::move(m), 64));
    post_("assets.changed", JobId{}, {{"project", pid},
                                      {"asset", made.id},
                                      {"reason", "defined"}});
    return made.id;
  };
  // The top one of the selection: empty, it takes a markup; showing one,
  // it is drawn on.
  std::ptrdiff_t top = -1;
  for (std::size_t i = 0; i < ls.size(); ++i) {
    if (std::find(selected.begin(), selected.end(), ls[i].id) !=
        selected.end()) {
      top = static_cast<std::ptrdiff_t>(i);
    }
  }
  // The selected one LOCKED is not drawn on, nor given a markup: said
  // so. Unselected, a locked top markup is passed over for a new one.
  if (top >= 0 &&
      ((ls[top].empty() && here(ls[top])) || shows_markup(ls[top]))) {
    VALTZ_TRY(unlocked_(a, ls[top].id));
  }
  std::string id;
  bool changed = false;
  if (top >= 0 && ls[top].empty() && here(ls[top])) {
    VALTZ_ASSIGN(AssetId m, new_markup());
    ls[top].source = m;
    // A blank that ran on to the end: a still's second, from here.
    if (timed && ls[top].time.duration <= 0) {
      ls[top].time.offset = at;
      ls[top].time.duration = second;
    }
    id = ls[top].id;
    changed = true;
  } else if (top >= 0 && shows_markup(ls[top])) {
    id = ls[top].id;
  } else if (!ls.empty() && shows_markup(ls.back()) && !ls.back().locked) {
    id = ls.back().id;
  } else {
    VALTZ_ASSIGN(AssetId m, new_markup());
    project::Layer l;
    l.id = ls.empty() ? std::string() : next_layer_id(ls);
    l.source = m;
    if (pages) {
      l.time.offset = at;
      l.time.duration = 1;
    } else if (timed) {
      l.time.offset = at;
      l.time.duration = second;
    }
    id = l.id;
    ls.push_back(std::move(l));
    changed = true;
  }
  if (changed) {
    VALTZ_TRY(p->set_layers(aid, std::move(ls)));
    if (timed) {
      VALTZ_TRY(grow_to_content_(pid, *p, aid));
    }
    post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                      {"reason", "layers"}});
  }
  return id;
}

Result<std::pair<AssetId, project::Markup>>
Controller::markup_at_(project::Project& p, const project::Asset& comp,
                       const std::string& layer)
{
  for (const auto& l : comp.layers) {
    if (l.id != layer || !l.source) {
      continue;
    }
    VALTZ_ASSIGN(project::Asset m, p.asset(*l.source));
    if (m.cls != AssetClass::Markup) {
      break;
    }
    project::Markup mk = m.markup.value_or(project::Markup{});
    if (mk.width <= 0 || mk.height <= 0) {
      // A size it never had: the frame it is drawn on.
      VALTZ_ASSIGN(media::PixelSize f, own_frame_(p, comp, 0));
      mk.width = f.width;
      mk.height = f.height;
    }
    return std::pair{m.id, std::move(mk)};
  }
  return make_error(Code::InvalidArgument, "not a markup layer");
}

Status
Controller::put_markup_(ProjectId pid, project::Project& p, AssetId comp,
                        AssetId markup, project::Markup mk)
{
  VALTZ_TRY(p.update_asset(markup, [&](project::Asset& x) -> Status {
    x.markup = std::move(mk);
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", markup},
                                    {"reason", "modified"}});
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", comp},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::paint_stroke(ProjectId pid, AssetId aid,
                         const std::string& layer, const media::Stroke& s)
{
  auto undo = command_(pid, "markup.paint", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  VALTZ_ASSIGN(auto at, markup_at_(*p, a, layer));
  auto& [mid, mk] = at;
  const fs::path raster = mk.raster.empty()
                              ? fs::path() : p->blobs().path_of(mk.raster);
  const fs::path out = p->blobs().make_tmp_path("png");
  VALTZ_TRY(media::paint_stroke(raster, {mk.width, mk.height}, s, out));
  VALTZ_ASSIGN(mk.raster, p->blobs().adopt_file(out, "png"));
  return put_markup_(pid, *p, aid, mid, std::move(mk));
}

Status
Controller::set_markup_objects(ProjectId pid, AssetId aid,
                               const std::string& layer, const Json& objects)
{
  auto undo = command_(pid, "markup.objects", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  VALTZ_ASSIGN(auto at, markup_at_(*p, a, layer));
  auto& [mid, mk] = at;
  mk.objects = media::normalize_objects(objects);
  return put_markup_(pid, *p, aid, mid, std::move(mk));
}

std::string
Controller::objects_stamp(const Json& objects)
{
  const auto bytes = to_cbor(objects);
  return ContentHash::of(bytes.data(), bytes.size()).hex().substr(0, 16);
}

Result<std::pair<Json, std::string>>
Controller::markup_objects(ProjectId pid, AssetId markup)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset m, p->asset(markup));
  if (m.cls != AssetClass::Markup || !m.markup) {
    return make_error(Code::InvalidArgument, "not a markup");
  }
  std::string stamp = m.markup->stamp.empty()
                          ? objects_stamp(m.markup->objects)
                          : m.markup->stamp;
  return std::pair{std::move(m.markup->objects), std::move(stamp)};
}

Result<Controller::MarkupPatched>
Controller::patch_markup_objects(ProjectId pid, AssetId aid,
                                 const std::string& layer, const Json& upsert,
                                 const std::vector<std::string>& remove)
{
  auto undo = command_(pid, "markup.objects", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  // The markup the layer shows -- patched in its own write, read once.
  std::optional<AssetId> source;
  for (const auto& l : a.layers) {
    if (l.id == layer) {
      source = l.source;
    }
  }
  if (!source) {
    return make_error(Code::InvalidArgument, "not a markup layer");
  }
  MarkupPatched out;
  const std::set<std::string> gone(remove.begin(), remove.end());
  VALTZ_TRY(p->update_asset(*source, [&](project::Asset& m) -> Status {
    if (m.cls != AssetClass::Markup || !m.markup) {
      return make_error(Code::InvalidArgument, "not a markup layer");
    }
    Json& objects = m.markup->objects;
    for (const auto& o : objects) {
      if (gone.count(jget<std::string>(o, "id", ""))) {
        out.removed.push_back(jget<std::string>(o, "id", ""));
      }
    }
    std::set<std::string> changed;
    objects = media::patch_objects(std::move(objects), upsert, gone, changed);
    for (const auto& o : objects) {
      if (changed.count(jget<std::string>(o, "id", ""))) {
        out.changed.push_back(o);
      }
    }
    out.count = objects.size();
    m.markup->stamp = project::Markup::fresh_stamp();
    out.stamp = m.markup->stamp;
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", *source},
                                    {"reason", "modified"}});
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return out;
}

Status
Controller::arrange_markup(ProjectId pid, AssetId aid,
                           const std::string& layer,
                           const std::vector<std::string>& objects,
                           const std::string& how)
{
  const char* kind = how.starts_with("distribute") ? "markup.distribute"
                     : how == "to-top" || how == "to-bottom" ||
                             how == "up" || how == "down"
                         ? "markup.arrange"
                         : "markup.align";
  auto undo = command_(pid, kind, aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  VALTZ_ASSIGN(auto at, markup_at_(*p, a, layer));
  auto& [mid, mk] = at;
  VALTZ_ASSIGN(Json arranged,
               media::arrange_objects(mk.objects, objects, how,
                                      {mk.width, mk.height}));
  if (arranged == mk.objects) {
    return ok_status();
  }
  mk.objects = std::move(arranged);
  return put_markup_(pid, *p, aid, mid, std::move(mk));
}

Status
Controller::markup_connectors(ProjectId pid, AssetId aid,
                              const std::string& layer,
                              const std::vector<std::string>& objects,
                              bool add)
{
  auto undo = command_(pid, add ? "markup.connectors" : "markup.unconnect",
                       aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  VALTZ_ASSIGN(auto at, markup_at_(*p, a, layer));
  auto& [mid, mk] = at;
  const std::set<std::string> named(objects.begin(), objects.end());
  Json changed = mk.objects;
  for (auto& o : changed) {
    if (!named.count(jget<std::string>(o, "id", ""))) {
      continue;
    }
    if (add) {
      o = media::with_default_connectors(o);
    } else {
      o.erase("connectors");
    }
  }
  changed = media::normalize_objects(changed);
  if (changed == mk.objects) {
    return ok_status();
  }
  mk.objects = std::move(changed);
  return put_markup_(pid, *p, aid, mid, std::move(mk));
}

Status
Controller::materialize_markup(ProjectId pid, AssetId aid,
                               const std::string& layer,
                               const std::vector<std::string>& objects)
{
  auto undo = command_(pid, "markup.pixels", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  VALTZ_ASSIGN(auto at, markup_at_(*p, a, layer));
  auto& [mid, mk] = at;
  // Drawn: the ones named; kept: the rest.
  const std::set<std::string> named(objects.begin(), objects.end());
  std::set<std::string> kept;
  Json rest = Json::array();
  for (const auto& o : mk.objects) {
    const auto id = jget<std::string>(o, "id", "");
    if (!named.count(id)) {
      kept.insert(id);
      rest.push_back(o);
    }
  }
  if (rest.size() == mk.objects.size()) {
    return ok_status();
  }
  const fs::path raster = mk.raster.empty()
                              ? fs::path() : p->blobs().path_of(mk.raster);
  const fs::path out = p->blobs().make_tmp_path("png");
  VALTZ_TRY(media::render_markup(raster, {mk.width, mk.height},
                                 drawn_objects_(*p, mk.objects), kept, out));
  VALTZ_ASSIGN(mk.raster, p->blobs().adopt_file(out, "png"));
  mk.objects = std::move(rest);
  return put_markup_(pid, *p, aid, mid, std::move(mk));
}

Result<fs::path>
Controller::markup_drawing(ProjectId pid, AssetId aid,
                           const std::string& layer)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_ASSIGN(auto at, markup_at_(*p, a, layer));
  const auto& mk = at.second;
  return mk.raster.empty() ? fs::path() : p->blobs().path_of(mk.raster);
}

namespace {

// An object id the markup does not have yet ("d1", "d2", ...).
std::string
new_drawing_id(const Json& objects)
{
  std::set<std::string> ids;
  for (const auto& o : objects) {
    ids.insert(jget<std::string>(o, "id", ""));
  }
  for (int n = 1;; ++n) {
    if (auto id = std::format("d{}", n); !ids.count(id)) {
      return id;
    }
  }
}

// A lifted drawing: its picture's blob, in `box` moved `dx`, `dy`.
Json
drawing_object(const std::string& id, const project::BlobRef& image,
               const media::DrawingBox& box, double dx, double dy)
{
  return {{"id", id},
          {"kind", "drawing"},
          {"x0", box.x + dx},
          {"y0", box.y + dy},
          {"x1", box.x + box.w + dx},
          {"y1", box.y + box.h + dy},
          {"image", image}};
}

bool
is_drawing(const Json& o)
{
  return jget<std::string>(o, "kind", "") == "drawing";
}

}

Json
Controller::drawn_objects_(project::Project& p, const Json& objects)
{
  Json out = objects;
  if (!out.is_array()) {
    return out;
  }
  for (auto& o : out) {
    if (is_drawing(o)) {
      if (const auto b = jget(o, "image", project::BlobRef{}); !b.empty()) {
        o["file"] = p.blobs().path_of(b).string();
      }
    }
  }
  return out;
}

Result<std::string>
Controller::paste_drawing(ProjectId pid, AssetId aid,
                          const std::string& layer, const fs::path& png,
                          double dx, double dy)
{
  auto undo = command_(pid, "markup.paste", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  std::error_code ec;
  if (png.empty() || !fs::exists(png, ec)) {
    return make_error(Code::NotFound, "no drawing to paste");
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  VALTZ_ASSIGN(auto at, markup_at_(*p, a, layer));
  auto& [mid, mk] = at;
  // Cut to what is painted, and floating: lifted where it lands.
  const fs::path piece = p->blobs().make_tmp_path("png");
  VALTZ_ASSIGN(media::DrawingBox box,
               media::crop_drawing(png, {mk.width, mk.height}, piece));
  if (box.empty()) {
    return make_error(Code::NotFound, "no drawing to paste");
  }
  VALTZ_ASSIGN(project::BlobRef image, p->blobs().adopt_file(piece, "png"));
  const std::string id = new_drawing_id(mk.objects);
  mk.objects.push_back(drawing_object(id, image, box, dx, dy));
  VALTZ_TRY(put_markup_(pid, *p, aid, mid, std::move(mk)));
  return id;
}

Result<std::string>
Controller::paste_drawing_data(ProjectId pid, AssetId aid,
                               const std::string& layer,
                               std::span<const std::uint8_t> png, double dx,
                               double dy)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  const fs::path tmp = p->blobs().make_tmp_path("png");
  {
    std::ofstream f(tmp, std::ios::binary);
    f.write(reinterpret_cast<const char*>(png.data()),
            static_cast<std::streamsize>(png.size()));
    if (!f) {
      return make_error(Code::Io, "cannot write the drawing");
    }
  }
  auto made = paste_drawing(pid, aid, layer, tmp, dx, dy);
  std::error_code ec;
  fs::remove(tmp, ec);
  return made;
}

Status
Controller::clear_drawing(ProjectId pid, AssetId aid,
                          const std::string& layer,
                          std::optional<std::array<double, 2>> point,
                          int reach)
{
  auto undo = command_(pid, "markup.clear", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  VALTZ_ASSIGN(auto at, markup_at_(*p, a, layer));
  auto& [mid, mk] = at;
  if (mk.raster.empty()) {
    return ok_status();
  }
  if (!point) {
    mk.raster = {};
    return put_markup_(pid, *p, aid, mid, std::move(mk));
  }
  // The one drawing there, the others kept.
  const fs::path rest = p->blobs().make_tmp_path("png");
  VALTZ_ASSIGN(media::DrawingBox box,
               media::lift_drawing(p->blobs().path_of(mk.raster),
                                   {mk.width, mk.height}, (*point)[0],
                                   (*point)[1], reach, rest, {}));
  if (box.empty()) {
    return ok_status();
  }
  VALTZ_ASSIGN(mk.raster, p->blobs().adopt_file(rest, "png"));
  return put_markup_(pid, *p, aid, mid, std::move(mk));
}

Result<media::DrawingBox>
Controller::drawing_at(ProjectId pid, AssetId aid, const std::string& layer,
                       double x, double y, int reach)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_ASSIGN(auto at, markup_at_(*p, a, layer));
  const auto& mk = at.second;
  if (mk.raster.empty()) {
    return media::DrawingBox{};
  }
  return media::drawing_at(p->blobs().path_of(mk.raster),
                           {mk.width, mk.height}, x, y, reach);
}

Result<std::string>
Controller::lift_drawing(ProjectId pid, AssetId aid, const std::string& layer,
                         double x, double y, int reach)
{
  // The objects' kind: the move that follows at once joins it.
  auto undo = command_(pid, "markup.objects", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  VALTZ_ASSIGN(auto at, markup_at_(*p, a, layer));
  auto& [mid, mk] = at;
  if (mk.raster.empty()) {
    return make_error(Code::NotFound, msg::kNoDrawingThere);
  }
  const fs::path rest = p->blobs().make_tmp_path("png");
  const fs::path piece = p->blobs().make_tmp_path("png");
  VALTZ_ASSIGN(media::DrawingBox box,
               media::lift_drawing(p->blobs().path_of(mk.raster),
                                   {mk.width, mk.height}, x, y, reach, rest,
                                   piece));
  if (box.empty()) {
    return make_error(Code::NotFound, msg::kNoDrawingThere);
  }
  VALTZ_ASSIGN(project::BlobRef image, p->blobs().adopt_file(piece, "png"));
  VALTZ_ASSIGN(mk.raster, p->blobs().adopt_file(rest, "png"));
  const std::string id = new_drawing_id(mk.objects);
  mk.objects.push_back(drawing_object(id, image, box, 0, 0));
  VALTZ_TRY(put_markup_(pid, *p, aid, mid, std::move(mk)));
  return id;
}

Status
Controller::place_drawings(ProjectId pid, AssetId aid,
                           const std::string& layer)
{
  auto undo = command_(pid, "markup.place", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_ASSIGN(auto at, markup_at_(*p, a, layer));
  auto& [mid, mk] = at;
  // Drawn into the raster: the lifted drawings alone, in their order.
  std::set<std::string> kept;
  Json rest = Json::array();
  for (const auto& o : mk.objects) {
    if (!is_drawing(o)) {
      kept.insert(jget<std::string>(o, "id", ""));
      rest.push_back(o);
    }
  }
  if (rest.size() == mk.objects.size()) {
    return ok_status();
  }
  VALTZ_TRY(unlocked_(a, layer));
  const fs::path raster = mk.raster.empty()
                              ? fs::path() : p->blobs().path_of(mk.raster);
  const fs::path out = p->blobs().make_tmp_path("png");
  VALTZ_TRY(media::render_markup(raster, {mk.width, mk.height},
                                 drawn_objects_(*p, mk.objects), kept, out));
  VALTZ_ASSIGN(mk.raster, p->blobs().adopt_file(out, "png"));
  mk.objects = std::move(rest);
  return put_markup_(pid, *p, aid, mid, std::move(mk));
}

Result<fs::path>
Controller::copy_drawings(ProjectId pid, AssetId aid,
                          const std::string& layer,
                          std::optional<std::array<double, 2>> point,
                          int reach, const std::vector<std::string>& lifted)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_ASSIGN(auto at, markup_at_(*p, a, layer));
  const auto& mk = at.second;
  // The named lifted ones, and the one there as a lifted one would be.
  const std::set<std::string> named(lifted.begin(), lifted.end());
  Json drawn = Json::array();
  for (const auto& o : drawn_objects_(*p, mk.objects)) {
    if (is_drawing(o) && named.count(jget<std::string>(o, "id", ""))) {
      drawn.push_back(o);
    }
  }
  const fs::path piece = p->blobs().make_tmp_path("png");
  if (point && !mk.raster.empty()) {
    VALTZ_ASSIGN(media::DrawingBox box,
                 media::lift_drawing(p->blobs().path_of(mk.raster),
                                     {mk.width, mk.height}, (*point)[0],
                                     (*point)[1], reach, {}, piece));
    if (!box.empty()) {
      Json o = drawing_object("there", project::BlobRef{}, box, 0, 0);
      o["file"] = piece.string();
      drawn.insert(drawn.begin(), std::move(o));
    }
  }
  std::error_code ec;
  if (drawn.empty()) {
    fs::remove(piece, ec);
    return fs::path();
  }
  const fs::path out = p->blobs().make_tmp_path("png");
  Status st = media::render_markup({}, {mk.width, mk.height}, drawn, {},
                                   out);
  fs::remove(piece, ec);
  VALTZ_TRY(st);
  return out;
}

Result<std::string>
Controller::duplicate_layer(ProjectId pid, AssetId aid,
                            const std::string& layer,
                            const std::string& name)
{
  auto undo = command_(pid, "layer.duplicate", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (!is_comp(a)) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", a.name}});
  }
  auto ls = a.layers;
  auto it = find_layer(ls, layer);
  if (it == ls.end()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  project::Layer copy = *it;
  copy.id = next_layer_id(ls);
  copy.mask = false;
  copy.locked = false;  // a copy to change
  if (!name.empty()) {
    copy.name = one_line(name);
  }
  // A markup: a copy of its own, drawn on apart from the original.
  if (copy.source) {
    VALTZ_ASSIGN(project::Asset src, p->asset(*copy.source));
    if (src.cls == AssetClass::Markup) {
      project::Asset m;
      m.name = src.name;
      m.kind = src.kind;
      m.cls = AssetClass::Markup;
      m.folder = src.folder;
      m.markup = src.markup;
      VALTZ_ASSIGN(project::Asset made, p->add_asset(std::move(m), 64));
      post_("assets.changed", JobId{}, {{"project", pid},
                                        {"asset", made.id},
                                        {"reason", "defined"}});
      copy.source = made.id;
      copy.source_version = 0;
    }
  }
  const std::string id = copy.id;
  ls.insert(it + 1, std::move(copy));
  // Its looks and tracks, the copy's too.
  std::vector<project::Modifier> mods = a.modifiers;
  for (const auto& m : a.modifiers) {
    if (m.layer == layer) {
      project::Modifier c = m;
      c.layer = id;
      mods.push_back(std::move(c));
    }
  }
  VALTZ_TRY(p->update_asset(aid, [&](project::Asset& r) -> Status {
    r.layers = std::move(ls);
    r.modifiers = std::move(mods);
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return id;
}

// ---- renderings -----------------------------------------------------------

Result<ContentHash>
Controller::render_key_(project::Project& p, AssetId id,
                        std::uint32_t version, int depth)
{
  if (depth > kMaxNesting) {
    return make_error(Code::InvalidArgument, msg::kRecursiveAsset,
                      {{"name", id.str()}});
  }
  return p.content_key(id, version);
}

Result<fs::path>
Controller::cached_(ProjectId pid, const std::string& key,
                    const std::function<Status(const fs::path&)>& make)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  // One maker at a time: two asking for one rendering get one.
  std::lock_guard<std::recursive_mutex> lk(_render_mu);
  if (is_ephemeral_(pid)) {
    // Kept in the package: nothing of the session in the shared cache.
    const fs::path dir = p->blobs().tmp_dir() / "renders";
    const fs::path out = dir / key;
    std::error_code ec;
    if (fs::exists(out, ec)) {
      return out;
    }
    fs::create_directories(dir, ec);
    const fs::path part = dir / (".part-" + key);
    const int partial = t_partial;
    if (auto st = make(part); !st.ok()) {
      fs::remove(part, ec);
      return st.error();
    }
    if (t_partial != partial) {
      const fs::path once = dir / std::format("partial-{}-{}",
                                              JobId::make().str(), key);
      fs::rename(part, once, ec);
      return ec ? Result<fs::path>(make_error(Code::Io, ec.message()))
                : Result<fs::path>(once);
    }
    fs::rename(part, out, ec);
    if (ec) {
      return make_error(Code::Io, std::format("cannot keep {}: {}",
                                              out.string(), ec.message()));
    }
    return out;
  }
  if (auto hit = _cache->find(key)) {
    return *hit;
  }
  // Made under its own extension (a writer picks its container by it),
  // then staged.
  const fs::path staged = _cache->staging_path(key);
  const fs::path part = staged.parent_path() / (".part-" + key);
  std::error_code ec;
  const int partial = t_partial;
  if (auto st = make(part); !st.ok()) {
    fs::remove(part, ec);
    return st.error();
  }
  if (t_partial != partial) {
    // Drawn without a missing file: not what its sources make, so not
    // kept under their key -- handed out once from the working copy.
    const fs::path dir = p->blobs().tmp_dir() / "partial";
    fs::create_directories(dir, ec);
    const fs::path out = dir / std::format("{}-{}",
                                           JobId::make().str(), key);
    fs::rename(part, out, ec);
    if (ec) {
      return make_error(Code::Io, std::format("cannot keep {}: {}",
                                              out.string(), ec.message()));
    }
    return out;
  }
  fs::rename(part, staged, ec);
  if (ec) {
    return make_error(Code::Io, std::format("cannot stage {}: {}",
                                            key, ec.message()));
  }
  return _cache->commit(key);
}

Result<fs::path>
Controller::rendered_(ProjectId pid, AssetId id, std::uint32_t version,
                      int depth)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(id));
  if (a.cls == AssetClass::Flat || a.cls == AssetClass::Generated) {
    return p->media_path(id, version);
  }
  VALTZ_ASSIGN(ContentHash key, render_key_(*p, id, version, depth));
  if (a.cls == AssetClass::Markup) {
    const project::Markup mk = a.markup.value_or(project::Markup{});
    return cached_(pid, cache::CacheStore::key_for(key, "markup.png"),
                   [&](const fs::path& out) -> Status {
      const fs::path raster = mk.raster.empty()
                                  ? fs::path() : p->blobs().path_of(mk.raster);
      return media::render_markup(raster, {mk.width, mk.height},
                                  drawn_objects_(*p, mk.objects), {}, out);
    });
  }
  if (a.cls == AssetClass::Still) {
    return rendered_page_(pid, id, 0, depth);  // its first page
  }
  // A composition: its sound alone, or a movie with its sound.
  if (a.kind == AssetKind::Audio) {
    VALTZ_ASSIGN(fs::path mix, mixed_(pid, id, depth));
    if (mix.empty()) {
      return make_error(Code::NotFound, msg::kAssetHasNoContent);
    }
    return mix;
  }
  // Named for its 709 (2026-10-12): one cached before, drawn into the
  // named BT.709 space -- lighter, the shadows most -- is not found. In
  // the project's intermediate format when that is ProRes, else ProRes
  // 422 HQ (OutputSettings): another flavour is a file of its own.
  VALTZ_ASSIGN(project::OutputSettings o, p->output());
  const std::string prores =
      media::is_intermediate_format(o.intermediate) &&
              media::is_prores(o.intermediate)
          ? o.intermediate
          : std::string(media::kDefaultIntermediate);
  const std::string file = prores == media::kDefaultIntermediate
      ? "movie-709.mov" : std::format("movie-709-{}.mov", prores);
  return cached_(pid, cache::CacheStore::key_for(key, file),
                 [&](const fs::path& out) -> Status {
    VALTZ_ASSIGN(media::MovieStack stack,
                 movie_stack_(pid, id, true, std::nullopt, depth + 1));
    VALTZ_ASSIGN(fs::path sound, mixed_(pid, id, depth));
    VALTZ_ASSIGN(media::PixelSize size, shown_size_(*p, id, 0, depth));
    return media::encode_movie_stack(stack, rate_of_(*p, a), size, sound,
                                     out, prores);
  });
}

Result<fs::path>
Controller::mask_rendered_(ProjectId pid, AssetId id)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(id));
  if (a.cls == AssetClass::Markup) {
    VALTZ_ASSIGN(fs::path drawn, rendered_(pid, id, 0, 0));
    VALTZ_ASSIGN(ContentHash key, render_key_(*p, id, 0, 0));
    return cached_(pid, cache::CacheStore::key_for(key, "mask.png"),
                   [&](const fs::path& out) -> Status {
      return media::write_silhouette_png(drawn, out);
    });
  }
  if (a.cls != AssetClass::Composition || a.kind != AssetKind::Video) {
    return rendered_(pid, id, 0, 0);
  }
  VALTZ_ASSIGN(ContentHash key, render_key_(*p, id, 0, 0));
  return cached_(pid, cache::CacheStore::key_for(key, "mask-709.mov"),
                 [&](const fs::path& out) -> Status {
    VALTZ_ASSIGN(media::MovieStack stack,
                 movie_stack_(pid, id, true, std::nullopt, 1));
    stack.silhouette = true;
    for (std::size_t i = 0; i < stack.layers.size() && i < a.layers.size();
         ++i) {
      const auto& l = a.layers[i];
      if (stack.layers[i].id != l.id || !l.source) {
        continue;
      }
      auto s = p->asset(*l.source);
      stack.layers[i].matte = s.ok() && s->cls == AssetClass::Markup;
    }
    VALTZ_ASSIGN(media::PixelSize size, shown_size_(*p, id, 0, 0));
    return media::encode_movie_stack(stack, rate_of_(*p, a), size,
                                     fs::path(), out);
  });
}

std::optional<AssetId>
Controller::masked_clip_(project::Project& p, AssetId id)
{
  auto a = p.asset(id);
  if (!a.ok() || a->cls != AssetClass::Composition ||
      a->kind != AssetKind::Video) {
    return std::nullopt;
  }
  for (const auto& l : a->layers) {
    if (!l.source) {
      continue;
    }
    auto s = p.asset(*l.source);
    if (s.ok() && s->kind == AssetKind::Video &&
        s->cls != AssetClass::Markup) {
      return *l.source;
    }
  }
  return std::nullopt;
}

Status
Controller::upright_input_(ProjectId pid, engine::JobInput& in, bool copy)
{
  if (in.info.type != media::MediaType::Video) {
    return ok_status();
  }
  if (in.info.turn < 0) {
    in.info.turn = media::movie_turn(in.path);
    if (in.info.turn != 0) {
      VALTZ_ASSIGN(in.info, media::probe_file(in.path));
    }
  }
  if (!copy || in.info.turn == 0) {
    return ok_status();
  }
  const media::MediaInfo info = in.info;
  const fs::path clip = in.path;
  VALTZ_ASSIGN(fs::path up,
               cached_(pid, cache::CacheStore::key_for(in.hash,
                                                       "upright-709.mov"),
                       [&](const fs::path& out) -> Status {
    // A stack of the clip alone: its frames framed by it, upright.
    media::MovieStack stack;
    media::MovieLayer l;
    l.file = clip;
    l.video = true;
    stack.layers.push_back(std::move(l));
    stack.frames = info.frame_count;
    stack.rate = info.frame_rate;
    return media::encode_movie_stack(
        stack, info.frame_rate, {info.frame.width, info.frame.height},
        info.has_audio ? clip : fs::path(), out);
  }));
  VALTZ_LOG_INFO("build", "{} drawn upright ({} degrees) for the model",
                 clip.filename().string(), info.turn);
  VALTZ_ASSIGN(in.info, media::probe_file(up));
  VALTZ_ASSIGN(in.hash, hash_file(up));
  in.path = up;
  return ok_status();
}

Result<fs::path>
Controller::rendered_page_(ProjectId pid, AssetId id, std::int64_t page,
                           int depth)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(id));
  if (a.cls != AssetClass::Still) {
    return rendered_(pid, id, 0, depth);
  }
  VALTZ_ASSIGN(ContentHash key, render_key_(*p, id, 0, depth));
  const std::int64_t at = std::clamp<std::int64_t>(page, 0, a.pages - 1);
  const std::string variant = a.pages > 1 ? std::format("page-{}.png", at)
                                          : std::string("still.png");
  return cached_(pid, cache::CacheStore::key_for(key, variant),
                 [&](const fs::path& out) -> Status {
    VALTZ_ASSIGN(auto pics, stack_pictures_(pid, id, std::nullopt,
                                            std::nullopt, {}, depth + 1,
                                            at));
    return media::flatten_layers(pics, out, a.canvas);
  });
}

Result<fs::path>
Controller::mixed_(ProjectId pid, AssetId id, int depth)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  // (Its key read for the nesting it refuses.)
  VALTZ_TRY(render_key_(*p, id, 0, depth));
  VALTZ_ASSIGN(media::SoundPlan raw, sound_plan_(pid, id, depth + 1));
  bool any = false;
  for (const auto& l : raw.layers) {
    any = any || !l.file.empty();
  }
  if (!any || raw.seconds <= 0) {
    return fs::path();
  }
  // Keyed by its SOUND -- the plan, its shaped spans, its files -- not
  // the composition's content: a look or a markup changed is the same
  // mix (it was made again for each, the player made again with it).
  VALTZ_ASSIGN(media::SoundPlan plan, shaped_plan_(pid, std::move(raw)));
  const ContentHash key = sound_key(plan);
  bool silent = false;
  // "mix-2": a layer starting partway in now keeps its first volume from
  // its first sample (media/sound.mm); the mixes made before are left.
  VALTZ_ASSIGN(fs::path out,
               cached_(pid, cache::CacheStore::key_for(key, "mix-2.wav"),
                       [&](const fs::path& out) -> Status {
    VALTZ_ASSIGN(bool made, media::mix_sound(plan, out));
    if (!made) {
      // Nothing sounded: an empty file says so, cached as the answer.
      silent = true;
      std::FILE* f = std::fopen(out.c_str(), "wb");
      if (f) {
        std::fclose(f);
      }
    }
    return ok_status();
  }));
  std::error_code ec;
  if (silent || fs::file_size(out, ec) == 0) {
    return fs::path();
  }
  return out;
}

Result<fs::path>
Controller::rendered_frame_(ProjectId pid, AssetId id, std::uint32_t version,
                            std::int64_t frame, int depth)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(id));
  if (!clip_like(a)) {
    return rendered_(pid, id, version, depth);
  }
  frame = std::max<std::int64_t>(0, frame);
  VALTZ_ASSIGN(ContentHash key, render_key_(*p, id, version, depth));
  const std::string variant = std::format("frame-{}.png", frame);
  if (a.cls == AssetClass::Composition) {
    // Named for its black and its 709 (2026-10-12): a frame cached
    // before -- drawn clear, a JPEG of it white; or from a composition's
    // movie drawn lighter -- is not found.
    return cached_(pid, cache::CacheStore::key_for(
                            key, std::format("frame-{}-black-709.png",
                                             frame)),
                   [&](const fs::path& out) -> Status {
      VALTZ_ASSIGN(media::MovieStack stack,
                   movie_stack_(pid, id, true, std::nullopt, depth + 1));
      return media::write_stack_frame(stack, rate_of_(*p, a), frame, out);
    });
  }
  VALTZ_ASSIGN(project::AssetVersion v, p->version(id, version));
  VALTZ_ASSIGN(fs::path src, p->media_path(id, version));
  const double fps = v.info.frame_rate.num > 0
                         ? v.info.frame_rate.to_double() : 24.0;
  return cached_(pid, cache::CacheStore::key_for(key, variant),
                 [&](const fs::path& out) -> Status {
    return media::write_movie_frame(src, (frame + 0.5) / fps, out);
  });
}

Result<fs::path>
Controller::rendered(ProjectId pid, AssetId id, std::uint32_t version)
{
  return rendered_(pid, id, version, 0);
}

std::shared_ptr<media::MarkupCanvas>
Controller::markup_canvas_(AssetId markup)
{
  std::lock_guard lk(_canvases_mu);
  auto it = std::ranges::find(_canvases, markup,
                              &decltype(_canvases)::value_type::first);
  std::shared_ptr<media::MarkupCanvas> c;
  if (it != _canvases.end()) {
    c = it->second;
    _canvases.erase(it);
  } else {
    c = std::make_shared<media::MarkupCanvas>();
  }
  // The latest last; three kept (a 4K page's two bitmaps are 66 MB).
  _canvases.emplace_back(markup, c);
  if (_canvases.size() > 3) {
    _canvases.erase(_canvases.begin());
  }
  return c;
}

Status
Controller::layer_picture_(ProjectId pid, project::Project& p,
                           const project::Asset& comp,
                           const project::Layer& l, media::PixelSize frame,
                           const std::set<std::string>& hidden,
                           media::LayerPicture& pic, int depth)
{
  if (!l.source) {
    return ok_status();
  }
  VALTZ_ASSIGN(project::Asset s, p.asset(*l.source));
  if (s.cls == AssetClass::Markup) {
    // Drawn in memory with the objects the app is not drawing itself.
    const project::Markup mk = s.markup.value_or(project::Markup{});
    const media::PixelSize size =
        mk.width > 0 && mk.height > 0 ? media::PixelSize{mk.width, mk.height}
                                      : frame;
    const fs::path raster = raster_or_nothing(
        mk.raster.empty() ? fs::path() : p.blobs().path_of(mk.raster));
    const bool drawn = std::any_of(
        mk.objects.begin(), mk.objects.end(), [&](const Json& o) {
          return !hidden.count(jget<std::string>(o, "id", ""));
        });
    if (!drawn && !raster.empty()) {
      pic.file = raster;
      return ok_status();
    }
    const auto canvas = markup_canvas_(s.id);
    if (auto k = canvas->kept(mk.stamp, raster, size, hidden)) {
      pic.drawn = std::move(*k);
      return ok_status();
    }
    VALTZ_ASSIGN(pic.drawn, canvas->draw(raster, size,
                                         drawn_objects_(p, mk.objects),
                                         hidden, mk.stamp));
    return ok_status();
  }
  if (sound_like(s)) {
    return ok_status();  // a sound has no picture
  }
  if (clip_like(s)) {
    // A still shows the frame at its mark-in.
    VALTZ_ASSIGN(pic.file, or_nothing(rendered_frame_(
                               pid, s.id, l.source_version,
                               std::max<std::int64_t>(0, l.time.in),
                               depth + 1)));
    return ok_status();
  }
  (void)comp;
  if (paged(s)) {
    // A still with pages: the page at its mark-in, as a clip's frame.
    VALTZ_ASSIGN(pic.file, or_nothing(rendered_page_(
                               pid, s.id,
                               std::max<std::int64_t>(0, l.time.in),
                               depth + 1)));
    return ok_status();
  }
  VALTZ_ASSIGN(pic.file, or_nothing(rendered_(pid, s.id, l.source_version,
                                              depth + 1)));
  return ok_status();
}

Result<std::vector<media::LayerPicture>>
Controller::stack_pictures_(ProjectId pid, AssetId aid,
                            const std::optional<LayerLook>& look,
                            const std::optional<std::string>& only,
                            const std::set<std::string>& hidden, int depth,
                            std::int64_t page)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (depth > kMaxNesting) {
    return make_error(Code::InvalidArgument, msg::kRecursiveAsset,
                      {{"name", aid.str()}});
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  std::vector<media::LayerPicture> pics;
  if (!is_comp(a)) {
    // Shown as it is.
    media::LayerPicture pic;
    VALTZ_ASSIGN(pic.file, rendered_frame_(pid, aid, 0, 0, depth));
    pics.push_back(std::move(pic));
    return pics;
  }
  VALTZ_ASSIGN(media::PixelSize frame, own_frame_(*p, a, depth));
  // A still with pages: the layers on that page, each looking as its
  // keys say there -- counted from its own first page.
  const bool pages = paged(a);
  const std::int64_t at =
      pages ? std::clamp<std::int64_t>(page, 0, a.pages - 1) : 0;
  for (const auto& l : a.layers) {
    media::LayerPicture pic;
    // Alone, a mask is shown as what it is, not as a mask.
    pic.visible = only ? l.id == *only : l.visible;
    pic.mask = !only && l.mask;
    if (pages) {
      // Off the page it draws nothing -- a mask masks nothing.
      pic.visible = pic.visible && on_page(l.time, at, a.pages);
      const auto u = static_cast<double>(at - l.time.offset);
      pic.adjust = adjustment_keys_of(a, l.id).at(u);
      pic.crop = crop_keys_of(a, l.id).at(u);
    } else {
      pic.adjust = adjustments_of(a, l.id);
      pic.crop = crop_of(a, l.id);
    }
    if (look && look->layer == l.id) {
      pic.adjust = look->adjust;
      pic.crop = look->crop;
    }
    VALTZ_TRY(layer_picture_(pid, *p, a, l, frame, hidden, pic, depth));
    pics.push_back(std::move(pic));
  }
  if (pics.empty() && !a.canvas.framed()) {
    pics.emplace_back();
  }
  // Without a frame of its own, the bottom one sets the canvas, even
  // with nothing drawn yet.
  if (!a.canvas.framed() && pics.front().file.empty() &&
      !pics.front().drawn) {
    VALTZ_ASSIGN(pics.front().drawn, media::render_markup_picture(
                                         {}, frame, Json::array(), {}));
  }
  return pics;
}

Status
Controller::flatten(ProjectId pid, AssetId aid, const fs::path& out,
                    const std::optional<LayerLook>& look,
                    const std::optional<std::string>& only,
                    const std::set<std::string>& hidden, std::int64_t page)
{
  VALTZ_ASSIGN(auto pics, stack_pictures_(pid, aid, look, only, hidden, 0,
                                          page));
  // On its canvas -- one layer alone too, where it lies on it (moved
  // off the frame, it is still there).
  return media::flatten_layers(pics, out, canvas_setting_(pid, aid));
}

// ---- a still as a PDF (media/pdf.h) -----------------------------------

Status
Controller::pdf_layer_(ProjectId pid, project::Project& p,
                       const project::Layer& l, media::PixelSize frame,
                       media::PdfLayer& out, int depth)
{
  using Kind = media::PdfLayer::Kind;
  if (!l.source) {
    return ok_status();
  }
  VALTZ_ASSIGN(project::Asset s, p.asset(*l.source));
  if (s.cls == AssetClass::Markup) {
    // Its objects as vectors, over its raster as it is.
    const project::Markup mk = s.markup.value_or(project::Markup{});
    out.kind = Kind::Markup;
    out.size = mk.width > 0 && mk.height > 0
                   ? media::PixelSize{mk.width, mk.height} : frame;
    out.file = mk.raster.empty() ? fs::path() : p.blobs().path_of(mk.raster);
    out.objects = drawn_objects_(p, mk.objects);
    return ok_status();
  }
  if (sound_like(s)) {
    return ok_status();  // a sound has no picture
  }
  if (clip_like(s)) {
    // A still shows the frame at its mark-in: pixels.
    out.kind = Kind::Picture;
    VALTZ_ASSIGN(out.file, rendered_frame_(pid, s.id, l.source_version,
                                           std::max<std::int64_t>(
                                               0, l.time.in),
                                           depth + 1));
    return ok_status();
  }
  if (s.cls == AssetClass::Still) {
    // A still composition: its own layers in its place -- a still with
    // pages, the page at its mark-in.
    const std::int64_t page =
        paged(s) ? std::max<std::int64_t>(0, l.time.in) : 0;
    VALTZ_ASSIGN(media::PdfLayer st, pdf_stack_(pid, s.id, page,
                                                depth + 1));
    out.kind = Kind::Stack;
    out.layers = std::move(st.layers);
    out.canvas = st.canvas;
    return ok_status();
  }
  out.kind = Kind::Picture;
  VALTZ_ASSIGN(out.file, rendered_(pid, s.id, l.source_version, depth + 1));
  return ok_status();
}

Result<media::PdfLayer>
Controller::pdf_stack_(ProjectId pid, AssetId aid, std::int64_t page,
                       int depth)
{
  using Kind = media::PdfLayer::Kind;
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (depth > kMaxNesting) {
    return make_error(Code::InvalidArgument, msg::kRecursiveAsset,
                      {{"name", aid.str()}});
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  media::PdfLayer st;
  st.kind = Kind::Stack;
  if (!is_comp(a)) {
    // Alone on its page: a markup's objects as vectors, anything else
    // as it is drawn.
    media::PdfLayer l;
    if (a.cls == AssetClass::Markup) {
      const project::Markup mk = a.markup.value_or(project::Markup{});
      l.kind = Kind::Markup;
      l.size = {mk.width, mk.height};
      l.file = mk.raster.empty() ? fs::path()
                                 : p->blobs().path_of(mk.raster);
      l.objects = drawn_objects_(*p, mk.objects);
    } else {
      l.kind = Kind::Picture;
      VALTZ_ASSIGN(l.file, rendered_frame_(pid, aid, 0, 0, depth));
    }
    st.layers.push_back(std::move(l));
    return st;
  }
  // The layers as stack_pictures_ lays them: on the page, looking as
  // their keys say there.
  VALTZ_ASSIGN(media::PixelSize frame, own_frame_(*p, a, depth));
  const bool pages = paged(a);
  const std::int64_t at =
      pages ? std::clamp<std::int64_t>(page, 0, a.pages - 1) : 0;
  for (const auto& l : a.layers) {
    media::PdfLayer pl;
    pl.visible = l.visible;
    pl.mask = l.mask;
    if (pages) {
      pl.visible = pl.visible && on_page(l.time, at, a.pages);
      const auto u = static_cast<double>(at - l.time.offset);
      pl.adjust = adjustment_keys_of(a, l.id).at(u);
      pl.crop = crop_keys_of(a, l.id).at(u);
    } else {
      pl.adjust = adjustments_of(a, l.id);
      pl.crop = crop_of(a, l.id);
    }
    VALTZ_TRY(pdf_layer_(pid, *p, l, frame, pl, depth));
    st.layers.push_back(std::move(pl));
  }
  if (st.layers.empty() && !a.canvas.framed()) {
    st.layers.emplace_back();
  }
  // Without a frame of its own, the bottom sets the canvas: one with
  // nothing on it, a clear one the frame's size.
  if (!a.canvas.framed() && st.layers.front().kind == Kind::Empty) {
    st.layers.front().kind = Kind::Markup;
    st.layers.front().size = frame;
  }
  st.canvas = a.canvas;
  return st;
}

Result<media::PdfDocument>
Controller::pdf_document(ProjectId pid, AssetId aid)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (a.kind != AssetKind::Image) {
    return make_error(Code::InvalidArgument, msg::kExportNeedsPicture,
                      {{"format", "pdf"}});
  }
  media::PdfDocument doc;
  doc.title = a.name;
  const std::int64_t pages = paged(a) ? a.pages : 1;
  for (std::int64_t i = 0; i < pages; ++i) {
    VALTZ_ASSIGN(media::PdfLayer page, pdf_stack_(pid, aid, i, 0));
    doc.pages.push_back(std::move(page));
  }
  return doc;
}

Result<IOSurfaceRef>
Controller::flatten_surface(ProjectId pid, AssetId aid,
                            const std::optional<LayerLook>& look,
                            const std::optional<std::string>& only,
                            const std::set<std::string>& hidden,
                            std::int64_t page, double scale)
{
  VALTZ_ASSIGN(auto pics, stack_pictures_(pid, aid, look, only, hidden, 0,
                                          page));
  return media::flatten_layers_surface(pics, canvas_setting_(pid, aid),
                                       scale);
}

Result<media::MovieStack>
Controller::movie_stack(ProjectId pid, AssetId aid, bool for_job,
                        const std::optional<LiveTracks>& live,
                        const std::set<std::string>& hidden)
{
  return movie_stack_(pid, aid, for_job, live, 0, hidden);
}

std::int64_t
Controller::second_of_(Rational rate)
{
  const double fps = rate.num > 0 ? rate.to_double() : 24.0;
  return std::max<std::int64_t>(1, std::llround(fps));
}

Result<Controller::TimedSource>
Controller::timed_source_(ProjectId pid, project::Project& p,
                          const project::Layer& l, bool for_job,
                          media::PixelSize frame, int depth, bool sound_only,
                          const std::set<std::string>& hidden,
                          PlainSources* plain)
{
  TimedSource t;
  if (!l.source) {
    return t;
  }
  const std::pair key{*l.source, l.source_version};
  if (plain) {
    if (const auto at = plain->find(key); at != plain->end()) {
      return at->second;
    }
  }
  VALTZ_ASSIGN(project::Asset s, p.asset(*l.source));
  if (s.cls == AssetClass::Markup) {
    const project::Markup mk = s.markup.value_or(project::Markup{});
    const media::PixelSize size =
        mk.width > 0 && mk.height > 0 ? media::PixelSize{mk.width, mk.height}
                                      : frame;
    const fs::path raster = raster_or_nothing(
        mk.raster.empty() ? fs::path() : p.blobs().path_of(mk.raster));
    if (mk.objects.empty()) {
      t.file = raster;
    } else if (for_job) {
      // Drawn into a file the job reads.
      VALTZ_ASSIGN(t.file, or_nothing(rendered_(pid, s.id, 0, depth + 1)));
    } else {
      const auto canvas = markup_canvas_(s.id);
      if (auto k = canvas->kept(mk.stamp, raster, size, hidden)) {
        t.drawn = std::move(*k);
      } else {
        VALTZ_ASSIGN(t.drawn, canvas->draw(raster, size,
                                           drawn_objects_(p, mk.objects),
                                           hidden, mk.stamp));
      }
    }
    return t;
  }
  if (s.cls == AssetClass::Still) {
    // With pages: the page at its mark-in, a picture for its span.
    VALTZ_ASSIGN(t.file, or_nothing(rendered_page_(
                             pid, s.id, std::max<std::int64_t>(0, l.time.in),
                             depth + 1)));
    return t;
  }
  // A clip in a composition of sound gives its sound alone, marked in
  // milliseconds as any sound there is.
  const bool clip_sound = sound_only && s.kind == AssetKind::Video;
  // A PART the scissors made is its clip itself, between the part's
  // marks -- never drawn into a movie of its own: a cut of a long clip
  // had each part encoded whole before the timeline played (the
  // scissors' wait was the clip's length, the app's beachball).
  if (const project::Layer* in = part_layer(p, s)) {
    VALTZ_ASSIGN(project::Asset raw, p.asset(*in->source));
    t.timed_by = raw.id;
    VALTZ_ASSIGN(t.file, or_nothing(p.media_path(raw.id,
                                                 in->source_version)));
    VALTZ_ASSIGN(project::AssetVersion v,
                 p.version(raw.id, in->source_version));
    // A part of sound (a composition of sound alone) is a sound,
    // whatever it shows; marked in milliseconds, as any sound there is.
    const bool heard = clip_sound || s.kind == AssetKind::Audio;
    t.video = raw.kind == AssetKind::Video && !heard;
    t.audio_only = raw.kind == AssetKind::Audio || heard;
    t.seconds = seconds_of(v, t.video);
    t.mark_rate = t.video && v.info.frame_rate.num > 0
                      ? v.info.frame_rate : Rational{1000, 1};
    // The part's own marks: the clip's frames, a sound's milliseconds.
    const bool fps = raw.kind == AssetKind::Video &&
                     s.kind != AssetKind::Audio &&
                     v.info.frame_rate.num > 0;
    const Rational ir = in->time.rate.num > 0
                            ? in->time.rate
                            : fps ? v.info.frame_rate : Rational{1000, 1};
    t.span_in = in->time.in;
    t.span_out = in->time.out;
    t.span_rate = ir;
    return t;
  }
  if (s.cls == AssetClass::Composition) {
    const Rational r = rate_of_(p, s);
    t.timed_by = s.id;
    VALTZ_ASSIGN(std::int64_t n, length_of_(pid, s.id, depth + 1));
    t.seconds = static_cast<double>(n) / r.to_double();
    if (clip_sound) {
      // Its mix, not the movie: nothing of its picture is drawn.
      VALTZ_ASSIGN(t.file, mixed_(pid, s.id, depth + 1));
      t.audio_only = true;
      t.mark_rate = {1000, 1};
      return t;
    }
    VALTZ_ASSIGN(t.file, or_nothing(rendered_(pid, s.id, 0, depth + 1)));
    t.video = s.kind == AssetKind::Video && !t.file.empty();
    t.audio_only = s.kind == AssetKind::Audio;
    t.mark_rate = r;
    return t;
  }
  VALTZ_ASSIGN(project::AssetVersion v,
               p.version(s.id, l.source_version > 0 ? l.source_version
                                                    : s.head));
  VALTZ_ASSIGN(t.file, or_nothing(p.media_path(s, v)));
  t.video = s.kind == AssetKind::Video && !clip_sound;
  t.audio_only = s.kind == AssetKind::Audio || clip_sound;
  if (t.video || t.audio_only) {
    t.timed_by = s.id;
    t.seconds = seconds_of(v, t.video);
    t.mark_rate = t.video && v.info.frame_rate.num > 0
                      ? v.info.frame_rate : Rational{1000, 1};
  }
  if (t.file.empty()) {
    // Missing: nothing drawn or heard, at the time it would take (its
    // record's length and marks).
    t.video = false;
    t.audio_only = false;
    return t;
  }
  if (plain) {
    plain->emplace(key, t);
  }
  return t;
}

bool
Controller::sounds_(project::Project& p, const project::Asset& a, int depth)
{
  if (depth > kMaxNesting) {
    return false;
  }
  if (a.kind == AssetKind::Audio) {
    return true;
  }
  if (a.kind != AssetKind::Video) {
    return false;
  }
  if (!is_comp(a)) {
    auto v = p.version(a.id);
    return v.ok() && v->info.has_audio;
  }
  return std::ranges::any_of(a.layers, [&](const project::Layer& l) {
    if (!l.source || !l.visible || l.mask) {
      return false;
    }
    auto s = p.asset(*l.source);
    return s.ok() && sounds_(p, *s, depth + 1);
  });
}

namespace {

// What a timed source holds, in its seconds: [lo, hi) -- a part's, its
// span of the clip (TimedSource's span_in / span_out, inclusive).
std::pair<double, double>
content_span(double seconds, std::int64_t span_in, std::int64_t span_out,
             double span_rate)
{
  const double lo = span_in >= 0 ? static_cast<double>(span_in) / span_rate
                                 : 0.0;
  const double hi = span_out >= 0
      ? std::min(seconds, static_cast<double>(span_out + 1) / span_rate)
      : seconds;
  return {lo, hi};
}

}  // namespace

Result<std::int64_t>
Controller::length_of_(ProjectId pid, AssetId aid, int depth)
{
  VALTZ_ASSIGN(media::MovieStack m,
               movie_stack_(pid, aid, true, std::nullopt, depth));
  project::Project* p = project(pid);
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  return media::timeline_frames(m, rate_of_(*p, a));
}

media::LayerTiming
Controller::timing_over_(const project::LayerTime& t, const TimedSource& src,
                         Rational rate, media::KeyedSpeed speed)
{
  const Rational marks = t.rate.num > 0 ? t.rate : src.mark_rate;
  if (src.span_in < 0 && src.span_out < 0) {
    return media::resolve_timing(t.offset, t.duration, t.in, t.out, marks,
                                 rate, src.seconds, std::move(speed));
  }
  // A part shown as its clip: the layer's marks -- the part's own frames
  // -- counted from its span's start, cut at its end. Counted in the
  // clip's frames, or the span's own units where they are finer (a span
  // ending between two frames: thousandths of one).
  const Rational span = src.span_rate.num > 0 ? src.span_rate
                                              : src.mark_rate;
  const Rational unit = span.to_double() > src.mark_rate.to_double()
                            ? span : src.mark_rate;
  const auto in_units = [&](std::int64_t f, Rational of) {
    return std::llround(static_cast<double>(f) * unit.to_double() /
                        of.to_double());
  };
  const std::int64_t from =
      src.span_in >= 0 ? in_units(src.span_in, span) : 0;
  const std::int64_t span_out =
      src.span_out >= 0 ? in_units(src.span_out + 1, span) - 1 : -1;
  const std::int64_t in = from + (t.in >= 0 ? in_units(t.in, marks) : 0);
  std::int64_t out = t.out >= 0 ? from + in_units(t.out + 1, marks) - 1
                                : span_out;
  if (span_out >= 0) {
    out = std::min(out, span_out);
  }
  return media::resolve_timing(t.offset, t.duration, in, out, unit,
                               rate, src.seconds, std::move(speed));
}

Result<media::MovieStack>
Controller::movie_stack_(ProjectId pid, AssetId aid, bool for_job,
                         const std::optional<LiveTracks>& live, int depth,
                         const std::set<std::string>& hidden)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (depth > kMaxNesting) {
    return make_error(Code::InvalidArgument, msg::kRecursiveAsset,
                      {{"name", aid.str()}});
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (!is_timeline(a)) {
    return make_error(Code::InvalidArgument, msg::kTimelineNeedsClip);
  }
  const Rational rate = rate_of_(*p, a);
  media::PixelSize frame;
  if (a.kind != AssetKind::Audio) {
    VALTZ_ASSIGN(frame, own_frame_(*p, a, depth));
  }
  media::MovieStack m;
  m.canvas = a.canvas;
  m.frames = a.timeline_frames;
  m.rate = rate;
  std::map<std::string, std::size_t> index;
  PlainSources plain;
  // The beats and bookmarks each source has attached (DESIGN §4v, §4w),
  // read once a call: the screen's stack only.
  struct Attached {
    std::optional<media::Beats>  beats;
    std::vector<media::Bookmark> bookmarks;
  };
  std::map<AssetId, Attached> attached;
  for (const auto& l : a.layers) {
    media::MovieLayer ml;
    ml.id = l.id;
    ml.visible = l.visible;
    ml.mask = l.mask;
    if (live && live->look && live->layer == l.id) {
      ml.adjust = live->adjust;
      ml.crop = live->crop;
    } else {
      ml.adjust = adjustment_keys_of(a, l.id);
      ml.crop = crop_keys_of(a, l.id);
    }
    VALTZ_ASSIGN(TimedSource src,
                 timed_source_(pid, *p, l, for_job, frame, depth,
                               a.kind == AssetKind::Audio, hidden, &plain));
    ml.file = src.file;
    ml.drawn = src.drawn;
    ml.video = src.video;
    ml.audio_only = src.audio_only;
    ml.timing = timing_over_(l.time, src, rate, speed_keys_of(a, l.id));
    if (!for_job && src.seconds > 0) {
      const Rational sr = src.span_rate.num > 0 ? src.span_rate
                                                : src.mark_rate;
      std::tie(ml.content_in, ml.content_out) = content_span(
          src.seconds, src.span_in, src.span_out, sr.to_double());
    }
    if (!for_job && !src.timed_by.is_nil()) {
      auto at = attached.find(src.timed_by);
      if (at == attached.end()) {
        Attached got;
        if (auto s = p->asset(src.timed_by); s.ok()) {
          got.beats = beats_of_(*p, *s);
          got.bookmarks = bookmarks_of_(*p, *s);
        }
        at = attached.emplace(src.timed_by, std::move(got)).first;
      }
      if (at->second.beats) {
        ml.beats = media::beats_on_timeline(at->second.beats->times,
                                            ml.timing);
      }
      ml.bookmarks = media::bookmarks_on_timeline(at->second.bookmarks,
                                                  ml.timing);
    }
    index[l.id] = m.layers.size();
    m.layers.push_back(std::move(ml));
  }
  for (const auto& t : a.transitions) {
    auto f = index.find(t.from);
    auto g = index.find(t.to);
    if (f != index.end() && g != index.end()) {
      m.transitions.push_back(
          {f->second, g->second,
           media::transition_kind(t.kind).value_or(
               media::TransitionSpec::Kind::Cut)});
    }
  }
  return m;
}

Result<media::SoundPlan>
Controller::sound_plan(ProjectId pid, AssetId aid)
{
  return sound_plan_(pid, aid, 0);
}

Result<fs::path>
Controller::sound_mix(ProjectId pid, AssetId aid)
{
  return mixed_(pid, aid, 0);
}

Result<media::SoundPlan>
Controller::shaped_plan_(ProjectId pid, media::SoundPlan plan)
{
  for (auto& l : plan.layers) {
    if (l.file.empty() || !media::shapes(l)) {
      continue;
    }
    // By what shapes it -- the keys' pitch and bands, not their volume
    // (the player's ramps): a gain changed is the same span.
    // Nor where the layer starts on the timeline: slid, the same span.
    media::KeyedSound shaping = l.sound;
    for (auto& key : shaping.keys) {
      key.value.volume = 1;
    }
    media::LayerTiming span = l.timing;
    span.start = 0;
    // Its room, where it rings.
    std::string room;
    if (std::ranges::any_of(l.sound.keys, [](const auto& key) {
          return key.value.reverberates();
        })) {
      room = std::format("|room|{}|{}", l.room.pre_delay, l.room.size);
    }
    // Its field, where it is set.
    if (!l.field.at_rest()) {
      room += std::format("|field|{}|{}", l.field.bass_mono,
                          l.field.crossfeed);
    }
    const ContentHash key = ContentHash::of(std::format(
        "shaped|{}|{}|{}|{}{}", file_stamp(l.file),
        to_text(media::to_json(span)), to_text(media::to_json(shaping)),
        l.follow_speed ? "follow" : "held", room));
    VALTZ_ASSIGN(fs::path f,
                 cached_(pid, cache::CacheStore::key_for(key, "shaped.caf"),
                         [&](const fs::path& out) {
                           return media::shape_sound(l, out);
                         }));
    l = media::as_shaped(std::move(l), f);
  }
  return plan;
}

Result<media::SoundPlan>
Controller::playable_sound_plan(ProjectId pid, AssetId aid,
                                const std::optional<LiveTracks>& live)
{
  VALTZ_ASSIGN(media::SoundPlan raw, sound_plan_(pid, aid, 0));
  VALTZ_ASSIGN(media::SoundPlan plan, shaped_plan_(pid, std::move(raw)));
  if (!live || !live->sound) {
    return plan;
  }
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  for (std::size_t i = 0; i < a.layers.size() && i < plan.layers.size();
       ++i) {
    if (a.layers[i].id != live->layer) {
      continue;
    }
    // Its volume as the panel holds it; what shapes it as recorded.
    media::KeyedSound k = *live->sound;
    for (auto& key : k.keys) {
      key.value.pitch = 0;
      key.value.eq = {};
      key.value.reverb_mix = 0;
      key.value.reverb_decay = media::kReverbDecay;
      key.value.reverb_damping = media::kReverbDamping;
      key.value.pan = 0;
      key.value.width = 1;
      key.value.distance = 1;
    }
    plan.layers[i].sound = std::move(k);
  }
  return plan;
}

Result<std::int64_t>
Controller::composition_length(ProjectId pid, AssetId aid)
{
  return length_of_(pid, aid, 0);
}

Result<media::SoundPlan>
Controller::sound_plan_(ProjectId pid, AssetId aid, int depth)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(media::MovieStack m,
               movie_stack_(pid, aid, true, std::nullopt, depth));
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  const Rational rate = rate_of_(*p, a);
  VALTZ_ASSIGN(std::int64_t n, media::timeline_frames(m, rate));
  media::SoundPlan plan;
  plan.seconds = static_cast<double>(n) / rate.to_double();
  plan.transitions = m.transitions;
  for (std::size_t i = 0; i < m.layers.size(); ++i) {
    const media::MovieLayer& ml = m.layers[i];
    media::SoundLayer sl;
    sl.timing = ml.timing;
    // A hidden layer gives nothing, picture or sound; a picture, no
    // sound.
    if (ml.visible && !ml.mask && (ml.video || ml.audio_only) &&
        media::has_sound(ml.file)) {
      sl.file = ml.file;
    }
    sl.sound = sound_keys_of(a, a.layers[i].id);
    sl.follow_speed = pitch_follows_speed(a, a.layers[i].id);
    sl.room = reverb_room_of(a, a.layers[i].id);
    sl.field = sound_field_of(a, a.layers[i].id);
    plan.layers.push_back(std::move(sl));
  }
  return plan;
}

// ---- compositions and the project's ------------------------------------

Result<AssetId>
Controller::new_composition_(ProjectId pid, project::Project& p,
                             AssetClass cls, media::PixelSize size,
                             Rational rate, std::string name,
                             std::string folder)
{
  const bool sound = cls == AssetClass::Composition &&
                     (size.width <= 0 || size.height <= 0);
  if (!sound && (size.width <= 0 || size.height <= 0 ||
                 size.width > 32768 || size.height > 32768)) {
    return make_error(Code::InvalidArgument, msg::kCanvasSizeOutOfRange,
                      {{"width", std::to_string(size.width)},
                       {"height", std::to_string(size.height)}});
  }
  project::Asset c;
  c.name = name.empty() ? p.name() : std::move(name);
  c.cls = cls;
  c.kind = cls == AssetClass::Still ? AssetKind::Image
           : sound                  ? AssetKind::Audio
                                    : AssetKind::Video;
  c.folder = std::move(folder);
  if (!sound) {
    c.canvas.frame_w = size.width;
    c.canvas.frame_h = size.height;
  }
  if (cls == AssetClass::Composition) {
    c.rate = rate.num > 0 ? rate
             : sound      ? Rational{1000, 1}
                          : Rational{24, 1};
  }
  VALTZ_ASSIGN(project::Asset made, p.add_asset(std::move(c), 64));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", made.id},
                                    {"reason", "defined"}});
  return made.id;
}

Result<project::OutputSettings>
Controller::project_output(ProjectId pid)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  return p->output();
}

Status
Controller::set_project_output(ProjectId pid,
                               const project::OutputSettings& o)
{
  auto undo = command_(pid, "project.output");
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (!media::output_color(o.color)) {
    return make_error(Code::InvalidArgument, msg::kOutputColorUnknown,
                      {{"color", o.color}});
  }
  if (!media::is_intermediate_format(o.intermediate)) {
    return make_error(Code::InvalidArgument, msg::kIntermediateUnknown,
                      {{"format", o.intermediate}});
  }
  VALTZ_ASSIGN(project::OutputSettings was, p->output());
  if (!(o.fps == was.fps)) {
    if (const auto view = project_composition(pid)) {
      VALTZ_ASSIGN(project::Asset c, p->asset(*view));
      // The project timeline runs at it: what it holds kept where it
      // plays, in seconds (set_composition_rate).
      if (is_timeline(c) && c.kind == AssetKind::Video) {
        const double fps = o.fps.to_double();
        if (o.fps.num <= 0 || o.fps.den <= 0 || fps < 1 || fps > 240) {
          return make_error(Code::InvalidArgument, msg::kRateOutOfRange,
                            {{"rate", std::format("{:g}", fps)}});
        }
        const Rational was = rate_of_(*p, c);
        if (!(was == o.fps)) {
          VALTZ_TRY(retime_composition_(*p, c.id, was, o.fps));
        }
      }
    }
  }
  VALTZ_TRY(p->set_output(o));
  post_("assets.changed", JobId{}, {{"project", pid},
                                    {"reason", "output"}});
  return ok_status();
}

Result<AssetId>
Controller::set_up_project(ProjectId pid, AssetClass cls,
                           media::PixelSize size,
                           const project::OutputSettings& o)
{
  auto undo = command_(pid, "project.setup");
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (!media::output_color(o.color)) {
    return make_error(Code::InvalidArgument, msg::kOutputColorUnknown,
                      {{"color", o.color}});
  }
  if (!media::is_intermediate_format(o.intermediate)) {
    return make_error(Code::InvalidArgument, msg::kIntermediateUnknown,
                      {{"format", o.intermediate}});
  }
  VALTZ_TRY(p->set_output(o));
  const bool sound = size.width <= 0 || size.height <= 0;
  return create_composition(
      pid, cls, size,
      cls == AssetClass::Composition && !sound ? o.fps : Rational{0, 1},
      "", /*as_project=*/true);
}

Result<AssetId>
Controller::create_composition(ProjectId pid, AssetClass cls,
                               media::PixelSize size, Rational rate,
                               std::string name, bool as_project,
                               bool claim)
{
  auto undo = command_(pid, "composition.new");
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (cls != AssetClass::Still && cls != AssetClass::Composition) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", name}});
  }
  VALTZ_ASSIGN(AssetId c, new_composition_(pid, *p, cls, size, rate,
                                           std::move(name), ""));
  VALTZ_ASSIGN(auto now, p->composition());
  if (as_project || (claim && !now)) {
    VALTZ_TRY(p->set_composition(c));
    post_("assets.changed", JobId{}, {{"project", pid}, {"asset", c},
                                      {"reason", "project"}});
  }
  return c;
}

std::optional<AssetId>
Controller::project_composition(ProjectId pid)
{
  project::Project* p = project(pid);
  if (!p) {
    return std::nullopt;
  }
  auto c = p->composition();
  if (!c.ok() || !*c) {
    return std::nullopt;
  }
  // Gone (an undo of what made it): none.
  if (auto a = p->asset(**c); !a.ok() || !is_comp(*a)) {
    return std::nullopt;
  }
  return **c;
}

Status
Controller::set_project_composition(ProjectId pid, AssetId aid)
{
  auto undo = command_(pid, "project.set", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (!is_comp(a)) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", a.name}});
  }
  // Resized before a resize was made its frame: the project's frame is
  // its size.
  VALTZ_TRY(fold_canvas_(pid, *p, aid));
  VALTZ_TRY(p->set_composition(aid));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "project"}});
  return ok_status();
}

Result<std::optional<AssetId>>
Controller::place_in_project(ProjectId pid, AssetId asset,
                             const std::string& layer,
                             std::optional<JobId> job)
{
  auto undo = job ? join_(pid, *job) : command_(pid, "asset.place", asset);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(asset));
  if (a.kind != AssetKind::Image && a.kind != AssetKind::Video &&
      a.kind != AssetKind::Audio) {
    return make_error(Code::InvalidArgument, msg::kLayerSourceKind);
  }
  if ((a.cls == AssetClass::Flat || a.cls == AssetClass::Generated) &&
      a.head == 0) {
    return make_error(Code::NotFound, msg::kAssetHasNoContent);
  }
  media::PixelSize size;
  if (a.kind != AssetKind::Audio) {
    VALTZ_ASSIGN(size, shown_size_(*p, asset, 0, 0));
  }
  const auto view = project_composition(pid);
  if (!view) {
    // The project's composition, made of it: its kind is the project's,
    // its size the frame; a timeline at the project's frame rate (its
    // output), a clip at another resampled to it.
    Rational rate{0, 1};
    if (a.kind == AssetKind::Video) {
      VALTZ_ASSIGN(project::OutputSettings o, p->output());
      rate = o.fps;
    }
    VALTZ_ASSIGN(AssetId c, new_composition_(
        pid, *p,
        a.kind == AssetKind::Image ? AssetClass::Still
                                   : AssetClass::Composition,
        size, rate, p->name(), ""));
    project::Layer l0;
    l0.source = asset;
    // named after it, as every layer given its first content is
    l0.name = utf8_prefix(one_line(a.name), 64);
    mark_guided_head_(*p, a, l0);
    VALTZ_TRY(p->set_layers(c, {l0}));
    VALTZ_TRY(p->set_composition(c));
    post_("assets.changed", JobId{}, {{"project", pid}, {"asset", c},
                                      {"reason", "project"}});
    return std::optional<AssetId>(c);
  }
  VALTZ_ASSIGN(project::Asset c, p->asset(*view));
  // Made on a chosen layer: there, when that layer can show it.
  if (!layer.empty()) {
    if (!check_source_(*p, c, a).ok()) {
      return std::optional<AssetId>();
    }
    VALTZ_TRY(set_layer_source(pid, *view, layer, asset));
    return std::optional<AssetId>(*view);
  }
  // Another kind than the project's is not placed: it is an asset, shown
  // as itself.
  if (c.kind != a.kind) {
    return std::optional<AssetId>();
  }
  auto ls = c.layers;
  // Layer 0 -- the take layer -- made again at the bottom if it went.
  auto it = find_layer(ls, "");
  const bool had_take = it != ls.end() && it->source;
  if (it == ls.end()) {
    ls.insert(ls.begin(), project::Layer{});
    it = ls.begin();
  }
  // The project is still just its take in layer 0 -- its canvas never
  // resized, nothing on another layer, no length set: the frame follows
  // the new take. Else the frame (and a timeline's length) stays, and the
  // take lies on it, centred at its own size, as on any layer. One set up
  // at a size of its own keeps it from its first take on.
  const bool alone =
      had_take && !c.canvas.set() && c.timeline_frames == 0 &&
      c.pages <= 1 &&
      std::ranges::none_of(ls, [](const project::Layer& l) {
        return !l.id.empty() && !l.empty();
      });
  media::StackCanvas canvas = c.canvas;
  std::int64_t timeline = c.timeline_frames;
  if (alone && a.kind != AssetKind::Audio) {
    canvas.frame_w = size.width;
    canvas.frame_h = size.height;
  } else if (a.kind != AssetKind::Audio) {
    if (!canvas.framed()) {
      // A composition from before frames: the one it had, kept.
      VALTZ_ASSIGN(media::PixelSize was, own_frame_(*p, c, 0));
      canvas.frame_w = was.width;
      canvas.frame_h = was.height;
    }
  }
  if (!alone && is_timeline(c) && timeline == 0) {
    // Its length as it was, pinned.
    auto n = length_of_(pid, c.id, 0);
    if (n.ok()) {
      timeline = *n;
    }
  }
  // A blank take layer never named takes the take's name (one that held
  // a take keeps its name: the person's, or its first content's).
  if (it->empty() && it->name.empty()) {
    it->name = utf8_prefix(one_line(a.name), 64);
  }
  // Layer 0: a new take, raw -- the look the last one had there goes
  // with it, and its marks; where it starts stays.
  it->source = asset;
  it->source_version = 0;
  it->time.in = -1;
  it->time.out = -1;
  it->time.rate = {0, 1};
  mark_guided_head_(*p, a, *it);
  if (!paged(c)) {
    it->time.duration = 0;  // a still's pages stay its pages
  }
  std::vector<project::Modifier> mods;
  for (const auto& m : c.modifiers) {
    if (!m.layer.empty() || m.kind == "audio" || m.kind == "speed") {
      mods.push_back(m);
    }
  }
  VALTZ_TRY(p->set_modifiers(c.id, std::move(mods)));
  VALTZ_TRY(p->set_layers(c.id, std::move(ls)));
  VALTZ_TRY(p->set_canvas(c.id, canvas));
  if (timeline != c.timeline_frames) {
    VALTZ_TRY(p->set_timeline(c.id, timeline));
  }
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", c.id},
                                    {"reason", "layers"}});
  return std::optional<AssetId>(c.id);
}

void
Controller::mark_guided_head_(project::Project& p, const project::Asset& s,
                              project::Layer& l)
{
  if (s.kind != AssetKind::Video || s.origin != project::Origin::Derived ||
      l.time.in >= 0) {
    return;
  }
  auto r = p.recipe(s.recipe);
  if (!r.ok()) {
    return;
  }
  const auto n = jget<std::int64_t>(
      jget(r->params, "continue_guide", Json()), "frames", 0);
  auto v = p.version(s.id);
  if (n <= 0 || !v.ok() || v->info.frame_count <= n) {
    return;
  }
  l.time.in = n;
  l.time.rate =
      v->info.frame_rate.num > 0 ? v->info.frame_rate : Rational{24, 1};
}

std::int64_t
Controller::overlay_cleaned_head_(ProjectId pid, project::Project& p,
                                  const project::Asset& t,
                                  const project::Asset& s,
                                  project::Layer& l)
{
  if (!is_timeline(t) || s.kind != AssetKind::Video ||
      s.origin != project::Origin::Derived) {
    return 0;
  }
  auto r = p.recipe(s.recipe);
  if (!r.ok()) {
    return 0;
  }
  const Json cg = jget(r->params, "clean_guide", Json());
  const auto g = jget<std::int64_t>(
      jget(r->params, "continue_guide", Json()), "frames", 0);
  if (!cg.is_object() || !jget(cg, "ramp", true) || g <= 0 ||
      l.time.in != g) {
    return 0;
  }
  // The clip it continues: as its version recorded it, else its input.
  std::optional<AssetId> clip;
  if (auto v = p.version(s.id); v.ok()) {
    clip = AssetId::parse(jget<std::string>(
        jget(v->outputs, "continued", Json()), "clip", ""));
  }
  for (const auto& in : r->inputs) {
    if (!clip && in.role == "continue") {
      clip = in.asset;
    }
  }
  if (!clip) {
    return 0;
  }
  // Its layer on the timeline ending where this one starts.
  auto m = movie_stack_(pid, t.id, true, std::nullopt, 0);
  if (!m.ok()) {
    return 0;
  }
  const Rational tr = rate_of_(p, t);
  const double fps = tr.to_double() > 0 ? tr.to_double() : 24.0;
  bool under = false;
  for (const auto& x : t.layers) {
    if (x.source != *clip) {
      continue;
    }
    for (const auto& ml : m->layers) {
      if (ml.id == x.id &&
          std::llround(ml.timing.end() * fps) == l.time.offset) {
        under = true;
      }
    }
  }
  if (!under) {
    return 0;
  }
  const double cr = l.time.rate.num > 0 ? l.time.rate.to_double() : 24.0;
  const std::int64_t shift =
      std::llround(static_cast<double>(g) * fps / cr);
  if (shift <= 0 || shift > l.time.offset) {
    return 0;
  }
  l.time.offset -= shift;
  l.time.in = -1;
  return shift;
}

Controller::LandingFit
Controller::landing_fit_of(std::string_view s)
{
  return s == "fit"      ? LandingFit::kFit
         : s == "canvas" ? LandingFit::kCanvas
                         : LandingFit::kCenter;
}

Status
Controller::fit_landed_(ProjectId pid, AssetId comp, const std::string& layer,
                        AssetId asset, LandingFit fit)
{
  project::Project* p = project(pid);
  if (!p || fit == LandingFit::kCenter) {
    return ok_status();
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(asset));
  VALTZ_ASSIGN(project::Asset t, p->asset(comp));
  if (a.kind == AssetKind::Audio || t.kind == AssetKind::Audio ||
      !is_comp(t) || t.layers.size() < 2) {
    return ok_status();    // its first layer sized it already
  }
  VALTZ_ASSIGN(const media::PixelSize own, shown_size_(*p, asset, 0, 0));
  VALTZ_ASSIGN(const media::PixelSize frame, own_frame_(*p, t, 0));
  if (own.width <= 0 || own.height <= 0 || frame.width <= 0 ||
      frame.height <= 0 ||
      (own.width == frame.width && own.height == frame.height)) {
    return ok_status();
  }
  if (fit == LandingFit::kCanvas) {
    // the canvas made its size, what was there kept about the centre
    return set_canvas(pid, comp, own, 0.5, 0.5);
  }
  // scaled to fit inside, its shape kept, centred (its crop's zoom)
  const double k = std::min(static_cast<double>(frame.width) / own.width,
                            static_cast<double>(frame.height) / own.height);
  media::Crop c = crop_of(t, layer);
  c.scale_x *= k;
  c.scale_y *= k;
  return set_crop(pid, comp, c, layer);
}

Result<std::pair<AssetId, std::string>>
Controller::place_result(ProjectId pid, AssetId asset,
                         std::optional<AssetId> onto,
                         std::optional<std::string> at, std::int64_t offset,
                         std::optional<JobId> job, bool at_end,
                         bool new_page, LandingFit fit)
{
  auto undo = job ? join_(pid, *job) : command_(pid, "asset.place", asset);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(asset));
  if (a.kind != AssetKind::Image && a.kind != AssetKind::Video &&
      a.kind != AssetKind::Audio) {
    return make_error(Code::InvalidArgument, msg::kLayerSourceKind);
  }
  if ((a.cls == AssetClass::Flat || a.cls == AssetClass::Generated) &&
      a.head == 0) {
    return make_error(Code::NotFound, msg::kAssetHasNoContent);
  }
  if (onto) {
    auto t = p->asset(*onto);
    // A scratch result (Gen's) landing on a composition of the project's
    // -- a timeline of the library continued -- is the project's from
    // now on: not hidden in the tray, not left out of the save.
    auto accepted = [&]() -> Status {
      if (!t.ok() || !is_scratch(a)) {
        return ok_status();
      }
      // The project's: not tagged so, or used by it (its composition
      // left scratch by an earlier Valtz).
      VALTZ_ASSIGN(const auto unused, p->scratch_assets());
      if (!unused.contains(t->id)) {
        return unscratch_chain_(*p, pid, asset, /*inputs_only=*/false);
      }
      return ok_status();
    };
    if (t.ok() && is_comp(*t) && check_source_(*p, *t, a).ok()) {
      // At the end: a clip on a timeline from its content's end, which
      // the clips that landed before it moved (a set length past it is
      // no content: the clip does not wait for it).
      if (at_end && a.kind == AssetKind::Video && is_timeline(*t)) {
        VALTZ_ASSIGN(offset, content_end_(pid, t->id));
      }
      // A picture on a NEW PAGE (Settings › General › Generations): a
      // page added after the last, the picture alone on it -- what ran
      // to the last page stops before it (a still's earlier pictures
      // would show under it).
      if (new_page && a.kind == AssetKind::Image &&
          t->cls == AssetClass::Still) {
        VALTZ_ASSIGN(const std::int64_t page, add_page(pid, *onto));
        VALTZ_ASSIGN(project::Asset grown, p->asset(*onto));
        for (const auto& l : grown.layers) {
          const std::int64_t first = l.time.offset;
          const std::int64_t end = l.time.duration > 0
                                       ? first + l.time.duration
                                       : grown.pages;
          if (first < page && end > page) {
            if (Status st = set_layer_pages(pid, *onto, l.id, first,
                                            page - first);
                !st.ok()) {
              VALTZ_LOG_INFO("compositions", "{} kept on the new page: {}",
                             l.id, st.error().message);
            }
          }
        }
        VALTZ_ASSIGN(auto put,
                     instantiate(pid, asset, *onto, std::nullopt, page));
        VALTZ_TRY(fit_landed_(pid, put.first, put.second, asset, fit));
        VALTZ_TRY(accepted());
        return put;
      }
      VALTZ_ASSIGN(auto put, instantiate(pid, asset, *onto, at, offset));
      VALTZ_TRY(fit_landed_(pid, put.first, put.second, asset, fit));
      VALTZ_TRY(accepted());
      return put;
    }
  }
  // Its own: the size it is, a clip's rate.
  media::PixelSize size;
  if (a.kind != AssetKind::Audio) {
    VALTZ_ASSIGN(size, shown_size_(*p, asset, 0, 0));
  }
  // The project's, named by the project, when it has none -- at the
  // project's frame rate (its output); else a clip's own.
  const bool claims = !project_composition(pid);
  Rational rate{0, 1};
  if (a.kind == AssetKind::Video && claims) {
    VALTZ_ASSIGN(project::OutputSettings o, p->output());
    rate = o.fps;
  } else if (a.kind == AssetKind::Video && !is_comp(a)) {
    VALTZ_ASSIGN(project::AssetVersion v, p->version(asset, a.head));
    rate = v.info.frame_rate;
  } else if (a.kind == AssetKind::Video) {
    rate = rate_of_(*p, a);
  }
  VALTZ_ASSIGN(AssetId c, new_composition_(
      pid, *p,
      a.kind == AssetKind::Image ? AssetClass::Still
                                 : AssetClass::Composition,
      size, rate, claims ? p->name() : a.name, a.folder));
  project::Layer l0;
  l0.source = asset;
  // named after it, as every layer given its first content is
  l0.name = utf8_prefix(one_line(a.name), 64);
  mark_guided_head_(*p, a, l0);
  VALTZ_TRY(p->set_layers(c, {l0}));
  if (claims) {
    VALTZ_TRY(p->set_composition(c));
  }
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", c},
                                    {"reason", "layers"}, {"layer", ""}});
  return std::pair{c, std::string()};
}

Result<std::pair<AssetId, std::string>>
Controller::instantiate(ProjectId pid, AssetId asset,
                        std::optional<AssetId> onto,
                        std::optional<std::string> at, std::int64_t offset,
                        bool fill_blank)
{
  auto undo = command_(pid, "asset.instantiate", asset);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset s, p->asset(asset));
  if (s.kind == AssetKind::Text || s.kind == AssetKind::Other) {
    return make_error(Code::InvalidArgument, msg::kLayerSourceKind);
  }
  if (!onto) {
    onto = project_composition(pid);
  }
  if (!onto) {
    // No project yet: it is made of this, in its layer 0.
    VALTZ_ASSIGN(auto made, place_in_project(pid, asset));
    if (!made) {
      return make_error(Code::InvalidArgument, msg::kLayerSourceKind);
    }
    return std::pair{*made, std::string()};
  }
  VALTZ_ASSIGN(project::Asset t, p->asset(*onto));
  if (!is_comp(t)) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", t.name}});
  }
  VALTZ_TRY(check_source_(*p, t, s));
  auto ls = t.layers;
  // A NEW layer showing it: in a blank `at`, else right above it; with
  // none, on top.
  std::size_t pos = ls.size();
  std::string id;
  bool fill = false;
  // A composition with no layer yet (a blank one, just made): its first,
  // whatever layer the stage named.
  if (at && !ls.empty()) {
    auto it = find_layer(ls, *at);
    if (it == ls.end()) {
      return make_error(Code::InvalidArgument, "no such layer");
    }
    if (it->empty() && fill_blank) {
      VALTZ_TRY(unlocked_(t, it->id));
      fill = true;
      id = it->id;
      pos = static_cast<std::size_t>(it - ls.begin());
    } else {
      pos = static_cast<std::size_t>(it - ls.begin()) + 1;
    }
  }
  project::Layer n;
  n.id = fill ? id : (ls.empty() ? std::string() : next_layer_id(ls));
  n.name = fill && !ls[pos].name.empty()
               ? ls[pos].name
               : std::string(utf8_prefix(one_line(s.name), 64));
  n.source = asset;
  mark_guided_head_(*p, s, n);
  // A clip in a blank layer of a timeline: after what is there.
  const bool append = fill && sequenced_(t, s);
  // A still on a timeline runs a second from where it was put (its
  // block's end stretches it: stretch_layer), not to the timeline's end.
  const bool still = is_timeline(t) && s.kind == AssetKind::Image;
  if (append) {
    VALTZ_ASSIGN(n.time.offset, content_end_(pid, t.id));
  } else if (is_timeline(t)) {
    n.time.offset = std::max<std::int64_t>(0, offset);
    if (still) {
      n.time.duration = second_of_(rate_of_(*p, t));
    }
  } else if (paged(t)) {
    // On the page it was put on, alone.
    n.time.offset = std::clamp<std::int64_t>(offset, 0, t.pages - 1);
    n.time.duration = 1;
  }
  // A continuation whose guide was cleaned, landing where its clip ends:
  // its redone frames over that clip's last ones (DESIGN §4e).
  const std::int64_t over =
      append ? 0 : overlay_cleaned_head_(pid, *p, t, s, n);
  // A new layer right above another is in its folder; a blank one filled
  // keeps its own.
  if (fill) {
    n.folder = ls[pos].folder;
  } else if (at && pos > 0) {
    n.folder = ls[pos - 1].folder;
  }
  if (fill) {
    n.mask = ls[pos].mask;
    n.visible = ls[pos].visible;
    if (paged(t)) {
      n.time = ls[pos].time;  // its pages are the blank layer's
    }
    ls[pos] = n;
  } else {
    ls.insert(ls.begin() + static_cast<std::ptrdiff_t>(pos), n);
  }
  VALTZ_TRY(p->set_layers(t.id, std::move(ls)));
  // Laid over its clip's last frames: silent along them -- the clip
  // under it plays its own sound to its end, as it was made -- then
  // heard (DESIGN §4e).
  if (over > 0) {
    const Json keys = {
        {"keys", Json::array({{{"frame", 0}, {"volume", 0.0}},
                              {{"frame", over - 1}, {"volume", 0.0}},
                              {{"frame", over}, {"volume", 1.0}}})}};
    VALTZ_TRY(set_modifier_(pid, t.id, "audio", n.id, keys));
  }
  // A set length grown to hold it, as a slide grows it: a clip put past
  // the end -- a continuation landing after what it carries on -- would
  // not be seen.
  if (is_timeline(t)) {
    VALTZ_TRY(grow_to_content_(pid, *p, t.id));
  }
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", t.id},
                                    {"reason", "layers"}, {"layer", n.id}});
  return std::pair{t.id, n.id};
}

namespace {

// A layer's modifier for a layer that starts where it is cut: its one
// key, if any, at its own first frame (a track keyed once holds its
// value along it).
project::Modifier
from_first_frame(project::Modifier m, const std::string& layer)
{
  m.layer = layer;
  for (const char* track : {"keys", "rotate_keys", "clip_keys"}) {
    auto it = m.params.find(track);
    if (it == m.params.end() || !it->is_array()) {
      continue;
    }
    for (auto& k : *it) {
      if (k.is_object() && k.contains("frame")) {
        k["frame"] = 0;
      }
    }
  }
  return m;
}

// A keyed track cut at its frame `c` (the cut, in the track's frames from
// the layer's start): the first part's keys up to the frame before it, a
// key there holding the track's value; the second's from a key at its
// first frame holding the value at the cut, the keys after it moved by
// as much. Linear and held spans are the same either side; a spline's
// curve is laid through the new keys (its ends level, as a track's are).
template <class T>
std::pair<media::Keyed<T>, media::Keyed<T>>
cut_track(const media::Keyed<T>& k, std::int64_t c)
{
  media::Keyed<T> a = k;
  media::Keyed<T> b = k;
  pin_key(a, c - 1);
  std::erase_if(a.keys, [&](const auto& x) { return x.frame > c - 1; });
  pin_key(b, c);
  std::erase_if(b.keys, [&](const auto& x) { return x.frame < c; });
  for (auto& x : b.keys) {
    x.frame -= c;
  }
  return {std::move(a), std::move(b)};
}

}  // namespace

Result<Controller::SplitParts>
Controller::split_layer(ProjectId pid, AssetId aid, const std::string& layer,
                        std::int64_t frame)
{
  auto undo = command_(pid, "layer.split", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset c, p->asset(aid));
  VALTZ_TRY(unlocked_(c, layer));
  if (!is_timeline(c)) {
    return make_error(Code::InvalidArgument, msg::kTimelineNeedsClip);
  }
  auto ls = c.layers;
  auto it = find_layer(ls, layer);
  if (it == ls.end() || !it->source) {
    return make_error(Code::InvalidArgument, msg::kSplitNeedsClip);
  }
  const project::Layer cut = *it;
  // What it shows: a raw clip or sound, or a part of one -- and where the
  // part's span starts in that source.
  VALTZ_ASSIGN(project::Asset shown, p->asset(*cut.source));
  const project::Layer* inner = part_layer(*p, shown);
  if (!raw_timed(shown) && !inner) {
    return make_error(Code::InvalidArgument, msg::kSplitNeedsClip);
  }
  const AssetId raw_id = inner ? *inner->source : shown.id;
  const std::uint32_t raw_version =
      inner ? inner->source_version : cut.source_version;
  VALTZ_ASSIGN(project::Asset raw, p->asset(raw_id));
  VALTZ_ASSIGN(project::AssetVersion rv, p->version(raw_id, raw_version));
  // In a composition of sound a clip is its sound: its parts are sound
  // too, marked in milliseconds as it is there.
  const bool sound = c.kind == AssetKind::Audio;
  const bool video = raw.kind == AssetKind::Video && !sound;
  // The source's own frames: a clip's rate, a sound's milliseconds.
  const Rational raw_rate = video && rv.info.frame_rate.num > 0
                                ? rv.info.frame_rate : Rational{1000, 1};
  const double raw_seconds = seconds_of(rv, video);
  // Its tracks, cut with it below where keyed along it.
  const auto adjust = adjustment_keys_of(c, cut.id);
  const auto crop = crop_keys_of(c, cut.id);
  const auto speed = speed_keys_of(c, cut.id);
  const auto heard = sound_keys_of(c, cut.id);
  // The layer in time, as it is drawn: in what it shows (a part: its own
  // seconds, from where its span starts in the source).
  double base = 0;
  double shown_seconds = raw_seconds;
  Rational shown_rate = raw_rate;
  if (inner) {
    const Rational ir = inner->time.rate.num > 0 ? inner->time.rate
                                                 : raw_rate;
    base = static_cast<double>(std::max<std::int64_t>(0, inner->time.in)) /
           ir.to_double();
    // As the stack reads its marks (timed_source_): a clip's part in a
    // composition of sound in milliseconds.
    shown_rate = sound && shown.kind == AssetKind::Video
                     ? Rational{1000, 1} : rate_of_(*p, shown);
    VALTZ_ASSIGN(std::int64_t n, length_of_(pid, shown.id, 1));
    shown_seconds = static_cast<double>(n) / shown_rate.to_double();
  }
  const Rational rate = rate_of_(*p, c);
  const double fps = rate.to_double();
  const project::LayerTime& t = cut.time;
  const media::LayerTiming lt = media::resolve_timing(
      t.offset, t.duration, t.in, t.out,
      t.rate.num > 0 ? t.rate : shown_rate, rate, shown_seconds,
      speed_keys_of(c, cut.id));
  const double at = static_cast<double>(frame) / fps;
  const double eps = 1e-6;
  if (!std::isfinite(lt.length) || at < lt.start + 1.0 / fps - eps ||
      at > lt.end() - 1.0 / fps + eps) {
    return make_error(Code::InvalidArgument, msg::kSplitOutside);
  }
  // A track keyed along it is cut at the cut (cut_track): each part keyed
  // on its side of it, a key either side holding the value there -- the
  // first part's last frame, the second's first -- so each part looks,
  // plays and sounds there as the layer did. The cut in each track's own
  // frames: from the layer's start, at its rate (the timeline's when
  // keyed before tracks had one).
  const auto at_cut = [&](Rational r) {
    const double tr = r.num > 0 ? r.to_double() : fps;
    return std::max<std::int64_t>(
        1, std::llround(static_cast<double>(frame - t.offset) * tr / fps));
  };
  const auto keyed = [](const auto& k) {
    return k.keys.size() > 1 && !k.identity();
  };
  std::optional<std::pair<media::KeyedSpeed, media::KeyedSpeed>> speeds;
  if (keyed(speed)) {
    speeds = cut_track(speed, at_cut(speed.rate));
  }
  // The two spans, in the source's seconds. The second starts where the
  // layer had reached at the cut; the first ends where ITS speed reaches
  // there -- held from the frame before the cut, a keyed speed's last
  // frame plays a hair slower -- so it ends at the cut, not past it.
  const double end_s = std::min({lt.out, lt.source_at(lt.end()),
                                 shown_seconds});
  const double r0 = base + lt.in;
  const double rc = base + lt.source_at(at);
  double rc1 = rc;
  if (speeds) {
    const media::LayerTiming lt1 = media::resolve_timing(
        t.offset, t.duration, t.in, t.out,
        t.rate.num > 0 ? t.rate : shown_rate, rate, shown_seconds,
        speeds->first);
    rc1 = base + lt1.source_at(at);
  }
  const double r1 = base + end_s;
  // Marked in the source's frames (a mark-out keeps its frame: the first
  // part ends a frame before the cut) -- or, where an end falls between
  // two of its frames (a speed changing along the layer, a timeline at
  // another rate), in thousandths of one: the parts played on from
  // exactly where the layer was, not the nearest frame (a half frame
  // late, the second part ran out a frame early).
  const double mr = raw_rate.to_double();
  const auto whole = [&](double s) {
    return std::abs(s * mr - std::round(s * mr)) < 1e-6;
  };
  const Rational marks =
      whole(r0) && whole(rc) && whole(rc1) && whole(r1)
          ? raw_rate : Rational{raw_rate.num * 1000, raw_rate.den};
  const double fr = marks.to_double();
  // A mark-in rounded UP, never down: a frame shows from its own time on
  // (ClipCursor::at), so a part starting a hair early -- a thousandth of a
  // frame -- showed the frame before wherever the layer fell exactly on
  // one (every other frame at 1.5x: a part cut again, seen in the app).
  // Up, it is at most a thousandth late; arithmetic's hair below a whole
  // mark (the 1e-6) stays on it.
  const auto in_mark = [&](double s) {
    return static_cast<std::int64_t>(std::ceil(s * fr - 1e-6));
  };
  const std::int64_t in1 = in_mark(r0);
  const std::int64_t out1 = std::llround(rc1 * fr) - 1;
  const std::int64_t in2 = in_mark(rc);
  const std::int64_t last = std::llround(raw_seconds * fr) - 1;
  const std::int64_t out2 = std::llround(r1 * fr) - 1;
  if (out1 < in1 || in2 <= in1 || out2 < in2) {
    return make_error(Code::InvalidArgument, msg::kSplitOutside);
  }
  // The parts: compositions of one layer each, the source's frame and
  // rate (a sound's: sound alone, in milliseconds).
  media::PixelSize size;
  if (video) {
    VALTZ_ASSIGN(size, shown_size_(*p, raw_id, raw_version, 0));
  }
  const auto part = [&](std::int64_t in, std::int64_t out,
                        const std::string& name) -> Result<AssetId> {
    VALTZ_ASSIGN(AssetId made,
                 new_composition_(pid, *p, AssetClass::Composition, size,
                                  raw_rate, name, raw.folder));
    project::Layer l0;
    l0.name = raw.name;
    l0.source = raw_id;
    l0.source_version = raw_version;
    l0.time.in = in > 0 ? in : -1;
    l0.time.out = out < last ? out : -1;
    l0.time.rate = marks;
    VALTZ_TRY(p->set_layers(made, {l0}));
    post_("assets.changed", JobId{}, {{"project", pid}, {"asset", made},
                                      {"reason", "layers"}});
    return made;
  };
  VALTZ_ASSIGN(AssetId first, part(in1, out1, shown.name + " · 1"));
  VALTZ_ASSIGN(AssetId second, part(in2, out2, shown.name + " · 2"));
  VALTZ_ASSIGN(project::Asset a1, p->asset(first));
  VALTZ_ASSIGN(project::Asset a2, p->asset(second));
  // The layer shows the first part from where it started; a new one
  // right above it the second, from the cut -- a length set split too.
  const bool named = cut.name.empty() || cut.name == shown.name;
  it->source = first;
  it->source_version = 0;
  it->time = {};
  it->time.offset = t.offset;
  if (t.duration > 0) {
    it->time.duration = frame - t.offset;
  }
  if (named) {
    it->name = a1.name;
  }
  project::Layer next;
  next.id = next_layer_id(ls);
  next.name = a2.name;
  next.source = second;
  next.visible = cut.visible;
  next.folder = cut.folder;
  next.time.offset = frame;
  if (t.duration > 0) {
    next.time.duration = t.offset + t.duration - frame;
  }
  const std::string added = next.id;
  ls.insert(it + 1, std::move(next));
  // Its look, speed and sound on both: a track keyed once holds its
  // value along each.
  std::vector<project::Modifier> mods = c.modifiers;
  for (const auto& m : c.modifiers) {
    if (m.layer == cut.id) {
      mods.push_back(from_first_frame(m, added));
    }
  }
  VALTZ_TRY(p->set_modifiers(aid, std::move(mods)));
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  // Its keyed tracks cut (above).
  if (keyed(adjust)) {
    const auto [a, b] = cut_track(adjust, at_cut(adjust.rate));
    VALTZ_TRY(set_adjustment_keys(pid, aid, a, cut.id));
    VALTZ_TRY(set_adjustment_keys(pid, aid, b, added));
  }
  if (keyed(crop.place) || keyed(crop.turn) || keyed(crop.edge)) {
    const std::int64_t at = at_cut(crop.rate);
    media::KeyedCrop a = crop;
    media::KeyedCrop b = crop;
    std::tie(a.place, b.place) = cut_track(crop.place, at);
    std::tie(a.turn, b.turn) = cut_track(crop.turn, at);
    std::tie(a.edge, b.edge) = cut_track(crop.edge, at);
    VALTZ_TRY(set_crop_keys(pid, aid, a, cut.id));
    VALTZ_TRY(set_crop_keys(pid, aid, b, added));
  }
  if (speeds) {
    VALTZ_TRY(set_speed_keys(pid, aid, speeds->first, cut.id));
    VALTZ_TRY(set_speed_keys(pid, aid, speeds->second, added));
  }
  if (keyed(heard)) {
    const auto [a, b] = cut_track(heard, at_cut(heard.rate));
    VALTZ_TRY(set_sound_keys(pid, aid, a, cut.id));
    VALTZ_TRY(set_sound_keys(pid, aid, b, added));
  }
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}, {"layer", added}});
  return SplitParts{first, second, added};
}

// ---- layer folders (DESIGN §6a) ----------------------------------------

Result<std::string>
Controller::group_layers(ProjectId pid, AssetId aid,
                         const std::vector<std::string>& layers,
                         std::string name)
{
  auto undo = command_(pid, "layer.group", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (!is_comp(a)) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", a.name}});
  }
  std::set<std::string> want(layers.begin(), layers.end());
  if (want.empty() ||
      std::ranges::any_of(want, [&](const std::string& id) {
        return std::ranges::none_of(a.layers, [&](const auto& l) {
          return l.id == id;
        });
      })) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  // A new id, "f1", "f2"...; a name, "Folder N", unless given.
  int n = 1;
  const auto taken = [&](const std::string& id) {
    return std::ranges::any_of(a.layer_folders, [&](const auto& f) {
      return f.id == id;
    });
  };
  while (taken("f" + std::to_string(n))) {
    ++n;
  }
  project::LayerFolder folder;
  folder.id = "f" + std::to_string(n);
  folder.name = name.empty()
      ? "Folder " + std::to_string(a.layer_folders.size() + 1)
      : std::string(utf8_prefix(one_line(name), 64));
  const std::string id = folder.id;
  // Gathered where the topmost of them is, in their order.
  std::vector<project::Layer> moved, rest;
  std::size_t top = 0;
  for (std::size_t i = 0; i < a.layers.size(); ++i) {
    if (want.contains(a.layers[i].id)) {
      moved.push_back(a.layers[i]);
      top = i;
    }
  }
  std::size_t at = 0;
  for (std::size_t i = 0; i < a.layers.size(); ++i) {
    if (!want.contains(a.layers[i].id)) {
      rest.push_back(a.layers[i]);
      if (i < top) {
        at = rest.size();
      }
    }
  }
  for (auto& l : moved) {
    l.folder = id;
  }
  rest.insert(rest.begin() + static_cast<std::ptrdiff_t>(at),
              moved.begin(), moved.end());
  VALTZ_TRY(p->update_asset(aid, [&](project::Asset& x) -> Status {
    x.layer_folders.push_back(folder);
    x.layers = std::move(rest);
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return id;
}

Status
Controller::ungroup_layers(ProjectId pid, AssetId aid,
                           const std::string& folder)
{
  auto undo = command_(pid, "layer.ungroup", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_TRY(p->update_asset(aid, [&](project::Asset& x) -> Status {
    for (auto& l : x.layers) {
      if (l.folder == folder) {
        l.folder.clear();
      }
    }
    std::erase_if(x.layer_folders, [&](const auto& f) {
      return f.id == folder;
    });
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::rename_layer_folder(ProjectId pid, AssetId aid,
                                const std::string& folder, std::string name)
{
  auto undo = command_(pid, "layer.folder-rename", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  const std::string n(utf8_prefix(one_line(name), 64));
  VALTZ_TRY(p->update_asset(aid, [&](project::Asset& x) -> Status {
    for (auto& f : x.layer_folders) {
      if (f.id == folder) {
        f.name = n;
        return ok_status();
      }
    }
    return make_error(Code::InvalidArgument, "no such folder");
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::set_folder_visible(ProjectId pid, AssetId aid,
                               const std::string& folder, bool visible)
{
  auto undo = command_(pid, visible ? "layer.show" : "layer.hide", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_TRY(p->update_asset(aid, [&](project::Asset& x) -> Status {
    for (auto& l : x.layers) {
      if (l.folder == folder) {
        l.visible = visible;
      }
    }
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::place_layers(ProjectId pid, AssetId aid,
                         const std::vector<std::string>& layers,
                         std::optional<std::string> above,
                         const std::string& folder)
{
  auto undo = command_(pid, "layer.place", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (!is_comp(a)) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", a.name}});
  }
  if (!folder.empty() &&
      std::ranges::none_of(a.layer_folders, [&](const auto& f) {
        return f.id == folder;
      })) {
    return make_error(Code::InvalidArgument, "no such folder");
  }
  std::set<std::string> want(layers.begin(), layers.end());
  std::vector<project::Layer> moved, rest;
  for (const auto& l : a.layers) {
    (want.contains(l.id) ? moved : rest).push_back(l);
  }
  if (moved.size() != want.size()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  // Above itself: where it is -- above the nearest layer under it that
  // stays -- but in `folder`. A folder's topmost layer taken out of it
  // is placed above that topmost layer, itself: it had kept its folder.
  if (above && want.contains(*above)) {
    above.reset();
    for (const auto& l : a.layers) {
      if (want.contains(l.id)) {
        break;
      }
      above = l.id;
    }
  }
  // On a frame of its own every layer moves; a stack from before keeps
  // its bottom one -- the frame -- where it is (as move_layer).
  const bool any = a.canvas.framed() || a.kind == AssetKind::Audio;
  if (!any && !a.layers.empty() && want.contains(a.layers.front().id)) {
    return make_error(Code::InvalidArgument, "no such layer to move");
  }
  std::size_t at = 0;
  if (above) {
    auto it = find_layer(rest, *above);
    if (it == rest.end()) {
      return make_error(Code::InvalidArgument, "no such layer");
    }
    at = static_cast<std::size_t>(it - rest.begin()) + 1;
  }
  if (!any && at == 0 && !rest.empty()) {
    at = 1;
  }
  for (auto& l : moved) {
    l.folder = folder;
  }
  rest.insert(rest.begin() + static_cast<std::ptrdiff_t>(at),
              moved.begin(), moved.end());
  VALTZ_TRY(p->set_layers(aid, std::move(rest)));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::slide_layer(ProjectId pid, AssetId aid, const std::string& layer,
                        std::int64_t offset)
{
  auto undo = command_(pid, "layer.slide", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  if (!is_timeline(a) && !paged(a)) {
    return make_error(Code::InvalidArgument, msg::kTimelineNeedsClip);
  }
  auto ls = a.layers;
  auto it = find_layer(ls, layer);
  if (it == ls.end()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  // A still's layer stays on a page it has.
  it->time.offset = paged(a)
      ? std::clamp<std::int64_t>(offset, 0, a.pages - 1)
      : std::max<std::int64_t>(0, offset);
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  if (is_timeline(a)) {
    VALTZ_TRY(grow_to_content_(pid, *p, aid));
  }
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::stretch_layer(ProjectId pid, AssetId aid, const std::string& layer,
                          std::int64_t length)
{
  auto undo = command_(pid, "layer.stretch", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  if (!is_timeline(a) && !paged(a)) {
    return make_error(Code::InvalidArgument, msg::kTimelineNeedsClip);
  }
  auto ls = a.layers;
  auto it = find_layer(ls, layer);
  if (it == ls.end()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  // A picture, a markup, a still composition: its length is its own. A
  // clip's or a sound's is its marks' (the Trim panel's).
  if (it->source) {
    VALTZ_ASSIGN(project::Asset src, p->asset(*it->source));
    if (src.kind != AssetKind::Image) {
      return make_error(Code::InvalidArgument, msg::kStretchNeedsStill);
    }
  }
  // A still's layer ends on its last page.
  it->time.duration =
      paged(a) ? std::clamp<std::int64_t>(length, 1,
                                          a.pages - it->time.offset)
               : std::max<std::int64_t>(1, length);
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  if (is_timeline(a)) {
    VALTZ_TRY(grow_to_content_(pid, *p, aid));
  }
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Status
Controller::trim_layer_edge(ProjectId pid, AssetId aid,
                            const std::string& layer, bool left,
                            std::int64_t to)
{
  auto undo = command_(pid, "layer.trim", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  VALTZ_TRY(unlocked_(a, layer));
  if (!is_timeline(a)) {
    return make_error(Code::InvalidArgument, msg::kTimelineNeedsClip);
  }
  auto ls = a.layers;
  auto it = find_layer(ls, layer);
  if (it == ls.end()) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  if (!it->source) {
    return make_error(Code::InvalidArgument, msg::kTrimEdgeNeedsTimed);
  }
  const Rational rate = rate_of_(*p, a);
  media::PixelSize frame;
  if (a.kind != AssetKind::Audio) {
    VALTZ_ASSIGN(frame, own_frame_(*p, a, 0));
  }
  VALTZ_ASSIGN(TimedSource src,
               timed_source_(pid, *p, *it, false, frame, 0,
                             a.kind == AssetKind::Audio));
  if (src.seconds <= 0) {
    return make_error(Code::InvalidArgument, msg::kTrimEdgeNeedsTimed);
  }
  const media::LayerTiming t =
      timing_over_(it->time, src, rate, speed_keys_of(a, it->id));
  if (!t.constant_speed()) {
    return make_error(Code::InvalidArgument, msg::kTrimEdgeKeyedSpeed);
  }
  // In SOURCE seconds: what its marks span, and what its content does --
  // a part's, its span of the clip.
  const double fps = rate.to_double();
  const double speed = std::max(1e-6, t.speed_at_local(0));
  const Rational marks = it->time.rate.num > 0 ? it->time.rate
                                                : src.mark_rate;
  const double mrate = marks.to_double();
  const Rational span = src.span_rate.num > 0 ? src.span_rate
                                              : src.mark_rate;
  const auto [lo, hi] = content_span(src.seconds, src.span_in, src.span_out,
                                     span.to_double());
  const double in_s = std::max(lo, t.in);
  const double out_s = std::min(hi, t.out >= media::kForever / 2
                                        ? hi : t.out);
  // A frame of the timeline, in source seconds.
  const double step = speed / fps;
  auto& tm = it->time;
  if (left) {
    // How far the edge moves, held so the mark-in stays in the content,
    // a frame before the mark-out, and the start at frame 0 or after.
    std::int64_t d = to - tm.offset;
    const auto most_back = static_cast<std::int64_t>(
        std::floor((in_s - lo) / step + 1e-6));
    const auto most_fwd = static_cast<std::int64_t>(
        std::floor((out_s - in_s) / step + 1e-6)) - 1;
    d = std::clamp(d, -std::min(most_back, tm.offset),
                   std::max<std::int64_t>(0, most_fwd));
    if (d == 0) {
      return ok_status();
    }
    const double n_in = in_s + static_cast<double>(d) * step;
    tm.in = std::max<std::int64_t>(
        0, std::llround((n_in - lo) * mrate));
    tm.offset += d;
    if (tm.duration > 0) {
      tm.duration = std::max<std::int64_t>(1, tm.duration - d);
    }
  } else {
    const auto len_now = static_cast<std::int64_t>(
        std::llround(t.length * fps));
    std::int64_t len = to - tm.offset;
    const auto most = static_cast<std::int64_t>(
        std::floor((hi - in_s) / step + 1e-6));
    len = std::clamp<std::int64_t>(len, 1, std::max<std::int64_t>(1, most));
    if (len == len_now) {
      return ok_status();
    }
    const double n_out = in_s + static_cast<double>(len) * step;
    // Inclusive: the last of its frames.
    tm.out = std::max<std::int64_t>(
        tm.in < 0 ? 0 : tm.in,
        std::llround((n_out - lo) * mrate) - 1);
    if (tm.in < 0) {
      tm.in = 0;
    }
    if (tm.duration > 0) {
      tm.duration = len;
    }
  }
  if (tm.rate.num <= 0) {
    tm.rate = marks;
  }
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  VALTZ_TRY(grow_to_content_(pid, *p, aid));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

bool
Controller::sequenced_(const project::Asset& comp, const project::Asset& src)
{
  return is_timeline(comp) && src.kind == AssetKind::Video;
}

Result<std::int64_t>
Controller::content_end_(ProjectId pid, AssetId comp)
{
  VALTZ_ASSIGN(media::MovieStack m,
               movie_stack_(pid, comp, true, std::nullopt, 0));
  std::vector<media::LayerTiming> ts;
  for (const auto& l : m.layers) {
    ts.push_back(l.timing);
  }
  const double end = media::timeline_end(ts);
  return static_cast<std::int64_t>(
      std::ceil(end * m.rate.to_double() - 1e-6));
}

Status
Controller::grow_to_content_(ProjectId pid, project::Project& p,
                             AssetId comp)
{
  VALTZ_ASSIGN(project::Asset c, p.asset(comp));
  // Unset (0), its length follows its content already.
  if (c.timeline_frames <= 0) {
    return ok_status();
  }
  VALTZ_ASSIGN(std::int64_t end, content_end_(pid, comp));
  if (end > c.timeline_frames) {
    VALTZ_TRY(p.set_timeline(comp, end));
  }
  return ok_status();
}

Result<std::pair<std::int64_t, Rational>>
Controller::clip_frames_(project::Project& p, const project::Asset& a)
{
  if (is_comp(a)) {
    VALTZ_ASSIGN(std::int64_t n, length_of_(p.id(), a.id, 0));
    return std::pair{n, rate_of_(p, a)};
  }
  VALTZ_ASSIGN(project::AssetVersion v, p.version(a.id));
  return std::pair{v.info.frame_count, v.info.frame_rate.num > 0
                                           ? v.info.frame_rate
                                           : Rational{24, 1}};
}

Result<Json>
Controller::continuation_guide(ProjectId pid, AssetId clip, double seconds,
                               const std::string& model, std::string name,
                               std::string capture_name)
{
  auto undo = command_(pid, "continue.guide", clip);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  // Its grid and rate are all a guide needs of the model: without the
  // engine (valtzctl), Auto's first choice for clips from references.
  const models::ModelEntry* m = reference_model_(model);
  if (!m && (model.empty() || model == "auto")) {
    if (const auto& order = _catalog.auto_order("video", "edit");
        !order.empty()) {
      m = _catalog.find(order.front());
    }
  }
  if (!m) {
    return make_error(Code::NotFound, msg::kNoReferenceModel);
  }
  VALTZ_ASSIGN(project::Asset c, p->asset(clip));
  if (c.kind != AssetKind::Video) {
    return make_error(Code::InvalidArgument, msg::kContinueNeedsClip);
  }
  VALTZ_ASSIGN(auto have, clip_frames_(*p, c));
  const double rate =
      static_cast<double>(have.second.num) /
      static_cast<double>(std::max<std::int64_t>(1, have.second.den));
  if (have.first <= 0 || rate <= 0) {
    return make_error(Code::InvalidArgument, msg::kContinueNeedsClip);
  }
  // The guide's length in the MODEL's frames: what was asked rounded up
  // to the grid, down again to what the clip holds.
  const Json vp = jget(m->engine, "vpipe", Json::object());
  const double fps =
      jget(jget(vp, "defaults", Json::object()), "fps", 24.0);
  const Json grid = jget(vp, "frame_grid", Json::object());
  const std::int64_t step = std::max(1, jget(grid, "step", 1));
  const std::int64_t off = std::max(1, jget(grid, "offset", 1));
  const std::int64_t fit = static_cast<std::int64_t>(std::floor(
      static_cast<double>(have.first) * fps / rate + 1e-6));
  // Unasked, the length its continuations take: the tail a guided model
  // redoes (FL2VA's 22 frames), else the one a reference model reads.
  const Json through = jget(jget(vp, "continuation", Json::object()),
                            "guide", Json());
  std::int64_t frames =
      seconds > 0
          ? static_cast<std::int64_t>(std::ceil(seconds * fps - 1e-6))
      : through.is_object()
          ? jget<std::int64_t>(through, "frames", 22)
          : jget<std::int64_t>(jget(vp, "references", Json::object()),
                               "tail_frames", 90);
  frames = frames <= off ? off : off + (frames - off + step - 1) / step * step;
  if (frames > fit) {
    frames = fit < off + step ? fit : off + (fit - off) / step * step;
  }
  if (frames <= 0) {
    return make_error(Code::InvalidArgument, msg::kContinueNeedsClip);
  }
  const double guide_s = static_cast<double>(frames) / fps;
  // The clip's last guide_s seconds, in its own frames.
  const std::int64_t span = std::min<std::int64_t>(
      have.first, std::llround(guide_s * rate));
  VALTZ_ASSIGN(media::PixelSize size, own_frame_(*p, c, 0));
  const Rational model_rate =
      std::abs(fps - std::round(fps)) < 1e-6
          ? Rational{static_cast<std::int64_t>(std::lround(fps)), 1}
          : Rational{static_cast<std::int64_t>(std::lround(fps * 1000)),
                     1000};
  // What the guide shows, from which of its frames.
  AssetId shows = clip;
  project::LayerTime t;
  t.in = have.first - span;
  t.rate = have.second;
  Json out = Json::object();
  if (is_timeline(c)) {
    VALTZ_ASSIGN(auto tail, continued_tail_(pid, *p, c, have.first, rate,
                                            guide_s));
    if (tail) {
      shows = tail->clip;
      t.in = tail->in;
      t.rate = tail->rate;
    } else {
      VALTZ_ASSIGN(shows,
                   capture(pid, clip, {},
                           capture_name.empty() ? c.name
                                                : std::move(capture_name)));
    }
    out["composition"] = clip.str();
    out["end"] = have.first;
  }
  VALTZ_ASSIGN(AssetId g,
               new_composition_(pid, *p, AssetClass::Composition, size,
                                model_rate, name.empty() ? c.name : name,
                                c.folder));
  VALTZ_ASSIGN(auto placed, instantiate(pid, shows, g));
  VALTZ_TRY(set_layer_time(pid, g, placed.second, t));
  VALTZ_TRY(set_timeline(pid, g, frames));
  out["asset"] = g.str();
  out["shows"] = shows.str();
  out["frames"] = frames;
  out["seconds"] = guide_s;
  out["fps"] = fps;
  return out;
}

namespace {

// A track that changes nothing from frame `a` to `b` (from its layer's
// start): the identity at both and at every key between. Between two
// keys a value goes no further than they do -- linearly, held, or by
// Fritsch and Butland's spline, which never overshoots.
template <class K>
bool
still_along(const K& k, double a, double b)
{
  if (!k.at(a).identity() || !k.at(b).identity()) {
    return false;
  }
  return std::ranges::all_of(k.keys, [&](const auto& key) {
    const double f = static_cast<double>(key.frame);
    return f <= a || f >= b || key.value.identity();
  });
}

}  // namespace

Result<std::optional<Controller::ContinuedTail>>
Controller::continued_tail_(ProjectId pid, project::Project& p,
                            const project::Asset& tl, std::int64_t frames,
                            double rate, double seconds)
{
  using Tail = std::optional<ContinuedTail>;
  const double end = static_cast<double>(frames) / rate;
  const double from = std::max(0.0, end - seconds);
  constexpr double eps = 1e-6;
  VALTZ_ASSIGN(media::MovieStack m,
               movie_stack_(pid, tl.id, false, std::nullopt, 0));
  // The layers seen or heard in the tail: one alone, or none of this.
  const media::MovieLayer* only = nullptr;
  for (const auto& ml : m.layers) {
    if (!ml.visible || ml.timing.end() <= from + eps ||
        ml.timing.start >= end - eps) {
      continue;
    }
    if (only) {
      return Tail{};
    }
    only = &ml;
  }
  if (!only || !only->video || only->audio_only || only->mask ||
      only->timing.start > from + eps || only->timing.end() < end - eps ||
      !only->timing.constant_speed() ||
      std::abs(only->timing.speed_at_local(0) - 1.0) > eps) {
    return Tail{};
  }
  const auto l = std::ranges::find(tl.layers, only->id,
                                   &project::Layer::id);
  if (l == tl.layers.end() || !l->source || l->mask) {
    return Tail{};
  }
  // Plain ALONG THE TAIL: no look of its own there -- a crop, an
  // adjustment, its sound's -- a track that changes nothing along it
  // let be. A cleaned continuation lands silent over the clip it lies on,
  // then heard (overlay_cleaned_head_), and a timeline ending on it was
  // refused its kept latents: Continue offered the references alone.
  const Rational kr = rate_of_(p, tl);
  const double a = from - only->timing.start;
  const double b = end - only->timing.start;
  const auto along = [&](const auto& k) {
    const double r = k.rate.num > 0 ? k.rate.to_double() : kr.to_double();
    return still_along(k, a * r, b * r);
  };
  for (const auto& md : tl.modifiers) {
    if (md.layer != l->id) {
      continue;
    }
    const auto crop = crop_keys_of(tl, l->id);
    const bool plain =
        md.kind == "adjust"  ? along(adjustment_keys_of(tl, l->id))
        : md.kind == "crop"  ? along(crop.place) && along(crop.turn) &&
                                   along(crop.edge)
        : md.kind == "audio" ? along(sound_keys_of(tl, l->id))
        : md.kind == "speed" ? along(speed_keys_of(tl, l->id))
                             : false;
    if (!plain) {
      return Tail{};
    }
  }
  VALTZ_ASSIGN(project::Asset s, p.asset(*l->source));
  if (s.kind != AssetKind::Video ||
      (s.cls != AssetClass::Flat && s.cls != AssetClass::Generated)) {
    return Tail{};
  }
  VALTZ_ASSIGN(auto own, clip_frames_(p, s));
  const double own_rate = own.second.to_double();
  if (own.first <= 0 || own_rate <= 0) {
    return Tail{};
  }
  const std::int64_t in = std::clamp<std::int64_t>(
      std::llround(only->timing.source_at(from) * own_rate), 0,
      own.first - 1);
  return Tail{ContinuedTail{s.id, in, own.second}};
}

Result<std::optional<Controller::ContinuedClip>>
Controller::continued_clip_(ProjectId pid, project::Project& p,
                            const project::Asset& a, std::int64_t tail)
{
  using Clip = std::optional<ContinuedClip>;
  if (a.kind != AssetKind::Video) {
    return Clip{};
  }
  AssetId clip = a.id;
  std::int64_t end = -1;
  if (is_comp(a)) {
    // A guide or a timeline: the plain clip its tail shows alone, where
    // the tail ends in it.
    VALTZ_ASSIGN(auto have, clip_frames_(p, a));
    const double rate = have.second.to_double();
    if (have.first <= 0 || rate <= 0 || tail <= 0) {
      return Clip{};
    }
    const double seconds =
        static_cast<double>(std::min(tail, have.first)) / rate;
    VALTZ_ASSIGN(auto t, continued_tail_(pid, p, a, have.first, rate,
                                         seconds));
    if (!t) {
      return Clip{};
    }
    clip = t->clip;
    end = t->in + std::llround(seconds * t->rate.to_double());
  } else if (a.cls != AssetClass::Flat && a.cls != AssetClass::Generated) {
    return Clip{};
  }
  VALTZ_ASSIGN(project::AssetVersion v, p.version(clip));
  ContinuedClip out{clip, v.content, v.info.frame_count,
                    end < 0 ? v.info.frame_count : end,
                    jget(v.outputs, "latents", Json())};
  out.end = std::min(out.end, out.frames);
  return Clip{out};
}

Result<AssetId>
Controller::grab_frame(ProjectId pid, AssetId asset, std::int64_t frame,
                       std::string name)
{
  auto undo = command_(pid, "frame.grab", asset);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(asset));
  if (a.kind != AssetKind::Video) {
    return make_error(Code::InvalidArgument, msg::kGrabNeedsClip);
  }
  VALTZ_ASSIGN(auto have, clip_frames_(*p, a));
  VALTZ_ASSIGN(media::PixelSize size, own_frame_(*p, a, 0));
  VALTZ_ASSIGN(AssetId still,
               new_composition_(pid, *p, AssetClass::Still, size, {0, 1},
                                name.empty() ? a.name : name, a.folder));
  VALTZ_ASSIGN(auto placed, instantiate(pid, asset, still));
  // No further than its last picture: by its own time for a clip as it
  // is -- a count made from its track's length (one probed before) may
  // hold a frame more than it shows, and a grab there drew nothing.
  std::int64_t last = std::max<std::int64_t>(0, have.first - 1);
  if (!is_comp(a)) {
    if (auto file = p->media_path(a.id, 0); file.ok()) {
      if (const auto shown = media::last_picture_frame(*file, have.second);
          shown >= 0) {
        last = std::min(last, shown);
      }
    }
  }
  project::LayerTime t;
  t.in = std::clamp<std::int64_t>(frame, 0, last);
  t.rate = have.second;
  VALTZ_TRY(set_layer_time(pid, still, placed.second, t));
  return still;
}

Result<std::pair<AssetId, std::string>>
Controller::make_inpaint_mask(ProjectId pid, AssetId clip, std::string name)
{
  auto undo = command_(pid, "inpaint.mask", clip);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(clip));
  if (a.kind != AssetKind::Video) {
    return make_error(Code::InvalidArgument, msg::kControlNeedsClip,
                      {{"name", a.name}});
  }
  VALTZ_ASSIGN(auto have, clip_frames_(*p, a));
  VALTZ_ASSIGN(media::PixelSize size, own_frame_(*p, a, 0));
  VALTZ_ASSIGN(AssetId mask,
               new_composition_(pid, *p, AssetClass::Composition, size,
                                have.second,
                                name.empty() ? a.name + " mask" : name,
                                a.folder));
  VALTZ_TRY(instantiate(pid, clip, mask));
  VALTZ_ASSIGN(std::string drawn, markup_layer(pid, mask, {}, 0));
  VALTZ_TRY(stretch_layer(pid, mask, drawn,
                          std::max<std::int64_t>(1, have.first)));
  return std::pair{mask, drawn};
}

Status
Controller::decompose(ProjectId pid, AssetId aid, const std::string& layer)
{
  auto undo = command_(pid, "layer.decompose", aid, layer);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset c, p->asset(aid));
  VALTZ_TRY(unlocked_(c, layer));
  if (!is_comp(c)) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", c.name}});
  }
  auto ls = c.layers;
  auto it = find_layer(ls, layer);
  if (it == ls.end() || !it->source) {
    return make_error(Code::InvalidArgument, msg::kDecomposeNeedsComposition);
  }
  const project::Layer inst = *it;
  const std::size_t at = static_cast<std::size_t>(it - ls.begin());
  VALTZ_ASSIGN(project::Asset src, p->asset(*inst.source));
  if (!is_comp(src)) {
    return make_error(Code::InvalidArgument, msg::kDecomposeNeedsComposition);
  }
  // What cannot be carried over exactly is refused, by name.
  if (inst.mask || (at + 1 < ls.size() && ls[at + 1].mask)) {
    return make_error(Code::InvalidArgument, msg::kDecomposeMask);
  }
  const auto adj = adjustment_keys_of(c, inst.id);
  const auto crop = crop_keys_of(c, inst.id);
  if (!adj.identity() || !speed_keys_of(c, inst.id).identity() ||
      !sound_keys_of(c, inst.id).identity() || crop.place.keys.size() > 1 ||
      crop.turn.keys.size() > 1 || !crop.edge.identity()) {
    return make_error(Code::InvalidArgument, msg::kDecomposeLook);
  }
  if (is_timeline(src) && !is_timeline(c)) {
    return make_error(Code::InvalidArgument, msg::kDecomposeTimeline);
  }
  if (paged(src)) {
    return make_error(Code::InvalidArgument, msg::kDecomposePages);
  }
  // A clip's sound in a composition of sound would show its picture in
  // one with a frame.
  if (src.kind == AssetKind::Audio && c.kind != AssetKind::Audio &&
      std::ranges::any_of(src.layers, [&](const project::Layer& k) {
        if (!k.source) {
          return false;
        }
        auto ks = p->asset(*k.source);
        return ks.ok() && clip_like(*ks);
      })) {
    return make_error(Code::InvalidArgument, msg::kDecomposeClipSound);
  }
  if (is_timeline(src) && is_timeline(c) &&
      !(rate_of_(*p, src) == rate_of_(*p, c))) {
    return make_error(Code::InvalidArgument, msg::kDecomposeRate);
  }
  const media::Crop outer = crop.at(0);
  media::PixelSize in_frame, out_frame;
  if (src.kind != AssetKind::Audio) {
    VALTZ_ASSIGN(in_frame, shown_size_(*p, src.id, 0, 0));
    VALTZ_ASSIGN(out_frame, own_frame_(*p, c, 0));
  }
  // The inner composition's own frame, and where it lies on its canvas.
  media::PixelSize inner_own = in_frame;
  if (src.kind != AssetKind::Audio) {
    VALTZ_ASSIGN(inner_own, own_frame_(*p, src, 0));
  }
  const media::Affine outer_m = placement(outer, in_frame, out_frame);
  media::Affine shift;  // own frame -> canvas (Canvas Size)
  if (src.canvas.set()) {
    shift.tx = src.canvas.x;
    shift.ty = src.canvas.height - inner_own.height - src.canvas.y;
  }
  const Rational rate = is_timeline(c) ? rate_of_(*p, c) : Rational{24, 1};
  // The inner timeline's window the layer shows, in its frames.
  const std::int64_t win_in = std::max<std::int64_t>(0, inst.time.in);
  std::int64_t win_len = -1;
  if (is_timeline(src)) {
    if (inst.time.duration > 0) {
      win_len = inst.time.duration;
    } else if (inst.time.out >= 0) {
      win_len = inst.time.out + 1 - win_in;
    }
  }
  std::vector<project::Layer> kids;
  std::vector<project::Modifier> kid_mods;
  std::map<std::string, std::string> renamed;
  auto used = ls;
  for (const auto& k : src.layers) {
    project::Layer n = k;
    // In the instance's folder, where it was (the inner one's are not
    // carried).
    n.folder = inst.folder;
    // Layer 0 keeps its id: new takes still go there.
    n.id = kids.empty() && inst.id.empty() ? std::string()
                                           : next_layer_id(used);
    used.push_back(n);
    renamed[k.id] = n.id;
    if (n.name.empty()) {
      n.name = k.id.empty() ? "Layer 0" : "Layer " + k.id;
    }
    if (kids.empty()) {
      n.mask = false;
    }
    // Time: where the window lies, from the instance's start (a still's
    // pages: the instance's).
    if (is_timeline(c) || paged(c)) {
      if (is_timeline(src)) {
        std::int64_t start = k.time.offset - win_in;
        if (start < 0) {
          // It began before the window: its marks move on by as much.
          if (!speed_keys_of(src, k.id).identity()) {
            return make_error(Code::InvalidArgument, msg::kDecomposeLook);
          }
          VALTZ_ASSIGN(TimedSource ts, timed_source_(pid, *p, k, true,
                                                     inner_own, 0));
          const double secs = static_cast<double>(-start) /
                              rate.to_double();
          const Rational mr = k.time.rate.num > 0 ? k.time.rate
                                                  : ts.mark_rate;
          if (ts.seconds > 0 || k.time.in >= 0) {
            n.time.in = std::max<std::int64_t>(0, k.time.in) +
                        std::llround(secs * mr.to_double());
            n.time.rate = mr;
          }
          if (n.time.duration > 0) {
            n.time.duration = std::max<std::int64_t>(1, n.time.duration +
                                                            start);
          }
          start = 0;
        }
        if (win_len >= 0 && start >= win_len) {
          continue;  // after the window: not shown
        }
        n.time.offset = inst.time.offset + start;
        if (win_len >= 0) {
          // Cut where the window ends.
          const std::int64_t room = win_len - start;
          if (n.time.duration == 0 || n.time.duration > room) {
            VALTZ_ASSIGN(TimedSource ts, timed_source_(pid, *p, k, true,
                                                       inner_own, 0));
            project::LayerTime at = n.time;
            at.offset = 0;
            const auto lt = timing_over_(at, ts, rate,
                                         speed_keys_of(src, k.id));
            const double len = lt.length * rate.to_double();
            if (!std::isfinite(len) ||
                len > static_cast<double>(room)) {
              n.time.duration = room;
            }
          }
        }
      } else {
        // A still's layers: on for as long as the layer was.
        n.time = {};
        n.time.in = k.time.in;
        n.time.rate = k.time.rate;
        n.time.offset = inst.time.offset;
        n.time.duration = inst.time.duration;
      }
    }
    // Placement: the inner one, then the layer's own, as one crop.
    for (const auto& m : layer_mods(src, k.id, n.id)) {
      if (m.kind != "crop") {
        kid_mods.push_back(m);
      }
    }
    if (src.kind != AssetKind::Audio && k.source) {
      VALTZ_ASSIGN(media::PixelSize content,
                   shown_size_(*p, *k.source, k.source_version, 0));
      const auto kc = crop_keys_of(src, k.id);
      std::set<std::int64_t> frames = {0};
      for (const auto& key : kc.place.keys) {
        frames.insert(key.frame);
      }
      for (const auto& key : kc.turn.keys) {
        frames.insert(key.frame);
      }
      media::KeyedCrop out;
      out.rate = kc.rate.num > 0 ? kc.rate : rate;
      out.place.rate = out.rate;
      out.turn.rate = out.rate;
      for (const std::int64_t f : frames) {
        const media::Crop inner = kc.at(static_cast<double>(f));
        const media::Affine m = then(
            then(placement(inner, content, inner_own), shift), outer_m);
        auto cr = crop_for(m, content, out_frame);
        if (!cr) {
          return make_error(Code::InvalidArgument, msg::kDecomposeSkew);
        }
        media::Crop place = *cr;
        place.rotate = 0;
        // Each track on as the inner one went on from there.
        const auto at = static_cast<double>(f);
        out.place.keys.push_back({f, place, kc.place.interp_at(at)});
        out.turn.keys.push_back({f, {cr->rotate}, kc.turn.interp_at(at)});
      }
      // The clip is the content's own: carried as it was.
      out.edge = kc.edge;
      out.edge.rate = out.rate;
      out.pad = {0, 0, 0, 0};
      kid_mods.push_back({"crop", n.id, media::to_json(out)});
    }
    kids.push_back(std::move(n));
  }
  // The instance gives way to its layers, in its place.
  ls.erase(ls.begin() + static_cast<std::ptrdiff_t>(at));
  ls.insert(ls.begin() + static_cast<std::ptrdiff_t>(at), kids.begin(),
            kids.end());
  std::vector<project::Modifier> mods = c.modifiers;
  drop_layer_mods(mods, inst.id);
  mods.insert(mods.end(), kid_mods.begin(), kid_mods.end());
  VALTZ_TRY(p->set_modifiers(aid, std::move(mods)));
  VALTZ_TRY(p->set_layers(aid, std::move(ls)));
  VALTZ_TRY(p->update_asset(aid, [&](project::Asset& x) -> Status {
    std::erase_if(x.transitions, [&](const project::Transition& t) {
      return t.from == inst.id || t.to == inst.id;
    });
    for (const auto& t : src.transitions) {
      auto f = renamed.find(t.from);
      auto g = renamed.find(t.to);
      if (f != renamed.end() && g != renamed.end()) {
        project::Transition n = t;
        n.from = f->second;
        n.to = g->second;
        x.transitions.push_back(std::move(n));
      }
    }
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "layers"}});
  return ok_status();
}

Result<AssetId>
Controller::derive_modified(ProjectId pid, AssetId source, std::string name)
{
  auto undo = command_(pid, "asset.modify", source);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset s, p->asset(source));
  if (s.kind != AssetKind::Image && s.kind != AssetKind::Video &&
      s.kind != AssetKind::Audio) {
    return make_error(Code::InvalidArgument, msg::kModifyNeedsMedia);
  }
  if (is_comp(s) || s.cls == AssetClass::Markup) {
    // A copy of it, to change instead.
    project::Asset c = s;
    c.name = name.empty() ? s.name : std::move(name);
    c.head = 0;
    c.recipe = {};
    c.origin = project::Origin::Source;
    c.tags.clear();
    VALTZ_ASSIGN(project::Asset made, p->add_asset(std::move(c), 48));
    post_("assets.changed", JobId{}, {{"project", pid}, {"asset", made.id},
                                      {"reason", "defined"}});
    return made.id;
  }
  if (s.head == 0) {
    return make_error(Code::NotFound, msg::kAssetHasNoContent);
  }
  // A flat or generated asset has no look of its own: a composition of
  // one layer showing it takes one.
  media::PixelSize size;
  Rational rate{0, 1};
  if (s.kind != AssetKind::Audio) {
    VALTZ_ASSIGN(size, shown_size_(*p, source, 0, 0));
  }
  if (s.kind == AssetKind::Video) {
    VALTZ_ASSIGN(project::AssetVersion v, p->version(source, s.head));
    rate = v.info.frame_rate;
  }
  VALTZ_ASSIGN(AssetId c, new_composition_(
      pid, *p,
      s.kind == AssetKind::Image ? AssetClass::Still
                                 : AssetClass::Composition,
      size, rate, name.empty() ? s.name : std::move(name), s.folder));
  project::Layer l0;
  l0.source = source;
  l0.name = utf8_prefix(one_line(s.name), 64);
  VALTZ_TRY(p->set_layers(c, {l0}));
  return c;
}

Result<AssetId>
Controller::capture(ProjectId pid, AssetId source,
                    const std::vector<std::string>& layers, std::string name)
{
  auto undo = command_(pid, "asset.capture", source);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset s, p->asset(source));
  if (!is_comp(s)) {
    // As it is, pinned: a composition of one layer showing this version.
    VALTZ_ASSIGN(AssetId c, derive_modified(pid, source, std::move(name)));
    VALTZ_ASSIGN(project::Asset ca, p->asset(c));
    auto ls = ca.layers;
    for (auto& l : ls) {
      l.source_version = s.head;
    }
    VALTZ_TRY(p->set_layers(c, std::move(ls)));
    return c;
  }
  auto chosen = [&](const std::string& id) {
    return layers.empty() || std::ranges::find(layers, id) != layers.end();
  };
  std::vector<project::Layer> keep;
  for (auto l : s.layers) {
    if (!chosen(l.id)) {
      continue;
    }
    // What it shows now, pinned.
    if (l.source && l.source_version == 0) {
      VALTZ_ASSIGN(project::Asset sa, p->asset(*l.source));
      l.source_version = sa.head;
    }
    keep.push_back(std::move(l));
  }
  if (keep.empty()) {
    return make_error(Code::InvalidArgument, "no such layer to capture");
  }
  std::vector<project::Modifier> mods;
  for (const auto& m : s.modifiers) {
    if (std::ranges::any_of(keep, [&](const project::Layer& l) {
          return l.id == m.layer;
        })) {
      mods.push_back(m);
    }
  }
  project::Asset c;
  c.name = name.empty() ? s.name : std::move(name);
  c.kind = s.kind;
  c.cls = s.cls;
  c.canvas = s.canvas;
  c.timeline_frames = s.timeline_frames;
  c.pages = s.pages;
  c.rate = s.rate.num > 0 ? s.rate : rate_of_(*p, s);
  c.folder = s.folder;
  if (!keep.front().id.empty() && !s.canvas.framed() &&
      s.kind != AssetKind::Audio) {
    // From before frames, without its bottom: on a frame of the old
    // canvas's size, each layer where it was.
    VALTZ_ASSIGN(media::PixelSize own, own_frame_(*p, s, 0));
    c.canvas.frame_w = own.width;
    c.canvas.frame_h = own.height;
  }
  for (const auto& t : s.transitions) {
    if (chosen(t.from) && chosen(t.to)) {
      c.transitions.push_back(t);
    }
  }
  keep.front().mask = false;
  c.layers = std::move(keep);
  c.modifiers = std::move(mods);
  VALTZ_ASSIGN(project::Asset made, p->add_asset(std::move(c), 48));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", made.id},
                                    {"reason", "defined"}});
  return made.id;
}

Result<AssetId>
Controller::flatten_asset(ProjectId pid, AssetId aid, std::string name)
{
  auto undo = command_(pid, "asset.flatten", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (a.kind == AssetKind::Text || a.kind == AssetKind::Other) {
    return make_error(Code::InvalidArgument, msg::kModifyNeedsMedia);
  }
  if (name.empty()) {
    name = a.name;
  }
  const Json from = {{"asset", aid.str()}, {"version", a.head}};
  if (a.cls == AssetClass::Flat || a.cls == AssetClass::Generated) {
    if (a.head == 0) {
      return make_error(Code::NotFound, msg::kAssetHasNoContent);
    }
    // Its take, as a flat copy: the same file.
    project::Asset f;
    f.name = std::move(name);
    f.kind = a.kind;
    f.cls = AssetClass::Flat;
    f.folder = a.folder;
    f.from = from;
    VALTZ_ASSIGN(project::Asset made, p->add_asset(std::move(f), 64));
    project::Recipe r;
    r.op = "flatten";
    VALTZ_ASSIGN(auto v, p->share_version(made.id, aid, a.head, r, {}));
    (void)v;
    post_("assets.changed", JobId{}, {{"project", pid}, {"asset", made.id},
                                      {"reason", "defined"}});
    return made.id;
  }
  if (paged(a)) {
    // A picture a page, each named by its page; the first is returned.
    std::optional<AssetId> first;
    for (std::int64_t i = 0; i < a.pages; ++i) {
      VALTZ_ASSIGN(AssetId made, flat_page_(
          pid, a, i, std::format("{}, page {}", name, i + 1)));
      if (!first) {
        first = made;
      }
    }
    return *first;
  }
  return flat_page_(pid, a, 0, std::move(name));
}

Result<AssetId>
Controller::flat_page_(ProjectId pid, const project::Asset& a,
                       std::int64_t page, std::string name)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(fs::path file, a.cls == AssetClass::Still
                                  ? rendered_page_(pid, a.id, page, 0)
                                  : rendered_(pid, a.id, 0, 0));
  project::ImportOptions io;
  io.placement = project::Placement::Copy;
  io.name = std::move(name);
  VALTZ_ASSIGN(project::Asset made, p->import_file(file, io));
  Json from = {{"asset", a.id.str()}, {"version", a.head}};
  if (paged(a)) {
    from["page"] = page;
  }
  VALTZ_TRY(p->update_asset(made.id, [&](project::Asset& x) -> Status {
    x.cls = AssetClass::Flat;
    x.source_path.clear();
    x.folder = a.folder;
    x.from = from;
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", made.id},
                                    {"reason", "defined"}});
  return made.id;
}

}

namespace valtz {

// ---- capture --------------------------------------------------------------

namespace {

// "23:10": the local time, as a recording is named.
std::string
local_time_hm()
{
  const std::time_t t = std::time(nullptr);
  std::tm tm{};
  localtime_r(&t, &tm);
  return std::format("{:02}:{:02}", tm.tm_hour, tm.tm_min);
}

}

Json
Controller::capture_sources() const
{
  Json out = Json::array();
  for (const auto& s : media::capture_sources()) {
    Json j = {{"id", s.id}, {"name", s.name}, {"kind", s.kind},
              {"preferred", s.preferred}};
    // A microphone's input volume, where it has one to set.
    if (s.input_volume) {
      j["input_volume"] = std::round(*s.input_volume * 1000) / 1000;
    }
    out.push_back(std::move(j));
  }
  return {{"sources", std::move(out)},
          {"microphone", media::microphone_permission()}};
}

Status
Controller::set_input_volume(const std::string& source, double volume)
{
  return media::set_input_volume(source, volume);
}

Status
Controller::start_capture(ProjectId pid, std::optional<AssetId> into,
                          const std::string& source,
                          std::optional<std::int64_t> voice_over_at)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  const AssetId aid = into.value_or(AssetId{});
  if (voice_over_at && !into) {
    return make_error(Code::InvalidArgument, msg::kVoiceOverNeedsTime);
  }
  if (into) {
    VALTZ_ASSIGN(project::Asset a, p->asset(*into));
    // A voice-over goes onto any composition in time; else sound goes
    // into a composition of sound alone.
    if (voice_over_at && !is_timeline(a)) {
      return make_error(Code::InvalidArgument, msg::kVoiceOverNeedsTime);
    }
    if (!voice_over_at &&
        (a.cls != AssetClass::Composition || a.kind != AssetKind::Audio)) {
      return make_error(Code::InvalidArgument, msg::kCaptureNeedsSound);
    }
  }
  std::lock_guard lk(_capture_mu);
  if (_capture) {
    return make_error(Code::Busy, msg::kCaptureRunning);
  }
  std::string name = source;
  for (const auto& s : media::capture_sources()) {
    if (s.id == source) {
      name = s.name;
    }
  }
  const fs::path out = p->blobs().tmp_dir() /
                       std::format("capture-{}.wav", JobId::make().str());
  VALTZ_ASSIGN(_capture, media::SoundCapture::start(source, out));
  _capture_project = pid;
  _capture_asset = aid;
  _capture_name = name;
  _capture_at.reset();
  if (voice_over_at) {
    _capture_at = std::max<std::int64_t>(0, *voice_over_at);
  }
  _capture_cue.reset();
  post_("capture.started", JobId{}, {{"project", pid}, {"asset", aid},
                                     {"source", source}});
  return ok_status();
}

Controller::VoiceOverPlace
Controller::voice_over_place(std::int64_t at, double fps, double lead)
{
  VoiceOverPlace out;
  if (fps <= 0) {
    out.offset = at;
    return out;
  }
  // The recording's first sample, in the composition's seconds.
  const double t0 = static_cast<double>(at) / fps - lead;
  if (t0 <= 0) {
    out.in_ms = std::llround(-t0 * 1000);
    return out;
  }
  out.offset = static_cast<std::int64_t>(std::ceil(t0 * fps - 1e-6));
  out.in_ms = std::max<std::int64_t>(
      0, std::llround((static_cast<double>(out.offset) / fps - t0) * 1000));
  return out;
}

Status
Controller::cue_capture(double host_seconds)
{
  std::lock_guard lk(_capture_mu);
  if (!_capture) {
    return make_error(Code::InvalidArgument, msg::kNoCapture);
  }
  // The first start counts: a take is lined up by it.
  if (!_capture_cue) {
    _capture_cue = host_seconds;
  }
  return ok_status();
}

Json
Controller::capture_state() const
{
  std::lock_guard lk(_capture_mu);
  if (!_capture) {
    return {{"recording", false}};
  }
  return {{"recording", true},
          {"project", _capture_project},
          {"asset", _capture_asset.is_nil() ? std::string()
                                            : _capture_asset.str()},
          {"source", _capture->source()},
          {"name", _capture_name},
          {"seconds", _capture->seconds()},
          {"level", _capture->level()},
          {"voice_over", _capture_at.has_value()},
          {"at", _capture_at.value_or(0)}};
}

Result<AssetId>
Controller::stop_capture()
{
  std::unique_ptr<media::SoundCapture> c;
  ProjectId pid;
  AssetId comp;
  std::string name;
  std::optional<std::int64_t> voice_at;
  std::optional<double> cue;
  {
    std::lock_guard lk(_capture_mu);
    if (!_capture) {
      return make_error(Code::InvalidArgument, msg::kNoCapture);
    }
    c = std::move(_capture);
    pid = _capture_project;
    comp = _capture_asset;
    name = _capture_name;
    voice_at = _capture_at;
    cue = _capture_cue;
  }
  const fs::path file = c->file();
  const double first = c->started_at();
  const Status st = c->stop();
  c.reset();
  std::error_code ec;
  post_("capture.stopped", JobId{}, {{"project", pid}, {"asset", comp}});
  if (!st.ok()) {
    fs::remove(file, ec);
    return st.error();
  }
  // The recording: a flat sound of the project's, and on the
  // composition when it went into one -- one command.
  auto undo = command_(pid, "capture.record", comp);
  project::Project* p = project(pid);
  if (!p) {
    fs::remove(file, ec);
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (comp.is_nil()) {
    return import_taken_(pid, file, std::format("{} {}", name,
                                                local_time_hm()), "");
  }
  VALTZ_ASSIGN(project::Asset c_asset, p->asset(comp));
  VALTZ_ASSIGN(AssetId made,
               import_taken_(pid, file,
                             std::format("{} {}", name, local_time_hm()),
                             c_asset.folder));
  if (voice_at) {
    const double lead =
        cue && std::isfinite(first) ? *cue - first : 0.0;
    const auto place = voice_over_place(
        *voice_at, rate_of_(*p, c_asset).to_double(), lead);
    VALTZ_ASSIGN(auto placed,
                 instantiate(pid, made, comp, std::nullopt, place.offset,
                             false));
    if (place.in_ms > 0) {
      VALTZ_ASSIGN(project::Asset now, p->asset(comp));
      auto l = find_layer(now.layers, placed.second);
      if (l != now.layers.end()) {
        project::LayerTime t = l->time;
        t.in = place.in_ms;
        VALTZ_TRY(set_layer_time(pid, comp, placed.second, t));
      }
    }
    return made;
  }
  // In its blank layer, else a new one on top.
  std::optional<std::string> at;
  for (const auto& l : c_asset.layers) {
    if (l.empty()) {
      at = l.id;
    }
  }
  VALTZ_ASSIGN(auto placed, instantiate(pid, made, comp, at, 0));
  (void)placed;
  return made;
}

Result<AssetId>
Controller::import_taken_(ProjectId pid, const fs::path& file,
                          std::string name, std::string folder)
{
  project::Project* p = project(pid);
  std::error_code ec;
  if (!p) {
    fs::remove(file, ec);
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  project::ImportOptions io;
  io.placement = project::Placement::Copy;
  io.name = std::move(name);
  auto made = p->import_file(file, io);
  fs::remove(file, ec);
  if (!made.ok()) {
    return made.error();
  }
  VALTZ_TRY(p->update_asset(made->id, [&](project::Asset& x) -> Status {
    x.cls = AssetClass::Flat;
    x.source_path.clear();
    x.folder = folder;
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", made->id},
                                    {"reason", "imported"}});
  return made->id;
}

// ---- the camera --------------------------------------------------------

Json
Controller::camera_sources() const
{
  Json out = Json::array();
  for (const auto& c : media::camera_sources()) {
    out.push_back({{"id", c.id}, {"name", c.name},
                   {"preferred", c.preferred}});
  }
  return {{"cameras", std::move(out)},
          {"camera", media::camera_permission()},
          {"microphone", media::microphone_permission()}};
}

Status
Controller::start_camera(ProjectId pid, const std::string& camera,
                         bool sound)
{
  if (!project(pid)) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  std::lock_guard lk(_camera_mu);
  if (_camera) {
    if (_camera_project == pid && (camera.empty() || camera == _camera_id)) {
      return ok_status();
    }
    _camera.reset();
  }
  VALTZ_ASSIGN(_camera, media::CameraCapture::start(camera, sound));
  _camera_project = pid;
  _camera_id = camera;
  post_("camera.started", JobId{}, {{"project", pid},
                                    {"name", _camera->name()}});
  return ok_status();
}

Json
Controller::camera_state() const
{
  std::lock_guard lk(_camera_mu);
  if (!_camera) {
    return {{"on", false}};
  }
  const media::CameraCapture::Frame f = _camera->newest();
  if (f.surface) {
    CFRelease(f.surface);
  }
  return {{"on", true},
          {"project", _camera_project},
          {"camera", _camera_id},
          {"name", _camera->name()},
          {"recording", _camera->recording()},
          {"seconds", _camera->seconds()},
          {"width", f.width},
          {"height", f.height},
          {"frames", f.count}};
}

media::CameraCapture::Frame
Controller::camera_frame() const
{
  std::lock_guard lk(_camera_mu);
  return _camera ? _camera->newest() : media::CameraCapture::Frame{};
}

Result<AssetId>
Controller::camera_snap()
{
  ProjectId pid;
  std::string name;
  fs::path file;
  {
    std::lock_guard lk(_camera_mu);
    if (!_camera) {
      return make_error(Code::InvalidArgument, msg::kNoCamera);
    }
    project::Project* p = project(_camera_project);
    if (!p) {
      return make_error(Code::NotFound, msg::kProjectNotOpen);
    }
    pid = _camera_project;
    name = _camera->name();
    file = p->blobs().tmp_dir() /
           std::format("camera-{}.jpg", JobId::make().str());
    VALTZ_TRY(_camera->snap(file));
  }
  auto undo = command_(pid, "capture.camera");
  return import_taken_(pid, file, std::format("{} {}", name,
                                              local_time_hm()), "");
}

Status
Controller::camera_record()
{
  std::lock_guard lk(_camera_mu);
  if (!_camera) {
    return make_error(Code::InvalidArgument, msg::kNoCamera);
  }
  project::Project* p = project(_camera_project);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  return _camera->record(p->blobs().tmp_dir() /
                         std::format("camera-{}.mov", JobId::make().str()));
}

Result<AssetId>
Controller::camera_stop_recording()
{
  ProjectId pid;
  std::string name;
  fs::path file;
  {
    std::lock_guard lk(_camera_mu);
    if (!_camera || !_camera->recording()) {
      return make_error(Code::InvalidArgument, msg::kNoCamera);
    }
    pid = _camera_project;
    name = _camera->name();
    file = _camera->file();
    VALTZ_TRY(_camera->stop_recording());
  }
  auto undo = command_(pid, "capture.camera");
  return import_taken_(pid, file, std::format("{} {}", name,
                                              local_time_hm()), "");
}

Status
Controller::stop_camera()
{
  std::unique_ptr<media::CameraCapture> c;
  {
    std::lock_guard lk(_camera_mu);
    c = std::move(_camera);
  }
  if (c) {
    VALTZ_LOG_INFO("capture", "camera {} off", c->name());
  }
  return ok_status();
}

Status
Controller::cancel_capture()
{
  std::unique_ptr<media::SoundCapture> c;
  ProjectId pid;
  AssetId comp;
  {
    std::lock_guard lk(_capture_mu);
    if (!_capture) {
      return make_error(Code::InvalidArgument, msg::kNoCapture);
    }
    c = std::move(_capture);
    pid = _capture_project;
    comp = _capture_asset;
  }
  const fs::path file = c->file();
  (void)c->stop();
  c.reset();
  std::error_code ec;
  fs::remove(file, ec);
  post_("capture.stopped", JobId{}, {{"project", pid}, {"asset", comp},
                                     {"cancelled", true}});
  return ok_status();
}

}
