// A PHOTO'S CLOUD (DESIGN §6c): a picture -- or a clip's frames -- made 3-D
// as ComfyUI's Depth Anything 3 nodes make it, not by the model's own
// Gaussian head. Each pixel is placed at its depth through its camera and
// keeps the photo's own colour; the model's Gaussians were hard to read
// as the picture (their colours a head's guess, a fifth of them nearly
// clear by the camera, the wide end of the frustum over everything).
//
// Kept: the pixels whose confidence -- scaled 0..1 within its view, as
// the ComfyUI node scales it -- is at least `min_confidence` (0.1, its
// default) and not among the view's least confident `drop_confidence`
// (0.4: DA3's own exporter's --conf-thresh-percentile, 40); not SKY
// where the model marks it (a single-picture model's sky head, 0.3 the
// reference's threshold); within the nearest `far_keep` of the view's depths; not on a
// depth EDGE (a neighbour's depth more than `edge` of its own away, the
// node's mesh threshold: the pixels between a figure and the wall behind
// it, which smear across the gap). A small round Gaussian each, `point_size`
// of its pixel's footprint (neighbours overlap; the picture is closed
// from its camera), all but opaque. Past `max_points` the views are read
// every Nth pixel.
#pragma once

#include "valtz/base/result.h"
#include "valtz/media/splats.h"

#include <array>
#include <cstdint>
#include <vector>

namespace valtz::media {

struct PhotoView {
  int width = 0, height = 0;          // the depth's
  std::vector<float> depth;           // along the optical axis; inf none
  std::vector<float> confidence;      // higher surer; empty: all kept
  // Its SKY score (DA3 Mono / Metric's sky head): a pixel at or past
  // PhotoCloudOptions::sky is sky, left out -- its depth only the rest's
  // far end, set so by the model. Empty: none.
  std::vector<float> sky;
  // Its colours, planar u8 [3, rgb_height, rgb_width]: any size, sampled
  // where each depth pixel falls.
  std::vector<std::uint8_t> rgb;
  int rgb_width = 0, rgb_height = 0;
  // vpipe.cameras/1's: K in the depth's pixels, world-to-camera in
  // OpenCV's axes (x right, y down, z ahead), both row-major.
  std::array<double, 9>  K{};
  std::array<double, 16> w2c{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

struct PhotoCloudOptions {
  double      min_confidence = 0.1;
  double      drop_confidence = 0.4;  // a share of each view's, 0..0.95
  double      sky = 0.3;              // the sky head's threshold
  double      far_keep = 0.85;
  double      edge = 0.1;
  std::size_t max_points = 2'000'000;
  double      point_size = 0.6;
};

// The camera of K and world-to-camera (as PhotoView's) in Valtz's frame,
// a picture `height` pixels high; its focus 1.
SplatCamera photo_camera(const std::array<double, 9>& K,
                         const std::array<double, 16>& w2c, int height);
// How far ahead of `c` a cloud's middle lies: the median of its
// Gaussians' depths along the camera's view (1 when none is ahead).
double focus_of(const Splats&, const SplatCamera& c);

// The views' pixels as one cloud in Valtz's frame (the views' world, the
// first camera's when they came from one model), its camera the first
// view's. Refused when no pixel is kept.
Result<Splats> photo_cloud(const std::vector<PhotoView>& views,
                           const PhotoCloudOptions& = {});

}  // namespace valtz::media
