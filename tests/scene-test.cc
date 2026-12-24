// A 3-D scene (media/scene.h), its meshes (media/mesh3d.h) and Gaussians
// (media/splats.h): kept, placed, read and written (DESIGN §6c).

#include "testing.h"

#include "valtz/media/cutout.h"
#include "valtz/media/mesh3d.h"
#include "valtz/media/photo-cloud.h"
#include "valtz/media/program-scene.h"
#include "valtz/media/scene.h"
#include "valtz/media/splats.h"

#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>

using namespace valtz;
using namespace valtz::media;
namespace fs = std::filesystem;

namespace {

bool
near(double a, double b, double eps = 1e-6)
{
  return std::abs(a - b) <= eps;
}

bool
near(const Vec3& a, const Vec3& b, double eps = 1e-6)
{
  return near(a.x, b.x, eps) && near(a.y, b.y, eps) && near(a.z, b.z, eps);
}

fs::path
scratch(const char* name)
{
  const fs::path d = fs::temp_directory_path() / "valtz-scene-test";
  fs::create_directories(d);
  return d / name;
}

SceneObject
object(const char* id, SceneObjectKind k, const char* parent = "")
{
  SceneObject o;
  o.id = id;
  o.name = id;
  o.kind = k;
  o.parent = parent;
  return o;
}

}  // namespace

// A transform: scaled, turned X then Y then Z, then moved; taken apart
// again from its matrix.
TEST(scene, a_transform_is_blenders_and_comes_apart_again)
{
  Transform t;
  t.r = {0, 0, 90};
  // +90 about Z takes +X to +Y.
  CHECK(near(mat4_point(matrix(t), {1, 0, 0}), {0, 1, 0}));
  t.r = {90, 0, 0};
  // +90 about X takes +Y to +Z.
  CHECK(near(mat4_point(matrix(t), {0, 1, 0}), {0, 0, 1}));
  // X first, then Z: +Y -> +Z (X) -> +Z (Z leaves it).
  t.r = {90, 0, 90};
  CHECK(near(mat4_point(matrix(t), {0, 1, 0}), {0, 0, 1}));
  // ... and +X -> +X (X) -> +Y (Z).
  CHECK(near(mat4_point(matrix(t), {1, 0, 0}), {0, 1, 0}));
  Transform u{{1, -2, 3}, {10, 20, 30}, {2, 3, 4}};
  const Transform back = transform_of(matrix(u));
  CHECK(near(back.t, u.t));
  CHECK(near(back.r, u.r, 1e-6));
  CHECK(near(back.s, u.s));
}

// Keys over the frames, held / linear / spline as a layer's look; the
// world through the parents.
TEST(scene, an_objects_keys_and_its_parents_place_it)
{
  Scene s;
  auto parent = object("p", SceneObjectKind::Group);
  parent.transform.keys = {{0, Transform{{10, 0, 0}, {}, {1, 1, 1}}}};
  auto child = object("c", SceneObjectKind::Primitive, "p");
  child.transform.keys = {{0, Transform{{0, 0, 0}, {}, {1, 1, 1}}},
                          {10, Transform{{0, 0, 10}, {}, {1, 1, 1}}}};
  s.objects = {parent, child};
  CHECK(near(mat4_point(s.world("c", 5), {}), {10, 0, 5}));
  CHECK(near(mat4_point(s.world("c", 20), {}), {10, 0, 10}));
  CHECK(s.animated());
  CHECK(s.last_key() == 10);
  s.find("c")->transform.keys[0].interp = Interp::Hold;
  CHECK(near(mat4_point(s.world("c", 9), {}), {10, 0, 0}));
}

// Read back as written; what is not known kept; a broken tree put right.
TEST(scene, a_scene_is_kept_and_its_tree_put_right)
{
  Scene s;
  auto cam = object("cam1", SceneObjectKind::Camera);
  cam.camera.yfov = 50;
  cam.rest["from_three"] = "PerspectiveCamera";
  auto cube = object("obj1", SceneObjectKind::Primitive);
  cube.primitive.shape = "cone";
  cube.material = "m1";
  cube.transform.keys = {{0, Transform{{1, 2, 3}, {0, 0, 45}, {1, 1, 2}}},
                         {24, Transform{}, Interp::Spline}};
  auto light = object("l1", SceneObjectKind::Light, "obj1");
  light.light.type = "spot";
  s.objects = {cam, cube, light};
  Material m;
  m.id = "m1";
  m.base_color = {1, 0, 0, 1};
  m.program = {{"language", "glsl"}, {"fragment", "void main(){}"}};
  s.materials = {m};
  s.active_camera = "cam1";
  s.rest["three"] = {{"fog", true}};
  const Scene r = scene_from_json(to_json(s));
  REQUIRE(r.objects.size() == 3);
  CHECK(r.find("cam1")->camera.yfov == 50);
  CHECK(r.find("cam1")->rest.value("from_three", "") == "PerspectiveCamera");
  CHECK(r.find("obj1")->primitive.shape == "cone");
  CHECK(r.find("obj1")->transform.keys.size() == 2);
  CHECK(r.find("obj1")->transform.keys[1].interp == Interp::Spline);
  CHECK(r.find("l1")->parent == "obj1");
  CHECK(r.find("l1")->light.type == "spot");
  REQUIRE(r.material("m1") != nullptr);
  CHECK(r.material("m1")->program.value("language", "") == "glsl");
  CHECK(r.active_camera == "cam1");
  CHECK(r.rest.contains("three"));
  // A child before its parent, a parent not there, a cycle, a twin id.
  Json j = to_json(s);
  j["objects"] = Json::array(
      {{{"id", "a"}, {"kind", "group"}, {"parent", "b"}},
       {{"id", "b"}, {"kind", "group"}},
       {{"id", "c"}, {"kind", "group"}, {"parent", "gone"}},
       {{"id", "x"}, {"kind", "group"}, {"parent", "y"}},
       {{"id", "y"}, {"kind", "group"}, {"parent", "x"}},
       {{"id", "b"}, {"kind", "mesh"}}});
  j["camera"] = "a";   // not a camera
  const Scene t = scene_from_json(j);
  REQUIRE(t.objects.size() == 5);
  CHECK(t.objects[0].id == "b");
  CHECK(t.objects[0].kind == SceneObjectKind::Group);
  CHECK(t.objects[1].id == "a");
  CHECK(t.find("c")->parent.empty());
  // Each object after its parent.
  for (std::size_t i = 0; i < t.objects.size(); ++i) {
    if (t.objects[i].parent.empty()) { continue; }
    bool before = false;
    for (std::size_t k = 0; k < i; ++k) {
      before = before || t.objects[k].id == t.objects[i].parent;
    }
    CHECK(before);
  }
  CHECK(t.active_camera.empty());
  CHECK(new_object_name(s, "cam1") == "cam1.001");
  CHECK(new_object_id(s, "obj") == "obj2");
}

// Each primitive closed and the size it says.
TEST(scene, primitives_are_made_whole)
{
  for (const auto& shape : primitive_shapes()) {
    Primitive p;
    p.shape = shape;
    const MeshData m = tessellate(p);
    CHECK(m.triangles() > 0);
    CHECK(m.normals.size() == m.positions.size());
    CHECK(m.uvs.size() / 2 == m.vertices());
    const Bounds b = m.bounds();
    const Bounds want = primitive_bounds(p);
    CHECK(near(b.lo, want.lo, 1e-5));
    CHECK(near(b.hi, want.hi, 1e-5));
    // Every normal points out from the middle (no face inside out).
    for (std::size_t v = 0; v < m.vertices(); ++v) {
      const double dot = m.positions[v * 3] * m.normals[v * 3] +
                         m.positions[v * 3 + 1] * m.normals[v * 3 + 1] +
                         m.positions[v * 3 + 2] * m.normals[v * 3 + 2];
      CHECK(dot >= -1e-5);
    }
    // Faces wound counter-clockwise seen from outside: each face's
    // normal by its winding agrees with its vertices'.
    for (std::size_t t = 0; t < m.triangles(); ++t) {
      const auto a = m.indices[t * 3], b2 = m.indices[t * 3 + 1],
                 c = m.indices[t * 3 + 2];
      auto P = [&](std::uint32_t i, int k) { return m.positions[i * 3 + k]; };
      const double ux = P(b2, 0) - P(a, 0), uy = P(b2, 1) - P(a, 1),
                   uz = P(b2, 2) - P(a, 2);
      const double vx = P(c, 0) - P(a, 0), vy = P(c, 1) - P(a, 1),
                   vz = P(c, 2) - P(a, 2);
      const double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz,
                   nz = ux * vy - uy * vx;
      const double area = std::sqrt(nx * nx + ny * ny + nz * nz);
      if (area < 1e-9) { continue; }   // a pole's sliver
      const double dot = nx * m.normals[a * 3] + ny * m.normals[a * 3 + 1] +
                         nz * m.normals[a * 3 + 2];
      CHECK(dot > 0);
    }
  }
}

