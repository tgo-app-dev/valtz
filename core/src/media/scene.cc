#include "valtz/media/scene.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <cstdio>
#include <functional>
#include <set>

namespace valtz::media {

namespace {

constexpr double kPi = 3.14159265358979323846;
double rad(double d) { return d * kPi / 180.0; }
double deg(double r) { return r * 180.0 / kPi; }

// What a reader did not read, kept: every key but `known`.
Json
rest_of(const Json& j, std::initializer_list<const char*> known)
{
  Json r = Json::object();
  if (!j.is_object()) { return r; }
  for (auto it = j.begin(); it != j.end(); ++it) {
    if (std::none_of(known.begin(), known.end(),
                     [&](const char* k) { return it.key() == k; })) {
      r[it.key()] = it.value();
    }
  }
  return r;
}

void
put_rest(Json& j, const Json& rest)
{
  if (!rest.is_object()) { return; }
  for (auto it = rest.begin(); it != rest.end(); ++it) {
    if (!j.contains(it.key())) { j[it.key()] = it.value(); }
  }
}

Json
vec(const Vec3& v)
{
  return Json::array({v.x, v.y, v.z});
}

Vec3
vec_of(const Json& j, Vec3 fallback)
{
  if (!j.is_array() || j.size() != 3) { return fallback; }
  for (const auto& e : j) {
    if (!e.is_number()) { return fallback; }
  }
  return {j[0].get<double>(), j[1].get<double>(), j[2].get<double>()};
}

template <std::size_t N>
std::array<double, N>
arr_of(const Json& j, std::array<double, N> fallback)
{
  if (!j.is_array() || j.size() != N) { return fallback; }
  std::array<double, N> a{};
  for (std::size_t i = 0; i < N; ++i) {
    if (!j[i].is_number()) { return fallback; }
    a[i] = j[i].get<double>();
  }
  return a;
}

template <std::size_t N>
Json
arr(const std::array<double, N>& a)
{
  Json j = Json::array();
  for (double v : a) { j.push_back(v); }
  return j;
}

Json
to_json_transform(const Transform& t)
{
  Json j = Json::object();
  if (!(t.t == Vec3{})) { j["t"] = vec(t.t); }
  if (!(t.r == Vec3{})) { j["r"] = vec(t.r); }
  if (!(t.s == Vec3{1, 1, 1})) { j["s"] = vec(t.s); }
  return j;
}

Transform
transform_from_json(const Json& j)
{
  Transform t;
  t.t = vec_of(jget(j, "t", Json()), {});
  t.r = vec_of(jget(j, "r", Json()), {});
  t.s = vec_of(jget(j, "s", Json()), {1, 1, 1});
  return t;
}

const char* kKinds[] = {"group", "mesh", "gaussians", "primitive",
                        "camera", "light"};

}  // namespace

Mat4
mat4_identity()
{
  return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
}

Mat4
mat4_mul(const Mat4& a, const Mat4& b)
{
  Mat4 m{};
  for (int c = 0; c < 4; ++c) {
    for (int r = 0; r < 4; ++r) {
      double s = 0;
      for (int k = 0; k < 4; ++k) { s += a[k * 4 + r] * b[c * 4 + k]; }
      m[c * 4 + r] = s;
    }
  }
  return m;
}

Vec3
mat4_point(const Mat4& m, const Vec3& p)
{
  return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12],
          m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
          m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]};
}

Mat4
matrix(const Transform& t)
{
  // R = Rz Ry Rx: turned about X first, then Y, then Z (Blender's XYZ).
  const double cx = std::cos(rad(t.r.x)), sx = std::sin(rad(t.r.x));
  const double cy = std::cos(rad(t.r.y)), sy = std::sin(rad(t.r.y));
  const double cz = std::cos(rad(t.r.z)), sz = std::sin(rad(t.r.z));
  const double r00 = cy * cz, r01 = sx * sy * cz - cx * sz,
               r02 = cx * sy * cz + sx * sz;
  const double r10 = cy * sz, r11 = sx * sy * sz + cx * cz,
               r12 = cx * sy * sz - sx * cz;
  const double r20 = -sy, r21 = sx * cy, r22 = cx * cy;
  return {r00 * t.s.x, r10 * t.s.x, r20 * t.s.x, 0,
          r01 * t.s.y, r11 * t.s.y, r21 * t.s.y, 0,
          r02 * t.s.z, r12 * t.s.z, r22 * t.s.z, 0,
          t.t.x,       t.t.y,       t.t.z,       1};
}

