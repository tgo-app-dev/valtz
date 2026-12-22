#include "valtz/media/splats.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>

namespace valtz::media {

namespace fs = std::filesystem;

namespace {

Error
unreadable(const std::string& why)
{
  return make_error(Code::Corrupt,
                    "not a Gaussian splat file Valtz reads: " + why);
}

using Quat = std::array<double, 4>;   // w x y z

Quat
qmul(const Quat& a, const Quat& b)
{
  return {a[0] * b[0] - a[1] * b[1] - a[2] * b[2] - a[3] * b[3],
          a[0] * b[1] + a[1] * b[0] + a[2] * b[3] - a[3] * b[2],
          a[0] * b[2] - a[1] * b[3] + a[2] * b[0] + a[3] * b[1],
          a[0] * b[3] + a[1] * b[2] - a[2] * b[1] + a[3] * b[0]};
}

Quat
qnorm(Quat q)
{
  const double l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] +
                             q[3] * q[3]);
  if (l == 0) { return {1, 0, 0, 0}; }
  for (auto& v : q) { v /= l; }
  return q;
}

// OpenCV's axes to Valtz's: -90 degrees about X.
const Quat kCvToValtz = {std::sqrt(0.5), -std::sqrt(0.5), 0, 0};
const Quat kValtzToCv = {std::sqrt(0.5), std::sqrt(0.5), 0, 0};

Quat
quat_of_rotation(const Mat4& m, double* uniform)
{
  auto len = [&](int c) {
    return std::sqrt(m[c * 4] * m[c * 4] + m[c * 4 + 1] * m[c * 4 + 1] +
                     m[c * 4 + 2] * m[c * 4 + 2]);
  };
  const double sx = len(0), sy = len(1), sz = len(2);
  if (uniform) { *uniform = std::cbrt(std::max(1e-30, sx * sy * sz)); }
  auto r = [&](int row, int col) {
    const double s = col == 0 ? sx : col == 1 ? sy : sz;
    return s == 0 ? 0 : m[col * 4 + row] / s;
  };
  const double tr = r(0, 0) + r(1, 1) + r(2, 2);
  Quat q;
  if (tr > 0) {
    const double s = std::sqrt(tr + 1) * 2;
    q = {s / 4, (r(2, 1) - r(1, 2)) / s, (r(0, 2) - r(2, 0)) / s,
         (r(1, 0) - r(0, 1)) / s};
  } else if (r(0, 0) > r(1, 1) && r(0, 0) > r(2, 2)) {
    const double s = std::sqrt(1 + r(0, 0) - r(1, 1) - r(2, 2)) * 2;
    q = {(r(2, 1) - r(1, 2)) / s, s / 4, (r(0, 1) + r(1, 0)) / s,
         (r(0, 2) + r(2, 0)) / s};
  } else if (r(1, 1) > r(2, 2)) {
    const double s = std::sqrt(1 + r(1, 1) - r(0, 0) - r(2, 2)) * 2;
    q = {(r(0, 2) - r(2, 0)) / s, (r(0, 1) + r(1, 0)) / s, s / 4,
         (r(1, 2) + r(2, 1)) / s};
  } else {
    const double s = std::sqrt(1 + r(2, 2) - r(0, 0) - r(1, 1)) * 2;
    q = {(r(1, 0) - r(0, 1)) / s, (r(0, 2) + r(2, 0)) / s,
         (r(1, 2) + r(2, 1)) / s, s / 4};
  }
  return qnorm(q);
}

