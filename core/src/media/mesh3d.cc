#include "valtz/media/mesh3d.h"

#include "valtz/base/text.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>

namespace valtz::media {

namespace fs = std::filesystem;

namespace {

constexpr double kPi = 3.14159265358979323846;

Error
unreadable(const std::string& why)
{
  return make_error(Code::Corrupt, "not a glTF file Valtz reads: " + why);
}

Result<std::vector<std::uint8_t>>
slurp(const fs::path& p)
{
  std::ifstream f(p, std::ios::binary);
  if (!f) {
    return make_error(Code::NotFound, "cannot open " + p.string());
  }
  return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)),
                                   std::istreambuf_iterator<char>());
}

std::uint32_t
u32_at(const std::vector<std::uint8_t>& b, std::size_t at)
{
  std::uint32_t v = 0;
  std::memcpy(&v, b.data() + at, 4);
  return v;
}

// A glTF document and its buffers' bytes.
struct Doc {
  Json json;
  std::vector<std::vector<std::uint8_t>> buffers;
  fs::path dir;
};

Result<Doc>
open_doc(const fs::path& path)
{
  VALTZ_ASSIGN(auto bytes, slurp(path));
  Doc d;
  d.dir = path.parent_path();
  std::vector<std::uint8_t> bin;
  bool glb = bytes.size() >= 12 && u32_at(bytes, 0) == 0x46546C67u;
  if (glb) {
    if (u32_at(bytes, 4) != 2) {
      return unreadable("glTF " + std::to_string(u32_at(bytes, 4)) +
                        " (2 is read)");
    }
    std::size_t at = 12;
    const std::size_t end = std::min<std::size_t>(u32_at(bytes, 8),
                                                  bytes.size());
    while (at + 8 <= end) {
      const std::uint32_t len = u32_at(bytes, at);
      const std::uint32_t type = u32_at(bytes, at + 4);
      if (at + 8 + len > end) { return unreadable("a chunk cut short"); }
      const auto* p = bytes.data() + at + 8;
      if (type == 0x4E4F534Au) {
        d.json = Json::parse(std::string(p, p + len), nullptr, false);
      } else if (type == 0x004E4942u && bin.empty()) {
        bin.assign(p, p + len);
      }
      at += 8 + ((len + 3) & ~3u);
    }
  } else {
    d.json = Json::parse(std::string(bytes.begin(), bytes.end()), nullptr,
                         false);
  }
  if (!d.json.is_object()) { return unreadable("its JSON does not parse"); }
  for (const char* ext : {"KHR_draco_mesh_compression",
                          "EXT_meshopt_compression",
                          "KHR_meshopt_compression"}) {
    for (const auto& r : jget(d.json, "extensionsRequired", Json::array())) {
      if (r.is_string() && r.get<std::string>() == ext) {
        return unreadable(std::string("its meshes are compressed (") + ext +
                          ")");
      }
    }
  }
  std::size_t i = 0;
  for (const auto& b : jget(d.json, "buffers", Json::array())) {
    const std::string uri = jget<std::string>(b, "uri", "");
    if (uri.empty()) {
      d.buffers.push_back(i == 0 ? bin : std::vector<std::uint8_t>{});
    } else if (uri.rfind("data:", 0) == 0) {
      const auto comma = uri.find(',');
      auto raw = comma == std::string::npos
                     ? std::nullopt
                     : unbase64(std::string_view(uri).substr(comma + 1));
      if (!raw) { return unreadable("a buffer's data URI does not decode"); }
      d.buffers.push_back(std::move(*raw));
    } else {
      // Beside the file (a relative path; never outside its folder).
      const fs::path p = (d.dir / uri).lexically_normal();
      if (p.string().rfind(d.dir.lexically_normal().string(), 0) != 0) {
        return unreadable("a buffer outside its folder: " + uri);
      }
      auto r = slurp(p);
      if (!r) { return unreadable("its buffer " + uri + " is missing"); }
      d.buffers.push_back(std::move(*r));
    }
    ++i;
  }
  return d;
}

// A document's array by reference -- jget copies it, and a file of many
// meshes reads its accessors thousands of times -- or an empty one.
const Json&
member(const Json& j, const char* k)
{
  static const Json none = Json::array();
  const auto it = j.find(k);
  return it != j.end() && it->is_array() ? *it : none;
}

// An accessor's elements as floats (`comps` a element), normalized
// integers read as glTF says.
Result<std::vector<float>>
read_floats(const Doc& d, int index, int comps)
{
  const Json& accs = member(d.json, "accessors");
  if (index < 0 || index >= static_cast<int>(accs.size())) {
    return unreadable("an accessor that is not there");
  }
  const Json& a = accs[index];
  const auto count = jget<std::size_t>(a, "count", 0);
  const int ctype = jget(a, "componentType", 5126);
  const bool norm = jget(a, "normalized", false);
  std::vector<float> out(count * comps, 0.f);
  if (!a.contains("bufferView")) { return out; }   // all zeros (sparse)
  const Json& views = member(d.json, "bufferViews");
  const int vi = jget(a, "bufferView", -1);
  if (vi < 0 || vi >= static_cast<int>(views.size())) {
    return unreadable("a buffer view that is not there");
  }
  const Json& v = views[vi];
  const int bi = jget(v, "buffer", 0);
  if (bi < 0 || bi >= static_cast<int>(d.buffers.size())) {
    return unreadable("a buffer that is not there");
  }
  const auto& buf = d.buffers[bi];
  const std::size_t base = jget<std::size_t>(v, "byteOffset", 0) +
                           jget<std::size_t>(a, "byteOffset", 0);
  const std::size_t csize = ctype == 5126 || ctype == 5125 ? 4
                            : ctype == 5123 || ctype == 5122 ? 2 : 1;
  const std::size_t stride = std::max<std::size_t>(
      jget<std::size_t>(v, "byteStride", 0), csize * comps);
  if (count > 0 && base + stride * (count - 1) + csize * comps > buf.size()) {
    return unreadable("an accessor past its buffer's end");
  }
  for (std::size_t e = 0; e < count; ++e) {
    const std::uint8_t* p = buf.data() + base + stride * e;
    for (int c = 0; c < comps; ++c) {
      const std::uint8_t* q = p + csize * c;
      float x = 0;
      switch (ctype) {
        case 5126: std::memcpy(&x, q, 4); break;
        case 5125: { std::uint32_t u; std::memcpy(&u, q, 4); x = float(u); }
          break;
        case 5123: { std::uint16_t u; std::memcpy(&u, q, 2);
          x = norm ? u / 65535.f : float(u); } break;
        case 5122: { std::int16_t u; std::memcpy(&u, q, 2);
          x = norm ? std::max(u / 32767.f, -1.f) : float(u); } break;
        case 5121: x = norm ? *q / 255.f : float(*q); break;
        case 5120: { auto s = static_cast<std::int8_t>(*q);
          x = norm ? std::max(s / 127.f, -1.f) : float(s); } break;
        default: return unreadable("an accessor of an unknown type");
      }
      out[e * comps + c] = x;
    }
  }
  return out;
}

Result<std::vector<std::uint32_t>>
read_indices(const Doc& d, int index)
{
  VALTZ_ASSIGN(auto f, read_floats(d, index, 1));
  std::vector<std::uint32_t> out(f.size());
  for (std::size_t i = 0; i < f.size(); ++i) {
    out[i] = static_cast<std::uint32_t>(f[i]);
  }
  return out;
}

Mat4
node_matrix(const Json& n)
{
  const Json m = jget(n, "matrix", Json());
  if (m.is_array() && m.size() == 16) {
    Mat4 r{};
    for (int i = 0; i < 16; ++i) {
      r[i] = m[i].is_number() ? m[i].get<double>() : 0;
    }
    return r;
  }
  auto arr = [&](const char* k, std::vector<double> def) {
    const Json a = jget(n, k, Json());
    if (a.is_array() && a.size() == def.size()) {
      for (std::size_t i = 0; i < def.size(); ++i) {
        if (a[i].is_number()) { def[i] = a[i].get<double>(); }
      }
    }
    return def;
  };
  const auto t = arr("translation", {0, 0, 0});
  const auto q = arr("rotation", {0, 0, 0, 1});
  const auto s = arr("scale", {1, 1, 1});
  const double x = q[0], y = q[1], z = q[2], w = q[3];
  const double r00 = 1 - 2 * (y * y + z * z), r01 = 2 * (x * y - z * w),
               r02 = 2 * (x * z + y * w);
  const double r10 = 2 * (x * y + z * w), r11 = 1 - 2 * (x * x + z * z),
               r12 = 2 * (y * z - x * w);
  const double r20 = 2 * (x * z - y * w), r21 = 2 * (y * z + x * w),
               r22 = 1 - 2 * (x * x + y * y);
  return {r00 * s[0], r10 * s[0], r20 * s[0], 0,
          r01 * s[1], r11 * s[1], r21 * s[1], 0,
          r02 * s[2], r12 * s[2], r22 * s[2], 0,
          t[0],       t[1],       t[2],       1};
}

