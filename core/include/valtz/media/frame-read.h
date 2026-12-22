// What a clip's FRAME holds, read for a plan written from it (DESIGN
// §4ab): a person cut out of it (a subject's picture), and the words on
// screen (Apple's Vision, on this Mac: no model to download).

#ifndef VALTZ_MEDIA_FRAME_READ_H
#define VALTZ_MEDIA_FRAME_READ_H

#include "valtz/base/result.h"

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace valtz::media {

// The frame of `src` at `seconds` (upright, as it plays), the box (x1,
// y1, x2, y2 in shares of the frame) grown by `margin` of its size each
// way and kept in the frame, at most `most` pixels on its long side,
// written as a PNG.
// Kept `within` (the picture: never into its bars or subtitles).
// `outline`: the box itself drawn round in red -- which of the people in
// the picture is meant (a close-up's lead shares it with the faces beside).
Status write_movie_crop(const std::filesystem::path& src, double seconds,
                        std::array<double, 4> box,
                        const std::filesystem::path& out, int most = 512,
                        double margin = 0.12,
                        std::array<double, 4> within = {0, 0, 1, 1},
                        bool outline = false);

// Of a person's VIEWS (a time and their box there), the one that makes
// the best reference picture: Vision's face-capture quality of the face
// in the box -- sharp, lit, facing, open-eyed -- weighed with how much of
// the picture the box fills; with no face in any, the largest box whole
// in the picture. Its index, and whether a face was seen.
struct BestView {
  std::size_t index = 0;
  bool        face = false;
  double      quality = 0;
};
Result<BestView> best_view(const std::filesystem::path& src,
                           const std::vector<std::pair<double,
                               std::array<double, 4>>>& views,
                           std::array<double, 4> within = {0, 0, 1, 1});

// A subject's VIEWS of more than one kind, where the clip shows them: a
// face CLOSE-UP (facing, |yaw| <= 20 degrees, the face a fifth of the
// picture's height and more), a PROFILE (|yaw| 50 degrees and more, the
// face an eighth and more) and the FULL BODY (the box whole in the
// picture, half its height and more, standing: half again as tall as
// wide) -- each the best of its kind (a sharp face; the largest; the
// tallest), a face's box in shares of the frame for its crop. Measured
// (`view_looks`: Vision's face rectangles and capture quality in each
// box), then chosen (`subject_views`, pure).
struct ViewLook {
  std::size_t           index = 0;
  std::array<double, 4> box{};       // the person's, shares of the frame
  bool                  face = false;
  std::array<double, 4> face_box{};  // shares of the frame
  double                yaw = 0;     // radians, 0 facing
  double                quality = 0; // Vision's capture quality
};
std::vector<ViewLook> view_looks(
    const std::filesystem::path& src,
    const std::vector<std::pair<double, std::array<double, 4>>>& views,
    std::array<double, 4> within = {0, 0, 1, 1}, double* aspect = nullptr);
struct SubjectViews {
  std::optional<ViewLook> close;
  std::optional<ViewLook> profile;
  std::optional<ViewLook> body;
};
// `aspect` the frame's width / height (a box's shares made pixels).
SubjectViews subject_views(const std::vector<ViewLook>&,
                           std::array<double, 4> within, double aspect);

// The words on screen in the frame of `src` at `seconds`: each line Vision
// reads with confidence, two characters or more, once, top first. With
// `area`, only within it (x1, y1, x2, y2 in shares of the frame: the
// picture, its bars -- and the subtitles in them -- left out); lines
// centred in the subtitle band (`subtitle_band`) left out too.
Result<std::vector<std::string>> text_in_movie(
    const std::filesystem::path& src, double seconds,
    std::array<double, 4> area = {0, 0, 1, 1}, bool skip_subtitles = false);

// The PICTURE's area of a clip's frame: a letterbox's or pillarbox's bars
// -- rows (columns) dark in every frame sampled across it, a speck of
// subtitle in them allowed -- left out. Shares of the frame; the whole
// frame where it has none (a bar under 2% is none).
Result<std::array<double, 4>> picture_area(const std::filesystem::path& src,
                                           double seconds);

// Where SUBTITLES lie: the bar under the picture where it has one of 5% or
// more, else the frame's lowest quarter.
std::array<double, 4> subtitle_band(std::array<double, 4> area);

// A clip's SUBTITLES: the lines centred in its subtitle band, read every
// `step` seconds and the changes found to the frame (`fps`) by halving.
// Each span the time its words show; spans of no words left out.
struct Subtitle {
  double      start = 0, end = 0;
  std::string text;  // its lines joined by a newline
};
Result<std::vector<Subtitle>> subtitles_in_movie(
    const std::filesystem::path& src, double seconds,
    std::array<double, 4> area, double fps = 24, double step = 0.5);

// Two readings of one subtitle: Vision reads a line slightly otherwise
// from frame to frame (a stroke, a punctuation mark) -- the same where
// most of their characters agree.
bool same_subtitle(const std::string& a, const std::string& b);

}

#endif
