// A 3-D SCENE (DESIGN §6c): the IR a 3-D composition holds -- Valtz's
// own, the one the viewport draws and every exporter, importer and
// generator speaks.
//
// WHY ITS OWN IR. glTF, a 3DGS PLY and three.js each hold part of a scene
// (glTF meshes and cameras, no splats; PLY splats alone; three.js a
// programming interface with materials as shader code). The scene keeps
// what all of them name -- a tree of objects with transforms, kept as a
// Blender user edits them -- and points at the heavy data (a mesh's
// vertices, a cloud's Gaussians) by ASSET: imported or generated files in
// the blob store, never in the record (DESIGN §1: media never in LMDB).
// What the viewport reads is a decoded copy of those files in the managed
// cache (media/scene-cache.h), mapped straight into the GPU.
//
// Axes as Blender's: right-handed, Z UP, a camera looking down its -Z with
// +Y up in its own frame. glTF (Y up) and three.js (Y up) are turned on
// the way in and out (a -90 degree turn about X).
//
// OBJECTS: a group (nothing of its own: a parent), a MESH (an asset of
// kind Mesh, a glTF file), GAUSSIANS (an asset of kind Gaussians, a 3DGS
// PLY), a PRIMITIVE (a cube, cylinder, capsule, cone or sphere, made from
// its numbers), a CAMERA, a LIGHT. Each has a transform -- translation,
// rotation as Euler XYZ degrees (Blender's default: what a person types
// and keys), scale -- relative to its parent, and keyed: a track of
// keyframes over the composition's frames (media/keyframes.h's Keyed, so
// hold / linear / spline as a layer's look). An object's other numbers
// (a camera's angle, a light's power) are not keyed yet.
//
// MATERIALS: a physically based core (glTF's metallic-roughness: a base
// colour and its texture, metallic, roughness, emission) and -- a
// program's shaders (media/shader-msl.h) -- a PROGRAM: {"language" (glsl
// | tsl | msl), "vertex", "fragment" (as given), "compiled" (its Metal,
// shader-msl.h's JSON), "state" (blend, depth, side), "uniforms" (a
// ShaderMaterial's own)}. The viewport draws an object's part by its
// program where the object's "shading" names it, else by the core.
//
// Everything a reader does not know -- an object's, a material's, the
// scene's -- is kept in `rest` and written back.
#ifndef VALTZ_MEDIA_SCENE_H
#define VALTZ_MEDIA_SCENE_H

#include "valtz/base/json.h"
#include "valtz/media/keyframes.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace valtz::media {

struct Vec3 {
  double x = 0, y = 0, z = 0;
  bool operator==(const Vec3&) const = default;
};

// Column-major 4 x 4, as Metal and glTF lay one out.
using Mat4 = std::array<double, 16>;
Mat4 mat4_identity();
Mat4 mat4_mul(const Mat4& a, const Mat4& b);
Vec3 mat4_point(const Mat4& m, const Vec3& p);

// An object's place relative to its parent: scaled, then turned (X, then
// Y, then Z, about the parent's axes -- Blender's XYZ Euler), then moved.
struct Transform {
  Vec3 t;
  Vec3 r;            // degrees
  Vec3 s{1, 1, 1};

  bool identity() const { return *this == Transform{}; }
  bool operator==(const Transform&) const = default;
};
Mat4 matrix(const Transform&);
// A matrix of no shear taken apart (glTF's nodes, an import's).
Transform transform_of(const Mat4&);
Transform lerp(const Transform& a, const Transform& b, double t);
Transform spline(const Transform& p, const Transform& a, const Transform& b,
                 const Transform& n, const SplineSpan&);

enum class SceneObjectKind : std::uint8_t {
  Group, Mesh, Gaussians, Primitive, Camera, Light,
};
const char* to_str(SceneObjectKind);
SceneObjectKind scene_object_kind_from_str(const std::string&);  // Group