// A scene written as a glTF binary and read back: its meshes baked where
// they were, its frame (Z up) the same.
TEST(scene, a_scene_goes_out_as_glb_and_comes_back)
{
  Scene s;
  auto cube = object("obj1", SceneObjectKind::Primitive);
  cube.primitive.shape = "cube";
  cube.transform.keys = {{0, Transform{{0, 0, 5}, {}, {1, 1, 1}}}};
  auto ball = object("obj2", SceneObjectKind::Primitive, "obj1");
  ball.primitive.shape = "sphere";
  ball.transform.keys = {{0, Transform{{3, 0, 0}, {}, {1, 1, 1}}},
                         {10, Transform{{3, 4, 0}, {}, {1, 1, 1}}}};
  auto cam = object("cam1", SceneObjectKind::Camera);
  auto sun = object("l1", SceneObjectKind::Light);
  sun.light.type = "sun";
  auto cloud = object("g1", SceneObjectKind::Gaussians);
  s.objects = {cube, ball, cam, sun, cloud};
  const fs::path out = scratch("scene.glb");
  auto r = write_scene_glb(s, {}, 24, out);
  REQUIRE_OK(r);
  CHECK(r->meshes == 2);
  CHECK(r->cameras == 1);
  CHECK(r->lights == 1);
  CHECK(r->left_out == 1);
  CHECK(r->frames == 11);
  GltfInfo info;
  auto m = read_gltf(out, &info);
  REQUIRE_OK(m);
  CHECK(info.cameras == 1);
  CHECK(info.lights == 1);
  CHECK(info.animations == 1);
  CHECK(info.parts == 2);
  // The cube (edge 2) about (0, 0, 5); the sphere (radius 1) about
  // (3, 0, 5), at frame 0: together x -1..4, y -1..1, z 4..6.
  CHECK(near(info.bounds.lo, {-1, -1, 4}, 1e-4));
  CHECK(near(info.bounds.hi, {4, 1, 6}, 1e-4));
}

// A glTF binary TURNED about its up axis in place (Pixal3D's mesh made
// to face Valtz's front): a cube off at +Y comes back at -Y, a quarter
// turn takes +Y to -X, and its animation and other nodes are kept.
TEST(scene, a_glb_is_turned_about_its_up_axis)
{
  Scene s;
  auto cube = object("obj1", SceneObjectKind::Primitive);
  cube.primitive.shape = "cube";
  cube.transform.keys = {{0, Transform{{0, 3, 1}, {}, {1, 1, 1}}},
                         {4, Transform{{0, 3, 2}, {}, {1, 1, 1}}}};
  auto cam = object("cam1", SceneObjectKind::Camera);
  s.objects = {cube, cam};
  const fs::path out = scratch("turned.glb");
  REQUIRE_OK(write_scene_glb(s, {}, 24, out));
  GltfInfo before;
  REQUIRE_OK(read_gltf(out, &before));
  CHECK(near(before.bounds.lo, {-1, 2, 0}, 1e-4));
  REQUIRE_OK(turn_glb_about_up(out, 180));
  GltfInfo after;
  auto m = read_gltf(out, &after);
  REQUIRE_OK(m);
  CHECK(near(after.bounds.lo, {-1, -4, 0}, 1e-4));
  CHECK(near(after.bounds.hi, {1, -2, 2}, 1e-4));
  CHECK(after.vertices == before.vertices);
  CHECK(after.animations == 1);
  CHECK(after.cameras == 1);
  CHECK(after.nodes == before.nodes + 1);
  // A quarter turn more (counter-clockwise from above): -Y to +X.
  REQUIRE_OK(turn_glb_about_up(out, 90));
  GltfInfo quarter;
  REQUIRE_OK(read_gltf(out, &quarter));
  CHECK(near(quarter.bounds.lo, {2, -1, 0}, 1e-4));
  CHECK(near(quarter.bounds.hi, {4, 1, 2}, 1e-4));
  // Not a glTF binary: refused, nothing written.
  const fs::path junk = scratch("junk.glb");
  std::ofstream(junk) << "not a glb";
  CHECK(!turn_glb_about_up(junk, 180).ok());
}

// A mesh's decoded copy, read back as written, picture bytes and all.
TEST(scene, a_meshs_decoded_copy_is_the_mesh)
{
  Primitive p;
  p.shape = "cylinder";
  MeshData m = tessellate(p);
  m.parts[0].base_color = {0.1f, 0.2f, 0.3f, 1};
  m.parts[0].texture = {0x89, 'P', 'N', 'G', 1, 2, 3};
  m.parts[0].texture_mime = "image/png";
  const fs::path out = scratch("c.vmesh");
  REQUIRE_OK(write_vmesh(m, out));
  auto r = read_vmesh(out);
  REQUIRE_OK(r);
  CHECK(r->positions == m.positions);
  CHECK(r->normals == m.normals);
  CHECK(r->uvs == m.uvs);
  CHECK(r->indices == m.indices);
  REQUIRE(r->parts.size() == 1);
  CHECK(r->parts[0].base_color == m.parts[0].base_color);
  CHECK(r->parts[0].texture == m.parts[0].texture);
  CHECK(r->parts[0].texture_mime == "image/png");
}

