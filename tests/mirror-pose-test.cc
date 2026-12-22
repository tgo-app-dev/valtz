// The plugin's MIRROR POSES (valtz-vpipe mirror-pose.h, mirror-record.h):
// a dancer and their reflection read as one, the one facing the camera
// kept, the other mending it.

#include "testing.h"

#include "mirror-pose.h"
#include "mirror-record.h"

#include <cmath>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

using namespace valtz;
using namespace valtz::plugin;

namespace {

constexpr std::size_t kWhole = 133;

// A whole-body figure: each keypoint somewhere of its own in a 200 x 400
// box at (x0, y0), its face (0-4, 23-90) scored `face`, the rest `body`.
MirrorPerson
figure(std::int64_t track, float x0, float y0, float face, float body)
{
  MirrorPerson p;
  p.track = track;
  p.keypoints.resize(3 * kWhole);
  for (std::size_t k = 0; k < kWhole; ++k) {
    // Spread, not on a line: a golden-angle walk round the box.
    const double a = 2.39996 * static_cast<double>(k);
    const double r = std::sqrt(static_cast<double>(k + 1) / kWhole);
    p.keypoints[3 * k] = x0 + 100 + static_cast<float>(90 * r * std::cos(a));
    p.keypoints[3 * k + 1] =
        y0 + 200 + static_cast<float>(190 * r * std::sin(a));
    const bool face_k = k < 5 || (k >= 23 && k < 91);
    p.keypoints[3 * k + 2] = face_k ? face : body;
  }
  p.box = {x0, y0, x0 + 200, y0 + 400};
  return p;
}

// Its REFLECTION in a mirror: each keypoint where the figure's twin is,
// mirrored about x = axis and a little smaller (further away) -- what a
// pose model reads of the reflection: a figure whose left is the real
// one's right.
MirrorPerson
reflection(const MirrorPerson& f, std::span<const int> twins,
           std::int64_t track, float axis, float face, float body)
{
  MirrorPerson p = f;
  p.track = track;
  for (std::size_t k = 0; k < kWhole; ++k) {
    const std::size_t m = static_cast<std::size_t>(twins[k]);
    const float x = f.keypoints[3 * m], y = f.keypoints[3 * m + 1];
    p.keypoints[3 * k] = axis - 0.8F * (x - axis);
    p.keypoints[3 * k + 1] = 300 + 0.8F * (y - 300);
    const bool face_k = k < 5 || (k >= 23 && k < 91);
    p.keypoints[3 * k + 2] = face_k ? face : body;
  }
  p.box = {axis - 0.8F * (f.box[2] - axis), 300 + 0.8F * (f.box[1] - 300),
           axis - 0.8F * (f.box[0] - axis), 300 + 0.8F * (f.box[3] - 300)};
  return p;
}

const MirrorPerson*
of_track(const MirrorFrame& f, std::int64_t t)
{
  for (const auto& p : f.persons) {
    if (p.track == t) { return &p; }
  }
  return nullptr;
}

// A clip: the dancer facing the camera (track 2, drifting right) and its
// reflection (track 1) on the left, the reflection read from the back
// (a face guessed: scored lower).
struct Clip {
  std::vector<MirrorFrame> frames;
};

Clip
dance(std::span<const int> twins, int n, bool tracked = true)
{
  Clip c;
  for (int i = 0; i < n; ++i) {
    MirrorFrame f;
    MirrorPerson front = figure(tracked ? 2 : -1, 300 + 2.0F * i, 100,
                                9, 8);
    MirrorPerson back = reflection(front, twins, tracked ? 1 : -1, 250,
                                   5, 8);
    back.index = 0;
    front.index = 1;
    f.persons = {back, front};
    c.frames.push_back(std::move(f));
  }
  return c;
}

std::vector<MirrorFrame>
run(std::vector<MirrorFrame> frames, MirrorOptions o = {})
{
  MirrorPoses m(mirror_twins("coco_wholebody", kWhole), o);
  for (auto& f : frames) { m.push(f); }
  std::vector<MirrorFrame> out;
  while (m.pending()) { out.push_back(m.pop()); }
  return out;
}

}  // namespace

