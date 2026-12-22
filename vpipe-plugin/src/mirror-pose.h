// A dancer filmed with a MIRROR: two readouts of one body. A pose model
// reads the dancer and their reflection as two people; this finds the
// two, keeps the one facing the camera most of the time and fills and
// steadies its keypoints from the other.
//
// WHY THE TWINS. A reflection is the body's mirror image: the image of
// the dancer's LEFT wrist is read by a pose model as the reflected
// figure's RIGHT wrist (its chirality is flipped). So keypoint k of one
// readout is keypoint flip(k) of the other -- COCO-WholeBody's flip table,
// the one a model's flip test uses. With the camera and the mirror still,
// the image of a body point and of its reflection are related, nearly, by
// one 2-D AFFINE map a frame (exact for a body at one depth; a body's
// depth is small against its distance), so a pair is two readouts whose
// keypoints fit such a map through the twins. A model that reads a BACK
// view as a front one labels it unflipped: the plain map (k to k) is
// tried too, and the pair keeps the one its frames mostly fit.
//
// WHICH IS A MIRROR PAIR. Two dancers moving in sync fit a map too; what
// tells a reflection is that one readout shows its FACE and the other its
// back: a pair is two tracks that fit in most of the frames they share,
// one facing the camera clearly more often. That one is kept (front:
// "the one front-facing for the most of the time"); the other is dropped
// once its keypoints have been mapped onto it.
//
// WHAT THE OTHER GIVES. Each frame the other readout's keypoints, through
// the frame's map, PREDICT the kept one's. Where the OTHER faces the
// camera in that frame (the dancer turned round: the kept figure shows
// its back), the kept one's face is left out -- turned away it has none
// to show. Its reading stands but for a keypoint it MISSED (far less
// sure than its others) or that SPIKED (jumped from the frames
// either side while the twin stayed with them: a hand read on the other
// figure's) -- the twin's taken. Never AVERAGED: the back view's
// predictions are a few times noisier than a front view's reading, and
// averaging them in made the kept readout jitter more (DESIGN §4e). A
// frame where the kept one is not seen at all is made from the other
// through the pair's last map (a few frames old at most). A back view's
// HEAD is never taken, nor fitted by (a model guesses a face there), nor
// a HAND not read whole (over five of its points missed: pose-tidy.h's
// sprawled hand, a hidden one) -- filled, it floated off its wrist.
//
// ONE MAP OVER A FEW FRAMES. A frame's map is fitted over the pair's
// readouts `span` frames either side of it: one frame's alone carry the
// back readout's noise (a back view's limbs are often guessed), and
// fusing by it made the kept readout jitter more, not less (DESIGN §4e).
//
// IN ORDER, A WINDOW AHEAD. Frames are pushed as they come and popped
// once `window` more have been pushed (all of them: the whole clip); a
// frame is decided by everything pushed so far.
#ifndef VALTZ_PLUGIN_MIRROR_POSE_H
#define VALTZ_PLUGIN_MIRROR_POSE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace valtz::plugin {

struct MirrorPerson {
  std::array<float, 4> box{};       // x1 y1 x2 y2
  float                box_score = 1;
  std::int64_t         track = -1;  // the tracker's, -1 none
  std::vector<float>   keypoints;   // x y score a keypoint
  // Its place in its record's persons (one made from the other: the
  // other's place, rewritten as it).
  int                  index = -1;
  bool                 changed = false;  // its keypoints rewritten
  std::size_t count() const { return keypoints.size() / 3; }
};

struct MirrorFrame {
  std::vector<MirrorPerson> persons;
  // How it was decided, for a trace: "t2<t1 twin 0.041 f+12 m30 c3".
  std::string note;
};

struct MirrorOptions {
  float  min_score = 0.3F;     // a keypoint read
  float  good_fit = 0.2F;      // rms residual / the target's spread
  int    min_points = 6;       // twins read in both, to fit a map
  // A face clearly more seen: its score this many times the other's.
  // Scores are compared as RATIOS: a model's own scale (Sapiens' heatmap
  // peaks 0...1, RTMW's SimCC up to ~10) cancels.
  float  face_ratio = 1.25F;
  float  front_share = 0.65F;  // of the votes: one clearly the front
  float  pair_share = 0.4F;    // of the frames shared: fitting
  int    min_pair_frames = 3;
  int    hold_frames = 15;     // a map's age, to make a missing one
  // A frame's map fitted over the pair's frames this far either side: the
  // mirror does not move, and one frame's readouts are noisy.
  int    span = 5;
  // A keypoint far less sure than the figure's others (this share of its
  // median score) is missed: filled from the other.
  float  missed_share = 0.35F;
  // A SPIKE: a keypoint this share of the figure's size from the frames
  // either side, its twin with them -- the twin taken.
  float  spike_share = 0.08F;
};