Result<Splats>
read_ply(const std::vector<std::uint8_t>& b)
{
  // The header, to "end_header\n".
  const std::string magic = "end_header\n";
  auto it = std::search(b.begin(), b.end(), magic.begin(), magic.end());
  if (it == b.end()) { return unreadable("no PLY header"); }
  const std::size_t data_at = (it - b.begin()) + magic.size();
  std::istringstream h(std::string(b.begin(), b.begin() + data_at));
  std::string line;
  std::getline(h, line);
  if (line.rfind("ply", 0) != 0) { return unreadable("not a PLY"); }
  struct Prop { std::string name; int bytes; char type; };
  std::vector<Prop> props;
  std::size_t count = 0;
  bool in_vertex = false, little = false, before_vertex_data = false;
  double duration = 0;
  SplatCamera cam;
  while (std::getline(h, line)) {
    std::istringstream l(line);
    std::string w;
    l >> w;
    if (w == "comment") {
      // Valtz's own: "comment valtz moving duration <s>" (a moving
      // cloud), "comment valtz camera <eye 3> <forward 3> <up 3> <yfov>
      // <focus>" (the camera it was made from, Valtz's frame).
      std::string a, b;
      if (l >> a >> b && a == "valtz") {
        std::string c;
        double d = 0;
        if (b == "moving" && l >> c >> d && c == "duration") {
          duration = d;
        } else if (b == "camera") {
          double v[11];
          bool ok = true;
          for (double& x : v) { ok = ok && static_cast<bool>(l >> x); }
          if (ok && v[9] > 0 && v[9] < 180) {
            cam.present = true;
            cam.eye = {v[0], v[1], v[2]};
            cam.forward = {v[3], v[4], v[5]};
            cam.up = {v[6], v[7], v[8]};
            cam.yfov = v[9];
            cam.focus = v[10] > 0 ? v[10] : 1;
          }
        }
      }
    } else if (w == "format") {
      std::string f;
      l >> f;
      little = f == "binary_little_endian";
      if (!little) { return unreadable("a " + f + " PLY (binary little-"
                                       "endian is read)"); }
    } else if (w == "element") {
      std::string what;
      std::size_t n = 0;
      l >> what >> n;
      if (in_vertex) { break; }   // properties after the vertices' unused
      in_vertex = what == "vertex";
      if (in_vertex) { count = n; }
      else if (count == 0) { before_vertex_data = true; }
    } else if (w == "property" && in_vertex) {
      std::string type, name;
      l >> type >> name;
      if (type == "list") { return unreadable("a list in its vertices"); }
      int bytes = 4;
      char t = 'f';
      if (type == "double" || type == "float64") { bytes = 8; t = 'd'; }
      else if (type == "float" || type == "float32") { bytes = 4; t = 'f'; }
      else if (type == "uchar" || type == "uint8") { bytes = 1; t = 'B'; }
      else if (type == "char" || type == "int8") { bytes = 1; t = 'b'; }
      else if (type == "ushort" || type == "uint16") { bytes = 2; t = 'H'; }
      else if (type == "short" || type == "int16") { bytes = 2; t = 'h'; }
      else if (type == "uint" || type == "uint32") { bytes = 4; t = 'I'; }
      else if (type == "int" || type == "int32") { bytes = 4; t = 'i'; }
      else { return unreadable("a property of type " + type); }
      props.push_back({name, bytes, t});
    }
  }
  if (before_vertex_data) {
    return unreadable("an element before its vertices");
  }
  std::map<std::string, std::pair<std::size_t, Prop>> at;
  std::size_t stride = 0;
  for (const auto& p : props) {
    at[p.name] = {stride, p};
    stride += p.bytes;
  }
  for (const char* k : {"x", "y", "z", "scale_0", "scale_1", "scale_2",
                        "rot_0", "rot_1", "rot_2", "rot_3", "opacity",
                        "f_dc_0", "f_dc_1", "f_dc_2"}) {
    if (!at.count(k)) {
      return unreadable(std::string("no ") + k +
                        " (not a 3D Gaussian Splatting PLY)");
    }
  }
  if (count == 0) { return unreadable("no Gaussians"); }
  if (data_at + stride * count > b.size()) {
    return unreadable("its data cut short");
  }
  int rest = 0;
  while (at.count("f_rest_" + std::to_string(rest))) { ++rest; }
  Splats s;
  s.count = count;
  s.rest_per = rest;
  s.position.resize(count * 3);
  s.scale.resize(count * 3);
  s.rotation.resize(count * 4);
  s.opacity.resize(count);
  s.dc.resize(count * 3);
  s.rest.resize(count * rest);
  auto get = [&](const std::uint8_t* row, const std::string& name) {
    const auto& [off, p] = at.at(name);
    const std::uint8_t* q = row + off;
    switch (p.type) {
      case 'd': { double v; std::memcpy(&v, q, 8); return float(v); }
      case 'f': { float v; std::memcpy(&v, q, 4); return v; }
      case 'B': return float(*q);
      case 'b': return float(static_cast<std::int8_t>(*q));
      case 'H': { std::uint16_t v; std::memcpy(&v, q, 2); return float(v); }
      case 'h': { std::int16_t v; std::memcpy(&v, q, 2); return float(v); }
      case 'I': { std::uint32_t v; std::memcpy(&v, q, 4); return float(v); }
      default: { std::int32_t v; std::memcpy(&v, q, 4); return float(v); }
    }
  };
  std::vector<std::string> rest_names;
  for (int k = 0; k < rest; ++k) {
    rest_names.push_back("f_rest_" + std::to_string(k));
  }
  // Moving: all its motion or none.
  static const char* const kMotion[] = {
      "t",    "t_var", "vf_0", "vf_1", "vf_2", "vb_0", "vb_1", "vb_2",
      "wf_0", "wf_1",  "wf_2", "wb_0", "wb_1", "wb_2", "op_dc"};
  int motion = 0;
  for (const char* k : kMotion) { motion += at.count(k) ? 1 : 0; }
  if (motion != 0 && motion != 15) {
    return unreadable("part of a moving cloud's motion");
  }
  s.camera = cam;
  if (motion == 15) {
    s.moving = true;
    s.duration = duration;
    s.time.resize(count);
    s.time_var.resize(count);
    s.opacity_dc.resize(count);
    for (auto* v : {&s.vel_fwd, &s.vel_bwd, &s.omega_fwd, &s.omega_bwd}) {
      v->resize(count * 3);
    }
  }
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint8_t* row = b.data() + data_at + stride * i;
    const float x = get(row, "x"), y = get(row, "y"), z = get(row, "z");
    s.position[i * 3] = x;
    s.position[i * 3 + 1] = z;
    s.position[i * 3 + 2] = -y;
    for (int k = 0; k < 3; ++k) {
      s.scale[i * 3 + k] = get(row, "scale_" + std::to_string(k));
      s.dc[i * 3 + k] = get(row, "f_dc_" + std::to_string(k));
    }
    Quat q = qnorm({get(row, "rot_0"), get(row, "rot_1"), get(row, "rot_2"),
                    get(row, "rot_3")});
    q = qmul(kCvToValtz, q);
    for (int k = 0; k < 4; ++k) { s.rotation[i * 4 + k] = float(q[k]); }
    s.opacity[i] = get(row, "opacity");
    for (int k = 0; k < rest; ++k) {
      s.rest[i * rest + k] = get(row, rest_names[k]);
    }
    if (s.moving) {
      s.time[i] = get(row, "t");
      s.time_var[i] = get(row, "t_var");
      s.opacity_dc[i] = get(row, "op_dc");
      // Velocities turn as positions; angular ones are the Gaussian's own.
      auto cv = [&](const char* n, std::vector<float>* v) {
        const std::string b(n);
        const float vx = get(row, b + "_0"), vy = get(row, b + "_1"),
                    vz = get(row, b + "_2");
        (*v)[i * 3] = vx;
        (*v)[i * 3 + 1] = vz;
        (*v)[i * 3 + 2] = -vy;
      };
      auto own = [&](const char* n, std::vector<float>* v) {
        const std::string b(n);
        for (int k = 0; k < 3; ++k) {
          (*v)[i * 3 + k] = get(row, b + "_" + std::to_string(k));
        }
      };
      cv("vf", &s.vel_fwd);
      cv("vb", &s.vel_bwd);
      own("wf", &s.omega_fwd);
      own("wb", &s.omega_bwd);
    }
  }
  return s;
}