TEST(mirror_pose, a_layouts_twins_are_its_left_and_right_swapped)
{
  for (auto [name, n] : {std::pair{"coco_wholebody", kWhole},
                         std::pair{"coco", std::size_t{17}}}) {
    const auto t = mirror_twins(name, n);
    CHECK((t.size()) == (n));
    for (std::size_t k = 0; k < t.size(); ++k) {
      // An involution: a twin's twin is itself.
      CHECK((t[static_cast<std::size_t>(t[k])]) == (static_cast<int>(k)));
    }
    CHECK((t[0]) == (0));   // the nose its own
    CHECK((t[1]) == (2));   // the left eye the right's
    CHECK((t[9]) == (10));  // the left wrist the right's
  }
  // Whole-body's hands and feet: the left hand's root is the right's.
  const auto w = mirror_twins("coco_wholebody", kWhole);
  CHECK((w[91]) == (112));
  CHECK((w[17]) == (20));
  // Goliath's (Sapiens 2's 308): Sapiens' own flip table.
  const auto g = mirror_twins("goliath", 308);
  REQUIRE(g.size() == 308u);
  for (std::size_t k = 0; k < g.size(); ++k) {
    CHECK((g[static_cast<std::size_t>(g[k])]) == (static_cast<int>(k)));
  }
  CHECK((g[0]) == (0));     // the nose
  CHECK((g[1]) == (2));     // the eyes
  CHECK((g[5]) == (6));     // the shoulders
  CHECK((g[9]) == (10));    // the hips (Goliath's 9, 10)
  CHECK((g[21]) == (42));   // the right thumb's tip the left's
  CHECK((g[41]) == (62));   // the wrists
  CHECK((g[69]) == (69));   // the neck its own
  // A layout not known, or the wrong count: none.
  CHECK(mirror_twins("goliath", 133).empty());
  CHECK(mirror_twins("coco_wholebody", 17).empty());
}

TEST(mirror_pose, a_reflection_maps_onto_its_figure_by_the_twins)
{
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  MirrorPoses m(twins);
  const MirrorPerson front = figure(2, 300, 100, 9, 8);
  const MirrorPerson back = reflection(front, twins, 1, 250, 5, 8);
  const auto t = m.fit(back, front, true);
  const auto u = m.fit(back, front, false);
  REQUIRE(t.ok());
  CHECK(t.residual < 1e-3);
  // Not swapped, the same points fit far worse.
  CHECK(!u.ok() || u.residual > 0.1);
  // The map: x' = axis - 0.8 (x - axis) undone -- a reflection's scale
  // is negative along x, positive along y.
  CHECK(t.m[0] < 0);
  CHECK(t.m[4] > 0);
  // Too few read in both: none.
  MirrorPerson thin = back;
  for (std::size_t k = 0; k < kWhole; ++k) {
    if (k > 8) { thin.keypoints[3 * k + 2] = 0; }
  }
  CHECK(!(m.fit(thin, front, true).ok()));
}

TEST(mirror_pose, the_figure_facing_the_camera_is_kept)
{
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  const auto out = run(dance(twins, 30).frames);
  REQUIRE((out.size()) == (30u));
  for (const auto& f : out) {
    REQUIRE((f.persons.size()) == (1u));
    CHECK((f.persons[0].track) == (2));
    CHECK((f.persons[0].index) == (1));
  }
  MirrorPoses m(twins);
  for (auto& f : dance(twins, 30).frames) { m.push(f); }
  while (m.pending()) { m.pop(); }
  CHECK((m.stats().front_track) == (2));
  CHECK((m.stats().back_track) == (1));
  CHECK((m.stats().paired_frames) == (30));
  // Facing the other way round -- the reflection facing the camera, the
  // dancer's back to it: the reflection kept.
  auto turned = dance(twins, 30).frames;
  for (auto& f : turned) {
    for (std::size_t k = 0; k < kWhole; ++k) {
      if (k < 5 || (k >= 23 && k < 91)) {
        std::swap(f.persons[0].keypoints[3 * k + 2],
                  f.persons[1].keypoints[3 * k + 2]);
      }
    }
  }
  for (const auto& f : run(turned)) {
    REQUIRE((f.persons.size()) == (1u));
    CHECK((f.persons[0].track) == (1));
  }
}

