// A program's 3-D scene read from its capture (program-scene.h).
//
// THE CAPTURE (valtz-procedural's scene mode writes it; harness.h's
// scene module gathers it): a folder of
//   capture.json -- {"version": 1, "frames", "camera" (an object's id,
//     "" none), "background" ([r, g, b] sRGB, or null),
//     "objects": [{"id", "name", "parent" ("" a root), "kind" (group |
//       mesh | camera | light | left), "type" (three.js's),
//       "mesh": {"geometry", "materials": [ids], "instances": {"file",
//         "count", "colors"} or null, "skinned", "morph"},
//       "camera": {"ortho", "fov", "zoom", "near", "far", "top",
//         "bottom"},
//       "light": {"type" (directional | point | spot | ambient |
//         hemisphere | rectarea), "color", "intensity", "angle",
//         "penumbra"}}],
//     "tracks": {<id>: {"m": [[frame, 16 numbers: its world matrix,
//       column-major], ...] -- the frames it changed at --, "v": [[frame,
//       0 | 1], ...] -- shown, its parents too}},
//     "materials": [{"id", "name", "type", "color", "opacity",
//       "metalness", "roughness", "emissive", "shininess", "map",
//       "side" (1 back, 2 double), "vertex_colors", "flat",
//       "transparent", "blending" (2 additive), "program"}],
//     "geometries": [{"id", "type", "file", "vertices", "indices",
//       "normals", "uvs", "colors" (0, 3, 4 a vertex), "groups":
//       [[start, count, material index], ...], "parameters"}],
//     "textures": [{"id", "file" (a PNG), "matrix" (three.js's uv
//       matrix, 9, column-major), "flip_y"; a shader's, "gl": true, its
//       rows WebGL's, "wrap" [s, t], "filter" [min, mag] (WebGL's enums),
//       "format" png | rgba8 | rgba16f | rgba32f (raw: "width", "height",
//       "faces" -- 6 a cube -- one after another) -- a render target's
//       read back as the shader sampled it, a data texture's as uploaded,
//       one id a version: tracked by frame as any value}],
//     A SHADED object's (kind "shaded": {"stream", "materials", "mode"
//     -- triangles | points | lines | line_strip | line_loop}):
//     "streams": [{"id", "file", "attributes": [{"name", "size", "count",
//       "instanced", "offset" (bytes)}], "indices", "index_offset",
//       "instances", "draw_range": [start, count (-1 all)], "groups"}],
//     "programs": [{"id", "vertex", "fragment" (GLSL as WebGL was given
//       it), "roles": {uniform: role}, "linear" (its colour linear)}],
//     "shading": {<object>: {<material>: {"program", "uniforms": {name:
//       [[frame, values...], ...]} (where they changed), "textures":
//       {name: [[frame, texture id], ...]}}}},
//     a material's "metal": {"vertex", "fragment", "uniforms"} (its own
//     MSL), "depth_write", "depth_test",
//     "notes": [words]}
//   g<n>.bin -- a geometry's f32 positions (3 a vertex), normals (3),
//     uvs (2), colours (as said), then u32 indices
//   i<n>.bin -- an InstancedMesh's f32 matrices (16 each), then its
//     colours (3 each) where it has them
//   t<n>.png -- a texture's picture (gt<n>.png a shader's).
//   s<n>.bin -- a shaded object's attributes, f32 each as listed, then
//     its u32 indices.

#include "valtz/media/program-scene.h"
#include "valtz/media/shader-msl.h"

#include "valtz/base/json.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <map>
#include <numbers>
#include <set>

namespace valtz::media {

namespace fs = std::filesystem;

namespace {

constexpr double kPi = std::numbers::pi;
// What one capture may hold: a program cannot fill the disk.
constexpr std::size_t kMostObjects = 50000;
constexpr std::size_t kMostVertices = 60'000'000;

Error
bad(const std::string& why)
{
  return make_error(Code::Corrupt, "the program's scene: " + why);
}

Result<std::vector<std::uint8_t>>
read_file(const fs::path& p)
{
  std::ifstream f(p, std::ios::binary | std::ios::ate);
  if (!f) { return bad("cannot read " + p.filename().string()); }
  const auto n = static_cast<std::size_t>(f.tellg());
  std::vector<std::uint8_t> b(n);
  f.seekg(0);
  if (n && !f.read(reinterpret_cast<char*>(b.data()),
                   static_cast<std::streamsize>(n))) {
    return bad("cannot read " + p.filename().string());
  }
  return b;
}

// A file the capture names: a plain name inside its folder, never a path.
Result<fs::path>
inside(const fs::path& dir, const std::string& name)
{
  const fs::path f(name);
  if (name.empty() || f.has_parent_path() || f.is_absolute() ||
      name == "." || name == "..") {
    return bad("a file named \"" + name + "\"");
  }
  return dir / f;
}

Mat4
mat_of(const Json& a, std::size_t from)
{
  Mat4 m = mat4_identity();
  if (a.is_array() && a.size() >= from + 16) {
    for (std::size_t i = 0; i < 16; ++i) {
      if (a[from + i].is_number()) { m[i] = a[from + i].get<double>(); }
    }
  }
  return m;
}

// A general 4 x 4's inverse (column-major); singular: the identity.
Mat4
inverse(const Mat4& m)
{
  Mat4 inv{};
  inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] -
           m[9] * m[6] * m[15] + m[9] * m[7] * m[14] +
           m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
  inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] +
           m[8] * m[6] * m[15] - m[8] * m[7] * m[14] -
           m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
  inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] -
           m[8] * m[5] * m[15] + m[8] * m[7] * m[13] +
           m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
  inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] +
            m[8] * m[5] * m[14] - m[8] * m[6] * m[13] -
            m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
  inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] +
           m[9] * m[2] * m[15] - m[9] * m[3] * m[14] -
           m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
  inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] -
           m[8] * m[2] * m[15] + m[8] * m[3] * m[14] +
           m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
  inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] +
           m[8] * m[1] * m[15] - m[8] * m[3] * m[13] -
           m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
  inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] -
            m[8] * m[1] * m[14] + m[8] * m[2] * m[13] +
            m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
  inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] -
           m[5] * m[2] * m[15] + m[5] * m[3] * m[14] +
           m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
  inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] +
           m[4] * m[2] * m[15] - m[4] * m[3] * m[14] -
           m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
  inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] -
            m[4] * m[1] * m[15] + m[4] * m[3] * m[13] +
            m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
  inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] +
            m[4] * m[1] * m[14] - m[4] * m[2] * m[13] -
            m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
  inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] +
           m[5] * m[2] * m[11] - m[5] * m[3] * m[10] -
           m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
  inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] -
           m[4] * m[2] * m[11] + m[4] * m[3] * m[10] +
           m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
  inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] +
            m[4] * m[1] * m[11] - m[4] * m[3] * m[9] -
            m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
  inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] -
            m[4] * m[1] * m[10] + m[4] * m[2] * m[9] +
            m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
  const double det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] +
                     m[3] * inv[12];
  if (det == 0 || !std::isfinite(det)) { return mat4_identity(); }
  for (double& v : inv) { v /= det; }
  return inv;
}

// An angle the nearest to `near` of its turns (+- 360).
double
unwrap(double a, double near)
{
  while (a - near > 180) { a -= 360; }
  while (a - near < -180) { a += 360; }
  return a;
}