Result<Splats>
read_dot_splat(const std::vector<std::uint8_t>& b)
{
  if (b.empty() || b.size() % 32) {
    return unreadable("a .splat not of whole 32-byte Gaussians");
  }
  Splats s;
  s.count = b.size() / 32;
  s.position.resize(s.count * 3);
  s.scale.resize(s.count * 3);
  s.rotation.resize(s.count * 4);
  s.opacity.resize(s.count);
  s.dc.resize(s.count * 3);
  constexpr float kC0 = 0.28209479177387814f;
  for (std::size_t i = 0; i < s.count; ++i) {
    const std::uint8_t* r = b.data() + i * 32;
    float f[6];
    std::memcpy(f, r, 24);
    s.position[i * 3] = f[0];
    s.position[i * 3 + 1] = f[2];
    s.position[i * 3 + 2] = -f[1];
    for (int k = 0; k < 3; ++k) {
      s.scale[i * 3 + k] = std::log(std::max(1e-12f, f[3 + k]));
      s.dc[i * 3 + k] = (r[24 + k] / 255.f - 0.5f) / kC0;
    }
    const float a = std::clamp(r[27] / 255.f, 1e-6f, 1 - 1e-6f);
    s.opacity[i] = std::log(a / (1 - a));
    Quat q = qnorm({(r[28] - 128) / 128.0, (r[29] - 128) / 128.0,
                    (r[30] - 128) / 128.0, (r[31] - 128) / 128.0});
    q = qmul(kCvToValtz, q);
    for (int k = 0; k < 4; ++k) { s.rotation[i * 4 + k] = float(q[k]); }
  }
  return s;
}

}  // namespace

