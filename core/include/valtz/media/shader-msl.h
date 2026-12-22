// A program's SHADERS made Metal's own language (DESIGN §6c "A program's
// shaders"), for the 3-D viewport to draw a material three.js described
// as code -- a vertex animation, particles, a sky -- as the program drew
// it.
//
// WHY ONE BACK END. A three.js program's shaders come in three forms:
// GLSL (ShaderMaterial, RawShaderMaterial, a built-in material changed by
// onBeforeCompile, Points and Lines), TSL (three's node materials: in
// scene mode its WebGPURenderer runs on three's own WebGL 2 back end,
// which writes the nodes out as GLSL) and Metal itself (`valtz.metal`).
// What WebGL compiles is taken at WebGL -- GLSL ES 3.00 with three.js's
// prefixes and chunks already expanded -- so the first two are one
// language here: glslang makes it SPIR-V (Vulkan's rules relaxed, so
// loose uniforms are packed into a block of their own) and SPIRV-Cross
// writes it as MSL, its clip space GL's (z from -1, made Metal's 0 by
// SPIRV-Cross's fix-up). A program's own MSL is compiled against a header
// Valtz writes for it (msl_native).
//
// THE INTERFACE. Each stage is a source of its own (each declares its own
// structs), its entry `valtz_vertex` or `valtz_fragment`. Its uniforms
// are BUFFERS -- the stage's own indices from 0, a block each (the loose
// uniforms the block named kLooseBlock) -- laid out as `members` say:
// each a leaf named as WebGL names it ("time", "lights[1].color"), its
// offset, type, shape and array. Its textures and samplers are numbered
// from 0 as well; its vertex inputs are attributes by location, their
// buffers the viewport's from kFirstStream. A member may have a ROLE (the
// object's model matrix, the camera's projection: kRole*) -- the
// viewport's own camera given in three.js's frame -- else its value is
// the program's, as captured at each frame.
#ifndef VALTZ_MEDIA_SHADER_MSL_H
#define VALTZ_MEDIA_SHADER_MSL_H

#include "valtz/base/json.h"
#include "valtz/base/result.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace valtz::media {

// The block glslang packs a stage's loose uniforms into.
inline constexpr std::string_view kLooseBlock = "valtz_loose";
// The first buffer index a vertex stream is bound at (uniform buffers
// below it).
inline constexpr int kFirstStream = 16;
// At most that many uniform blocks a stage.
inline constexpr int kMostBlocks = kFirstStream - 1;

// Roles the viewport fills in itself, in three.js's frame (Y up): the
// object's world matrix, the camera's view (its world's inverse), its
// projection (GL's clip space), model-view, the normal matrix (model-view's
// inverse transpose, 3 x 3), the camera's position and its world matrix,
// the projection's inverse, near and far, orthographic or not, the
// scene's time in seconds.
inline constexpr std::string_view kRoleModel = "model";
inline constexpr std::string_view kRoleView = "view";
inline constexpr std::string_view kRoleProjection = "projection";
inline constexpr std::string_view kRoleModelView = "modelView";
inline constexpr std::string_view kRoleNormal = "normal";
inline constexpr std::string_view kRoleModelNormal = "modelNormal";
inline constexpr std::string_view kRoleCameraPosition = "cameraPosition";
inline constexpr std::string_view kRoleViewInverse = "viewInverse";
inline constexpr std::string_view kRoleProjectionInverse =
    "projectionInverse";
inline constexpr std::string_view kRoleNear = "near";
inline constexpr std::string_view kRoleFar = "far";
inline constexpr std::string_view kRoleOrthographic = "orthographic";
inline constexpr std::string_view kRoleTime = "time";
// The viewport's pixels a pixel of the program's (its drawable's height
// over the height three.js drew it at): a point's size is a vertex
// shader's in pixels, so a translated one's gl_PointSize is scaled by it
// (`valtz_point_scale`) -- the points as large on the viewport's picture
// as on the program's.
inline constexpr std::string_view kRolePointScale = "pointScale";
inline constexpr std::string_view kPointScale = "valtz_point_scale";
// Every role, for a check.
bool shader_role_known(std::string_view);

