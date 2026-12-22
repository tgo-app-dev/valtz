// A program's shaders made MSL (shader-msl.h).

#include "valtz/media/shader-msl.h"

#include <SPIRV/GlslangToSpv.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <spirv_msl.hpp>

#include <algorithm>
#include <cctype>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <regex>

namespace valtz::media {

namespace {

namespace sc = spirv_cross;

Error
bad(std::string why)
{
  return make_error(Code::InvalidArgument, "a shader: " + std::move(why));
}

// glslang's state, once a process (it is not torn down: a viewport's
// later translations share it).
void
start_glslang()
{
  static std::once_flag once;
  std::call_once(once, [] { glslang::InitializeProcess(); });
}

// WebGL's GLSL as Vulkan's rules read it: ES 3.00 made 3.10 (the least
// Vulkan takes, a superset of it); ES 1.00 -- a RawShaderMaterial without
// its glslVersion -- given 3.00's words for its own (attribute, varying,
// texture2D, gl_FragColor) by macros ahead of its text. A fragment stage
// gets a default precision, which ES 1.00's may lack.
std::string
prepared(std::string_view src, bool vertex)
{
  std::string s(src);
  std::string version = "#version 310 es\n";
  bool es100 = true;
  // Its #version line, taken out (it must come first; ours does).
  if (auto at = s.find("#version"); at != std::string::npos) {
    const auto before = s.find_first_not_of(" \t\r\n");
    if (before == at) {
      auto end = s.find('\n', at);
      if (end == std::string::npos) { end = s.size(); }
      const std::string line = s.substr(at, end - at);
      es100 = line.find("300") == std::string::npos &&
              line.find("310") == std::string::npos &&
              line.find("320") == std::string::npos;
      s.replace(at, end - at, "");
    }
  }
  // Names glslang declares built in for extensions a program never asks
  // for (GL_INTEL_shader_integer_functions2), which ES refuses a program
  // of its own -- three's `average`: its own, renamed.
  static const std::regex taken(
      R"(\b(average|averageRounded|addSaturate|subtractSaturate|)"
      R"(absoluteDifference|multiply32x16|countLeadingZeros|)"
      R"(countTrailingZeros)\b)");
  s = std::regex_replace(s, taken, "valtz_$1");
  std::string head = version;
  if (!vertex) {
    head += "precision highp float;\nprecision highp int;\n";
  }
  if (es100) {
    if (vertex) {
      head += "#define attribute in\n#define varying out\n";
    } else {
      head += "#define varying in\n"
              "layout(location = 0) out highp vec4 valtz_FragColor;\n"
              "#define gl_FragColor valtz_FragColor\n";
    }
    head += "#define texture2D texture\n#define textureCube texture\n"
            "#define texture2DLodEXT textureLod\n"
            "#define textureCubeLodEXT textureLod\n";
  }
  // The line numbers an error names: the program's own.
  head += "#line 1\n";
  return head + s;
}

// A fragment shader whose colour is linear, its output encoded as sRGB
// after its own main has run (three's output pass: sRGBTransferOETF).
Result<std::string>
srgb_encoded(const std::string& fs)
{
  static const std::regex out_re(
      R"(layout\s*\(\s*location\s*=\s*0\s*\)\s*out\s+)"
      R"((?:(?:high|medium|low)p\s+)?vec4\s+(\w+)\s*;)");
  std::smatch m;
  if (!std::regex_search(fs, m, out_re)) {
    return bad("its fragment shader's colour output was not found");
  }
  const std::string out = m[1].str();
  static const std::regex main_re(
      R"(\bvoid\s+main\s*\(\s*(void)?\s*\))");
  if (!std::regex_search(fs, main_re)) {
    return bad("its fragment shader has no main");
  }
  std::string s = std::regex_replace(fs, main_re, "void valtz_main()");
  s += "\nvoid main() {\n  valtz_main();\n  vec3 c = max(" + out +
       ".rgb, vec3(0.0));\n  " + out +
       ".rgb = mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, "
       "step(vec3(0.0031308), c));\n}\n";
  return s;
}

std::string
basetype(const sc::SPIRType& t)
{
  switch (t.basetype) {
    case sc::SPIRType::Int: return "int";
    case sc::SPIRType::UInt: return "uint";
    case sc::SPIRType::Boolean: return "bool";
    default: return "float";
  }
}

int
array_count(const sc::SPIRType& t)
{
  int n = 1;
  for (auto d : t.array) { n *= std::max<int>(1, static_cast<int>(d)); }
  return n;
}

// A block's members as leaves, named as WebGL names them: a struct's
// fields after a dot, an array of structs a leaf an element and field.
void
leaves(const sc::CompilerMSL& c, const sc::SPIRType& block,
       const std::string& prefix, std::uint32_t base,
       std::vector<ShaderMember>& out)
{
  for (std::uint32_t i = 0; i < block.member_types.size(); i++) {
    const auto& t = c.get_type(block.member_types[i]);
    const std::string name = prefix + c.get_member_name(block.self, i);
    const std::uint32_t at = base + c.type_struct_member_offset(block, i);
    if (t.basetype == sc::SPIRType::Struct) {
      const int n = array_count(t);
      const std::uint32_t stride =
          t.array.empty() ? 0 : c.type_struct_member_array_stride(block, i);
      for (int k = 0; k < n; k++) {
        const std::string pre =
            t.array.empty() ? name + "." : std::format("{}[{}].", name, k);
        leaves(c, c.get_type(t.self), pre,
               at + static_cast<std::uint32_t>(k) * stride, out);
      }
      continue;
    }
    ShaderMember m;
    m.name = name;
    m.offset = at;
    m.type = basetype(t);
    m.columns = static_cast<int>(t.columns);
    m.rows = static_cast<int>(t.vecsize);
    if (t.columns > 1) {
      m.matrix_stride = c.type_struct_member_matrix_stride(block, i);
    }
    if (!t.array.empty()) {
      m.count = array_count(t);
      m.array_stride = c.type_struct_member_array_stride(block, i);
    }
    out.push_back(std::move(m));
  }
}

std::string
texture_kind(const sc::SPIRType& t)
{
  switch (t.image.dim) {
    case spv::DimCube: return "cube";
    case spv::Dim3D: return "3d";
    default: return t.image.arrayed ? "2darray" : "2d";
  }
}

// One stage's SPIR-V written as MSL, its resources numbered from 0.
Result<ShaderStage>
stage_msl(std::vector<std::uint32_t> words, bool vertex,
          std::vector<ShaderInput>* inputs, bool* point_size)
{
  try {
    sc::CompilerMSL c(std::move(words));
    const auto model =
        vertex ? spv::ExecutionModelVertex : spv::ExecutionModelFragment;
    auto o = c.get_msl_options();
    o.platform = sc::CompilerMSL::Options::macOS;
    o.msl_version = sc::CompilerMSL::Options::make_msl_version(3, 0);
    o.enable_point_size_builtin = true;
    o.pad_fragment_output_components = true;
    c.set_msl_options(o);
    auto common = c.get_common_options();
    // GL's clip space (z from -w): Metal's (from 0).
    common.vertex.fixup_clipspace = true;
    common.vertex.flip_vert_y = false;
    c.set_common_options(common);
    ShaderStage st;
    st.entry = vertex ? "valtz_vertex" : "valtz_fragment";
    c.rename_entry_point("main", st.entry, model);

    const auto res = c.get_shader_resources();
    if (!res.storage_buffers.empty() || !res.storage_images.empty()) {
      return bad("storage buffers and images are not read by the viewport");
    }
    int index = 0;
    for (const auto& r : res.uniform_buffers) {
      if (index >= kMostBlocks) {
        return bad(std::format("more than {} uniform blocks", kMostBlocks));
      }
      sc::MSLResourceBinding b;
      b.stage = model;
      b.desc_set = c.get_decoration(r.id, spv::DecorationDescriptorSet);
      b.binding = c.get_decoration(r.id, spv::DecorationBinding);
      b.msl_buffer = static_cast<std::uint32_t>(index);
      c.add_msl_resource_binding(b);
      const auto& type = c.get_type(r.base_type_id);
      ShaderBuffer buf;
      buf.name = c.get_name(r.base_type_id);
      if (buf.name.empty()) { buf.name = r.name; }
      buf.index = index++;
      buf.size = static_cast<std::uint32_t>(c.get_declared_struct_size(type));
      leaves(c, type, "", 0, buf.members);
      st.buffers.push_back(std::move(buf));
    }
    int tex = 0;
    for (const auto& r : res.sampled_images) {
      sc::MSLResourceBinding b;
      b.stage = model;
      b.desc_set = c.get_decoration(r.id, spv::DecorationDescriptorSet);
      b.binding = c.get_decoration(r.id, spv::DecorationBinding);
      b.msl_texture = static_cast<std::uint32_t>(tex);
      b.msl_sampler = static_cast<std::uint32_t>(tex);
      c.add_msl_resource_binding(b);
      ShaderTexture t;
      t.name = c.get_name(r.id);
      if (t.name.empty()) { t.name = r.name; }
      t.index = tex++;
      t.kind = texture_kind(c.get_type(r.type_id));
      st.textures.push_back(std::move(t));
    }
    if (vertex && inputs) {
      for (const auto& r : res.stage_inputs) {
        const auto& t = c.get_type(r.type_id);
        ShaderInput in;
        in.name = c.get_name(r.id);
        if (in.name.empty()) { in.name = r.name; }
        in.location = static_cast<int>(
            c.get_decoration(r.id, spv::DecorationLocation));
        in.type = basetype(t);
        in.columns = static_cast<int>(t.columns);
        in.components = static_cast<int>(t.vecsize);
        inputs->push_back(std::move(in));
      }
      std::sort(inputs->begin(), inputs->end(),
                [](const auto& a, const auto& b) {
                  return a.location < b.location;
                });
    }
    st.source = c.compile();
    if (vertex && point_size) {
      *point_size = st.source.find("[[point_size]]") != std::string::npos;
    }
    return st;
  } catch (const std::exception& e) {
    return bad(std::string("SPIRV-Cross: ") + e.what());
  }
}

// glslang's log, its first error alone ("ERROR: 0:12: 'x' : ...").
std::string
first_error(const char* log, const char* stage)
{
  std::string s = log ? log : "";
  auto at = s.find("ERROR:");
  if (at != std::string::npos) {
    auto end = s.find('\n', at);
    s = s.substr(at + 6, end == std::string::npos ? std::string::npos
                                                  : end - at - 6);
  }
  while (!s.empty() && (s.front() == ' ')) { s.erase(s.begin()); }
  while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) {
    s.pop_back();
  }
  return std::format("its {} shader: {}", stage, s.empty() ? "invalid" : s);
}

}  // namespace

