#ifndef VALTZ_ENGINE_VPIPE_MOVING_CLOUD_H
#define VALTZ_ENGINE_VPIPE_MOVING_CLOUD_H

// A MOVING CLOUD from vpipe's record (DESIGN §6c): NoPo4D's 4-D Gaussians
// come out of generate-gaussians as one vpipe.gaussians/1 list -- its items
// named (positions, scales, rotations, opacities, sh, and the seven motion
// items) -- through a valtz-sink, and are kept as Valtz's own moving cloud
// (media/splats.h). Neither PLY nor .splat holds motion, so save-gaussians
// could only bake it; Valtz keeps it whole and bakes only on export.
//
// The record is in glTF's axes (+Y up, +Z toward the viewer); Valtz's are
// Z up: a point (x, y, z) at (x, -z, y) -- +90 degrees about X -- each
// rotation turned with it, each velocity as a point; an angular velocity
// is in the Gaussian's own frame and stays. Opacity 0..1 becomes a logit,
// a scale its log; the colour keeps its DC term alone (Valtz draws no view
// dependence: the job asks for SH degree 0), the opacity SH its DC term.

#include "valtz/base/result.h"
#include "valtz/engine/tensor.h"
#include "valtz/media/splats.h"

#include <map>
#include <string>

namespace valtz::engine::vp {

// `items` by name, F32 and contiguous; `duration` the seconds the clip's
// frames span (its time 0..1). A record without motion comes back still.
Result<media::Splats>
moving_cloud(const std::map<std::string, TensorPtr>& items, double duration);

}  // namespace valtz::engine::vp

#endif
