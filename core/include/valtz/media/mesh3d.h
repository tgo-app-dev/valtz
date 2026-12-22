// 3-D MESHES (DESIGN §6c): glTF read and written, primitives made, and
// the decoded copy the viewport maps into the GPU.
//
// A mesh asset is a glTF file -- a .glb, or a .gltf whose buffers and
// pictures are inside it or beside it -- kept as it came. Read, its mesh
// nodes are BAKED into one MeshData in the file's own frame (each node's
// matrix on its vertices, the file's Y up turned to Valtz's Z up), a
// part per glTF primitive with its material's base colour, metallic,
// roughness and base-colour picture (its bytes, PNG or JPEG, kept as they
// are), its vertices' colours where it has them (COLOR_0). Or ONE node's
// own mesh, placed as the file places it, its children not: what a
// scene object naming a node of the file draws (a program's scene keeps
// its meshes so, a node each: media/program-scene.h). Triangles only;
// Draco or meshopt compressed buffers are refused by name (not decoded
// here).
//
// The decoded copy, a ".vmesh" in the managed cache (keyed by the file's
// hash), is laid out for the GPU as it is: an interleaved vertex array
// (position, normal, uv: 8 floats), 32-bit indices, the parts, the
// pictures' bytes -- the app maps it, nothing parsed on its side. Layout
// in write_vmesh.
//
// VERTEX COLOURS: linear RGBA a vertex, multiplying the part's base
// colour (glTF's COLOR_0, three.js's `color` attribute) -- kept as 16-bit
// unsigned normalized numbers in the decoded copy.
#ifndef VALTZ_MEDIA_MESH3D_H
#define VALTZ_MEDIA_MESH3D_H

#include "valtz/base/result.h"
#include "valtz/media/scene.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace valtz::media {

struct MeshPart {
  std::uint32_t first = 0;   // its first index
  std::uint32_t count = 0;   // its indices (a multiple of 3)
  std::array<float, 4> base_color{0.8f, 0.8f, 0.8f, 1};
  float metallic = 0;
  float roughness = 0.5f;
  std::array<float, 3> emissive{0, 0, 0};
  bool double_sided = false;
  // Seen from INSIDE alone (three.js's BackSide: a sky dome, a room):
  // its outward faces not drawn. glTF has no such side: kept in its
  // material's extras ("valtz_side": "back").
  bool back_side = false;
  // Drawn over what is behind it: 0 opaque, 1 by its alpha (glTF's
  // alphaMode BLEND), 2 ADDED -- three.js's AdditiveBlending, a light's
  // beam or a glow -- kept in its material's extras ("valtz_blend":
  // "add").
  std::uint8_t blend = 0;
  // Its base-colour picture's bytes and type ("image/png", "image/jpeg"),
  // empty none.
  std::vector<std::uint8_t> texture;
  std::string               texture_mime;
  // A SHADED mesh's (below): what its program draws of the streams --
  // the first index (or vertex) and how many, as three.js drew its group.
  std::uint32_t draw_first = 0;
  std::uint32_t draw_count = 0;
};

// A SHADED mesh -- one a program's shader draws (media/shader-msl.h,
// DESIGN §6c) -- keeps its attributes RAW, as the program gave them to
// three.js: in three.js's frame, a stream a name ("position", "uv",
// "aSeed", "instanceMatrix"), float32, `size` a vertex -- or an instance,
// `instanced`. Its triangles in Valtz's frame are what it is framed,
// picked and exported by.
struct MeshStream {
  std::string        name;
  int                size = 3;
  bool               instanced = false;
  std::vector<float> data;
  bool operator==(const MeshStream&) const = default;
};
// A picture its shader samples, by its capture's id, and how (WebGL's
// enums: wrap s, wrap t, min filter, mag filter). A PNG (a 2-D picture,
// decoded by the viewport), or raw pixels -- rgba8, rgba16f, rgba32f,
// `width` x `height`, its faces one after another: a cube's six, +x -x
// +y -y +z -z as WebGL numbers them -- what a program drew into a render
// target, a data texture (a skeleton's bones: floats), a cube. Rows as
// WebGL's: the first is t = 0.
struct MeshShaderTexture {
  std::vector<std::uint8_t> bytes;
  std::string format = "png";      // png | rgba8 | rgba16f | rgba32f
  std::uint32_t width = 0, height = 0, faces = 1;
  // Stored sRGB-encoded (WebGL's SRGB8_ALPHA8): sampled linear.
  bool srgb = false;
  std::array<std::uint32_t, 4> sampling{0x2901, 0x2901, 0x2601, 0x2601};
  bool cube() const { return faces == 6; }
  // A raw format's bytes a pixel (0: a PNG, or no format known).
  static std::size_t pixel_bytes(const std::string& format);
  // Its bytes as long as its format and size say (a PNG: any).
  bool whole() const;
  bool operator==(const MeshShaderTexture&) const = default;
};