// A mesh's vertex colours: kept in its decoded copy (version 2) and in
// a glTF file of nodes, each node read alone where it is asked for.
TEST(scene, a_meshs_colours_and_nodes_are_kept)
{
  Primitive cube;
  MeshData m = tessellate(cube);
  for (std::size_t v = 0; v < m.vertices(); ++v) {
    m.colors.insert(m.colors.end(),
                    {float(v % 3) / 2, 0.25f, 1.f, v % 2 ? 1.f : 0.5f});
  }
  REQUIRE(m.has_colors());
  const fs::path vm = scratch("colours.vmesh");
  REQUIRE_OK(write_vmesh(m, vm));
  auto r = read_vmesh(vm);
  REQUIRE_OK(r);
  REQUIRE(r->colors.size() == m.colors.size());
  bool same = true;
  for (std::size_t i = 0; i < m.colors.size(); ++i) {
    same = same && near(r->colors[i], m.colors[i], 1.0 / 65535);
  }
  CHECK(same);
  CHECK(r->indices == m.indices);
  // Without colours: version 1, as before.
  MeshData plain = tessellate(cube);
  REQUIRE_OK(write_vmesh(plain, scratch("plain.vmesh")));
  {
    std::ifstream f(scratch("plain.vmesh"), std::ios::binary);
    std::uint32_t head[2] = {};
    f.read(reinterpret_cast<char*>(head), 8);
    CHECK(head[1] == 1);
  }
  auto pr = read_vmesh(scratch("plain.vmesh"));
  REQUIRE_OK(pr);
  CHECK(pr->colors.empty());

  // Two nodes in one file: each read alone, where it was; all, both.
  Primitive ball;
  ball.shape = "sphere";
  MeshData s2 = tessellate(ball);
  const fs::path glb = scratch("nodes.glb");
  REQUIRE_OK(write_mesh_nodes({m, s2}, glb));
  auto n0 = read_gltf(glb, nullptr, 0);
  REQUIRE_OK(n0);
  CHECK(n0->vertices() == m.vertices());
  CHECK(near(n0->bounds().lo, m.bounds().lo, 1e-5));
  CHECK(near(n0->bounds().hi, m.bounds().hi, 1e-5));
  REQUIRE(n0->has_colors());
  CHECK(near(n0->colors[4], m.colors[4], 1e-6));
  auto n1 = read_gltf(glb, nullptr, 1);
  REQUIRE_OK(n1);
  CHECK(n1->vertices() == s2.vertices());
  // The ball has no colours: white beside the cube's, all of it read.
  CHECK(!n1->has_colors());
  auto both = read_gltf(glb);
  REQUIRE_OK(both);
  CHECK(both->vertices() == m.vertices() + s2.vertices());
  REQUIRE(both->has_colors());
  CHECK(both->colors.back() == 1.f);
  CHECK(!read_gltf(glb, nullptr, 2).ok());
  // Every node at once, each as read alone.
  auto all = read_gltf_nodes(glb);
  REQUIRE_OK(all);
  REQUIRE(all->size() == 2);
  CHECK(all->at(0).positions == n0->positions);
  CHECK(all->at(1).positions == n1->positions);
  CHECK(all->at(1).indices == n1->indices);

  // Seen from inside, drawn over what is behind it: kept through the
  // decoded mesh and the file alike.
  MeshData dome = s2;
  dome.parts[0].back_side = true;
  MeshData beam = s2;
  beam.parts[0].blend = 2;
  MeshData glass = s2;
  glass.parts[0].blend = 1;
  for (const MeshData* x : {&dome, &beam, &glass}) {
    REQUIRE_OK(write_vmesh(*x, scratch("kept.vmesh")));
    auto k = read_vmesh(scratch("kept.vmesh"));
    REQUIRE_OK(k);
    CHECK(k->parts[0].back_side == x->parts[0].back_side);
    CHECK(k->parts[0].blend == x->parts[0].blend);
  }
  REQUIRE_OK(write_mesh_nodes({dome, beam, glass}, scratch("kept.glb")));
  auto kept = read_gltf_nodes(scratch("kept.glb"));
  REQUIRE_OK(kept);
  REQUIRE(kept->size() == 3);
  CHECK(kept->at(0).parts[0].back_side && kept->at(0).parts[0].blend == 0);
  CHECK(!kept->at(1).parts[0].back_side && kept->at(1).parts[0].blend == 2);
  CHECK(kept->at(2).parts[0].blend == 1);

  // Faceted: three vertices a triangle, each its face's normal.
  MeshData f = s2;
  f.make_flat();
  CHECK(f.vertices() == f.triangles() * 3);
  CHECK(f.triangles() == s2.triangles());
  const Vec3 a{f.positions[0], f.positions[1], f.positions[2]};
  const Vec3 b{f.positions[3], f.positions[4], f.positions[5]};
  const Vec3 c{f.positions[6], f.positions[7], f.positions[8]};
  const Vec3 u{b.x - a.x, b.y - a.y, b.z - a.z};
  const Vec3 w{c.x - a.x, c.y - a.y, c.z - a.z};
  Vec3 n{u.y * w.z - u.z * w.y, u.z * w.x - u.x * w.z,
         u.x * w.y - u.y * w.x};
  const double l = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
  n = {n.x / l, n.y / l, n.z / l};
  for (int k = 0; k < 3; ++k) {
    CHECK(near(Vec3{f.normals[k * 3], f.normals[k * 3 + 1],
                    f.normals[k * 3 + 2]}, n, 1e-5));
  }
}

namespace {

// A three.js world matrix turned `deg` about its Y, at `t`.
Json
turn_y(int frame, double deg, Vec3 t = {})
{
  const double a = deg * 3.14159265358979323846 / 180;
  return Json::array({frame, std::cos(a), 0, -std::sin(a), 0, 0, 1, 0, 0,
                      std::sin(a), 0, std::cos(a), 0, t.x, t.y, t.z, 1});
}

void
put_floats(std::ofstream& f, std::initializer_list<float> v)
{
  for (float x : v) { f.write(reinterpret_cast<const char*>(&x), 4); }
}

}  // namespace