// A primitive's shape and numbers, in metres, about its own origin -- its
// middle; a cylinder, capsule and cone stand along Z.
struct Primitive {
  std::string shape = "cube";   // cube | cylinder | capsule | cone | sphere
  double      size = 2;         // a cube's edge
  double      radius = 1;
  double      height = 2;       // a cylinder's, capsule's, cone's
  int         segments = 32;    // round the axis
  int         rings = 16;       // a sphere's, a capsule's caps'
  bool operator==(const Primitive&) const = default;
};
// The primitives Insert offers, in its order.
const std::vector<std::string>& primitive_shapes();

struct Camera {
  bool   ortho = false;
  double yfov = 39.6;       // degrees (Blender's 50 mm on its 36 mm sensor)
  double ortho_height = 6;  // the view's height, ortho
  double znear = 0.1;
  double zfar = 1000;
  bool operator==(const Camera&) const = default;
};

struct Light {
  std::string           type = "point";  // point | sun | spot
  std::array<double, 3> color{1, 1, 1};
  double                power = 1000;    // watts (point, spot); sun: W/m²
  double                spot_angle = 45; // degrees, the cone's whole angle
  double                spot_blend = 0.15;
  bool operator==(const Light&) const = default;
};

struct Material {
  std::string           id;
  std::string           name;
  std::array<double, 4> base_color{0.8, 0.8, 0.8, 1};
  double                metallic = 0;
  double                roughness = 0.5;
  std::array<double, 3> emissive{0, 0, 0};
  // A picture asset (its texture), "" none.
  std::string           base_color_texture;
  bool                  double_sided = false;
  // A shader program (above), its Metal compiled; null none.
  Json                  program;
  Json                  rest = Json::object();
};

struct SceneObject {
  std::string     id;
  std::string     name;
  std::string     parent;   // "" the scene's root
  SceneObjectKind kind = SceneObjectKind::Group;
  bool            visible = true;
  // Where it is, keyed over the composition's frames: one key at frame 0
  // a still place; none the identity. KEYED once a key is inserted (as
  // Blender's I): its moves then key the frame they are made at; not
  // keyed, a move is its one place.
  Keyed<Transform> transform;
  bool             keyed = false;
  // A mesh's or a cloud's asset (an AssetId's text); a mesh's node in it,
  // -1 all of it.
  std::string     source;
  int             source_node = -1;
  Primitive       primitive;
  Camera          camera;
  Light           light;
  std::string     material;   // a Material's id, "" the default
  Json            rest = Json::object();

  Transform at(double frame) const;
};

struct Scene {
  std::vector<SceneObject> objects;    // parents before their children
  std::vector<Material>    materials;
  std::string              active_camera;  // an object's id, "" none
  std::array<double, 3>    background{0.05, 0.05, 0.05};
  Json                     rest = Json::object();

  const SceneObject* find(const std::string& id) const;
  SceneObject* find(const std::string& id);
  const Material* material(const std::string& id) const;
  // Its place in the world at `frame`: its parents' matrices on its own.
  Mat4 world(const std::string& id, double frame) const;
  // Any object keyed at two frames or more (its scrubber shown).
  bool animated() const;
  // The last frame any key is at (0 none).
  std::int64_t last_key() const;
  // Its children, in order.
  std::vector<std::string> children(const std::string& id) const;
  // Parents before children, every object once, a parent that is gone
  // read as the root (a tree read from outside put right).
  void tidy();
};

Json to_json(const Scene&);
Scene scene_from_json(const Json&);

// An id for a new object of the scene: "<prefix><n>", unused.
std::string new_object_id(const Scene&, const std::string& prefix);
// A name for a new object: "Cube", then "Cube.001" ... as Blender names.
std::string new_object_name(const Scene&, const std::string& base);

// The objects' bounds in the world at `frame`, from what each is: a
// primitive's own, a camera or a light a point, a mesh's or a cloud's
// `bounds` given by the caller (its asset's, read from its file: min and
// max in its own frame) -- nothing given, a point. Empty: no object.
struct Bounds {
  Vec3 lo, hi;
  bool empty = true;
  void add(const Vec3&);
};
Bounds primitive_bounds(const Primitive&);

}  // namespace valtz::media

#endif