// The Euler angles nearest the frame before's: the turn itself, or its
// twin (x + 180, 180 - y, z + 180), each unwrapped -- the closer.
Vec3
continuous(const Vec3& r, const Vec3& prev)
{
  const Vec3 a{unwrap(r.x, prev.x), unwrap(r.y, prev.y),
               unwrap(r.z, prev.z)};
  const Vec3 b{unwrap(r.x + 180, prev.x), unwrap(180 - r.y, prev.y),
               unwrap(r.z + 180, prev.z)};
  auto far = [&](const Vec3& v) {
    return std::abs(v.x - prev.x) + std::abs(v.y - prev.y) +
           std::abs(v.z - prev.z);
  };
  return far(b) < far(a) - 1e-6 ? b : a;
}

bool
near(const Transform& a, const Transform& b)
{
  auto n = [](const Vec3& x, const Vec3& y, double e) {
    return std::abs(x.x - y.x) <= e && std::abs(x.y - y.y) <= e &&
           std::abs(x.z - y.z) <= e;
  };
  return n(a.t, b.t, 1e-6) && n(a.r, b.r, 1e-4) && n(a.s, b.s, 1e-6);
}

std::array<double, 3>
rgb_of(const Json& j, std::array<double, 3> d)
{
  if (j.is_array() && j.size() >= 3) {
    for (int i = 0; i < 3; ++i) {
      if (j[i].is_number()) { d[i] = j[i].get<double>(); }
    }
  }
  return d;
}

// A three.js material's numbers as a scene material's (and a part's).
Material
material_of(const Json& m)
{
  Material out;
  out.id = jget<std::string>(m, "id", "");
  const std::string type = jget<std::string>(m, "type", "Material");
  out.name = jget<std::string>(m, "name", "");
  if (out.name.empty()) { out.name = type; }
  const auto c = rgb_of(jget(m, "color", Json()), {0.8, 0.8, 0.8});
  const double opacity = std::clamp(jget(m, "opacity", 1.0), 0.0, 1.0);
  out.base_color = {c[0], c[1], c[2], opacity};
  out.metallic = 0;
  out.roughness = 1;
  if (type == "MeshStandardMaterial" || type == "MeshPhysicalMaterial") {
    out.metallic = std::clamp(jget(m, "metalness", 0.0), 0.0, 1.0);
    out.roughness = std::clamp(jget(m, "roughness", 1.0), 0.0, 1.0);
  } else if (type == "MeshPhongMaterial") {
    // Its shininess as a roughness: Blinn-Phong's exponent 2/a^2 - 2.
    const double sh = std::max(0.0, jget(m, "shininess", 30.0));
    out.roughness = std::clamp(std::sqrt(2 / (sh + 2)), 0.04, 1.0);
  } else if (type == "MeshNormalMaterial" || type == "MeshDepthMaterial" ||
             type == "MeshDistanceMaterial") {
    out.base_color = {0.8, 0.8, 0.8, 1};
  }
  const auto e = rgb_of(jget(m, "emissive", Json()), {0, 0, 0});
  out.emissive = e;
  if (type == "MeshBasicMaterial") {
    // Unlit: as bright as its colour.
    out.emissive = c;
  }
  out.double_sided = jget(m, "side", 0) == 2;
  // Its inside alone (BackSide).
  if (jget(m, "side", 0) == 1) { out.rest["side"] = "back"; }
  // Drawn over what is behind it: by its alpha, or ADDED (three.js's
  // AdditiveBlending, 2) -- a beam, a glow.
  if (jget(m, "blending", 1) == 2) {
    out.rest["blend"] = "add";
  } else if (jget(m, "transparent", false) && opacity < 1) {
    out.rest["blend"] = "alpha";
  }
  const Json prog = jget(m, "program", Json());
  if (prog.is_object()) { out.program = prog; }
  return out;
}

MeshPart
part_of(const Material& m)
{
  MeshPart p;
  p.base_color = {float(m.base_color[0]), float(m.base_color[1]),
                  float(m.base_color[2]), float(m.base_color[3])};
  p.metallic = float(m.metallic);
  p.roughness = float(m.roughness);
  p.emissive = {float(m.emissive[0]), float(m.emissive[1]),
                float(m.emissive[2])};
  p.double_sided = m.double_sided;
  p.back_side = jget<std::string>(m.rest, "side", "") == "back";
  const std::string blend = jget<std::string>(m.rest, "blend", "");
  p.blend = blend == "add" ? 2 : blend == "alpha" ? 1 : 0;
  return p;
}

// three.js's frame (Y up) to Valtz's (Z up): (x, y, z) -> (x, -z, y).
void
to_valtz(std::vector<float>& v)
{
  for (std::size_t i = 0; i + 2 < v.size(); i += 3) {
    const float y = v[i + 1], z = v[i + 2];
    v[i + 1] = -z;
    v[i + 2] = y;
  }
}

struct Geometry {
  Json     info;
  MeshData mesh;   // in three.js's frame; parts by its groups
  std::vector<int> part_material;  // each part's material index
  bool     colors = false;
};

Result<Geometry>
read_geometry(const fs::path& dir, const Json& g, std::size_t* budget)
{
  Geometry out;
  out.info = g;
  const auto nv = jget<std::size_t>(g, "vertices", 0);
  const auto ni = jget<std::size_t>(g, "indices", 0);
  if (nv == 0) { return bad("a geometry of no vertices"); }
  if (nv > *budget) {
    return make_error(Code::InvalidArgument, std::format(
        "the program's scene holds more than {} vertices", kMostVertices));
  }
  *budget -= nv;
  const bool nor = jget(g, "normals", false);
  const bool uv = jget(g, "uvs", false);
  const int col = jget(g, "colors", 0);
  if (col != 0 && col != 3 && col != 4) {
    return bad("a geometry's colours of " + std::to_string(col));
  }
  VALTZ_ASSIGN(const fs::path f,
               inside(dir, jget<std::string>(g, "file", "")));
  VALTZ_ASSIGN(auto b, read_file(f));
  const std::size_t floats = nv * (3 + (nor ? 3 : 0) + (uv ? 2 : 0) +
                                   static_cast<std::size_t>(col));
  if (b.size() != floats * 4 + ni * 4) {
    return bad("a geometry's file is not its size");
  }
  const float* p = reinterpret_cast<const float*>(b.data());
  MeshData& m = out.mesh;
  m.positions.assign(p, p + nv * 3);
  p += nv * 3;
  if (nor) {
    m.normals.assign(p, p + nv * 3);
    p += nv * 3;
  }
  if (uv) {
    m.uvs.assign(p, p + nv * 2);
    p += nv * 2;
  }
  if (col) {
    m.colors.reserve(nv * 4);
    for (std::size_t v = 0; v < nv; ++v) {
      for (int k = 0; k < col; ++k) { m.colors.push_back(p[v * col + k]); }
      if (col == 3) { m.colors.push_back(1.f); }
    }
    p += nv * static_cast<std::size_t>(col);
    out.colors = true;
  }
  std::vector<std::uint32_t> idx(ni);
  if (ni) { std::memcpy(idx.data(), p, ni * 4); }
  if (ni == 0) {
    idx.resize(nv);
    for (std::size_t i = 0; i < nv; ++i) {
      idx[i] = static_cast<std::uint32_t>(i);
    }
  }
  if (std::any_of(idx.begin(), idx.end(),
                  [nv](std::uint32_t i) { return i >= nv; })) {
    return bad("an index past its vertices");
  }
  // Its parts: its groups' ranges, in order, each a material's; none, the
  // whole of it the first material's.
  std::vector<std::array<std::int64_t, 3>> groups;
  for (const auto& gr : jget(g, "groups", Json::array())) {
    if (gr.is_array() && gr.size() == 3) {
      groups.push_back({gr[0].get<std::int64_t>(), gr[1].get<std::int64_t>(),
                        gr[2].get<std::int64_t>()});
    }
  }
  if (groups.empty()) {
    groups.push_back({0, static_cast<std::int64_t>(idx.size()), 0});
  }
  for (const auto& [start, count, mi] : groups) {
    const auto from = static_cast<std::size_t>(std::max<std::int64_t>(0,
                                                                     start));
    const auto to = std::min(idx.size(),
                             from + static_cast<std::size_t>(
                                        std::max<std::int64_t>(0, count)));
    if (to <= from) { continue; }
    MeshPart part;
    part.first = static_cast<std::uint32_t>(m.indices.size());
    m.indices.insert(m.indices.end(), idx.begin() + from, idx.begin() + to);
    m.indices.resize(m.indices.size() / 3 * 3);
    part.count = static_cast<std::uint32_t>(m.indices.size()) - part.first;
    if (part.count == 0) { continue; }
    m.parts.push_back(part);
    out.part_material.push_back(static_cast<int>(mi));
  }
  if (m.indices.empty()) { return bad("a geometry of no triangles"); }
  return out;
}