Transform
transform_of(const Mat4& m)
{
  Transform t;
  t.t = {m[12], m[13], m[14]};
  auto len = [](double a, double b, double c) {
    return std::sqrt(a * a + b * b + c * c);
  };
  double sx = len(m[0], m[1], m[2]);
  const double sy = len(m[4], m[5], m[6]);
  const double sz = len(m[8], m[9], m[10]);
  // A mirror: one axis's scale negative (the determinant's sign).
  const double det = m[0] * (m[5] * m[10] - m[9] * m[6]) -
                     m[4] * (m[1] * m[10] - m[9] * m[2]) +
                     m[8] * (m[1] * m[6] - m[5] * m[2]);
  if (det < 0) { sx = -sx; }
  t.s = {sx, sy, sz};
  auto r = [&](int row, int col) {
    const double s = col == 0 ? sx : col == 1 ? sy : sz;
    return s == 0 ? 0.0 : m[col * 4 + row] / s;
  };
  const double s = std::clamp(-r(2, 0), -1.0, 1.0);
  t.r.y = deg(std::asin(s));
  if (std::abs(s) < 0.999999) {
    t.r.x = deg(std::atan2(r(2, 1), r(2, 2)));
    t.r.z = deg(std::atan2(r(1, 0), r(0, 0)));
  } else {
    // Gimbal lock: Z carries the turn.
    t.r.x = 0;
    t.r.z = deg(std::atan2(-r(0, 1), r(1, 1)));
  }
  auto clean = [](double v) { return std::abs(v) < 1e-9 ? 0.0 : v; };
  t.t = {clean(t.t.x), clean(t.t.y), clean(t.t.z)};
  t.r = {clean(t.r.x), clean(t.r.y), clean(t.r.z)};
  return t;
}

Transform
lerp(const Transform& a, const Transform& b, double t)
{
  auto l = [t](const Vec3& x, const Vec3& y) {
    return Vec3{x.x + (y.x - x.x) * t, x.y + (y.y - x.y) * t,
                x.z + (y.z - x.z) * t};
  };
  return {l(a.t, b.t), l(a.r, b.r), l(a.s, b.s)};
}

Transform
spline(const Transform& p, const Transform& a, const Transform& b,
       const Transform& n, const SplineSpan& sp)
{
  auto v = [&](const Vec3& P, const Vec3& A, const Vec3& B, const Vec3& N) {
    return Vec3{spline(P.x, A.x, B.x, N.x, sp), spline(P.y, A.y, B.y, N.y, sp),
                spline(P.z, A.z, B.z, N.z, sp)};
  };
  return {v(p.t, a.t, b.t, n.t), v(p.r, a.r, b.r, n.r),
          v(p.s, a.s, b.s, n.s)};
}

const char*
to_str(SceneObjectKind k)
{
  return kKinds[static_cast<int>(k)];
}

SceneObjectKind
scene_object_kind_from_str(const std::string& s)
{
  for (int i = 0; i < 6; ++i) {
    if (s == kKinds[i]) { return static_cast<SceneObjectKind>(i); }
  }
  return SceneObjectKind::Group;
}

const std::vector<std::string>&
primitive_shapes()
{
  static const std::vector<std::string> s = {"cube", "cylinder", "capsule",
                                             "cone", "sphere"};
  return s;
}

const std::vector<std::string>&
light_types()
{
  static const std::vector<std::string> s = {"point", "sun", "spot",
                                             "area"};
  return s;
}

const std::vector<std::string>&
area_shapes()
{
  static const std::vector<std::string> s = {"square", "rectangle", "disk",
                                             "ellipse"};
  return s;
}

// The sensor across the frame's longer side: its height the sensor's
// over the aspect on a wide frame, the sensor itself on a tall one.
static double
sensor_height(double sensor_mm, double aspect)
{
  return aspect > 1 ? sensor_mm / aspect : sensor_mm;
}

double
focal_length(const Camera& c, double aspect)
{
  const double half = std::tan(c.yfov * M_PI / 360);
  return half > 0 ? sensor_height(c.sensor_width, aspect) / (2 * half) : 0;
}

double
yfov_of_focal(double focal_mm, double sensor_mm, double aspect)
{
  return 2 *
         std::atan(sensor_height(sensor_mm, aspect) /
                   (2 * std::max(1e-3, focal_mm))) *
         180 / M_PI;
}

Transform
SceneObject::at(double frame) const
{
  return transform.empty() ? Transform{} : transform.at(frame);
}

