// A MULTI-SHOT PLAN WRITTEN FROM A CLIP (DESIGN §4ab): what was read of an
// existing video -- its shots and their camera (media/shots.h), what is
// said and heard in it (a transcript, assist/transcript.h's data), what
// each shot shows (a video summary cut at the shots: assist/video-
// summary.h's data) -- laid on a plan's tracks (assist/shot-plan.h): an
// action a shot, a new shot each, told by its summary's words; the
// camera's words a shot; each line spoken a dialogue block; the sounds
// heard music, foley or ambience; the shots grouped into SEGMENTS of at
// most `segment_seconds`, a shot longer than that cut into equal parts.
//
// Pure: the controller reads the assets and keeps the plan
// (controller/plans.cc's plan_from_video).

#ifndef VALTZ_ASSIST_VIDEO_PLAN_H
#define VALTZ_ASSIST_VIDEO_PLAN_H

#include "valtz/assist/shot-plan.h"
#include "valtz/base/json.h"
#include "valtz/base/rational.h"
#include "valtz/base/result.h"
#include "valtz/media/shots.h"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace valtz::assist {

// A person seen in the clip, made a SUBJECT: their identity across it
// (media::ShotPerson::id), a picture of them (an asset of the project:
// cut from the clip where they are largest), and words -- a short name,
// how they look.
struct VideoSubject {
  std::int64_t person = -1;
  std::string  picture;       // asset id; "" none
  std::string  name;          // "Woman in green coat"
  std::string  look;          // a sentence
  // Its other views, where the clip shows them (a profile, the full
  // body): asset ids, after `picture` in the row and its words.
  std::vector<std::string> more;
};

// A place the clip is set in, made an ENVIRONMENT subject: its words, a
// frame of it (an asset; "" none), and the shots it is seen in (by index).
struct VideoEnvironment {
  std::string      name;      // "Ship's bow deck"
  std::string      look;      // a sentence
  std::string      picture;   // asset id
  std::vector<int> shots;
};

struct VideoReading {
  std::string  name;            // the plan's
  Rational     fps{24, 1};      // the clip's
  int          width = 960;
  int          height = 544;
  double       seconds = 0;     // the clip's length
  media::Shots shots;
  Json         transcript;      // {"lines", "events"}, or null
  Json         summary;         // {"scenes", "overall"}, or null
  double       segment_seconds = 15;
  // Who is seen (in order: "<Person 1>" is the first), and each shot's
  // action as the helper wrote it for the plan, naming them "<Person
  // N>" (empty: the summary's words, the people in it named before).
  std::vector<VideoSubject> subjects;
  std::vector<std::string>  actions;
  // Each shot's LIGHTING as the helper wrote it in the plan's language
  // (with the actions), by shot; "" or none: the summary's line.
  std::vector<std::string>  lighting;
  // The language the plan's own words are written in: "en" (or "") or
  // "zh", Simplified Chinese -- the subjects' and places' words, the
  // actions and the lighting asked for so, the camera's words told so;
  // what is said (dialogue, subtitles, words on screen) as said.
  std::string               language;
  // Where it is set: environments over the shots seen there (none: no
  // environment track).
  std::vector<VideoEnvironment> environments;
  // The words on screen in each shot (Vision's), by shot.
  std::vector<std::vector<std::string>> screen_text;
  // Its SUBTITLES (burned in): each the time it shows, its words -- the
  // plan's subtitle track, apart from the words on screen.
  struct Subtitle {
    double      start = 0, end = 0;
    std::string text;
  };
  std::vector<Subtitle> subtitles;
  double       bpm = 0;          // the music's tempo, where heard
  // A GUIDE from the clip itself (its edges, depth or poses): every
  // segment follows it. `frames` its length at the plan's rate.
};

// The people of a clip's shots, each once: every shot's frames of them
// summed, where they are largest (a time, a box) -- the most seen first,
// `most` at most; a glimpse (under `least` frames) left out.
// The people worth a subject: by their PRESENCE -- the frames they are
// in times how much of the picture they fill -- a lead's, not an extra's
// in a crowd: those with a sixth of the most present's at least.
struct PersonSeen {
  std::int64_t          id = -1;
  std::int64_t          frames = 0;
  double                at = 0;
  std::array<double, 4> box{};
  double                presence = 0;  // frames x the picture they fill
  std::vector<media::ShotPerson::View> views;  // every shot's
};
std::vector<PersonSeen> people_of(const media::Shots&, std::size_t most = 6,
                                  std::int64_t least = 12,
                                  double presence = 1.0 / 6);

