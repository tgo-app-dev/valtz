#include "clay.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace valtz::plugin {

namespace {

void
normalize(float* v)
{
  const float n = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (n > 0) {
    v[0] /= n;
    v[1] /= n;
    v[2] /= n;
  }
}

// The depth smoothed, EDGE-AWARE: each point the mean of its neighbours
// `r` either way -- a row, then a column -- that lie within `tol` of its
// own depth. A depth's noise goes (Depth Pro 2 S read a plain wall as
// lumps); an occlusion's edge stays a step, not a ramp both sides of it
// would slope along (a plain box drew a crinkled rim round every person).
std::vector<float>
smoothed(std::span<const float> z, int w, int h, int r, float tol)
{
  const auto pass = [&](std::span<const float> in, bool across) {
    std::vector<float> out(in.size(), INFINITY);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        const float c = in[i];
        if (!std::isfinite(c)) { continue; }
        float s = 0, n = 0;
        for (int d = -r; d <= r; ++d) {
          const int xx = across ? x + d : x, yy = across ? y : y + d;
          if (xx < 0 || xx >= w || yy < 0 || yy >= h) { continue; }
          const float v = in[static_cast<std::size_t>(yy) * w + xx];
          if (std::isfinite(v) && std::abs(v - c) <= tol * c) {
            s += v;
            n += 1;
          }
        }
        out[i] = s / n;
      }
    }
    return out;
  };
  const std::vector<float> rows = pass(z, true);
  return pass(rows, false);
}

// The slope along one axis: both sides' mean where neither jumps (a
// depth's pixel-to-pixel noise -- a model's checkerboard along an edge --
// cancels: the smaller side's flipped sign each pixel, drawn as speckle);
// beside a jump of over 4% the side whose step is smaller (an occlusion's
// edge left to its own surface); else the one finite.
float
slope(float before, float here, float after)
{
  const bool b = std::isfinite(before), a = std::isfinite(after);
  if (b && a) {
    const float db = here - before, da = after - here;
    const float jump = 0.04F * here;
    if (std::abs(db) <= jump && std::abs(da) <= jump) {
      return 0.5F * (db + da);
    }
    return std::abs(db) < std::abs(da) ? db : da;
  }
  if (a) { return after - here; }
  if (b) { return here - before; }
  return 0;
}

float
srgb(float lin)
{
  lin = std::clamp(lin, 0.0F, 1.0F);
  return lin <= 0.0031308F ? 12.92F * lin
                           : 1.055F * std::pow(lin, 1.0F / 2.4F) - 0.055F;
}

}  // namespace