Bounds
Splats::bounds() const
{
  Bounds b;
  for (std::size_t i = 0; i < count; ++i) {
    const Vec3 p{position[i * 3], position[i * 3 + 1], position[i * 3 + 2]};
    b.add(p);
    if (moving) {
      // Where it is at either end of the clip.
      const double f = 1.0 - time[i], k = time[i];
      b.add({p.x + vel_fwd[i * 3] * f, p.y + vel_fwd[i * 3 + 1] * f,
             p.z + vel_fwd[i * 3 + 2] * f});
      b.add({p.x + vel_bwd[i * 3] * k, p.y + vel_bwd[i * 3 + 1] * k,
             p.z + vel_bwd[i * 3 + 2] * k});
    }
  }
  return b;
}

bool
is_splat_file(const fs::path& p)
{
  auto ext = p.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
  if (ext == ".splat") { return true; }
  if (ext != ".ply") { return false; }
  std::ifstream f(p, std::ios::binary);
  std::string head(4096, '\0');
  f.read(head.data(), static_cast<std::streamsize>(head.size()));
  head.resize(static_cast<std::size_t>(f.gcount()));
  return head.rfind("ply", 0) == 0 &&
         head.find("property float f_dc_0") != std::string::npos;
}

Result<Splats>
read_splats(const fs::path& path)
{
  std::ifstream f(path, std::ios::binary);
  if (!f) { return make_error(Code::NotFound, "cannot open " +
                                                  path.string()); }
  std::vector<std::uint8_t> b((std::istreambuf_iterator<char>(f)),
                              std::istreambuf_iterator<char>());
  auto ext = path.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
  if (ext == ".splat") { return read_dot_splat(b); }
  return read_ply(b);
}

