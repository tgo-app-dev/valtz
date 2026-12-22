// The plugin's CLAY MODEL (valtz-vpipe clay.h): normals from a depth,
// shaded grey under one light.

#include "testing.h"

#include "clay.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace valtz;
using namespace valtz::plugin;

namespace {

constexpr int kW = 64, kH = 48;
constexpr double kF = 60.0;

struct N {
  float x, y, z;
};

N
at(const std::vector<float>& n, int x, int y)
{
  const std::size_t i = static_cast<std::size_t>(y) * kW + x;
  const std::size_t s = static_cast<std::size_t>(kW) * kH;
  return {n[i], n[s + i], n[2 * s + i]};
}

}  // namespace

TEST(clay, a_wall_faces_the_camera_a_floor_faces_up)
{
  // A wall at 3 m, square to the camera: (0, 0, 1) everywhere.
  std::vector<float> wall(kW * kH, 3.0F);
  const auto nw = normals_from_depth(wall, kW, kH, kF);
  for (const auto& [x, y] : {std::pair{2, 2}, {32, 24}, {60, 44}}) {
    const N n = at(nw, x, y);
    CHECK(std::abs(n.x) < 1e-3F && std::abs(n.y) < 1e-3F);
    CHECK(n.z > 0.999F);
  }
  // A FLOOR 1.5 m under the camera: a row v below the middle is at
  // Z = 1.5 f / (v - cy) -- its normal up, y.
  std::vector<float> floor(kW * kH, INFINITY);
  for (int y = 0; y < kH; ++y) {
    const double v = y + 0.5 - 0.5 * kH;
    if (v <= 0.5) { continue; }
    for (int x = 0; x < kW; ++x) {
      floor[static_cast<std::size_t>(y) * kW + x] =
          static_cast<float>(1.5 * kF / v);
    }
  }
  const auto nf = normals_from_depth(floor, kW, kH, kF);
  const N n = at(nf, 32, 40);
  CHECK(n.y > 0.97F);
  CHECK(std::abs(n.x) < 0.05F);
  // Where nothing is (the sky above it): no normal.
  const N sky = at(nf, 32, 4);
  CHECK(sky.x == 0 && sky.y == 0 && sky.z == 0);
  // A plane whose right side is farther faces RIGHT (as a door swings
  // away on its right edge): its x positive.
  std::vector<float> turned(kW * kH);
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      const double u = x + 0.5 - 0.5 * kW;
      // Z = d / (1 - k u / f): the plane x' = k (Z - d) seen through f.
      turned[static_cast<std::size_t>(y) * kW + x] =
          static_cast<float>(3.0 / (1.0 - 0.5 * u / kF));
    }
  }
  const N t = at(normals_from_depth(turned, kW, kH, kF), 32, 24);
  CHECK(t.x > 0.3F);
  CHECK(t.z > 0.5F);
}

TEST(clay, a_depths_scale_does_not_change_its_normals)
{
  // A relative depth (any scale) gives the metric one's normals.
  std::vector<float> a(kW * kH), b(kW * kH);
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      const float z = 2.0F + 0.03F * x + 0.01F * y +
                      0.2F * std::sin(0.2F * x) * std::cos(0.15F * y);
      a[static_cast<std::size_t>(y) * kW + x] = z;
      b[static_cast<std::size_t>(y) * kW + x] = 7.5F * z;
    }
  }
  const auto na = normals_from_depth(a, kW, kH, kF);
  const auto nb = normals_from_depth(b, kW, kH, kF);
  float worst = 0;
  for (std::size_t i = 0; i < na.size(); ++i) {
    worst = std::max(worst, std::abs(na[i] - nb[i]));
  }
  CHECK(worst < 1e-4F);
}

TEST(clay, a_step_keeps_its_near_sides_slope)
{
  // A wall at 2 m, the right half a wall at 5 m: at the step each side
  // keeps facing the camera -- not a slope across the jump.
  std::vector<float> d(kW * kH);
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      d[static_cast<std::size_t>(y) * kW + x] = x < kW / 2 ? 2.0F : 5.0F;
    }
  }
  const auto n = normals_from_depth(d, kW, kH, kF);
  CHECK(at(n, kW / 2 - 4, 24).z > 0.99F);
  CHECK(at(n, kW / 2 + 4, 24).z > 0.99F);
  // A SOFT step, as a depth model draws one: 2 m to 5 m over 6 pixels.
  // Every pixel of it a wall's still -- no steep rim drawn along it.
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      const float t = std::clamp((x - 29.0F) / 6.0F, 0.0F, 1.0F);
      d[static_cast<std::size_t>(y) * kW + x] = 2.0F + 3.0F * t;
    }
  }
  const auto s = normals_from_depth(d, kW, kH, kF);
  float least = 1;
  for (int x = 20; x < 44; ++x) { least = std::min(least, at(s, x, 24).z); }
  CHECK(least > 0.95F);
}