// A picture's bytes (a buffer view's or a data URI's or a file beside).
void
image_bytes(const Doc& d, int tex, MeshPart& part)
{
  const Json& texs = member(d.json, "textures");
  if (tex < 0 || tex >= static_cast<int>(texs.size())) { return; }
  const int src = jget(texs[tex], "source", -1);
  const Json& imgs = member(d.json, "images");
  if (src < 0 || src >= static_cast<int>(imgs.size())) { return; }
  const Json& im = imgs[src];
  std::string mime = jget<std::string>(im, "mimeType", "");
  std::vector<std::uint8_t> bytes;
  if (im.contains("bufferView")) {
    const Json& views = member(d.json, "bufferViews");
    const int vi = jget(im, "bufferView", -1);
    if (vi < 0 || vi >= static_cast<int>(views.size())) { return; }
    const int bi = jget(views[vi], "buffer", 0);
    if (bi < 0 || bi >= static_cast<int>(d.buffers.size())) { return; }
    const auto off = jget<std::size_t>(views[vi], "byteOffset", 0);
    const auto len = jget<std::size_t>(views[vi], "byteLength", 0);
    const auto& b = d.buffers[bi];
    if (off + len > b.size()) { return; }
    bytes.assign(b.begin() + off, b.begin() + off + len);
  } else {
    const std::string uri = jget<std::string>(im, "uri", "");
    if (uri.rfind("data:", 0) == 0) {
      const auto comma = uri.find(',');
      if (comma == std::string::npos) { return; }
      if (mime.empty()) { mime = uri.substr(5, uri.find(';') - 5); }
      auto raw = unbase64(std::string_view(uri).substr(comma + 1));
      if (raw) { bytes = std::move(*raw); }
    } else if (!uri.empty()) {
      const fs::path p = (d.dir / uri).lexically_normal();
      if (p.string().rfind(d.dir.lexically_normal().string(), 0) == 0) {
        if (auto r = slurp(p)) { bytes = std::move(*r); }
      }
    }
  }
  if (bytes.size() >= 4 && bytes[0] == 0x89 && bytes[1] == 'P') {
    mime = "image/png";
  } else if (bytes.size() >= 3 && bytes[0] == 0xFF && bytes[1] == 0xD8) {
    mime = "image/jpeg";
  } else {
    return;   // a type the app does not decode (KTX2, WebP ...)
  }
  part.texture = std::move(bytes);
  part.texture_mime = mime;
}

void
apply_material(const Doc& d, int mat, MeshPart& part)
{
  const Json& mats = member(d.json, "materials");
  if (mat < 0 || mat >= static_cast<int>(mats.size())) { return; }
  const Json& m = mats[mat];
  const Json pbr = jget(m, "pbrMetallicRoughness", Json::object());
  const Json bc = jget(pbr, "baseColorFactor", Json());
  if (bc.is_array() && bc.size() == 4) {
    for (int i = 0; i < 4; ++i) {
      if (bc[i].is_number()) { part.base_color[i] = bc[i].get<float>(); }
    }
  }
  part.metallic = jget(pbr, "metallicFactor", 1.f);
  part.roughness = jget(pbr, "roughnessFactor", 1.f);
  // Its metal and roughness in a picture (not read here): the factors
  // alone are its picture's scale -- often 1 and 1, a black mirror drawn
  // by them. A dielectric's middle in their place.
  if (pbr.contains("metallicRoughnessTexture")) {
    part.metallic = 0;
    part.roughness = 0.6f;
  }
  const Json em = jget(m, "emissiveFactor", Json());
  if (em.is_array() && em.size() == 3) {
    for (int i = 0; i < 3; ++i) {
      if (em[i].is_number()) { part.emissive[i] = em[i].get<float>(); }
    }
  }
  part.double_sided = jget(m, "doubleSided", false);
  part.back_side = jget<std::string>(jget(m, "extras", Json::object()),
                                     "valtz_side", "") == "back";
  if (jget<std::string>(jget(m, "extras", Json::object()), "valtz_blend",
                        "") == "add") {
    part.blend = 2;
  } else if (jget<std::string>(m, "alphaMode", "") == "BLEND") {
    part.blend = 1;
  }
  const Json bt = jget(pbr, "baseColorTexture", Json());
  if (bt.is_object()) { image_bytes(d, jget(bt, "index", -1), part); }
}

// The normals' matrix: the inverse transpose of `m`'s 3 x 3.
std::array<double, 9>
normal_matrix(const Mat4& m)
{
  const double a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9],
               g = m[2], h = m[6], i = m[10];
  const double A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
  const double D = -(b * i - c * h), E = a * i - c * g, F = -(a * h - b * g);
  const double G = b * f - c * e, H = -(a * f - c * d), I = a * e - b * d;
  const double det = a * A + b * B + c * C;
  const double k = det == 0 ? 0 : 1 / det;
  // inverse = adj^T / det; its transpose = cofactors / det.
  return {A * k, B * k, C * k, D * k, E * k, F * k, G * k, H * k, I * k};
}

void
put_vec(std::ofstream& f, const void* p, std::size_t n)
{
  f.write(static_cast<const char*>(p), static_cast<std::streamsize>(n));
}

}  // namespace

Mat4
gltf_to_valtz()
{
  // Valtz (x, y, z) = glTF (x, -z, y): +90 degrees about X.
  return {1, 0, 0, 0, 0, 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1};
}

Mat4
valtz_to_gltf()
{
  return {1, 0, 0, 0, 0, 0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1};
}

Bounds
MeshData::bounds() const
{
  Bounds b;
  for (std::size_t i = 0; i + 2 < positions.size(); i += 3) {
    b.add({positions[i], positions[i + 1], positions[i + 2]});
  }
  return b;
}

void
MeshData::compute_normals()
{
  normals.assign(positions.size(), 0.f);
  for (std::size_t t = 0; t + 2 < indices.size(); t += 3) {
    const auto i0 = indices[t] * 3, i1 = indices[t + 1] * 3,
               i2 = indices[t + 2] * 3;
    if (std::max({i0, i1, i2}) + 2 >= positions.size()) { continue; }
    const float ax = positions[i1] - positions[i0],
                ay = positions[i1 + 1] - positions[i0 + 1],
                az = positions[i1 + 2] - positions[i0 + 2];
    const float bx = positions[i2] - positions[i0],
                by = positions[i2 + 1] - positions[i0 + 1],
                bz = positions[i2 + 2] - positions[i0 + 2];
    const float nx = ay * bz - az * by, ny = az * bx - ax * bz,
                nz = ax * by - ay * bx;
    for (auto i : {i0, i1, i2}) {
      normals[i] += nx;
      normals[i + 1] += ny;
      normals[i + 2] += nz;
    }
  }
  for (std::size_t i = 0; i + 2 < normals.size(); i += 3) {
    const float l = std::sqrt(normals[i] * normals[i] +
                              normals[i + 1] * normals[i + 1] +
                              normals[i + 2] * normals[i + 2]);
    if (l > 0) {
      normals[i] /= l;
      normals[i + 1] /= l;
      normals[i + 2] /= l;
    } else {
      normals[i + 2] = 1;
    }
  }
}

void
MeshData::make_flat()
{
  const bool uv = uvs.size() / 2 == vertices() && !uvs.empty();
  const bool col = has_colors();
  MeshData f;
  f.parts = parts;
  f.positions.reserve(indices.size() * 3);
  for (std::size_t t = 0; t + 2 < indices.size(); t += 3) {
    for (int k = 0; k < 3; ++k) {
      const std::size_t i = indices[t + k];
      f.positions.insert(f.positions.end(),
                         {positions[i * 3], positions[i * 3 + 1],
                          positions[i * 3 + 2]});
      if (uv) { f.uvs.insert(f.uvs.end(), {uvs[i * 2], uvs[i * 2 + 1]}); }
      if (col) {
        f.colors.insert(f.colors.end(), colors.begin() + i * 4,
                        colors.begin() + i * 4 + 4);
      }
      f.indices.push_back(static_cast<std::uint32_t>(t + k));
    }
  }
  // Each vertex its own face's: the smooth sum over one face.
  f.compute_normals();
  *this = std::move(f);
}

void
MeshData::append(const MeshData& o, const Mat4& m)
{
  const auto base = static_cast<std::uint32_t>(vertices());
  const auto first = static_cast<std::uint32_t>(indices.size());
  const auto nm = normal_matrix(m);
  for (std::size_t v = 0; v < o.vertices(); ++v) {
    const Vec3 p = mat4_point(m, {o.positions[v * 3], o.positions[v * 3 + 1],
                                  o.positions[v * 3 + 2]});
    positions.insert(positions.end(), {float(p.x), float(p.y), float(p.z)});
    double nx = 0, ny = 0, nz = 1;
    if (o.normals.size() == o.positions.size()) {
      const double a = o.normals[v * 3], b = o.normals[v * 3 + 1],
                   c = o.normals[v * 3 + 2];
      nx = nm[0] * a + nm[3] * b + nm[6] * c;
      ny = nm[1] * a + nm[4] * b + nm[7] * c;
      nz = nm[2] * a + nm[5] * b + nm[8] * c;
      const double l = std::sqrt(nx * nx + ny * ny + nz * nz);
      if (l > 0) { nx /= l; ny /= l; nz /= l; }
    }
    normals.insert(normals.end(), {float(nx), float(ny), float(nz)});
    if (o.uvs.size() / 2 == o.vertices()) {
      uvs.insert(uvs.end(), {o.uvs[v * 2], o.uvs[v * 2 + 1]});
    } else {
      uvs.insert(uvs.end(), {0.f, 0.f});
    }
  }
  // Colours where either has them: white where one has none.
  if (o.has_colors() || !colors.empty()) {
    colors.resize(std::size_t(base) * 4, 1.f);
    if (o.has_colors()) {
      colors.insert(colors.end(), o.colors.begin(), o.colors.end());
    } else {
      colors.resize(colors.size() + o.vertices() * 4, 1.f);
    }
  }
  for (auto i : o.indices) { indices.push_back(base + i); }
  for (const auto& p : o.parts) {
    MeshPart q = p;
    q.first += first;
    parts.push_back(std::move(q));
  }
}