// A three.js primitive Valtz makes the same: its numbers, or none.
std::optional<Primitive>
primitive_of(const Json& g)
{
  const std::string type = jget<std::string>(g, "type", "");
  const Json p = jget(g, "parameters", Json::object());
  auto num = [&](const char* k, double d) { return jget(p, k, d); };
  auto whole = [&](const char* start, const char* length, double full) {
    return std::abs(num(start, 0)) < 1e-9 &&
           std::abs(num(length, full) - full) < 1e-9;
  };
  Primitive out;
  if (type == "BoxGeometry") {
    const double w = num("width", 1), h = num("height", 1),
                 d = num("depth", 1);
    if (w <= 0 || std::abs(w - h) > 1e-9 || std::abs(w - d) > 1e-9) {
      return std::nullopt;
    }
    out.shape = "cube";
    out.size = w;
    return out;
  }
  if (type == "SphereGeometry") {
    if (!whole("phiStart", "phiLength", 2 * kPi) ||
        !whole("thetaStart", "thetaLength", kPi) || num("radius", 1) <= 0) {
      return std::nullopt;
    }
    out.shape = "sphere";
    out.radius = num("radius", 1);
    out.segments = std::clamp(static_cast<int>(num("widthSegments", 32)),
                              3, 512);
    out.rings = std::clamp(static_cast<int>(num("heightSegments", 16)), 2,
                           512);
    return out;
  }
  if (type == "CylinderGeometry" || type == "ConeGeometry") {
    if (!whole("thetaStart", "thetaLength", 2 * kPi) ||
        jget(p, "openEnded", false) || num("height", 1) <= 0) {
      return std::nullopt;
    }
    out.height = num("height", 1);
    out.segments = std::clamp(static_cast<int>(num("radialSegments", 32)),
                              3, 512);
    if (type == "ConeGeometry") {
      out.shape = "cone";
      out.radius = num("radius", 1);
    } else {
      const double top = num("radiusTop", 1), bottom = num("radiusBottom", 1);
      if (bottom <= 0) { return std::nullopt; }
      if (top == 0) {
        out.shape = "cone";
      } else if (std::abs(top - bottom) < 1e-9) {
        out.shape = "cylinder";
      } else {
        return std::nullopt;
      }
      out.radius = bottom;
    }
    if (out.radius <= 0) { return std::nullopt; }
    return out;
  }
  if (type == "CapsuleGeometry") {
    out.shape = "capsule";
    out.radius = num("radius", 1);
    // Its middle's length: "height" since r171, "length" before.
    out.height = p.contains("height") ? num("height", 1) : num("length", 1);
    out.segments = std::clamp(static_cast<int>(num("radialSegments", 8)),
                              3, 512);
    out.rings = std::clamp(static_cast<int>(num("capSegments", 4)), 1, 512);
    if (out.radius <= 0 || out.height < 0) { return std::nullopt; }
    return out;
  }
  return std::nullopt;
}

// ---- shaded objects (media/shader-msl.h) --------------------------------

// What the capture tells of its shaders, read once.
struct Shaders {
  std::map<std::string, Json> streams;    // by id
  std::map<std::string, Json> programs;   // by id
  Json                        shading;    // object -> material -> draws
  std::map<std::string, Json> textures;   // the capture's, by id
  // Each program made MSL once (its error otherwise), by the program's id
  // -- a material's own Metal by the material's.
  std::map<std::string, Result<MslProgram>> made;
  // The scene's materials made for them, by "<material>|<program>".
  std::map<std::string, Material> materials;
  std::size_t drawn = 0, failed = 0, undrawn = 0;
  std::string first_error;
  std::set<std::string> notes;
};

// three.js's blending and sides as the viewport draws them.
Json
draw_state(const Json& m)
{
  const int blending = jget(m, "blending", 1);
  const bool transparent = jget(m, "transparent", false);
  const int side = jget(m, "side", 0);
  return {{"blend", blending == 2 ? "add"
                    : blending == 0 ? "none"
                    : transparent ? "alpha" : "none"},
          {"depth_write", jget(m, "depth_write", true)},
          {"depth_test", jget(m, "depth_test", true)},
          {"side", side == 1 ? "back" : side == 2 ? "double" : "front"}};
}

// The roles the capture matched, laid on the program's members.
void
lay_roles(MslProgram& p, const Json& roles)
{
  if (!roles.is_object()) { return; }
  for (auto* st : {&p.vertex, &p.fragment}) {
    for (auto& b : st->buffers) {
      for (auto& m : b.members) {
        const std::string r = jget<std::string>(roles, m.name.c_str(), "");
        if (!r.empty() && shader_role_known(r)) { m.role = r; }
      }
    }
  }
}

// Its values, the roles' left out (the viewport's own camera fills them).
Json
values_but_roles(const Json& u, const MslProgram& p)
{
  std::set<std::string> roled;
  for (const auto* st : {&p.vertex, &p.fragment}) {
    for (const auto& b : st->buffers) {
      for (const auto& m : b.members) {
        if (!m.role.empty()) { roled.insert(m.name); }
      }
    }
  }
  Json out = Json::object();
  if (!u.is_object()) { return out; }
  for (const auto& [k, v] : u.items()) {
    if (!roled.count(k) && v.is_array()) { out[k] = v; }
  }
  return out;
}