namespace {

// The camera's comment, placed by `m` (a turn, a scale, a move).
std::string
camera_comment(const SplatCamera& c, const Mat4& m)
{
  auto dir = [&](const Vec3& v) {
    const Vec3 o = mat4_point(m, {0, 0, 0});
    const Vec3 p = mat4_point(m, v);
    Vec3 d{p.x - o.x, p.y - o.y, p.z - o.z};
    const double l = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    return l > 0 ? Vec3{d.x / l, d.y / l, d.z / l} : v;
  };
  const Vec3 e = mat4_point(m, c.eye);
  const Vec3 f = dir(c.forward), u = dir(c.up);
  // The focus scaled as the cloud is.
  const Vec3 o = mat4_point(m, {0, 0, 0});
  const Vec3 x = mat4_point(m, {1, 0, 0});
  const double k = std::sqrt((x.x - o.x) * (x.x - o.x) +
                             (x.y - o.y) * (x.y - o.y) +
                             (x.z - o.z) * (x.z - o.z));
  std::ostringstream s;
  s.precision(9);
  s << "comment valtz camera " << e.x << ' ' << e.y << ' ' << e.z << ' '
    << f.x << ' ' << f.y << ' ' << f.z << ' ' << u.x << ' ' << u.y << ' '
    << u.z << ' ' << c.yfov << ' ' << c.focus * k << "\n";
  return s.str();
}

}  // namespace

Status
write_splats_ply(const std::vector<std::pair<const Splats*, Mat4>>& clouds,
                 const fs::path& path, bool* kept_rest)
{
  std::size_t n = 0;
  int rest = -1;
  bool turned = false;
  for (const auto& [c, m] : clouds) {
    if (c->moving) {
      return make_error(Code::InvalidArgument,
                        "a moving cloud is baked before it is written");
    }
    n += c->count;
    rest = rest < 0 ? c->rest_per : std::min(rest, c->rest_per);
    double u = 1;
    const Quat q = quat_of_rotation(m, &u);
    if (std::abs(std::abs(q[0]) - 1) > 1e-9) { turned = true; }
  }
  if (rest < 0 || turned) { rest = 0; }
  if (kept_rest) {
    *kept_rest = !turned;
  }
  std::ostringstream h;
  h << "ply\nformat binary_little_endian 1.0\n";
  if (!clouds.empty() && clouds[0].first->camera.present) {
    h << camera_comment(clouds[0].first->camera, clouds[0].second);
  }
  h << "element vertex " << n
    << "\nproperty float x\nproperty float y\nproperty float z\n"
    << "property float nx\nproperty float ny\nproperty float nz\n"
    << "property float f_dc_0\nproperty float f_dc_1\n"
    << "property float f_dc_2\n";
  for (int k = 0; k < rest; ++k) { h << "property float f_rest_" << k
                                     << "\n"; }
  h << "property float opacity\nproperty float scale_0\n"
    << "property float scale_1\nproperty float scale_2\n"
    << "property float rot_0\nproperty float rot_1\nproperty float rot_2\n"
    << "property float rot_3\nend_header\n";
  const fs::path tmp = path.string() + ".partial";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) { return make_error(Code::Io, "cannot write " + tmp.string()); }
    const std::string head = h.str();
    f.write(head.data(), static_cast<std::streamsize>(head.size()));
    std::vector<float> row(17 + rest);
    for (const auto& [c, m] : clouds) {
      double u = 1;
      const Quat mq = quat_of_rotation(m, &u);
      const float lu = static_cast<float>(std::log(u));
      for (std::size_t i = 0; i < c->count; ++i) {
        const Vec3 p = mat4_point(m, {c->position[i * 3],
                                      c->position[i * 3 + 1],
                                      c->position[i * 3 + 2]});
        // Valtz's (x, y, z) back to OpenCV's (x, -z, y).
        row[0] = float(p.x);
        row[1] = float(-p.z);
        row[2] = float(p.y);
        row[3] = row[4] = row[5] = 0;
        for (int k = 0; k < 3; ++k) { row[6 + k] = c->dc[i * 3 + k]; }
        for (int k = 0; k < rest; ++k) {
          row[9 + k] = c->rest[i * c->rest_per + k];
        }
        const std::size_t o = 9 + rest;
        row[o] = c->opacity[i];
        for (int k = 0; k < 3; ++k) { row[o + 1 + k] = c->scale[i * 3 + k] +
                                                       lu; }
        Quat q = {c->rotation[i * 4], c->rotation[i * 4 + 1],
                  c->rotation[i * 4 + 2], c->rotation[i * 4 + 3]};
        q = qnorm(qmul(kValtzToCv, qmul(mq, q)));
        for (int k = 0; k < 4; ++k) { row[o + 4 + k] = float(q[k]); }
        f.write(reinterpret_cast<const char*>(row.data()),
                static_cast<std::streamsize>(row.size() * 4));
      }
    }
    if (!f) { return make_error(Code::Io, "cannot write " + tmp.string()); }
  }
  std::error_code ec;
  fs::rename(tmp, path, ec);
  if (ec) { return make_error(Code::Io, "cannot write " + path.string()); }
  return {};
}