const SceneObject*
Scene::find(const std::string& id) const
{
  for (const auto& o : objects) {
    if (o.id == id) { return &o; }
  }
  return nullptr;
}

SceneObject*
Scene::find(const std::string& id)
{
  for (auto& o : objects) {
    if (o.id == id) { return &o; }
  }
  return nullptr;
}

const Material*
Scene::material(const std::string& id) const
{
  for (const auto& m : materials) {
    if (m.id == id) { return &m; }
  }
  return nullptr;
}

Mat4
Scene::world(const std::string& id, double frame) const
{
  Mat4 m = mat4_identity();
  std::set<std::string> seen;   // a cycle read from outside ends here
  for (const SceneObject* o = find(id); o != nullptr && seen.insert(o->id)
                                            .second;
       o = o->parent.empty() ? nullptr : find(o->parent)) {
    m = mat4_mul(matrix(o->at(frame)), m);
  }
  return m;
}

bool
Scene::animated() const
{
  return std::any_of(objects.begin(), objects.end(),
                     [](const SceneObject& o) {
                       return o.transform.keys.size() > 1;
                     });
}

std::int64_t
Scene::last_key() const
{
  std::int64_t last = 0;
  for (const auto& o : objects) {
    if (!o.transform.keys.empty()) {
      last = std::max(last, o.transform.keys.back().frame);
    }
  }
  return last;
}

std::vector<std::string>
Scene::children(const std::string& id) const
{
  std::vector<std::string> c;
  for (const auto& o : objects) {
    if (o.parent == id) { c.push_back(o.id); }
  }
  return c;
}

void
Scene::tidy()
{
  // Every id once (a later twin dropped), a parent not there the root.
  std::set<std::string> ids;
  std::vector<SceneObject> once;
  for (auto& o : objects) {
    if (!o.id.empty() && ids.insert(o.id).second) {
      once.push_back(std::move(o));
    }
  }
  for (auto& o : once) {
    if (!o.parent.empty() && (!ids.count(o.parent) || o.parent == o.id)) {
      o.parent.clear();
    }
  }
  // Parents first: a depth-first walk from the root, in the order read; an
  // object in a cycle (no walk reaches it) moved to the root.
  std::vector<SceneObject> out;
  std::set<std::string> placed;
  std::function<void(const std::string&)> walk = [&](const std::string& p) {
    for (auto& o : once) {
      if (o.parent == p && !placed.count(o.id)) {
        placed.insert(o.id);
        out.push_back(o);
        walk(o.id);
      }
    }
  };
  walk("");
  for (auto& o : once) {
    if (!placed.count(o.id)) {
      o.parent.clear();
      placed.insert(o.id);
      out.push_back(o);
      walk(o.id);
    }
  }
  objects = std::move(out);
  if (!active_camera.empty()) {
    const SceneObject* c = find(active_camera);
    if (c == nullptr || c->kind != SceneObjectKind::Camera) {
      active_camera.clear();
    }
  }
}