Result<MeshData>
read_streams_file(const fs::path& dir, const Json& sj, std::size_t* budget)
{
  VALTZ_ASSIGN(const fs::path f,
               inside(dir, jget<std::string>(sj, "file", "")));
  VALTZ_ASSIGN(auto b, read_file(f));
  MeshData m;
  for (const auto& a : jget(sj, "attributes", Json::array())) {
    MeshStream st;
    st.name = jget<std::string>(a, "name", "");
    st.size = jget(a, "size", 1);
    st.instanced = jget(a, "instanced", false);
    const auto count = jget<std::size_t>(a, "count", 0);
    const auto off = jget<std::size_t>(a, "offset", 0);
    if (st.name.empty() || st.size < 1 || st.size > 16) { continue; }
    if (count * st.size > *budget) {
      return make_error(Code::InvalidArgument, std::format(
          "the program's scene holds more than {} vertices", kMostVertices));
    }
    *budget -= count;
    if (off % 4 || off + count * st.size * 4 > b.size()) {
      return bad("a shaded geometry's file is not its size");
    }
    st.data.resize(count * static_cast<std::size_t>(st.size));
    std::memcpy(st.data.data(), b.data() + off, st.data.size() * 4);
    m.streams.push_back(std::move(st));
  }
  const auto ni = jget<std::size_t>(sj, "indices", 0);
  const auto io = jget<std::size_t>(sj, "index_offset", 0);
  if (ni) {
    if (io + ni * 4 > b.size()) {
      return bad("a shaded geometry's indices are not there");
    }
    m.stream_indices.resize(ni);
    std::memcpy(m.stream_indices.data(), b.data() + io, ni * 4);
  }
  m.instances = jget<std::uint32_t>(sj, "instances", 0);
  return m;
}

const MeshStream*
stream_named(const MeshData& m, const std::string& n)
{
  for (const auto& s : m.streams) {
    if (s.name == n) { return &s; }
  }
  return nullptr;
}

