// 3-D COMPOSITIONS (DESIGN §6c): made, edited a command at a time, laid
// out for the viewport, written out as GLB or PLY.

#include "valtz/controller/controller.h"

#include "valtz/base/hash.h"
#include "valtz/base/log.h"
#include "valtz/base/text.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <set>

namespace valtz {

namespace fs = std::filesystem;
using project::AssetClass;
using project::AssetKind;
using media::Scene;
using media::SceneObject;
using media::SceneObjectKind;
using media::Transform;

namespace {

bool
is_scene(const project::Asset& a)
{
  return a.cls == AssetClass::Scene && a.scene.has_value();
}

// A moving cloud (DESIGN §6c) plays its clip from the scene's start: its
// time 0..1 over `duration` seconds, held at either end. The frames that
// show all of it at `rate`: its last frame its time 1.
std::int64_t
moving_frames(double duration, Rational rate)
{
  if (duration <= 0) { return 1; }
  return std::llround(duration * rate.to_double()) + 1;
}

double
moving_time(std::int64_t frame, double duration, Rational rate)
{
  if (duration <= 0 || rate.num <= 0) { return 0; }
  return std::clamp(static_cast<double>(frame) / rate.to_double() /
                        duration,
                    0.0, 1.0);
}

// A transform's parts given in `j` laid over `t`.
Transform
over(Transform t, const Json& j)
{
  auto part = [&](const char* k, media::Vec3& v) {
    const Json a = jget(j, k, Json());
    if (a.is_array() && a.size() == 3) {
      double* p[3] = {&v.x, &v.y, &v.z};
      for (int i = 0; i < 3; ++i) {
        if (a[i].is_number()) { *p[i] = a[i].get<double>(); }
      }
    }
  };
  part("t", t.t);
  part("r", t.r);
  part("s", t.s);
  return t;
}

// Its place at `frame` set: a key there when keyed (or asked, which
// keys it), else its one place.
void
place(SceneObject& o, const Transform& t, std::int64_t frame, bool key)
{
  auto& keys = o.transform.keys;
  if (key) { o.keyed = true; }
  if (o.keyed || keys.size() >= 2) {
    o.keyed = true;
    for (auto& k : keys) {
      if (k.frame == frame) {
        k.value = t;
        return;
      }
    }
    media::Keyframe<Transform> k{frame, t, o.transform.interp_at(
                                               static_cast<double>(frame))};
    keys.insert(std::upper_bound(keys.begin(), keys.end(), k,
                                 [](const auto& a, const auto& b) {
                                   return a.frame < b.frame;
                                 }),
                k);
    return;
  }
  keys = {{0, t}};
}

// A 3-D composition's frame (width over height): set, else 3:2.
double
frame_aspect(const project::Asset& a)
{
  return a.canvas.framed()
             ? static_cast<double>(a.canvas.frame_w) / a.canvas.frame_h
             : static_cast<double>(media::kSceneFrameW) / media::kSceneFrameH;
}

// `aspect`: the frame a camera's lens is measured on.
void
apply_object_fields(SceneObject& o, const Json& op, double aspect)
{
  if (op.contains("name") && op["name"].is_string()) {
    const std::string n = one_line(op["name"].get<std::string>());
    if (!n.empty()) { o.name = std::string(utf8_prefix(n, 120)); }
  }
  if (op.contains("visible") && op["visible"].is_boolean()) {
    o.visible = op["visible"].get<bool>();
  }
  // Each object's own numbers, read as the scene's reader reads them.
  Json j = media::to_json(Scene{{o}, {}, "", {}, Json::object()})
               ["objects"][0];
  bool any = false;
  const double focal = media::focal_length(o.camera, aspect);
  for (const char* k : {"primitive", "camera", "light"}) {
    if (op.contains(k) && op[k].is_object()) {
      for (auto it = op[k].begin(); it != op[k].end(); ++it) {
        j[k][it.key()] = it.value();
      }
      any = true;
    }
  }
  if (any) {
    Scene one = media::scene_from_json({{"objects", Json::array({j})}});
    if (!one.objects.empty()) {
      o.primitive = one.objects[0].primitive;
      o.camera = one.objects[0].camera;
      o.light = one.objects[0].light;
    }
    // The lens by its millimetres on the frame: a focal length -- or a
    // sensor, the focal length kept, as a camera's -- sets the field of
    // view (one given wins).
    const Json c = jget(op, "camera", Json::object());
    if (!c.contains("yfov") &&
        (c.contains("focal_length") || c.contains("sensor_width"))) {
      const double f = std::clamp(jget(c, "focal_length", focal), 1.0, 1e4);
      o.camera.yfov = std::clamp(
          media::yfov_of_focal(f, o.camera.sensor_width, aspect), 1.0, 170.0);
    }
  }
}

// Blender's start: a cube at the middle, a light, a camera looking at it.
void
starter(Scene& s)
{
  SceneObject cube;
  cube.id = "obj1";
  cube.name = "Cube";
  cube.kind = SceneObjectKind::Primitive;
  cube.transform.keys = {{0, Transform{}}};
  SceneObject light;
  light.id = "light1";
  light.name = "Light";
  light.kind = SceneObjectKind::Light;
  light.transform.keys = {{0, Transform{{4.076, 1.005, 5.904},
                                        {37.3, 3.16, 106.9}, {1, 1, 1}}}};
  SceneObject cam;
  cam.id = "camera1";
  cam.name = "Camera";
  cam.kind = SceneObjectKind::Camera;
  cam.transform.keys = {{0, Transform{{7.359, -6.926, 4.958},
                                      {63.6, 0, 46.7}, {1, 1, 1}}}};
  s.objects = {cube, light, cam};
  s.active_camera = "camera1";
}

}  // namespace

Result<AssetId>
Controller::new_scene(ProjectId pid, std::string name, bool empty,
                      std::string folder)
{
  auto undo = command_(pid, "scene.new");
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  project::Asset c;
  name = one_line(name);
  c.name = name.empty() ? std::string("Scene") : std::move(name);
  c.cls = AssetClass::Scene;
  c.kind = AssetKind::Scene;
  c.folder = std::move(folder);
  c.rate = Rational{24, 1};
  c.timeline_frames = 250;   // Blender's: ten seconds and a half
  // A full-frame camera's 3:2 (its cameras' lenses measured on it).
  c.canvas.frame_w = media::kSceneFrameW;
  c.canvas.frame_h = media::kSceneFrameH;
  c.scene = Scene{};
  if (!empty) { starter(*c.scene); }
  VALTZ_ASSIGN(project::Asset made, p->add_asset(std::move(c), 64));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", made.id},
                                    {"reason", "defined"}});
  return made.id;
}