// A program's capture (program-scene.cc's layout) made Valtz's: axes,
// continuous turns, a late object held hidden, lights and cameras in
// Valtz's units, a mesh's parts and their maps, a left-out object's child
// kept under the nearest kept parent, primitives, a shader kept.
TEST(scene, a_programs_capture_is_made_valtzs_scene)
{
  const fs::path dir = scratch("capture");
  fs::remove_all(dir);
  fs::create_directories(dir);
  {
    std::ofstream g(dir / "g0.bin", std::ios::binary);
    put_floats(g, {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0});   // positions
    put_floats(g, {0, 0, 1, 0, 1, 1, 0, 1});               // uvs
    const std::uint32_t ix[6] = {0, 1, 2, 0, 2, 3};
    g.write(reinterpret_cast<const char*>(ix), sizeof ix);
    std::ofstream t(dir / "t0.png", std::ios::binary);
    t << "not really a png";
    // A geometry for the capsule: never read (a primitive).
    std::ofstream c(dir / "g1.bin", std::ios::binary);
  }
  const double cd = 1000 * 683 / (4 * 3.14159265358979323846) / 1000;
  Json cap = {
      {"version", 1},
      {"frames", 3},
      {"camera", "cam"},
      {"background", {0.5, 0.25, 0}},
      {"objects", Json::array({
          {{"id", "rig"}, {"name", "Rig"}, {"parent", ""},
           {"kind", "group"}, {"type", "Group"}},
          {{"id", "back"}, {"name", "Back"}, {"parent", ""},
           {"kind", "group"}, {"type", "Group"}},
          {{"id", "part"}, {"name", "Part"}, {"parent", "rig"},
           {"kind", "mesh"}, {"type", "Mesh"},
           {"mesh", {{"geometry", "g0"}, {"materials", {"m0", "m1"}},
                     {"instances", nullptr}}}},
          {{"id", "dots"}, {"name", "Dots"}, {"parent", ""},
           {"kind", "left"}, {"type", "Points"}},
          {{"id", "under"}, {"name", "Under"}, {"parent", "dots"},
           {"kind", "group"}, {"type", "Group"}},
          {{"id", "cam"}, {"name", "Cam"}, {"parent", ""},
           {"kind", "camera"}, {"type", "OrthographicCamera"},
           {"camera", {{"ortho", true}, {"top", 2}, {"bottom", -2},
                       {"zoom", 2}, {"near", 0.5}, {"far", 50}}}},
          {{"id", "spot"}, {"name", "Spot"}, {"parent", ""},
           {"kind", "light"}, {"type", "SpotLight"},
           {"light", {{"type", "spot"}, {"color", {1, 0.5, 0.25}},
                      {"intensity", cd},
                      {"angle", 3.14159265358979323846 / 6},
                      {"penumbra", 0.2}}}},
          {{"id", "late"}, {"name", "Late"}, {"parent", ""},
           {"kind", "group"}, {"type", "Group"}},
          {{"id", "pill"}, {"name", "Pill"}, {"parent", ""},
           {"kind", "mesh"}, {"type", "Mesh"},
           {"mesh", {{"geometry", "g1"}, {"materials", {"m2"}},
                     {"instances", nullptr}}}},
          {{"id", "dome"}, {"name", "Dome"}, {"parent", ""},
           {"kind", "mesh"}, {"type", "Mesh"},
           {"mesh", {{"geometry", "g0"}, {"materials", {"m3"}},
                     {"instances", nullptr}}}},
          {{"id", "beam"}, {"name", "Beam"}, {"parent", ""},
           {"kind", "mesh"}, {"type", "Mesh"},
           {"mesh", {{"geometry", "g0"}, {"materials", {"m4"}},
                     {"instances", nullptr}}}},
          {{"id", "glass"}, {"name", "Glass"}, {"parent", ""},
           {"kind", "mesh"}, {"type", "Mesh"},
           {"mesh", {{"geometry", "g2"}, {"materials", {"m5"}},
                     {"instances", nullptr}}}},
      })},
      {"tracks",
       {{"rig", {{"m", {turn_y(0, 170), turn_y(1, 180), turn_y(2, 190)}},
                 {"v", {{0, 1}}}}},
        {"back", {{"m", {turn_y(0, 190), turn_y(1, 180), turn_y(2, 170)}},
                  {"v", {{0, 1}}}}},
        {"part", {{"m", {turn_y(0, 170, {0, 1, 0}),
                         turn_y(1, 180, {0, 1, 0}),
                         turn_y(2, 190, {0, 1, 0})}},
                  {"v", {{0, 1}}}}},
        {"under", {{"m", {turn_y(0, 0, {3, 0, 0})}}, {"v", {{0, 1}}}}},
        {"cam", {{"m", {turn_y(0, 0, {0, 0, 5})}}, {"v", {{0, 1}}}}},
        {"spot", {{"m", {turn_y(0, 0)}}, {"v", {{0, 1}}}}},
        {"late", {{"m", {turn_y(1, 0)}}, {"v", {{0, 0}, {1, 1}}}}},
        {"pill", {{"m", {turn_y(0, 0)}}, {"v", {{0, 1}}}}},
        {"dome", {{"m", {turn_y(0, 0)}}, {"v", {{0, 1}}}}},
        {"beam", {{"m", {turn_y(0, 0)}}, {"v", {{0, 1}}}}},
        {"glass", {{"m", {turn_y(0, 0)}}, {"v", {{0, 1}}}}}}},
      {"materials", Json::array({
          {{"id", "m0"}, {"type", "MeshStandardMaterial"},
           {"color", {1, 1, 1}}, {"metalness", 0}, {"roughness", 1},
           {"map", "t0"}},
          {{"id", "m1"}, {"type", "MeshPhongMaterial"},
           {"color", {0, 0, 1}}, {"shininess", 98}},
          {{"id", "m2"}, {"type", "ShaderMaterial"}, {"color", {0, 1, 0}},
           {"program", {{"language", "glsl"}, {"vertex", "void main(){}"},
                        {"fragment", "void main(){}"},
                        {"uniforms", {{"time", 1}}}}}},
          // A sky dome (BackSide), a beam (AdditiveBlending), glass.
          {{"id", "m3"}, {"type", "MeshBasicMaterial"},
           {"color", {0.5, 0.5, 1}}, {"side", 1}},
          {{"id", "m4"}, {"type", "MeshBasicMaterial"},
           {"color", {1, 1, 0.5}}, {"blending", 2}, {"transparent", true},
           {"opacity", 0.3}},
          {{"id", "m5"}, {"type", "MeshStandardMaterial"},
           {"color", {1, 1, 1}}, {"transparent", true}, {"opacity", 0.5}},
      })},
      {"geometries", Json::array({
          {{"id", "g0"}, {"type", "BufferGeometry"}, {"file", "g0.bin"},
           {"vertices", 4}, {"indices", 6}, {"normals", false},
           {"uvs", true}, {"colors", 0},
           {"groups", {{0, 3, 0}, {3, 3, 1}}}},
          {{"id", "g1"}, {"type", "CapsuleGeometry"}, {"file", "g1.bin"},
           {"vertices", 4}, {"indices", 0},
           {"parameters", {{"radius", 0.5}, {"height", 2},
                           {"capSegments", 4}, {"radialSegments", 8}}}},
          {{"id", "g2"}, {"type", "BoxGeometry"}, {"file", "g0.bin"},
           {"vertices", 4}, {"indices", 6}, {"normals", false},
           {"uvs", true}, {"colors", 0},
           {"parameters", {{"width", 1}, {"height", 1}, {"depth", 1}}}},
      })},
      {"textures", Json::array({
          {{"id", "t0"}, {"file", "t0.png"},
           {"matrix", {2, 0, 0, 0, 2, 0, 0, 0, 1}}, {"flip_y", true}},
      })},
      {"notes", {"1 Points left out"}},
  };
  {
    std::ofstream f(dir / "capture.json");
    f << cap.dump();
  }
  auto ps = read_program_scene(dir);
  REQUIRE_OK(ps);
  const Scene& s = ps->scene;
  CHECK(ps->left_out == 1);
  CHECK(ps->frames == 3);
  // It opens as the program framed it: through its camera.
  CHECK(jget(ps->scene.rest, "opens_through_camera", false));
  CHECK(ps->notes.size() == 1);
  CHECK(s.background[0] == 0.5);

  // Turned about three.js's Y -- Valtz's Z -- past 180, unbroken.
  const SceneObject* rig = s.find("rig");
  REQUIRE(rig != nullptr);
  CHECK(rig->keyed);
  CHECK(near(rig->at(0).r.z, 170, 1e-6));
  CHECK(near(rig->at(2).r.z, 190, 1e-6));
  CHECK(near(rig->at(1.5).r.z, 185, 1e-6));
  // ...and back the other way, from past 180.
  const SceneObject* back = s.find("back");
  REQUIRE(back != nullptr);
  CHECK(near(back->at(1.5).r.z - back->at(0).r.z, -15, 1e-6));
  CHECK(near(back->at(2).r.z - back->at(0).r.z, -20, 1e-6));
  // Its child placed in it: three.js's y 1 its z 1, not turning there.
  const SceneObject* part = s.find("part");
  REQUIRE(part != nullptr);
  CHECK(part->parent == "rig");
  CHECK(!part->keyed);
  CHECK(near(part->at(0).t, {0, 0, 1}));
  CHECK(part->kind == SceneObjectKind::Mesh);
  CHECK(part->material.empty());   // two materials
  REQUIRE(part->source_node == 0);
  REQUIRE(ps->nodes.size() == 4);
  // The dome seen from inside, the beam added, the box of glass by its
  // alpha -- each a part's own way, never a primitive's.
  auto node_of = [&](const char* id) -> const MeshPart& {
    static const MeshPart none;
    const SceneObject* o = s.find(id);
    CHECK(o != nullptr);
    if (!o || o->source_node < 0 ||
        o->source_node >= static_cast<int>(ps->nodes.size())) {
      CHECK(false);
      return none;
    }
    CHECK(o->kind == SceneObjectKind::Mesh);
    CHECK(o->material.empty());
    return ps->nodes.at(static_cast<std::size_t>(o->source_node)).parts[0];
  };
  CHECK(node_of("dome").back_side);
  CHECK(node_of("dome").blend == 0);
  CHECK(node_of("beam").blend == 2);
  CHECK(!node_of("beam").back_side);
  CHECK(node_of("glass").blend == 1);
  CHECK(near(node_of("glass").base_color[3], 0.5, 1e-6));
  const MeshData& m = ps->nodes[0];
  REQUIRE(m.parts.size() == 2);
  CHECK(!m.parts[0].texture.empty());
  CHECK(m.parts[1].texture.empty());
  CHECK(m.parts[1].base_color[2] == 1.f);
  CHECK(near(m.parts[1].roughness, std::sqrt(2.0 / 100), 1e-6));
  // Its vertex (0, 1, 0) at Valtz's (0, 0, 1); its uv by the map's
  // repeat, v flipped: (1, 1) -> (2, -1).
  CHECK(near(Vec3{m.positions[9], m.positions[10], m.positions[11]},
             {0, 0, 1}));
  CHECK(near(m.uvs[4], 2) && near(m.uvs[5], -1));
  CHECK(m.normals.size() == m.positions.size());

  // Under a left-out object: under the root, where it was.
  const SceneObject* under = s.find("under");
  REQUIRE(under != nullptr);
  CHECK(under->parent.empty());
  CHECK(near(under->at(0).t, {3, 0, 0}));
  CHECK(s.find("dots") == nullptr);

  // The orthographic camera: its view 4 high at zoom 2, 2.
  const SceneObject* cam = s.find("cam");
  REQUIRE(cam != nullptr);
  CHECK(s.active_camera == "cam");
  CHECK(cam->camera.ortho);
  CHECK(near(cam->camera.ortho_height, 2));
  CHECK(near(s.world("cam", 0)[13], -5));   // three.js's z 5: Valtz's -y

  // The spot: its candela back to watts, its cone whole.
  const SceneObject* spot = s.find("spot");
  REQUIRE(spot != nullptr);
  CHECK(spot->light.type == "spot");
  CHECK(near(spot->light.power, 1000, 1e-6));
  CHECK(near(spot->light.spot_angle, 60, 1e-9));
  CHECK(near(spot->light.spot_blend, 0.2));
  CHECK(spot->light.color[1] == 0.5);

  // Seen from frame 1: hidden before it, held so.
  const SceneObject* late = s.find("late");
  REQUIRE(late != nullptr);
  CHECK(late->visible);
  CHECK(late->at(0).s.x == 0);
  CHECK(late->at(0.5).s.x == 0);
  CHECK(late->at(1).s.x == 1);

  // The capsule a Valtz capsule; its shader kept on its material.
  const SceneObject* pill = s.find("pill");
  REQUIRE(pill != nullptr);
  CHECK(pill->kind == SceneObjectKind::Primitive);
  CHECK(pill->primitive.shape == "capsule");
  CHECK(near(pill->primitive.height, 2) && near(pill->primitive.radius, 0.5));
  const Material* sh = s.material(pill->material);
  REQUIRE(sh != nullptr);
  CHECK(jget<std::string>(sh->program, "fragment", "") == "void main(){}");
  CHECK(sh->base_color[1] == 1);
}