Json
to_json(const Scene& s)
{
  Json objs = Json::array();
  for (const auto& o : s.objects) {
    Json j = {{"id", o.id}, {"name", o.name}, {"kind", to_str(o.kind)}};
    if (!o.parent.empty()) { j["parent"] = o.parent; }
    if (!o.visible) { j["visible"] = false; }
    if (o.keyed) { j["keyed"] = true; }
    if (!o.transform.keys.empty()) {
      Json keys = Json::array();
      for (const auto& k : o.transform.keys) {
        Json kj = to_json_transform(k.value);
        kj["frame"] = k.frame;
        if (k.interp != Interp::Linear) { kj["interp"] = to_str(k.interp); }
        keys.push_back(std::move(kj));
      }
      j["keys"] = std::move(keys);
    }
    if (!o.source.empty()) { j["source"] = o.source; }
    if (o.source_node >= 0) { j["node"] = o.source_node; }
    if (o.kind == SceneObjectKind::Primitive) {
      const auto& p = o.primitive;
      j["primitive"] = {{"shape", p.shape}, {"size", p.size},
                        {"radius", p.radius}, {"height", p.height},
                        {"segments", p.segments}, {"rings", p.rings}};
    }
    if (o.kind == SceneObjectKind::Camera) {
      const auto& c = o.camera;
      j["camera"] = {{"ortho", c.ortho}, {"yfov", c.yfov},
                     {"ortho_height", c.ortho_height}, {"znear", c.znear},
                     {"zfar", c.zfar}, {"sensor_width", c.sensor_width},
                     {"f_stop", c.f_stop}};
    }
    if (o.kind == SceneObjectKind::Light) {
      const auto& l = o.light;
      j["light"] = {{"type", l.type}, {"color", arr(l.color)},
                    {"power", l.power}, {"spot_angle", l.spot_angle},
                    {"spot_blend", l.spot_blend}, {"radius", l.radius},
                    {"angle", l.angle}, {"shape", l.shape},
                    {"size", l.size}, {"size_y", l.size_y}};
    }
    if (!o.material.empty()) { j["material"] = o.material; }
    put_rest(j, o.rest);
    objs.push_back(std::move(j));
  }
  Json mats = Json::array();
  for (const auto& m : s.materials) {
    Json j = {{"id", m.id}, {"name", m.name},
              {"base_color", arr(m.base_color)}, {"metallic", m.metallic},
              {"roughness", m.roughness}, {"emissive", arr(m.emissive)}};
    if (!m.base_color_texture.empty()) {
      j["base_color_texture"] = m.base_color_texture;
    }
    if (m.double_sided) { j["double_sided"] = true; }
    if (!m.program.is_null()) { j["program"] = m.program; }
    put_rest(j, m.rest);
    mats.push_back(std::move(j));
  }
  Json j = {{"objects", std::move(objs)}, {"background", arr(s.background)}};
  if (!mats.empty()) { j["materials"] = std::move(mats); }
  if (!s.active_camera.empty()) { j["camera"] = s.active_camera; }
  put_rest(j, s.rest);
  return j;
}