TEST(mirror_pose, two_dancers_unlike_are_both_kept)
{
  // Two figures, the second not the first's reflection (its own pose):
  // no pair, both kept as read.
  auto frames = dance(mirror_twins("coco_wholebody", kWhole), 20).frames;
  for (auto& f : frames) {
    MirrorPerson& other = f.persons[0];
    for (std::size_t k = 0; k < kWhole; ++k) {
      // A pose of its own: each point moved by a pattern its own.
      other.keypoints[3 * k] += static_cast<float>(
          60 * std::sin(1.7 * static_cast<double>(k)));
      other.keypoints[3 * k + 1] += static_cast<float>(
          80 * std::cos(2.3 * static_cast<double>(k)));
    }
  }
  for (const auto& f : run(frames)) {
    CHECK((f.persons.size()) == (2u));
    for (const auto& p : f.persons) { CHECK(!(p.changed)); }
  }
}

TEST(mirror_pose, a_keypoint_missed_is_taken_from_the_reflection)
{
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  auto frames = dance(twins, 20).frames;
  // Frame 10: the kept figure's left wrist (9) hidden, read nowhere near.
  MirrorPerson& f10 = frames[10].persons[1];
  const float wx = f10.keypoints[27], wy = f10.keypoints[28];
  f10.keypoints[27] = 0;
  f10.keypoints[28] = 0;
  f10.keypoints[29] = 0.05F;
  const auto out = run(frames);
  const MirrorPerson* kept = of_track(out[10], 2);
  REQUIRE(kept != nullptr);
  CHECK(kept->changed);
  CHECK(std::fabs((kept->keypoints[27]) - (wx)) <= (0.5));
  CHECK(std::fabs((kept->keypoints[28]) - (wy)) <= (0.5));
  CHECK(kept->keypoints[29] >= 0.3F);
  // Its other frames as read.
  CHECK(!(of_track(out[9], 2)->changed));
}

TEST(mirror_pose, a_hand_taken_out_stays_out)
{
  // Frame 10: the kept figure's left hand (91-111) taken out by the tidy
  // stage -- every score 0 -- and one point of its right hand missed.
  // The missed point is filled; the hand taken out is not.
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  auto frames = dance(twins, 20).frames;
  MirrorPerson& f10 = frames[10].persons[1];
  for (std::size_t k = 91; k < 112; ++k) { f10.keypoints[3 * k + 2] = 0; }
  f10.keypoints[3 * 120 + 2] = 0;
  const auto out = run(frames);
  const MirrorPerson* kept = of_track(out[10], 2);
  REQUIRE(kept != nullptr);
  for (std::size_t k = 91; k < 112; ++k) {
    CHECK(kept->keypoints[3 * k + 2] == 0.0F);
  }
  CHECK(kept->keypoints[3 * 120 + 2] >= 0.3F);
}

TEST(mirror_pose, a_hand_not_read_whole_stays_as_read)
{
  // Frame 10: the kept figure's right hand (112-132) missing six points
  // of 21 -- a hidden hand -- and its left (91-111) missing five: past
  // five, nothing of it filled; five or fewer, its missed points are.
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  auto frames = dance(twins, 20).frames;
  MirrorPerson& f10 = frames[10].persons[1];
  for (std::size_t k = 112; k < 118; ++k) { f10.keypoints[3 * k + 2] = 0.1F; }
  for (std::size_t k = 91; k < 96; ++k) { f10.keypoints[3 * k + 2] = 0.1F; }
  const auto out = run(frames);
  const MirrorPerson* kept = of_track(out[10], 2);
  REQUIRE(kept != nullptr);
  for (std::size_t k = 112; k < 118; ++k) {
    CHECK(kept->keypoints[3 * k + 2] < 0.3F);
  }
  for (std::size_t k = 91; k < 96; ++k) {
    CHECK(kept->keypoints[3 * k + 2] >= 0.3F);
  }
}

