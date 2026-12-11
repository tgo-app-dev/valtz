#include "valtz/assist/vidu.h"

#include "valtz/base/json.h"

#include <cctype>
#include <cmath>
#include <format>

namespace valtz::assist {

namespace {

std::string_view
trimmed(std::string_view s)
{
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
    s.remove_prefix(1);
  }
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
    s.remove_suffix(1);
  }
  return s;
}

// A code fence around the whole taken off: ```json ... ```.
std::string_view
unfenced(std::string_view s)
{
  s = trimmed(s);
  if (!s.starts_with("```")) {
    return s;
  }
  const auto nl = s.find('\n');
  if (nl == std::string_view::npos) {
    return s;
  }
  s.remove_prefix(nl + 1);
  if (const auto end = s.rfind("```"); end != std::string_view::npos) {
    s = s.substr(0, end);
  }
  return trimmed(s);
}

std::string
seconds_text(double s)
{
  return std::fmod(s, 1.0) == 0 ? std::format("{:.0f}", s)
                                 : std::format("{:.1f}", s);
}

}  // namespace

bool
vidu_one_segment(double seconds)
{
  return seconds < 6.0;
}

std::string
vidu_request(std::string_view skill, const ViduBrief& b)
{
  std::string s = std::format(
      "You write prompts for ShengShu's Vidu S3 {}. Its makers publish the "
      "prompt-writing skill below, in full, with the guide files it "
      "names. Follow it exactly: its sections, their order, its labels, "
      "its timing notation.\n\n"
      "=== The skill ===\n\n",
      b.avatar ? "Avatar" : "Editing");
  s += trimmed(skill);
  s += "\n\n=== This request ===\n\n";
  const std::string len = seconds_text(b.seconds);
  if (b.avatar) {
    s += b.first_shown
             ? "The first picture shown is the initial portrait: the "
               "clip's first frame and the character who speaks. Define "
               "that character in Static Description only, never as "
               "<Image1>.\n"
             : "The initial portrait (the clip's first frame) is not "
               "shown: describe the character only as the request does.\n";
    if (b.references > 0) {
      s += "Reference pictures, each active from 0 seconds and "
           "throughout:";
      for (int i = 1; i <= b.references; ++i) {
        s += std::format(" <Image{}> (picture {} shown){}", i,
                         b.first_shown ? i + 1 : i,
                         i < b.references ? "," : ".");
      }
      s += " What each brings in -- a garment, a prop, a background -- "
           "take from the request and the picture: IR2V.\n";
    } else {
      s += "No reference picture: I2V, None in Multimodal Input "
           "Description and Retention Analysis.\n";
    }
    s += std::format("The clip is {} seconds, its driving sound's length: "
                     "keep it.\n", len);
    s += vidu_one_segment(b.seconds)
        ? std::format(
              "Write ONE segment of {} seconds (between 5 and 6 seconds, "
              "too: there is no one to ask). Reply with its seven "
              "sections and nothing else, starting with \"# Multimodal "
              "Input Description\".\n", len)
        : std::format(
              "Split it into segments as the skill does. Reply with the "
              "JSON timeline ONLY -- a JSON array of objects with "
              "\"time_range\" [start, end] in seconds and \"prompt\" (the "
              "segment's seven sections, newlines as \\n), in order, from "
              "0 to {} -- no prose around it.\n", len);
  } else {
    s += b.first_shown
             ? "<Video1> is the source clip; the first picture shown is "
               "its first frame.\n"
             : "<Video1> is the source clip (not shown: take what it holds "
               "from the request).\n";
    if (b.references > 0) {
      s += "Reference pictures:";
      for (int i = 1; i <= b.references; ++i) {
        s += std::format(" <Image{}> (picture {} shown){}", i,
                         b.first_shown ? i + 1 : i,
                         i < b.references ? "," : ".");
      }
      s += " Inspect each and take only what its edit needs (IV2V, or "
           "mixed).\n";
    } else {
      s += "No reference picture: every edit is text-guided (TV2V) -- no "
           "<ImageN> label anywhere.\n";
    }
    s += std::format("The source is cut to {} seconds. One run: ONE "
                     "static six-section prompt, no segments.\n", len);
    s += "Reply with the six sections and nothing else, starting with "
         "\"# Multimodal Input Description\".\n";
  }
  s += "There is no one to ask: where the request leaves something open, "
       "decide it from the pictures and the request, as the skill says to "
       "when asked to decide. Write in English; no notes, translations or "
       "code fence outside the prompt.\n\n"
       "The user's request:\n";
  s += trimmed(b.request);
  s += '\n';
  return s;
}

Result<std::string>
vidu_prompt(std::string_view reply, bool avatar)
{
  const std::string_view body = unfenced(reply);
  if (avatar) {
    // A timeline: the array, wherever it starts.
    const auto open = body.find('[');
    const auto close = body.rfind(']');
    const auto head = body.find("# ");
    if (open != std::string_view::npos && close != std::string_view::npos &&
        close > open &&
        (head == std::string_view::npos || open < head)) {
      Json j = Json::parse(body.substr(open, close - open + 1), nullptr,
                           false);
      if (!j.is_discarded() && j.is_array() && !j.empty()) {
        Json out = Json::array();
        double at = 0;
        for (const auto& e : j) {
          const Json tr = jget(e, "time_range", Json());
          const auto p = jget<std::string>(e, "prompt", "");
          if (!tr.is_array() || tr.size() != 2 || !tr[0].is_number() ||
              !tr[1].is_number() || p.empty()) {
            return make_error(Code::Corrupt,
                              "the timeline's entries are not a time "
                              "range and a prompt each");
          }
          const double a = tr[0].get<double>(), b = tr[1].get<double>();
          if (a < at - 1e-6 || b <= a) {
            return make_error(Code::Corrupt,
                              "the timeline's segments are out of order");
          }
          at = b;
          out.push_back({{"time_range", Json::array({a, b})},
                         {"prompt", std::string(trimmed(p))}});
        }
        // One entry a line, the array's brackets on their own -- no
        // indent, which the prompt box's words would take away.
        std::string s = "[\n";
        for (std::size_t i = 0; i < out.size(); ++i) {
          s += to_text(out[i]) + (i + 1 < out.size() ? ",\n" : "\n");
        }
        s += "]";
        return s;
      }
    }
  }
  const auto at = body.find("# Multimodal Input Description");
  if (at == std::string_view::npos) {
    return make_error(Code::Corrupt,
                      "the reply is not a Vidu S3 prompt: no \"# "
                      "Multimodal Input Description\"");
  }
  return std::string(trimmed(body.substr(at)));
}

}  // namespace valtz::assist
