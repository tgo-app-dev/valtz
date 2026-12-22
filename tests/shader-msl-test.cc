// A program's shaders made Metal's language (media/shader-msl.h, DESIGN
// §6c): GLSL as WebGL is given it -- three.js's ShaderMaterial, a node
// material's uniform blocks, an ES 1.00 RawShaderMaterial -- and a
// program's own MSL, each compiled by Metal.

#include "testing.h"

#include "valtz/media/shader-msl.h"

#include <algorithm>
#include <string>

using namespace valtz;

namespace {

// As three.js's WebGLProgram prefixes a ShaderMaterial (trimmed).
const char* kVertex = R"(#version 300 es
#define attribute in
#define varying out
#define texture2D texture
precision highp float;
precision highp int;
uniform mat4 modelMatrix;
uniform mat4 modelViewMatrix;
uniform mat4 projectionMatrix;
uniform mat4 viewMatrix;
uniform mat3 normalMatrix;
uniform vec3 cameraPosition;
uniform bool isOrthographic;
in vec3 position;
in vec3 normal;
in vec2 uv;
in float aScale;
uniform float time;
struct Ripple { vec3 color; float speed; };
uniform Ripple ripples[2];
uniform float weights[3];
varying vec2 vUv;
varying vec3 vColor;
void main() {
  vUv = uv;
  vec3 p = position;
  p.y += sin(p.x * 4.0 + time * ripples[1].speed) * 0.2 * weights[2];
  vColor = ripples[0].color * aScale;
  gl_PointSize = isOrthographic ? 2.0 : 4.0;
  gl_Position = projectionMatrix * modelViewMatrix * vec4(p, 1.0);
}
)";

const char* kFragment = R"(#version 300 es
#define varying in
layout(location = 0) out highp vec4 pc_fragColor;
#define gl_FragColor pc_fragColor
#define texture2D texture
precision highp float;
precision highp int;
uniform mat4 viewMatrix;
uniform vec3 cameraPosition;
uniform sampler2D map;
uniform vec3 tint;
varying vec2 vUv;
varying vec3 vColor;
void main() {
  gl_FragColor = vec4(texture2D(map, vUv).rgb * tint * vColor, 1.0);
}
)";

const media::ShaderMember*
member(const media::ShaderStage& s, std::string_view block,
       std::string_view name)
{
  for (const auto& b : s.buffers) {
    if (b.name != block) { continue; }
    for (const auto& m : b.members) {
      if (m.name == name) { return &m; }
    }
  }
  return nullptr;
}

}  // namespace

// Three.js's ShaderMaterial: its loose uniforms a block, laid out leaf by
// leaf as WebGL names them; its attributes by location; its texture; its
// point size; and Metal compiles both stages.
TEST(shader_msl, a_shader_material_is_made_msl)
{
  auto p = media::glsl_to_msl(kVertex, kFragment);
  REQUIRE_OK(p);
  CHECK(p->from == "glsl");
  CHECK(p->point_size);
  CHECK(p->vertex.entry == "valtz_vertex");
  CHECK(p->fragment.entry == "valtz_fragment");
  REQUIRE_OK(media::check_msl(*p));
  // GL's clip space made Metal's: z from -w to 0.
  CHECK(p->vertex.source.find("gl_Position.w) * 0.5") != std::string::npos);

  // Its attributes, those it reads.
  std::vector<std::string> names;
  for (const auto& i : p->inputs) { names.push_back(i.name); }
  CHECK(std::find(names.begin(), names.end(), "position") != names.end());
  CHECK(std::find(names.begin(), names.end(), "aScale") != names.end());
  for (const auto& i : p->inputs) {
    if (i.name == "uv") { CHECK(i.components == 2); }
    if (i.name == "aScale") { CHECK(i.components == 1 && i.type == "float"); }
  }

  const auto& v = p->vertex;
  REQUIRE(!v.buffers.empty());
  const auto* mv = member(v, media::kLooseBlock, "modelViewMatrix");
  REQUIRE(mv != nullptr);
  CHECK(mv->columns == 4 && mv->rows == 4 && mv->matrix_stride == 16);
  const auto* t = member(v, media::kLooseBlock, "time");
  REQUIRE(t != nullptr);
  CHECK(t->type == "float" && t->columns == 1 && t->rows == 1);
  // A struct array a leaf an element and field; a float array one leaf.
  const auto* r1 = member(v, media::kLooseBlock, "ripples[1].speed");
  const auto* r0 = member(v, media::kLooseBlock, "ripples[0].color");
  REQUIRE(r1 != nullptr && r0 != nullptr);
  CHECK(r0->rows == 3);
  CHECK(r1->offset > r0->offset);
  const auto* w = member(v, media::kLooseBlock, "weights");
  REQUIRE(w != nullptr);
  CHECK(w->count == 3 && w->array_stride >= 4);
  // Every leaf within the block.
  for (const auto& b : v.buffers) {
    for (const auto& m : b.members) { CHECK(m.offset < b.size); }
  }

  const auto& f = p->fragment;
  REQUIRE(f.textures.size() == 1);
  CHECK(f.textures[0].name == "map" && f.textures[0].index == 0);
  CHECK(member(f, media::kLooseBlock, "tint") != nullptr);

  // Kept and read back.
  auto back = media::msl_program_of(media::to_json(*p));
  REQUIRE_OK(back);
  CHECK(*back == *p);
}

