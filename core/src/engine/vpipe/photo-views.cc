#include "engine/vpipe/photo-views.h"

#include "valtz/media/splats.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace valtz::engine::vp {

namespace {

// A tensor's planes [.., H, W] as f32 (f32 or f16 in).
bool
planes_f32(const Tensor& t, std::vector<float>* out, int* w, int* h)
{
  if (t.shape.size() < 2 || t.data == nullptr || !t.contiguous()) {
    return false;
  }
  *h = static_cast<int>(t.shape[t.shape.size() - 2]);
  *w = static_cast<int>(t.shape.back());
  const std::size_t n = std::size_t(*w) * std::size_t(*h);
  if (n == 0) { return false; }
  out->resize(n);
  if (t.dtype == Tensor::DType::F32 && t.byte_size >= n * 4) {
    std::memcpy(out->data(), t.data, n * 4);
    return true;
  }
  if (t.dtype == Tensor::DType::F16 && t.byte_size >= n * 2) {
    const auto* p = reinterpret_cast<const _Float16*>(t.data);
    for (std::size_t i = 0; i < n; ++i) { (*out)[i] = float(p[i]); }
    return true;
  }
  return false;
}

}  // namespace

std::vector<CameraView>
camera_views(const std::vector<Json>& records)
{
  std::vector<CameraView> out;
  for (const Json& r : records) {
    const Json vs = jget(r, "views", Json::array());
    if (!vs.is_array()) { continue; }
    for (const Json& v : vs) {
      CameraView c;
      c.width = jget(v, "width", 0);
      c.height = jget(v, "height", 0);
      const Json k = jget(v, "intrinsics", Json());
      if (k.is_array() && k.size() == 9) {
        for (int i = 0; i < 9; ++i) { c.K[i] = k[i].get<double>(); }
        c.has_k = true;
      }
      const Json e = jget(v, "extrinsics", Json());
      if (e.is_array() && e.size() == 16) {
        for (int i = 0; i < 16; ++i) { c.w2c[i] = e[i].get<double>(); }
        c.has_w2c = true;
      }
      out.push_back(c);
    }
  }
  return out;
}

std::vector<CameraView>
cameras_of_depth(const std::vector<TensorPtr>& depth)
{
  std::vector<CameraView> out;
  for (const auto& d : depth) {
    if (!d || d->shape.size() < 2) return {};
    const double f = jget(d->meta, "focal_length_px", 0.0);
    if (!(f > 0)) return {};
    CameraView c;
    c.width = static_cast<int>(d->shape.back());
    c.height = static_cast<int>(d->shape[d->shape.size() - 2]);
    c.has_k = true;
    c.has_w2c = true;
    c.K = {f, 0, 0.5 * c.width, 0, f, 0.5 * c.height, 0, 0, 1};
    out.push_back(c);
  }
  return out;
}