bool
is_gltf_file(const fs::path& p)
{
  auto ext = p.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
  if (ext == ".glb" || ext == ".gltf") { return true; }
  std::ifstream f(p, std::ios::binary);
  char m[4] = {};
  return f.read(m, 4) && std::memcmp(m, "glTF", 4) == 0;
}

namespace {

// read_gltf's and read_gltf_nodes': every node's own mesh into
// `per_node` where given, else what `only` asks into one.
// A buffer view's bytes.
std::optional<std::vector<std::uint8_t>>
view_bytes(const Doc& d, int vi)
{
  const Json& views = member(d.json, "bufferViews");
  if (vi < 0 || vi >= static_cast<int>(views.size())) { return std::nullopt; }
  const int bi = jget(views[vi], "buffer", 0);
  if (bi < 0 || bi >= static_cast<int>(d.buffers.size())) {
    return std::nullopt;
  }
  const auto off = jget<std::size_t>(views[vi], "byteOffset", 0);
  const auto len = jget<std::size_t>(views[vi], "byteLength", 0);
  const auto& b = d.buffers[bi];
  if (off + len > b.size()) { return std::nullopt; }
  return std::vector<std::uint8_t>(b.begin() + off, b.begin() + off + len);
}

// A shaded mesh's streams (write_scene_glb's extras) into `into`.
Status
read_streams_of(const Doc& d, const Json& vs, MeshData& into)
{
  into.draw_mode = jget<std::string>(vs, "mode", "triangles");
  into.instances = jget<std::uint32_t>(vs, "instances", 0);
  for (const auto& a : jget(vs, "attributes", Json::array())) {
    MeshStream st;
    st.name = jget<std::string>(a, "name", "");
    st.size = jget(a, "size", 1);
    st.instanced = jget(a, "instanced", false);
    if (st.name.empty() || st.size < 1 || st.size > 16) { continue; }
    VALTZ_ASSIGN(auto v, read_floats(d, jget(a, "accessor", -1), 1));
    st.data = std::move(v);
    into.streams.push_back(std::move(st));
  }
  const int ix = jget(vs, "indices", -1);
  if (ix >= 0) {
    VALTZ_ASSIGN(auto v, read_indices(d, ix));
    into.stream_indices = std::move(v);
  }
  const Json parts = jget(vs, "parts", Json::array());
  while (into.parts.size() < parts.size()) { into.parts.emplace_back(); }
  for (std::size_t i = 0; i < parts.size() && i < into.parts.size(); ++i) {
    if (parts[i].is_array() && parts[i].size() == 2) {
      into.parts[i].draw_first = parts[i][0].get<std::uint32_t>();
      into.parts[i].draw_count = parts[i][1].get<std::uint32_t>();
    }
  }
  const Json& images = jget(d.json, "images", Json::array());
  for (const auto& t : jget(vs, "textures", Json::array())) {
    // A PNG an image of the file's; raw pixels a buffer view of their own.
    const int im = jget(t, "image", -1);
    int v = jget(t, "view", -1);
    if (v < 0) {
      if (im < 0 || im >= static_cast<int>(images.size())) { continue; }
      v = jget(images[im], "bufferView", -1);
    }
    auto bytes = view_bytes(d, v);
    if (!bytes) { continue; }
    MeshShaderTexture x;
    x.bytes = std::move(*bytes);
    x.format = jget<std::string>(t, "format", "png");
    x.width = jget<std::uint32_t>(t, "width", 0);
    x.height = jget<std::uint32_t>(t, "height", 0);
    x.faces = jget<std::uint32_t>(t, "faces", 1);
    x.srgb = jget(t, "srgb", false);
    if (!x.whole()) { continue; }
    const Json sm = jget(t, "sampling", Json());
    if (sm.is_array() && sm.size() == 4) {
      for (int k = 0; k < 4; ++k) {
        x.sampling[k] = sm[k].get<std::uint32_t>();
      }
    }
    into.shader_textures[jget<std::string>(t, "id", "")] = std::move(x);
  }
  // Points or lines: framed by their positions -- three.js's own, its Y
  // up turned to Valtz's Z up, as program-scene.cc frames them (a node's
  // matrix places its triangles, not its raw streams).
  if (into.positions.empty()) {
    for (const auto& st : into.streams) {
      if (st.name != "position" || st.size != 3 || st.instanced) { continue; }
      const Mat4 to = gltf_to_valtz();
      for (std::size_t i = 0; i + 2 < st.data.size(); i += 3) {
        const Vec3 p = mat4_point(to, {st.data[i], st.data[i + 1],
                                       st.data[i + 2]});
        into.positions.insert(into.positions.end(),
                              {float(p.x), float(p.y), float(p.z)});
        into.normals.insert(into.normals.end(), {0, 0, 1});
        into.uvs.insert(into.uvs.end(), {0, 0});
      }
    }
  }
  return {};
}

Result<MeshData>
read_gltf_(const fs::path& path, GltfInfo* info, int only,
           std::map<int, MeshData>* per_node)
{
  VALTZ_ASSIGN(auto d, open_doc(path));
  const Json& nodes = jget(d.json, "nodes", Json::array());
  const Json& meshes = jget(d.json, "meshes", Json::array());
  MeshData out;
  GltfInfo gi;
  gi.nodes = nodes.size();
  gi.cameras = jget(d.json, "cameras", Json::array()).size();
  gi.animations = jget(d.json, "animations", Json::array()).size();
  gi.lights = jget(jget(jget(d.json, "extensions", Json::object()),
                        "KHR_lights_punctual", Json::object()),
                   "lights", Json::array()).size();
  // One mesh's primitives, placed by `m`.
  MeshData* into = &out;
  auto add_mesh = [&](int mi, const Mat4& m) -> Status {
    if (mi < 0 || mi >= static_cast<int>(meshes.size())) { return {}; }
    for (const auto& pr : jget(meshes[mi], "primitives", Json::array())) {
      const int mode = jget(pr, "mode", 4);
      if (mode != 4 && mode != 5 && mode != 6) { continue; }
      const Json attrs = jget(pr, "attributes", Json::object());
      if (!attrs.contains("POSITION")) { continue; }
      MeshData p;
      VALTZ_ASSIGN(auto pos, read_floats(d, jget(attrs, "POSITION", -1), 3));
      p.positions = std::move(pos);
      if (attrs.contains("NORMAL")) {
        VALTZ_ASSIGN(auto nor, read_floats(d, jget(attrs, "NORMAL", -1), 3));
        if (nor.size() == p.positions.size()) { p.normals = std::move(nor); }
      }
      if (attrs.contains("TEXCOORD_0")) {
        VALTZ_ASSIGN(auto uv, read_floats(d, jget(attrs, "TEXCOORD_0", -1), 2));
        if (uv.size() / 2 == p.vertices()) { p.uvs = std::move(uv); }
      }
      if (attrs.contains("COLOR_0")) {
        // RGB or RGBA, by the accessor's type.
        const Json& accs = member(d.json, "accessors");
        const int ci = jget(attrs, "COLOR_0", -1);
        const bool rgba = ci >= 0 && ci < static_cast<int>(accs.size()) &&
                          jget<std::string>(accs[ci], "type", "") == "VEC4";
        VALTZ_ASSIGN(auto col, read_floats(d, ci, rgba ? 4 : 3));
        if (col.size() / (rgba ? 4 : 3) == p.vertices()) {
          if (rgba) {
            p.colors = std::move(col);
          } else {
            p.colors.reserve(p.vertices() * 4);
            for (std::size_t v = 0; v < p.vertices(); ++v) {
              p.colors.insert(p.colors.end(), {col[v * 3], col[v * 3 + 1],
                                               col[v * 3 + 2], 1.f});
            }
          }
        }
      }
      std::vector<std::uint32_t> idx;
      if (pr.contains("indices")) {
        VALTZ_ASSIGN(auto ix, read_indices(d, jget(pr, "indices", -1)));
        idx = std::move(ix);
      } else {
        idx.resize(p.vertices());
        for (std::uint32_t i = 0; i < idx.size(); ++i) { idx[i] = i; }
      }
      if (mode == 5 || mode == 6) {   // a strip or a fan made triangles
        std::vector<std::uint32_t> t;
        for (std::size_t i = 2; i < idx.size(); ++i) {
          if (mode == 5) {
            if (i % 2 == 0) { t.insert(t.end(), {idx[i - 2], idx[i - 1],
                                                 idx[i]}); }
            else { t.insert(t.end(), {idx[i - 1], idx[i - 2], idx[i]}); }
          } else {
            t.insert(t.end(), {idx[0], idx[i - 1], idx[i]});
          }
        }
        idx = std::move(t);
      }
      idx.resize(idx.size() / 3 * 3);
      const std::size_t nv = p.vertices();
      if (std::any_of(idx.begin(), idx.end(),
                      [nv](std::uint32_t i) { return i >= nv; })) {
        return unreadable("an index past its vertices");
      }
      p.indices = std::move(idx);
      if (p.normals.empty()) { p.compute_normals(); }
      MeshPart part;
      part.count = static_cast<std::uint32_t>(p.indices.size());
      apply_material(d, jget(pr, "material", -1), part);
      p.parts.push_back(std::move(part));
      into->append(p, mat4_mul(gltf_to_valtz(), m));
      ++gi.parts;
    }
    const Json vs = jget(jget(meshes[mi], "extras", Json::object()),
                         "valtz_streams", Json());
    if (vs.is_object()) { VALTZ_TRY(read_streams_of(d, vs, *into)); }
    return {};
  };
  // The scene's roots (all nodes no other names, when it names none).
  std::vector<int> roots;
  const Json& scenes = jget(d.json, "scenes", Json::array());
  const int si = jget(d.json, "scene", 0);
  if (si >= 0 && si < static_cast<int>(scenes.size())) {
    for (const auto& n : jget(scenes[si], "nodes", Json::array())) {
      if (n.is_number_integer()) { roots.push_back(n.get<int>()); }
    }
  }
  if (roots.empty()) {
    std::set<int> kids;
    for (const auto& n : nodes) {
      for (const auto& c : jget(n, "children", Json::array())) {
        if (c.is_number_integer()) { kids.insert(c.get<int>()); }
      }
    }
    for (int i = 0; i < static_cast<int>(nodes.size()); ++i) {
      if (!kids.count(i)) { roots.push_back(i); }
    }
  }
  std::set<int> seen;
  std::function<Status(int, const Mat4&)> walk =
      [&](int ni, const Mat4& parent) -> Status {
    if (ni < 0 || ni >= static_cast<int>(nodes.size()) ||
        !seen.insert(ni).second) {
      return {};
    }
    const Json& n = nodes[ni];
    const Mat4 m = mat4_mul(parent, node_matrix(n));
    // One node's own mesh: that node's alone, where the file places it.
    if (n.contains("mesh") && (only < 0 || ni == only)) {
      into = per_node ? &(*per_node)[ni] : &out;
      VALTZ_TRY(add_mesh(jget(n, "mesh", -1), m));
    }
    for (const auto& c : jget(n, "children", Json::array())) {
      if (c.is_number_integer()) { VALTZ_TRY(walk(c.get<int>(), m)); }
    }
    return {};
  };
  for (int r : roots) { VALTZ_TRY(walk(r, mat4_identity())); }
  if (only >= 0 && (only >= static_cast<int>(nodes.size()) ||
                    !nodes[only].contains("mesh"))) {
    return unreadable(std::format("no mesh at its node {}", only));
  }
  if (nodes.empty()) {   // meshes and no nodes: each as it is
    for (int mi = 0; mi < static_cast<int>(meshes.size()); ++mi) {
      VALTZ_TRY(add_mesh(mi, mat4_identity()));
    }
  }
  if (per_node) {
    std::erase_if(*per_node, [](const auto& kv) {
      return kv.second.indices.empty() && !kv.second.shaded();
    });
    return out;
  }
  if (out.indices.empty() && !out.shaded()) {
    return unreadable("it holds no triangles");
  }
  gi.vertices = out.vertices();
  gi.triangles = out.triangles();
  gi.bounds = out.bounds();
  if (info) { *info = gi; }
  return out;
}

}  // namespace