Result<Json>
Controller::scene_op(ProjectId pid, AssetId aid, const Json& op)
{
  const std::string what = jget<std::string>(op, "op", "");
  auto undo = command_(pid, "scene." + what, aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (!is_scene(a)) {
    return make_error(Code::InvalidArgument, msg::kNotScene,
                      {{"name", a.name}});
  }
  Scene s = *a.scene;
  Json out = Json::object();
  auto missing = [&](const std::string& id) {
    return make_error(Code::NotFound, msg::kSceneObjectMissing,
                      {{"name", a.name}, {"id", id}});
  };
  // `id` and everything under it.
  auto subtree = [&](const std::string& id) {
    std::set<std::string> ids = {id};
    for (const auto& o : s.objects) {   // parents come first
      if (!o.parent.empty() && ids.count(o.parent)) { ids.insert(o.id); }
    }
    return ids;
  };
  const auto frame = std::max<std::int64_t>(
      0, jget<std::int64_t>(op, "frame", 0));
  if (what == "add") {
    const std::string kind = jget<std::string>(op, "kind", "primitive");
    SceneObject o;
    std::string base;
    if (kind == "primitive") {
      o.kind = SceneObjectKind::Primitive;
      o.primitive.shape = jget<std::string>(op, "shape", "cube");
      const auto& shapes = media::primitive_shapes();
      if (std::find(shapes.begin(), shapes.end(), o.primitive.shape) ==
          shapes.end()) {
        o.primitive.shape = "cube";
      }
      base = o.primitive.shape;
      base[0] = static_cast<char>(std::toupper(base[0]));
    } else if (kind == "camera") {
      o.kind = SceneObjectKind::Camera;
      base = "Camera";
    } else if (kind == "light") {
      o.kind = SceneObjectKind::Light;
      o.light.type = jget<std::string>(op, "type", "point");
      base = "Light";
    } else if (kind == "group") {
      o.kind = SceneObjectKind::Group;
      base = "Empty";
    } else if (kind == "asset") {
      const auto src = AssetId::parse(jget<std::string>(op, "asset", ""));
      if (!src) {
        return make_error(Code::InvalidArgument, msg::kSceneSource,
                          {{"name", jget<std::string>(op, "asset", "")}});
      }
      VALTZ_ASSIGN(project::Asset sa, p->asset(*src));
      if (sa.kind != AssetKind::Mesh && sa.kind != AssetKind::Gaussians) {
        return make_error(Code::InvalidArgument, msg::kSceneSource,
                          {{"name", sa.name}});
      }
      o.kind = sa.kind == AssetKind::Mesh ? SceneObjectKind::Mesh
                                          : SceneObjectKind::Gaussians;
      o.source = src->str();
      base = fs::path(sa.name).stem().string();
      if (base.empty()) { base = sa.name; }
    } else {
      return make_error(Code::InvalidArgument, msg::kSceneOpUnknown,
                        {{"op", "add " + kind}});
    }
    o.id = media::new_object_id(
        s, o.kind == SceneObjectKind::Camera ? "camera"
           : o.kind == SceneObjectKind::Light ? "light" : "obj");
    o.name = media::new_object_name(s, base);
    apply_object_fields(o, op, frame_aspect(a));
    const std::string parent = jget<std::string>(op, "parent", "");
    if (!parent.empty()) {
      if (!s.find(parent)) { return missing(parent); }
      o.parent = parent;
    }
    o.transform.keys = {{frame, over(Transform{}, jget(op, "transform",
                                                       Json::object()))}};
    if (o.kind == SceneObjectKind::Camera && s.active_camera.empty()) {
      s.active_camera = o.id;
    }
    out["id"] = o.id;
    s.objects.push_back(std::move(o));
  } else if (what == "remove") {
    std::set<std::string> gone;
    for (const auto& id : jget(op, "ids", Json::array())) {
      if (!id.is_string()) { continue; }
      const std::string i = id.get<std::string>();
      if (!s.find(i)) { return missing(i); }
      const auto t = subtree(i);
      gone.insert(t.begin(), t.end());
    }
    std::erase_if(s.objects, [&](const SceneObject& o) {
      return gone.count(o.id) > 0;
    });
    if (gone.count(s.active_camera)) { s.active_camera.clear(); }
    out["removed"] = gone.size();
  } else if (what == "set") {
    const std::string id = jget<std::string>(op, "id", "");
    SceneObject* o = s.find(id);
    if (!o) { return missing(id); }
    apply_object_fields(*o, op, frame_aspect(a));
    if (op.contains("parent") && op["parent"].is_string()) {
      const std::string to = op["parent"].get<std::string>();
      if (!to.empty() && !s.find(to)) { return missing(to); }
      if (!to.empty() && subtree(id).count(to)) {
        return make_error(Code::InvalidArgument, msg::kSceneParentLoop);
      }
      // Kept where it is in the world: its place under the new parent
      // the old world place seen from there.
      if (o->transform.keys.size() <= 1 && to != o->parent) {
        const media::Mat4 w = s.world(id, 0);
        o->parent = to;
        media::Mat4 pw = to.empty() ? media::mat4_identity()
                                    : s.world(to, 0);
        // pw is a TRS without shear: its inverse taken apart.
        const Transform pt = media::transform_of(pw);
        Transform inv;
        inv.s = {1 / pt.s.x, 1 / pt.s.y, 1 / pt.s.z};
        const media::Mat4 r = media::matrix({{}, pt.r, {1, 1, 1}});
        // R^T
        media::Mat4 rt = media::mat4_identity();
        for (int c = 0; c < 3; ++c) {
          for (int k = 0; k < 3; ++k) { rt[c * 4 + k] = r[k * 4 + c]; }
        }
        media::Mat4 sinv = media::matrix({{}, {}, inv.s});
        media::Mat4 tinv = media::matrix({{-pt.t.x, -pt.t.y, -pt.t.z},
                                          {}, {1, 1, 1}});
        const media::Mat4 pinv =
            media::mat4_mul(sinv, media::mat4_mul(rt, tinv));
        o->transform.keys = {{0, media::transform_of(
                                     media::mat4_mul(pinv, w))}};
      } else {
        o->parent = to;
      }
    }
    if (op.contains("material") && op["material"].is_object()) {
      const std::string mid = "mat-" + id;
      media::Material* m = nullptr;
      for (auto& x : s.materials) {
        if (x.id == mid) { m = &x; }
      }
      if (!m) {
        s.materials.push_back({});
        m = &s.materials.back();
        m->id = mid;
        m->name = o->name;
      }
      Json mj = media::to_json(Scene{{}, {*m}, "", {}, Json::object()})
                    ["materials"][0];
      for (auto it = op["material"].begin(); it != op["material"].end();
           ++it) {
        mj[it.key()] = it.value();
      }
      const Scene one = media::scene_from_json(
          {{"materials", Json::array({mj})}});
      if (!one.materials.empty()) { *m = one.materials[0]; }
      o->material = mid;
    }
  } else if (what == "place") {
    const std::string id = jget<std::string>(op, "id", "");
    SceneObject* o = s.find(id);
    if (!o) { return missing(id); }
    const Transform now = o->at(static_cast<double>(frame));
    place(*o, over(now, jget(op, "transform", Json::object())), frame,
          jget(op, "key", false));
  } else if (what == "key" || what == "unkey") {
    const std::string id = jget<std::string>(op, "id", "");
    SceneObject* o = s.find(id);
    if (!o) { return missing(id); }
    if (what == "key") {
      place(*o, o->at(static_cast<double>(frame)), frame, true);
    } else {
      // The last key goes only to the identity's one place: a place is
      // kept.
      auto& keys = o->transform.keys;
      if (keys.size() > 1) {
        std::erase_if(keys, [&](const auto& k) { return k.frame == frame; });
      } else if (!keys.empty() && keys[0].frame == frame) {
        // Its last key: kept as its place, no longer keyed.
        keys[0].frame = 0;
        o->keyed = false;
      }
    }
  } else if (what == "duplicate") {
    Json ids = Json::array();
    for (const auto& id : jget(op, "ids", Json::array())) {
      if (!id.is_string()) { continue; }
      const std::string i = id.get<std::string>();
      if (!s.find(i)) { return missing(i); }
      // The object and what is under it, ids new, the tree kept.
      std::map<std::string, std::string> renamed;
      std::vector<SceneObject> copies;
      const auto t = subtree(i);
      for (const auto& o : s.objects) {
        if (!t.count(o.id)) { continue; }
        SceneObject c = o;
        Scene probe = s;
        for (const auto& made : copies) { probe.objects.push_back(made); }
        c.id = media::new_object_id(probe,
                                    o.kind == SceneObjectKind::Camera
                                        ? "camera"
                                    : o.kind == SceneObjectKind::Light
                                        ? "light" : "obj");
        c.name = media::new_object_name(probe, o.name);
        renamed[o.id] = c.id;
        if (renamed.count(o.parent)) { c.parent = renamed[o.parent]; }
        copies.push_back(std::move(c));
      }
      ids.push_back(renamed[i]);
      for (auto& c : copies) { s.objects.push_back(std::move(c)); }
    }
    out["ids"] = std::move(ids);
  } else if (what == "camera") {
    const std::string id = jget<std::string>(op, "id", "");
    if (!id.empty()) {
      const SceneObject* o = s.find(id);
      if (!o || o->kind != SceneObjectKind::Camera) { return missing(id); }
    }
    s.active_camera = id;
  } else if (what == "frame") {
    // Its FRAME: what a camera sees and its lens is measured on -- each
    // camera's focal length kept, its field of view made anew.
    const double was = frame_aspect(a);
    const int w = std::clamp(jget(op, "width", 0), 16, 16384);
    const int h = std::clamp(jget(op, "height", 0), 16, 16384);
    const double now = static_cast<double>(w) / h;
    for (auto& o : s.objects) {
      if (o.kind != SceneObjectKind::Camera) { continue; }
      const double f = media::focal_length(o.camera, was);
      o.camera.yfov = std::clamp(
          media::yfov_of_focal(f, o.camera.sensor_width, now), 1.0, 170.0);
    }
    VALTZ_TRY(p->update_asset(aid, [&](project::Asset& r) {
      r.canvas.frame_w = w;
      r.canvas.frame_h = h;
      if (r.scene) { r.scene->objects = s.objects; }
      return ok_status();
    }));
    post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                      {"reason", "changed"}});
    out["frame"] = {w, h};
    return out;
  } else if (what == "length") {
    const auto n = jget<std::int64_t>(op, "frames", a.timeline_frames);
    VALTZ_TRY(p->update_asset(aid, [&](project::Asset& r) {
      r.timeline_frames = std::clamp<std::int64_t>(n, 1, 1 << 24);
      return ok_status();
    }));
    post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                      {"reason", "changed"}});
    return out;
  } else if (what == "background") {
    const Json c = jget(op, "color", Json());
    if (c.is_array() && c.size() == 3) {
      for (int i = 0; i < 3; ++i) {
        if (c[i].is_number()) {
          s.background[i] = std::clamp(c[i].get<double>(), 0.0, 1.0);
        }
      }
    }
  } else {
    return make_error(Code::InvalidArgument, msg::kSceneOpUnknown,
                      {{"op", what}});
  }
  s.tidy();
  VALTZ_TRY(p->update_asset(aid, [&](project::Asset& r) {
    r.scene = s;
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "changed"}});
  return out;
}