// A 3DGS PLY in OpenCV's axes read in Valtz's, written back the same.
TEST(scene, gaussians_are_read_in_valtzs_frame_and_written_back)
{
  const fs::path ply = scratch("g.ply");
  {
    std::ofstream f(ply, std::ios::binary);
    f << "ply\nformat binary_little_endian 1.0\nelement vertex 2\n";
    for (const char* k : {"x", "y", "z", "f_dc_0", "f_dc_1", "f_dc_2",
                          "f_rest_0", "opacity", "scale_0", "scale_1",
                          "scale_2", "rot_0", "rot_1", "rot_2", "rot_3"}) {
      f << "property float " << k << "\n";
    }
    f << "end_header\n";
    const float rows[2][15] = {
        {1, 2, 3, 0.5f, 0, -0.5f, 0.25f, 0, -1, -2, -3, 1, 0, 0, 0},
        {0, -1, 0, 0, 0, 0, 0.5f, 2, 0, 0, 0, 0.7071068f, 0.7071068f, 0,
         0}};
    f.write(reinterpret_cast<const char*>(rows), sizeof rows);
  }
  CHECK(is_splat_file(ply));
  auto s = read_splats(ply);
  REQUIRE_OK(s);
  REQUIRE(s->count == 2);
  CHECK(s->rest_per == 1);
  // OpenCV (1, 2, 3) is Valtz (1, 3, -2); (0, -1, 0) -- up -- is +Z.
  CHECK(near(Vec3{s->position[0], s->position[1], s->position[2]},
             {1, 3, -2}));
  CHECK(near(Vec3{s->position[3], s->position[4], s->position[5]},
             {0, 0, 1}));
  const fs::path out = scratch("g-out.ply");
  bool kept = false;
  REQUIRE_OK(write_splats_ply({{&*s, mat4_identity()}}, out, &kept));
  CHECK(kept);
  auto back = read_splats(out);
  REQUIRE_OK(back);
  REQUIRE(back->count == 2);
  for (std::size_t i = 0; i < s->position.size(); ++i) {
    CHECK(near(back->position[i], s->position[i], 1e-5));
  }
  for (std::size_t i = 0; i < s->rotation.size(); ++i) {
    // q and -q are the same turn.
    const double a = back->rotation[i], b = s->rotation[i];
    CHECK(near(std::abs(a), std::abs(b), 1e-5));
  }
  CHECK(back->rest == s->rest);
  // Turned, its SH past DC let go (said); moved, kept.
  Transform turn;
  turn.r = {0, 0, 90};
  REQUIRE_OK(write_splats_ply({{&*s, matrix(turn)}}, out, &kept));
  CHECK(!kept);
  auto turned = read_splats(out);
  REQUIRE_OK(turned);
  CHECK(turned->rest_per == 0);
  // (1, 3, -2) turned +90 about Z: (-3, 1, -2).
  CHECK(near(Vec3{turned->position[0], turned->position[1],
                  turned->position[2]}, {-3, 1, -2}, 1e-5));
  const fs::path vs = scratch("g.vsplat");
  REQUIRE_OK(write_vsplat(*s, vs));
  CHECK(fs::file_size(vs) == 48 + 2 * 64);
}

// A MOVING cloud (NoPo4D, DESIGN §6c) kept as it is -- its motion read
// and written in Valtz's frame through the native PLY, laid after the
// .vsplat's rows for the viewport -- and baked to a still cloud only for
// an export: each Gaussian moved by the velocity of its side of its own
// time, turned in its own frame, faded, the faint dropped.
TEST(scene, a_moving_cloud_is_kept_moving_and_baked_on_export)
{
  Splats c;
  c.count = 2;
  c.rest_per = 0;
  c.position = {1, 2, 3, 0, 0, 0};
  c.scale = {std::log(0.1f), std::log(0.2f), std::log(0.3f), 0, 0, 0};
  c.rotation = {1, 0, 0, 0, 1, 0, 0, 0};          // w x y z
  c.opacity = {0, 2};                             // logits: 0.5, ~0.88
  c.dc = {0, 0, 0, 0, 0, 0};
  c.moving = true;
  c.duration = 2.5;
  c.time = {0.5f, 0.0f};
  c.time_var = {0.01f, 1e-4f};
  c.vel_fwd = {1, 0, 0, 0, 0, 0};
  c.vel_bwd = {0, 0, 2, 0, 0, 0};
  // Gaussian 0 turns about its own z at pi per unit of time, forward.
  c.omega_fwd = {0, 0, float(M_PI), 0, 0, 0};
  c.omega_bwd = {0, 0, 0, 0, 0, 0};
  c.opacity_dc = {0, 0};

  // The native PLY: every motion field back, in Valtz's frame.
  const fs::path ply = scratch("moving.ply");
  REQUIRE_OK(write_moving_splats(c, ply));
  auto back = read_splats(ply);
  REQUIRE_OK(back);
  CHECK(back->moving);
  CHECK(near(back->duration, 2.5, 1e-6));
  REQUIRE(back->count == 2);
  for (std::size_t i = 0; i < 6; ++i) {
    CHECK(near(back->position[i], c.position[i], 1e-5));
    CHECK(near(back->vel_fwd[i], c.vel_fwd[i], 1e-5));
    CHECK(near(back->vel_bwd[i], c.vel_bwd[i], 1e-5));
    CHECK(near(back->omega_fwd[i], c.omega_fwd[i], 1e-5));
  }
  CHECK(near(back->time[0], 0.5, 1e-6));
  CHECK(near(back->time_var[1], 1e-4, 1e-9));
  // A still PLY of it is refused: a moving cloud is baked first.
  CHECK(!write_splats_ply({{&c, mat4_identity()}}, scratch("no.ply")).ok());

  // The .vsplat: moving (flags at 12), its duration in slot 6 (at 40),
  // the motion rows after the Gaussians'.
  const fs::path vs = scratch("moving.vsplat");
  REQUIRE_OK(write_vsplat(c, vs));
  REQUIRE(fs::file_size(vs) == 48 + 2 * 64 + 2 * 64);
  std::ifstream in(vs, std::ios::binary);
  std::vector<char> raw(fs::file_size(vs));
  in.read(raw.data(), static_cast<std::streamsize>(raw.size()));
  const auto u32 = [&](std::size_t at) {
    std::uint32_t v;
    std::memcpy(&v, raw.data() + at, 4);
    return v;
  };
  const auto f32 = [&](std::size_t at) {
    float v;
    std::memcpy(&v, raw.data() + at, 4);
    return v;
  };
  CHECK(u32(12) == 1);
  CHECK(near(f32(40), 2.5, 1e-6));
  const std::size_t m0 = 48 + 2 * 64;
  CHECK(near(f32(m0), 1, 1e-6));                  // vf.x
  CHECK(near(f32(m0 + 12), 0.5, 1e-6));           // its time
  CHECK(near(f32(m0 + 24), 2, 1e-6));             // vb.z
  CHECK(near(f32(m0 + 28), 0.01, 1e-7));          // its variance
  CHECK(near(f32(m0 + 40), M_PI, 1e-5));          // wf.z

  // Baked at its own time: where it is, as opaque as it is.
  auto at = bake_splats(c, 0.5);
  REQUIRE(at.count == 1);                          // #1 faded away
  CHECK(!at.moving);
  CHECK(near(Vec3{at.position[0], at.position[1], at.position[2]},
             {1, 2, 3}, 1e-6));
  CHECK(near(1 / (1 + std::exp(-at.opacity[0])), 0.5, 1e-5));
  // Later: moved forward and turned pi * 0.25 about its own z.
  auto later = bake_splats(c, 0.75);
  REQUIRE(later.count == 1);
  CHECK(near(Vec3{later.position[0], later.position[1], later.position[2]},
             {1.25, 2, 3}, 1e-6));
  CHECK(near(later.rotation[0], std::cos(M_PI / 8), 1e-5));
  CHECK(near(later.rotation[3], std::sin(M_PI / 8), 1e-5));
  // 0.25 from its time, at a variance of 0.01: exp(-3.125) of 0.5.
  CHECK(near(1 / (1 + std::exp(-later.opacity[0])),
             0.5 * std::exp(-3.125), 1e-5));
  // Earlier: the backward velocity, no turn (its backward one is 0).
  auto earlier = bake_splats(c, 0.4);
  REQUIRE(earlier.count == 1);
  CHECK(near(Vec3{earlier.position[0], earlier.position[1],
                  earlier.position[2]}, {1, 2, 3.2}, 1e-6));
  CHECK(near(earlier.rotation[0], 1, 1e-6));
  // At 0: Gaussian 1's own time, Gaussian 0 faded under 0.004.
  auto start = bake_splats(c, 0.0);
  REQUIRE(start.count == 1);
  CHECK(near(Vec3{start.position[0], start.position[1], start.position[2]},
             {0, 0, 0}, 1e-6));
  // A still cloud bakes to itself.
  Splats still = c;
  still.moving = false;
  CHECK(bake_splats(still, 0.3).count == 2);
}

