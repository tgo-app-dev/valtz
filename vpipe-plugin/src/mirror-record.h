// A pose record (vpipe.pose/1, FlexData) as mirror-pose.h's frames, and
// back: kept apart from the stage so it is tested on its own.
#ifndef VALTZ_PLUGIN_MIRROR_RECORD_H
#define VALTZ_PLUGIN_MIRROR_RECORD_H

#include "mirror-pose.h"

#include "common/flex-data.h"

#include <cstddef>
#include <string>

namespace valtz::plugin {

// Its persons -- box, score, track, keypoints, their place in the record
// -- and its layout's name and keypoint count.
MirrorFrame mirror_frame_of(const vpipe::FlexData& record,
                            std::string* skeleton, std::size_t* keypoints);

// The record with `f`'s persons in it, in `f`'s order: each the record's
// own person (its other keys -- a family's own -- untouched), one changed
// given its keypoints, box, mean score and track. A person `f` left out
// is gone from it.
void mirror_rewrite(vpipe::FlexData& record, const MirrorFrame& f);

}  // namespace valtz::plugin

#endif