std::vector<float>
normals_from_depth(std::span<const float> depth, int w, int h, double focal,
                   std::span<const float> people)
{
  const std::size_t n = static_cast<std::size_t>(w) *
                        static_cast<std::size_t>(h);
  std::vector<float> out(3 * n, 0.0F);
  if (w < 2 || h < 2 || depth.size() < n) { return out; }
  // A 58-degree lens across the longer side where none is told.
  const double f = focal > 0 ? focal
                             : 0.5 * std::max(w, h) /
                                   std::tan(0.5 * 58.0 * M_PI / 180.0);
  // Its reach by the picture's size: 2 pixels at 320 on the short side,
  // 4 at 640, 6 at 960.
  const int r = std::max(2, std::min(w, h) / 160);
  const std::vector<float> z = smoothed(depth.first(n), w, h, r, 0.04F);
  const double cx = 0.5 * w, cy = 0.5 * h;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      const std::size_t i = static_cast<std::size_t>(y) * w + x;
      const float Z = z[i];
      if (!std::isfinite(Z) || Z <= 0) { continue; }
      const float zu = slope(x > 0 ? z[i - 1] : NAN, Z,
                             x + 1 < w ? z[i + 1] : NAN);
      const float zv = slope(y > 0 ? z[i - w] : NAN, Z,
                             y + 1 < h ? z[i + w] : NAN);
      // The point P = ((u - cx) Z / f, (v - cy) Z / f, Z) -- x right,
      // y DOWN, z away -- and its tangents along u and v.
      const double u = x + 0.5 - cx, v = y + 0.5 - cy;
      const double pu[3] = {(Z + u * zu) / f, v * zu / f, zu};
      const double pv[3] = {u * zv / f, (Z + v * zv) / f, zv};
      double nn[3] = {pu[1] * pv[2] - pu[2] * pv[1],
                      pu[2] * pv[0] - pu[0] * pv[2],
                      pu[0] * pv[1] - pu[1] * pv[0]};
      // Facing the camera: against P.
      const double toward = nn[0] * u * Z / f + nn[1] * v * Z / f +
                            nn[2] * Z;
      if (toward > 0) {
        for (double& c : nn) { c = -c; }
      }
      // Into vpipe's frame: y up, z toward the camera.
      float o[3] = {static_cast<float>(nn[0]), static_cast<float>(-nn[1]),
                    static_cast<float>(-nn[2])};
      normalize(o);
      out[i] = o[0];
      out[n + i] = o[1];
      out[2 * n + i] = o[2];
    }
  }
  // An occlusion's edge as a depth model draws it -- a ramp over a few
  // pixels, neither surface -- is drawn by the FAR side's surface: each
  // pixel whose neighbourhood's nearest and farthest depths differ by
  // over 10% takes the normal of the farthest such neighbour that is not
  // on an edge. A silhouette meets what is behind it in a clean step.
  std::vector<bool> edge(n, false);
  {
    // The window's least and greatest depth, a row then a column.
    std::vector<float> rlo(n, INFINITY), rhi(n, 0.0F);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        float lo = INFINITY, hi = 0;
        for (int xx = std::max(0, x - r); xx <= std::min(w - 1, x + r);
             ++xx) {
          const float v = z[static_cast<std::size_t>(y) * w + xx];
          if (std::isfinite(v)) {
            lo = std::min(lo, v);
            hi = std::max(hi, v);
          }
        }
        rlo[static_cast<std::size_t>(y) * w + x] = lo;
        rhi[static_cast<std::size_t>(y) * w + x] = hi;
      }
    }
    for (int x = 0; x < w; ++x) {
      for (int y = 0; y < h; ++y) {
        float lo = INFINITY, hi = 0;
        for (int yy = std::max(0, y - r); yy <= std::min(h - 1, y + r);
             ++yy) {
          lo = std::min(lo, rlo[static_cast<std::size_t>(yy) * w + x]);
          hi = std::max(hi, rhi[static_cast<std::size_t>(yy) * w + x]);
        }
        edge[static_cast<std::size_t>(y) * w + x] =
            std::isfinite(lo) && hi > 1.1F * lo;
      }
    }
  }
  // People, and a band of 4 r round them (a depth model's hair runs
  // that far): drawn by what is behind.
  if (people.size() >= n) {
    const int band = 4 * r;
    std::vector<bool> near(n, false);
    for (int y = 0; y < h; ++y) {
      int last = -1 - band;  // the last person pixel along the row
      for (int x = 0; x < w; ++x) {
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        if (people[i] > 0.25F) { last = x; }
        near[i] = x - last <= band;
      }
      last = w + band;
      for (int x = w - 1; x >= 0; --x) {
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        if (people[i] > 0.25F) { last = x; }
        if (last - x <= band) { near[i] = true; }
      }
    }
    for (int x = 0; x < w; ++x) {
      int last = -1 - band;
      for (int y = 0; y < h; ++y) {
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        if (near[i]) { last = y; }
        if (y - last <= band) { edge[i] = true; }
      }
      last = h + band;
      for (int y = h - 1; y >= 0; --y) {
        const std::size_t i = static_cast<std::size_t>(y) * w + x;
        if (near[i]) { last = y; }
        if (last - y <= band) { edge[i] = true; }
      }
    }
  }
  // Each edge pixel the MEAN normal of the "far" pixels round it -- not
  // on an edge, within 5% of the farthest depth near them: the surface
  // behind -- from box sums (linear in the picture: a search a pixel
  // took 5 s a picture), at 2 r, then 4 r, then 8 r where none was near.
  const int big = 8 * r;
  std::vector<float> top(n, -1.0F);  // the farthest non-edge depth near
  {
    std::vector<float> row(n, -1.0F);
    for (int y = 0; y < h; ++y) {
      for (int x = 0; x < w; ++x) {
        float m = -1;
        for (int xx = std::max(0, x - big); xx <= std::min(w - 1, x + big);
             ++xx) {
          const std::size_t j = static_cast<std::size_t>(y) * w + xx;
          if (!edge[j] && std::isfinite(z[j])) { m = std::max(m, z[j]); }
        }
        row[static_cast<std::size_t>(y) * w + x] = m;
      }
    }
    for (int x = 0; x < w; ++x) {
      for (int y = 0; y < h; ++y) {
        float m = -1;
        for (int yy = std::max(0, y - big); yy <= std::min(h - 1, y + big);
             ++yy) {
          m = std::max(m, row[static_cast<std::size_t>(yy) * w + x]);
        }
        top[static_cast<std::size_t>(y) * w + x] = m;
      }
    }
  }
  // Weighted planes: the far pixels' normals, and their count.
  std::vector<double> wsum(4 * n, 0.0);
  for (std::size_t j = 0; j < n; ++j) {
    if (edge[j] || !std::isfinite(z[j]) || z[j] < 0.95F * top[j]) {
      continue;
    }
    wsum[j] = out[j];
    wsum[n + j] = out[n + j];
    wsum[2 * n + j] = out[2 * n + j];
    wsum[3 * n + j] = 1.0;
  }
  // A plane's sums over (2 k + 1)^2 boxes: prefix sums, a row then a
  // column.
  const auto boxed = [&](const double* in, int k) {
    std::vector<double> rows(n), outp(n);
    std::vector<double> pre(static_cast<std::size_t>(std::max(w, h)) + 1);
    for (int y = 0; y < h; ++y) {
      pre[0] = 0;
      for (int x = 0; x < w; ++x) {
        pre[x + 1] = pre[x] + in[static_cast<std::size_t>(y) * w + x];
      }
      for (int x = 0; x < w; ++x) {
        rows[static_cast<std::size_t>(y) * w + x] =
            pre[std::min(w, x + k + 1)] - pre[std::max(0, x - k)];
      }
    }
    for (int x = 0; x < w; ++x) {
      pre[0] = 0;
      for (int y = 0; y < h; ++y) {
        pre[y + 1] = pre[y] + rows[static_cast<std::size_t>(y) * w + x];
      }
      for (int y = 0; y < h; ++y) {
        outp[static_cast<std::size_t>(y) * w + x] =
            pre[std::min(h, y + k + 1)] - pre[std::max(0, y - k)];
      }
    }
    return outp;
  };
  std::vector<bool> done(n, false);
  for (int k = 2 * r; k <= big; k *= 2) {
    const auto cnt = boxed(wsum.data() + 3 * n, k);
    const auto sx = boxed(wsum.data(), k);
    const auto sy = boxed(wsum.data() + n, k);
    const auto sz = boxed(wsum.data() + 2 * n, k);
    for (std::size_t i = 0; i < n; ++i) {
      if (!edge[i] || done[i] || !std::isfinite(z[i]) || cnt[i] < 0.5) {
        continue;
      }
      float m[3] = {static_cast<float>(sx[i]), static_cast<float>(sy[i]),
                    static_cast<float>(sz[i])};
      normalize(m);
      out[i] = m[0];
      out[n + i] = m[1];
      out[2 * n + i] = m[2];
      done[i] = true;
    }
  }
  return out;
}