TEST(mirror_pose, a_spike_is_taken_back_to_the_reflections_reading)
{
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  auto frames = dance(twins, 20).frames;
  // Frame 10: the kept figure's right wrist (10) read 120 px away, as
  // sure as ever -- on the other figure's hand.
  MirrorPerson& f10 = frames[10].persons[1];
  const float wx = f10.keypoints[30], wy = f10.keypoints[31];
  f10.keypoints[30] -= 120;
  const auto out = run(frames);
  const MirrorPerson* kept = of_track(out[10], 2);
  CHECK(std::fabs((kept->keypoints[30]) - (wx)) <= (0.5));
  CHECK(std::fabs((kept->keypoints[31]) - (wy)) <= (0.5));
  // A step the reflection makes too (the dancer moved) is the dancer's:
  // left as read.
  auto moved = dance(twins, 20).frames;
  moved[10].persons[1].keypoints[30] -= 120;
  {
    // The reflection's twin of 10 is 9: it moves alike, mirrored.
    MirrorPerson& b = moved[10].persons[0];
    b.keypoints[27] = 250 - 0.8F * (moved[10].persons[1].keypoints[30] -
                                    250);
  }
  const auto out2 = run(moved);
  CHECK(std::fabs(of_track(out2[10], 2)->keypoints[30] - (wx - 120)) <=
        0.5);
}

TEST(mirror_pose, a_turn_leaves_the_figures_face_out)
{
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  auto frames = dance(twins, 30).frames;
  // Frames 12-15 the dancer turned: the reflection faces the camera, the
  // dancer's back to it (a face guessed on the back of its head).
  for (int i = 12; i < 16; ++i) {
    for (std::size_t k = 0; k < kWhole; ++k) {
      if (k < 5 || (k >= 23 && k < 91)) {
        frames[i].persons[0].keypoints[3 * k + 2] = 9;
        frames[i].persons[1].keypoints[3 * k + 2] = 4;
      }
    }
  }
  MirrorPoses m(twins);
  for (auto& f : frames) { m.push(f); }
  std::vector<MirrorFrame> out;
  while (m.pending()) { out.push_back(m.pop()); }
  CHECK(m.stats().frames_turned == 4);
  // Still the dancer kept (most of the clip it faces the camera).
  const MirrorPerson* k13 = of_track(out[13], 2);
  REQUIRE(k13 != nullptr);
  CHECK(k13->changed);
  // Its body as read.
  const MirrorPerson& read = frames[13].persons[1];
  for (int k : {5, 9, 13, 16}) {
    CHECK(std::fabs(k13->keypoints[3 * k] - read.keypoints[3 * k]) <= 0.5);
  }
  // No face: turned away it shows none.
  for (int k : {0, 1, 2, 30, 60}) {
    CHECK((k13->keypoints[3 * k + 2]) == (0.0F));
  }
  // Before the turn its face as read.
  CHECK((of_track(out[5], 2)->keypoints[2]) == (9.0F));
}

TEST(mirror_pose, a_frame_without_the_figure_is_made_from_its_reflection)
{
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  auto frames = dance(twins, 20).frames;
  const MirrorPerson was = frames[10].persons[1];
  frames[10].persons.pop_back();  // the dancer not read at all
  MirrorPoses m(twins);
  for (auto& f : frames) { m.push(f); }
  std::vector<MirrorFrame> out;
  while (m.pending()) { out.push_back(m.pop()); }
  CHECK((m.stats().made_frames) == (1));
  REQUIRE((out[10].persons.size()) == (1u));
  const MirrorPerson& made = out[10].persons[0];
  CHECK((made.track) == (2));
  CHECK((made.index) == (0));   // in the reflection's place
  CHECK(made.changed);
  // Its body where the dancer was (the map a frame old; the dancer
  // drifts 2 px a frame).
  CHECK(std::fabs((made.keypoints[27]) - (was.keypoints[27])) <= (3));
  // A back view's head is a guess: not drawn.
  CHECK((made.keypoints[2]) == (0.0F));
  // Too long without it (past hold_frames): nothing made.
  auto gone = dance(twins, 40).frames;
  for (int i = 10; i < 40; ++i) { gone[i].persons.pop_back(); }
  MirrorOptions o;
  o.hold_frames = 5;
  const auto out2 = run(gone, o);
  CHECK((out2[12].persons.size()) == (1u));
  CHECK((out2[12].persons[0].track) == (2));
  CHECK((out2[30].persons.size()) == (1u));
  CHECK((out2[30].persons[0].track) == (1));
}

TEST(mirror_pose, untracked_figures_pair_by_the_frame_alone)
{
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  for (const auto& f : run(dance(twins, 10, false).frames)) {
    REQUIRE((f.persons.size()) == (1u));
    CHECK((f.persons[0].index) == (1));
  }
}

