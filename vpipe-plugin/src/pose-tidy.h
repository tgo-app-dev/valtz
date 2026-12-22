// A pose record TIDIED before anything reads it (the plugin's
// valtz-pose-tidy, every pose guide's): its scores on one scale, a
// sprawled hand taken out.
//
// WHY ONE SCALE. A pose model's keypoint score is its own: RTMW's is the
// smaller of its two SimCC peaks, a raw logit running to ~10; Sapiens'
// a heatmap's peak, ~0...1. vpipe draws a keypoint at a score of
// `min_keypoint_score` or more, DWPose's 0.3 -- on RTMW's scale that cut
// nothing (a hidden hand's guesses score 1-4, a seen point 6-9). Scaled
// by the model's factor (the catalog's `score_scale`: RTMW 0.1) and
// clamped to 1, one Confidence means the same for both. LINEARLY: what
// reads the scores after -- the mirror stage -- compares them as ratios,
// which a factor keeps.
//
// WHY A HAND IS SPRAWLED. A hand the model cannot see (behind the back,
// behind another dancer) is still given its 21 points, guessed: weak,
// and SCATTERED -- some pinned to the person's box's edge -- drawn as
// lines across the picture (DESIGN §4e Guides). A hand spans about a
// tenth of a body; measured on a dancing clip (RTMW-x, 670 frames),
// hands seen spread to 0.12 of the body's extent, guessed ones from 0.15
// to past 0.5, mostly at under half the body's median score. So: a hand
// spread past `spread` of the body, or past `weak_spread` while its mean
// score is under `weak_share` of the body's median, is taken out -- its
// scores 0, its places kept.
#ifndef VALTZ_PLUGIN_POSE_TIDY_H
#define VALTZ_PLUGIN_POSE_TIDY_H

#include "mirror-pose.h"

#include <cstddef>
#include <string>

namespace valtz::plugin {

struct TidyOptions {
  float score_scale = 1.0F;   // the model's scores onto 0...1
  float spread = 0.2F;        // of the body's extent: past it, sprawled
  float weak_spread = 0.15F;  // ...past this, sprawled if weak
  float weak_share = 0.5F;    // weak: mean under this x the body's median
};

struct TidyCount {
  int hands_dropped = 0;
};

// `f`'s persons tidied in place (a person changed marked so): scores
// scaled, then each sprawled hand of a layout with hands --
// "coco_wholebody" (133), "goliath" (308) -- taken out.
TidyCount tidy_poses(MirrorFrame& f, const std::string& skeleton,
                     std::size_t keypoints, const TidyOptions& o);

}  // namespace valtz::plugin

#endif