Result<MeshData>
read_gltf(const fs::path& path, GltfInfo* info, int only)
{
  return read_gltf_(path, info, only, nullptr);
}

Result<std::map<int, MeshData>>
read_gltf_nodes(const fs::path& path)
{
  std::map<int, MeshData> out;
  auto r = read_gltf_(path, nullptr, -1, &out);
  if (!r.ok()) { return r.error(); }
  return out;
}

MeshData
tessellate(const Primitive& p)
{
  MeshData m;
  auto vert = [&](double x, double y, double z, double nx, double ny,
                  double nz, double u, double v) {
    m.positions.insert(m.positions.end(), {float(x), float(y), float(z)});
    m.normals.insert(m.normals.end(), {float(nx), float(ny), float(nz)});
    m.uvs.insert(m.uvs.end(), {float(u), float(v)});
    return static_cast<std::uint32_t>(m.vertices() - 1);
  };
  auto quad = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c,
                  std::uint32_t d) {
    m.indices.insert(m.indices.end(), {a, b, c, a, c, d});
  };
  const int seg = std::max(3, p.segments);
  if (p.shape == "cube") {
    const double h = p.size / 2;
    // A face each: its normal, and two axes across it.
    const double f[6][9] = {
        {1, 0, 0, 0, 1, 0, 0, 0, 1},  {-1, 0, 0, 0, -1, 0, 0, 0, 1},
        {0, 1, 0, -1, 0, 0, 0, 0, 1}, {0, -1, 0, 1, 0, 0, 0, 0, 1},
        {0, 0, 1, 1, 0, 0, 0, 1, 0},  {0, 0, -1, 1, 0, 0, 0, -1, 0}};
    for (const auto& q : f) {
      std::uint32_t v[4];
      const double cs[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
      for (int k = 0; k < 4; ++k) {
        const double a = cs[k][0], b = cs[k][1];
        v[k] = vert(h * (q[0] + a * q[3] + b * q[6]),
                    h * (q[1] + a * q[4] + b * q[7]),
                    h * (q[2] + a * q[5] + b * q[8]), q[0], q[1], q[2],
                    (a + 1) / 2, (b + 1) / 2);
      }
      quad(v[0], v[1], v[2], v[3]);
    }
  } else if (p.shape == "sphere" || p.shape == "capsule") {
    // Rings from the south pole to the north; a capsule's halves moved
    // apart by its height, its middle a band between them.
    const int rings = std::max(2, p.rings) & ~1;
    const double half = p.shape == "capsule" ? p.height / 2 : 0;
    std::vector<std::vector<std::uint32_t>> rows;
    for (int r = 0; r <= rings; ++r) {
      const double phi = -kPi / 2 + kPi * r / rings;
      const double z0 = std::sin(phi), rr = std::cos(phi);
      // A capsule's equator twice: the band's two edges.
      const int copies = (p.shape == "capsule" && r == rings / 2) ? 2 : 1;
      for (int c = 0; c < copies; ++c) {
        const double dz = p.shape == "capsule"
                              ? (r < rings / 2 || (r == rings / 2 && c == 0)
                                     ? -half : half)
                              : 0;
        std::vector<std::uint32_t> row;
        for (int s = 0; s <= seg; ++s) {
          const double th = 2 * kPi * s / seg;
          const double nx = rr * std::cos(th), ny = rr * std::sin(th);
          row.push_back(vert(p.radius * nx, p.radius * ny,
                             p.radius * z0 + dz, nx, ny, z0,
                             double(s) / seg, double(r) / rings));
        }
        rows.push_back(std::move(row));
      }
    }
    for (std::size_t r = 0; r + 1 < rows.size(); ++r) {
      for (int s = 0; s < seg; ++s) {
        quad(rows[r][s], rows[r][s + 1], rows[r + 1][s + 1],
             rows[r + 1][s]);
      }
    }
  } else {
    // A cylinder or a cone along Z: its side, then its caps.
    const double h = p.height / 2;
    const double top = p.shape == "cone" ? 0 : p.radius;
    const double slope = (p.radius - top) / std::max(1e-9, p.height);
    std::vector<std::uint32_t> lo, hi;
    for (int s = 0; s <= seg; ++s) {
      const double th = 2 * kPi * s / seg;
      const double c = std::cos(th), sn = std::sin(th);
      const double l = std::sqrt(1 + slope * slope);
      lo.push_back(vert(p.radius * c, p.radius * sn, -h, c / l, sn / l,
                        slope / l, double(s) / seg, 0));
      hi.push_back(vert(top * c, top * sn, h, c / l, sn / l, slope / l,
                        double(s) / seg, 1));
    }
    for (int s = 0; s < seg; ++s) { quad(lo[s], lo[s + 1], hi[s + 1],
                                         hi[s]); }
    auto cap = [&](double z, double r, double nz) {
      if (r <= 0) { return; }
      const auto mid = vert(0, 0, z, 0, 0, nz, 0.5, 0.5);
      std::vector<std::uint32_t> ring;
      for (int s = 0; s <= seg; ++s) {
        const double th = 2 * kPi * s / seg;
        ring.push_back(vert(r * std::cos(th), r * std::sin(th), z, 0, 0, nz,
                            0.5 + 0.5 * std::cos(th),
                            0.5 + 0.5 * std::sin(th)));
      }
      for (int s = 0; s < seg; ++s) {
        if (nz > 0) { m.indices.insert(m.indices.end(),
                                       {mid, ring[s], ring[s + 1]}); }
        else { m.indices.insert(m.indices.end(),
                                {mid, ring[s + 1], ring[s]}); }
      }
    };
    cap(-h, p.radius, -1);
    cap(h, top, 1);
  }
  MeshPart part;
  part.count = static_cast<std::uint32_t>(m.indices.size());
  m.parts.push_back(part);
  return m;
}

std::size_t
MeshShaderTexture::pixel_bytes(const std::string& format)
{
  return format == "rgba8" ? 4 : format == "rgba16f" ? 8
       : format == "rgba32f" ? 16 : 0;
}

bool
MeshShaderTexture::whole() const
{
  if (format == "png") { return faces == 1; }
  const std::size_t px = pixel_bytes(format);
  return px && width && height && (faces == 1 || faces == 6) &&
         bytes.size() == px * width * height * faces;
}

