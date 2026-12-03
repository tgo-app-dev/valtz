// Favor's Custom values SAVED IN THE PROJECT (DESIGN §10a Favor): a TUNE
// is a text asset -- its words a small JSON document, readable and kept
// as any text is -- tagged "tune", in the Tunes folder. It names the
// model it was set for: Custom's options are a model's own (its LoRAs,
// steps, shifts), so a tune is loaded back only where that model runs.
// What it holds is what the panel had settled, as a request carries it;
// loaded, the core settles it again for this Mac (an option it cannot
// have here is shown off, as ever).

#include "valtz/controller/controller.h"

#include "valtz/base/message.h"
#include "valtz/base/text.h"

#include <algorithm>

namespace valtz {

namespace {

constexpr const char* kTuneTag = "tune";
constexpr const char* kTuneFolderRole = "tunes";
constexpr const char* kTuneFolderName = "Tunes";
constexpr int kTuneFormat = 1;

bool
is_tune(const project::Asset& a)
{
  return a.kind == project::AssetKind::Text &&
         std::ranges::find(a.tags, std::string(kTuneTag)) != a.tags.end();
}

// Its document, or why not.
Result<Json>
tune_document(const project::Project& p, const project::Asset& a)
{
  if (!is_tune(a)) {
    return make_error(Code::InvalidArgument, msg::kNotATune,
                      {{"name", a.name}});
  }
  VALTZ_ASSIGN(std::string text, p.read_text(a.id));
  Json d = Json::parse(text, nullptr, /*allow_exceptions=*/false);
  if (!d.is_object() || jget<std::string>(d, "model", "").empty() ||
      !d.contains("values") || !d["values"].is_object()) {
    return make_error(Code::InvalidArgument, msg::kNotATune,
                      {{"name", a.name}});
  }
  return d;
}

}  // namespace

Result<Json>
Controller::tune_op(ProjectId pid, const Json& req)
{
  const std::string action = jget<std::string>(req, "action", "");
  const std::string model = jget<std::string>(req, "model", "");
  auto model_name = [&](const std::string& id) {
    const auto* m = _catalog.find(id);
    return m != nullptr && !m->name.empty() ? m->name : id;
  };

  if (action == "save") {
    auto undo = command_(pid, "tune.save");
    project::Project* p = project(pid);
    if (!p) {
      return make_error(Code::NotFound, msg::kProjectNotOpen);
    }
    if (_catalog.find(model) == nullptr) {
      return make_error(Code::InvalidArgument, msg::kUnknownModel,
                        {{"model", model}});
    }
    const Json values = req.contains("values") && req["values"].is_object()
                            ? req["values"]
                            : Json::object();
    Json doc = {{"valtz_tune", kTuneFormat},
                {"model", model},
                {"model_name", model_name(model)},
                {"values", values}};
    const std::string base = jget<std::string>(req, "preference", "");
    if (!base.empty()) {
      doc["preference"] = base;
    }
    std::string name = jget<std::string>(req, "name", "");
    if (name.empty()) {
      name = model_name(model) + " tune";
    }
    // Made under a name of its own, then named unique among the assets
    // ("Krea 2 Turbo tune (2)": rename_unique keeps a name it has).
    VALTZ_ASSIGN(project::Asset made,
                 p->add_text(AssetId::make().str(), to_text(doc, 2),
                             {kTuneTag}));
    (void)p->rename_unique(made.id, name, 120);
    // In the Tunes folder -- found by its role, whatever it was renamed;
    // made the first time.
    if (auto folders = p->folders(); folders.ok()) {
      std::string folder;
      for (const auto& f : *folders) {
        if (jget<std::string>(f, "role", "") == kTuneFolderRole) {
          folder = jget<std::string>(f, "id", "");
        }
      }
      if (folder.empty()) {
        folder = AssetId::make().str();
        folders->push_back({{"id", folder},
                            {"name", kTuneFolderName},
                            {"role", kTuneFolderRole}});
        if (!p->set_folders(*folders).ok()) {
          folder.clear();
        }
      }
      if (!folder.empty()) {
        (void)p->set_asset_folder(made.id, folder);
      }
    }
    post_("assets.changed", JobId{}, {{"project", pid},
                                      {"asset", made.id},
                                      {"reason", "added"}});
    VALTZ_ASSIGN(project::Asset now, p->asset(made.id));
    return Json{{"asset", made.id.str()}, {"name", now.name}};
  }

  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  // Every tune of the project, newest first -- each with its model and
  // whether it is `model`'s (none given: all are).
  if (action == "list") {
    VALTZ_ASSIGN(auto assets, p->assets());
    Json out = Json::array();
    for (const auto& a : assets) {
      if (!is_tune(a)) {
        continue;
      }
      auto d = tune_document(*p, a);
      if (!d.ok()) {
        continue;
      }
      const std::string m = jget<std::string>(*d, "model", "");
      out.push_back({{"asset", a.id.str()},
                     {"name", a.name},
                     {"model", m},
                     {"model_name", model_name(m)},
                     {"matches", model.empty() || m == model}});
    }
    std::ranges::reverse(out);
    return Json{{"tunes", std::move(out)}};
  }
  // One tune's values, for `model` -- refused for another's.
  if (action == "read") {
    const auto id = AssetId::parse(jget<std::string>(req, "asset", ""));
    if (!id) {
      return make_error(Code::InvalidArgument, "which tune?");
    }
    VALTZ_ASSIGN(project::Asset a, p->asset(*id));
    VALTZ_ASSIGN(Json d, tune_document(*p, a));
    const std::string m = jget<std::string>(d, "model", "");
    if (!model.empty() && m != model) {
      return make_error(Code::InvalidArgument, msg::kTuneOtherModel,
                        {{"name", a.name}, {"model", model_name(m)}});
    }
    Json out = {{"asset", a.id.str()},
                {"name", a.name},
                {"model", m},
                {"values", d["values"]}};
    if (d.contains("preference")) {
      out["preference"] = d["preference"];
    }
    return out;
  }
  return make_error(Code::InvalidArgument, "unknown tune action");
}

}  // namespace valtz