struct MeshData {
  std::vector<float>         positions;  // x y z a vertex
  std::vector<float>         normals;    // as many as positions
  std::vector<float>         uvs;        // u v a vertex
  // r g b a a vertex, linear; empty: none (white).
  std::vector<float>         colors;
  std::vector<std::uint32_t> indices;    // triangles
  std::vector<MeshPart>      parts;
  // Shaded (above): its streams, their indices as three.js's (none: in
  // order), what they make -- triangles | points | lines | line_strip |
  // line_loop -- its instances (0 none), its pictures.
  std::vector<MeshStream>    streams;
  std::vector<std::uint32_t> stream_indices;
  std::string                draw_mode = "triangles";
  std::uint32_t              instances = 0;
  std::map<std::string, MeshShaderTexture> shader_textures;
  bool shaded() const { return !streams.empty(); }

  std::size_t vertices() const { return positions.size() / 3; }
  std::size_t triangles() const { return indices.size() / 3; }
  Bounds bounds() const;
  // Smooth normals where it has none (each vertex the area-weighted sum
  // of its faces').
  void compute_normals();
  // Every triangle its own three vertices, its face's normal on each:
  // drawn faceted (three.js's flatShading).
  void make_flat();
  bool has_colors() const { return colors.size() == vertices() * 4 &&
                                   !colors.empty(); }
  // `other` after its vertices, its parts' indices moved on.
  void append(const MeshData& other, const Mat4& place);
};

// What a glTF file holds, read.
struct GltfInfo {
  std::size_t vertices = 0, triangles = 0, parts = 0, nodes = 0;
  std::size_t cameras = 0, lights = 0, animations = 0;
  Bounds      bounds;   // in Valtz's frame (Z up)
};

// The file read, its mesh nodes baked (above) -- or, `node` 0 or more,
// that node's own mesh alone (its children left out), placed where the
// file places it; a node with no mesh: an error.
Result<MeshData> read_gltf(const std::filesystem::path&,
                           GltfInfo* info = nullptr, int node = -1);
// Every node's own mesh, read at once (by its node's index): a file of
// many nodes decoded in one read, not one read a node.
Result<std::map<int, MeshData>> read_gltf_nodes(
    const std::filesystem::path&);
// A glTF file, told from its first bytes or its extension.
bool is_gltf_file(const std::filesystem::path&);

// A primitive made into triangles about its own origin (scene.h).
MeshData tessellate(const Primitive&);

// The decoded copy (above): "VMSH", version 1 -- 2 with vertex colours --
// then u32 parts, vertices, indices, f32 bounds (lo xyz, hi xyz), u32
// the colours' offset (0 none; version 1: 0); a part each: u32 first,
// count, texture offset, texture length, texture type (0 none, 1 PNG, 2
// JPEG), flags (1 double-sided, 2 back side, 4 / 8 its blend's two bits),
// f32 base colour (4), metallic,
// roughness, emissive (3) -- 64 bytes; then the vertices (8 f32 each) at
// a 16-byte boundary, the indices, the pictures, and -- version 2 -- the
// colours at a 16-byte boundary, 4 u16 (unsigned normalized) a vertex.
// Version 3, a shaded mesh: its colours' place as version 2's (0 none),
// then at a 16-byte boundary its STREAMS -- "VSTR", u32 streams, mode (0
// points, 1 lines, 2 line loop, 3 line strip, 4 triangles), instances,
// stream indices, their offset, textures, their table's offset, parts;
// each part's draw first and count (u32 pairs); each stream 48 bytes (a
// 32-byte name, u32 size, instanced, values, offset); each texture 72
// (a 32-byte id, u32 wrap s, wrap t, min, mag, offset, length, format --
// 0 PNG, 1 rgba8, 2 rgba16f, 3 rgba32f; 0x100 sRGB -- width, height,
// faces) -- and
// the data, each at a 16-byte boundary; the file's last 8 bytes the
// block's offset and "VST4" (a "VST3" before it: its textures 56 bytes,
// PNGs alone, read as ever).

Status write_vmesh(const MeshData&, const std::filesystem::path&);
Result<MeshData> read_vmesh(const std::filesystem::path&);

// A scene's objects written as ONE glTF binary file: each mesh, primitive
// and its material, each camera and light (KHR_lights_punctual), the tree
// as nodes in glTF's frame (Y up), and -- animated -- its transforms
// sampled at every frame from the first key to the last as LINEAR
// channels. `meshes` gives each mesh object's MeshData by its id (its
// asset read); Gaussians are not glTF's (a PLY's) and left out, counted.
struct GlbExport {
  std::size_t nodes = 0, meshes = 0, cameras = 0, lights = 0;
  std::size_t left_out = 0;   // objects glTF has no place for
  std::size_t frames = 0;     // sampled, animated
};
Result<GlbExport> write_scene_glb(
    const Scene&, const std::map<std::string, MeshData>& meshes,
    double fps, const std::filesystem::path&);

// A glTF binary file TURNED about its up axis by `degrees` (counter-
// clockwise seen from above), in place: its scene's roots put under one
// node carrying the turn, every other byte -- buffers, pictures, the
// animations of the nodes under it -- kept. How a model whose front is
// not Valtz's (Pixal3D's, facing +Y) is made to face the viewport's -Y
// as it lands (DESIGN §6c).
Status turn_glb_about_up(const std::filesystem::path&, double degrees);

// glTF's frame and Valtz's: a point in glTF's (Y up) in Valtz's (Z up).
Mat4 gltf_to_valtz();
Mat4 valtz_to_gltf();

}  // namespace valtz::media

#endif