Status
write_vsplat(const Splats& s, const fs::path& path)
{
  const fs::path tmp = path.string() + ".partial";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) { return make_error(Code::Io, "cannot write " + tmp.string()); }
    const std::uint32_t head[4] = {0x4C505356u /* "VSPL" */, 1,
                                   static_cast<std::uint32_t>(s.count),
                                   s.moving ? 1u : 0u};
    f.write(reinterpret_cast<const char*>(head), sizeof head);
    const Bounds b = s.bounds();
    const float bb[8] = {float(b.lo.x), float(b.lo.y), float(b.lo.z),
                         float(b.hi.x), float(b.hi.y), float(b.hi.z),
                         s.moving ? float(s.duration) : 0.f, 0};
    f.write(reinterpret_cast<const char*>(bb), sizeof bb);
    constexpr float kC0 = 0.28209479177387814f;
    std::vector<float> rows(s.count * 16);
    for (std::size_t i = 0; i < s.count; ++i) {
      float* r = rows.data() + i * 16;
      r[0] = s.position[i * 3];
      r[1] = s.position[i * 3 + 1];
      r[2] = s.position[i * 3 + 2];
      r[3] = 1 / (1 + std::exp(-s.opacity[i]));
      for (int k = 0; k < 3; ++k) { r[4 + k] = std::exp(s.scale[i * 3 + k]); }
      r[7] = 0;
      // x y z w for the GPU (stored w x y z), made unit: 3DGS keeps its
      // quaternions as trained, unnormalized.
      const float* q = s.rotation.data() + i * 4;
      const float len = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] +
                                  q[3] * q[3]);
      const float k = len > 1e-12f ? 1 / len : 0;
      r[8] = q[1] * k;
      r[9] = q[2] * k;
      r[10] = q[3] * k;
      r[11] = len > 1e-12f ? q[0] * k : 1;
      for (int k = 0; k < 3; ++k) {
        r[12 + k] = std::clamp(0.5f + kC0 * s.dc[i * 3 + k], 0.f, 1.f);
      }
      r[15] = 1;
    }
    f.write(reinterpret_cast<const char*>(rows.data()),
            static_cast<std::streamsize>(rows.size() * 4));
    if (s.moving) {
      // The motion, after the rows: 16 floats a Gaussian.
      for (std::size_t i = 0; i < s.count; ++i) {
        float* r = rows.data() + i * 16;
        for (int k = 0; k < 3; ++k) {
          r[k] = s.vel_fwd[i * 3 + k];
          r[4 + k] = s.vel_bwd[i * 3 + k];
          r[8 + k] = s.omega_fwd[i * 3 + k];
          r[12 + k] = s.omega_bwd[i * 3 + k];
        }
        r[3] = s.time[i];
        r[7] = s.time_var[i];
        r[11] = kC0 * s.opacity_dc[i];
        r[15] = 0;
      }
      f.write(reinterpret_cast<const char*>(rows.data()),
              static_cast<std::streamsize>(rows.size() * 4));
    }
    if (!f) { return make_error(Code::Io, "cannot write " + tmp.string()); }
  }
  std::error_code ec;
  fs::rename(tmp, path, ec);
  if (ec) { return make_error(Code::Io, "cannot write " + path.string()); }
  return {};
}