namespace {

std::uint32_t
texture_format_code(const std::string& f)
{
  return f == "rgba8" ? 1 : f == "rgba16f" ? 2 : f == "rgba32f" ? 3 : 0;
}

std::string
texture_format_name(std::uint32_t c)
{
  return c == 1 ? "rgba8" : c == 2 ? "rgba16f" : c == 3 ? "rgba32f" : "png";
}

std::uint32_t
mode_code(const std::string& m)
{
  return m == "points" ? 0 : m == "lines" ? 1 : m == "line_loop" ? 2
       : m == "line_strip" ? 3 : 4;
}

std::string
mode_name(std::uint32_t c)
{
  switch (c) {
    case 0: return "points";
    case 1: return "lines";
    case 2: return "line_loop";
    case 3: return "line_strip";
    default: return "triangles";
  }
}

void
put_name(std::ofstream& f, const std::string& s)
{
  char n[32] = {};
  std::memcpy(n, s.data(), std::min<std::size_t>(31, s.size()));
  put_vec(f, n, sizeof n);
}

// A shaded mesh's streams block (mesh3d.h's version 3), from `at` -- the
// file's end so far -- and its trailer.
Status
write_streams(std::ofstream& f, const MeshData& m, std::size_t at)
{
  const char zero[16] = {};
  auto align = [&](std::size_t& p) {
    const std::size_t q = (p + 15) & ~std::size_t(15);
    put_vec(f, zero, q - p);
    p = q;
  };
  align(at);
  const std::size_t block = at;
  const std::size_t ns = m.streams.size(), nt = m.shader_textures.size();
  const std::size_t np = m.parts.size();
  const std::size_t table = 4 * 10 + 8 * np + 48 * ns + 72 * nt;
  std::size_t data = (block + table + 15) & ~std::size_t(15);
  // Each one's place, in order: streams, indices, textures.
  std::vector<std::size_t> s_at, t_at;
  for (const auto& st : m.streams) {
    s_at.push_back(data);
    data = (data + st.data.size() * 4 + 15) & ~std::size_t(15);
  }
  const std::size_t idx_at = data;
  data = (data + m.stream_indices.size() * 4 + 15) & ~std::size_t(15);
  for (const auto& [id, t] : m.shader_textures) {
    t_at.push_back(data);
    data = (data + t.bytes.size() + 15) & ~std::size_t(15);
  }
  const std::uint32_t head[10] = {
      0x52545356u /* "VSTR" */, static_cast<std::uint32_t>(ns),
      mode_code(m.draw_mode), m.instances,
      static_cast<std::uint32_t>(m.stream_indices.size()),
      static_cast<std::uint32_t>(idx_at), static_cast<std::uint32_t>(nt),
      0, static_cast<std::uint32_t>(np), 0};
  put_vec(f, head, sizeof head);
  for (const auto& p : m.parts) {
    const std::uint32_t d[2] = {p.draw_first, p.draw_count};
    put_vec(f, d, sizeof d);
  }
  for (std::size_t i = 0; i < ns; ++i) {
    const auto& st = m.streams[i];
    put_name(f, st.name);
    const std::uint32_t u[4] = {
        static_cast<std::uint32_t>(st.size), st.instanced ? 1u : 0u,
        static_cast<std::uint32_t>(st.data.size()),
        static_cast<std::uint32_t>(s_at[i])};
    put_vec(f, u, sizeof u);
  }
  std::size_t ti = 0;
  for (const auto& [id, t] : m.shader_textures) {
    put_name(f, id);
    const std::uint32_t u[10] = {
        t.sampling[0], t.sampling[1], t.sampling[2], t.sampling[3],
        static_cast<std::uint32_t>(t_at[ti++]),
        static_cast<std::uint32_t>(t.bytes.size()),
        texture_format_code(t.format) | (t.srgb ? 0x100u : 0u), t.width,
        t.height, t.faces};
    put_vec(f, u, sizeof u);
  }
  std::size_t p = block + table;
  auto pad_to = [&](std::size_t q) {
    while (p < q) {
      const std::size_t n = std::min<std::size_t>(16, q - p);
      put_vec(f, zero, n);
      p += n;
    }
  };
  for (std::size_t i = 0; i < ns; ++i) {
    pad_to(s_at[i]);
    put_vec(f, m.streams[i].data.data(), m.streams[i].data.size() * 4);
    p += m.streams[i].data.size() * 4;
  }
  pad_to(idx_at);
  put_vec(f, m.stream_indices.data(), m.stream_indices.size() * 4);
  p += m.stream_indices.size() * 4;
  ti = 0;
  for (const auto& [id, t] : m.shader_textures) {
    pad_to(t_at[ti++]);
    put_vec(f, t.bytes.data(), t.bytes.size());
    p += t.bytes.size();
  }
  const std::uint32_t tail[2] = {static_cast<std::uint32_t>(block),
                                 0x34545356u /* "VST4" */};
  put_vec(f, tail, sizeof tail);
  if (!f) { return make_error(Code::Io, "cannot write a mesh's streams"); }
  return {};
}

std::string
name_at(const std::vector<std::uint8_t>& b, std::size_t at)
{
  std::string s(reinterpret_cast<const char*>(b.data() + at), 32);
  s.resize(std::strlen(s.c_str()));
  return s;
}

// The streams block read back (version 3).
bool
read_streams(const std::vector<std::uint8_t>& b, MeshData& m)
{
  const std::uint32_t mark = b.size() < 8 ? 0 : u32_at(b, b.size() - 4);
  if (mark != 0x33545356u && mark != 0x34545356u) { return false; }
  const std::size_t per = mark == 0x34545356u ? 72 : 56;
  const std::size_t at = u32_at(b, b.size() - 8);
  if (at + 40 > b.size() || u32_at(b, at) != 0x52545356u) { return false; }
  const auto ns = u32_at(b, at + 4), nt = u32_at(b, at + 24),
             np = u32_at(b, at + 32), ni = u32_at(b, at + 16),
             idx_at = u32_at(b, at + 20);
  m.draw_mode = mode_name(u32_at(b, at + 8));
  m.instances = u32_at(b, at + 12);
  std::size_t q = at + 40;
  if (q + std::size_t(8) * np + std::size_t(48) * ns + per * nt >
      b.size()) {
    return false;
  }
  for (std::uint32_t i = 0; i < np; ++i, q += 8) {
    if (i < m.parts.size()) {
      m.parts[i].draw_first = u32_at(b, q);
      m.parts[i].draw_count = u32_at(b, q + 4);
    }
  }
  for (std::uint32_t i = 0; i < ns; ++i, q += 48) {
    MeshStream st;
    st.name = name_at(b, q);
    st.size = static_cast<int>(u32_at(b, q + 32));
    st.instanced = u32_at(b, q + 36) != 0;
    const std::size_t n = u32_at(b, q + 40), off = u32_at(b, q + 44);
    if (off + n * 4 > b.size()) { return false; }
    st.data.resize(n);
    std::memcpy(st.data.data(), b.data() + off, n * 4);
    m.streams.push_back(std::move(st));
  }
  for (std::uint32_t i = 0; i < nt; ++i, q += per) {
    MeshShaderTexture t;
    const std::string id = name_at(b, q);
    for (int k = 0; k < 4; ++k) { t.sampling[k] = u32_at(b, q + 32 + 4 * k); }
    const std::size_t off = u32_at(b, q + 48), len = u32_at(b, q + 52);
    if (off + len > b.size()) { return false; }
    t.bytes.assign(b.begin() + off, b.begin() + off + len);
    if (per == 72) {
      t.format = texture_format_name(u32_at(b, q + 56) & 0xff);
      t.srgb = (u32_at(b, q + 56) & 0x100) != 0;
      t.width = u32_at(b, q + 60);
      t.height = u32_at(b, q + 64);
      t.faces = u32_at(b, q + 68);
    }
    if (!t.whole()) { return false; }
    m.shader_textures[id] = std::move(t);
  }
  if (std::size_t(idx_at) + std::size_t(ni) * 4 > b.size()) { return false; }
  m.stream_indices.resize(ni);
  std::memcpy(m.stream_indices.data(), b.data() + idx_at,
              std::size_t(ni) * 4);
  return true;
}

}  // namespace

