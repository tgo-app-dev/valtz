#include "valtz/media/shots.h"

#include <cmath>
#include <format>

namespace valtz::media {

namespace {

Json
camera_json(const ShotCamera& c)
{
  return {{"words", c.words},   {"pan", c.pan},     {"tilt", c.tilt},
          {"zoom", c.zoom},     {"roll", c.roll},   {"shake", c.shake},
          {"local", c.local},   {"parallax", c.parallax},
          {"measured", c.measured}};
}

ShotCamera
camera_from(const Json& j)
{
  ShotCamera c;
  for (const auto& w : jget(j, "words", Json::array())) {
    if (w.is_string()) {
      c.words.push_back(w.get<std::string>());
    }
  }
  c.pan = jget(j, "pan", 0.0);
  c.tilt = jget(j, "tilt", 0.0);
  c.zoom = jget(j, "zoom", 0.0);
  c.roll = jget(j, "roll", 0.0);
  c.shake = jget(j, "shake", 0.0);
  c.local = jget(j, "local", 0.0);
  c.measured = jget(j, "measured", 0.0);
  c.parallax = jget(j, "parallax", -1.0);
  return c;
}

std::vector<std::string>
words_from(const Json& j)
{
  std::vector<std::string> out;
  for (const auto& w : jget(j, "words", Json::array())) {
    if (w.is_string()) {
      out.push_back(w.get<std::string>());
    }
  }
  return out;
}

std::string
joined(const std::vector<std::string>& w)
{
  std::string out;
  for (std::size_t k = 0; k < w.size(); ++k) {
    out += (k ? ", " : "") + w[k];
  }
  return out;
}

// m:ss.mmm
std::string
clock(double s)
{
  s = std::max(0.0, s);
  const auto ms = static_cast<long long>(std::llround(s * 1000));
  return std::format("{}:{:02}.{:03}", ms / 60000, (ms / 1000) % 60,
                     ms % 1000);
}

std::string
told(const Shot& s, std::size_t i)
{
  std::string line = std::format("{}. {}-{} ({:.2f} s)", i + 1,
                                 clock(s.start), clock(s.end),
                                 s.end - s.start);
  if (s.transition != "start") {
    line += std::format(", after a {}", s.transition);
  }
  if (!s.camera.words.empty()) {
    line += " -- " + joined(s.camera.words);
  }
  // Its phases: what the camera did in turn.
  if (!s.phases.empty()) {
    line += "\n   in turn:";
    for (std::size_t k = 0; k < s.phases.size(); ++k) {
      line += std::format("{} {} ({}-{})", k ? ";" : "",
                          joined(s.phases[k].words), clock(s.phases[k].start),
                          clock(s.phases[k].end));
    }
  }
  if (!s.people.empty()) {
    line += "\n   people:";
    for (std::size_t k = 0; k < s.people.size(); ++k) {
      line += std::format("{} person {} ({:.0f}%)", k ? "," : "",
                          s.people[k].id, s.people[k].share * 100);
    }
  }
  // The measures the words were told from: how far it panned and tilted
  // (frames), zoomed, rolled, shook; how much moved by itself.
  if (s.camera.measured > 0) {
    line += std::format(
        "\n   pan {:+.2f}, tilt {:+.2f}, zoom {:.2f}x, roll {:+.1f} deg, "
        "shake {:.4f}, motion {:.4f}, measured {:.0f}%",
        s.camera.pan, s.camera.tilt, std::exp(s.camera.zoom), s.camera.roll,
        s.camera.shake, s.camera.local, s.camera.measured * 100);
  }
  return line;
}

}

Json
to_json(const Shots& s)
{
  Json arr = Json::array();
  for (const auto& x : s.shots) {
    arr.push_back({{"start", x.start},
                   {"end", x.end},
                   {"first_frame", x.first_frame},
                   {"frames", x.frames},
                   {"transition", x.transition},
                   {"transition_frames", x.transition_frames},
                   {"strength", x.strength},
                   {"camera", camera_json(x.camera)}});
    Json& o = arr.back();
    if (!x.phases.empty()) {
      Json ph = Json::array();
      for (const auto& p : x.phases) {
        ph.push_back({{"start", p.start}, {"end", p.end},
                      {"words", p.words}});
      }
      o["phases"] = std::move(ph);
    }
    if (!x.people.empty()) {
      Json pp = Json::array();
      for (const auto& p : x.people) {
        Json views = Json::array();
        for (const auto& v : p.views) {
          views.push_back({{"at", v.at}, {"box", v.box}});
        }
        pp.push_back({{"id", p.id},
                      {"frames", p.frames},
                      {"share", p.share},
                      {"at", p.at},
                      {"box", p.box},
                      {"cover", p.cover},
                      {"views", std::move(views)}});
      }
      o["people"] = std::move(pp);
    }
  }
  Json out = {{"shots", std::move(arr)}, {"seconds", s.seconds},
              {"fps", s.fps}};
  if (s.people) {
    out["people"] = true;
  }
  if (s.area != std::array<double, 4>{0, 0, 1, 1}) {
    out["area"] = s.area;
  }
  return out;
}

bool
shot_from_beat(const Json& j, Shot& x)
{
  if (!j.is_object() || jget<std::string>(j, "kind", "") != "shot") {
    return false;
  }
  x.start = jget(j, "start", 0.0);
  x.end = jget(j, "end", 0.0);
  x.first_frame = jget<std::int64_t>(j, "first_frame", 0);
  x.frames = jget<std::int64_t>(j, "frames", 0);
  x.transition = jget<std::string>(j, "transition", "start");
  x.transition_frames = jget(j, "transition_frames", 0);
  x.strength = jget(j, "strength", 0.0);
  x.camera = camera_from(jget(j, "camera", Json::object()));
  x.phases.clear();
  for (const auto& p : jget(j, "phases", Json::array())) {
    if (p.is_object()) {
      x.phases.push_back({jget(p, "start", 0.0), jget(p, "end", 0.0),
                          words_from(p)});
    }
  }
  if (x.phases.size() < 2) {
    x.phases.clear();
  }
  x.people.clear();
  for (const auto& p : jget(j, "people", Json::array())) {
    if (!p.is_object()) {
      continue;
    }
    ShotPerson q;
    q.id = jget<std::int64_t>(p, "id", -1);
    q.frames = jget<std::int64_t>(p, "frames", 0);
    q.share = jget(p, "share", 0.0);
    q.at = jget(p, "at", 0.0);
    const Json b = jget(p, "box", Json::array());
    for (std::size_t k = 0; k < 4 && k < b.size(); ++k) {
      q.box[k] = b[k].is_number() ? b[k].get<double>() : 0.0;
    }
    q.cover = jget(p, "cover", 0.0);
    for (const auto& v : jget(p, "views", Json::array())) {
      ShotPerson::View w;
      w.at = jget(v, "at", 0.0);
      const Json vb = jget(v, "box", Json::array());
      for (std::size_t k = 0; k < 4 && k < vb.size(); ++k) {
        w.box[k] = vb[k].is_number() ? vb[k].get<double>() : 0.0;
      }
      q.views.push_back(w);
    }
    if (q.id >= 0) {
      x.people.push_back(q);
    }
  }
  return x.end > x.start;
}

Shots
shots_from_json(const Json& j)
{
  Shots s;
  s.seconds = jget(j, "seconds", 0.0);
  s.fps = jget(j, "fps", 0.0);
  s.people = jget(j, "people", false);
  if (const Json a = jget(j, "area", Json()); a.is_array() && a.size() == 4) {
    for (std::size_t k = 0; k < 4; ++k) {
      s.area[k] = a[k].is_number() ? a[k].get<double>() : s.area[k];
    }
  }
  for (auto x : jget(j, "shots", Json::array())) {
    if (!x.is_object()) {
      continue;
    }
    x["kind"] = "shot";
    Shot one;
    if (shot_from_beat(x, one)) {
      s.shots.push_back(std::move(one));
    }
  }
  return s;
}

std::string
shots_text(std::string_view name, const Shots& s)
{
  std::string out = std::format(
      "# {} shots\n\n{} shot{} over {:.2f} s.\n\n", name, s.shots.size(),
      s.shots.size() == 1 ? "" : "s", s.seconds);
  for (std::size_t i = 0; i < s.shots.size(); ++i) {
    out += told(s.shots[i], i) + "\n";
  }
  return out;
}

std::vector<Bookmark>
bookmarks_from_shots(const Json& j)
{
  std::vector<Bookmark> out;
  const Shots s = shots_from_json(j);
  for (std::size_t i = 0; i < s.shots.size(); ++i) {
    const Shot& x = s.shots[i];
    std::string words = std::format("Shot {}", i + 1);
    if (!x.camera.words.empty()) {
      words += ": " + joined(x.camera.words);
    }
    out.push_back({Bookmark::Kind::Scene, x.start, x.end, std::move(words)});
  }
  return out;
}

}