Result<fs::path>
Controller::scene_cache_(project::Project& p, const project::Asset& a,
                         const char* variant, int node)
{
  VALTZ_ASSIGN(const project::AssetVersion v, p.version(a.id));
  return scene_cache_(p, a, v, variant, node);
}

Result<fs::path>
Controller::scene_cache_(project::Project& p, const project::Asset& a,
                         const project::AssetVersion& v, const char* variant,
                         int node)
{
  VALTZ_ASSIGN(const fs::path src, p.media_path(a, v));
  // By its content: its blob's hash, or a linked file's place and state.
  std::string key;
  const std::string var = node >= 0 ? std::format("{}-n{}", variant, node)
                                    : std::string(variant);
  if (!v.blob.empty()) {
    key = cache::CacheStore::key_for(v.blob.hash, var);
  } else {
    key = cache::CacheStore::key_for(
        ContentHash::of(src.string() + ":" + std::to_string(a.link.size) +
                        ":" + std::to_string(a.link.mtime_ns)),
        var);
  }
  if (auto hit = _cache->find(key)) { return *hit; }
  const fs::path staging = _cache->staging_path(key);
  // A node of a file of many missing: every node's decoded in one read,
  // those not cached kept -- a program's scene names hundreds.
  if (std::string(variant) == "vmesh3" && node >= 0) {
    auto all = media::read_gltf_nodes(src);
    if (!all) {
      return make_error(Code::Corrupt, msg::kSceneFileUnreadable,
                        {{"name", a.name}, {"why", all.error().message}});
    }
    std::optional<fs::path> asked;
    for (auto& [n, m] : *all) {
      const std::string nk =
          !v.blob.empty()
              ? cache::CacheStore::key_for(
                    v.blob.hash, std::format("{}-n{}", variant, n))
              : std::string();
      if (nk.empty() && n != node) { continue; }
      const std::string k = n == node ? key : nk;
      if (auto hit = _cache->find(k)) {
        if (n == node) { asked = *hit; }
        continue;
      }
      VALTZ_TRY(media::write_vmesh(m, _cache->staging_path(k)));
      VALTZ_ASSIGN(fs::path made, _cache->commit(k));
      if (n == node) { asked = std::move(made); }
    }
    if (!asked) {
      return make_error(Code::Corrupt, msg::kSceneFileUnreadable,
                        {{"name", a.name},
                         {"why", std::format("no mesh at its node {}",
                                             node)}});
    }
    return *asked;
  }
  if (std::string(variant) == "vmesh3") {
    auto m = media::read_gltf(src, nullptr, node);
    if (!m) {
      return make_error(Code::Corrupt, msg::kSceneFileUnreadable,
                        {{"name", a.name}, {"why", m.error().message}});
    }
    VALTZ_TRY(media::write_vmesh(*m, staging));
  } else {
    auto sp = media::read_splats(src);
    if (!sp) {
      return make_error(Code::Corrupt, msg::kSceneFileUnreadable,
                        {{"name", a.name}, {"why", sp.error().message}});
    }
    VALTZ_TRY(media::write_vsplat(*sp, staging));
  }
  return _cache->commit(key);
}