Status
write_moving_splats(const Splats& c, const fs::path& path)
{
  if (!c.moving) { return write_splats_ply({{&c, mat4_identity()}}, path); }
  const int rest = c.rest_per;
  std::ostringstream h;
  h << "ply\nformat binary_little_endian 1.0\n"
    << "comment valtz moving duration " << c.duration << "\n";
  if (c.camera.present) {
    h << camera_comment(c.camera, mat4_identity());
  }
  h
    << "element vertex " << c.count
    << "\nproperty float x\nproperty float y\nproperty float z\n"
    << "property float nx\nproperty float ny\nproperty float nz\n"
    << "property float f_dc_0\nproperty float f_dc_1\n"
    << "property float f_dc_2\n";
  for (int k = 0; k < rest; ++k) {
    h << "property float f_rest_" << k << "\n";
  }
  h << "property float opacity\nproperty float scale_0\n"
    << "property float scale_1\nproperty float scale_2\n"
    << "property float rot_0\nproperty float rot_1\nproperty float rot_2\n"
    << "property float rot_3\nproperty float t\nproperty float t_var\n";
  for (const char* v : {"vf", "vb", "wf", "wb"}) {
    for (int k = 0; k < 3; ++k) {
      h << "property float " << v << "_" << k << "\n";
    }
  }
  h << "property float op_dc\nend_header\n";
  const fs::path tmp = path.string() + ".partial";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) { return make_error(Code::Io, "cannot write " + tmp.string()); }
    const std::string head = h.str();
    f.write(head.data(), static_cast<std::streamsize>(head.size()));
    std::vector<float> row(17 + rest + 15);
    for (std::size_t i = 0; i < c.count; ++i) {
      // Valtz's (x, y, z) back to OpenCV's (x, -z, y), velocities too.
      auto cv = [&](const std::vector<float>& v, float* o) {
        o[0] = v[i * 3];
        o[1] = -v[i * 3 + 2];
        o[2] = v[i * 3 + 1];
      };
      cv(c.position, &row[0]);
      row[3] = row[4] = row[5] = 0;
      for (int k = 0; k < 3; ++k) { row[6 + k] = c.dc[i * 3 + k]; }
      for (int k = 0; k < rest; ++k) {
        row[9 + k] = c.rest[i * c.rest_per + k];
      }
      std::size_t o = 9 + rest;
      row[o] = c.opacity[i];
      for (int k = 0; k < 3; ++k) { row[o + 1 + k] = c.scale[i * 3 + k]; }
      Quat q = {c.rotation[i * 4], c.rotation[i * 4 + 1],
                c.rotation[i * 4 + 2], c.rotation[i * 4 + 3]};
      q = qnorm(qmul(kValtzToCv, q));
      for (int k = 0; k < 4; ++k) { row[o + 4 + k] = float(q[k]); }
      o += 8;
      row[o] = c.time[i];
      row[o + 1] = c.time_var[i];
      cv(c.vel_fwd, &row[o + 2]);
      cv(c.vel_bwd, &row[o + 5]);
      for (int k = 0; k < 3; ++k) {
        row[o + 8 + k] = c.omega_fwd[i * 3 + k];
        row[o + 11 + k] = c.omega_bwd[i * 3 + k];
      }
      row[o + 14] = c.opacity_dc[i];
      f.write(reinterpret_cast<const char*>(row.data()),
              static_cast<std::streamsize>(row.size() * 4));
    }
    if (!f) { return make_error(Code::Io, "cannot write " + tmp.string()); }
  }
  std::error_code ec;
  fs::rename(tmp, path, ec);
  if (ec) { return make_error(Code::Io, "cannot write " + path.string()); }
  return {};
}