Status
write_vmesh(const MeshData& m, const fs::path& path)
{
  const fs::path tmp = path.string() + ".partial";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) { return make_error(Code::Io, "cannot write " + tmp.string()); }
    const bool col = m.has_colors();
    const bool shaded = m.shaded();
    const std::uint32_t head[5] = {
        0x48534D56u /* "VMSH" */, shaded ? 3u : col ? 2u : 1u,
        static_cast<std::uint32_t>(m.parts.size()),
        static_cast<std::uint32_t>(m.vertices()),
        static_cast<std::uint32_t>(m.indices.size())};
    put_vec(f, head, sizeof head);
    const Bounds b = m.bounds();
    const float bb[6] = {float(b.lo.x), float(b.lo.y), float(b.lo.z),
                         float(b.hi.x), float(b.hi.y), float(b.hi.z)};
    put_vec(f, bb, sizeof bb);
    // 20 + 24 = 44 bytes so far; the colours' offset; the parts at 48.
    const std::size_t parts_at = 48;
    std::size_t verts_at = parts_at + 64 * m.parts.size();
    verts_at = (verts_at + 15) & ~std::size_t(15);
    const std::size_t idx_at = verts_at + m.vertices() * 32;
    std::size_t tex_at = idx_at + m.indices.size() * 4;
    std::size_t texs = 0;
    for (const auto& p : m.parts) { texs += p.texture.size(); }
    const std::size_t texs_end = tex_at + texs;
    const std::size_t col_at = (texs_end + 15) & ~std::size_t(15);
    const std::uint32_t colors_at =
        col ? static_cast<std::uint32_t>(col_at) : 0u;
    put_vec(f, &colors_at, 4);
    for (const auto& p : m.parts) {
      const std::uint32_t type = p.texture.empty() ? 0
                                 : p.texture_mime == "image/png" ? 1 : 2;
      const std::uint32_t u[6] = {
          p.first, p.count, static_cast<std::uint32_t>(p.texture.empty()
                                                           ? 0 : tex_at),
          static_cast<std::uint32_t>(p.texture.size()), type,
          (p.double_sided ? 1u : 0u) | (p.back_side ? 2u : 0u) |
              (std::uint32_t(p.blend & 3) << 2)};
      put_vec(f, u, sizeof u);
      const float fl[10] = {p.base_color[0], p.base_color[1],
                            p.base_color[2], p.base_color[3], p.metallic,
                            p.roughness, p.emissive[0], p.emissive[1],
                            p.emissive[2], 0};
      put_vec(f, fl, sizeof fl);
      tex_at += p.texture.size();
    }
    const std::size_t at = parts_at + 64 * m.parts.size();
    const char zero[16] = {};
    put_vec(f, zero, verts_at - at);
    for (std::size_t v = 0; v < m.vertices(); ++v) {
      float row[8] = {m.positions[v * 3], m.positions[v * 3 + 1],
                      m.positions[v * 3 + 2], 0, 0, 1, 0, 0};
      if (m.normals.size() == m.positions.size()) {
        row[3] = m.normals[v * 3];
        row[4] = m.normals[v * 3 + 1];
        row[5] = m.normals[v * 3 + 2];
      }
      if (m.uvs.size() / 2 == m.vertices()) {
        row[6] = m.uvs[v * 2];
        row[7] = m.uvs[v * 2 + 1];
      }
      put_vec(f, row, sizeof row);
    }
    put_vec(f, m.indices.data(), m.indices.size() * 4);
    for (const auto& p : m.parts) { put_vec(f, p.texture.data(),
                                            p.texture.size()); }
    if (col) {
      put_vec(f, zero, col_at - texs_end);
      std::vector<std::uint16_t> c(m.colors.size());
      for (std::size_t i = 0; i < c.size(); ++i) {
        c[i] = static_cast<std::uint16_t>(std::lround(
            std::clamp(m.colors[i], 0.f, 1.f) * 65535.f));
      }
      put_vec(f, c.data(), c.size() * 2);
    }
    if (shaded) {
      std::size_t end = col ? col_at + m.colors.size() * 2 : texs_end;
      VALTZ_TRY(write_streams(f, m, end));
    }
    if (!f) { return make_error(Code::Io, "cannot write " + tmp.string()); }
  }
  std::error_code ec;
  fs::rename(tmp, path, ec);
  if (ec) { return make_error(Code::Io, "cannot write " + path.string()); }
  return {};
}

Result<MeshData>
read_vmesh(const fs::path& path)
{
  VALTZ_ASSIGN(auto b, slurp(path));
  auto bad = [&] {
    return make_error(Code::Corrupt, "not a decoded mesh: " + path.string());
  };
  const auto version = b.size() >= 8 ? u32_at(b, 4) : 0;
  if (b.size() < 48 || u32_at(b, 0) != 0x48534D56u ||
      (version < 1 || version > 3)) {
    return bad();
  }
  const auto np = u32_at(b, 8), nv = u32_at(b, 12), ni = u32_at(b, 16);
  std::size_t verts_at = (48 + std::size_t(64) * np + 15) & ~std::size_t(15);
  if (verts_at + std::size_t(nv) * 32 + std::size_t(ni) * 4 > b.size()) {
    return bad();
  }
  MeshData m;
  for (std::uint32_t i = 0; i < np; ++i) {
    const std::size_t at = 48 + std::size_t(64) * i;
    MeshPart p;
    p.first = u32_at(b, at);
    p.count = u32_at(b, at + 4);
    const auto toff = u32_at(b, at + 8), tlen = u32_at(b, at + 12),
               ttype = u32_at(b, at + 16);
    p.double_sided = u32_at(b, at + 20) & 1;
    p.back_side = (u32_at(b, at + 20) & 2) != 0;
    p.blend = static_cast<std::uint8_t>((u32_at(b, at + 20) >> 2) & 3);
    float fl[10];
    std::memcpy(fl, b.data() + at + 24, sizeof fl);
    p.base_color = {fl[0], fl[1], fl[2], fl[3]};
    p.metallic = fl[4];
    p.roughness = fl[5];
    p.emissive = {fl[6], fl[7], fl[8]};
    if (ttype != 0 && std::size_t(toff) + tlen <= b.size()) {
      p.texture.assign(b.begin() + toff, b.begin() + toff + tlen);
      p.texture_mime = ttype == 1 ? "image/png" : "image/jpeg";
    }
    m.parts.push_back(std::move(p));
  }
  for (std::uint32_t v = 0; v < nv; ++v) {
    float row[8];
    std::memcpy(row, b.data() + verts_at + std::size_t(v) * 32, 32);
    m.positions.insert(m.positions.end(), {row[0], row[1], row[2]});
    m.normals.insert(m.normals.end(), {row[3], row[4], row[5]});
    m.uvs.insert(m.uvs.end(), {row[6], row[7]});
  }
  m.indices.resize(ni);
  std::memcpy(m.indices.data(), b.data() + verts_at + std::size_t(nv) * 32,
              std::size_t(ni) * 4);
  if (version == 3 && !read_streams(b, m)) { return bad(); }
  if (version >= 2 && u32_at(b, 44) != 0) {
    const std::size_t at = u32_at(b, 44);
    if (at + std::size_t(nv) * 8 > b.size()) { return bad(); }
    m.colors.resize(std::size_t(nv) * 4);
    for (std::size_t i = 0; i < m.colors.size(); ++i) {
      std::uint16_t u;
      std::memcpy(&u, b.data() + at + i * 2, 2);
      m.colors[i] = u / 65535.f;
    }
  }
  return m;
}

namespace {

// glTF's binary writer: a JSON document and one buffer, views appended.
struct GlbWriter {
  Json json = Json::object();
  std::vector<std::uint8_t> bin;

  int
  view(const void* data, std::size_t n, int target = 0)
  {
    while (bin.size() % 4) { bin.push_back(0); }
    const std::size_t at = bin.size();
    const auto* p = static_cast<const std::uint8_t*>(data);
    bin.insert(bin.end(), p, p + n);
    Json v = {{"buffer", 0}, {"byteOffset", at}, {"byteLength", n}};
    if (target) { v["target"] = target; }
    json["bufferViews"].push_back(v);
    return static_cast<int>(json["bufferViews"].size()) - 1;
  }

  int
  accessor(const void* data, std::size_t count, int ctype, const char* type,
           std::size_t comp_bytes, int comps, int target,
           const float* lo = nullptr, const float* hi = nullptr)
  {
    const int v = view(data, count * comp_bytes * comps, target);
    Json a = {{"bufferView", v}, {"componentType", ctype},
              {"count", count}, {"type", type}};
    if (lo && hi) {
      a["min"] = Json::array();
      a["max"] = Json::array();
      for (int i = 0; i < comps; ++i) {
        a["min"].push_back(lo[i]);
        a["max"].push_back(hi[i]);
      }
    }
    json["accessors"].push_back(a);
    return static_cast<int>(json["accessors"].size()) - 1;
  }
};

std::array<double, 4>
quat_of(const Mat4& m)
{
  // The rotation of a matrix of no shear (its columns normalized).
  auto len = [&](int c) {
    return std::sqrt(m[c * 4] * m[c * 4] + m[c * 4 + 1] * m[c * 4 + 1] +
                     m[c * 4 + 2] * m[c * 4 + 2]);
  };
  const double sx = len(0), sy = len(1), sz = len(2);
  auto r = [&](int row, int col) {
    const double s = col == 0 ? sx : col == 1 ? sy : sz;
    return s == 0 ? 0 : m[col * 4 + row] / s;
  };
  const double tr = r(0, 0) + r(1, 1) + r(2, 2);
  double x, y, z, w;
  if (tr > 0) {
    const double s = std::sqrt(tr + 1) * 2;
    w = s / 4;
    x = (r(2, 1) - r(1, 2)) / s;
    y = (r(0, 2) - r(2, 0)) / s;
    z = (r(1, 0) - r(0, 1)) / s;
  } else if (r(0, 0) > r(1, 1) && r(0, 0) > r(2, 2)) {
    const double s = std::sqrt(1 + r(0, 0) - r(1, 1) - r(2, 2)) * 2;
    w = (r(2, 1) - r(1, 2)) / s;
    x = s / 4;
    y = (r(0, 1) + r(1, 0)) / s;
    z = (r(0, 2) + r(2, 0)) / s;
  } else if (r(1, 1) > r(2, 2)) {
    const double s = std::sqrt(1 + r(1, 1) - r(0, 0) - r(2, 2)) * 2;
    w = (r(0, 2) - r(2, 0)) / s;
    x = (r(0, 1) + r(1, 0)) / s;
    y = s / 4;
    z = (r(1, 2) + r(2, 1)) / s;
  } else {
    const double s = std::sqrt(1 + r(2, 2) - r(0, 0) - r(1, 1)) * 2;
    w = (r(1, 0) - r(0, 1)) / s;
    x = (r(0, 2) + r(2, 0)) / s;
    y = (r(1, 2) + r(2, 1)) / s;
    z = s / 4;
  }
  return {x, y, z, w};
}

}  // namespace

