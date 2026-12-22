// A scene's cameras and a photo's views as the engine's sinks hand them
// over (DESIGN §6c): vpipe.cameras/1 records read, depth-estimate's
// depth and confidence and load-image's pixels made PhotoViews, and a
// cloud vpipe wrote given its first camera.
#pragma once

#include "valtz/base/json.h"
#include "valtz/base/result.h"
#include "valtz/engine/tensor.h"
#include "valtz/media/photo-cloud.h"

#include <array>
#include <filesystem>
#include <vector>

namespace valtz::engine::vp {

struct CameraView {
  int width = 0, height = 0;
  bool has_k = false, has_w2c = false;
  std::array<double, 9>  K{};
  std::array<double, 16> w2c{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

// Every view of the records, in order (a record a beat, a view or more
// each: vpipe.cameras/1's {views: [{width, height, intrinsics [9],
// extrinsics [16]}]}, row-major).
std::vector<CameraView> camera_views(const std::vector<Json>& records);

// The views put together: the i-th depth, confidence (none: all kept),
// pixels and camera a view. Refused where a depth or a camera is missing.
// Each view's camera from its DEPTH's own sideband, for a family that
// sends no camera record (Depth Pro 2): `focal_length_px` -- given, the
// picture's EXIF or its estimator's -- in the depth's pixels, the
// principal point its middle, the camera unmoved. None where a depth
// says no focal length.
std::vector<CameraView> cameras_of_depth(const std::vector<TensorPtr>&);

Result<std::vector<media::PhotoView>>
photo_views(const std::vector<TensorPtr>& depth,
            const std::vector<TensorPtr>& confidence,
            const std::vector<TensorPtr>& pixels,
            const std::vector<CameraView>& cameras,
            const std::vector<TensorPtr>& sky = {});

// The cloud at `ply` (vpipe's save-gaussians') written again with the
// camera of `view`, its focus the cloud's median depth ahead of it --
// only the nearest `far_keep` of its Gaussians by their depth along that
// view kept (vpipe's own cut goes by the depth map, and each Gaussian's
// predicted offset carries some far past it).
Status stamp_camera(const std::filesystem::path& ply, const CameraView& view,
                    double far_keep = 1);

}  // namespace valtz::engine::vp