ClayLight
clay_light(std::string_view where)
{
  ClayLight l{{-0.55F, 0.6F, 0.6F}, {0.6F, 0.15F, 0.8F}};
  if (where == "right") {
    l = {{0.55F, 0.6F, 0.6F}, {-0.6F, 0.15F, 0.8F}};
  } else if (where == "top") {
    l = {{0.0F, 0.85F, 0.5F}, {0.0F, -0.2F, 1.0F}};
  } else if (where == "front") {
    l = {{0.0F, 0.25F, 1.0F}, {0.0F, 0.8F, 0.3F}};
  }
  normalize(l.key);
  normalize(l.fill);
  return l;
}

std::vector<std::uint8_t>
shade_clay(std::span<const float> normals, int w, int h,
           const ClayLight& light)
{
  const std::size_t n = static_cast<std::size_t>(w) *
                        static_cast<std::size_t>(h);
  std::vector<std::uint8_t> out(3 * n, 0);
  if (normals.size() < 3 * n) { return out; }
  // sRGB a table of 4096 steps.
  std::array<std::uint8_t, 4097> enc{};
  for (std::size_t k = 0; k < enc.size(); ++k) {
    enc[k] = static_cast<std::uint8_t>(std::lround(
        255.0F * srgb(static_cast<float>(k) / 4096.0F)));
  }
  constexpr float kAlbedo = 0.55F;
  for (std::size_t i = 0; i < n; ++i) {
    float v[3] = {normals[i], normals[n + i], normals[2 * n + i]};
    const float len = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
    if (!(len > 1e-6F)) { continue; }
    normalize(v);
    const float key = std::max(0.0F, v[0] * light.key[0] +
                                         v[1] * light.key[1] +
                                         v[2] * light.key[2]);
    const float fill = std::max(0.0F, v[0] * light.fill[0] +
                                          v[1] * light.fill[1] +
                                          v[2] * light.fill[2]);
    const float sky = 0.5F + 0.5F * v[1];
    const float lin = kAlbedo * (0.06F + 0.06F * sky + 0.9F * key +
                                 0.2F * fill);
    const auto k = static_cast<std::size_t>(
        std::clamp(lin, 0.0F, 1.0F) * 4096.0F);
    const std::uint8_t g = enc[k];
    out[i] = g;
    out[n + i] = g;
    out[2 * n + i] = g;
  }
  return out;
}