bool
shader_role_known(std::string_view r)
{
  for (auto k : {kRoleModel, kRoleView, kRoleProjection, kRoleModelView,
                 kRoleNormal, kRoleModelNormal, kRoleCameraPosition,
                 kRoleViewInverse,
                 kRoleProjectionInverse, kRoleNear, kRoleFar,
                 kRoleOrthographic, kRoleTime, kRolePointScale}) {
    if (r == k) { return true; }
  }
  return false;
}

Result<MslProgram>
glsl_to_msl(std::string_view vertex, std::string_view fragment,
            bool encode_srgb)
{
  if (vertex.empty() || fragment.empty()) {
    return bad("a vertex and a fragment shader are both needed");
  }
  start_glslang();
  std::string vs = prepared(vertex, true);
  std::string fs = prepared(fragment, false);
  // A point's size, scaled from the program's pixels to the viewport's.
  static const std::regex writes_size(R"(\bgl_PointSize\s*=)");
  const bool sized = std::regex_search(vs, writes_size);
  if (sized) {
    static const std::regex main_re(R"(\bvoid\s+main\s*\(\s*(void)?\s*\))");
    if (!std::regex_search(vs, main_re)) {
      return bad("its vertex shader has no main");
    }
    vs = std::regex_replace(vs, main_re, "void valtz_point_main()");
    vs += std::format("\nuniform float {0};\nvoid main() {{\n"
                      "  valtz_point_main();\n  gl_PointSize *= {0};\n}}\n",
                      kPointScale);
  }
  if (encode_srgb) {
    auto e = srgb_encoded(fs);
    if (!e) { return e.error(); }
    fs = std::move(*e);
  }
  glslang::TShader v(EShLangVertex), f(EShLangFragment);
  const auto msgs = static_cast<EShMessages>(EShMsgSpvRules |
                                             EShMsgVulkanRules);
  for (auto* sh : {&v, &f}) {
    const bool is_v = sh == &v;
    const char* text = is_v ? vs.c_str() : fs.c_str();
    sh->setStrings(&text, 1);
    const auto lang = is_v ? EShLangVertex : EShLangFragment;
    sh->setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientVulkan,
                    100);
    sh->setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_1);
    sh->setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_3);
    sh->setEnvInputVulkanRulesRelaxed();
    sh->setGlobalUniformBlockName(kLooseBlock.data());
    sh->setGlobalUniformSet(0);
    sh->setGlobalUniformBinding(0);
    sh->setAutoMapBindings(true);
    sh->setAutoMapLocations(true);
    if (!sh->parse(GetDefaultResources(), 310, true, msgs)) {
      return bad(first_error(sh->getInfoLog(),
                             is_v ? "vertex" : "fragment"));
    }
  }
  glslang::TProgram prog;
  prog.addShader(&v);
  prog.addShader(&f);
  if (!prog.link(msgs) || !prog.mapIO()) {
    return bad(first_error(prog.getInfoLog(), "program"));
  }
  MslProgram out;
  out.from = "glsl";
  for (bool is_v : {true, false}) {
    std::vector<std::uint32_t> words;
    glslang::SpvOptions so;
    so.disableOptimizer = true;
    so.validate = false;
    glslang::GlslangToSpv(
        *prog.getIntermediate(is_v ? EShLangVertex : EShLangFragment), words,
        &so);
    if (words.empty()) { return bad("no SPIR-V was made"); }
    auto st = stage_msl(std::move(words), is_v,
                        is_v ? &out.inputs : nullptr, &out.point_size);
    if (!st) { return st.error(); }
    (is_v ? out.vertex : out.fragment) = std::move(*st);
  }
  for (auto& b : out.vertex.buffers) {
    for (auto& m : b.members) {
      if (sized && m.name == kPointScale) { m.role = kRolePointScale; }
    }
  }
  return out;
}