namespace {

// A picture drawn for the cut-out: `draw` paints an sRGB RGBA context.
bool
draw_png(const fs::path& path, int w, int h,
         const std::function<void(CGContextRef)>& draw)
{
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(
      nullptr, w, h, 8, w * 4, cs,
      static_cast<std::uint32_t>(kCGImageAlphaPremultipliedLast));
  draw(ctx);
  CGImageRef img = CGBitmapContextCreateImage(ctx);
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(
      nullptr, reinterpret_cast<const UInt8*>(path.c_str()),
      static_cast<CFIndex>(std::strlen(path.c_str())), false);
  CGImageDestinationRef dst =
      CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, nullptr);
  CGImageDestinationAddImage(dst, img, nullptr);
  const bool ok = CGImageDestinationFinalize(dst);
  CFRelease(dst);
  CFRelease(url);
  CGImageRelease(img);
  CGContextRelease(ctx);
  CGColorSpaceRelease(cs);
  return ok;
}

// The alpha of the written cut-out at (x, y), y from the top.
int
alpha_at(const fs::path& path, int x, int y)
{
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(
      nullptr, reinterpret_cast<const UInt8*>(path.c_str()),
      static_cast<CFIndex>(std::strlen(path.c_str())), false);
  CGImageSourceRef src = CGImageSourceCreateWithURL(url, nullptr);
  CFRelease(url);
  if (!src) {
    return -1;
  }
  CGImageRef img = CGImageSourceCreateImageAtIndex(src, 0, nullptr);
  CFRelease(src);
  const int w = static_cast<int>(CGImageGetWidth(img));
  const int h = static_cast<int>(CGImageGetHeight(img));
  std::vector<unsigned char> px(static_cast<size_t>(w) * h * 4);
  CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
  CGContextRef ctx = CGBitmapContextCreate(
      px.data(), w, h, 8, w * 4, cs,
      static_cast<std::uint32_t>(kCGImageAlphaPremultipliedLast));
  CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), img);
  CGContextRelease(ctx);
  CGColorSpaceRelease(cs);
  CGImageRelease(img);
  return px[(static_cast<size_t>(y) * w + x) * 4 + 3];
}

}

// TO 3D's CUT-OUT (DESIGN §6c): a picture already transparent taken as
// it is; one with nothing standing out refused, naming it; a ball on a
// plain ground cut out by Vision's subject mask -- the ball kept, the
// ground cleared.
TEST(scene, a_pictures_subject_is_cut_out)
{
  const fs::path root = test::temp_dir("cut-out");
  // Its own alpha: a disc on nothing.
  REQUIRE(draw_png(root / "disc.png", 200, 200, [](CGContextRef c) {
    CGContextSetRGBFillColor(c, 0.2, 0.4, 0.9, 1);
    CGContextFillEllipseInRect(c, CGRectMake(50, 50, 100, 100));
  }));
  auto own = media::cut_out_subject(root / "disc.png", root / "own.png",
                                    false, "disc");
  REQUIRE_OK(own);
  CHECK(!own->masked);
  CHECK(std::abs(own->coverage - 0.196) < 0.02);  // pi / 16
  CHECK(alpha_at(root / "own.png", 100, 100) == 255);
  CHECK(alpha_at(root / "own.png", 5, 5) == 0);

  // A flat grey: nothing to cut out -- and `keep` with no alpha.
  REQUIRE(draw_png(root / "flat.png", 200, 200, [](CGContextRef c) {
    CGContextSetRGBFillColor(c, 0.5, 0.5, 0.5, 1);
    CGContextFillRect(c, CGRectMake(0, 0, 200, 200));
  }));
  auto flat = media::cut_out_subject(root / "flat.png", root / "f.png",
                                     false, "flat");
  REQUIRE(!flat.ok());
  CHECK(flat.error().key == "core.no_subject");
  auto kept = media::cut_out_subject(root / "flat.png", root / "k.png",
                                     true, "flat");
  REQUIRE(!kept.ok());
  CHECK(kept.error().key == "core.no_subject");

  // A shaded ball on a pale ground: Vision's mask.
  REQUIRE(draw_png(root / "ball.png", 512, 512, [](CGContextRef c) {
    CGContextSetRGBFillColor(c, 0.93, 0.92, 0.88, 1);
    CGContextFillRect(c, CGRectMake(0, 0, 512, 512));
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    const CGFloat comps[8] = {1.0, 0.55, 0.45, 1, 0.55, 0.05, 0.02, 1};
    const CGFloat at[2] = {0, 1};
    CGGradientRef gr = CGGradientCreateWithColorComponents(cs, comps, at, 2);
    CGContextSaveGState(c);
    CGContextAddEllipseInRect(c, CGRectMake(156, 156, 200, 200));
    CGContextClip(c);
    CGContextDrawRadialGradient(c, gr, CGPointMake(220, 300), 10,
                                CGPointMake(256, 256), 140, 0);
    CGContextRestoreGState(c);
    CGGradientRelease(gr);
    CGColorSpaceRelease(cs);
  }));
  auto ball = media::cut_out_subject(root / "ball.png", root / "b.png",
                                     false, "ball");
  REQUIRE_OK(ball);
  CHECK(ball->masked);
  CHECK(ball->subjects >= 1);
  // The ball is 12% of the picture.
  CHECK(ball->coverage > 0.08 && ball->coverage < 0.2);
  CHECK(alpha_at(root / "b.png", 256, 256) > 200);
  CHECK(alpha_at(root / "b.png", 20, 20) < 30);
}