// A node material as three's WebGL back end writes it: uniform blocks of
// its own, each its buffer, members by name.
TEST(shader_msl, a_node_materials_blocks_are_buffers)
{
  const char* vs = R"(#version 300 es
precision highp float;
layout( std140 ) uniform renderUniforms { mat4 nodeUniform0; };
layout( std140 ) uniform objectUniforms {
  mat4 nodeUniform1; float nodeUniform2; };
layout( location = 0 ) in vec3 position;
out float nodeVarying0;
void main() {
  nodeVarying0 = nodeUniform2;
  gl_Position = nodeUniform0 * nodeUniform1 * vec4(position, 1.0);
}
)";
  const char* fs = R"(#version 300 es
precision highp float;
in float nodeVarying0;
layout( location = 0 ) out vec4 fragColor;
void main() { fragColor = vec4(vec3(fract(nodeVarying0)), 1.0); }
)";
  auto p = media::glsl_to_msl(vs, fs);
  REQUIRE_OK(p);
  REQUIRE_OK(media::check_msl(*p));
  REQUIRE(p->vertex.buffers.size() == 2);
  const auto* m1 = member(p->vertex, "objectUniforms", "nodeUniform1");
  const auto* m2 = member(p->vertex, "objectUniforms", "nodeUniform2");
  REQUIRE(m1 != nullptr && m2 != nullptr);
  CHECK(m1->offset == 0 && m2->offset == 64);
  CHECK(member(p->vertex, "renderUniforms", "nodeUniform0") != nullptr);
  // Two buffers, two indices.
  CHECK(p->vertex.buffers[0].index != p->vertex.buffers[1].index);
}

// A RawShaderMaterial in GLSL ES 1.00: attribute, varying, texture2D,
// gl_FragColor read as 3.00's.
TEST(shader_msl, an_es100_raw_shader_is_read)
{
  // One says its version, the other none.
  const char* vs = R"(#version 100
precision mediump float;
uniform mat4 modelViewMatrix;
uniform mat4 projectionMatrix;
attribute vec3 position;
attribute vec4 color;
varying vec4 vColor;
void main() {
  vColor = color;
  gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.0);
}
)";
  const char* fs = R"(precision mediump float;
varying vec4 vColor;
uniform sampler2D map;
void main() { gl_FragColor = vColor * texture2D(map, vec2(0.5)); }
)";
  auto p = media::glsl_to_msl(vs, fs);
  REQUIRE_OK(p);
  REQUIRE_OK(media::check_msl(*p));
  CHECK(!p->point_size);
  bool color = false;
  for (const auto& i : p->inputs) {
    if (i.name == "color") { color = i.components == 4; }
  }
  CHECK(color);
}

// A shader that does not compile says where.
TEST(shader_msl, a_broken_shader_names_its_line)
{
  const char* vs = "#version 300 es\nin vec3 position;\nvoid main() {\n"
                   "  gl_Position = vec4(position, 1.0)\n}\n";
  auto p = media::glsl_to_msl(vs, kFragment);
  REQUIRE(!p);
  CHECK(p.error().message.find("vertex") != std::string::npos);
  CHECK(p.error().message.find(":5:") != std::string::npos ||
        p.error().message.find(":4:") != std::string::npos);
  CHECK(!media::glsl_to_msl("", kFragment));
}