// ---- a program's own MSL ----------------------------------------------

namespace {

struct NativeLeaf {
  std::string  msl;       // its type in Metal
  ShaderMember member;    // its place
  std::uint32_t align = 4;
  std::uint32_t size = 4;
};

// A uniform's sample value as a member of ValtzUniforms, Metal's sizes.
std::optional<NativeLeaf>
native_leaf(const std::string& name, const Json& v)
{
  NativeLeaf l;
  l.member.name = name;
  if (v.is_boolean()) {
    l.msl = "uint";
    l.member.type = "uint";
  } else if (v.is_number()) {
    l.msl = "float";
  } else if (v.is_array()) {
    const auto n = v.size();
    if (n >= 2 && n <= 4) {
      l.msl = std::format("float{}", n);
      l.member.rows = static_cast<int>(n);
      l.size = n == 2 ? 8 : 16;
      l.align = l.size;
    } else if (n == 9 || n == 16) {
      const int k = n == 9 ? 3 : 4;
      l.msl = std::format("float{}x{}", k, k);
      l.member.columns = k;
      l.member.rows = k;
      l.member.matrix_stride = 16;
      l.size = static_cast<std::uint32_t>(16 * k);
      l.align = 16;
    } else {
      return std::nullopt;
    }
  } else {
    return std::nullopt;
  }
  return l;
}

bool
is_texture(const Json& v)
{
  return v.is_string() && v.get<std::string>() == "texture";
}

bool
plain_name(const std::string& s)
{
  if (s.empty() || std::isdigit(static_cast<unsigned char>(s[0]))) {
    return false;
  }
  return std::all_of(s.begin(), s.end(), [](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
  });
}

// ValtzFrame: the roles, in this order (its offsets kFrame).
struct FrameSlot {
  std::string_view role, name, msl;
  std::uint32_t    offset;
  int              columns, rows;
  std::string_view type = "float";
};
constexpr FrameSlot kFrame[] = {
    {kRoleModel, "modelMatrix", "float4x4", 0, 4, 4},
    {kRoleView, "viewMatrix", "float4x4", 64, 4, 4},
    {kRoleProjection, "projectionMatrix", "float4x4", 128, 4, 4},
    {kRoleModelView, "modelViewMatrix", "float4x4", 192, 4, 4},
    {kRoleNormal, "normalMatrix", "float3x3", 256, 3, 3},
    {kRoleViewInverse, "cameraMatrix", "float4x4", 304, 4, 4},
    {kRoleProjectionInverse, "projectionMatrixInverse", "float4x4", 368, 4,
     4},
    {kRoleCameraPosition, "cameraPosition", "float3", 432, 1, 3},
    {kRoleTime, "time", "float", 448, 1, 1},
    {kRoleNear, "near", "float", 452, 1, 1},
    {kRoleFar, "far", "float", 456, 1, 1},
    {kRoleOrthographic, "orthographic", "uint", 460, 1, 1, "uint"},
    {kRolePointScale, "pointScale", "float", 464, 1, 1},
};
constexpr std::uint32_t kFrameSize = 480;

}  // namespace