TEST(scene, a_photo_is_placed_at_its_depth_through_its_camera)
{
  // 8 x 6 pixels: a wall at 2, a block at 1.5 (x 2..5, y 1..4), two
  // columns far away (x 6, 7) and one doubtful pixel; fx = fy = 4, the
  // middle (4, 3).
  PhotoView v;
  v.width = 8;
  v.height = 6;
  v.depth.assign(48, 2.0f);
  v.confidence.assign(48, 1.0f);
  for (int y = 1; y <= 4; ++y) {
    for (int x = 2; x <= 5; ++x) { v.depth[y * 8 + x] = 1.5f; }
  }
  // Two columns far off: the inner one on a depth edge, the outer one
  // only past the far cut.
  for (int y = 0; y < 6; ++y) {
    v.depth[y * 8 + 6] = v.depth[y * 8 + 7] = 100.0f;
  }
  v.confidence[0] = 0.0f;   // the least sure: under 0.1 once scaled
  v.rgb_width = 8;
  v.rgb_height = 6;
  v.rgb.assign(3 * 48, 0);
  for (int i = 0; i < 48; ++i) {
    v.rgb[i] = static_cast<std::uint8_t>(i * 5);   // red: its index
    v.rgb[48 + i] = 200;
  }
  v.K = {4, 0, 4, 0, 4, 3, 0, 0, 1};
  PhotoCloudOptions o;
  o.far_keep = 0.7;   // the nearest 70%: the far quarter left out
  auto c = photo_cloud({v}, o);
  REQUIRE_OK(c);
  auto find = [&](double x, double y, double z) -> long {
    for (std::size_t i = 0; i < c->count; ++i) {
      if (near(c->position[i * 3], x, 1e-5) &&
          near(c->position[i * 3 + 1], y, 1e-5) &&
          near(c->position[i * 3 + 2], z, 1e-5)) {
        return long(i);
      }
    }
    return -1;
  };
  // Pixel (1, 5) on the wall: (x - cx) / fx * d right, d ahead (Valtz's
  // +Y), (y - cy) / fy * d down (Valtz's -Z); its own colour.
  const long w = find(-1.5, 2, -1);
  REQUIRE(w >= 0);
  constexpr double kC0 = 0.28209479177387814;
  CHECK(near(0.5 + kC0 * c->dc[w * 3], (5 * 8 + 1) * 5 / 255.0, 1e-5));
  CHECK(near(0.5 + kC0 * c->dc[w * 3 + 1], 200 / 255.0, 1e-5));
  // A small round Gaussian, 0.6 of its pixel's footprint, all but opaque.
  CHECK(near(std::exp(c->scale[w * 3]), 0.6 * 2 / 4, 1e-5));
  CHECK(near(std::exp(c->scale[w * 3 + 2]), 0.6 * 2 / 4, 1e-5));
  CHECK(1 / (1 + std::exp(-c->opacity[w])) > 0.98);
  // The block's inside kept (pixel (3, 2): -0.375, 1.5, 0.375); its rim
  // and the wall's pixels beside it on the depth edge left out.
  CHECK(find(-0.375, 1.5, 0.375) >= 0);
  CHECK(find((2 - 4) / 4.0 * 1.5, 1.5, -(1 - 3) / 4.0 * 1.5) < 0);
  CHECK(find((1 - 4) / 4.0 * 2, 2, -(2 - 3) / 4.0 * 2) < 0);
  // The far columns past the cut, the doubtful pixel: none.
  for (std::size_t i = 0; i < c->count; ++i) {
    CHECK(c->position[i * 3 + 1] < 3);
  }
  CHECK(find(-2, 2, 1.5) < 0);   // pixel (0, 0)
  // Its camera: where it stood, looking ahead, up, its lens, its focus
  // the median kept depth.
  REQUIRE(c->camera.present);
  CHECK(near(c->camera.eye, {0, 0, 0}));
  CHECK(near(c->camera.forward, {0, 1, 0}));
  CHECK(near(c->camera.up, {0, 0, 1}));
  CHECK(near(c->camera.yfov, 2 * std::atan(3.0 / 4) * 180 / M_PI, 1e-6));
  CHECK(near(c->camera.focus, 2, 1e-6));
  CHECK(near(focus_of(*c, c->camera), 2, 1e-6));

  // Kept in its PLY, placed as the cloud is (scaled 2, moved 1 up).
  Mat4 m = mat4_identity();
  m[0] = m[5] = m[10] = 2;
  m[14] = 1;
  const fs::path ply = scratch("photo.ply");
  REQUIRE_OK(write_splats_ply({{&*c, m}}, ply));
  auto back = read_splats(ply);
  REQUIRE_OK(back);
  REQUIRE(back->camera.present);
  CHECK(near(back->camera.eye, {0, 0, 1}, 1e-6));
  CHECK(near(back->camera.forward, {0, 1, 0}, 1e-6));
  CHECK(near(back->camera.focus, 4, 1e-6));
  CHECK(near(back->camera.yfov, c->camera.yfov, 1e-6));
  // A moving cloud keeps it when baked.
  Splats mv = *back;
  mv.moving = true;
  mv.duration = 1;
  mv.time.assign(mv.count, 0.5f);
  mv.time_var.assign(mv.count, 1.0f);
  mv.opacity_dc.assign(mv.count, 0.0f);
  for (auto* f : {&mv.vel_fwd, &mv.vel_bwd, &mv.omega_fwd, &mv.omega_bwd}) {
    f->assign(mv.count * 3, 0.0f);
  }
  const Splats baked = bake_splats(mv, 0.5);
  CHECK(!baked.moving);
  CHECK(baked.camera.present);
  CHECK(near(baked.camera.focus, 4, 1e-6));

  // Another camera: one unit back along its view (world-to-camera's
  // translation +1 in z) -- its eye at OpenCV's z -1, Valtz's y -1; the
  // wall pixel one unit further on.
  v.w2c[11] = 1;
  auto moved = photo_cloud({v}, o);
  REQUIRE_OK(moved);
  CHECK(near(moved->camera.eye, {0, -1, 0}, 1e-9));
  const long w2 = [&] {
    for (std::size_t i = 0; i < moved->count; ++i) {
      if (near(moved->position[i * 3], -1.5, 1e-5) &&
          near(moved->position[i * 3 + 1], 1, 1e-5) &&
          near(moved->position[i * 3 + 2], -1, 1e-5)) {
        return long(i);
      }
    }
    return -1L;
  }();
  CHECK(w2 >= 0);

  // Kept whole (far_keep 1), the outer far column is there.
  PhotoCloudOptions all = o;
  all.far_keep = 1;
  auto whole = photo_cloud({v}, all);
  REQUIRE_OK(whole);
  bool far = false;
  for (std::size_t i = 0; i < whole->count; ++i) {
    far = far || whole->position[i * 3 + 1] > 50;
  }
  CHECK(far);
  // Past `max_points`, every Nth pixel: fewer, each the larger.
  // (Edges and the far cut off: at every 2nd pixel this small view is
  // all edges.)
  all.edge = 1e9;
  all.max_points = 12;
  auto few = photo_cloud({v}, all);
  REQUIRE_OK(few);
  CHECK(few->count <= 12);
  CHECK(few->count >= 10);
  // The first kept, pixel (2, 0) on the wall at 2: 0.6 of two pixels'
  // footprint there.
  CHECK(near(std::exp(few->scale[0]), 0.6 * 2 * 2 / 4.0, 1e-5));
  // Nothing kept: refused.
  PhotoView none = v;
  std::fill(none.depth.begin(), none.depth.end(), INFINITY);
  CHECK(!photo_cloud({none}, o).ok());

  // The least sure share dropped (as DA3's exporter's percentile): a flat
  // wall, each pixel's confidence its index -- 0.5 drops the 23 least
  // sure (the percentile's at index 23 of 48: 25 kept), none at 0.
  PhotoView flat = v;
  std::fill(flat.depth.begin(), flat.depth.end(), 2.0f);
  for (int i = 0; i < 48; ++i) flat.confidence[i] = float(i);
  PhotoCloudOptions sure;
  sure.min_confidence = 0;
  sure.far_keep = 1;
  sure.edge = 1e9;
  sure.drop_confidence = 0.5;
  auto half = photo_cloud({flat}, sure);
  REQUIRE_OK(half);
  CHECK(half->count == 25);
  bool top = true;   // the surest kept: every kept pixel's red >= 23 x 5
  for (std::size_t i = 0; i < half->count; ++i) {
    const double red = half->dc[i * 3] * 0.28209479177387814 + 0.5;
    top = top && red * 255 >= 23 * 5 - 0.5;
  }
  CHECK(top);
  sure.drop_confidence = 0;
  auto every = photo_cloud({flat}, sure);
  REQUIRE_OK(every);
  CHECK(every->count == 48);
  CHECK(PhotoCloudOptions{}.drop_confidence == 0.4);

  // SKY (a single-picture model's head): its top two rows sky -- their
  // depth the far end the model set, 9 -- left out at 0.3 and past, and
  // out of the far cut's depths. Below: a row at 5, then the wall at 2.
  // Of the rest's 32 depths the nearest 70% are the wall's: the row at 5
  // goes (counted with the sky's, the cut would reach it).
  PhotoView sky = flat;
  sky.confidence.clear();
  sky.sky.assign(48, 0.0f);
  for (int i = 0; i < 16; ++i) {
    sky.depth[i] = 9.0f;
    sky.sky[i] = i == 15 ? 0.3f : 0.9f;
  }
  for (int i = 16; i < 24; ++i) sky.depth[i] = 5.0f;
  sky.sky[40] = 0.29f;   // under the threshold: kept
  PhotoCloudOptions so;
  so.edge = 1e9;
  so.far_keep = 0.7;
  auto cut = photo_cloud({sky}, so);
  REQUIRE_OK(cut);
  CHECK(cut->count == 24);   // the wall's 24, no sky, not the row at 5
  bool no_sky = true;
  for (std::size_t i = 0; i < cut->count; ++i) {
    no_sky = no_sky && cut->position[i * 3 + 1] < 5;
  }
  CHECK(no_sky);
  // Sky at the wall's own depth (the far cut takes none of it): the mask
  // alone leaves its two rows out, one AT the threshold too (0.25 here,
  // exact in binary).
  PhotoView level = sky;
  std::fill(level.depth.begin(), level.depth.end(), 2.0f);
  level.sky[15] = 0.25f;
  level.sky[40] = 0.24f;
  PhotoCloudOptions lo = so;
  lo.far_keep = 1;
  lo.sky = 0.25;
  auto masked = photo_cloud({level}, lo);
  REQUIRE_OK(masked);
  CHECK(masked->count == 32);
  // A view without the head's scores: the rows at 9 are ground, kept
  // (the nearest 70% of all 48 reaches them).
  PhotoView ground = sky;
  ground.sky.clear();
  so.far_keep = 1;
  auto kept = photo_cloud({ground}, so);
  REQUIRE_OK(kept);
  CHECK(kept->count == 48);
  CHECK(PhotoCloudOptions{}.sky == 0.3);
}

