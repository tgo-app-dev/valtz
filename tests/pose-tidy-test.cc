// The plugin's POSE TIDY (valtz-vpipe pose-tidy.h): every pose guide's
// scores on one scale, a sprawled hand -- a hidden one guessed -- out.

#include "testing.h"

#include "pose-tidy.h"

#include <cmath>
#include <cstddef>
#include <string>

using namespace valtz;
using namespace valtz::plugin;

namespace {

// A person of `n` keypoints: its body (the first `body`) spread over a
// 100 x 400 box at (100, 100), scored `s`; every other point at
// (150, 300), scored `s`.
MirrorPerson
person(std::size_t n, std::size_t body, float s)
{
  MirrorPerson p;
  p.keypoints.assign(3 * n, 0);
  for (std::size_t k = 0; k < n; ++k) {
    const float t = k < body ? static_cast<float>(k) /
                                   static_cast<float>(body - 1)
                             : 0.5F;
    p.keypoints[3 * k] = 100 + 100 * t;
    p.keypoints[3 * k + 1] = 100 + 400 * t;
    p.keypoints[3 * k + 2] = s;
  }
  return p;
}

// Hand `from`'s 21 points spread over `side` pixels about (150, 300),
// scored `s`.
void
hand(MirrorPerson& p, std::size_t from, float side, float s)
{
  for (std::size_t i = 0; i < 21; ++i) {
    const float t = static_cast<float>(i) / 20.0F;
    p.keypoints[3 * (from + i)] = 150 + side * (t - 0.5F);
    p.keypoints[3 * (from + i) + 1] = 300 + side * (0.5F - t);
    p.keypoints[3 * (from + i) + 2] = s;
  }
}

float
hand_score(const MirrorPerson& p, std::size_t from)
{
  float s = 0;
  for (std::size_t i = from; i < from + 21; ++i) {
    s += p.keypoints[3 * i + 2];
  }
  return s;
}

}  // namespace

TEST(pose_tidy, scores_are_put_on_one_scale)
{
  // RTMW's raw peaks (~0...10) by its factor, clamped to 1.
  MirrorFrame f;
  f.persons.push_back(person(133, 17, 8.0F));
  f.persons[0].keypoints[2] = 12.0F;
  f.persons[0].keypoints[5] = -1.0F;
  tidy_poses(f, "coco_wholebody", 133, {.score_scale = 0.1F});
  const auto& k = f.persons[0].keypoints;
  CHECK(std::abs(k[2] - 1.0F) < 1e-6F);
  CHECK(k[5] == 0.0F);
  CHECK(std::abs(k[8] - 0.8F) < 1e-6F);
  CHECK(std::abs(k[3 * 132 + 2] - 0.8F) < 1e-6F);
  CHECK(f.persons[0].changed);
  // Sapiens' 0...1: left as read, nothing rewritten.
  MirrorFrame g;
  g.persons.push_back(person(17, 17, 0.7F));
  tidy_poses(g, "coco", 17, {});
  CHECK(g.persons[0].keypoints[2] == 0.7F);
  CHECK(!g.persons[0].changed);
}

TEST(pose_tidy, a_sprawled_hand_is_taken_out)
{
  // The body 400 tall: a hand spans ~40. Left (91) sprawled over 120
  // (0.3), strong; right (112) seen, 30.
  MirrorFrame f;
  f.persons.push_back(person(133, 17, 0.8F));
  hand(f.persons[0], 91, 120, 0.8F);
  hand(f.persons[0], 112, 30, 0.8F);
  const TidyCount c = tidy_poses(f, "coco_wholebody", 133, {});
  CHECK(c.hands_dropped == 1);
  CHECK(hand_score(f.persons[0], 91) == 0.0F);
  CHECK(hand_score(f.persons[0], 112) > 0.0F);
  // Its places kept: only its scores go.
  CHECK(std::abs(f.persons[0].keypoints[3 * 91] - 90.0F) < 1e-4F);
  CHECK(f.persons[0].changed);
}