std::string
msl_native_header(const std::vector<NativeAttribute>& inputs,
                  const Json& uniforms)
{
  std::string h =
      "#include <metal_stdlib>\nusing namespace metal;\n\n"
      "// Valtz's header (shader-msl.h): three.js's frame (Y up), the\n"
      "// projection Metal's clip space.\n"
      "struct ValtzFrame {\n";
  for (const auto& s : kFrame) {
    h += std::format("  {} {};\n", s.msl, s.name);
  }
  h += "};\n\nstruct ValtzUniforms {\n";
  std::string textures_v, textures_f;
  int members = 0, tex = 0;
  if (uniforms.is_object()) {
    for (const auto& [k, v] : uniforms.items()) {
      if (!plain_name(k)) { continue; }
      if (is_texture(v)) {
        const std::string t = std::format(
            ", texture2d<float> {0} [[texture({1})]], sampler {0}Sampler "
            "[[sampler({1})]]", k, tex++);
        textures_v += t;
        textures_f += t;
        continue;
      }
      auto l = native_leaf(k, v);
      if (!l) { continue; }
      h += std::format("  {} {};\n", l->msl, k);
      members++;
    }
  }
  if (members == 0) { h += "  float valtz_unused;\n"; }
  h += "};\n\nstruct ValtzVertexIn {\n";
  int loc = 0;
  for (const auto& a : inputs) {
    if (!plain_name(a.name) || a.components < 1 || a.components > 4) {
      continue;
    }
    h += std::format("  {} {} [[attribute({})]];\n",
                     a.components == 1 ? std::string("float")
                                       : std::format("float{}", a.components),
                     a.name, loc++);
  }
  if (loc == 0) { h += "  float3 position [[attribute(0)]];\n"; }
  h += "};\n\n"
       "#define VALTZ_VERTEX_ARGS ValtzVertexIn in [[stage_in]], "
       "constant ValtzFrame& frame [[buffer(0)]], "
       "constant ValtzUniforms& u [[buffer(1)]], "
       "uint vertexId [[vertex_id]], uint instanceId [[instance_id]]" +
       textures_v + "\n"
       "#define VALTZ_FRAGMENT_ARGS constant ValtzFrame& frame "
       "[[buffer(0)]], constant ValtzUniforms& u [[buffer(1)]]" +
       textures_f + "\n\n";
  return h;
}