// A shaded object's node: its streams raw, its triangles (Valtz's frame)
// for framing and picking -- each instance's where it has them -- and a
// part a material group, each its program's material. Its uniforms'
// values and textures, a part each, into `shading`.
Result<MeshData>
shaded_node(const fs::path& dir, const std::string& oid, const Json& sj,
            const std::vector<std::string>& mids, const std::string& mode,
            const std::map<std::string, Material>& mats,
            const std::map<std::string, Json>& mat_json, Shaders& sh,
            std::size_t* budget, Json& shading, std::vector<Material>& made)
{
  VALTZ_ASSIGN(MeshData m, read_streams_file(dir, sj, budget));
  m.draw_mode = mode;
  const MeshStream* pos = stream_named(m, "position");
  if (!pos || pos->size != 3 || pos->instanced) {
    return bad("a shaded geometry without positions");
  }
  const std::size_t nv = pos->data.size() / 3;
  if (std::any_of(m.stream_indices.begin(), m.stream_indices.end(),
                  [nv](std::uint32_t i) { return i >= nv; })) {
    return bad("an index past its vertices");
  }
  // What three.js drew: its groups, else its draw range.
  const std::size_t total = m.stream_indices.empty() ? nv
                                                     : m.stream_indices.size();
  struct Range { std::size_t first, count; int material; };
  std::vector<Range> ranges;
  const Json dr = jget(sj, "draw_range", Json::array());
  const std::size_t d0 = dr.is_array() && dr.size() == 2
                             ? std::min<std::size_t>(
                                   total, dr[0].get<std::int64_t>() < 0
                                              ? 0 : dr[0].get<std::size_t>())
                             : 0;
  std::int64_t dc = dr.is_array() && dr.size() == 2 ? dr[1].get<std::int64_t>()
                                                    : -1;
  const std::size_t d1 = dc < 0 ? total
                                : std::min(total, d0 + std::size_t(dc));
  for (const auto& g : jget(sj, "groups", Json::array())) {
    if (!g.is_array() || g.size() != 3) { continue; }
    const auto a = std::max(d0, g[0].get<std::size_t>());
    const auto e = std::min(d1, a + g[1].get<std::size_t>());
    if (e > a) { ranges.push_back({a, e - a, g[2].get<int>()}); }
  }
  if (ranges.empty() || mode != "triangles") {
    ranges = {{d0, d1 > d0 ? d1 - d0 : 0, 0}};
  }
  // Groups one after another drawn with one material: one draw (a box's
  // six faces of one material, one part).
  auto mid_of = [&](int mi) {
    return mi >= 0 && mi < static_cast<int>(mids.size())
               ? mids[static_cast<std::size_t>(mi)]
               : mids.empty() ? std::string() : mids[0];
  };
  {
    std::vector<Range> joined;
    for (const auto& r : ranges) {
      if (!joined.empty() &&
          joined.back().first + joined.back().count == r.first &&
          mid_of(joined.back().material) == mid_of(r.material)) {
        joined.back().count += r.count;
      } else {
        joined.push_back(r);
      }
    }
    ranges = std::move(joined);
  }

  // Its triangles in Valtz's frame.
  MeshData tri;
  tri.positions = pos->data;
  if (const MeshStream* n = stream_named(m, "normal");
      n && n->size == 3 && n->data.size() == pos->data.size()) {
    tri.normals = n->data;
  }
  if (const MeshStream* uv = stream_named(m, "uv");
      uv && uv->size == 2 && uv->data.size() / 2 == nv) {
    tri.uvs = uv->data;
  }
  to_valtz(tri.positions);
  to_valtz(tri.normals);
  for (const auto& r : ranges) {
    MeshPart part;
    part.draw_first = static_cast<std::uint32_t>(r.first);
    part.draw_count = static_cast<std::uint32_t>(r.count);
    part.first = static_cast<std::uint32_t>(tri.indices.size());
    if (mode == "triangles") {
      for (std::size_t i = r.first; i + 3 <= r.first + r.count; i += 3) {
        for (int k = 0; k < 3; ++k) {
          tri.indices.push_back(m.stream_indices.empty()
                                    ? static_cast<std::uint32_t>(i + k)
                                    : m.stream_indices[i + k]);
        }
      }
    }
    part.count = static_cast<std::uint32_t>(tri.indices.size()) - part.first;
    tri.parts.push_back(part);
  }
  if (tri.normals.size() != tri.positions.size()) {
    if (tri.indices.empty()) {
      tri.normals.assign(tri.positions.size(), 0.f);
    } else {
      tri.compute_normals();
    }
  }
  // Instances: each placed by its matrix, so it is framed and picked
  // where it is drawn (to two million vertices; past them, the first).
  const MeshStream* im = stream_named(m, "instanceMatrix");
  if (im && im->size == 16 && im->instanced && m.instances > 0 &&
      m.instances * nv <= 2'000'000) {
    const Mat4 C = gltf_to_valtz(), Ci = valtz_to_gltf();
    const std::size_t n = std::min<std::size_t>(m.instances,
                                                im->data.size() / 16);
    MeshData all;
    for (std::size_t i = 0; i < n; ++i) {
      Mat4 x;
      for (int k = 0; k < 16; ++k) { x[k] = im->data[i * 16 + k]; }
      MeshData one = tri;
      all.append(one, mat4_mul(C, mat4_mul(x, Ci)));
    }
    if (n > 0) {
      MeshData joined = all;
      joined.indices.clear();
      joined.parts.clear();
      for (const auto& p : tri.parts) {
        MeshPart q = p;
        q.first = static_cast<std::uint32_t>(joined.indices.size());
        for (std::size_t i = 0; i < n; ++i) {
          for (std::uint32_t k = 0; k < p.count; ++k) {
            joined.indices.push_back(tri.indices[p.first + k] +
                                     static_cast<std::uint32_t>(i * nv));
          }
        }
        q.count = static_cast<std::uint32_t>(joined.indices.size()) - q.first;
        joined.parts.push_back(q);
      }
      tri.positions = std::move(joined.positions);
      tri.normals = std::move(joined.normals);
      tri.uvs = std::move(joined.uvs);
      tri.indices = std::move(joined.indices);
      tri.parts = std::move(joined.parts);
    }
  }
  m.positions = std::move(tri.positions);
  m.normals = std::move(tri.normals);
  m.uvs = std::move(tri.uvs);
  m.indices = std::move(tri.indices);
  m.parts = std::move(tri.parts);

  // A part a material: its program made Metal, its values kept.
  const Json drawn = jget(sh.shading, oid.c_str(), Json::object());
  Json parts = Json::array();
  for (std::size_t pi = 0; pi < ranges.size(); ++pi) {
    const std::string mid = mid_of(ranges[pi].material);
    auto mit = mats.find(mid);
    const Json mj = mat_json.count(mid) ? mat_json.at(mid) : Json::object();
    if (mit != mats.end()) {
      const auto keep_first = m.parts[pi].first;
      const auto keep_count = m.parts[pi].count;
      const auto df = m.parts[pi].draw_first, dn = m.parts[pi].draw_count;
      m.parts[pi] = part_of(mit->second);
      m.parts[pi].first = keep_first;
      m.parts[pi].count = keep_count;
      m.parts[pi].draw_first = df;
      m.parts[pi].draw_count = dn;
    }
    const Json d = jget(drawn, mid.c_str(), Json());
    const Json metal = jget(mj, "metal", Json());
    std::string key, lang;
    if (metal.is_object()) {
      key = "metal:" + mid;
      lang = "msl";
      if (!sh.made.count(key)) {
        std::vector<NativeAttribute> ins;
        for (const auto& st : m.streams) {
          if (st.size <= 4) { ins.push_back({st.name, st.size}); }
        }
        auto p = msl_native(jget<std::string>(metal, "vertex", ""),
                            jget<std::string>(metal, "fragment", ""), ins,
                            jget(metal, "uniforms", Json::object()));
        if (p) {
          if (auto c = check_msl(*p); !c) { p = c.error(); }
        }
        sh.made.emplace(key, std::move(p));
      }
    } else if (d.is_object()) {
      const std::string pid = jget<std::string>(d, "program", "");
      key = pid;
      lang = jget(mj, "type", std::string()).find("Node") != std::string::npos
                 ? "tsl" : "glsl";
      if (!sh.made.count(key)) {
        auto pj = sh.programs.find(pid);
        Result<MslProgram> p = bad("its program was not captured");
        if (pj != sh.programs.end()) {
          p = glsl_to_msl(jget<std::string>(pj->second, "vertex", ""),
                          jget<std::string>(pj->second, "fragment", ""),
                          jget(pj->second, "linear", false));
          if (p) {
            lay_roles(*p, jget(pj->second, "roles", Json::object()));
            if (auto c = check_msl(*p); !c) { p = c.error(); }
          }
        }
        sh.made.emplace(key, std::move(p));
      }
    } else {
      // Never drawn by three.js: no program to read.
      ++sh.undrawn;
      parts.push_back(Json());
      continue;
    }
    const Result<MslProgram>& p = sh.made.at(key);
    if (!p) {
      ++sh.failed;
      if (sh.first_error.empty()) { sh.first_error = p.error().message; }
      parts.push_back(Json());
      continue;
    }
    // Its scene material: the three.js material's, with its program.
    const std::string smid = mid + "|" + key;
    auto sm = sh.materials.find(smid);
    if (sm == sh.materials.end()) {
      Material x = mit != mats.end() ? mit->second : Material{};
      x.id = std::format("{}-{}", mid.empty() ? "shader" : mid,
                         sh.materials.size());
      Json prog = {{"language", lang}, {"compiled", to_json(*p)},
                   {"state", draw_state(mj)}};
      // The pixels high three.js drew it at: its points' sizes are in
      // them (kRolePointScale).
      if (d.is_object()) {
        auto dp = sh.programs.find(jget<std::string>(d, "program", ""));
        if (dp != sh.programs.end()) {
          prog["state"]["height"] = jget(dp->second, "height", 0);
        }
      }
      if (lang == "msl") {
        prog["vertex"] = jget<std::string>(metal, "vertex", "");
        prog["fragment"] = jget<std::string>(metal, "fragment", "");
      } else if (auto pj = sh.programs.find(key); pj != sh.programs.end()) {
        prog["vertex"] = jget<std::string>(pj->second, "vertex", "");
        prog["fragment"] = jget<std::string>(pj->second, "fragment", "");
      }
      const Json orig = jget(mj, "program", Json());
      if (orig.is_object() && orig.contains("uniforms")) {
        prog["uniforms"] = orig["uniforms"];
      }
      x.program = std::move(prog);
      sm = sh.materials.emplace(smid, x).first;
      made.push_back(x);
    }
    Json part = {{"material", sm->second.id},
                 {"uniforms", d.is_object()
                                  ? values_but_roles(jget(d, "uniforms",
                                                          Json::object()), *p)
                                  : Json::object()},
                 {"textures", d.is_object()
                                  ? jget(d, "textures", Json::object())
                                  : Json::object()}};
    // Its pictures, into the node.
    for (const auto& [name, track] : part["textures"].items()) {
      if (!track.is_array()) { continue; }
      for (const auto& k : track) {
        if (!k.is_array() || k.size() != 2 || !k[1].is_string()) { continue; }
        const std::string tid = k[1].get<std::string>();
        if (m.shader_textures.count(tid)) { continue; }
        auto t = sh.textures.find(tid);
        if (t == sh.textures.end()) { continue; }
        auto f = inside(dir, jget<std::string>(t->second, "file", ""));
        auto bytes = f ? read_file(*f)
                       : Result<std::vector<std::uint8_t>>(f.error());
        if (!bytes) { continue; }
        MeshShaderTexture x;
        x.bytes = std::move(*bytes);
        x.format = jget<std::string>(t->second, "format", "png");
        x.width = jget<std::uint32_t>(t->second, "width", 0);
        x.height = jget<std::uint32_t>(t->second, "height", 0);
        x.faces = jget<std::uint32_t>(t->second, "faces", 1);
        x.srgb = jget(t->second, "srgb", false);
        if (!x.whole()) {
          sh.notes.insert("a texture its shader samples came short");
          continue;
        }
        const Json w = jget(t->second, "wrap", Json());
        const Json fl = jget(t->second, "filter", Json());
        if (w.is_array() && w.size() == 2 && fl.is_array() && fl.size() == 2) {
          x.sampling = {w[0].get<std::uint32_t>(), w[1].get<std::uint32_t>(),
                        fl[0].get<std::uint32_t>(),
                        fl[1].get<std::uint32_t>()};
        }
        m.shader_textures[tid] = std::move(x);
      }
    }
    parts.push_back(std::move(part));
    ++sh.drawn;
  }
  shading = {{"parts", std::move(parts)}};
  return m;
}

}  // namespace