Status
turn_glb_about_up(const fs::path& path, double degrees)
{
  VALTZ_ASSIGN(auto bytes, slurp(path));
  if (bytes.size() < 12 || u32_at(bytes, 0) != 0x46546C67u ||
      u32_at(bytes, 4) != 2) {
    return unreadable("not a glTF 2 binary file");
  }
  // Its chunks as they are, the JSON one read.
  struct Chunk { std::uint32_t type; std::vector<std::uint8_t> data; };
  std::vector<Chunk> chunks;
  Json json;
  std::size_t at = 12;
  const std::size_t end = std::min<std::size_t>(u32_at(bytes, 8),
                                                bytes.size());
  while (at + 8 <= end) {
    const std::uint32_t len = u32_at(bytes, at);
    const std::uint32_t type = u32_at(bytes, at + 4);
    if (at + 8 + len > end) { return unreadable("a chunk cut short"); }
    const auto* p = bytes.data() + at + 8;
    if (type == 0x4E4F534Au && json.is_null()) {
      json = Json::parse(std::string(p, p + len), nullptr, false);
      chunks.push_back({type, {}});
    } else {
      chunks.push_back({type, std::vector<std::uint8_t>(p, p + len)});
    }
    at += 8 + ((len + 3) & ~3u);
  }
  if (!json.is_object()) { return unreadable("its JSON does not parse"); }
  // The scene's roots: those it names, else every node no other names.
  if (!json["nodes"].is_array()) { json["nodes"] = Json::array(); }
  Json& nodes = json["nodes"];
  if (!json["scenes"].is_array() || json["scenes"].empty()) {
    std::set<int> kids;
    for (const auto& n : nodes) {
      for (const auto& c : jget(n, "children", Json::array())) {
        if (c.is_number_integer()) { kids.insert(c.get<int>()); }
      }
    }
    Json roots = Json::array();
    for (int i = 0; i < static_cast<int>(nodes.size()); ++i) {
      if (!kids.count(i)) { roots.push_back(i); }
    }
    json["scenes"] = Json::array({{{"nodes", roots}}});
    json["scene"] = 0;
  }
  int si = jget(json, "scene", 0);
  if (si < 0 || si >= static_cast<int>(json["scenes"].size())) { si = 0; }
  Json& scene = json["scenes"][si];
  const Json roots = jget(scene, "nodes", Json::array());
  const double half = degrees * M_PI / 360.0;
  Json turn = {{"name", "Valtz turn"},
               {"rotation", {0.0, std::sin(half), 0.0, std::cos(half)}}};
  if (!roots.empty()) { turn["children"] = roots; }
  nodes.push_back(std::move(turn));
  scene["nodes"] = Json::array({static_cast<int>(nodes.size()) - 1});
  std::string text = json.dump();
  while (text.size() % 4) { text.push_back(' '); }
  std::uint64_t total = 12;
  for (const auto& c : chunks) {
    const std::size_t len = c.type == 0x4E4F534Au ? text.size()
                                                  : c.data.size();
    total += 8 + ((len + 3) & ~std::size_t{3});
  }
  if (total > 0xFFFFFFFFull) { return unreadable("past 4 GB"); }
  const fs::path tmp = path.string() + ".partial";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) { return make_error(Code::Io, "cannot write " + tmp.string()); }
    const std::uint32_t head[3] = {0x46546C67u, 2,
                                   static_cast<std::uint32_t>(total)};
    put_vec(f, head, sizeof head);
    for (const auto& c : chunks) {
      const bool js = c.type == 0x4E4F534Au;
      const std::size_t len = js ? text.size() : c.data.size();
      const std::size_t padded = (len + 3) & ~std::size_t{3};
      const std::uint32_t ch[2] = {static_cast<std::uint32_t>(padded),
                                   c.type};
      put_vec(f, ch, sizeof ch);
      if (js) {
        put_vec(f, text.data(), text.size());
      } else {
        put_vec(f, c.data.data(), c.data.size());
        const char zero[4] = {0, 0, 0, 0};
        put_vec(f, zero, padded - len);
      }
    }
    if (!f) { return make_error(Code::Io, "cannot write " + tmp.string()); }
  }
  std::error_code ec;
  fs::rename(tmp, path, ec);
  if (ec) { return make_error(Code::Io, "cannot write " + path.string()); }
  return {};
}

