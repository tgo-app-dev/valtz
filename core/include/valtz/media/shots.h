// A clip's SHOTS (DESIGN §4ab): where each begins -- at a cut, a dissolve,
// a fade -- and how the camera moves in it, found by the plugin's
// valtz-shot-detect from every frame of the clip (no model), and kept as
// DATA with the text asset that tells them (its version's outputs
// "shots"). ATTACHED to the clip as bookmarks (project::Asset::bookmarks:
// a shot a scene's mark), so its timelines show where each begins; and
// what a multi-shot plan written from the clip is laid on
// (assist/video-plan.h).

#ifndef VALTZ_MEDIA_SHOTS_H
#define VALTZ_MEDIA_SHOTS_H

#include "valtz/base/json.h"
#include "valtz/media/bookmarks.h"

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace valtz::media {

struct ShotCamera {
  // The planner's camera words, the largest move first ("pan right",
  // "zoom in", "handheld", "static"); none where it was not measured.
  std::vector<std::string> words;
  // Summed over the shot, the camera's way: pan > 0 right, tilt > 0 up
  // (shares of the frame), zoom the log of the scale (> 0 in), roll
  // degrees; shake and local shares of the width a frame; measured the
  // share of its frames the flow followed.
  double pan = 0, tilt = 0, zoom = 0, roll = 0;
  double shake = 0, local = 0, measured = 0;
  // The points' spread along a translation, a pixel of it: a truck's or
  // a pedestal's past 0.25 (< 0: unknown).
  double parallax = -1;
};

// The camera's moves within a shot, in turn: a pan, then a hold.
struct CameraPhase {
  double                   start = 0;  // seconds of the clip
  double                   end = 0;
  std::vector<std::string> words;
};

// A person in a shot: their identity across the clip (vpipe's person
// re-identification), how much of the shot they are in, and where they
// are largest -- a time and a box in shares of the frame.
struct ShotPerson {
  std::int64_t          id = -1;
  std::int64_t          frames = 0;
  double                share = 0;
  double                at = 0;
  std::array<double, 4> box{};  // x1, y1, x2, y2
  double                cover = 0;  // the picture they fill, on average
  // Frames to choose their picture from: a time and their box there.
  struct View {
    double                at = 0;
    std::array<double, 4> box{};
  };
  std::vector<View>     views;
};

struct Shot {
  double       start = 0;   // seconds of the clip
  double       end = 0;
  std::int64_t first_frame = 0;
  std::int64_t frames = 0;
  // How it began: "start" (the clip's first), "cut", "dissolve", "fade";
  // a gradual one's frames (the shot begins at its middle).
  std::string  transition = "start";
  int          transition_frames = 0;
  double       strength = 0;
  ShotCamera   camera;
  std::vector<CameraPhase> phases;   // two or more, else none
  std::vector<ShotPerson>  people;   // most seen first
};

struct Shots {
  std::vector<Shot> shots;
  double            seconds = 0;  // the clip's
  double            fps = 0;      // its frames' rate
  bool              people = false;  // people were looked for
  // The picture within the frame (x1, y1, x2, y2 shares): a letterbox's
  // bars left out -- where its subtitles are.
  std::array<double, 4> area{0, 0, 1, 1};
};

// {"shots": [...], "seconds", "fps"}, each shot as the stage told it.
Json to_json(const Shots&);
Shots shots_from_json(const Json&);
// One shot as the stage's beat tells it (exchange.h's kShotKindShot); a
// beat that is not a shot: false.
bool shot_from_beat(const Json& beat, Shot& out);

// What a person reads: how many shots over how long, then each -- "3.
// 0:04.250-0:07.000 (2.75 s), after a dissolve -- pan right, handheld".
std::string shots_text(std::string_view name, const Shots&);

// Each shot as a SCENE bookmark from its start to its end, its words its
// number, its transition and its camera.
std::vector<Bookmark> bookmarks_from_shots(const Json& shots);

}

#endif
