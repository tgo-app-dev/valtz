// A PROGRAM'S 3-D SCENE (DESIGN §4t, §6c): what a three.js program built,
// made Valtz's own -- the scene IR (media/scene.h) and its meshes -- so
// the viewport draws it natively, three.js never run again.
//
// HOW IT IS TAKEN. valtz-procedural runs the program as it draws any
// other, but in SCENE mode a module loaded before it INTERCEPTS three.js:
// WebGLRenderer's (and WebGPURenderer's) render() notes the scene and
// camera it is handed -- the largest scene a frame, its last camera --
// and draws nothing, but on the few frames a look is taken;
// `valtz.scene(scene, camera)` names them where a program renders none.
// After each frame the page walks that scene: every object's WORLD
// matrix (sent only when it changed), its visibility; the first time an
// object is seen, what it is -- a mesh's geometry and materials, a
// camera's lens, a light. Then each geometry's arrays, each texture's
// picture. All of it, three.js's frame (Y up) and words, is a CAPTURE:
// a folder of capture.json and binary files (layout in the .cc), which
// this reads.
//
// WHAT IT BECOMES.
// - The tree kept: a group, a mesh, a camera and a light each an object,
//   its place in its parent's frame, turned from three.js's Y up to
//   Valtz's Z up (each matrix conjugated by the -90 degree turn about X;
//   a camera's or light's own frame kept: both look down their -Z).
//   A directional or spot light is aimed at its target.
// - Moving: a key at every frame its place is not on the line through
//   the frames either side (so the keys replay the frames exactly), the
//   Euler angles kept continuous. Shown at some frames and not others: its
//   scale 0, held, where it is hidden.
// - A three.js PRIMITIVE Valtz has -- a cube (BoxGeometry of equal sides),
//   a whole sphere, cylinder, cone, capsule -- a Valtz primitive: its
//   numbers editable. Every other geometry a NODE of the scene's mesh
//   file, the object naming it (SceneObject::source_node): triangles,
//   normals (faceted where its material is flatShading), uvs (its map's
//   offset, repeat and flip applied), vertex colours where a material
//   reads them, a part a material group; an InstancedMesh's instances
//   baked into its node, each in its colour.
// - MATERIALS: each three.js material a scene material (base colour,
//   metallic, roughness, emission), named on the object where one plain
//   material colours it all; its picture kept in the mesh file's part.
// - SHADED objects -- a ShaderMaterial, a raw one, a node material with
//   nodes of its own (TSL), one changed by onBeforeCompile, a
//   valtz.metal one; Points and Lines -- are drawn by THEIR PROGRAMS
//   (media/shader-msl.h): the GLSL WebGL compiled for them made Metal
//   (TSL's on three's WebGL 2 back end), its node their attributes raw
//   (mesh3d.h's streams), the object's "shading" each part's program
//   material and its uniforms' values at each frame three.js drew it;
//   those matching the camera's or the object's matrices are ROLES, the
//   viewport's own. One that will not translate is drawn by its colour,
//   said.
// - Cameras (perspective, orthographic), point, spot and directional
//   lights (candela to watts as Blender's glTF exporter's inverse); the
//   camera it rendered through the scene's camera; a background colour.
//   What a shader samples is kept as it was at each frame: a picture, a
//   data texture (a skeleton's bones), a cube, what the program drew into
//   a render target (read back as it is sampled) -- so a skinned mesh's
//   shader moves its vertices as three.js did.
// - LEFT OUT, said in `notes`: sprites, ambient and hemisphere lights, a
//   skinned or morphing mesh's motion where no shader draws it (its rest
//   shape kept), a texture's video.
#ifndef VALTZ_MEDIA_PROGRAM_SCENE_H
#define VALTZ_MEDIA_PROGRAM_SCENE_H

#include "valtz/base/result.h"
#include "valtz/media/mesh3d.h"
#include "valtz/media/scene.h"

#include <filesystem>
#include <string>
#include <vector>

namespace valtz::media {

struct ProgramScene {
  // Its objects; a mesh's `source` is left "" (the scene's own mesh file,
  // set by whoever keeps it), its `source_node` the node in `nodes`.
  Scene                    scene;
  // The mesh file's nodes, in order: each in its object's own frame
  // (Valtz's axes).
  std::vector<MeshData>    nodes;
  // What was left out or made approximately, in words.
  std::vector<std::string> notes;
  std::size_t objects = 0, primitives = 0, cameras = 0, lights = 0;
  std::size_t left_out = 0;   // objects of kinds Valtz has no place for
  std::size_t frames = 0;     // sampled
  std::size_t triangles = 0;  // of the nodes
};

// The capture in `dir` made a scene.
Result<ProgramScene> read_program_scene(const std::filesystem::path& dir);

// The nodes written as one glTF binary file, node n the n-th, each at
// the file's root, placed nowhere (Valtz's frame turned to glTF's).
Status write_mesh_nodes(const std::vector<MeshData>& nodes,
                        const std::filesystem::path& out);

}  // namespace valtz::media

#endif
