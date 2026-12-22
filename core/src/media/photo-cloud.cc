#include "valtz/media/photo-cloud.h"

#include <algorithm>
#include <cmath>

namespace valtz::media {

namespace {

constexpr double kC0 = 0.28209479177387814;

// OpenCV's world (y down, z ahead) in Valtz's (z up): (x, z, -y).
Vec3
to_valtz(double x, double y, double z)
{
  return {x, z, -y};
}

bool
usable(float d)
{
  return std::isfinite(d) && d > 0;
}

}  // namespace

SplatCamera
photo_camera(const std::array<double, 9>& K,
             const std::array<double, 16>& m, int height)
{
  // Camera to world: R^T, the eye at -R^T t.
  const double R[9] = {m[0], m[1], m[2], m[4], m[5], m[6],
                       m[8], m[9], m[10]};
  const double t[3] = {m[3], m[7], m[11]};
  auto back = [&](double x, double y, double z) {
    return to_valtz(R[0] * x + R[3] * y + R[6] * z,
                    R[1] * x + R[4] * y + R[7] * z,
                    R[2] * x + R[5] * y + R[8] * z);
  };
  SplatCamera c;
  c.present = true;
  c.eye = back(-t[0], -t[1], -t[2]);
  c.forward = back(0, 0, 1);
  c.up = back(0, -1, 0);
  c.yfov = K[4] > 0 ? 2 * std::atan(0.5 * height / K[4]) * 180 / M_PI
                    : 39.6;
  return c;
}

double
focus_of(const Splats& s, const SplatCamera& c)
{
  std::vector<float> d;
  d.reserve(s.count);
  for (std::size_t i = 0; i < s.count; ++i) {
    const double z = (s.position[i * 3] - c.eye.x) * c.forward.x +
                     (s.position[i * 3 + 1] - c.eye.y) * c.forward.y +
                     (s.position[i * 3 + 2] - c.eye.z) * c.forward.z;
    if (z > 0) { d.push_back(static_cast<float>(z)); }
  }
  if (d.empty()) { return 1; }
  auto mid = d.begin() + std::ptrdiff_t(d.size() / 2);
  std::nth_element(d.begin(), mid, d.end());
  return *mid;
}

Result<Splats>
photo_cloud(const std::vector<PhotoView>& views, const PhotoCloudOptions& o)
{
  std::size_t pixels = 0;
  for (const PhotoView& v : views) {
    if (v.width <= 0 || v.height <= 0 ||
        v.depth.size() != static_cast<std::size_t>(v.width) * v.height) {
      return make_error(Code::InvalidArgument,
                        "a photo's view has no depth of its size");
    }
    pixels += v.depth.size();
  }
  // Every Nth pixel each way past the most points asked for.
  const int stride = std::max(
      1, static_cast<int>(std::ceil(std::sqrt(
             static_cast<double>(pixels) /
             static_cast<double>(std::max<std::size_t>(1, o.max_points))))));
  Splats s;
  const float logit = static_cast<float>(std::log(0.99 / 0.01));
  for (std::size_t vi = 0; vi < views.size(); ++vi) {
    const PhotoView& v = views[vi];
    const int W = v.width, H = v.height;
    const double fx = v.K[0], fy = v.K[4], cx = v.K[2], cy = v.K[5];
    if (!(fx > 0) || !(fy > 0)) {
      return make_error(Code::InvalidArgument,
                        "a photo's view has no focal length");
    }
    // The far cut: the nearest `far_keep` of its depths.
    // Sky: left out, and out of the far cut's depths (the model set its
    // depth to the far end of the rest's).
    const bool has_sky = v.sky.size() == v.depth.size();
    auto sky_at = [&](std::size_t i) {
      return has_sky && v.sky[i] >= o.sky;
    };
    std::vector<float> ds;
    ds.reserve(v.depth.size());
    for (std::size_t i = 0; i < v.depth.size(); ++i) {
      if (usable(v.depth[i]) && !sky_at(i)) { ds.push_back(v.depth[i]); }
    }
    if (ds.empty()) { continue; }
    float lim = INFINITY;
    if (o.far_keep < 1) {
      const auto k = static_cast<std::size_t>(
          std::clamp(o.far_keep, 0.0, 1.0) * double(ds.size() - 1));
      std::nth_element(ds.begin(), ds.begin() + std::ptrdiff_t(k), ds.end());
      lim = ds[k];
    }
    // Its confidence scaled 0..1 within the view.
    float clo = INFINITY, chi = -INFINITY;
    const bool has_conf = v.confidence.size() == v.depth.size();
    if (has_conf) {
      for (std::size_t i = 0; i < v.depth.size(); ++i) {
        if (!usable(v.depth[i])) { continue; }
        clo = std::min(clo, v.confidence[i]);
        chi = std::max(chi, v.confidence[i]);
      }
    }
    // The least confident share dropped: the confidence at that
    // percentile of the view's usable pixels (raw: the scaling keeps
    // the order).
    float cut = -INFINITY;
    if (has_conf && o.drop_confidence > 0) {
      std::vector<float> cs;
      cs.reserve(v.depth.size());
      for (std::size_t i = 0; i < v.depth.size(); ++i) {
        if (usable(v.depth[i])) { cs.push_back(v.confidence[i]); }
      }
      const auto k = static_cast<std::size_t>(
          std::clamp(o.drop_confidence, 0.0, 0.95) *
          double(cs.size() - 1));
      std::nth_element(cs.begin(), cs.begin() + std::ptrdiff_t(k),
                       cs.end());
      cut = cs[k];
    }
    // Camera to world: the rigid inverse of world-to-camera.
    const auto& m = v.w2c;
    const double R[9] = {m[0], m[1], m[2], m[4], m[5], m[6],
                         m[8], m[9], m[10]};
    const double t[3] = {m[3], m[7], m[11]};
    auto to_world = [&](double x, double y, double z) {
      // R^T (p - t)
      const double a = x - t[0], b = y - t[1], c = z - t[2];
      return to_valtz(R[0] * a + R[3] * b + R[6] * c,
                      R[1] * a + R[4] * b + R[7] * c,
                      R[2] * a + R[5] * b + R[8] * c);
    };
    const bool colours = v.rgb_width > 0 && v.rgb_height > 0 &&
                         v.rgb.size() == std::size_t(3) * v.rgb_width *
                                             v.rgb_height;
    const std::size_t plane = std::size_t(v.rgb_width) * v.rgb_height;
    std::vector<float> kept_depths;
    auto at = [&](int x, int y) { return v.depth[std::size_t(y) * W + x]; };
    for (int y = 0; y < H; y += stride) {
      for (int x = 0; x < W; x += stride) {
        const float d = at(x, y);
        if (!usable(d) || d > lim) { continue; }
        if (sky_at(std::size_t(y) * W + x)) { continue; }
        if (has_conf && chi > clo) {
          const float c = (v.confidence[std::size_t(y) * W + x] - clo) /
                          (chi - clo);
          if (c < o.min_confidence) { continue; }
          if (v.confidence[std::size_t(y) * W + x] < cut) { continue; }
        }
        // On a depth edge: a neighbour's depth far from its own.
        bool edge = false;
        const int nb[4][2] = {{stride, 0}, {-stride, 0}, {0, stride},
                              {0, -stride}};
        for (const auto& n : nb) {
          const int xx = x + n[0], yy = y + n[1];
          if (xx < 0 || yy < 0 || xx >= W || yy >= H) { continue; }
          const float e = at(xx, yy);
          if (!usable(e) || std::fabs(e - d) > o.edge * d) {
            edge = true;
            break;
          }
        }
        if (edge) { continue; }
        const double X = (x - cx) / fx * d, Y = (y - cy) / fy * d;
        const Vec3 p = to_world(X, Y, d);
        s.position.insert(s.position.end(),
                          {float(p.x), float(p.y), float(p.z)});
        const float sc = static_cast<float>(
            std::log(o.point_size * stride * d / fx));
        s.scale.insert(s.scale.end(), {sc, sc, sc});
        s.rotation.insert(s.rotation.end(), {1, 0, 0, 0});
        s.opacity.push_back(logit);
        float rgb[3] = {0.5f, 0.5f, 0.5f};
        if (colours) {
          const int rx = std::min(v.rgb_width - 1,
                                  int((x + 0.5) * v.rgb_width / W));
          const int ry = std::min(v.rgb_height - 1,
                                  int((y + 0.5) * v.rgb_height / H));
          const std::size_t i = std::size_t(ry) * v.rgb_width + rx;
          for (int k = 0; k < 3; ++k) {
            rgb[k] = v.rgb[k * plane + i] / 255.0f;
          }
        }
        for (int k = 0; k < 3; ++k) {
          s.dc.push_back(static_cast<float>((rgb[k] - 0.5) / kC0));
        }
        if (vi == 0) { kept_depths.push_back(d); }
      }
    }
    if (vi == 0 && !kept_depths.empty()) {
      SplatCamera& c = s.camera;
      c = photo_camera(v.K, v.w2c, H);
      const auto mid = kept_depths.begin() +
                       std::ptrdiff_t(kept_depths.size() / 2);
      std::nth_element(kept_depths.begin(), mid, kept_depths.end());
      c.focus = *mid;
    }
  }
  s.count = s.opacity.size();
  if (s.count == 0) {
    return make_error(Code::InvalidArgument,
                      "nothing of the photo could be placed in 3-D");
  }
  return s;
}

}  // namespace valtz::media