// A program's own Metal: compiled after Valtz's header -- its frame's
// roles, its uniforms in Metal's alignment, its attributes, a texture's
// arguments.
TEST(shader_msl, a_programs_own_metal_is_given_its_header)
{
  const char* src = R"(
struct VOut { float4 position [[position]]; float2 uv;
              float size [[point_size]]; };
vertex VOut valtz_vertex(VALTZ_VERTEX_ARGS) {
  VOut o;
  float3 p = in.position;
  p.y += sin(frame.time + p.x) * u.amplitude;
  o.position = frame.projectionMatrix * frame.modelViewMatrix * float4(p, 1);
  o.uv = in.uv;
  o.size = 3;
  return o;
}
fragment float4 valtz_fragment(VOut in [[stage_in]], VALTZ_FRAGMENT_ARGS) {
  return float4(u.tint * map.sample(mapSampler, in.uv).rgb, 1);
}
)";
  const Json uniforms = {{"amplitude", 0.5},
                         {"tint", Json::array({1, 0.5, 0.2})},
                         {"spin", Json::array({1, 0, 0, 0, 1, 0, 0, 0, 1})},
                         {"map", "texture"}};
  auto p = media::msl_native(src, "", {{"position", 3}, {"uv", 2}},
                             uniforms);
  REQUIRE_OK(p);
  REQUIRE_OK(media::check_msl(*p));
  CHECK(p->from == "msl" && p->point_size);
  REQUIRE(p->vertex.buffers.size() == 2);
  const auto& fr = p->vertex.buffers[0];
  bool time = false, proj = false;
  for (const auto& m : fr.members) {
    if (m.name == "time") { time = m.role == media::kRoleTime; }
    if (m.name == "projectionMatrix") {
      proj = m.role == media::kRoleProjection && m.offset == 128;
    }
    CHECK(media::shader_role_known(m.role));
  }
  CHECK(time && proj);
  // Its points scaled as it says: the frame's last field.
  bool scale = false;
  for (const auto& m : fr.members) {
    if (m.name == "pointScale") {
      scale = m.role == media::kRolePointScale && m.offset == 464;
    }
  }
  CHECK(scale && fr.size == 480);
  // amplitude 0, spin (a 3 x 3) 16, tint (a float3) 64.
  const auto* amp = member(p->vertex, "ValtzUniforms", "amplitude");
  const auto* spin = member(p->vertex, "ValtzUniforms", "spin");
  const auto* tint = member(p->vertex, "ValtzUniforms", "tint");
  REQUIRE(amp && spin && tint);
  CHECK(amp->offset == 0 && spin->offset == 16 && tint->offset == 64);
  CHECK(p->vertex.buffers[1].size == 80);
  REQUIRE(p->fragment.textures.size() == 1);
  CHECK(p->fragment.textures[0].name == "map");
  CHECK(p->inputs.size() == 2 && p->inputs[1].name == "uv");

  // No such function: refused; Metal's error named.
  CHECK(!media::msl_native("vertex float4 f() { return 0; }", "", {},
                           Json::object()));
  auto broken = media::msl_native(
      "vertex float4 valtz_vertex(VALTZ_VERTEX_ARGS) { return nope; }\n"
      "fragment float4 valtz_fragment(VALTZ_FRAGMENT_ARGS) "
      "{ return 1; }", "", {{"position", 3}}, Json::object());
  REQUIRE_OK(broken);
  auto checked = media::check_msl(*broken);
  REQUIRE(!checked);
  CHECK(checked.error().message.find("nope") != std::string::npos);
}

// A node material's colour, linear (three's output pass makes it sRGB):
// its fragment encoded after its own main; one with no colour output
// refused by name.
TEST(shader_msl, a_linear_output_is_encoded_as_srgb)
{
  const char* vs = "#version 300 es\nin vec3 position;\n"
                   "void main() { gl_Position = vec4(position, 1.0); }\n";
  const char* fs = "#version 300 es\nprecision highp float;\n"
                   "layout( location = 0 ) out highp vec4 fragColor;\n"
                   "void main() { fragColor = vec4(0.5, 0.2, 0.0, 1.0); }\n";
  auto plain = media::glsl_to_msl(vs, fs, false);
  auto encoded = media::glsl_to_msl(vs, fs, true);
  REQUIRE_OK(plain);
  REQUIRE_OK(encoded);
  REQUIRE_OK(media::check_msl(*encoded));
  CHECK(plain->fragment.source.find("valtz_main") == std::string::npos);
  CHECK(encoded->fragment.source.find("valtz_main") != std::string::npos);
  CHECK(encoded->fragment.source.find("12.92") != std::string::npos);
  const char* none = "#version 300 es\nprecision highp float;\n"
                     "void main() { }\n";
  CHECK(!media::glsl_to_msl(vs, none, true));
}

// A point's size in the program's pixels, scaled to the viewport's: a
// vertex shader writing gl_PointSize multiplied by the role's uniform after
// its own main. And a function named as glslang names an extension's
// built-in (three's `average`) kept the program's own.
TEST(shader_msl, a_points_size_is_scaled_and_its_names_kept)
{
  const char* vs = "#version 300 es\nin vec3 position;\n"
                   "float average(const in vec3 v) {\n"
                   "  return dot(v, vec3(0.3333333));\n}\n"
                   "void main() {\n"
                   "  gl_PointSize = 4.0 + average(position);\n"
                   "  gl_Position = vec4(position, 1.0);\n}\n";
  const char* fs = "#version 300 es\nprecision highp float;\n"
                   "out vec4 c;\nvoid main() { c = vec4(1.0); }\n";
  auto p = media::glsl_to_msl(vs, fs);
  REQUIRE_OK(p);
  REQUIRE_OK(media::check_msl(*p));
  CHECK(p->point_size);
  const auto* scale = member(p->vertex, std::string(media::kLooseBlock),
                             std::string(media::kPointScale));
  REQUIRE(scale != nullptr);
  CHECK(scale->role == media::kRolePointScale);
  CHECK(media::shader_role_known(media::kRolePointScale));
  CHECK(p->vertex.source.find("valtz_average") != std::string::npos);
  // A shader writing none: no such uniform.
  const char* still = "#version 300 es\nin vec3 position;\n"
                      "void main() { gl_Position = vec4(position, 1.0); }\n";
  auto q = media::glsl_to_msl(still, fs);
  REQUIRE_OK(q);
  CHECK(member(q->vertex, std::string(media::kLooseBlock),
               std::string(media::kPointScale)) == nullptr);
}
