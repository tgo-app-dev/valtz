#include "pose-tidy.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace valtz::plugin {

namespace {

// A layout's body (its first keypoints, feet with them) and its two
// hands, 21 points each.
struct Layout {
  std::size_t body = 0;
  std::size_t hands[2] = {0, 0};
  bool        has_hands = false;
};

Layout
layout_of(const std::string& skeleton, std::size_t keypoints)
{
  if (skeleton == "coco_wholebody" && keypoints == 133) {
    return {17, {91, 112}, true};
  }
  if (skeleton == "goliath" && keypoints == 308) {
    return {21, {21, 42}, true};
  }
  return {};
}

float
median(std::vector<float> v)
{
  if (v.empty()) { return 0; }
  const auto mid = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
  std::nth_element(v.begin(), mid, v.end());
  return *mid;
}

// Taken out where it sprawls; whether it was.
bool
tidy_hand(MirrorPerson& p, std::size_t from, float body, float median_score,
          const TidyOptions& o)
{
  auto& k = p.keypoints;
  float x0 = INFINITY, x1 = -INFINITY, y0 = INFINITY, y1 = -INFINITY;
  float sum = 0;
  for (std::size_t i = from; i < from + 21; ++i) {
    x0 = std::min(x0, k[3 * i]);
    x1 = std::max(x1, k[3 * i]);
    y0 = std::min(y0, k[3 * i + 1]);
    y1 = std::max(y1, k[3 * i + 1]);
    sum += k[3 * i + 2];
  }
  if (sum <= 0) { return false; }   // nothing of it read
  const float spread = std::max(x1 - x0, y1 - y0) / body;
  const bool weak = sum / 21 < o.weak_share * median_score;
  if (spread <= o.spread && (spread <= o.weak_spread || !weak)) {
    return false;
  }
  for (std::size_t i = from; i < from + 21; ++i) { k[3 * i + 2] = 0; }
  return true;
}

}  // namespace

TidyCount
tidy_poses(MirrorFrame& f, const std::string& skeleton,
           std::size_t keypoints, const TidyOptions& o)
{
  TidyCount c;
  const Layout lay = layout_of(skeleton, keypoints);
  const bool scale = o.score_scale != 1.0F;
  for (auto& p : f.persons) {
    auto& k = p.keypoints;
    if (scale) {
      for (std::size_t i = 2; i < k.size(); i += 3) {
        k[i] = std::clamp(k[i] * o.score_scale, 0.0F, 1.0F);
      }
      p.changed = true;
    }
    if (!lay.has_hands || p.count() != keypoints) { continue; }
    // The body's extent, by its points read at half its median score or
    // more (a guessed knee does not stretch it).
    std::vector<float> scores;
    for (std::size_t i = 0; i < lay.body; ++i) {
      scores.push_back(k[3 * i + 2]);
    }
    const float med = median(scores);
    if (med <= 0) { continue; }
    float x0 = INFINITY, x1 = -INFINITY, y0 = INFINITY, y1 = -INFINITY;
    for (std::size_t i = 0; i < lay.body; ++i) {
      if (k[3 * i + 2] < 0.5F * med) { continue; }
      x0 = std::min(x0, k[3 * i]);
      x1 = std::max(x1, k[3 * i]);
      y0 = std::min(y0, k[3 * i + 1]);
      y1 = std::max(y1, k[3 * i + 1]);
    }
    const float body = std::max(x1 - x0, y1 - y0);
    if (!(body > 1)) { continue; }
    for (const std::size_t h : lay.hands) {
      if (tidy_hand(p, h, body, med, o)) {
        p.changed = true;
        ++c.hands_dropped;
      }
    }
  }
  return c;
}

}  // namespace valtz::plugin
