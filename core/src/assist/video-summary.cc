#include "valtz/assist/video-summary.h"

#include "valtz/assist/assistant.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace valtz::assist {

namespace {

// "0:12", "1:02:03": whole seconds, minutes from the start (hours once
// there are any).
std::string
clock(double s)
{
  const auto whole =
      static_cast<long long>(std::floor(std::max(0.0, s)));
  const auto h = whole / 3600, m = whole / 60 % 60, sec = whole % 60;
  return h > 0 ? std::format("{}:{:02d}:{:02d}", h, m, sec)
               : std::format("{}:{:02d}", m, sec);
}

}

// Plain words in the clip's order; the reader's language. The scene's
// times are the clip's, so the model's "at the start" means the scene's.
const char* const kSummaryScenePrompt =
    "These are frames from {start} to {end} of a video, one every {every} "
    "seconds. Describe what happens in this part: the place, who or what "
    "is seen, what they do, any words on screen, and how the camera "
    "moves. Write two to four sentences of plain prose in {language}. Do "
    "not mention frames or timestamps, and do not guess at what is not "
    "shown.";
// Its MOMENTS (assist::shot_told): what is seen and done, timed by the
// frames' own marks -- a shot's action split where it changes (DESIGN
// §4ab).
const char* const kSummaryShotPrompt =
    "These are frames from {start} to {end} of one shot of a video, one "
    "every {every} seconds, each marked with its time. Describe the shot "
    "so it could be filmed again: who or what is seen and how they look, "
    "where it is, what happens in order and how it is framed (wide, "
    "medium, close-up). Write two to four sentences of plain prose in "
    "{language}, in the present tense, without times. Then, on a line of "
    "its own, write \"Lighting:\" and the light in a few words (its key "
    "source, its direction, its quality and colour: \"soft overcast "
    "daylight from the left\", \"low warm sun behind, rim light\"). Then, "
    "on a line of its own, write \"Setting:\" and the place in a few "
    "words, without the people in it (\"the wooden deck of a passenger "
    "ship at sea, rails and rigging, pale sky\"). Then "
    "write \"Moments:\" on a line of its own and under it what happens "
    "moment by moment, one a line: its start and end in seconds as the "
    "frames are marked, then what is seen and done in it, in {language} "
    "-- \"12.0-15.5: ...\". Begin a new moment wherever what is seen "
    "changes: someone or something comes into view or leaves it, or "
    "someone begins or ends an action. A shot where nothing changes is one "
    "moment. Do not mention frames, the camera's movement or any "
    "subtitles or captions over the picture (they are read apart), and do "
    "not guess at what is not shown.";
const char* const kSummaryOverallPrompt =
    "A video was described part by part, in order:\n\n{scenes}\n"
    "Write a summary of the whole video in {language}: what it shows and "
    "how it unfolds, in one paragraph of three to six sentences of plain "
    "prose. Do not list the parts or their times.";

std::optional<SummaryScene>
summary_scene(const Json& beat)
{
  if (jget<std::string>(beat, "kind", "") != "scene") {
    return std::nullopt;
  }
  SummaryScene s;
  s.start = jget(beat, "start", 0.0);
  s.end = jget(beat, "end", s.start);
  s.frames = jget(beat, "frames", 0);
  s.at_cut = jget(beat, "at_cut", false);
  // A model that reasoned first, thinking off (Qwen4 now and then): its
  // words after its reasoning alone.
  s.text = outside_thinking(jget<std::string>(beat, "text", ""));
  if (const auto a = s.text.find_first_not_of(" \t\r\n");
      a != std::string::npos) {
    s.text.erase(0, a);
  } else {
    s.text.clear();
  }
  if (s.text.empty()) {
    return std::nullopt;
  }
  return s;
}

std::string
summary_overall(const Json& beat)
{
  return jget<std::string>(beat, "kind", "") == "overall"
             ? outside_thinking(jget<std::string>(beat, "text", ""))
             : std::string();
}

std::string
summary_text(std::string_view name, const VideoSummary& v)
{
  std::string s = std::format("# Summary of {} ({})\n\n", name,
                              clock(v.seconds));
  if (!v.overall.empty()) {
    s += v.overall + "\n\n";
  }
  if (v.scenes.empty()) {
    s += "(nothing seen)\n";
    return s;
  }
  s += "## Scenes\n";
  for (const auto& sc : v.scenes) {
    const double end = v.seconds > 0 ? std::min(sc.end, v.seconds) : sc.end;
    s += std::format("\n**{} - {}** {}\n", clock(sc.start),
                     clock(std::max(sc.start, end)), sc.text);
  }
  return s;
}

Json
to_json(const VideoSummary& v)
{
  Json scenes = Json::array();
  for (const auto& s : v.scenes) {
    scenes.push_back({{"start", s.start},
                      {"end", v.seconds > 0 ? std::min(s.end, v.seconds)
                                            : s.end},
                      {"frames", s.frames},
                      {"at_cut", s.at_cut},
                      {"text", s.text}});
  }
  return {{"seconds", v.seconds},
          {"every", v.every},
          {"overall", v.overall},
          {"scenes", std::move(scenes)}};
}

std::string
language_name(std::string_view tag)
{
  static constexpr std::pair<std::string_view, std::string_view> kNames[] = {
    {"zh-Hans", "Simplified Chinese"}, {"zh-Hant", "Traditional Chinese"},
    {"zh-CN", "Simplified Chinese"},   {"zh-TW", "Traditional Chinese"},
    {"zh-HK", "Traditional Chinese"},  {"zh", "Simplified Chinese"},
    {"ja", "Japanese"},  {"ko", "Korean"},   {"fr", "French"},
    {"de", "German"},    {"es", "Spanish"},  {"it", "Italian"},
    {"pt", "Portuguese"}, {"ru", "Russian"}, {"nl", "Dutch"},
  };
  // The tag itself, or with a region or a script after it ("zh-Hant-TW",
  // "fr-CA"): the most particular entry first.
  for (const auto& [t, n] : kNames) {
    if (tag == t || (tag.size() > t.size() && tag.starts_with(t) &&
                     (tag[t.size()] == '-' || tag[t.size()] == '_'))) {
      return std::string(n);
    }
  }
  return "English";
}

}