Result<MslProgram>
msl_native(std::string_view vertex, std::string_view fragment,
           const std::vector<NativeAttribute>& inputs, const Json& uniforms)
{
  if (vertex.empty()) { return bad("its Metal source is empty"); }
  const std::string body = std::string(vertex) +
                           (fragment.empty() ? "" : "\n") +
                           std::string(fragment);
  for (auto e : {"valtz_vertex", "valtz_fragment"}) {
    if (body.find(e) == std::string::npos) {
      return bad(std::format("its Metal source has no {} function", e));
    }
  }
  MslProgram p;
  p.from = "msl";
  const std::string src = msl_native_header(inputs, uniforms) + body;

  ShaderBuffer frame{"ValtzFrame", 0, kFrameSize, {}};
  for (const auto& s : kFrame) {
    ShaderMember m;
    m.name = std::string(s.name);
    m.offset = s.offset;
    m.type = std::string(s.type);
    m.columns = s.columns;
    m.rows = s.rows;
    m.matrix_stride = s.columns > 1 ? 16 : 0;
    m.role = std::string(s.role);
    frame.members.push_back(std::move(m));
  }
  ShaderBuffer u{"ValtzUniforms", 1, 0, {}};
  std::vector<ShaderTexture> textures;
  std::uint32_t at = 0, most = 4;
  int tex = 0;
  if (uniforms.is_object()) {
    for (const auto& [k, v] : uniforms.items()) {
      if (!plain_name(k)) { continue; }
      if (is_texture(v)) {
        textures.push_back({k, tex++, "2d"});
        continue;
      }
      auto l = native_leaf(k, v);
      if (!l) { continue; }
      at = (at + l->align - 1) / l->align * l->align;
      l->member.offset = at;
      at += l->size;
      most = std::max(most, l->align);
      u.members.push_back(l->member);
    }
  }
  u.size = std::max<std::uint32_t>(4, (at + most - 1) / most * most);

  int loc = 0;
  for (const auto& a : inputs) {
    if (!plain_name(a.name) || a.components < 1 || a.components > 4) {
      continue;
    }
    p.inputs.push_back({a.name, loc++, "float", a.components, 1});
  }
  if (loc == 0) { p.inputs.push_back({"position", 0, "float", 3, 1}); }
  for (auto* st : {&p.vertex, &p.fragment}) {
    st->source = src;
    st->buffers = {frame, u};
    st->textures = textures;
  }
  p.vertex.entry = "valtz_vertex";
  p.fragment.entry = "valtz_fragment";
  p.point_size = body.find("[[point_size]]") != std::string::npos;
  return p;
}