Scene
scene_from_json(const Json& j)
{
  Scene s;
  for (const auto& oj : jget(j, "objects", Json::array())) {
    if (!oj.is_object()) { continue; }
    SceneObject o;
    o.id = jget<std::string>(oj, "id", "");
    o.name = jget<std::string>(oj, "name", "");
    o.kind = scene_object_kind_from_str(jget<std::string>(oj, "kind", ""));
    o.parent = jget<std::string>(oj, "parent", "");
    o.visible = jget(oj, "visible", true);
    o.keyed = jget(oj, "keyed", false);
    for (const auto& kj : jget(oj, "keys", Json::array())) {
      if (!kj.is_object()) { continue; }
      Keyframe<Transform> k;
      k.frame = std::max<std::int64_t>(0, jget<std::int64_t>(kj, "frame", 0));
      k.value = transform_from_json(kj);
      k.interp = interp_from_str(jget<std::string>(kj, "interp", "linear"));
      if (!o.transform.has_key(k.frame)) {
        o.transform.keys.push_back(k);
      }
    }
    std::sort(o.transform.keys.begin(), o.transform.keys.end(),
              [](const auto& a, const auto& b) { return a.frame < b.frame; });
    o.source = jget<std::string>(oj, "source", "");
    o.source_node = jget(oj, "node", -1);
    const Json p = jget(oj, "primitive", Json::object());
    o.primitive.shape = jget<std::string>(p, "shape", "cube");
    if (std::find(primitive_shapes().begin(), primitive_shapes().end(),
                  o.primitive.shape) == primitive_shapes().end()) {
      o.primitive.shape = "cube";
    }
    o.primitive.size = std::max(1e-6, jget(p, "size", 2.0));
    o.primitive.radius = std::max(1e-6, jget(p, "radius", 1.0));
    o.primitive.height = std::max(0.0, jget(p, "height", 2.0));
    o.primitive.segments = std::clamp(jget(p, "segments", 32), 3, 512);
    o.primitive.rings = std::clamp(jget(p, "rings", 16), 2, 256);
    const Json c = jget(oj, "camera", Json::object());
    o.camera.ortho = jget(c, "ortho", false);
    o.camera.sensor_width = std::clamp(jget(c, "sensor_width", 36.0),
                                       1.0, 100.0);
    o.camera.f_stop = std::clamp(jget(c, "f_stop", 2.8), 0.5, 128.0);
    o.camera.yfov = std::clamp(jget(c, "yfov", Camera{}.yfov), 1.0, 170.0);
    o.camera.ortho_height = std::max(1e-6, jget(c, "ortho_height", 6.0));
    o.camera.znear = std::max(1e-6, jget(c, "znear", 0.1));
    o.camera.zfar = std::max(o.camera.znear * 2, jget(c, "zfar", 1000.0));
    const Json l = jget(oj, "light", Json::object());
    o.light.type = jget<std::string>(l, "type", "point");
    if (std::find(light_types().begin(), light_types().end(),
                  o.light.type) == light_types().end()) {
      o.light.type = "point";
    }
    o.light.color = arr_of<3>(jget(l, "color", Json()), {1, 1, 1});
    o.light.power = std::max(0.0, jget(l, "power", 1000.0));
    o.light.spot_angle = std::clamp(jget(l, "spot_angle", 45.0), 1.0, 180.0);
    o.light.spot_blend = std::clamp(jget(l, "spot_blend", 0.15), 0.0, 1.0);
    o.light.radius = std::clamp(jget(l, "radius", 0.1), 0.0, 1e4);
    o.light.angle = std::clamp(jget(l, "angle", 0.526), 0.0, 180.0);
    o.light.shape = jget<std::string>(l, "shape", "square");
    if (std::find(area_shapes().begin(), area_shapes().end(),
                  o.light.shape) == area_shapes().end()) {
      o.light.shape = "square";
    }
    o.light.size = std::clamp(jget(l, "size", 1.0), 1e-4, 1e4);
    o.light.size_y = std::clamp(jget(l, "size_y", 1.0), 1e-4, 1e4);
    o.material = jget<std::string>(oj, "material", "");
    o.rest = rest_of(oj, {"id", "name", "kind", "parent", "visible",
                          "keyed", "keys",
                          "source", "node", "primitive", "camera", "light",
                          "material"});
    s.objects.push_back(std::move(o));
  }
  for (const auto& mj : jget(j, "materials", Json::array())) {
    if (!mj.is_object()) { continue; }
    Material m;
    m.id = jget<std::string>(mj, "id", "");
    if (m.id.empty()) { continue; }
    m.name = jget<std::string>(mj, "name", "");
    m.base_color = arr_of<4>(jget(mj, "base_color", Json()),
                             {0.8, 0.8, 0.8, 1});
    m.metallic = std::clamp(jget(mj, "metallic", 0.0), 0.0, 1.0);
    m.roughness = std::clamp(jget(mj, "roughness", 0.5), 0.0, 1.0);
    m.emissive = arr_of<3>(jget(mj, "emissive", Json()), {0, 0, 0});
    m.base_color_texture = jget<std::string>(mj, "base_color_texture", "");
    m.double_sided = jget(mj, "double_sided", false);
    m.program = jget(mj, "program", Json());
    m.rest = rest_of(mj, {"id", "name", "base_color", "metallic",
                          "roughness", "emissive", "base_color_texture",
                          "double_sided", "program"});
    s.materials.push_back(std::move(m));
  }
  s.active_camera = jget<std::string>(j, "camera", "");
  s.background = arr_of<3>(jget(j, "background", Json()), {0.05, 0.05, 0.05});
  s.rest = rest_of(j, {"objects", "materials", "camera", "background"});
  s.tidy();
  return s;
}

std::string
new_object_id(const Scene& s, const std::string& prefix)
{
  for (int n = 1;; ++n) {
    std::string id = prefix + std::to_string(n);
    if (s.find(id) == nullptr) { return id; }
  }
}

std::string
new_object_name(const Scene& s, const std::string& base)
{
  auto taken = [&](const std::string& n) {
    return std::any_of(s.objects.begin(), s.objects.end(),
                       [&](const SceneObject& o) { return o.name == n; });
  };
  if (!taken(base)) { return base; }
  for (int n = 1;; ++n) {
    char buf[16];
    std::snprintf(buf, sizeof buf, ".%03d", n);
    if (!taken(base + buf)) { return base + buf; }
  }
}

void
Bounds::add(const Vec3& p)
{
  if (empty) {
    lo = hi = p;
    empty = false;
    return;
  }
  lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
  hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
}

Bounds
primitive_bounds(const Primitive& p)
{
  Bounds b;
  if (p.shape == "cube") {
    const double h = p.size / 2;
    b.add({-h, -h, -h});
    b.add({h, h, h});
  } else if (p.shape == "sphere") {
    b.add({-p.radius, -p.radius, -p.radius});
    b.add({p.radius, p.radius, p.radius});
  } else {
    // Along Z; a capsule's height its middle's, its caps past it.
    const double h = p.height / 2 + (p.shape == "capsule" ? p.radius : 0);
    b.add({-p.radius, -p.radius, -h});
    b.add({p.radius, p.radius, h});
  }
  return b;
}

}  // namespace valtz::media