// The SAME PERSON across shots, where the re-identifier lost them (a
// close-up's face against a medium shot's figure: PersonViT's features
// differ by size): every candidate's picture shown to a model that sees at
// once, asked which show one person -- its groups read, each person in one
// at most, never two seen at the same time (two there at once are two;
// one shot alone is no proof: a broken track gives one person two ids) -- each
// mapped to the first (the most seen) of its group; and the shots' people
// merged so (frames summed, views joined).
std::string same_people_request(std::size_t pictures);
std::map<std::int64_t, std::int64_t> same_people_reply(
    std::string_view reply, const std::vector<std::int64_t>& ids,
    const media::Shots&);
void merge_people(media::Shots&,
                  const std::map<std::int64_t, std::int64_t>& same);

// A person's picture shown to a model that sees: what to ask, and its
// reply read -- {name: "Woman in green coat", look: a sentence}.
std::string person_request(std::string_view language = {});
std::pair<std::string, std::string> person_reply(std::string_view reply);

// Each shot's ACTION rewritten for the plan, its people named "<Person
// N>": what to ask the helper (the shots' descriptions, who is in each),
// and its reply read -- a line a shot, "" where it gave none. `moments`:
// how many moments each shot was asked in (moments_asked; 1 told whole):
// a reply that lists every moment in one flat list, not a list a shot
// (Qwen4, 2026-12-21), is taken shot by shot by them.
std::string actions_request(const VideoReading&);
std::vector<std::size_t> moments_asked(const VideoReading&);
// The same reply's LIGHTING (asked for where the plan is not English: its
// "lighting", a line a shot in its language), by shot; "" where none.
std::vector<std::string> lighting_reply(std::string_view reply,
                                        std::size_t shots);
// The camera's words (media::ShotCamera's: "pan left", "dolly in",
// "handheld", "static" ...) in the plan's language, joined: English as
// they are; Chinese as a film crew says them (镜头左摇, 推镜头, 手持镜头).
std::string camera_told(const std::vector<std::string>& words,
                        std::string_view language);
std::vector<std::string> actions_reply(
    std::string_view reply, std::size_t shots,
    const std::vector<std::size_t>& moments = {});
// The same reply's ENVIRONMENTS: the places the shots are set in, each
// with the shots seen there (asked with the actions, from each shot's
// setting) -- in order of first shot, each shot in one at most.
std::vector<VideoEnvironment> environments_reply(std::string_view reply,
                                                 std::size_t shots);
// With no such reply: the shots grouped by their settings' words (the
// same words, one place), each told by its first.
std::vector<VideoEnvironment> environments_by_setting(const Json& summary,
                                                      const media::Shots&);
// The frame an environment is shown by: of its longest shot, the time
// its people fill least (its views read), its middle with none.
double environment_frame(const media::Shot&);

// A shot's description and its LIGHTING line apart: "...\nLighting: soft
// daylight" -> {"...", "soft daylight"} -- its moments left out.
std::pair<std::string, std::string> split_lighting(const std::string&);

// A shot told as the shot prompt asks: its prose, its lighting and its
// MOMENTS -- under a "Moments:" line, one a line, "12.0-15.5: what is
// seen and done" (the video's seconds, as its frames are marked; "0:12",
// a bullet, brackets, "s" read too).
struct ShotMoment {
  double      start = 0;
  double      end = 0;
  std::string text;
};
struct ShotTold {
  std::string             prose;
  std::string             light;
  std::string             setting;   // its "Setting:" line
  std::vector<ShotMoment> moments;
};
ShotTold shot_told(const std::string& text);

// A shot's moments laid on it, [s, e) seconds: in order, each from its own
// start to the next's, the first from `s`, the last to `e`; times written
// from the shot's start (all of them under its length where it starts
// past it) moved there; one shorter than `least` joined to the one before.
// Fewer than two: none (the shot is one action).
std::vector<ShotMoment> moments_on(std::vector<ShotMoment> moments, double s,
                                   double e, double least = 0.5);

// What a sound event heard (AudioSet's label) is to a plan: "music",
// "ambience" (a place's sound: rain, traffic, a crowd -- or anything that
// goes on for `long_seconds` and more), "foley" (a sound made by
// something: a door, a footstep), or "" (speech: the dialogue's).
std::string sound_track_of(const std::string& label, double seconds,
                           double long_seconds = 6.0);

// The plan, normalized (shot-plan.h's normalize_plan): its `source`
// {"seconds", "shots"} and `story` (the summary's whole) beside the
// tracks. `models` snaps its segments as the planner does.
Result<Json> plan_from_video(const VideoReading&,
                             const PlanModels& models = {});

}

#endif