// A SHADED node (mesh3d.h): its raw streams -- per vertex and per
// instance -- their indices, mode, instances, each part's draw and the
// pictures its shader samples, kept through the scene's GLB and its
// decoded copy; points framed by their positions, turned to Valtz's.
TEST(scene, a_shaded_nodes_streams_are_kept)
{
  auto dir = test::temp_dir("scene-shaded");
  media::MeshData points;
  points.draw_mode = "points";
  points.streams = {{"position", 3, false, {0, 0, 0, 1, 2, 3}},
                    {"aSeed", 1, false, {0.25f, 0.75f}}};
  points.positions = {0, 0, 0, 1, -3, 2};
  points.normals = {0, 0, 1, 0, 0, 1};
  points.uvs = {0, 0, 0, 0};
  media::MeshPart pp;
  pp.draw_first = 0;
  pp.draw_count = 2;
  points.parts = {pp};
  media::MeshShaderTexture t;
  t.bytes = {0x89, 'P', 'N', 'G', 1, 2, 3};
  t.sampling = {0x812F, 0x2901, 0x2600, 0x2601};
  points.shader_textures["gt0"] = t;

  media::MeshData many;
  many.draw_mode = "triangles";
  many.instances = 2;
  many.streams = {{"position", 3, false, {0, 0, 0, 1, 0, 0, 0, 1, 0}},
                  {"instanceMatrix", 16, true, std::vector<float>(32, 1.f)}};
  many.stream_indices = {0, 1, 2};
  many.positions = {0, 0, 0, 1, 0, 0, 0, 0, 1};
  many.normals = {0, -1, 0, 0, -1, 0, 0, -1, 0};
  many.indices = {0, 1, 2};
  media::MeshPart mp;
  mp.count = 3;
  mp.draw_count = 3;
  many.parts = {mp};
  // A cube of half floats (a cube camera's), a face a pixel; an sRGB
  // picture's raw pixels.
  media::MeshShaderTexture cube;
  cube.format = "rgba16f";
  cube.width = cube.height = 1;
  cube.faces = 6;
  for (int f = 0; f < 6; ++f) {
    for (int c = 0; c < 4; ++c) {
      const std::uint16_t h = static_cast<std::uint16_t>(0x3C00 + f + c);
      cube.bytes.push_back(static_cast<std::uint8_t>(h & 0xff));
      cube.bytes.push_back(static_cast<std::uint8_t>(h >> 8));
    }
  }
  REQUIRE(cube.whole() && cube.cube());
  many.shader_textures["gt1"] = cube;
  media::MeshShaderTexture lit;
  lit.format = "rgba8";
  lit.width = 2;
  lit.height = 1;
  lit.srgb = true;
  lit.bytes = {255, 0, 0, 255, 0, 0, 255, 255};
  many.shader_textures["gt2"] = lit;
  media::MeshShaderTexture shortish = lit, longish = lit;
  shortish.bytes.pop_back();
  longish.bytes.push_back(0);
  CHECK(!shortish.whole());
  CHECK(!longish.whole());

  const auto glb = dir / "nodes.glb";
  REQUIRE_OK(media::write_mesh_nodes({points, many}, glb));
  auto nodes = media::read_gltf_nodes(glb);
  REQUIRE_OK(nodes);
  REQUIRE(nodes->size() == 2);
  for (const auto& [n, m] : *nodes) {
    const media::MeshData& want = n == 0 ? points : many;
    REQUIRE(m.shaded());
    CHECK(m.streams == want.streams);
    CHECK(m.stream_indices == want.stream_indices);
    CHECK(m.draw_mode == want.draw_mode);
    CHECK(m.instances == want.instances);
    CHECK(m.shader_textures == want.shader_textures);
    REQUIRE(!m.parts.empty());
    CHECK(m.parts[0].draw_count == want.parts[0].draw_count);
    // Points framed where they are: three.js's (1, 2, 3) is Valtz's
    // (1, -3, 2).
    if (n == 0) {
      REQUIRE(m.vertices() == 2);
      CHECK(std::abs(m.positions[3] - 1) < 1e-6 &&
            std::abs(m.positions[4] + 3) < 1e-6 &&
            std::abs(m.positions[5] - 2) < 1e-6);
      CHECK(m.indices.empty());
    }
    // ... and its decoded copy, version 3.
    const auto vm = dir / std::format("n{}.vmesh", n);
    REQUIRE_OK(media::write_vmesh(m, vm));
    auto back = media::read_vmesh(vm);
    REQUIRE_OK(back);
    CHECK(back->streams == want.streams);
    CHECK(back->stream_indices == want.stream_indices);
    CHECK(back->draw_mode == want.draw_mode);
    CHECK(back->instances == want.instances);
    CHECK(back->shader_textures == want.shader_textures);
    CHECK(back->parts[0].draw_count == want.parts[0].draw_count);
    CHECK(back->indices == m.indices);
  }
  // A mesh with no streams: version 1 or 2, as before.
  media::MeshData plain = many;
  plain.streams.clear();
  plain.stream_indices.clear();
  REQUIRE_OK(media::write_vmesh(plain, dir / "plain.vmesh"));
  auto pb = media::read_vmesh(dir / "plain.vmesh");
  REQUIRE_OK(pb);
  CHECK(!pb->shaded());
}

TEST(scene, a_cameras_lens_and_a_lights_size_are_kept)
{
  // The start's lens is 50 mm on a 3:2 frame of 36 mm, a full-frame
  // camera: 36 x 24, 27 degrees high; the sensor across the frame's
  // longer side -- its height on a tall frame.
  Camera c;
  CHECK(std::abs(focal_length(c, 1.5) - 50) < 0.05);
  CHECK(std::abs(yfov_of_focal(50, 36, 1.5) -
                 2 * std::atan(12.0 / 50) * 180 / M_PI) < 1e-9);
  CHECK(std::abs(yfov_of_focal(50, 36, 2.0 / 3) - 39.598) < 0.01);
  CHECK(std::abs(yfov_of_focal(50, 36, 16.0 / 9) -
                 2 * std::atan(10.125 / 50) * 180 / M_PI) < 1e-9);
  auto cam = object("cam1", SceneObjectKind::Camera);
  cam.camera.sensor_width = 24;
  cam.camera.f_stop = 1.4;
  auto light = object("l1", SceneObjectKind::Light);
  light.light.type = "area";
  light.light.shape = "ellipse";
  light.light.size = 2;
  light.light.size_y = 0.5;
  auto sun = object("l2", SceneObjectKind::Light);
  sun.light.type = "sun";
  sun.light.angle = 2;
  Scene s;
  s.objects = {cam, light, sun};
  Json j = to_json(s);
  const Scene r = scene_from_json(j);
  CHECK(r.find("cam1")->camera.sensor_width == 24);
  CHECK(r.find("cam1")->camera.f_stop == 1.4);
  CHECK(r.find("l1")->light.type == "area");
  CHECK(r.find("l1")->light.shape == "ellipse");
  CHECK(r.find("l1")->light.size == 2);
  CHECK(r.find("l1")->light.size_y == 0.5);
  CHECK(r.find("l2")->light.angle == 2);
  j["objects"][0]["camera"]["yfov"] = 30.0;
  CHECK(scene_from_json(j).find("cam1")->camera.yfov == 30);
  // What is not known read as the start's.
  j["objects"][1]["light"]["type"] = "laser";
  j["objects"][1]["light"]["shape"] = "star";
  const Scene odd = scene_from_json(j);
  CHECK(odd.find("l1")->light.type == "point");
  CHECK(odd.find("l1")->light.shape == "square");
}