Result<media::MeshData>
Controller::scene_mesh_(project::Project& p, AssetId id, int node)
{
  VALTZ_ASSIGN(const project::Asset a, p.asset(id));
  VALTZ_ASSIGN(const fs::path cached, scene_cache_(p, a, "vmesh3", node));
  return media::read_vmesh(cached);
}

Result<media::Splats>
Controller::scene_splats_(project::Project& p, AssetId id)
{
  VALTZ_ASSIGN(const project::Asset a, p.asset(id));
  VALTZ_ASSIGN(const fs::path src, p.media_path(id));
  auto sp = media::read_splats(src);
  if (!sp) {
    return make_error(Code::Corrupt, msg::kSceneFileUnreadable,
                      {{"name", a.name}, {"why", sp.error().message}});
  }
  return sp;
}

Result<Json>
Controller::scene_plan(ProjectId pid, AssetId aid)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(const project::Asset a, p->asset(aid));
  // A mesh or a cloud viewed alone: a scene of it, at the middle.
  Scene alone;
  Json view_from;
  if (!is_scene(a)) {
    if (a.kind != AssetKind::Mesh && a.kind != AssetKind::Gaussians) {
      return make_error(Code::InvalidArgument, msg::kNotScene,
                        {{"name", a.name}});
    }
    SceneObject o;
    o.id = "obj1";
    o.name = fs::path(a.name).stem().string();
    o.kind = a.kind == AssetKind::Mesh ? SceneObjectKind::Mesh
                                       : SceneObjectKind::Gaussians;
    o.source = aid.str();
    alone.objects.push_back(o);
    // A cloud made from a photo keeps the photo's camera: a camera object
    // where it stood, the scene's camera, and the viewport opened
    // through it ("view_from").
    if (a.kind == AssetKind::Gaussians) {
      if (auto v = p->version(aid)) {
        const Json c = jget(v->info.model3d, "camera", Json());
        if (c.is_object()) {
          auto v3 = [&](const char* k, media::Vec3 d) {
            const Json x = jget(c, k, Json());
            return x.is_array() && x.size() == 3
                       ? media::Vec3{x[0].get<double>(), x[1].get<double>(),
                                     x[2].get<double>()}
                       : d;
          };
          const media::Vec3 e = v3("eye", {});
          const media::Vec3 f = v3("forward", {0, 1, 0});
          const media::Vec3 u = v3("up", {0, 0, 1});
          // Blender's camera looks down its -Z, up its +Y.
          const media::Vec3 r{f.y * u.z - f.z * u.y, f.z * u.x - f.x * u.z,
                              f.x * u.y - f.y * u.x};
          const media::Mat4 m = {r.x,  r.y,  r.z,  0, u.x, u.y, u.z, 0,
                                 -f.x, -f.y, -f.z, 0, e.x, e.y, e.z, 1};
          SceneObject cam;
          cam.id = "photo-camera";
          cam.name = "Photo Camera";
          cam.kind = SceneObjectKind::Camera;
          cam.transform.keys = {{0, media::transform_of(m)}};
          cam.camera.yfov = jget(c, "yfov", 39.6);
          cam.camera.znear = 0.01;
          cam.camera.zfar = std::max(1000.0, 50 * jget(c, "focus", 1.0));
          alone.objects.push_back(cam);
          alone.active_camera = cam.id;
          view_from = {{"camera", cam.id},
                       {"eye", {e.x, e.y, e.z}},
                       {"forward", {f.x, f.y, f.z}},
                       {"yfov", cam.camera.yfov},
                       {"focus", jget(c, "focus", 1.0)}};
        }
      }
    }
  }
  const Scene& s = is_scene(a) ? *a.scene : alone;
  // A program's scene opens through the camera it rendered with.
  if (is_scene(a) && jget(s.rest, "opens_through_camera", false)) {
    if (const SceneObject* cam = s.find(s.active_camera);
        cam && cam->kind == SceneObjectKind::Camera) {
      const media::Mat4 m = s.world(cam->id, 0);
      // Blender's camera looks down its -Z.
      media::Vec3 f{-m[8], -m[9], -m[10]};
      const double n = std::sqrt(f.x * f.x + f.y * f.y + f.z * f.z);
      if (n > 0) {
        f = {f.x / n, f.y / n, f.z / n};
        // Turned about where its view passes the world's middle -- what a
        // program's camera.lookAt names, most often -- else 10 ahead.
        const double ahead = -(m[12] * f.x + m[13] * f.y + m[14] * f.z);
        view_from = {{"camera", cam->id},
                     {"eye", {m[12], m[13], m[14]}},
                     {"forward", {f.x, f.y, f.z}},
                     {"yfov", cam->camera.yfov},
                     {"focus", ahead > 0.01 ? ahead : 10.0}};
      }
    }
  }
  // Each source's record read once: a program's scene names its own file
  // from hundreds of objects.
  struct Source {
    Result<project::Asset>        asset;
    Result<project::AssetVersion> version;
  };
  std::map<std::string, Source> sources;
  auto source_of = [&](const std::string& id) -> Source& {
    auto it = sources.find(id);
    if (it == sources.end()) {
      const auto src = AssetId::parse(id);
      Source x{src ? p->asset(*src)
                   : Result<project::Asset>(make_error(Code::NotFound, "")),
               src ? p->version(*src)
                   : Result<project::AssetVersion>(
                         make_error(Code::NotFound, ""))};
      it = sources.emplace(id, std::move(x)).first;
    }
    return it->second;
  };
  Json objs = Json::array();
  // A shaded object's programs (media/shader-msl.h), by its parts'
  // materials: their Metal and how they are drawn, once each.
  Json programs = Json::object();
  // A shader's values or pictures changing frame by frame: it plays.
  bool shaded_moving = false;
  double moving_for = 0;   // seconds: the longest moving cloud's clip
  for (const auto& o : s.objects) {
    Json j = media::to_json(Scene{{o}, {}, "", {}, Json::object()})
                 ["objects"][0];
    if (o.kind == SceneObjectKind::Camera) {
      j["camera"]["focal_length"] =
          media::focal_length(o.camera, frame_aspect(a));
    }
    media::Bounds b;
    switch (o.kind) {
      case SceneObjectKind::Primitive: {
        b = media::primitive_bounds(o.primitive);
        // Made by its numbers, kept by them.
        const Json pj = j["primitive"];
        const std::string key = cache::CacheStore::key_for(
            ContentHash::of(pj.dump()), "prim1.vmesh");
        fs::path path;
        if (auto hit = _cache->find(key)) {
          path = *hit;
        } else {
          const media::MeshData m = media::tessellate(o.primitive);
          VALTZ_TRY(media::write_vmesh(m, _cache->staging_path(key)));
          VALTZ_ASSIGN(path, _cache->commit(key));
        }
        const auto m = media::tessellate(o.primitive);
        j["mesh"] = {{"path", path.string()}, {"triangles", m.triangles()},
                     {"parts", 1}};
        break;
      }
      case SceneObjectKind::Mesh:
      case SceneObjectKind::Gaussians: {
        Source& source = source_of(o.source);
        const auto& sa = source.asset;
        if (!sa || !source.version) {
          j["missing"] = true;
          break;
        }
        j["source_name"] = sa->name;
        const bool mesh = o.kind == SceneObjectKind::Mesh;
        // A mesh file's node alone where it names one (a program's
        // scene: media/program-scene.h).
        const int node = mesh ? o.source_node : -1;
        auto path = scene_cache_(*p, *sa, *source.version,
                                 mesh ? "vmesh3" : "vsplat2", node);
        if (!path) {
          j["missing"] = true;
          j["why"] = message_fields(path.error());
          break;
        }
        // Its bounds and size, from its probe.
        if (const auto& v = source.version) {
          Json m3 = v->info.model3d;
          // A node's own bounds and size, as its file's were written.
          const Json nodes = jget(m3, "nodes", Json::array());
          if (node >= 0 && node < static_cast<int>(nodes.size())) {
            m3 = nodes[static_cast<std::size_t>(node)];
            if (jget(m3, "backdrop", false)) { j["backdrop"] = true; }
          }
          const Json bb = jget(m3, "bounds", Json());
          if (bb.is_array() && bb.size() == 6) {
            b.add({bb[0].get<double>(), bb[1].get<double>(),
                   bb[2].get<double>()});
            b.add({bb[3].get<double>(), bb[4].get<double>(),
                   bb[5].get<double>()});
          }
          if (mesh) {
            j["mesh"] = {{"path", path->string()},
                         {"triangles", jget<std::int64_t>(m3, "triangles",
                                                          0)},
                         {"parts", jget<std::int64_t>(m3, "parts", 0)}};
          } else {
            j["splats"] = {{"path", path->string()},
                           {"count", jget<std::int64_t>(m3, "gaussians",
                                                        0)}};
            // A moving cloud plays its clip from the scene's start.
            if (jget(m3, "moving", false)) {
              const double d = jget(m3, "duration", 0.0);
              j["splats"]["moving"] = true;
              j["splats"]["duration"] = d;
              moving_for = std::max(moving_for, d);
            }
          }
        }
        break;
      }
      default:
        break;
    }
    if (!b.empty) {
      j["bounds"] = {b.lo.x, b.lo.y, b.lo.z, b.hi.x, b.hi.y, b.hi.z};
    }
    if (const media::Material* m = s.material(o.material)) {
      j["material_values"] = media::to_json(Scene{{}, {*m}, "", {},
                                                  Json::object()})
                                 ["materials"][0];
    }
    if (o.transform.keys.empty()) {
      j["keys"] = Json::array({{{"frame", 0}}});
    }
    const Json shading = jget(o.rest, "shading", Json());
    for (const auto& part : jget(shading, "parts", Json::array())) {
      // Its values, or its pictures (a render target drawn each frame, a
      // skeleton's bones).
      for (const char* what : {"uniforms", "textures"}) {
        const Json tracks = jget(part, what, Json::object());
        for (const auto& [k, track] : tracks.items()) {
          if (track.is_array() && track.size() > 1) { shaded_moving = true; }
        }
      }
      const std::string mid = jget<std::string>(part, "material", "");
      if (mid.empty() || programs.contains(mid)) { continue; }
      if (const media::Material* m = s.material(mid);
          m && m->program.is_object() && m->program.contains("compiled")) {
        programs[mid] = {{"compiled", m->program["compiled"]},
                         {"state", jget(m->program, "state",
                                        Json::object())}};
      }
    }
    objs.push_back(std::move(j));
  }
  const Rational rate = a.rate.num > 0 ? a.rate : Rational{24, 1};
  const auto frames = std::max<std::int64_t>(
      {is_scene(a) ? a.timeline_frames : 1, s.last_key() + 1,
       moving_frames(moving_for, rate)});
  const double aspect = frame_aspect(a);
  const int fw = a.canvas.framed() ? a.canvas.frame_w : media::kSceneFrameW;
  const int fh = a.canvas.framed() ? a.canvas.frame_h
                                   : static_cast<int>(std::lround(
                                         fw / aspect));
  return Json{{"name", a.name},
              {"editable", is_scene(a)},
              {"frame", {fw, fh}},
              {"rate", {rate.num, rate.den}},
              {"frames", frames},
              {"animated", s.animated() || moving_for > 0 || shaded_moving},
              {"background", {s.background[0], s.background[1],
                              s.background[2]}},
              {"camera", s.active_camera},
              {"view_from", view_from},
              {"programs", std::move(programs)},
              {"objects", std::move(objs)}};
}