struct MirrorStats {
  int frames = 0;
  int paired_frames = 0;     // a pair resolved in it
  int keypoints_filled = 0;  // missed by the kept one, taken
  // A spike of the kept one's, its twin's place taken.
  int keypoints_corrected = 0;
  // Frames the other faced the camera (the dancer turned): the kept
  // one's face left out.
  int frames_turned = 0;
  int made_frames = 0;       // the kept one made from the other
  std::int64_t front_track = -1, back_track = -1;  // the pair most seen
};

// The twin of each keypoint of a layout (k -> flip(k)), empty for one
// it does not know: "coco_wholebody" (133), "coco" (17).
std::span<const int> mirror_twins(const std::string& skeleton,
                                  std::size_t keypoints);

class MirrorPoses {
public:
  MirrorPoses(std::span<const int> twins, MirrorOptions o = {});

  void push(MirrorFrame f);
  // Frames pushed and not yet popped.
  std::size_t pending() const { return _frames.size(); }
  // The oldest pending frame, resolved: its persons the record's, the
  // back readout of a pair left out, the front one filled.
  MirrorFrame pop();
  const MirrorStats& stats() const { return _stats; }

  // The 2-D affine map (a b c / d e f: x' = a x + b y + c) best taking
  // `from`'s keypoints onto `to`'s twins (`twin`: flip, else k to k) --
  // their rms residual over the target's spread, NaN where too few are
  // read in both. Exposed for the tests.
  struct Fit {
    std::array<double, 6> m{};
    double residual = 0;   // relative
    bool   twin = true;
    int    points = 0;
    bool   ok() const;
  };
  Fit fit(const MirrorPerson& from, const MirrorPerson& to,
          bool twin) const;
  // How well a map (its kind of twins) takes `from` onto `to`: the rms
  // residual over the target's spread, the farthest fifth left out (a
  // misread wrist); NaN where too few are read in both.
  double residual_of(const Fit& f, const MirrorPerson& from,
                     const MirrorPerson& to) const;
  // One map over several frames' readouts (from, to) at once.
  using Readouts = std::pair<const MirrorPerson*, const MirrorPerson*>;
  Fit fit(std::span<const Readouts> pairs, bool twin) const;

private:
  struct Pending {
    MirrorFrame frame;
    std::string note;
    // Per ordered pair of its persons (i -> j): the better map's fit.
    std::map<std::pair<int, int>, Fit> fits;
  };
  struct PairEvidence {
    int shared = 0, good = 0;
    int front_a = 0, front_b = 0;   // a's face clearly more seen; b's
    int twin_votes = 0, plain_votes = 0;
  };
  struct LastMap {
    Fit fit;          // back -> front
    int frame = -1;
  };
  float face_score(const MirrorPerson& p) const;
  std::optional<std::pair<std::int64_t, std::int64_t>>
  key_of(const MirrorPerson& a, const MirrorPerson& b) const;
  // `back` through the map onto the other's place, its twins swapped;
  // its head left out (a back view's is a guess) unless `head`.
  MirrorPerson mapped(const MirrorPerson& back, const Fit& f,
                      bool head) const;
  struct Around {
    const MirrorPerson* front_before = nullptr;
    const MirrorPerson* front_after = nullptr;
    const MirrorPerson* back_before = nullptr;
    const MirrorPerson* back_after = nullptr;
  };
  // Whether the frame was a TURN (the kept one's back to the camera).
  bool fuse(MirrorPerson& front, const MirrorPerson& back, const Fit& map,
            const Around& near);

  std::vector<int>    _twin;
  std::vector<int>    _face;
  // A HEAD's keypoints -- the nose, eyes, ears, the face's landmarks: a
  // back view's are guessed (a model puts a face on the back of the
  // head), so they neither fit a map nor fill the kept one.
  std::vector<bool>   _head;
  MirrorOptions       _o;
  std::deque<Pending> _frames;
  std::deque<MirrorFrame> _behind;   // the last `span` popped, as read
  std::map<std::pair<std::int64_t, std::int64_t>, PairEvidence> _pairs;
  std::map<std::pair<std::int64_t, std::int64_t>, LastMap> _last;
  int                 _popped = 0;
  MirrorStats         _stats;
  std::map<std::pair<std::int64_t, std::int64_t>, int> _seen;
};

}  // namespace valtz::plugin

#endif
