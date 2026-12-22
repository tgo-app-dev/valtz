#include "frame-fit.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace valtz::plugin {

FrameSize
fit_scene(int frames, int h, int w, std::int64_t budget, int align)
{
  if (budget <= 0 || frames <= 0 || h <= 0 || w <= 0 || align <= 0) {
    return {h, w};
  }
  // The temporal patch pads an odd count with its last frame.
  const std::int64_t t = (frames + 1) / 2 * 2;
  if (t * h * w <= budget) {
    return {h, w};
  }
  const double beta = std::sqrt(static_cast<double>(frames) * h * w /
                                static_cast<double>(budget));
  const auto side = [&](int v) {
    return std::max(align, static_cast<int>(std::floor(v / beta / align)) *
                               align);
  };
  return {std::min(h, side(h)), std::min(w, side(w))};
}

namespace {

// For each output index along an axis, the source cells it covers and
// how much of each.
struct Tap {
  int                first = 0;
  std::vector<float> weights;   // summing to 1
};

std::vector<Tap>
taps(int n, int nn)
{
  std::vector<Tap> out(static_cast<std::size_t>(nn));
  const double scale = static_cast<double>(n) / nn;
  for (int i = 0; i < nn; ++i) {
    const double a = i * scale;
    const double b = std::min<double>(n, (i + 1) * scale);
    Tap& t = out[static_cast<std::size_t>(i)];
    t.first = static_cast<int>(std::floor(a));
    const int last = std::min(n - 1, static_cast<int>(std::ceil(b)) - 1);
    for (int k = t.first; k <= last; ++k) {
      const double cover =
          std::min<double>(b, k + 1) - std::max<double>(a, k);
      t.weights.push_back(static_cast<float>(std::max(0.0, cover) /
                                             (b - a)));
    }
  }
  return out;
}

}

void
shrink_planar(const std::uint8_t* src, int c, int h, int w,
              std::uint8_t* dst, int nh, int nw)
{
  const auto ty = taps(h, nh);
  const auto tx = taps(w, nw);
  std::vector<float> rows(static_cast<std::size_t>(nh) * w);
  for (int p = 0; p < c; ++p) {
    const std::uint8_t* s = src + static_cast<std::size_t>(p) * h * w;
    // Down the columns first, then across.
    std::ranges::fill(rows, 0.0f);
    for (int y = 0; y < nh; ++y) {
      const Tap& t = ty[static_cast<std::size_t>(y)];
      float* r = rows.data() + static_cast<std::size_t>(y) * w;
      for (std::size_t k = 0; k < t.weights.size(); ++k) {
        const std::uint8_t* line =
            s + static_cast<std::size_t>(t.first + static_cast<int>(k)) * w;
        const float wt = t.weights[k];
        for (int x = 0; x < w; ++x) {
          r[x] += wt * line[x];
        }
      }
    }
    std::uint8_t* d = dst + static_cast<std::size_t>(p) * nh * nw;
    for (int y = 0; y < nh; ++y) {
      const float* r = rows.data() + static_cast<std::size_t>(y) * w;
      for (int x = 0; x < nw; ++x) {
        const Tap& t = tx[static_cast<std::size_t>(x)];
        float v = 0;
        for (std::size_t k = 0; k < t.weights.size(); ++k) {
          v += t.weights[k] * r[t.first + static_cast<int>(k)];
        }
        d[static_cast<std::size_t>(y) * nw + x] = static_cast<std::uint8_t>(
            std::clamp(std::lround(v), 0L, 255L));
      }
    }
  }
}

}