Result<Json>
Controller::export_scene(ProjectId pid, AssetId aid, const fs::path& out,
                         const std::string& format, std::int64_t frame)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(const project::Asset a, p->asset(aid));
  // A mesh or a cloud alone: a scene of it.
  Scene s;
  Rational rate{24, 1};
  if (is_scene(a)) {
    s = *a.scene;
    if (a.rate.num > 0) { rate = a.rate; }
  } else if (a.kind == AssetKind::Mesh || a.kind == AssetKind::Gaussians) {
    SceneObject o;
    o.id = "obj1";
    o.name = fs::path(a.name).stem().string();
    o.kind = a.kind == AssetKind::Mesh ? SceneObjectKind::Mesh
                                       : SceneObjectKind::Gaussians;
    o.source = aid.str();
    s.objects.push_back(o);
  } else {
    return make_error(Code::InvalidArgument, msg::kNotScene,
                      {{"name", a.name}});
  }
  if (format == "glb") {
    std::map<std::string, media::MeshData> meshes;
    // Each source's record read once (scene_plan's).
    std::map<AssetId, std::pair<project::Asset, project::AssetVersion>> read;
    bool any = false;
    for (const auto& o : s.objects) {
      if (o.kind == SceneObjectKind::Mesh) {
        const auto src = AssetId::parse(o.source);
        if (!src) { continue; }
        auto it = read.find(*src);
        if (it == read.end()) {
          VALTZ_ASSIGN(project::Asset sa, p->asset(*src));
          VALTZ_ASSIGN(project::AssetVersion sv, p->version(*src));
          it = read.emplace(*src, std::pair{std::move(sa), std::move(sv)})
                   .first;
        }
        VALTZ_ASSIGN(const fs::path cached,
                     scene_cache_(*p, it->second.first, it->second.second,
                                  "vmesh3", o.source_node));
        VALTZ_ASSIGN(media::MeshData m, media::read_vmesh(cached));
        meshes.emplace(o.id, std::move(m));
        any = true;
      }
      any = any || o.kind == SceneObjectKind::Primitive ||
            o.kind == SceneObjectKind::Camera ||
            o.kind == SceneObjectKind::Light;
    }
    if (!any) {
      return make_error(Code::InvalidArgument, msg::kSceneGlbEmpty,
                        {{"name", a.name}});
    }
    VALTZ_ASSIGN(const media::GlbExport ex,
                 media::write_scene_glb(s, meshes,
                                        static_cast<double>(rate.num) /
                                            rate.den,
                                        out));
    return Json{{"format", "glb"}, {"nodes", ex.nodes},
                {"meshes", ex.meshes}, {"cameras", ex.cameras},
                {"lights", ex.lights}, {"left_out", ex.left_out},
                {"frames", ex.frames}};
  }
  if (format == "ply") {
    std::vector<media::Splats> clouds;
    std::vector<std::string> ids;
    double moving_for = 0;
    for (const auto& o : s.objects) {
      if (o.kind != SceneObjectKind::Gaussians || !o.visible) { continue; }
      const auto src = AssetId::parse(o.source);
      if (!src) { continue; }
      VALTZ_ASSIGN(media::Splats sp, scene_splats_(*p, *src));
      if (sp.moving) { moving_for = std::max(moving_for, sp.duration); }
      clouds.push_back(std::move(sp));
      ids.push_back(o.id);
    }
    if (clouds.empty()) {
      return make_error(Code::InvalidArgument, msg::kScenePlyEmpty,
                        {{"name", a.name}});
    }
    // One frame's clouds, placed, a moving one baked at its time there.
    auto write_frame = [&](std::int64_t f, const fs::path& to,
                           std::size_t* n, bool* kept) -> Status {
      std::vector<media::Splats> baked(clouds.size());
      std::vector<std::pair<const media::Splats*, media::Mat4>> in;
      *n = 0;
      for (std::size_t i = 0; i < clouds.size(); ++i) {
        const media::Splats* c = &clouds[i];
        if (c->moving) {
          baked[i] = media::bake_splats(
              *c, moving_time(f, c->duration, rate));
          c = &baked[i];
        }
        in.emplace_back(c, s.world(ids[i], static_cast<double>(f)));
        *n += c->count;
      }
      return media::write_splats_ply(in, to, kept);
    };
    bool kept = false;
    std::size_t n = 0;
    if (moving_for <= 0 || frame >= 0) {
      VALTZ_TRY(write_frame(std::max<std::int64_t>(frame, 0), out, &n,
                            &kept));
      Json r{{"format", "ply"}, {"clouds", clouds.size()},
             {"gaussians", n}, {"sh_kept", kept}};
      if (moving_for > 0) { r["frame"] = frame; }
      return r;
    }
    // Moving: every frame of the scene, baked, numbered from 1.
    const std::int64_t frames = std::max<std::int64_t>(
        {is_scene(a) ? a.timeline_frames : 1, s.last_key() + 1,
         moving_frames(moving_for, rate)});
    const std::string stem = out.stem().string();
    const fs::path dir = out.parent_path();
    Json files = Json::array();
    std::size_t first = 0;
    for (std::int64_t f = 0; f < frames; ++f) {
      const fs::path to = dir / std::format("{}-{:04}.ply", stem, f + 1);
      VALTZ_TRY(write_frame(f, to, &n, &kept));
      if (f == 0) { first = n; }
      files.push_back(to.filename().string());
    }
    return Json{{"format", "ply"}, {"clouds", clouds.size()},
                {"frames", frames}, {"files", files},
                {"gaussians", first}, {"sh_kept", kept}, {"baked", true}};
  }
  return make_error(Code::InvalidArgument, msg::kSceneExportFormat);
}

}  // namespace valtz