Result<GlbExport>
write_scene_glb(const Scene& s, const std::map<std::string, MeshData>& meshes,
                double fps, const fs::path& path)
{
  GlbWriter g;
  g.json["asset"] = {{"version", "2.0"}, {"generator", "Valtz"}};
  g.json["accessors"] = Json::array();
  g.json["bufferViews"] = Json::array();
  g.json["nodes"] = Json::array();
  g.json["meshes"] = Json::array();
  g.json["materials"] = Json::array();
  GlbExport ex;
  std::map<std::string, int> node_of;
  Json lights = Json::array();
  int images = 0;
  // A node's local matrix in glTF's frame: a root's turned from Valtz's.
  auto local = [&](const SceneObject& o, double frame) {
    Mat4 m = matrix(o.at(frame));
    if (o.parent.empty()) { m = mat4_mul(valtz_to_gltf(), m); }
    return m;
  };
  auto put_trs = [&](Json& node, const Mat4& m) {
    const Transform t = transform_of(m);
    const auto q = quat_of(m);
    node["translation"] = {t.t.x, t.t.y, t.t.z};
    node["rotation"] = {q[0], q[1], q[2], q[3]};
    node["scale"] = {std::abs(t.s.x), std::abs(t.s.y), std::abs(t.s.z)};
  };
  auto add_mesh = [&](const MeshData& md, const Material* mat) {
    Json prims = Json::array();
    std::vector<float> pos(md.positions), nor(md.normals), uv(md.uvs);
    if (nor.size() != pos.size()) {
      MeshData c = md;
      c.compute_normals();
      nor = c.normals;
    }
    const Bounds b = md.bounds();
    const float lo[3] = {float(b.lo.x), float(b.lo.y), float(b.lo.z)};
    const float hi[3] = {float(b.hi.x), float(b.hi.y), float(b.hi.z)};
    const int pa = g.accessor(pos.data(), md.vertices(), 5126, "VEC3", 4, 3,
                              34962, lo, hi);
    const int na = g.accessor(nor.data(), md.vertices(), 5126, "VEC3", 4, 3,
                              34962);
    int ua = -1;
    if (uv.size() / 2 == md.vertices()) {
      // glTF's v runs down the picture, as the file's it came from.
      ua = g.accessor(uv.data(), md.vertices(), 5126, "VEC2", 4, 2, 34962);
    }
    const int ca = md.has_colors()
                       ? g.accessor(md.colors.data(), md.vertices(), 5126,
                                    "VEC4", 4, 4, 34962)
                       : -1;
    for (const auto& part : md.parts) {
      Json m = {{"pbrMetallicRoughness",
                 {{"baseColorFactor", {part.base_color[0], part.base_color[1],
                                       part.base_color[2],
                                       part.base_color[3]}},
                  {"metallicFactor", part.metallic},
                  {"roughnessFactor", part.roughness}}}};
      if (mat) {
        m["name"] = mat->name;
        m["pbrMetallicRoughness"]["baseColorFactor"] = {
            mat->base_color[0], mat->base_color[1], mat->base_color[2],
            mat->base_color[3]};
        m["pbrMetallicRoughness"]["metallicFactor"] = mat->metallic;
        m["pbrMetallicRoughness"]["roughnessFactor"] = mat->roughness;
        if (mat->double_sided) { m["doubleSided"] = true; }
        if (!mat->program.is_null()) {
          m["extras"] = {{"valtz_program", mat->program}};
        }
      } else if (part.double_sided) {
        m["doubleSided"] = true;
      }
      if (part.back_side && !mat) {
        m["extras"]["valtz_side"] = "back";
      }
      if (part.blend != 0 && !mat) {
        m["alphaMode"] = "BLEND";
        if (part.blend == 2) { m["extras"]["valtz_blend"] = "add"; }
      }
      if (part.emissive != std::array<float, 3>{0, 0, 0}) {
        m["emissiveFactor"] = {part.emissive[0], part.emissive[1],
                               part.emissive[2]};
      }
      if (!part.texture.empty() && !mat) {
        const int v = g.view(part.texture.data(), part.texture.size());
        g.json["images"].push_back({{"bufferView", v},
                                    {"mimeType", part.texture_mime}});
        g.json["textures"].push_back({{"source", images++}});
        m["pbrMetallicRoughness"]["baseColorTexture"] = {
            {"index", static_cast<int>(g.json["textures"].size()) - 1}};
      }
      g.json["materials"].push_back(m);
      // A shaded mesh's points or lines: no triangles of the part.
      if (part.count == 0) { continue; }
      const int ia = g.accessor(md.indices.data() + part.first, part.count,
                                5125, "SCALAR", 4, 1, 34963);
      Json pr = {{"attributes", {{"POSITION", pa}, {"NORMAL", na}}},
                 {"indices", ia},
                 {"material",
                  static_cast<int>(g.json["materials"].size()) - 1}};
      if (ua >= 0) { pr["attributes"]["TEXCOORD_0"] = ua; }
      if (ca >= 0) { pr["attributes"]["COLOR_0"] = ca; }
      prims.push_back(pr);
    }
    // Points or lines alone: a primitive of its points, so the mesh is
    // one.
    if (prims.empty()) {
      prims.push_back({{"attributes", {{"POSITION", pa}}}, {"mode", 0}});
    }
    Json mesh = {{"primitives", prims}};
    // A SHADED mesh's raw streams (mesh3d.h): accessors of float32 values
    // listed in the mesh's extras -- glTF readers draw its triangles,
    // Valtz its program.
    if (md.shaded()) {
      Json vs = {{"mode", md.draw_mode}, {"instances", md.instances},
                 {"attributes", Json::array()}, {"parts", Json::array()},
                 {"textures", Json::array()}};
      for (const auto& st : md.streams) {
        if (st.data.empty()) { continue; }
        const int a = g.accessor(st.data.data(), st.data.size(), 5126,
                                 "SCALAR", 4, 1, 0);
        vs["attributes"].push_back({{"name", st.name}, {"size", st.size},
                                    {"instanced", st.instanced},
                                    {"accessor", a}});
      }
      vs["indices"] = md.stream_indices.empty()
          ? -1
          : g.accessor(md.stream_indices.data(), md.stream_indices.size(),
                       5125, "SCALAR", 4, 1, 0);
      for (const auto& part : md.parts) {
        vs["parts"].push_back({part.draw_first, part.draw_count});
      }
      for (const auto& [id, t] : md.shader_textures) {
        if (t.bytes.empty()) { continue; }
        const int v = g.view(t.bytes.data(), t.bytes.size());
        Json tj = {{"id", id},
                   {"sampling", {t.sampling[0], t.sampling[1],
                                 t.sampling[2], t.sampling[3]}}};
        if (t.srgb) { tj["srgb"] = true; }
        if (t.format == "png") {
          g.json["images"].push_back({{"bufferView", v},
                                      {"mimeType", "image/png"}});
          ++images;
          tj["image"] = static_cast<int>(g.json["images"].size()) - 1;
        } else {
          // Raw pixels: no image a glTF reader would show, a view alone.
          tj["view"] = v;
          tj["format"] = t.format;
          tj["width"] = t.width;
          tj["height"] = t.height;
          tj["faces"] = t.faces;
        }
        vs["textures"].push_back(std::move(tj));
      }
      mesh["extras"] = {{"valtz_streams", std::move(vs)}};
    }
    g.json["meshes"].push_back(std::move(mesh));
    ++ex.meshes;
    return static_cast<int>(g.json["meshes"].size()) - 1;
  };
  for (const auto& o : s.objects) {
    Json node = {{"name", o.name}};
    put_trs(node, local(o, 0));
    switch (o.kind) {
      case SceneObjectKind::Mesh: {
        auto it = meshes.find(o.id);
        if (it == meshes.end()) {
          ++ex.left_out;
          break;
        }
        node["mesh"] = add_mesh(it->second, s.material(o.material));
        break;
      }
      case SceneObjectKind::Primitive:
        node["mesh"] = add_mesh(tessellate(o.primitive),
                                s.material(o.material));
        break;
      case SceneObjectKind::Camera: {
        Json c;
        if (o.camera.ortho) {
          const double h = o.camera.ortho_height / 2;
          c = {{"type", "orthographic"},
               {"orthographic", {{"xmag", h}, {"ymag", h},
                                 {"znear", o.camera.znear},
                                 {"zfar", o.camera.zfar}}}};
        } else {
          c = {{"type", "perspective"},
               {"perspective", {{"yfov", o.camera.yfov * kPi / 180},
                                {"znear", o.camera.znear},
                                {"zfar", o.camera.zfar}}}};
        }
        g.json["cameras"].push_back(c);
        node["camera"] = static_cast<int>(g.json["cameras"].size()) - 1;
        ++ex.cameras;
        break;
      }
      case SceneObjectKind::Light: {
        const auto& l = o.light;
        // Blender's glTF exporter's: watts to candela (point, spot) at
        // 683 lm/W over the sphere; a sun's W/m² as lux.
        const double cd = l.type == "sun" ? l.power
                                          : l.power * 683 / (4 * kPi) / 1000;
        // An area has no punctual kind: a point of its power, its shape
        // in the extras.
        Json lj = {{"type", l.type == "sun"    ? "directional"
                            : l.type == "area" ? "point"
                                               : l.type},
                   {"color", {l.color[0], l.color[1], l.color[2]}},
                   {"intensity", cd},
                   {"extras", {{"valtz_power", l.power}}}};
        if (l.type == "area") {
          lj["extras"]["valtz_area"] = {{"shape", l.shape}, {"size", l.size},
                                        {"size_y", l.size_y}};
        }
        if (l.type == "spot") {
          const double outer = l.spot_angle * kPi / 360;
          lj["spot"] = {{"outerConeAngle", outer},
                        {"innerConeAngle", outer * (1 - l.spot_blend)}};
        }
        lights.push_back(lj);
        node["extensions"] = {
            {"KHR_lights_punctual",
             {{"light", static_cast<int>(lights.size()) - 1}}}};
        ++ex.lights;
        break;
      }
      case SceneObjectKind::Gaussians:
        ++ex.left_out;
        break;
      case SceneObjectKind::Group:
        break;
    }
    g.json["nodes"].push_back(node);
    node_of[o.id] = static_cast<int>(g.json["nodes"].size()) - 1;
  }
  Json roots = Json::array();
  for (const auto& o : s.objects) {
    const int n = node_of[o.id];
    if (o.parent.empty() || !node_of.count(o.parent)) {
      roots.push_back(n);
    } else {
      g.json["nodes"][node_of[o.parent]]["children"].push_back(n);
    }
  }
  ex.nodes = s.objects.size();
  g.json["scenes"] = Json::array({{{"nodes", roots}}});
  g.json["scene"] = 0;
  if (!lights.empty()) {
    g.json["extensions"] = {{"KHR_lights_punctual", {{"lights", lights}}}};
    g.json["extensionsUsed"] = {"KHR_lights_punctual"};
  }
  // Animation: every keyed object sampled at every frame, linear.
  if (s.animated() && fps > 0) {
    std::int64_t first = s.last_key(), last = 0;
    for (const auto& o : s.objects) {
      if (o.transform.keys.size() > 1) {
        first = std::min(first, o.transform.keys.front().frame);
        last = std::max(last, o.transform.keys.back().frame);
      }
    }
    std::vector<float> times;
    for (auto f = first; f <= last; ++f) {
      times.push_back(static_cast<float>(f / fps));
    }
    ex.frames = times.size();
    const float tlo = times.front(), thi = times.back();
    const int ta = g.accessor(times.data(), times.size(), 5126, "SCALAR", 4,
                              1, 0, &tlo, &thi);
    Json channels = Json::array(), samplers = Json::array();
    for (const auto& o : s.objects) {
      if (o.transform.keys.size() < 2) { continue; }
      std::vector<float> tr, ro, sc;
      for (auto f = first; f <= last; ++f) {
        const Mat4 m = local(o, static_cast<double>(f));
        const Transform t = transform_of(m);
        const auto q = quat_of(m);
        tr.insert(tr.end(), {float(t.t.x), float(t.t.y), float(t.t.z)});
        ro.insert(ro.end(), {float(q[0]), float(q[1]), float(q[2]),
                             float(q[3])});
        sc.insert(sc.end(), {float(std::abs(t.s.x)), float(std::abs(t.s.y)),
                             float(std::abs(t.s.z))});
      }
      const int n = node_of[o.id];
      const int a0 = g.accessor(tr.data(), times.size(), 5126, "VEC3", 4, 3,
                                0);
      const int a1 = g.accessor(ro.data(), times.size(), 5126, "VEC4", 4, 4,
                                0);
      const int a2 = g.accessor(sc.data(), times.size(), 5126, "VEC3", 4, 3,
                                0);
      for (auto [acc, prop] : {std::pair{a0, "translation"},
                               std::pair{a1, "rotation"},
                               std::pair{a2, "scale"}}) {
        samplers.push_back({{"input", ta}, {"output", acc},
                            {"interpolation", "LINEAR"}});
        channels.push_back(
            {{"sampler", static_cast<int>(samplers.size()) - 1},
             {"target", {{"node", n}, {"path", prop}}}});
      }
    }
    g.json["animations"] = Json::array(
        {{{"name", "Valtz"}, {"channels", channels},
          {"samplers", samplers}}});
  }
  while (g.bin.size() % 4) { g.bin.push_back(0); }
  g.json["buffers"] = Json::array({{{"byteLength", g.bin.size()}}});
  for (const char* k : {"materials", "meshes", "accessors", "bufferViews"}) {
    if (g.json[k].empty()) { g.json.erase(k); }
  }
  std::string text = g.json.dump();
  while (text.size() % 4) { text.push_back(' '); }
  const fs::path tmp = path.string() + ".partial";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) { return make_error(Code::Io, "cannot write " + tmp.string()); }
    const std::uint32_t total = static_cast<std::uint32_t>(
        12 + 8 + text.size() + (g.bin.empty() ? 0 : 8 + g.bin.size()));
    const std::uint32_t head[3] = {0x46546C67u, 2, total};
    put_vec(f, head, sizeof head);
    const std::uint32_t jc[2] = {static_cast<std::uint32_t>(text.size()),
                                 0x4E4F534Au};
    put_vec(f, jc, sizeof jc);
    put_vec(f, text.data(), text.size());
    if (!g.bin.empty()) {
      const std::uint32_t bc[2] = {static_cast<std::uint32_t>(g.bin.size()),
                                   0x004E4942u};
      put_vec(f, bc, sizeof bc);
      put_vec(f, g.bin.data(), g.bin.size());
    }
    if (!f) { return make_error(Code::Io, "cannot write " + tmp.string()); }
  }
  std::error_code ec;
  fs::rename(tmp, path, ec);
  if (ec) { return make_error(Code::Io, "cannot write " + path.string()); }
  return ex;
}

}  // namespace valtz::media