TEST(mirror_pose, a_record_is_read_and_rewritten)
{
  using vpipe::FlexData;
  FlexData rec = FlexData::make_object();
  auto o = rec.as_object();
  o.insert_or_assign("skeleton", FlexData::make_string("coco"));
  o.insert_or_assign("keypoint_count", FlexData::make_int(17));
  o.insert_or_assign("frame_width", FlexData::make_int(640));
  FlexData persons = FlexData::make_array();
  auto pa = persons.as_array();
  for (int t : {4, 7}) {
    FlexData p = FlexData::make_object();
    auto po = p.as_object();
    po.insert_or_assign("x1", FlexData::make_real(10.0 * t));
    po.insert_or_assign("y1", FlexData::make_real(1));
    po.insert_or_assign("x2", FlexData::make_real(2));
    po.insert_or_assign("y2", FlexData::make_real(3));
    po.insert_or_assign("track_id", FlexData::make_int(t));
    po.insert_or_assign("mine", FlexData::make_string("kept"));
    FlexData kp = FlexData::make_array();
    auto kv = kp.as_array();
    for (int k = 0; k < 51; ++k) { kv.push_back(FlexData::make_real(k)); }
    po.insert_or_assign("keypoints", std::move(kp));
    pa.push_back(std::move(p));
  }
  o.insert_or_assign("persons", std::move(persons));

  std::string skeleton;
  std::size_t count = 0;
  MirrorFrame f = mirror_frame_of(rec, &skeleton, &count);
  CHECK((skeleton) == ("coco"));
  CHECK((count) == (17u));
  REQUIRE((f.persons.size()) == (2u));
  CHECK((f.persons[1].track) == (7));
  CHECK((f.persons[1].index) == (1));
  CHECK((f.persons[0].box[0]) == (40.0F));
  CHECK((f.persons[1].count()) == (17u));
  CHECK((f.persons[1].keypoints[50]) == (50.0F));

  // The second kept, changed; the first gone.
  MirrorFrame kept;
  kept.persons = {f.persons[1]};
  kept.persons[0].keypoints[0] = 99;
  kept.persons[0].keypoints[2] = 3;
  kept.persons[0].box = {5, 6, 7, 8};
  kept.persons[0].changed = true;
  mirror_rewrite(rec, kept);
  const FlexData out = rec.as_object().at("persons");
  REQUIRE((out.as_array().size()) == (1u));
  const FlexData p = out.as_array().at(0);
  auto po = p.as_object();
  CHECK((po.at("track_id").as_int()) == (7));
  CHECK((std::string(po.at("mine").as_string())) == ("kept"));
  CHECK(std::fabs((po.at("x1").as_real()) - (5)) <= (1e-6));
  const FlexData kp = po.at("keypoints");
  CHECK(std::fabs((kp.as_array().at(0).as_real()) - (99)) <= (1e-6));
  CHECK(po.at("score").as_real() > 0);
  // The record's own keys untouched.
  CHECK((rec.as_object().at("frame_width").as_int()) == (640));
}

TEST(mirror_pose, a_reflection_read_badly_mends_nothing)
{
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  // Frame 10: the reflection's body read anyhow (its own pattern), the
  // dancer's left wrist missed -- no map takes the one onto the other,
  // so nothing is taken from it.
  auto frames = dance(twins, 20).frames;
  MirrorPerson& b = frames[10].persons[0];
  for (std::size_t k = 0; k < kWhole; ++k) {
    b.keypoints[3 * k] += static_cast<float>(
        70 * std::sin(1.7 * static_cast<double>(k)));
    b.keypoints[3 * k + 1] += static_cast<float>(
        90 * std::cos(2.3 * static_cast<double>(k)));
  }
  frames[10].persons[1].keypoints[29] = 0.05F;
  const auto out = run(frames);
  const MirrorPerson* kept = of_track(out[10], 2);
  REQUIRE(kept != nullptr);
  CHECK(!kept->changed);
  CHECK(kept->keypoints[29] < 0.1F);
}