TEST(pose_tidy, a_weak_hand_is_taken_out_sooner)
{
  // Spread over 68 (0.17 of the body): kept while sure, taken out when
  // weak (under half the body's median score).
  MirrorFrame f;
  f.persons.push_back(person(133, 17, 0.8F));
  hand(f.persons[0], 91, 68, 0.6F);
  hand(f.persons[0], 112, 68, 0.3F);
  tidy_poses(f, "coco_wholebody", 133, {});
  CHECK(hand_score(f.persons[0], 91) > 0.0F);
  CHECK(hand_score(f.persons[0], 112) == 0.0F);
  // Under the weak bar's spread, a weak hand is a hand: drawn as read.
  MirrorFrame g;
  g.persons.push_back(person(133, 17, 0.8F));
  hand(g.persons[0], 91, 40, 0.2F);
  tidy_poses(g, "coco_wholebody", 133, {});
  CHECK(hand_score(g.persons[0], 91) > 0.0F);
  CHECK(!g.persons[0].changed);
  // Weak by the BODY's own scores: a figure read at 0.4 throughout, its
  // hand at 0.3, is not weak (0.3 > half of 0.4).
  MirrorFrame w;
  w.persons.push_back(person(133, 17, 0.4F));
  hand(w.persons[0], 91, 68, 0.3F);
  tidy_poses(w, "coco_wholebody", 133, {});
  CHECK(hand_score(w.persons[0], 91) > 0.0F);
}

TEST(pose_tidy, the_bodys_extent_is_what_is_read_of_it)
{
  // A knee guessed far off (score 0.1) stretches nothing: the body stays
  // 400 tall, and a hand over 120 is sprawled.
  MirrorFrame f;
  f.persons.push_back(person(133, 17, 0.8F));
  f.persons[0].keypoints[3 * 13] = 2000;
  f.persons[0].keypoints[3 * 13 + 1] = 2000;
  f.persons[0].keypoints[3 * 13 + 2] = 0.1F;
  hand(f.persons[0], 91, 120, 0.8F);
  CHECK(tidy_poses(f, "coco_wholebody", 133, {}).hands_dropped == 1);
  // A hand never read (every score 0) is not counted taken out, however
  // its unread places lie.
  MirrorFrame z;
  z.persons.push_back(person(133, 17, 0.8F));
  hand(z.persons[0], 91, 300, 0.0F);
  CHECK(tidy_poses(z, "coco_wholebody", 133, {}).hands_dropped == 0);
  CHECK(!z.persons[0].changed);
  // A person shorter than its layout: its scores scaled, nothing read
  // past its end.
  MirrorFrame s;
  s.persons.push_back(person(17, 17, 8.0F));
  CHECK(tidy_poses(s, "coco_wholebody", 133, {.score_scale = 0.1F})
            .hands_dropped == 0);
  CHECK(std::abs(s.persons[0].keypoints[2] - 0.8F) < 1e-6F);
}

TEST(pose_tidy, goliaths_hands_and_a_body_unseen)
{
  // Goliath's hands lie at 21 and 42, its body the first 21.
  MirrorFrame f;
  f.persons.push_back(person(308, 21, 0.8F));
  hand(f.persons[0], 21, 30, 0.8F);
  hand(f.persons[0], 42, 150, 0.8F);
  CHECK(tidy_poses(f, "goliath", 308, {}).hands_dropped == 1);
  CHECK(hand_score(f.persons[0], 21) > 0.0F);
  CHECK(hand_score(f.persons[0], 42) == 0.0F);
  // A layout without hands, a record of another size, a body not read:
  // nothing taken out.
  MirrorFrame c;
  c.persons.push_back(person(133, 17, 0.8F));
  hand(c.persons[0], 91, 150, 0.8F);
  CHECK(tidy_poses(c, "coco_wholebody", 17, {}).hands_dropped == 0);
  MirrorFrame z;
  z.persons.push_back(person(133, 17, 0.0F));
  hand(z.persons[0], 91, 150, 0.8F);
  CHECK(tidy_poses(z, "coco_wholebody", 133, {}).hands_dropped == 0);
}