// One leaf of a uniform buffer.
struct ShaderMember {
  std::string   name;          // as WebGL names it
  std::uint32_t offset = 0;    // bytes from the buffer's start
  std::string   type = "float"; // float | int | uint | bool
  int           columns = 1;   // a matrix's columns, else 1
  int           rows = 1;      // a vector's components; a matrix's rows
  std::uint32_t matrix_stride = 0;  // bytes column to column
  int           count = 1;     // an array's length (1 none)
  std::uint32_t array_stride = 0;
  std::string   role;          // kRole*, "" the program's value
  bool operator==(const ShaderMember&) const = default;
};

struct ShaderBuffer {
  std::string               name;   // the block's (kLooseBlock: loose)
  int                       index = 0;   // [[buffer(n)]] in its stage
  std::uint32_t             size = 0;    // bytes
  std::vector<ShaderMember> members;
  bool operator==(const ShaderBuffer&) const = default;
};

struct ShaderTexture {
  std::string name;              // the sampler uniform's
  int         index = 0;         // [[texture(n)]] and [[sampler(n)]]
  std::string kind = "2d";       // 2d | cube | 3d | 2darray
  bool operator==(const ShaderTexture&) const = default;
};

struct ShaderInput {
  std::string name;              // the attribute's ("position", "aOffset")
  int         location = 0;      // [[attribute(n)]]
  std::string type = "float";    // float | int | uint
  int         components = 1;    // 1-4; a matrix's columns x rows
  int         columns = 1;       // a mat4 attribute: four locations
  bool operator==(const ShaderInput&) const = default;
};

struct ShaderStage {
  std::string                source;   // MSL
  std::string                entry;    // valtz_vertex | valtz_fragment
  std::vector<ShaderBuffer>  buffers;
  std::vector<ShaderTexture> textures;
  bool operator==(const ShaderStage&) const = default;
};

struct MslProgram {
  std::string              from;      // glsl | msl
  ShaderStage              vertex;
  ShaderStage              fragment;
  std::vector<ShaderInput> inputs;    // the vertex stage's
  bool                     point_size = false;  // writes gl_PointSize
  bool operator==(const MslProgram&) const = default;
};

// GLSL ES (a vertex and a fragment shader, as WebGL was given them) to
// MSL. Fails naming the first error and its line. `encode_srgb`: its
// fragment's colour is linear -- WebGPURenderer's, made sRGB by three's
// output pass, which the viewport has not -- encoded as that pass does.
Result<MslProgram> glsl_to_msl(std::string_view vertex,
                               std::string_view fragment,
                               bool encode_srgb = false);

// A program's own MSL. `inputs` its geometry's attributes (name,
// components); `uniforms` its material's, name -> a sample value (a
// number, a bool, an array of 2-4 numbers, 9 or 16 for a matrix, or the
// string "texture"). Valtz writes the header the sources are compiled
// after -- ValtzFrame (buffer 0: the roles), ValtzUniforms (buffer 1: the
// uniforms in the order given, Metal's alignment), ValtzVertexIn (the
// attributes, by location in the order given), a texture and sampler a
// texture uniform -- and the program's functions are `valtz_vertex` and
// `valtz_fragment`. The header alone: msl_native_header.
struct NativeAttribute {
  std::string name;
  int         components = 3;
};
Result<MslProgram> msl_native(std::string_view vertex,
                              std::string_view fragment,
                              const std::vector<NativeAttribute>& inputs,
                              const Json& uniforms);
std::string msl_native_header(const std::vector<NativeAttribute>& inputs,
                              const Json& uniforms);

// Metal compiles both stages here (the GPU's compiler): what a viewport
// would. Fails naming the stage and the compiler's first error.
Status check_msl(const MslProgram&);

Json to_json(const MslProgram&);
Result<MslProgram> msl_program_of(const Json&);

}  // namespace valtz::media

#endif
