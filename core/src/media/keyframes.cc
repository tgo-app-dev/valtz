#include "valtz/media/keyframes.h"

#include <cmath>

namespace valtz::media {

namespace {

double
mix(double a, double b, double t)
{
  return a + (b - a) * t;
}

int
mix(int a, int b, double t)
{
  return static_cast<int>(std::lround(mix(static_cast<double>(a),
                                          static_cast<double>(b), t)));
}

// A key's frame and how it goes on, into its value's JSON.
template <class T>
void
key_json(Json& v, const Keyframe<T>& key)
{
  v["frame"] = key.frame;
  if (key.interp != Interp::Linear) {
    v["interp"] = to_str(key.interp);
  }
}

// A track's JSON from its keys' own: each key's value, with its frame.
template <class T, class ValueJson>
Json
track_json(const Keyed<T>& k, ValueJson value_json)
{
  if (k.identity()) {
    return Json::object();
  }
  Json keys = Json::array();
  for (const auto& key : k.keys) {
    Json v = value_json(key.value);
    if (!v.is_object()) {
      v = Json::object();
    }
    key_json(v, key);
    keys.push_back(std::move(v));
  }
  return {{"keys", std::move(keys)},
          {"rate_num", k.rate.num},
          {"rate_den", k.rate.den}};
}

// `eased`: the keys' "interp" read (the look's tracks); else linear.
template <class T, class ValueFromJson>
Keyed<T>
track_from_json(const Json& j, ValueFromJson value_from_json,
                bool eased = true)
{
  Keyed<T> k;
  if (!j.is_object()) {
    return k;
  }
  const Json keys = jget(j, "keys", Json());
  if (!keys.is_array()) {
    // A still's flat value: the whole clip.
    if (!j.empty()) {
      k.keys.push_back({0, value_from_json(j)});
    }
    return k;
  }
  for (const auto& v : keys) {
    if (!v.is_object()) {
      continue;
    }
    const auto f = std::max<std::int64_t>(0, jget<std::int64_t>(v, "frame",
                                                                 0));
    k.keys.push_back({f, value_from_json(v),
                      eased ? interp_from_str(jget<std::string>(v, "interp",
                                                                ""))
                            : Interp::Linear});
  }
  std::stable_sort(k.keys.begin(), k.keys.end(),
                   [](const Keyframe<T>& a, const Keyframe<T>& b) {
                     return a.frame < b.frame;
                   });
  k.keys.erase(std::unique(k.keys.begin(), k.keys.end(),
                           [](const Keyframe<T>& a, const Keyframe<T>& b) {
                             return a.frame == b.frame;
                           }),
               k.keys.end());
  k.rate = Rational{jget<std::int64_t>(j, "rate_num", 0),
                    std::max<std::int64_t>(1, jget<std::int64_t>(
                                                  j, "rate_den", 1))};
  return k;
}

// Each number of `a` made by `f` from it and the same number of `p`,
// `b` and `n`; `a`'s other parts kept (as each lerp keeps them).
template <class F>
Speed
zip(const Speed& p, const Speed& a, const Speed& b, const Speed& n, F f)
{
  return {f(p.rate, a.rate, b.rate, n.rate)};
}

template <class F>
Sound
zip(const Sound& p, const Sound& a, const Sound& b, const Sound& n, F f)
{
  Sound o{f(p.volume, a.volume, b.volume, n.volume),
          f(p.pitch, a.pitch, b.pitch, n.pitch)};
  for (std::size_t i = 0; i < o.eq.size(); ++i) {
    o.eq[i] = f(p.eq[i], a.eq[i], b.eq[i], n.eq[i]);
  }
  for (double Sound::*m : {&Sound::reverb_mix, &Sound::reverb_decay,
                           &Sound::reverb_damping, &Sound::pan,
                           &Sound::width, &Sound::distance}) {
    o.*m = f(p.*m, a.*m, b.*m, n.*m);
  }
  return o;
}

template <class F>
Adjustments
zip(const Adjustments& p, const Adjustments& a, const Adjustments& b,
    const Adjustments& n, F f)
{
  Adjustments o;
  for (double Adjustments::*m :
       {&Adjustments::exposure, &Adjustments::contrast,
        &Adjustments::highlights, &Adjustments::shadows,
        &Adjustments::vibrance, &Adjustments::saturation,
        &Adjustments::temperature, &Adjustments::tint,
        &Adjustments::alpha}) {
    o.*m = f(p.*m, a.*m, b.*m, n.*m);
  }
  // The color mixer's curves, laid on one another's points: each value
  // and slope there on its own.
  o.mix = zip_mix(p.mix, a.mix, b.mix, n.mix, f);
  // The grade's tints as points on the wheel's disk, its ranges as
  // numbers.
  o.grade = zip_grade(p.grade, a.grade, b.grade, n.grade, f);
  return o;
}

template <class F>
Crop
zip(const Crop& p, const Crop& a, const Crop& b, const Crop& n, F f)
{
  Crop o = a.content.width > 0 ? a : b;
  auto whole = [&](int pv, int av, int bv, int nv) {
    return static_cast<int>(std::lround(f(pv, av, bv, nv)));
  };
  o.canvas = {whole(p.canvas.width, a.canvas.width, b.canvas.width,
                    n.canvas.width),
              whole(p.canvas.height, a.canvas.height, b.canvas.height,
                    n.canvas.height)};
  for (double Crop::*m : {&Crop::scale_x, &Crop::scale_y, &Crop::offset_x,
                          &Crop::offset_y, &Crop::rotate}) {
    o.*m = f(p.*m, a.*m, b.*m, n.*m);
  }
  for (int i = 0; i < 4; ++i) {
    o.pad[i] = f(p.pad[i], a.pad[i], b.pad[i], n.pad[i]);
    o.clip[i] = f(p.clip[i], a.clip[i], b.clip[i], n.clip[i]);
  }
  return o;
}

template <class F>
Clip
zip(const Clip& p, const Clip& a, const Clip& b, const Clip& n, F f)
{
  Clip o;
  for (int i = 0; i < 4; ++i) {
    o.edges[i] = f(p.edges[i], a.edges[i], b.edges[i], n.edges[i]);
  }
  return o;
}

template <class F>
Rotation
zip(const Rotation& p, const Rotation& a, const Rotation& b,
    const Rotation& n, F f)
{
  return {f(p.degrees, a.degrees, b.degrees, n.degrees)};
}

template <class T>
T
spline_of(const T& p, const T& a, const T& b, const T& n,
          const SplineSpan& s)
{
  return zip(p, a, b, n, [&](double pv, double av, double bv, double nv) {
    return spline(pv, av, bv, nv, s);
  });
}

}

const char*
to_str(Interp i)
{
  switch (i) {
    case Interp::Hold: return "hold";
    case Interp::Spline: return "spline";
    case Interp::Linear: break;
  }
  return "linear";
}

Interp
interp_from_str(const std::string& s)
{
  return s == "hold" ? Interp::Hold
         : s == "spline" ? Interp::Spline
                         : Interp::Linear;
}

double
spline(double p, double a, double b, double n, const SplineSpan& s)
{
  const double h = std::max(1e-9, s.h);
  const double d = (b - a) / h;  // the span's slope, a frame
  // A key's slope (Fritsch and Butland): the weighted harmonic mean of
  // the slopes either side -- never steeper than three times the
  // shallower, so the curve stays between its keys -- or level where
  // they turn (or one is level).
  auto slope = [](double d0, double d1, double h0, double h1) {
    if (d0 * d1 <= 0) {
      return 0.0;
    }
    return 3 * (h0 + h1) / ((2 * h1 + h0) / d0 + (h1 + 2 * h0) / d1);
  };
  const double m0 =
      s.before ? slope((a - p) / std::max(1e-9, s.h_before), d,
                       s.h_before, h)
               : 0.0;
  const double m1 =
      s.after ? slope(d, (n - b) / std::max(1e-9, s.h_after), h, s.h_after)
              : 0.0;
  // The cubic Hermite (a Bezier's handles a third of a span along the
  // slopes).
  const double t = std::clamp(s.t, 0.0, 1.0);
  const double t2 = t * t, t3 = t2 * t;
  return (2 * t3 - 3 * t2 + 1) * a + (t3 - 2 * t2 + t) * h * m0 +
         (-2 * t3 + 3 * t2) * b + (t3 - t2) * h * m1;
}

Speed
spline(const Speed& p, const Speed& a, const Speed& b, const Speed& n,
       const SplineSpan& s)
{
  return spline_of(p, a, b, n, s);
}

Sound
spline(const Sound& p, const Sound& a, const Sound& b, const Sound& n,
       const SplineSpan& s)
{
  return spline_of(p, a, b, n, s);
}

Adjustments
spline(const Adjustments& p, const Adjustments& a, const Adjustments& b,
       const Adjustments& n, const SplineSpan& s)
{
  return spline_of(p, a, b, n, s);
}

Crop
spline(const Crop& p, const Crop& a, const Crop& b, const Crop& n,
       const SplineSpan& s)
{
  return spline_of(p, a, b, n, s);
}

Rotation
spline(const Rotation& p, const Rotation& a, const Rotation& b,
       const Rotation& n, const SplineSpan& s)
{
  return spline_of(p, a, b, n, s);
}

Clip
spline(const Clip& p, const Clip& a, const Clip& b, const Clip& n,
       const SplineSpan& s)
{
  return spline_of(p, a, b, n, s);
}

Speed
lerp(const Speed& a, const Speed& b, double t)
{
  return {mix(a.rate, b.rate, t)};
}

Sound
lerp(const Sound& a, const Sound& b, double t)
{
  Sound o{mix(a.volume, b.volume, t), mix(a.pitch, b.pitch, t)};
  for (std::size_t i = 0; i < o.eq.size(); ++i) {
    o.eq[i] = mix(a.eq[i], b.eq[i], t);
  }
  o.reverb_mix = mix(a.reverb_mix, b.reverb_mix, t);
  o.reverb_decay = mix(a.reverb_decay, b.reverb_decay, t);
  o.reverb_damping = mix(a.reverb_damping, b.reverb_damping, t);
  o.pan = mix(a.pan, b.pan, t);
  o.width = mix(a.width, b.width, t);
  o.distance = mix(a.distance, b.distance, t);
  return o;
}

Json
to_json(const KeyedSpeed& k)
{
  return track_json(k, [](const Speed& v) { return Json{{"rate", v.rate}}; });
}

Json
to_json(const KeyedSound& k)
{
  return track_json(k, [](const Sound& v) {
    Json j{{"volume", v.volume}, {"pitch", v.pitch}};
    for (std::size_t i = 0; i < v.eq.size(); ++i) {
      if (v.eq[i] != 0) { j["eq_" + std::to_string(i)] = v.eq[i]; }
    }
    if (v.reverb_mix != 0) { j["reverb_mix"] = v.reverb_mix; }
    if (v.reverb_decay != kReverbDecay) {
      j["reverb_decay"] = v.reverb_decay;
    }
    if (v.reverb_damping != kReverbDamping) {
      j["reverb_damping"] = v.reverb_damping;
    }
    if (v.pan != 0) { j["pan"] = v.pan; }
    if (v.width != 1) { j["width"] = v.width; }
    if (v.distance != 1) { j["distance"] = v.distance; }
    return j;
  });
}

// Linear whatever a key says: a speed's integral and the player's
// volume ramps are a straight ramp's.
KeyedSpeed
keyed_speed_from_json(const Json& j)
{
  return track_from_json<Speed>(
      j,
      [](const Json& v) {
        return Speed{std::clamp(jget(v, "rate", 1.0), kMinSpeed, kMaxSpeed)};
      },
      false);
}

KeyedSound
keyed_sound_from_json(const Json& j)
{
  return track_from_json<Sound>(
      j,
      [](const Json& v) {
        Sound s{std::clamp(jget(v, "volume", 1.0), 0.0, kMaxVolume),
                std::clamp(jget(v, "pitch", 0.0), -kMaxPitch, kMaxPitch)};
        for (std::size_t i = 0; i < s.eq.size(); ++i) {
          const std::string key = "eq_" + std::to_string(i);
          s.eq[i] = std::clamp(jget(v, key.c_str(), 0.0), -kMaxEqGain,
                               kMaxEqGain);
        }
        s.reverb_mix = std::clamp(jget(v, "reverb_mix", 0.0), 0.0, 1.0);
        s.reverb_decay = std::clamp(jget(v, "reverb_decay", kReverbDecay),
                                    kMinReverbDecay, kMaxReverbDecay);
        s.reverb_damping = std::clamp(
            jget(v, "reverb_damping", kReverbDamping), 0.0, 1.0);
        s.pan = std::clamp(jget(v, "pan", 0.0), -1.0, 1.0);
        s.width = std::clamp(jget(v, "width", 1.0), 0.0, kMaxWidth);
        s.distance = std::clamp(jget(v, "distance", 1.0), 1.0,
                                kMaxDistance);
        return s;
      },
      false);
}

Adjustments
lerp(const Adjustments& a, const Adjustments& b, double t)
{
  Adjustments o;
  o.exposure = mix(a.exposure, b.exposure, t);
  o.contrast = mix(a.contrast, b.contrast, t);
  o.highlights = mix(a.highlights, b.highlights, t);
  o.shadows = mix(a.shadows, b.shadows, t);
  o.vibrance = mix(a.vibrance, b.vibrance, t);
  o.saturation = mix(a.saturation, b.saturation, t);
  o.temperature = mix(a.temperature, b.temperature, t);
  o.tint = mix(a.tint, b.tint, t);
  o.alpha = mix(a.alpha, b.alpha, t);
  auto eased = [t](double, double av, double bv, double) {
    return mix(av, bv, t);
  };
  o.mix = zip_mix(a.mix, a.mix, b.mix, b.mix, eased);
  o.grade = zip_grade(a.grade, a.grade, b.grade, b.grade, eased);
  return o;
}

Crop
lerp(const Crop& a, const Crop& b, double t)
{
  // The content is the clip's frame either way; a key that never
  // changed anything does not know it yet.
  Crop o = a.content.width > 0 ? a : b;
  o.canvas = {mix(a.canvas.width, b.canvas.width, t),
              mix(a.canvas.height, b.canvas.height, t)};
  o.scale_x = mix(a.scale_x, b.scale_x, t);
  o.scale_y = mix(a.scale_y, b.scale_y, t);
  o.offset_x = mix(a.offset_x, b.offset_x, t);
  o.offset_y = mix(a.offset_y, b.offset_y, t);
  o.rotate = mix(a.rotate, b.rotate, t);
  for (int i = 0; i < 4; ++i) {
    o.pad[i] = mix(a.pad[i], b.pad[i], t);
    o.clip[i] = mix(a.clip[i], b.clip[i], t);
  }
  return o;
}

Rotation
lerp(const Rotation& a, const Rotation& b, double t)
{
  return {mix(a.degrees, b.degrees, t)};
}

Clip
lerp(const Clip& a, const Clip& b, double t)
{
  Clip o;
  for (int i = 0; i < 4; ++i) {
    o.edges[i] = mix(a.edges[i], b.edges[i], t);
  }
  return o;
}

Json
to_json(const KeyedAdjustments& k)
{
  return track_json(k, [](const Adjustments& a) { return to_json(a); });
}

Json
to_json(const KeyedCrop& k)
{
  if (k.identity()) {
    return Json::object();
  }
  // Every key spelled out, identity or not: it still says where it is.
  // The placement keys hold where the frame lies; the turn and the
  // background are the crop's own.
  Json keys = Json::array();
  for (const auto& key : k.place.keys) {
    const Crop& c = key.value;
    Json v = {{"content_w", c.content.width},
              {"content_h", c.content.height},
              {"canvas_w", c.canvas.width},
              {"canvas_h", c.canvas.height},
              {"scale_x", c.scale_x},
              {"scale_y", c.scale_y},
              {"offset_x", c.offset_x},
              {"offset_y", c.offset_y}};
    key_json(v, key);
    keys.push_back(std::move(v));
  }
  Json turns = Json::array();
  for (const auto& key : k.turn.keys) {
    Json v = {{"rotate", key.value.degrees}};
    key_json(v, key);
    turns.push_back(std::move(v));
  }
  Json edges = Json::array();
  for (const auto& key : k.edge.keys) {
    const auto& e = key.value.edges;
    Json v = {{"clip_t", e[0]}, {"clip_r", e[1]}, {"clip_b", e[2]},
              {"clip_l", e[3]}};
    key_json(v, key);
    edges.push_back(std::move(v));
  }
  return {{"keys", std::move(keys)},
          {"rotate_keys", std::move(turns)},
          {"clip_keys", std::move(edges)},
          {"pad_r", k.pad[0]}, {"pad_g", k.pad[1]},
          {"pad_b", k.pad[2]}, {"pad_a", k.pad[3]},
          {"rate_num", k.rate.num},
          {"rate_den", k.rate.den}};
}

KeyedAdjustments
keyed_adjustments_from_json(const Json& j)
{
  return track_from_json<Adjustments>(
      j, [](const Json& v) { return adjustments_from_json(v); });
}

KeyedCrop
keyed_crop_from_json(const Json& j)
{
  KeyedCrop k;
  if (!j.is_object() || j.empty()) {
    return k;
  }
  k.place = track_from_json<Crop>(
      j, [](const Json& v) { return crop_from_json(v); });
  k.rate = k.place.rate;
  // The turn: its own track; else (a still, or a crop keyed whole) the
  // placement keys' own rotations.
  const Json turns = jget(j, "rotate_keys", Json());
  if (turns.is_array()) {
    Json t = {{"keys", turns}, {"rate_num", k.rate.num},
              {"rate_den", k.rate.den}};
    k.turn = track_from_json<Rotation>(t, [](const Json& v) {
      return Rotation{std::clamp(jget(v, "rotate", 0.0), -kMaxTurn,
                                 kMaxTurn)};
    });
  } else {
    for (const auto& key : k.place.keys) {
      k.turn.keys.push_back({key.frame, {key.value.rotate}, key.interp});
    }
  }
  k.turn.rate = k.rate;
  // The clip: its own track; else -- a still's flat crop -- the
  // placement keys' own clips.
  const Json clips = jget(j, "clip_keys", Json());
  if (clips.is_array() && clips.empty()) {
    // None: an empty track, as written.
  } else if (clips.is_array()) {
    Json t = {{"keys", clips}, {"rate_num", k.rate.num},
              {"rate_den", k.rate.den}};
    k.edge = track_from_json<Clip>(t, [](const Json& v) {
      Clip c;
      const char* names[] = {"clip_t", "clip_r", "clip_b", "clip_l"};
      for (int i = 0; i < 4; ++i) {
        c.edges[i] = std::clamp(jget(v, names[i], 0.0), 0.0, 1.0);
      }
      return c;
    });
  } else {
    for (const auto& key : k.place.keys) {
      k.edge.keys.push_back({key.frame, {key.value.clip}, key.interp});
    }
  }
  if (!k.edge.empty()) {
    k.edge.rate = k.rate;
  }
  for (auto& key : k.place.keys) {
    key.value.rotate = 0;
    key.value.clip = {0, 0, 0, 0};
  }
  // One background for the whole clip: the track's, else its first key's.
  const Crop first = k.place.empty() ? crop_from_json(j)
                                     : k.place.keys.front().value;
  const char* names[] = {"pad_r", "pad_g", "pad_b", "pad_a"};
  for (int i = 0; i < 4; ++i) {
    k.pad[i] = std::clamp(jget(j, names[i], first.pad[i]), 0.0, 1.0);
  }
  return k;
}

}