Splats
bake_splats(const Splats& c, double t, float min_opacity)
{
  if (!c.moving) { return c; }
  t = std::clamp(t, 0.0, 1.0);
  constexpr float kC0 = 0.28209479177387814f;
  const float tf = static_cast<float>(t);
  // vpipe's bake_at_time (the reference's transform_to_target_time, then
  // the renderer's opacity SH), in f32, opacity as Valtz keeps it: logit.
  std::vector<float> op(c.count);
  std::size_t kept = 0;
  for (std::size_t i = 0; i < c.count; ++i) {
    const float dt = tf - c.time[i];
    const float o = 1 / (1 + std::exp(-c.opacity[i]));
    op[i] = std::clamp(o * std::exp(-0.5f * dt * dt / c.time_var[i]) +
                           kC0 * c.opacity_dc[i],
                       0.0f, 1.0f);
    kept += op[i] >= min_opacity ? 1 : 0;
  }
  Splats s;
  s.count = kept;
  s.rest_per = c.rest_per;
  s.camera = c.camera;
  s.position.resize(kept * 3);
  s.scale.resize(kept * 3);
  s.rotation.resize(kept * 4);
  s.opacity.resize(kept);
  s.dc.resize(kept * 3);
  s.rest.resize(kept * static_cast<std::size_t>(c.rest_per));
  std::size_t k = 0;
  for (std::size_t i = 0; i < c.count; ++i) {
    if (op[i] < min_opacity) { continue; }
    const float dt = tf - c.time[i];
    const bool fwd = dt >= 0;
    const float ad = std::fabs(dt);
    const float* v = &(fwd ? c.vel_fwd : c.vel_bwd)[i * 3];
    const float* w = &(fwd ? c.omega_fwd : c.omega_bwd)[i * 3];
    for (int a = 0; a < 3; ++a) {
      s.position[k * 3 + a] = c.position[i * 3 + a] + v[a] * ad;
      s.scale[k * 3 + a] = c.scale[i * 3 + a];
      s.dc[k * 3 + a] = c.dc[i * 3 + a];
    }
    // angle_axis_to_quaternion(w |dt|), as vpipe's.
    const float ax[3] = {w[0] * ad, w[1] * ad, w[2] * ad};
    const float ang = std::sqrt(ax[0] * ax[0] + ax[1] * ax[1] +
                                ax[2] * ax[2]);
    const float hh = 0.5f * ang;
    float sn = std::sin(hh), cs = std::cos(hh);
    if (ang < 1e-6f) {
      sn = hh - 0.5f * hh * hh * hh;
      cs = 1.0f - 0.5f * hh * hh;
    }
    const float nrm = std::max(ang, 1e-12f);
    const Quat r = {cs, sn * ax[0] / nrm, sn * ax[1] / nrm,
                    sn * ax[2] / nrm};
    const Quat q = qmul({c.rotation[i * 4], c.rotation[i * 4 + 1],
                         c.rotation[i * 4 + 2], c.rotation[i * 4 + 3]},
                        r);
    for (int a = 0; a < 4; ++a) { s.rotation[k * 4 + a] = float(q[a]); }
    // Its opacity as the logit Valtz keeps (clamped off 0 and 1).
    const float o = std::clamp(op[i], 1e-6f, 1 - 1e-6f);
    s.opacity[k] = std::log(o / (1 - o));
    std::copy_n(&c.rest[i * static_cast<std::size_t>(c.rest_per)],
                c.rest_per,
                &s.rest[k * static_cast<std::size_t>(c.rest_per)]);
    ++k;
  }
  return s;
}

}  // namespace valtz::media