TEST(mirror_pose, one_wild_point_does_not_spoil_the_map)
{
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  // Every frame the reflection's left ankle (15) and knee (13) read far
  // off: the farthest fifth is left out of the residual, so the pair
  // still mends -- frame 10's missed wrist filled.
  auto frames = dance(twins, 20).frames;
  for (auto& f : frames) {
    for (int k : {13, 15, 17, 18, 19}) {
      f.persons[0].keypoints[3 * k] += 900;
      f.persons[0].keypoints[3 * k + 1] -= 700;
    }
  }
  frames[10].persons[1].keypoints[29] = 0.05F;
  const auto out = run(frames);
  const MirrorPerson* kept = of_track(out[10], 2);
  REQUIRE(kept != nullptr);
  CHECK(kept->changed);
  CHECK(kept->keypoints[29] >= 0.3F);
}

TEST(mirror_pose, a_spike_its_twin_does_not_explain_stays)
{
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  // The reflection's twin of the right wrist (its 9) read steadily
  // 150 px off: it stays with its neighbours, but not where the dancer's
  // wrist was -- a spike of the dancer's is not taken there.
  auto frames = dance(twins, 20).frames;
  for (auto& f : frames) { f.persons[0].keypoints[27] += 150; }
  MirrorPerson& f10 = frames[10].persons[1];
  const float spiked = f10.keypoints[30] - 120;
  f10.keypoints[30] = spiked;
  const auto out = run(frames);
  CHECK(std::fabs(of_track(out[10], 2)->keypoints[30] - spiked) <= 0.5);
}

TEST(mirror_pose, a_keypoint_far_less_sure_than_its_others_is_missed)
{
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  // Frame 10's left wrist read somewhere, past the drawing's 0.3 but a
  // fifth as sure as the rest (RTMW's scale: its others ~8): missed.
  auto frames = dance(twins, 20).frames;
  MirrorPerson& f10 = frames[10].persons[1];
  const float wx = f10.keypoints[27];
  f10.keypoints[27] += 20;  // too small a step to be a spike
  f10.keypoints[29] = 1.5F;
  const auto out = run(frames);
  CHECK(std::fabs(of_track(out[10], 2)->keypoints[27] - wx) <= 0.5);
  // As sure as the rest: its own reading stands (no spike either way:
  // a step this small).
  auto sure = dance(twins, 20).frames;
  sure[10].persons[1].keypoints[27] += 10;
  const auto out2 = run(sure);
  CHECK(std::fabs(of_track(out2[10], 2)->keypoints[27] - (wx + 10)) <= 0.5);
}

TEST(mirror_pose, a_twin_unsteady_itself_mends_no_spike)
{
  const auto twins = mirror_twins("coco_wholebody", kWhole);
  // The dancer's right wrist spikes at frame 10; the reflection's twin
  // (its 9) is where the wrist should be at 10 but 100 px off at 9 and
  // 11: no steadier than the dancer's -- not taken.
  auto frames = dance(twins, 20).frames;
  MirrorPerson& f10 = frames[10].persons[1];
  const float spiked = f10.keypoints[30] - 120;
  f10.keypoints[30] = spiked;
  frames[9].persons[0].keypoints[28] += 100;
  frames[11].persons[0].keypoints[28] += 100;
  const auto out = run(frames);
  CHECK(std::fabs(of_track(out[10], 2)->keypoints[30] - spiked) <= 0.5);
}