Result<std::vector<media::PhotoView>>
photo_views(const std::vector<TensorPtr>& depth,
            const std::vector<TensorPtr>& confidence,
            const std::vector<TensorPtr>& pixels,
            const std::vector<CameraView>& cameras,
            const std::vector<TensorPtr>& sky)
{
  if (depth.empty()) {
    return make_error(Code::Engine, "the photo's depth never came");
  }
  std::vector<media::PhotoView> out;
  for (std::size_t i = 0; i < depth.size(); ++i) {
    media::PhotoView v;
    if (!depth[i] ||
        !planes_f32(*depth[i], &v.depth, &v.width, &v.height)) {
      return make_error(Code::Engine, "a view's depth was not read");
    }
    if (i < confidence.size() && confidence[i]) {
      int w = 0, h = 0;
      if (!planes_f32(*confidence[i], &v.confidence, &w, &h) ||
          w != v.width || h != v.height) {
        v.confidence.clear();
      }
    }
    // Its sky score, where the model gives one (DA3 Mono / Metric).
    if (i < sky.size() && sky[i]) {
      int w = 0, h = 0;
      if (!planes_f32(*sky[i], &v.sky, &w, &h) || w != v.width ||
          h != v.height) {
        v.sky.clear();
      }
    }
    if (i >= cameras.size() || !cameras[i].has_k) {
      return make_error(Code::Engine, "a view came without its camera");
    }
    const CameraView& c = cameras[i];
    v.K = c.K;
    // K in the camera record's pixels, the depth's possibly another size.
    if (c.width > 0 && c.height > 0 &&
        (c.width != v.width || c.height != v.height)) {
      const double sx = double(v.width) / c.width;
      const double sy = double(v.height) / c.height;
      v.K[0] *= sx;
      v.K[2] *= sx;
      v.K[4] *= sy;
      v.K[5] *= sy;
    }
    v.w2c = c.w2c;
    // Its pixels: u8 planes [C, H, W], C 3 or 4 (an alpha left out) --
    // read by their strides: load-image pads a row to its decoder's
    // pitch (an odd-width picture's rows are longer than its width).
    if (i < pixels.size() && pixels[i] && pixels[i]->data &&
        pixels[i]->dtype == Tensor::DType::U8 &&
        pixels[i]->shape.size() >= 3) {
      const Tensor& p = *pixels[i];
      const auto& sh = p.shape;
      const std::size_t r = sh.size();
      const std::int64_t ch = sh[r - 3], ph = sh[r - 2], pw = sh[r - 1];
      std::int64_t sc = ph * pw, sy = pw, sx = 1;
      if (p.strides.size() == r) {
        sc = p.strides[r - 3];
        sy = p.strides[r - 2];
        sx = p.strides[r - 1];
      }
      const std::int64_t last = 2 * sc + (ph - 1) * sy + (pw - 1) * sx;
      if (ch >= 3 && ph > 0 && pw > 0 && sc >= 0 && sy >= 0 && sx >= 0 &&
          static_cast<std::size_t>(last) < p.byte_size) {
        const std::size_t plane = std::size_t(pw) * std::size_t(ph);
        v.rgb.resize(plane * 3);
        for (std::int64_t c = 0; c < 3; ++c) {
          for (std::int64_t y = 0; y < ph; ++y) {
            const std::uint8_t* row = p.data + c * sc + y * sy;
            std::uint8_t* out = v.rgb.data() + c * plane + y * pw;
            for (std::int64_t x = 0; x < pw; ++x) out[x] = row[x * sx];
          }
        }
        v.rgb_width = static_cast<int>(pw);
        v.rgb_height = static_cast<int>(ph);
      }
    }
    out.push_back(std::move(v));
  }
  return out;
}

Status
stamp_camera(const std::filesystem::path& ply, const CameraView& view,
             double far_keep)
{
  if (!view.has_k) { return {}; }
  VALTZ_ASSIGN(media::Splats s, media::read_splats(ply));
  s.camera = media::photo_camera(view.K, view.w2c, view.height);
  if (far_keep < 1 && s.count > 0) {
    const media::SplatCamera& c = s.camera;
    std::vector<float> d(s.count);
    for (std::size_t i = 0; i < s.count; ++i) {
      d[i] = float((s.position[i * 3] - c.eye.x) * c.forward.x +
                   (s.position[i * 3 + 1] - c.eye.y) * c.forward.y +
                   (s.position[i * 3 + 2] - c.eye.z) * c.forward.z);
    }
    std::vector<float> sorted = d;
    const auto k = static_cast<std::size_t>(far_keep * double(s.count - 1));
    std::nth_element(sorted.begin(), sorted.begin() + std::ptrdiff_t(k),
                     sorted.end());
    const float lim = sorted[k];
    media::Splats kept;
    kept.rest_per = s.rest_per;
    kept.camera = s.camera;
    for (std::size_t i = 0; i < s.count; ++i) {
      if (!(d[i] <= lim)) { continue; }
      auto take = [&](std::vector<float>& to, const std::vector<float>& from,
                      std::size_t per) {
        to.insert(to.end(), from.begin() + std::ptrdiff_t(i * per),
                  from.begin() + std::ptrdiff_t((i + 1) * per));
      };
      take(kept.position, s.position, 3);
      take(kept.scale, s.scale, 3);
      take(kept.rotation, s.rotation, 4);
      take(kept.opacity, s.opacity, 1);
      take(kept.dc, s.dc, 3);
      if (s.rest_per > 0) {
        take(kept.rest, s.rest, std::size_t(s.rest_per));
      }
    }
    kept.count = kept.opacity.size();
    s = std::move(kept);
  }
  s.camera.focus = media::focus_of(s, s.camera);
  return media::write_splats_ply({{&s, media::mat4_identity()}}, ply);
}

}  // namespace valtz::engine::vp
