#include "engine/vpipe/moving-cloud.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>

namespace valtz::engine::vp {

namespace {

// An item's floats, checked: F32, `per` a Gaussian (n of them, or n set).
Result<std::vector<float>>
floats_(const std::map<std::string, TensorPtr>& items, const char* name,
        std::size_t per, std::size_t* n)
{
  auto it = items.find(name);
  if (it == items.end() || !it->second) {
    return make_error(Code::Corrupt,
                      std::format("the cloud has no \"{}\"", name));
  }
  const Tensor& t = *it->second;
  if (t.dtype != Tensor::DType::F32 || !t.contiguous() ||
      (t.data == nullptr && t.element_count() > 0)) {
    return make_error(Code::Corrupt,
                      std::format("the cloud's \"{}\" is not F32", name));
  }
  const std::size_t count = t.element_count();
  if (per == 0 || count % per != 0 ||
      (*n != 0 && count / per != *n)) {
    return make_error(Code::Corrupt,
                      std::format("the cloud's \"{}\" holds {} values, not "
                                  "{} a Gaussian", name, count, per));
  }
  *n = count / per;
  std::vector<float> v(count);
  if (count > 0) { std::memcpy(v.data(), t.data, count * sizeof(float)); }
  return v;
}

}  // namespace

Result<media::Splats>
moving_cloud(const std::map<std::string, TensorPtr>& items, double duration)
{
  std::size_t n = 0;
  VALTZ_ASSIGN(const std::vector<float> pos, floats_(items, "positions", 3,
                                                     &n));
  VALTZ_ASSIGN(const std::vector<float> scl, floats_(items, "scales", 3, &n));
  VALTZ_ASSIGN(const std::vector<float> rot,
               floats_(items, "rotations", 4, &n));
  VALTZ_ASSIGN(const std::vector<float> opa,
               floats_(items, "opacities", 1, &n));
  if (n == 0) {
    return make_error(Code::Corrupt, "the cloud holds no Gaussians");
  }
  // The colour's K coefficients a channel: its DC term is the first.
  std::size_t shn = n;
  auto sh_it = items.find("sh");
  const std::size_t sh_count =
      sh_it != items.end() && sh_it->second ? sh_it->second->element_count()
                                            : 0;
  if (sh_count == 0 || sh_count % (n * 3) != 0) {
    return make_error(Code::Corrupt, "the cloud's \"sh\" is not [N, K, 3]");
  }
  const std::size_t K = sh_count / (n * 3);
  VALTZ_ASSIGN(const std::vector<float> sh,
               floats_(items, "sh", K * 3, &shn));

  media::Splats s;
  s.count = n;
  s.position.resize(n * 3);
  s.scale.resize(n * 3);
  s.rotation.resize(n * 4);
  s.opacity.resize(n);
  s.dc.resize(n * 3);
  // glTF's (x, y, z) at Valtz's (x, -z, y): +90 degrees about X.
  constexpr double h = 0.70710678118654752;
  auto turn = [](const std::vector<float>& v, std::vector<float>* o,
                 std::size_t i) {
    (*o)[i * 3] = v[i * 3];
    (*o)[i * 3 + 1] = -v[i * 3 + 2];
    (*o)[i * 3 + 2] = v[i * 3 + 1];
  };
  for (std::size_t i = 0; i < n; ++i) {
    turn(pos, &s.position, i);
    for (int k = 0; k < 3; ++k) {
      s.scale[i * 3 + k] = std::log(std::max(1e-12f, scl[i * 3 + k]));
      s.dc[i * 3 + k] = sh[i * K * 3 + k];
    }
    // (h, h, 0, 0) * q, its w x y z.
    const double w = rot[i * 4], x = rot[i * 4 + 1], y = rot[i * 4 + 2],
                 z = rot[i * 4 + 3];
    s.rotation[i * 4] = static_cast<float>(h * (w - x));
    s.rotation[i * 4 + 1] = static_cast<float>(h * (x + w));
    s.rotation[i * 4 + 2] = static_cast<float>(h * (y - z));
    s.rotation[i * 4 + 3] = static_cast<float>(h * (z + y));
    const float o = std::clamp(opa[i], 1e-6f, 1 - 1e-6f);
    s.opacity[i] = std::log(o / (1 - o));
  }
  if (items.find("times") == items.end()) { return s; }
  // The motion: all seven or none.
  VALTZ_ASSIGN(s.time, floats_(items, "times", 1, &n));
  VALTZ_ASSIGN(s.time_var, floats_(items, "time_variances", 1, &n));
  VALTZ_ASSIGN(const std::vector<float> vf,
               floats_(items, "velocities_forward", 3, &n));
  VALTZ_ASSIGN(const std::vector<float> vb,
               floats_(items, "velocities_backward", 3, &n));
  VALTZ_ASSIGN(s.omega_fwd,
               floats_(items, "angular_velocities_forward", 3, &n));
  VALTZ_ASSIGN(s.omega_bwd,
               floats_(items, "angular_velocities_backward", 3, &n));
  std::size_t on = n;
  auto op_it = items.find("opacity_sh");
  const std::size_t op_count =
      op_it != items.end() && op_it->second ? op_it->second->element_count()
                                            : 0;
  if (op_count == 0 || op_count % n != 0) {
    return make_error(Code::Corrupt,
                      "the cloud's \"opacity_sh\" is not [N, K]");
  }
  const std::size_t OK = op_count / n;
  VALTZ_ASSIGN(const std::vector<float> op,
               floats_(items, "opacity_sh", OK, &on));
  s.moving = true;
  s.duration = std::max(0.0, duration);
  s.vel_fwd.resize(n * 3);
  s.vel_bwd.resize(n * 3);
  s.opacity_dc.resize(n);
  for (std::size_t i = 0; i < n; ++i) {
    turn(vf, &s.vel_fwd, i);
    turn(vb, &s.vel_bwd, i);
    s.opacity_dc[i] = op[i * OK];
  }
  return s;
}

}  // namespace valtz::engine::vp