void
blend_clay(std::span<std::uint8_t> under, std::span<const std::uint8_t> over,
           std::span<const float> mask)
{
  const std::size_t n = mask.size();
  if (under.size() < 3 * n || over.size() < 3 * n) { return; }
  for (std::size_t c = 0; c < 3; ++c) {
    for (std::size_t i = 0; i < n; ++i) {
      const float m = std::clamp(mask[i], 0.0F, 1.0F);
      const float v = m * over[c * n + i] + (1 - m) * under[c * n + i];
      under[c * n + i] = static_cast<std::uint8_t>(v + 0.5F);
    }
  }
}

std::vector<float>
resample_planes(std::span<const float> src, int c, int sw, int sh, int w,
                int h)
{
  const std::size_t sn = static_cast<std::size_t>(sw) * sh;
  const std::size_t n = static_cast<std::size_t>(w) * h;
  std::vector<float> out(static_cast<std::size_t>(c) * n, 0.0F);
  if (sw <= 0 || sh <= 0 || src.size() < static_cast<std::size_t>(c) * sn) {
    return out;
  }
  if (sw == w && sh == h) {
    std::copy_n(src.begin(), out.size(), out.begin());
    return out;
  }
  for (int y = 0; y < h; ++y) {
    const float fy = std::clamp((y + 0.5F) * sh / h - 0.5F, 0.0F,
                                static_cast<float>(sh - 1));
    const int y0 = static_cast<int>(fy);
    const int y1 = std::min(y0 + 1, sh - 1);
    const float ty = fy - y0;
    for (int x = 0; x < w; ++x) {
      const float fx = std::clamp((x + 0.5F) * sw / w - 0.5F, 0.0F,
                                  static_cast<float>(sw - 1));
      const int x0 = static_cast<int>(fx);
      const int x1 = std::min(x0 + 1, sw - 1);
      const float tx = fx - x0;
      for (int p = 0; p < c; ++p) {
        const float* s = src.data() + p * sn;
        const float a = s[y0 * sw + x0] * (1 - tx) + s[y0 * sw + x1] * tx;
        const float b = s[y1 * sw + x0] * (1 - tx) + s[y1 * sw + x1] * tx;
        out[p * n + static_cast<std::size_t>(y) * w + x] =
            a * (1 - ty) + b * ty;
      }
    }
  }
  return out;
}

}  // namespace valtz::plugin