Result<ProgramScene>
read_program_scene(const fs::path& dir)
{
  VALTZ_ASSIGN(auto text, read_file(dir / "capture.json"));
  const Json cap = Json::parse(text.begin(), text.end(), nullptr, false);
  if (!cap.is_object()) { return bad("capture.json is not JSON"); }
  if (jget(cap, "version", 0) != 1) {
    return bad("a capture of another version");
  }
  ProgramScene out;
  const auto frames = static_cast<std::int64_t>(
      std::max<std::int64_t>(1, jget<std::int64_t>(cap, "frames", 1)));
  out.frames = static_cast<std::size_t>(frames);
  Scene& s = out.scene;
  for (const auto& n : jget(cap, "notes", Json::array())) {
    if (n.is_string()) { out.notes.push_back(n.get<std::string>()); }
  }

  // Materials, by id.
  std::map<std::string, Material> mats;
  std::map<std::string, Json> mat_json;
  for (const auto& m : jget(cap, "materials", Json::array())) {
    Material x = material_of(m);
    if (x.id.empty()) { continue; }
    mat_json[x.id] = m;
    mats[x.id] = std::move(x);
  }
  std::map<std::string, Json> textures;
  for (const auto& t : jget(cap, "textures", Json::array())) {
    textures[jget<std::string>(t, "id", "")] = t;
  }
  std::map<std::string, Json> geoms;
  for (const auto& g : jget(cap, "geometries", Json::array())) {
    geoms[jget<std::string>(g, "id", "")] = g;
  }
  // Its shaders: the streams, programs and draws of its shaded objects.
  Shaders sh;
  for (const auto& x : jget(cap, "streams", Json::array())) {
    sh.streams[jget<std::string>(x, "id", "")] = x;
  }
  for (const auto& x : jget(cap, "programs", Json::array())) {
    sh.programs[jget<std::string>(x, "id", "")] = x;
  }
  sh.shading = jget(cap, "shading", Json::object());
  sh.textures = textures;
  std::vector<Material> shaded_materials;

  const Json& objs = jget(cap, "objects", Json::array());
  if (objs.size() > kMostObjects) {
    return make_error(Code::InvalidArgument, std::format(
        "the program's scene holds more than {} objects", kMostObjects));
  }
  const Json& tracks = jget(cap, "tracks", Json::object());
  const Mat4 C = gltf_to_valtz(), Ci = valtz_to_gltf();

  // Every object's world in Valtz's frame at every frame: its matrices
  // carried on from the frame they were sent at.
  std::map<std::string, std::vector<Mat4>> world;
  std::map<std::string, std::vector<bool>> shown;
  std::map<std::string, std::string> kind_of;
  for (const auto& o : objs) {
    const std::string id = jget<std::string>(o, "id", "");
    const std::string kind = jget<std::string>(o, "kind", "group");
    kind_of[id] = kind;
    const bool own_frame = kind == "camera" || kind == "light";
    const Json tr = tracks.contains(id) ? tracks[id] : Json::object();
    std::vector<Mat4> w(static_cast<std::size_t>(frames), mat4_identity());
    std::vector<bool> v(static_cast<std::size_t>(frames), true);
    // Sent at the frames it changed: each held until the next.
    std::map<std::int64_t, Mat4> sent;
    for (const auto& m : jget(tr, "m", Json::array())) {
      if (m.is_array() && m.size() == 17 && m[0].is_number()) {
        sent[m[0].get<std::int64_t>()] = mat_of(m, 1);
      }
    }
    std::map<std::int64_t, bool> seen;
    for (const auto& x : jget(tr, "v", Json::array())) {
      if (x.is_array() && x.size() == 2) {
        seen[x[0].get<std::int64_t>()] = x[1].get<int>() != 0;
      }
    }
    Mat4 cur = sent.empty() ? mat4_identity() : sent.begin()->second;
    bool vis = seen.empty() ? true : seen.begin()->second;
    for (std::int64_t f = 0; f < frames; ++f) {
      if (auto it = sent.find(f); it != sent.end()) { cur = it->second; }
      if (auto it = seen.find(f); it != seen.end()) { vis = it->second; }
      // V = C W C^-1, a camera's or light's own frame kept: C W.
      Mat4 vw = mat4_mul(C, mat4_mul(cur, Ci));
      if (own_frame) { vw = mat4_mul(vw, C); }
      w[static_cast<std::size_t>(f)] = vw;
      v[static_cast<std::size_t>(f)] = vis;
    }
    world[id] = std::move(w);
    shown[id] = std::move(v);
  }

  std::size_t budget = kMostVertices;
  std::map<std::string, Geometry> geometry_cache;
  // A mesh node by what it is made of: one geometry and its materials
  // shared by objects is one node.
  std::map<std::string, int> node_of;
  std::set<std::string> kept;   // the ids kept (objects left out are not)
  std::map<std::string, std::string> parent_of;
  std::size_t skinned = 0, untextured_maps = 0;

  for (const auto& o : objs) {
    const std::string id = jget<std::string>(o, "id", "");
    const std::string kind = jget<std::string>(o, "kind", "group");
    if (id.empty()) { continue; }
    std::string parent = jget<std::string>(o, "parent", "");
    // Its parent left out, or not taken: under the nearest one kept.
    while (!parent.empty() && !kept.count(parent)) {
      auto it = parent_of.find(parent);
      parent = it == parent_of.end() ? std::string() : it->second;
    }
    parent_of[id] = parent;
    if (kind == "left") {
      ++out.left_out;
      continue;
    }
    SceneObject so;
    so.id = id;
    so.name = jget<std::string>(o, "name", "");
    so.parent = parent;
    if (so.name.empty()) { so.name = jget<std::string>(o, "type", id); }
    if (kind == "camera") {
      so.kind = SceneObjectKind::Camera;
      const Json c = jget(o, "camera", Json::object());
      const double zoom = std::max(1e-6, jget(c, "zoom", 1.0));
      so.camera.ortho = jget(c, "ortho", false);
      so.camera.znear = std::max(1e-6, jget(c, "near", 0.1));
      so.camera.zfar = std::max(so.camera.znear * 2, jget(c, "far", 2000.0));
      if (so.camera.ortho) {
        so.camera.ortho_height =
            std::abs(jget(c, "top", 1.0) - jget(c, "bottom", -1.0)) / zoom;
      } else {
        // three.js's fov is the vertical one; its zoom narrows it.
        const double fov = jget(c, "fov", 50.0) * kPi / 180;
        so.camera.yfov =
            2 * std::atan(std::tan(fov / 2) / zoom) * 180 / kPi;
      }
      ++out.cameras;
    } else if (kind == "light") {
      const Json l = jget(o, "light", Json::object());
      const std::string type = jget<std::string>(l, "type", "point");
      so.kind = SceneObjectKind::Light;
      const auto c = rgb_of(jget(l, "color", Json()), {1, 1, 1});
      so.light.color = c;
      const double in = std::max(0.0, jget(l, "intensity", 1.0));
      if (type == "directional") {
        so.light.type = "sun";
        so.light.power = in;   // lux as W/m², as the exporter writes it
      } else {
        so.light.type = type == "spot" ? "spot" : "point";
        // Candela to watts: write_scene_glb's inverse.
        so.light.power = in * 4 * kPi * 1000 / 683;
        if (type == "spot") {
          so.light.spot_angle = std::clamp(
              2 * jget(l, "angle", kPi / 3) * 180 / kPi, 1.0, 180.0);
          so.light.spot_blend =
              std::clamp(jget(l, "penumbra", 0.0), 0.0, 1.0);
        }
      }
      ++out.lights;
    } else if (kind == "shaded") {
      // Drawn by its own program (shader-msl.h): its node its streams.
      const Json sj = jget(o, "shaded", Json::object());
      auto st = sh.streams.find(jget<std::string>(sj, "stream", ""));
      if (st == sh.streams.end()) {
        ++out.left_out;
        continue;
      }
      std::vector<std::string> mids;
      for (const auto& m : jget(sj, "materials", Json::array())) {
        mids.push_back(m.is_string() ? m.get<std::string>() : "");
      }
      Json shading;
      VALTZ_ASSIGN(MeshData m,
                   shaded_node(dir, id, st->second, mids,
                               jget<std::string>(sj, "mode", "triangles"),
                               mats, mat_json, sh, &budget, shading,
                               shaded_materials));
      so.kind = SceneObjectKind::Mesh;
      so.source_node = static_cast<int>(out.nodes.size());
      so.rest["shading"] = std::move(shading);
      out.triangles += m.triangles();
      out.nodes.push_back(std::move(m));
    } else if (kind == "mesh") {
      const Json mj = jget(o, "mesh", Json::object());
      const std::string gid = jget<std::string>(mj, "geometry", "");
      auto gi = geoms.find(gid);
      if (gi == geoms.end()) {
        ++out.left_out;
        continue;
      }
      std::vector<std::string> mids;
      for (const auto& m : jget(mj, "materials", Json::array())) {
        mids.push_back(m.is_string() ? m.get<std::string>() : "");
      }
      if (mids.empty()) { mids.push_back(""); }
      if (jget(mj, "skinned", false) || jget(mj, "morph", false)) {
        ++skinned;
      }
      const Json inst = jget(mj, "instances", Json());
      const Material* first = mats.count(mids[0]) ? &mats[mids[0]] : nullptr;
      const Json fj = first ? mat_json[mids[0]] : Json::object();
      const bool mapped = first && jget(fj, "map", Json()).is_string();
      const bool flat = first && jget(fj, "flat", false);
      const bool vcol = first && jget(fj, "vertex_colors", false) &&
                        jget(gi->second, "colors", 0) > 0;
      // A primitive Valtz has, one plain material on it: Valtz's own.
      auto prim = primitive_of(gi->second);
      // Seen from inside, or over what is behind it: a part's own way of
      // being drawn, which a primitive's object material has not.
      const bool inward = first && (jget(fj, "side", 0) == 1 ||
                                    jget(fj, "blending", 1) == 2 ||
                                    (jget(fj, "transparent", false) &&
                                     jget(fj, "opacity", 1.0) < 1));
      if (prim && mids.size() == 1 && !mapped && !flat && !vcol &&
          !inward && !inst.is_object()) {
        so.kind = SceneObjectKind::Primitive;
        so.primitive = *prim;
        if (first) { so.material = first->id; }
        ++out.primitives;
      } else {
        so.kind = SceneObjectKind::Mesh;
        std::string key = gid;
        for (const auto& m : mids) { key += "|" + m; }
        if (inst.is_object()) { key += "|#" + id; }
        auto ni = node_of.find(key);
        if (ni == node_of.end()) {
          auto gc = geometry_cache.find(gid);
          if (gc == geometry_cache.end()) {
            VALTZ_ASSIGN(Geometry g, read_geometry(dir, gi->second, &budget));
            gc = geometry_cache.emplace(gid, std::move(g)).first;
          }
          const Geometry& g = gc->second;
          MeshData m = g.mesh;
          bool any_vcol = false, any_flat = false;
          const Json* mapped_tex = nullptr;
          for (std::size_t pi = 0; pi < m.parts.size(); ++pi) {
            const int mi = g.part_material[pi];
            const std::string mid =
                mi >= 0 && mi < static_cast<int>(mids.size())
                    ? mids[static_cast<std::size_t>(mi)] : mids[0];
            if (!mats.count(mid)) { continue; }
            const MeshPart keep = m.parts[pi];
            m.parts[pi] = part_of(mats[mid]);
            m.parts[pi].first = keep.first;
            m.parts[pi].count = keep.count;
            const Json& mjj = mat_json[mid];
            any_vcol = any_vcol || jget(mjj, "vertex_colors", false);
            any_flat = any_flat || jget(mjj, "flat", false);
            const Json map = jget(mjj, "map", Json());
            if (map.is_string() && textures.count(map.get<std::string>())) {
              const Json& t = textures[map.get<std::string>()];
              auto file = inside(dir, jget<std::string>(t, "file", ""));
              auto bytes = file ? read_file(*file)
                                : Result<std::vector<std::uint8_t>>(
                                      file.error());
              if (bytes) {
                m.parts[pi].texture = std::move(*bytes);
                m.parts[pi].texture_mime = "image/png";
                if (!mapped_tex) { mapped_tex = &t; }
              } else {
                ++untextured_maps;
              }
            } else if (map.is_string()) {
              ++untextured_maps;
            }
          }
          // Its uvs as glTF's: the map's matrix on them, v flipped where
          // three.js flips its picture.
          if (mapped_tex && m.uvs.size() == m.vertices() * 2) {
            const Json mx = jget(*mapped_tex, "matrix", Json());
            double t[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
            if (mx.is_array() && mx.size() == 9) {
              for (int i = 0; i < 9; ++i) {
                if (mx[i].is_number()) { t[i] = mx[i].get<double>(); }
              }
            }
            const bool flip = jget(*mapped_tex, "flip_y", true);
            for (std::size_t v = 0; v < m.vertices(); ++v) {
              const double u = m.uvs[v * 2], w = m.uvs[v * 2 + 1];
              const double u2 = t[0] * u + t[3] * w + t[6];
              double w2 = t[1] * u + t[4] * w + t[7];
              if (flip) { w2 = 1 - w2; }
              m.uvs[v * 2] = float(u2);
              m.uvs[v * 2 + 1] = float(w2);
            }
          }
          // three.js reads a geometry's colours only where its material
          // asks.
          if (!any_vcol) { m.colors.clear(); }
          to_valtz(m.positions);
          to_valtz(m.normals);
          if (any_flat) {
            m.make_flat();
          } else if (m.normals.size() != m.positions.size()) {
            m.compute_normals();
          }
          // Instances baked: each placed by its matrix (three.js's frame,
          // turned to Valtz's), in its colour.
          if (inst.is_object()) {
            const auto count = jget<std::size_t>(inst, "count", 0);
            const bool icol = jget(inst, "colors", false);
            VALTZ_ASSIGN(const fs::path f,
                         inside(dir, jget<std::string>(inst, "file", "")));
            VALTZ_ASSIGN(auto b, read_file(f));
            if (b.size() != count * (16 + (icol ? 3 : 0)) * 4) {
              return bad("an instanced mesh's file is not its size");
            }
            if (count * m.vertices() > budget) {
              return make_error(Code::InvalidArgument, std::format(
                  "the program's scene holds more than {} vertices",
                  kMostVertices));
            }
            budget -= count * m.vertices();
            const float* fp = reinterpret_cast<const float*>(b.data());
            MeshData all;
            for (std::size_t i = 0; i < count; ++i) {
              Mat4 im;
              for (int k = 0; k < 16; ++k) { im[k] = fp[i * 16 + k]; }
              MeshData one = m;
              if (icol) {
                const float* c = fp + count * 16 + i * 3;
                if (!one.has_colors()) {
                  one.colors.assign(one.vertices() * 4, 1.f);
                }
                for (std::size_t v = 0; v < one.vertices(); ++v) {
                  for (int k = 0; k < 3; ++k) { one.colors[v * 4 + k] *= c[k]; }
                }
              }
              all.append(one, mat4_mul(C, mat4_mul(im, Ci)));
              if (i == 0) { all.parts = one.parts; }
            }
            // Its parts once, over every instance's triangles: the
            // instances' copies of a part joined.
            if (count > 0 && !m.parts.empty()) {
              MeshData joined = all;
              joined.indices.clear();
              joined.parts.clear();
              const auto per = static_cast<std::uint32_t>(m.vertices());
              for (const auto& p : m.parts) {
                MeshPart q = p;
                q.first = static_cast<std::uint32_t>(joined.indices.size());
                for (std::size_t i = 0; i < count; ++i) {
                  for (std::uint32_t k = 0; k < p.count; ++k) {
                    joined.indices.push_back(
                        m.indices[p.first + k] +
                        per * static_cast<std::uint32_t>(i));
                  }
                }
                q.count = static_cast<std::uint32_t>(joined.indices.size()) -
                          q.first;
                joined.parts.push_back(std::move(q));
              }
              all = std::move(joined);
            }
            m = std::move(all);
          }
          if (m.indices.empty()) {
            ++out.left_out;
            continue;
          }
          out.triangles += m.triangles();
          ni = node_of.emplace(key, static_cast<int>(out.nodes.size()))
                   .first;
          out.nodes.push_back(std::move(m));
        }
        so.source_node = ni->second;
        // One plain material colouring all of it: named on the object.
        if (mids.size() == 1 && first && !mapped && !inward) {
          so.material = first->id;
        }
      }
    } else {
      so.kind = SceneObjectKind::Group;
    }

    // Its place: its world seen from its parent's, a key where the frames
    // either side do not put it.
    const auto& w = world[id];
    const auto& vis = shown[id];
    std::vector<Transform> local(static_cast<std::size_t>(frames));
    for (std::int64_t f = 0; f < frames; ++f) {
      const auto fi = static_cast<std::size_t>(f);
      Mat4 l = w[fi];
      if (!parent.empty()) { l = mat4_mul(inverse(world[parent][fi]), l); }
      local[fi] = transform_of(l);
      if (f > 0) { local[fi].r = continuous(local[fi].r, local[fi - 1].r); }
    }
    const bool ever = std::find(vis.begin(), vis.end(), true) != vis.end();
    const bool always = std::find(vis.begin(), vis.end(), false) == vis.end();
    so.visible = ever;
    // Shown at some frames: its scale 0 where it is hidden.
    if (ever && !always) {
      for (std::size_t f = 0; f < local.size(); ++f) {
        if (!vis[f]) { local[f].s = {0, 0, 0}; }
      }
    }
    auto at = [&](std::int64_t f) {
      return local[static_cast<std::size_t>(f)];
    };
    for (std::int64_t f = 0; f < frames; ++f) {
      bool key = f == 0;
      if (!key && f == frames - 1) {
        key = !near(at(f), at(f - 1));
      } else if (!key) {
        // Off the line from the frame before to the frame after: a key.
        key = !near(at(f), lerp(at(f - 1), at(f + 1), 0.5)) ||
              vis[static_cast<std::size_t>(f)] !=
                  vis[static_cast<std::size_t>(f - 1)] ||
              vis[static_cast<std::size_t>(f)] !=
                  vis[static_cast<std::size_t>(f + 1)];
      }
      if (!key) { continue; }
      Keyframe<Transform> k{f, at(f), Interp::Linear};
      so.transform.keys.push_back(k);
    }
    // Held where the next key shows it otherwise: no shrinking in between.
    auto& keys = so.transform.keys;
    for (std::size_t i = 0; i + 1 < keys.size(); ++i) {
      if (vis[static_cast<std::size_t>(keys[i].frame)] !=
          vis[static_cast<std::size_t>(keys[i + 1].frame)]) {
        keys[i].interp = Interp::Hold;
      }
    }
    so.keyed = keys.size() > 1;
    if (!so.keyed && !keys.empty()) { keys[0].frame = 0; }
    s.objects.push_back(std::move(so));
    kept.insert(id);
    ++out.objects;
  }

  // The materials the objects name, and those on the mesh file's parts.
  std::set<std::string> used;
  for (const auto& o : s.objects) {
    if (!o.material.empty()) { used.insert(o.material); }
  }
  for (const auto& [id, m] : mats) {
    if (used.count(id)) { s.materials.push_back(m); }
  }
  for (auto& m : shaded_materials) { s.materials.push_back(std::move(m)); }
  if (sh.failed) {
    out.notes.push_back(std::format(
        "{} shaded part{} drawn in {} material's colour: {} shader could "
        "not be made Metal ({})", sh.failed, sh.failed == 1 ? "" : "s",
        sh.failed == 1 ? "its" : "their", sh.failed == 1 ? "its" : "a",
        sh.first_error));
  }
  for (const auto& n : sh.notes) { out.notes.push_back(n); }
  if (sh.undrawn) {
    out.notes.push_back(std::format(
        "{} shaded part{} never drawn by three.js: drawn in {} material's "
        "colour", sh.undrawn, sh.undrawn == 1 ? "" : "s",
        sh.undrawn == 1 ? "its" : "their"));
  }
  const std::string cam = jget<std::string>(cap, "camera", "");
  if (kept.count(cam) && kind_of[cam] == "camera") {
    s.active_camera = cam;
    // The viewport opens as the program framed it: its sea or sky may be
    // far wider than what it looks at.
    s.rest["opens_through_camera"] = true;
  }
  const Json bg = jget(cap, "background", Json());
  if (bg.is_array() && bg.size() == 3) {
    s.background = rgb_of(bg, s.background);
  }
  if (skinned) {
    out.notes.push_back(std::format(
        "{} skinned or morphing mesh{} kept in {} rest shape: Valtz keys "
        "objects, not their vertices", skinned, skinned == 1 ? "" : "es",
        skinned == 1 ? "its" : "their"));
  }
  if (untextured_maps) {
    out.notes.push_back(std::format(
        "{} texture{} could not be read: drawn in {} material's colour",
        untextured_maps, untextured_maps == 1 ? "" : "s",
        untextured_maps == 1 ? "its" : "their"));
  }
  s.tidy();
  return out;
}

Status
write_mesh_nodes(const std::vector<MeshData>& nodes, const fs::path& out)
{
  Scene s;
  std::map<std::string, MeshData> meshes;
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    SceneObject o;
    o.id = std::format("n{}", i);
    o.name = o.id;
    o.kind = SceneObjectKind::Mesh;
    s.objects.push_back(o);
    meshes.emplace(o.id, nodes[i]);
  }
  VALTZ_ASSIGN(const GlbExport ex, write_scene_glb(s, meshes, 0, out));
  if (ex.meshes != nodes.size()) {
    return make_error(Code::Io, "the scene's meshes were not all written");
  }
  return {};
}

}  // namespace valtz::media