// ---- JSON ----------------------------------------------------------------

namespace {

Json
stage_json(const ShaderStage& s)
{
  Json bufs = Json::array();
  for (const auto& b : s.buffers) {
    Json ms = Json::array();
    for (const auto& m : b.members) {
      Json j = {{"name", m.name}, {"offset", m.offset}, {"type", m.type},
                {"columns", m.columns}, {"rows", m.rows}};
      if (m.matrix_stride) { j["matrix_stride"] = m.matrix_stride; }
      if (m.count > 1) {
        j["count"] = m.count;
        j["array_stride"] = m.array_stride;
      }
      if (!m.role.empty()) { j["role"] = m.role; }
      ms.push_back(std::move(j));
    }
    bufs.push_back({{"name", b.name}, {"index", b.index}, {"size", b.size},
                    {"members", std::move(ms)}});
  }
  Json texs = Json::array();
  for (const auto& t : s.textures) {
    texs.push_back({{"name", t.name}, {"index", t.index}, {"kind", t.kind}});
  }
  return {{"source", s.source}, {"entry", s.entry},
          {"buffers", std::move(bufs)}, {"textures", std::move(texs)}};
}

ShaderStage
stage_of(const Json& j)
{
  ShaderStage s;
  s.source = jget(j, "source", std::string());
  s.entry = jget(j, "entry", std::string());
  for (const auto& b : jget(j, "buffers", Json::array())) {
    ShaderBuffer buf;
    buf.name = jget(b, "name", std::string());
    buf.index = jget(b, "index", 0);
    buf.size = jget(b, "size", 0u);
    for (const auto& m : jget(b, "members", Json::array())) {
      ShaderMember x;
      x.name = jget(m, "name", std::string());
      x.offset = jget(m, "offset", 0u);
      x.type = jget(m, "type", std::string("float"));
      x.columns = jget(m, "columns", 1);
      x.rows = jget(m, "rows", 1);
      x.matrix_stride = jget(m, "matrix_stride", 0u);
      x.count = jget(m, "count", 1);
      x.array_stride = jget(m, "array_stride", 0u);
      x.role = jget(m, "role", std::string());
      buf.members.push_back(std::move(x));
    }
    s.buffers.push_back(std::move(buf));
  }
  for (const auto& t : jget(j, "textures", Json::array())) {
    s.textures.push_back({jget(t, "name", std::string()),
                          jget(t, "index", 0),
                          jget(t, "kind", std::string("2d"))});
  }
  return s;
}

}  // namespace

Json
to_json(const MslProgram& p)
{
  Json ins = Json::array();
  for (const auto& i : p.inputs) {
    ins.push_back({{"name", i.name}, {"location", i.location},
                   {"type", i.type}, {"components", i.components},
                   {"columns", i.columns}});
  }
  return {{"from", p.from}, {"vertex", stage_json(p.vertex)},
          {"fragment", stage_json(p.fragment)}, {"inputs", std::move(ins)},
          {"point_size", p.point_size}};
}

Result<MslProgram>
msl_program_of(const Json& j)
{
  if (!j.is_object() || !j.contains("vertex") || !j.contains("fragment")) {
    return bad("not a translated program");
  }
  MslProgram p;
  p.from = jget(j, "from", std::string("glsl"));
  p.vertex = stage_of(j.at("vertex"));
  p.fragment = stage_of(j.at("fragment"));
  for (const auto& i : jget(j, "inputs", Json::array())) {
    p.inputs.push_back({jget(i, "name", std::string()),
                        jget(i, "location", 0),
                        jget(i, "type", std::string("float")),
                        jget(i, "components", 1), jget(i, "columns", 1)});
  }
  p.point_size = jget(j, "point_size", false);
  if (p.vertex.source.empty() || p.fragment.source.empty()) {
    return bad("a translated program without its source");
  }
  return p;
}

}  // namespace valtz::media
