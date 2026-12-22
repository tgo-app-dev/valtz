#include "valtz/assist/video-plan.h"

#include "valtz/assist/assistant.h"
#include "valtz/base/text.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

namespace valtz::assist {

namespace {

using I64 = std::int64_t;

bool
has_word(const std::string& label, std::string_view w)
{
  std::string l = label;
  std::string k(w);
  std::ranges::transform(l, l.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return l.find(k) != std::string::npos;
}

// The scene's words that cover most of [s, e) seconds.
std::string
told_for(const Json& summary, double s, double e)
{
  std::string best;
  double most = 0;
  for (const auto& sc : jget(summary, "scenes", Json::array())) {
    const double a = std::max(s, jget(sc, "start", 0.0));
    const double b = std::min(e, jget(sc, "end", 0.0));
    if (b - a > most) {
      most = b - a;
      best = jget<std::string>(sc, "text", "");
    }
  }
  return best;
}

struct Heard {
  std::string track;
  std::string label;
  double      start;
  double      end;
};

std::string
joined(const std::vector<std::string>& words)
{
  std::string out;
  for (const auto& w : words) {
    out += (out.empty() ? "" : ", ") + w;
  }
  return out;
}

Status
apply(Json& doc, const Json& op, const PlanModels& models,
      std::string* made = nullptr)
{
  VALTZ_ASSIGN(PlanEdit e, edit_plan(std::move(doc), op, models));
  doc = std::move(e.doc);
  if (made) {
    *made = e.made;
  }
  return ok_status();
}

std::string
lower(std::string s)
{
  std::ranges::transform(s, s.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return s;
}

std::string
trimmed(std::string s)
{
  const auto a = s.find_first_not_of(" \t\r\n*_");
  if (a == std::string::npos) {
    return "";
  }
  const auto b = s.find_last_not_of(" \t\r\n*_");
  return s.substr(a, b - a + 1);
}

// "<Person 2>" -> the tag of the second subject's track.
std::string
tagged(std::string text, const std::vector<std::string>& tags)
{
  for (std::size_t k = 0; k < tags.size(); ++k) {
    const std::string ph = std::format("<Person {}>", k + 1);
    for (auto at = text.find(ph); at != std::string::npos;
         at = text.find(ph, at)) {
      text.replace(at, ph.size(), tags[k]);
      at += tags[k].size();
    }
  }
  return text;
}

}

namespace {

std::pair<std::string, std::string>
lighting_apart(const std::string& text)
{
  std::string rest, light;
  std::size_t at = 0;
  while (at <= text.size()) {
    const auto nl = text.find('\n', at);
    const std::string line =
        text.substr(at, nl == std::string::npos ? std::string::npos
                                                : nl - at);
    const std::string t = trimmed(line);
    if (lower(t).starts_with("lighting:")) {
      light = trimmed(t.substr(9));
    } else if (!t.empty()) {
      rest += (rest.empty() ? "" : " ") + t;
    }
    if (nl == std::string::npos) {
      break;
    }
    at = nl + 1;
  }
  // Written on the same line: "... Lighting: soft daylight."
  if (light.empty()) {
    const std::string l = lower(rest);
    if (const auto k = l.rfind("lighting:"); k != std::string::npos) {
      light = trimmed(rest.substr(k + 9));
      rest = trimmed(rest.substr(0, k));
    }
  }
  while (!light.empty() && light.back() == '.') {
    light.pop_back();
  }
  return {rest, light};
}

// "12.5", "0:12.5", "1:02:03" -> seconds; the characters read in `n`.
std::optional<double>
seconds_at(std::string_view s, std::size_t* n)
{
  std::size_t i = 0;
  double total = 0;
  bool any = false;
  for (;;) {
    std::size_t j = i;
    while (j < s.size() && (std::isdigit(static_cast<unsigned char>(s[j])) ||
                            s[j] == '.')) {
      ++j;
    }
    if (j == i) {
      break;
    }
    total = total * 60 + std::atof(std::string(s.substr(i, j - i)).c_str());
    any = true;
    i = j;
    if (i < s.size() && s[i] == ':' && i + 1 < s.size() &&
        std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
      ++i;
      continue;
    }
    break;
  }
  if (!any) {
    return std::nullopt;
  }
  *n = i;
  return total;
}

// A moment's line read: its span, its words.
std::optional<ShotMoment>
moment_line(std::string_view l)
{
  std::size_t i = 0;
  const auto skip = [&](std::string_view chars) {
    while (i < l.size() && chars.find(l[i]) != std::string_view::npos) {
      ++i;
    }
  };
  const auto unit = [&] {
    skip(" ");
    for (std::string_view u : {"seconds", "second", "secs", "sec", "s"}) {
      if (l.substr(i).starts_with(u) &&
          (i + u.size() >= l.size() ||
           !std::isalpha(static_cast<unsigned char>(l[i + u.size()])))) {
        i += u.size();
        return;
      }
    }
  };
  skip(" \t-*•[(");
  // A list's number: "1. ", "2) ".
  if (std::size_t k = i;
      k < l.size() && std::isdigit(static_cast<unsigned char>(l[k]))) {
    while (k < l.size() && std::isdigit(static_cast<unsigned char>(l[k]))) {
      ++k;
    }
    if (k + 1 < l.size() && (l[k] == '.' || l[k] == ')') && l[k + 1] == ' ') {
      i = k + 1;
      skip(" [(");
    }
  }
  std::size_t n = 0;
  const auto a = seconds_at(l.substr(i), &n);
  if (!a) {
    return std::nullopt;
  }
  i += n;
  unit();
  skip(" ");
  if (l.substr(i).starts_with("\xe2\x80\x93") ||
      l.substr(i).starts_with("\xe2\x80\x94")) {
    i += 3;
  } else if (i < l.size() && (l[i] == '-' || l[i] == '~')) {
    ++i;
  } else if (l.substr(i).starts_with("to ")) {
    i += 3;
  } else {
    return std::nullopt;
  }
  skip(" ");
  const auto b = seconds_at(l.substr(i), &n);
  if (!b) {
    return std::nullopt;
  }
  i += n;
  unit();
  skip(" ])");
  if (l.substr(i).starts_with("\xe2\x80\x93") ||
      l.substr(i).starts_with("\xe2\x80\x94")) {
    i += 3;
  }
  skip(" :-,");
  ShotMoment m{*a, std::max(*a, *b), trimmed(std::string(l.substr(i)))};
  if (m.text.empty()) {
    return std::nullopt;
  }
  return m;
}

}

ShotTold
shot_told(const std::string& text)
{
  ShotTold out;
  std::string rest;
  bool in_moments = false;
  std::size_t at = 0;
  while (at <= text.size()) {
    const auto nl = text.find('\n', at);
    const std::string line = text.substr(
        at, nl == std::string::npos ? std::string::npos : nl - at);
    const std::string t = trimmed(line);
    const std::string lt = lower(t);
    if (lt.starts_with("moments:") || lt.starts_with("moments")) {
      in_moments = lt.starts_with("moments:") || lt == "moments";
      if (in_moments) {
        // "Moments: 0.0-3.5: ..." on the same line.
        const std::string after = trimmed(t.substr(std::min<std::size_t>(
            t.size(), t.find(':') == std::string::npos ? t.size()
                                                       : t.find(':') + 1)));
        if (auto m = moment_line(after)) {
          out.moments.push_back(std::move(*m));
        }
      } else {
        rest += line + "\n";
      }
    } else if (lt.starts_with("setting:")) {
      out.setting = trimmed(t.substr(8));
      while (!out.setting.empty() && out.setting.back() == '.') {
        out.setting.pop_back();
      }
    } else if (in_moments && !lt.starts_with("lighting:")) {
      if (auto m = moment_line(t)) {
        out.moments.push_back(std::move(*m));
      } else if (!t.empty() && !out.moments.empty()) {
        out.moments.back().text += " " + t;
      }
    } else {
      rest += line + "\n";
    }
    if (nl == std::string::npos) {
      break;
    }
    at = nl + 1;
  }
  auto [prose, light] = lighting_apart(rest);
  out.prose = std::move(prose);
  out.light = std::move(light);
  return out;
}

std::pair<std::string, std::string>
split_lighting(const std::string& text)
{
  ShotTold t = shot_told(text);
  return {std::move(t.prose), std::move(t.light)};
}

std::vector<ShotMoment>
moments_on(std::vector<ShotMoment> moments, double s, double e, double least)
{
  if (moments.size() < 2 || !(e > s)) {
    return {};
  }
  std::ranges::stable_sort(moments, {}, &ShotMoment::start);
  // Told from the shot's start: every time within its length, the shot
  // starting past it.
  const double len = e - s;
  const bool from_shot =
      s > len + 0.5 &&
      std::ranges::all_of(moments, [&](const ShotMoment& m) {
        return m.end <= len + 0.5;
      });
  if (from_shot) {
    for (auto& m : moments) {
      m.start += s;
      m.end += s;
    }
  }
  // Each from its own start to the next's.
  std::vector<ShotMoment> all;
  for (auto& m : moments) {
    all.push_back({all.empty() ? s : std::clamp(m.start, s, e), e,
                   std::move(m.text)});
  }
  for (std::size_t k = 0; k + 1 < all.size(); ++k) {
    all[k].end = all[k + 1].start;
  }
  // One too short joined to the one before (the first to the next).
  std::vector<ShotMoment> out;
  for (auto& m : all) {
    if (!out.empty() && out.back().end - out.back().start < least) {
      out.back().text += " " + m.text;
      out.back().end = m.end;
      continue;
    }
    if (!out.empty() && m.end - m.start < least) {
      out.back().text += " " + m.text;
      out.back().end = m.end;
      continue;
    }
    out.push_back(std::move(m));
  }
  if (out.size() < 2) {
    return {};
  }
  return out;
}

std::string
sound_track_of(const std::string& label, double seconds, double long_seconds)
{
  static constexpr std::array<std::string_view, 7> kSpeech = {
    "speech", "conversation", "narration", "speaking", "talk", "whisper",
    "babbl"};
  static constexpr std::array<std::string_view, 12> kMusic = {
    "music", "singing", "song", "guitar", "piano", "drum", "orchestra",
    "instrument", "violin", "synthesizer", "choir", "bass"};
  static constexpr std::array<std::string_view, 16> kPlace = {
    "wind", "rain", "traffic", "crowd", "ocean", "waves", "bird", "insect",
    "water", "stream", "inside", "outside", "room", "city", "thunder",
    "noise"};
  for (auto w : kSpeech) {
    if (has_word(label, w)) {
      return "";
    }
  }
  for (auto w : kMusic) {
    if (has_word(label, w)) {
      return "music";
    }
  }
  for (auto w : kPlace) {
    if (has_word(label, w)) {
      return "ambience";
    }
  }
  return seconds >= long_seconds ? "ambience" : "foley";
}

Result<Json>
plan_from_video(const VideoReading& in, const PlanModels& models)
{
  const double rate = in.fps.num > 0 && in.fps.den > 0
                          ? static_cast<double>(in.fps.num) / in.fps.den
                          : 24.0;
  const auto frame = [&](double t) {
    return static_cast<I64>(std::llround(std::max(0.0, t) * rate));
  };
  Json doc = new_plan(in.fps.num > 0 ? in.fps : Rational{24, 1},
                      std::max(16, in.width), std::max(16, in.height));
  doc["name"] = in.name;
  const double length = std::max(
      in.seconds, in.shots.shots.empty() ? 0.0 : in.shots.shots.back().end);
  const I64 total = std::max<I64>(1, frame(length));
  // The few words the plan adds of its own, in its language: those in a
  // shot its words left out ("<a> and <b>"), the words on screen.
  const bool zh = in.language == "zh";
  const auto there = [zh](std::string who) {
    if (zh) {
      for (std::size_t a; (a = who.find(" and ")) != std::string::npos;) {
        who.replace(a, 5, "和");
      }
      return who + "也在画面中。";
    }
    return std::format(" {} {} there.", who,
                       who.find(" and ") == std::string::npos ? "is"
                                                              : "are");
  };
  const auto on_screen = [zh](const std::string& on) {
    return zh ? std::format("画面文字：{}。", on)
              : std::format("Words on screen: {}.", on);
  };

  // The shots as frames: each from its start to the next's, the last to
  // the clip's end; none shorter than a frame.
  struct Span {
    I64 s, e;
    const media::Shot* shot;
  };
  std::vector<Span> spans;
  for (std::size_t i = 0; i < in.shots.shots.size(); ++i) {
    const auto& sh = in.shots.shots[i];
    const I64 s = spans.empty() ? 0 : spans.back().e;
    I64 e = i + 1 < in.shots.shots.size()
                ? frame(in.shots.shots[i + 1].start)
                : total;
    if (e <= s) {
      continue;
    }
    spans.push_back({s, e, &sh});
  }
  if (spans.empty()) {
    spans.push_back({0, total, nullptr});
  }

  // SUBJECTS: each person seen, their picture in the plan's row, their
  // track's blocks over the shots they are in (a segment reads a
  // subject's picture only where it is there).
  std::vector<std::string> tags;           // by subject
  std::map<std::int64_t, std::size_t> of;  // person -> subject
  {
    Json refs = Json::array();
    for (const auto& sj : in.subjects) {
      if (!sj.picture.empty()) {
        refs.push_back({{"asset", sj.picture}, {"kind", "image"}});
        for (const auto& m : sj.more) {
          refs.push_back({{"asset", m}, {"kind", "image"}});
        }
      }
    }
    for (const auto& env : in.environments) {
      if (!env.picture.empty()) {
        refs.push_back({{"asset", env.picture}, {"kind", "image"}});
      }
    }
    if (!refs.empty()) {
      VALTZ_TRY(apply(doc, {{"op", "set"}, {"fields", {{"refs", refs}}}},
                      models));
    }
  }
  int picture = 0;
  // Each subject's spans, set once the actions have made the plan as long
  // as it will be (a subject block that reaches the plan's end grows with
  // it: laid before, every one would run on to the end).
  std::vector<std::tuple<std::string, std::string,
                         std::vector<std::pair<I64, I64>>>> spans_of;
  for (std::size_t k = 0; k < in.subjects.size(); ++k) {
    const auto& sj = in.subjects[k];
    std::string text;
    if (!sj.picture.empty()) {
      text = std::format("<valtz_ref_img_{}> ", picture++);
      // Its other views beside it: a profile, the full body.
      for (std::size_t m = 0; m < sj.more.size(); ++m) {
        text += std::format("<valtz_ref_img_{}> ", picture++);
      }
    }
    text += sj.look.empty() ? sj.name : sj.look;
    std::string id;
    VALTZ_TRY(apply(doc, {{"op", "add_track"}, {"group", "subjects"},
                          {"kind", "subject"},
                          {"name", sj.name.empty()
                                       ? (zh ? "人物 " : "Person ") +
                                             std::to_string(k + 1)
                                       : sj.name},
                          {"text", text}}, models, &id));
    tags.push_back("<valtz_subject_" + id + ">");
    of[sj.person] = k;
    // Its blocks: the shots it is in, those in a row one.
    std::vector<std::pair<I64, I64>> in_shots;
    for (const Span& sp : spans) {
      if (!sp.shot) {
        continue;
      }
      bool there = std::ranges::any_of(
          sp.shot->people,
          [&](const media::ShotPerson& p) { return p.id == sj.person; });
      // Or the shot's words name them: the model that watched it saw them
      // where the re-identifier did not -- a close-up's half face at the
      // edge, the same people from a medium shot to a close-up.
      const auto shot_at =
          static_cast<std::size_t>(sp.shot - in.shots.shots.data());
      if (!there && shot_at < in.actions.size()) {
        there = in.actions[shot_at].find(std::format("<Person {}>", k + 1)) !=
                std::string::npos;
      }
      if (!there) {
        continue;
      }
      if (!in_shots.empty() && in_shots.back().second == sp.s) {
        in_shots.back().second = sp.e;
      } else {
        in_shots.emplace_back(sp.s, sp.e);
      }
    }
    spans_of.emplace_back(id, text, std::move(in_shots));
  }
  // ENVIRONMENTS: each place the clip is set in, its frame in the row,
  // its track's blocks over the shots seen there.
  for (std::size_t k = 0; k < in.environments.size(); ++k) {
    const auto& env = in.environments[k];
    std::vector<std::pair<I64, I64>> in_shots;
    for (const Span& sp : spans) {
      if (!sp.shot) {
        continue;
      }
      const int idx = static_cast<int>(sp.shot - in.shots.shots.data());
      if (std::ranges::find(env.shots, idx) == env.shots.end()) {
        continue;
      }
      if (!in_shots.empty() && in_shots.back().second == sp.s) {
        in_shots.back().second = sp.e;
      } else {
        in_shots.emplace_back(sp.s, sp.e);
      }
    }
    if (in_shots.empty()) {
      continue;
    }
    std::string text;
    if (!env.picture.empty()) {
      text = std::format("<valtz_ref_img_{}> ", picture++);
    }
    text += env.look.empty() ? env.name : env.look;
    std::string id;
    VALTZ_TRY(apply(doc, {{"op", "add_track"}, {"group", "subjects"},
                          {"kind", "environment"},
                          {"name", env.name.empty()
                                       ? (zh ? "场景 " : "Place ") +
                                             std::to_string(k + 1)
                                       : env.name},
                          {"text", text}}, models, &id));
    spans_of.emplace_back(id, text, std::move(in_shots));
  }

  for (std::size_t i = 0; i < spans.size(); ++i) {
    const Span& sp = spans[i];
    const double s = static_cast<double>(sp.s) / rate;
    const double e = static_cast<double>(sp.e) / rate;
    auto [told, light] = split_lighting(told_for(in.summary, s, e));
    // Its people: the helper's words naming them, else theirs before the
    // summary's.
    const std::size_t at = sp.shot
                               ? static_cast<std::size_t>(
                                     sp.shot - in.shots.shots.data())
                               : i;
    // Its lighting in the plan's language where the helper wrote it so.
    if (at < in.lighting.size() && !in.lighting[at].empty()) {
      light = in.lighting[at];
    }
    // A GLIMPSE of someone -- a sliver at the frame's edge beside who
    // the shot is of -- is nothing its action need say.
    double most = 0;
    if (sp.shot) {
      for (const auto& p : sp.shot->people) {
        most = std::max(most, p.cover);
      }
    }
    const auto glimpsed = [&](const media::ShotPerson& p) {
      return p.cover > 0 && p.cover < 0.1 && p.cover <= most / 5;
    };
    std::string action;
    if (at < in.actions.size() && !in.actions[at].empty()) {
      action = tagged(split_lighting(in.actions[at]).first, tags);
      // Each subject in the shot named in it: those the words left out
      // said to be there (a model rewriting a crowd's shot names none).
      std::string missed;
      if (sp.shot) {
        for (const auto& p : sp.shot->people) {
          auto it = of.find(p.id);
          if (it != of.end() && !glimpsed(p) &&
              action.find(tags[it->second]) == std::string::npos &&
              missed.find(tags[it->second]) == std::string::npos) {
            missed += (missed.empty() ? "" : " and ") + tags[it->second];
          }
        }
      }
      if (!missed.empty()) {
        action += there(missed);
      }
    } else {
      std::string who;
      if (sp.shot) {
        for (const auto& p : sp.shot->people) {
          if (auto it = of.find(p.id); it != of.end()) {
            who += (who.empty() ? "" : " and ") + tags[it->second];
          }
        }
      }
      action = who.empty() ? told : who + ": " + told;
    }
    if (at < in.screen_text.size() && !in.screen_text[at].empty()) {
      std::string on;
      for (const auto& w : in.screen_text[at]) {
        on += (on.empty() ? "" : ", ") + std::format("\"{}\"", w);
      }
      action += (action.empty() ? "" : " ") + on_screen(on);
    }
    // Its MOMENTS, where the shot was told in them: an action each, where
    // it begins and ends -- the first a new shot, the rest within it.
    // Their words the helper's naming the people (a line a moment, as
    // many), else the summary's, those it left out said there in the
    // last; the words on screen in the first.
    auto moments =
        moments_on(shot_told(told_for(in.summary, s, e)).moments, s, e);
    // Not in English: the helper's words whole, one action, where its
    // moments do not match -- not the summary's English moments.
    if (zh && !moments.empty() && at < in.actions.size() &&
        !in.actions[at].empty()) {
      std::size_t n = 0;
      for (std::size_t a = 0; a <= in.actions[at].size();) {
        const auto nl = in.actions[at].find('\n', a);
        n += !trimmed(in.actions[at].substr(
                 a, nl == std::string::npos ? std::string::npos : nl - a))
                  .empty();
        if (nl == std::string::npos) {
          break;
        }
        a = nl + 1;
      }
      if (n != moments.size()) {
        moments.clear();
      }
    }
    if (!moments.empty()) {
      std::vector<std::string> lines;
      if (at < in.actions.size()) {
        std::size_t a = 0;
        const std::string& w = in.actions[at];
        while (a <= w.size()) {
          const auto nl = w.find('\n', a);
          std::string l = trimmed(w.substr(
              a, nl == std::string::npos ? std::string::npos : nl - a));
          if (!l.empty()) {
            lines.push_back(tagged(std::move(l), tags));
          }
          if (nl == std::string::npos) {
            break;
          }
          a = nl + 1;
        }
      }
      const bool named = lines.size() == moments.size();
      std::string missed, on;
      if (sp.shot) {
        for (const auto& p : sp.shot->people) {
          auto it = of.find(p.id);
          if (it == of.end() || glimpsed(p)) {
            continue;
          }
          const std::string& tag = tags[it->second];
          const bool said = named && std::ranges::any_of(
              lines, [&](const std::string& l) {
                return l.find(tag) != std::string::npos;
              });
          if (!said && missed.find(tag) == std::string::npos) {
            missed += (missed.empty() ? "" : " and ") + tag;
          }
        }
      }
      if (at < in.screen_text.size() && !in.screen_text[at].empty()) {
        for (const auto& w : in.screen_text[at]) {
          on += (on.empty() ? "" : ", ") + std::format("\"{}\"", w);
        }
      }
      for (std::size_t k = 0; k < moments.size(); ++k) {
        std::string text = named ? lines[k] : moments[k].text;
        if (k == 0 && !on.empty()) {
          text += " " + on_screen(on);
        }
        if (k + 1 == moments.size() && !missed.empty()) {
          text += there(missed);
        }
        const I64 a = k == 0 ? sp.s
                             : std::clamp(frame(moments[k].start), sp.s, sp.e);
        const I64 b = k + 1 == moments.size()
                          ? sp.e
                          : std::clamp(frame(moments[k + 1].start), sp.s,
                                       sp.e);
        if (b <= a) {
          continue;
        }
        VALTZ_TRY(apply(doc, {{"op", "add_block"}, {"track", "actions"},
                              {"start", a}, {"end", b}, {"text", text},
                              {"shot", k == 0 ? "new" : "append"}},
                        models));
      }
    } else {
      VALTZ_TRY(apply(doc, {{"op", "add_block"}, {"track", "actions"},
                            {"start", sp.s}, {"end", sp.e},
                            {"text", action}, {"shot", "new"}}, models));
    }
    if (!light.empty()) {
      VALTZ_TRY(apply(doc, {{"op", "add_block"}, {"track", "lighting"},
                            {"start", sp.s}, {"end", sp.e},
                            {"text", light}}, models));
    }
    if (!sp.shot) {
      continue;
    }
    // The camera: a block a phase where it did one thing then another,
    // else the shot's words.
    if (sp.shot->phases.size() >= 2) {
      for (std::size_t k = 0; k < sp.shot->phases.size(); ++k) {
        const auto& ph = sp.shot->phases[k];
        const I64 a = k == 0 ? sp.s : std::clamp(frame(ph.start), sp.s, sp.e);
        const I64 b = k + 1 == sp.shot->phases.size()
                          ? sp.e
                          : std::clamp(frame(sp.shot->phases[k + 1].start),
                                       sp.s, sp.e);
        if (b <= a || ph.words.empty()) {
          continue;
        }
        VALTZ_TRY(apply(doc, {{"op", "add_block"}, {"track", "camera"},
                              {"start", a}, {"end", b},
                              {"text", camera_told(ph.words, in.language)}},
                        models));
      }
    } else if (!sp.shot->camera.words.empty()) {
      VALTZ_TRY(apply(doc, {{"op", "add_block"}, {"track", "camera"},
                            {"start", sp.s}, {"end", sp.e},
                            {"text", camera_told(sp.shot->camera.words,
                                                 in.language)}},
                      models));
    }
  }

  for (const auto& [id, text, in_shots] : spans_of) {
    if (in_shots.empty()) {
      continue;  // the whole plan, as added
    }
    Json* track = nullptr;
    for (auto& t : doc["subjects"]) {
      if (jget<std::string>(t, "id", "") == id) {
        track = &t;
      }
    }
    const std::string first =
        track && !(*track)["blocks"].empty()
            ? jget<std::string>((*track)["blocks"][0], "id", "")
            : "";
    for (std::size_t r = 0; r < in_shots.size(); ++r) {
      if (r == 0 && !first.empty()) {
        // The block it was made with: to its first span -- its end first
        // (a start past its end is refused).
        VALTZ_TRY(apply(doc, {{"op", "set_block"}, {"block", first},
                              {"end", in_shots[0].second}}, models));
        VALTZ_TRY(apply(doc, {{"op", "set_block"}, {"block", first},
                              {"start", in_shots[0].first}}, models));
        continue;
      }
      VALTZ_TRY(apply(doc, {{"op", "add_block"}, {"track", id},
                            {"start", in_shots[r].first},
                            {"end", in_shots[r].second},
                            {"text", text}}, models));
    }
  }

  // What its subtitles say, where they show.
  for (const auto& st : in.subtitles) {
    const I64 s = frame(st.start);
    const I64 e = std::min(total, frame(st.end));
    if (e <= s || st.text.empty()) {
      continue;
    }
    VALTZ_TRY(apply(doc, {{"op", "add_block"}, {"track", "subtitles"},
                          {"start", s}, {"end", e}, {"text", st.text}},
                    models));
  }
  // What is said: a line a block.
  for (const auto& l : jget(in.transcript, "lines", Json::array())) {
    const I64 s = frame(jget(l, "start", 0.0));
    const I64 e = std::min(total, frame(jget(l, "end", 0.0)));
    const auto words = jget<std::string>(l, "text", "");
    if (e <= s || words.empty()) {
      continue;
    }
    VALTZ_TRY(apply(doc, {{"op", "add_block"}, {"track", "dialogue"},
                          {"start", s}, {"end", e}, {"text", words}},
                    models));
  }
  // What is heard: each event on its track, the same sound heard again
  // within half a second one block.
  std::vector<Heard> heard;
  for (const auto& ev : jget(in.transcript, "events", Json::array())) {
    const auto label = jget<std::string>(ev, "label", "");
    const double s = jget(ev, "start", 0.0);
    const double e = jget(ev, "end", 0.0);
    if (label.empty() || e <= s) {
      continue;
    }
    const std::string track = sound_track_of(label, e - s);
    if (track.empty()) {
      continue;
    }
    if (!heard.empty() && heard.back().label == label &&
        s - heard.back().end <= 0.5) {
      heard.back().end = std::max(heard.back().end, e);
      continue;
    }
    heard.push_back({track, label, s, e});
  }
  for (const auto& h : heard) {
    const I64 s = frame(h.start);
    const I64 e = std::min(total, frame(h.end));
    if (e <= s) {
      continue;
    }
    std::string words = lower(h.label);
    if (h.track == "music" && in.bpm > 0) {
      words += std::format(", about {:.0f} bpm", in.bpm);
    }
    VALTZ_TRY(apply(doc, {{"op", "add_block"}, {"track", h.track},
                          {"start", s}, {"end", e}, {"text", words}},
                    models));
  }

  // SEGMENTS: whole shots, as many as fit in the most a segment makes; a
  // shot longer than that in equal parts of its own.
  const I64 most = std::max<I64>(
      1, static_cast<I64>(std::llround(in.segment_seconds * rate)));
  std::vector<I64> lengths;
  I64 run = 0;
  for (const Span& sp : spans) {
    const I64 len = sp.e - sp.s;
    if (len > most) {
      if (run > 0) {
        lengths.push_back(run);
        run = 0;
      }
      const I64 parts = (len + most - 1) / most;
      for (I64 k = 0; k < parts; ++k) {
        lengths.push_back(len * (k + 1) / parts - len * k / parts);
      }
      continue;
    }
    if (run + len > most) {
      lengths.push_back(run);
      run = 0;
    }
    run += len;
  }
  if (run > 0) {
    lengths.push_back(run);
  }
  for (const I64 len : lengths) {
    VALTZ_TRY(apply(doc, {{"op", "add_segment"}, {"frames", len}}, models));
  }

  doc["story"] = jget<std::string>(in.summary, "overall", "");
  doc["source"] = {{"seconds", length},
                   {"shots", static_cast<I64>(spans.size())}};
  if (in.bpm > 0) {
    doc["source"]["bpm"] = in.bpm;
  }
  if (!in.subjects.empty()) {
    Json people = Json::array();
    for (const auto& sj : in.subjects) {
      people.push_back({{"person", sj.person}, {"name", sj.name},
                        {"picture", sj.picture}});
    }
    doc["source"]["people"] = std::move(people);
  }
  return normalize_plan(std::move(doc));
}

std::string
same_people_request(std::size_t pictures)
{
  return std::format(
      "These {} pictures are each of one person -- the one OUTLINED IN RED; "
      "others in a picture do not count -- cut from different moments of "
      "one video, numbered in order from 1. Some may show the same person "
      "seen again -- closer or farther, from another side, in another shot. "
      "Which pictures show the same person? Judge by face, hair, clothes, "
      "hat and build; pictures of two different people who merely dress "
      "alike are not the same. Do not describe the pictures or explain: "
      "your whole reply is one JSON object, {{\"same\": [[1, 4], "
      "[2, 6, 7]]}} -- groups of two or more picture numbers, each picture "
      "in one group at most; {{\"same\": []}} where none are.",
      pictures);
}

std::map<std::int64_t, std::int64_t>
same_people_reply(std::string_view reply, const std::vector<std::int64_t>& ids,
                  const media::Shots& shots)
{
  std::map<std::int64_t, std::int64_t> out;
  auto j = extract_json_object(reply);
  if (!j.ok()) {
    return out;
  }
  // Two seen at once are two people: in one shot, their times (from
  // their views, else about their best one's) overlapping. (One shot
  // alone is no proof: a track broken in it gives one person two ids.)
  const auto span_of = [](const media::ShotPerson& p) {
    double a = p.at - 0.25, b = p.at + 0.25;
    for (const auto& v : p.views) {
      a = std::min(a, v.at - 0.25);
      b = std::max(b, v.at + 0.25);
    }
    return std::pair{a, b};
  };
  // A GLIMPSE beside the other is no proof either: a fifth of what the
  // other fills or less, under a tenth of the picture -- an arm or a
  // knee at the frame's edge, re-identified as anyone (a girl lying in a
  // close-up beside 31% of a shot's frames of a sliver at its edge).
  const auto glimpse = [](const media::ShotPerson& p,
                          const media::ShotPerson& o) {
    return p.cover > 0 && p.cover < 0.1 && p.cover <= o.cover / 5;
  };
  const auto together = [&](std::int64_t a, std::int64_t b) {
    for (const auto& sh : shots.shots) {
      const media::ShotPerson* pa = nullptr;
      const media::ShotPerson* pb = nullptr;
      for (const auto& p : sh.people) {
        pa = p.id == a ? &p : pa;
        pb = p.id == b ? &p : pb;
      }
      if (pa && pb && !glimpse(*pa, *pb) && !glimpse(*pb, *pa)) {
        const auto [a0, a1] = span_of(*pa);
        const auto [b0, b1] = span_of(*pb);
        if (std::min(a1, b1) > std::max(a0, b0)) {
          return true;
        }
      }
    }
    return false;
  };
  std::set<std::int64_t> taken;
  for (const auto& g : jget(*j, "same", Json::array())) {
    if (!g.is_array()) {
      continue;
    }
    std::vector<std::int64_t> group;
    for (const auto& n : g) {
      const int k = n.is_number_integer() ? n.get<int>() - 1 : -1;
      if (k < 0 || static_cast<std::size_t>(k) >= ids.size() ||
          taken.contains(ids[static_cast<std::size_t>(k)])) {
        continue;
      }
      const std::int64_t id = ids[static_cast<std::size_t>(k)];
      if (std::ranges::any_of(group, [&](std::int64_t o) {
            return o == id || together(o, id);
          })) {
        continue;
      }
      group.push_back(id);
    }
    if (group.size() < 2) {
      continue;
    }
    // The first of them as the candidates came: the most seen.
    std::int64_t head = group.front();
    std::size_t best = ids.size();
    for (const auto id : group) {
      const auto at = static_cast<std::size_t>(
          std::ranges::find(ids, id) - ids.begin());
      if (at < best) {
        best = at;
        head = id;
      }
    }
    for (const auto id : group) {
      taken.insert(id);
      if (id != head) {
        out[id] = head;
      }
    }
  }
  return out;
}

void
merge_people(media::Shots& shots,
             const std::map<std::int64_t, std::int64_t>& same)
{
  if (same.empty()) {
    return;
  }
  for (auto& sh : shots.shots) {
    std::vector<media::ShotPerson> kept;
    for (auto p : sh.people) {
      if (auto it = same.find(p.id); it != same.end()) {
        p.id = it->second;
      }
      auto k = std::ranges::find(kept, p.id, &media::ShotPerson::id);
      if (k == kept.end()) {
        kept.push_back(std::move(p));
        continue;
      }
      // One person twice in a shot (re-identified apart): one entry, its
      // frames summed, its views joined, its box the more seen one's.
      if (p.frames > k->frames) {
        k->at = p.at;
        k->box = p.box;
      }
      k->frames += p.frames;
      k->share = std::min(1.0, k->share + p.share);
      k->cover = std::max(k->cover, p.cover);
      k->views.insert(k->views.end(), p.views.begin(), p.views.end());
      std::ranges::sort(k->views, {}, &media::ShotPerson::View::at);
    }
    std::ranges::stable_sort(kept, std::greater<>{},
                             &media::ShotPerson::frames);
    sh.people = std::move(kept);
  }
}

std::vector<PersonSeen>
people_of(const media::Shots& shots, std::size_t most, std::int64_t least,
          double presence)
{
  std::map<std::int64_t, PersonSeen> all;
  std::map<std::int64_t, double> area;
  // (A record before cover was kept: its largest box's share.)
  const auto cover_of = [](const media::ShotPerson& p) {
    return p.cover > 0 ? p.cover
                       : (p.box[2] - p.box[0]) * (p.box[3] - p.box[1]) *
                             p.share;
  };
  for (const auto& sh : shots.shots) {
    // (Weighed against each shot's largest, every soldier of a crowded
    // medium shot came out a subject: the picture's own share it is.)
    for (const auto& p : sh.people) {
      PersonSeen& x = all[p.id];
      x.id = p.id;
      x.frames += p.frames;
      x.presence += static_cast<double>(p.frames) * cover_of(p);
      x.views.insert(x.views.end(), p.views.begin(), p.views.end());
      const double a = (p.box[2] - p.box[0]) * (p.box[3] - p.box[1]);
      if (a > area[p.id]) {
        area[p.id] = a;
        x.at = p.at;
        x.box = p.box;
      }
    }
  }
  double top = 0;
  for (const auto& [id, x] : all) {
    top = std::max(top, x.presence);
  }
  std::vector<PersonSeen> out;
  for (auto& [id, x] : all) {
    if (x.frames >= least && x.presence >= top * presence) {
      out.push_back(x);
    }
  }
  std::ranges::stable_sort(out, [](const auto& a, const auto& b) {
    return a.presence > b.presence;
  });
  if (out.size() > most) {
    out.resize(most);
  }
  // In the order they first appear, as a script introduces them.
  const auto first = [&](std::int64_t id) {
    for (std::size_t i = 0; i < shots.shots.size(); ++i) {
      for (const auto& p : shots.shots[i].people) {
        if (p.id == id) {
          return i;
        }
      }
    }
    return shots.shots.size();
  };
  std::ranges::stable_sort(out, [&](const auto& a, const auto& b) {
    return first(a.id) < first(b.id);
  });
  return out;
}

std::string
person_request(std::string_view language)
{
  std::string out =
      "This picture is one person, cut from a video. Reply with JSON "
      "alone: {\"name\": two to four words that tell them apart from "
      "others (\"Woman in green coat\", \"Bearded accordion player\"), "
      "\"look\": one sentence of how they look -- age, hair, clothes, "
      "build -- as a casting note}. Say only what is seen.";
  if (language == "zh") {
    out += " Write the name and the look in Simplified Chinese (\"name\": "
           "\"穿绿色大衣的女人\"); keep the keys in English.";
  }
  return out;
}

std::pair<std::string, std::string>
person_reply(std::string_view reply)
{
  auto j = extract_json_object(reply);
  if (!j.ok()) {
    return {};
  }
  std::string name = trimmed(jget<std::string>(*j, "name", ""));
  std::string look = trimmed(jget<std::string>(*j, "look", ""));
  if (name.size() > 60) {
    name.resize(60);
  }
  return {name, look};
}

std::string
actions_request(const VideoReading& in)
{
  const bool zh = in.language == "zh";
  std::string out =
      "A video was cut into shots and each described. Rewrite each shot's "
      "description as the ACTION of a plan to film it again: what is seen "
      "and what happens, in the present tense, one to three sentences. "
      "Name each person only by their tag, exactly as written (\"<Person "
      "1>\"), wherever they are meant -- and every person a shot is said "
      "to be with, at least once in that shot, doing what they do in it "
      "(one of the people the description speaks of). Leave out "
      "subtitles and captions, the camera's movement and "
      "the lighting. Keep what is said in the description; add nothing "
      "that is not.\n\n";
  if (!in.subjects.empty()) {
    out += "The people:\n";
    for (std::size_t k = 0; k < in.subjects.size(); ++k) {
      const auto& sj = in.subjects[k];
      out += std::format("<Person {}>: {}{}\n", k + 1, sj.name,
                         sj.look.empty() ? "" : " -- " + sj.look);
    }
    out += "\n";
  }
  for (std::size_t i = 0; i < in.shots.shots.size(); ++i) {
    const auto& sh = in.shots.shots[i];
    std::string who;
    for (const auto& p : sh.people) {
      for (std::size_t k = 0; k < in.subjects.size(); ++k) {
        if (in.subjects[k].person == p.id) {
          who += (who.empty() ? "" : ", ") + std::format("<Person {}>", k + 1);
        }
      }
    }
    const ShotTold told = shot_told(told_for(in.summary, sh.start, sh.end));
    out += std::format(
        "Shot {} ({}): {}\n", i + 1,
        who.empty() ? std::string("no one named in it") : "with " + who,
        told.prose);
    if (!told.setting.empty()) {
      out += std::format("  Setting: {}\n", told.setting);
    }
    if (zh && !told.light.empty()) {
      out += std::format("  Lighting: {}\n", told.light);
    }
    // Told in moments: each to be written, in order.
    const auto moments = moments_on(told.moments, sh.start, sh.end);
    for (std::size_t k = 0; k < moments.size(); ++k) {
      out += std::format("  Moment {} ({:.1f}-{:.1f} s): {}\n", k + 1,
                         moments[k].start, moments[k].end, moments[k].text);
    }
  }
  out += std::format(
      "\nReply with JSON alone: {{\"shots\": [ ... ]}} -- {} entries, one a "
      "shot, in order: for a shot, a string; for a shot given in moments, a "
      "list of strings, one a moment, in order, each what is seen and "
      "happens in that moment alone (a person named only in the moments "
      "they are seen in). Add \"environments\": the PLACES the shots are "
      "set in -- shots in one place (the same location, from anywhere in "
      "it) together, each place [{{\"name\": a short name, \"look\": a "
      "sentence of how it looks, without the people, \"shots\": [its shot "
      "numbers]}}], each shot in one place.",
      in.shots.shots.size());
  if (zh) {
    // In Chinese: every word of it but the tags and the keys -- and the
    // lighting given with the shots, a line a shot.
    out += std::format(
        " Write every action, moment, place name and place look in "
        "SIMPLIFIED CHINESE (zh-CN) -- natural Chinese a film crew would "
        "write, not a word-for-word translation -- keeping each tag "
        "(\"<Person 1>\") exactly as written, and the JSON keys in "
        "English. Add \"lighting\": {} strings, one a shot, in order -- "
        "the shot's Lighting line in Simplified Chinese, \"\" where it has "
        "none.",
        in.shots.shots.size());
  }
  return out;
}

std::vector<std::string>
lighting_reply(std::string_view reply, std::size_t shots)
{
  std::vector<std::string> out(shots);
  auto j = extract_json_object(reply);
  if (!j.ok()) {
    return out;
  }
  const Json l = jget(*j, "lighting", Json::array());
  for (std::size_t i = 0; i < shots && i < l.size(); ++i) {
    if (l[i].is_string()) {
      std::string t = trimmed(l[i].get<std::string>());
      std::ranges::replace(t, '\n', ' ');
      out[i] = std::move(t);
    }
  }
  return out;
}

std::string
camera_told(const std::vector<std::string>& words, std::string_view language)
{
  if (language != "zh") {
    return joined(words);
  }
  // As a crew says them; a word not known (a later detector's) as it is.
  static const std::map<std::string, std::string> zh = {
      {"pan left", "镜头左摇"},       {"pan right", "镜头右摇"},
      {"tilt up", "镜头上摇"},        {"tilt down", "镜头下摇"},
      {"truck left", "镜头左移"},     {"truck right", "镜头右移"},
      {"pedestal up", "镜头升起"},    {"pedestal down", "镜头下降"},
      {"dolly in", "推镜头"},         {"dolly out", "拉镜头"},
      {"zoom in", "变焦推近"},        {"zoom out", "变焦拉远"},
      {"roll left", "镜头向左旋转"},  {"roll right", "镜头向右旋转"},
      {"handheld", "手持镜头"},       {"static", "固定镜头"},
      {"whip pan", "甩镜头"}};
  std::string out;
  for (const auto& w : words) {
    const auto it = zh.find(w);
    out += (out.empty() ? "" : "，") + (it == zh.end() ? w : it->second);
  }
  return out;
}

std::vector<VideoEnvironment>
environments_reply(std::string_view reply, std::size_t shots)
{
  std::vector<VideoEnvironment> out;
  auto j = extract_json_object(reply);
  if (!j.ok()) {
    return out;
  }
  std::set<int> taken;
  for (const auto& e : jget(*j, "environments", Json::array())) {
    if (!e.is_object()) {
      continue;
    }
    VideoEnvironment env;
    env.name = trimmed(jget<std::string>(e, "name", ""));
    env.look = trimmed(jget<std::string>(e, "look", ""));
    for (const auto& n : jget(e, "shots", Json::array())) {
      const int i = n.is_number_integer() ? n.get<int>() - 1 : -1;
      if (i >= 0 && static_cast<std::size_t>(i) < shots &&
          taken.insert(i).second) {
        env.shots.push_back(i);
      }
    }
    if (env.shots.empty() || (env.name.empty() && env.look.empty())) {
      continue;
    }
    std::ranges::sort(env.shots);
    out.push_back(std::move(env));
  }
  std::ranges::sort(out, {}, [](const VideoEnvironment& e) {
    return e.shots.front();
  });
  return out;
}

std::vector<VideoEnvironment>
environments_by_setting(const Json& summary, const media::Shots& shots)
{
  // A setting's words that tell places apart (not "the", "of", "a" ...).
  const auto words_of = [](const std::string& text) {
    static const std::set<std::string> small = {
        "a", "an", "the", "of", "at", "in", "on", "and", "with", "by",
        "to", "its", "is", "are", "from", "under", "over", "near", "large",
        "small", "big"};
    std::set<std::string> out;
    std::string w;
    for (const char c : text + " ") {
      if (std::isalnum(static_cast<unsigned char>(c)) ||
          static_cast<unsigned char>(c) >= 0x80) {
        w += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      } else if (!w.empty()) {
        if (!small.count(w)) {
          out.insert(w);
        }
        w.clear();
      }
    }
    return out;
  };
  // The place before what is said of it (", with ...").
  const auto head_of = [](std::string setting) {
    for (const char* cut : {",", ";", " with ", " where ", " under "}) {
      if (const auto at = setting.find(cut); at != std::string::npos &&
                                             at > 0) {
        setting.resize(at);
      }
    }
    return setting;
  };
  // Its name: that, in a few whole words.
  const auto name_of = [&](std::string setting) {
    setting = head_of(setting);
    if (lower(setting).starts_with("the ")) {
      setting.erase(0, 4);
    }
    if (setting.size() > 32) {
      std::string head(utf8_prefix(setting, 32));
      if (const auto sp = head.rfind(' '); sp != std::string::npos &&
                                           sp > 8) {
        head.resize(sp);
      }
      setting = head;
    }
    if (!setting.empty()) {
      setting[0] = static_cast<char>(
          std::toupper(static_cast<unsigned char>(setting[0])));
    }
    return setting;
  };
  // Settings told in other words of one place are one: most of their
  // places' telling words shared (two fifths of all at least).
  std::vector<VideoEnvironment> out;
  std::vector<std::set<std::string>> words;
  for (std::size_t i = 0; i < shots.shots.size(); ++i) {
    const auto& sh = shots.shots[i];
    const std::string setting =
        shot_told(told_for(summary, sh.start, sh.end)).setting;
    if (setting.empty()) {
      continue;
    }
    const auto w = words_of(head_of(setting));
    std::size_t at = out.size();
    double best = 0;
    for (std::size_t k = 0; k < out.size(); ++k) {
      std::size_t both = 0;
      for (const auto& x : w) {
        both += words[k].count(x);
      }
      const std::size_t any = w.size() + words[k].size() - both;
      const double j = any ? static_cast<double>(both) / any : 1.0;
      if (j >= 0.4 && j > best) {
        best = j;
        at = k;
      }
    }
    if (at == out.size()) {
      VideoEnvironment env;
      env.look = setting;
      env.name = name_of(setting);
      out.push_back(std::move(env));
      words.push_back(w);
    } else {
      words[at].insert(w.begin(), w.end());
    }
    out[at].shots.push_back(static_cast<int>(i));
  }
  return out;
}

double
environment_frame(const media::Shot& sh)
{
  // Five times through it; at each, what its people fill (each one's
  // nearest view's box).
  double best_at = 0.5 * (sh.start + sh.end), least = 1e9;
  for (int k = 0; k < 5; ++k) {
    const double t = sh.start + (sh.end - sh.start) * (k + 0.5) / 5;
    double fill = 0;
    for (const auto& p : sh.people) {
      const media::ShotPerson::View* near = nullptr;
      for (const auto& v : p.views) {
        if (!near || std::abs(v.at - t) < std::abs(near->at - t)) {
          near = &v;
        }
      }
      if (near && std::abs(near->at - t) <= 0.5 * (sh.end - sh.start) / 5) {
        fill += (near->box[2] - near->box[0]) * (near->box[3] - near->box[1]);
      }
    }
    if (fill < least - 1e-9) {
      least = fill;
      best_at = t;
    }
  }
  return best_at;
}

std::vector<std::size_t>
moments_asked(const VideoReading& in)
{
  std::vector<std::size_t> out;
  for (const auto& sh : in.shots.shots) {
    const ShotTold told = shot_told(told_for(in.summary, sh.start, sh.end));
    out.push_back(std::max<std::size_t>(
        1, moments_on(told.moments, sh.start, sh.end).size()));
  }
  return out;
}

std::vector<std::string>
actions_reply(std::string_view reply, std::size_t shots,
              const std::vector<std::size_t>& moments)
{
  std::vector<std::string> out(shots);
  auto j = extract_json_object(reply);
  if (!j.ok()) {
    return out;
  }
  // An entry's words, read leniently, a moment a line: a string; a list
  // of them; an object's "moments" / "description" / "action" / "text"
  // -- any of those (Qwen4 wrote each shot as {"description": ...}, then
  // as {"description": [its moments]}).
  std::function<void(const Json&, std::string&)> lines_of =
      [&](const Json& v, std::string& to) {
        if (v.is_string()) {
          std::string l = trimmed(v.get<std::string>());
          std::ranges::replace(l, '\n', ' ');
          if (!l.empty()) {
            to += (to.empty() ? "" : "\n") + l;
          }
        } else if (v.is_array()) {
          for (const auto& m : v) {
            lines_of(m, to);
          }
        } else if (v.is_object()) {
          for (const char* k :
               {"moments", "description", "action", "text", "words"}) {
            if (const Json w = jget(v, k, Json());
                w.is_string() || (w.is_array() && !w.empty())) {
              lines_of(w, to);
              return;
            }
          }
        }
      };
  Json arr = jget(*j, "shots", Json::array());
  // Every moment in ONE flat list, as many as were asked in all: put
  // back shot by shot.
  std::size_t all = 0;
  for (const auto m : moments) {
    all += m;
  }
  if (moments.size() == shots && arr.size() == all && all > 0 &&
      std::ranges::all_of(arr, [](const Json& v) { return v.is_string(); })) {
    Json by = Json::array();
    std::size_t at = 0;
    for (const auto m : moments) {
      Json one = Json::array();
      for (std::size_t k = 0; k < m; ++k) {
        one.push_back(arr[at++]);
      }
      by.push_back(std::move(one));
    }
    arr = std::move(by);
  }
  // A shot given in moments written TWICE -- its prose, then the list of
  // its moments, two entries (Qwen4 in Chinese, 2026-12-21): the list
  // taken, the prose passed over.
  if (moments.size() == shots && arr.size() > shots) {
    Json by = Json::array();
    std::size_t at = 0;
    for (std::size_t i = 0; i < shots && at < arr.size(); ++i) {
      if (moments[i] > 1 && arr[at].is_string() && at + 1 < arr.size() &&
          arr[at + 1].is_array() && arr[at + 1].size() == moments[i]) {
        ++at;
      }
      by.push_back(arr[at++]);
    }
    arr = std::move(by);
  }
  for (std::size_t i = 0; i < shots && i < arr.size(); ++i) {
    // (A shot's one string, as written: lines kept.)
    if (arr[i].is_string()) {
      out[i] = trimmed(arr[i].get<std::string>());
    } else {
      lines_of(arr[i], out[i]);
    }
  }
  return out;
}

}