namespace {

constexpr std::size_t kGoliath = 308;

// A Goliath readout (Sapiens 2's 308): each keypoint somewhere of its
// own in a 200 x 400 box at (x0, y0), its head (0-4, 70-307) scored
// `face`, the rest `body`; and its reflection as `reflection` makes one,
// through Goliath's twins.
bool
goliath_head(std::size_t k)
{
  return k < 5 || k >= 70;
}

std::vector<MirrorFrame>
goliath_dance(int n, float front_face, float back_face)
{
  const auto twins = mirror_twins("goliath", kGoliath);
  std::vector<MirrorFrame> out;
  for (int i = 0; i < n; ++i) {
    MirrorPerson front;
    front.track = 2;
    front.keypoints.resize(3 * kGoliath);
    for (std::size_t k = 0; k < kGoliath; ++k) {
      const double a = 2.39996 * static_cast<double>(k);
      const double r = std::sqrt(static_cast<double>(k + 1) / kGoliath);
      front.keypoints[3 * k] =
          300 + 2.0F * static_cast<float>(i) +
          100 + static_cast<float>(90 * r * std::cos(a));
      front.keypoints[3 * k + 1] =
          300 + static_cast<float>(190 * r * std::sin(a));
      front.keypoints[3 * k + 2] = goliath_head(k) ? front_face : 0.8F;
    }
    front.box = {300 + 2.0F * static_cast<float>(i), 100,
                 500 + 2.0F * static_cast<float>(i), 500};
    MirrorPerson back = front;
    back.track = 1;
    for (std::size_t k = 0; k < kGoliath; ++k) {
      const std::size_t m = static_cast<std::size_t>(twins[k]);
      back.keypoints[3 * k] = 250 - 0.8F * (front.keypoints[3 * m] - 250);
      back.keypoints[3 * k + 1] =
          300 + 0.8F * (front.keypoints[3 * m + 1] - 300);
      back.keypoints[3 * k + 2] = goliath_head(k) ? back_face : 0.8F;
    }
    back.index = 0;
    front.index = 1;
    MirrorFrame f;
    f.persons = {back, front};
    out.push_back(std::move(f));
  }
  return out;
}

std::vector<MirrorFrame>
goliath_run(std::vector<MirrorFrame> frames)
{
  MirrorPoses m(mirror_twins("goliath", kGoliath));
  for (auto& f : frames) { m.push(f); }
  std::vector<MirrorFrame> out;
  while (m.pending()) { out.push_back(m.pop()); }
  return out;
}

}  // namespace

TEST(mirror_pose, a_goliath_dancer_and_their_reflection)
{
  // Sapiens 2's layout: paired through Goliath's twins, the one whose
  // FACE is seen more kept -- either way round.
  auto out = goliath_run(goliath_dance(20, 0.9F, 0.5F));
  REQUIRE(out.size() == 20u);
  for (const auto& f : out) {
    REQUIRE(f.persons.size() == 1u);
    CHECK(f.persons[0].track == 2);
  }
  out = goliath_run(goliath_dance(20, 0.5F, 0.9F));
  CHECK(out[10].persons.size() == 1u && out[10].persons[0].track == 1);
  // Told over the face's landmarks, not one of them: the two alike on
  // its last (307, a pupil's) and on the ears' (a back view shows its
  // ears), the dancer's face clearly the more seen elsewhere -- kept.
  auto alike = goliath_dance(20, 0.9F, 0.5F);
  for (auto& f : alike) {
    for (auto& p : f.persons) {
      p.keypoints[3 * 307 + 2] = 0.7F;
      for (std::size_t k = 3; k < 5; ++k) { p.keypoints[3 * k + 2] = 0.9F; }
    }
  }
  out = goliath_run(std::move(alike));
  CHECK(out[10].persons.size() == 1u && out[10].persons[0].track == 2);

  // Frame 10, the kept one's: a face landmark missed (150, a lash line's)
  // stays as read -- a back view's head is a guess -- a body point
  // missed (7, the left elbow) is filled; its left hand (42-62) missing
  // six of its points stays as read, its right (21-41) missing three is
  // filled.
  auto frames = goliath_dance(20, 0.9F, 0.5F);
  MirrorPerson& f10 = frames[10].persons[1];
  f10.keypoints[3 * 150 + 2] = 0.05F;
  f10.keypoints[3 * 7 + 2] = 0.05F;
  for (std::size_t k = 42; k < 48; ++k) { f10.keypoints[3 * k + 2] = 0.05F; }
  for (std::size_t k = 21; k < 24; ++k) { f10.keypoints[3 * k + 2] = 0.05F; }
  out = goliath_run(std::move(frames));
  const MirrorPerson* kept = of_track(out[10], 2);
  REQUIRE(kept != nullptr);
  CHECK(kept->keypoints[3 * 150 + 2] < 0.3F);
  CHECK(kept->keypoints[3 * 7 + 2] >= 0.3F);
  for (std::size_t k = 42; k < 48; ++k) {
    CHECK(kept->keypoints[3 * k + 2] < 0.3F);
  }
  for (std::size_t k = 21; k < 24; ++k) {
    CHECK(kept->keypoints[3 * k + 2] >= 0.3F);
  }
}