TEST(clay, clay_is_grey_lit_from_its_side)
{
  // A sphere's normals: lit from the left, its left brighter than its
  // right; grey (its planes alike); nothing there black.
  std::vector<float> n(3 * kW * kH, 0.0F);
  const std::size_t s = static_cast<std::size_t>(kW) * kH;
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      const float u = (x + 0.5F - 24.0F) / 20.0F;
      const float v = -(y + 0.5F - 24.0F) / 20.0F;
      const float r = u * u + v * v;
      if (r >= 1) { continue; }
      const std::size_t i = static_cast<std::size_t>(y) * kW + x;
      n[i] = u;
      n[s + i] = v;
      n[2 * s + i] = std::sqrt(1 - r);
    }
  }
  const auto left = shade_clay(n, kW, kH, clay_light("left"));
  const auto right = shade_clay(n, kW, kH, clay_light("right"));
  const std::size_t l = 24 * kW + 12, r = 24 * kW + 36;
  CHECK(left[l] > left[r] + 30);
  CHECK(right[r] > right[l] + 30);
  CHECK(left[l] == left[s + l] && left[l] == left[2 * s + l]);
  CHECK(left[24 * kW + 60] == 0);
  // The front facing the camera mid grey, never white or black.
  CHECK(left[24 * kW + 24] > 100 && left[24 * kW + 24] < 240);
  // Blended: a person's clay over the scene's by the mask.
  std::vector<std::uint8_t> under(3 * s, 10), over(3 * s, 210);
  std::vector<float> mask(s, 0.0F);
  mask[5] = 1.0F;
  mask[6] = 0.5F;
  blend_clay(under, over, mask);
  CHECK(under[5] == 210 && under[6] == 110 && under[7] == 10);
  CHECK(under[2 * s + 6] == 110);
}

TEST(clay, planes_are_resampled_to_the_picture)
{
  // 2 x 2 -> 4 x 4, bilinear (half-pixel centres): its corners kept,
  // between them between.
  const std::vector<float> src = {0, 1, 2, 3};
  const auto o = resample_planes(src, 1, 2, 2, 4, 4);
  CHECK(o[0] == 0.0F && o[15] == 3.0F);
  CHECK(std::abs(o[1] - 0.25F) < 1e-6F);
  CHECK(resample_planes(src, 1, 2, 2, 2, 2) == src);
}

TEST(clay, a_depths_checkerboard_draws_no_speckle)
{
  // A wall at 3 m whose depth alternates 1% pixel by pixel, as a depth
  // model's upsampling leaves it along an edge: still a wall, facing the
  // camera, every pixel alike.
  std::vector<float> d(kW * kH);
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      d[static_cast<std::size_t>(y) * kW + x] =
          3.0F * ((x + y) % 2 ? 1.01F : 0.99F);
    }
  }
  const auto n = normals_from_depth(d, kW, kH, kF);
  float least = 1;
  for (int y = 4; y < kH - 4; ++y) {
    for (int x = 4; x < kW - 4; ++x) { least = std::min(least, at(n, x, y).z); }
  }
  CHECK(least > 0.98F);
}

TEST(clay, round_people_the_wall_behind_them_is_drawn)
{
  // A wall at 4 m with a person's depth before it, its edge noisy: with
  // the person's mask, the band round them is the wall's -- facing the
  // camera -- and without it the noise shows.
  std::vector<float> d(kW * kH);
  std::vector<float> mask(kW * kH, 0.0F);
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * kW + x;
      const bool person = x >= 24 && x < 40;
      d[i] = person ? 2.0F : 4.0F;
      mask[i] = person ? 1.0F : 0.0F;
      // A noisy fringe 4 pixels wide either side of the person: the
      // wall's depth off by up to 4.5% -- under the edge rule's 10%, over
      // its slopes' 4%: tilted, as a depth model's hair is.
      if ((x >= 20 && x < 24) || (x >= 40 && x < 44)) {
        d[i] = 4.0F * (1.0F + 0.045F * static_cast<float>(
                                  (x * 7 + y * 13) % 3 - 1));
      }
    }
  }
  const auto with = normals_from_depth(d, kW, kH, kF, mask);
  float least = 1;
  for (int y = 6; y < kH - 6; ++y) {
    for (int x : {21, 22, 41, 42}) {
      least = std::min(least, at(with, x, y).z);
    }
  }
  CHECK(least > 0.98F);
  const auto without = normals_from_depth(d, kW, kH, kF);
  float worst = 1;
  for (int y = 6; y < kH - 6; ++y) {
    worst = std::min(worst, at(without, 21, y).z);
  }
  CHECK(worst < 0.98F);
}

TEST(clay, a_small_step_keeps_each_sides_own_slope)
{
  // A wall at 3 m, its right half 8% farther: under the edge rule's 10%,
  // over the slopes' 4% -- each side's own slope taken beside it, not
  // the mean across the step.
  std::vector<float> d(kW * kH);
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      d[static_cast<std::size_t>(y) * kW + x] = x < kW / 2 ? 3.0F : 3.24F;
    }
  }
  const auto n = normals_from_depth(d, kW, kH, kF);
  CHECK(at(n, kW / 2 - 1, 24).z > 0.99F);
  CHECK(at(n, kW / 2, 24).z > 0.99F);
}

TEST(clay, an_edge_is_drawn_by_the_surface_behind)
{
  // A slanted surface at 2 m (left) before a wall at 5 m facing the
  // camera, a soft ramp between: the ramp drawn by the WALL -- not the
  // mean of both sides.
  std::vector<float> d(kW * kH);
  for (int y = 0; y < kH; ++y) {
    for (int x = 0; x < kW; ++x) {
      const double u = x + 0.5 - 0.5 * kW;
      const float near = static_cast<float>(2.0 / (1.0 + 0.7 * u / kF));
      const float t = std::clamp((x - 30.0F) / 6.0F, 0.0F, 1.0F);
      d[static_cast<std::size_t>(y) * kW + x] = near + t * (5.0F - near);
    }
  }
  const auto n = normals_from_depth(d, kW, kH, kF);
  CHECK(at(n, 20, 24).z < 0.9F);   // the slanted surface is slanted
  for (int x = 32; x < 36; ++x) {
    CHECK(at(n, x, 24).z > 0.99F);
  }
}
