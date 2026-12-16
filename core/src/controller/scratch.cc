// THE SCRATCH TRAY (DESIGN §10a Gen): the Gen screen's generations are
// no part of the project until the person ACCEPTS them. A generation asked
// with `scratch` is tagged so -- its prompt too, while nothing but scratch
// is made from it -- and shown in the tray (tag "tray"), not in Assets or
// the Atlas. Accepted, it and what it was made from (its prompt, its
// references, a reference's own chain) lose the tag: the project's from
// then on. It stays in the tray until the tray is cleared; clearing it
// removes what was never accepted.

#include "valtz/controller/controller.h"

#include "valtz/base/log.h"
#include "valtz/db/lmdb.h"

#include <algorithm>
#include <deque>
#include <mutex>
#include <string>
#include <set>

namespace valtz {

namespace {

constexpr const char* kScratchTag = project::kScratchTag;
constexpr const char* kTrayTag = "tray";

bool
has_tag(const project::Asset& a, std::string_view t)
{
  return std::ranges::find(a.tags, t) != a.tags.end();
}

}  // namespace

bool
Controller::is_scratch(const project::Asset& a)
{
  return has_tag(a, kScratchTag);
}

Status
Controller::scratch_made_(project::Project& p, ProjectId pid, AssetId made,
                          AssetId prompt, bool scratch)
{
  if (!scratch) {
    // Made in the project from a scratch picture (one sent to the row
    // from the tray): what it was made from is the project's now.
    return unscratch_chain_(p, pid, made, /*inputs_only=*/true);
  }
  VALTZ_TRY(p.update_asset(made, [&](project::Asset& a) -> Status {
    if (!has_tag(a, kScratchTag)) {
      a.tags.push_back(kScratchTag);
    }
    if (!has_tag(a, kTrayTag)) {
      a.tags.push_back(kTrayTag);
    }
    return ok_status();
  }));
  // Its prompt, while all that is made from it is scratch: one made
  // anything accepted, or the project's own, stays the project's.
  if (!prompt.is_nil()) {
    VALTZ_ASSIGN(project::Asset pa, p.asset(prompt));
    if (!has_tag(pa, kScratchTag)) {
      VALTZ_ASSIGN(auto deps, p.dependents(prompt, false));
      bool all = true;
      for (const auto& d : deps) {
        auto da = p.asset(d);
        if (!da.ok() || !has_tag(*da, kScratchTag)) {
          all = false;
          break;
        }
      }
      if (all) {
        VALTZ_TRY(p.update_asset(prompt, [&](project::Asset& a) {
          a.tags.push_back(kScratchTag);
          return ok_status();
        }));
      }
    }
  }
  post_("assets.changed", JobId{},
        {{"project", pid}, {"asset", made}, {"reason", "scratch"}});
  return ok_status();
}

Status
Controller::unscratch_chain_(project::Project& p, ProjectId pid, AssetId from,
                             bool inputs_only)
{
  std::deque<AssetId> todo{from};
  std::set<AssetId> seen;
  bool changed = false;
  while (!todo.empty()) {
    const AssetId id = todo.front();
    todo.pop_front();
    if (!seen.insert(id).second) {
      continue;
    }
    auto a = p.asset(id);
    if (!a.ok()) {
      continue;
    }
    const bool self = id == from;
    if (has_tag(*a, kScratchTag) && !(self && inputs_only)) {
      VALTZ_TRY(p.update_asset(id, [&](project::Asset& r) {
        std::erase(r.tags, std::string(kScratchTag));
        return ok_status();
      }));
      changed = true;
      if (is_plan(*a) && a->folder.empty()) {
        file_plan_(p, id);
      }
    } else if (!self && !has_tag(*a, kScratchTag)) {
      // The project's already: so is what it was made from.
      continue;
    }
    // What it was made from: its recipe's inputs, a composition's layers.
    if (!a->recipe.is_nil()) {
      if (auto r = p.recipe(a->recipe); r.ok()) {
        for (const auto& in : r->inputs) {
          todo.push_back(in.asset);
        }
      }
    }
    for (const auto& l : a->layers) {
      if (l.source) {
        todo.push_back(*l.source);
      }
    }
    // A multi-shot plan's media -- its row, guides, pins; not its takes,
    // results of their own -- and the plan a timeline was made by.
    if (is_plan(*a)) {
      for (const auto& m : plan_media_(p, id)) {
        todo.push_back(m);
      }
    } else if (const auto by = AssetId::parse(
                   jget<std::string>(a->extra, "plan", ""))) {
      todo.push_back(*by);
    }
  }
  if (changed) {
    post_("assets.changed", JobId{},
          {{"project", pid}, {"asset", from}, {"reason", "accepted"}});
  }
  return ok_status();
}

Status
Controller::mark_scratch(ProjectId pid, AssetId aid, bool tray)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  // The project's own composition never goes to the tray: scratch, it
  // would be cleared with it and hidden from Assets.
  if (auto comp = p->composition(); comp.ok() && *comp && **comp == aid) {
    return make_error(Code::InvalidArgument, msg::kScratchIsProjects);
  }
  VALTZ_TRY(p->update_asset(aid, [&](project::Asset& a) -> Status {
    if (!has_tag(a, kScratchTag)) {
      a.tags.push_back(kScratchTag);
    }
    if (tray && !has_tag(a, kTrayTag)) {
      a.tags.push_back(kTrayTag);
    }
    return ok_status();
  }));
  post_("assets.changed", JobId{},
        {{"project", pid}, {"asset", aid}, {"reason", "scratch"}});
  return ok_status();
}

Status
Controller::accept_scratch(ProjectId pid, AssetId aid)
{
  auto undo = command_(pid, "scratch.accept", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  (void)a;
  return unscratch_chain_(*p, pid, aid, /*inputs_only=*/false);
}

Result<int>
Controller::clear_scratch_tray(ProjectId pid)
{
  auto undo = command_(pid, "scratch.clear");
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  return empty_tray_(*p, pid);
}

Status
Controller::drop_scratch(ProjectId pid, AssetId aid)
{
  auto undo = command_(pid, "scratch.drop", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (!has_tag(a, kScratchTag)) {
    VALTZ_TRY(p->update_asset(aid, [&](project::Asset& r) {
      std::erase(r.tags, std::string(kTrayTag));
      return ok_status();
    }));
  } else {
    // Made from, or shown by a layer (a picture marked up, its copy).
    VALTZ_ASSIGN(auto deps, p->dependents(aid, false));
    VALTZ_ASSIGN(auto all, p->assets());
    const bool shown = std::ranges::any_of(all, [&](const auto& o) {
      return o.id != aid && std::ranges::any_of(o.layers, [&](const auto& l) {
        return l.source == aid;
      });
    });
    if (!deps.empty() || shown) {
      return make_error(Code::Busy, msg::kAssetInUse, {{"name", a.name}});
    }
    if (auto st = p->remove_asset(aid); !st.ok()) {
      return st.error().code == Code::Busy
                 ? make_error(Code::Busy, msg::kAssetInUse,
                              {{"name", a.name}})
                 : st;
    }
  }
  post_("assets.changed", JobId{},
        {{"project", pid}, {"asset", aid}, {"reason", "tray"}});
  return ok_status();
}

void
Controller::empty_tray_at_close_(ProjectId pid)
{
  project::Project* p = project(pid);
  if (!p) {
    return;
  }
  // No change anyone undoes, nor one that makes it unsaved: what goes was
  // never saved.
  db::Env::Unjournaled quiet;
  if (auto r = empty_tray_(*p, pid); r.ok() && *r > 0) {
    VALTZ_LOG_INFO("project", "closed: {} scratch result(s) not accepted, "
                   "removed", *r);
  }
}

Result<int>
Controller::empty_tray_(project::Project& pr, ProjectId pid)
{
  project::Project* p = &pr;
  VALTZ_ASSIGN(auto all, p->assets());
  // Accepted ones leave the tray, kept: the project's.
  for (const auto& a : all) {
    if (has_tag(a, kTrayTag) && !has_tag(a, kScratchTag)) {
      VALTZ_TRY(p->update_asset(a.id, [&](project::Asset& r) {
        std::erase(r.tags, std::string(kTrayTag));
        return ok_status();
      }));
    }
  }
  // What was never accepted goes, what is made from it first -- a
  // scratch picture sent to the row as another's reference, a prompt --
  // until nothing more can: one still in use (a task under way) stays.
  // Never what the project uses, whatever its tag: its composition, a
  // layer's source, an input of what it keeps (Project::scratch_assets).
  VALTZ_ASSIGN(const auto unused, p->scratch_assets());
  std::vector<AssetId> left(unused.begin(), unused.end());
  int removed = 0;
  for (bool more = true; more && !left.empty();) {
    more = false;
    for (auto it = left.begin(); it != left.end();) {
      auto deps = p->dependents(*it, false);
      if (deps.ok() && deps->empty() && p->remove_asset(*it).ok()) {
        post_("assets.changed", JobId{},
              {{"project", pid}, {"asset", *it}, {"reason", "removed"}});
        it = left.erase(it);
        ++removed;
        more = true;
      } else {
        ++it;
      }
    }
  }
  post_("assets.changed", JobId{}, {{"project", pid}, {"reason", "tray"}});
  return removed;
}

// ---- a batch's pictures, stopped one by one -----------------------------

Result<Json>
Controller::stop_batch_pictures(JobId job, const std::vector<int>& which)
{
  if (which.empty()) {
    return make_error(Code::InvalidArgument, "no picture named");
  }
  Json images = Json::array();
  for (int i : which) {
    images.push_back(i);
  }
  VALTZ_ASSIGN(Json r, _engine->job_command(job, "stop_images",
                                            {{"images", images}}));
  // vpipe's own word on what is stopped: what it refused (a picture
  // already made) is not.
  std::lock_guard lk(_batch_mu);
  auto& set = _batch_stopped[job];
  for (const auto& s : jget(r, "stopped", Json::array())) {
    if (s.is_number_integer()) {
      set.insert(s.get<int>());
    }
  }
  return r;
}

bool
Controller::batch_stopped_(JobId job, std::string_view output)
{
  if (!output.starts_with("picture-")) {
    return false;
  }
  int i = -1;
  try {
    i = std::stoi(std::string(output.substr(8)));
  } catch (...) {
    return false;
  }
  std::lock_guard lk(_batch_mu);
  auto it = _batch_stopped.find(job);
  return it != _batch_stopped.end() && it->second.contains(i);
}

void
Controller::ask_batch_seeds_(JobId job)
{
  {
    std::lock_guard lk(_batch_mu);
    if (_batch_seeds_asked.contains(job)) {
      return;
    }
  }
  auto rec = _jobs.get(job);
  if (!rec || rec->companions.empty() ||
      jget<std::string>(rec->recipe.params, "batch_seeds", "") != "random") {
    return;
  }
  {
    std::lock_guard lk(_batch_mu);
    if (!_batch_seeds_asked.insert(job).second) {
      return;
    }
  }
  // Answered within a DiT block while it denoises: off this thread, which
  // carries the job's events.
  std::lock_guard lk(_bg_mu);
  _bg.emplace_back([this, job] {
    auto r = _engine->job_command(job, "batch_status", Json::object());
    if (!r.ok()) {
      VALTZ_LOG_WARN("build", "job {}: its batch's seeds not read: {}",
                     job.str(), r.error().message);
      // Not taking commands yet: asked again at its next event.
      if (r.code() == Code::NotFound) {
        std::lock_guard lk2(_batch_mu);
        _batch_seeds_asked.erase(job);
      }
      return;
    }
    std::vector<std::int64_t> seeds;
    for (const auto& s : jget(*r, "seeds", Json::array())) {
      seeds.push_back(s.is_number() ? s.get<std::int64_t>() : -1);
    }
    std::lock_guard lk2(_batch_mu);
    _batch_seeds[job] = std::move(seeds);
  });
}

std::optional<std::int64_t>
Controller::batch_seed_(JobId job, std::string_view output)
{
  if (!output.starts_with("picture-")) {
    return std::nullopt;
  }
  std::size_t i = 0;
  try {
    i = static_cast<std::size_t>(std::stoi(std::string(output.substr(8))));
  } catch (...) {
    return std::nullopt;
  }
  std::lock_guard lk(_batch_mu);
  auto it = _batch_seeds.find(job);
  if (it == _batch_seeds.end() || i >= it->second.size() ||
      it->second[i] < 0) {
    return std::nullopt;
  }
  return it->second[i];
}

void
Controller::drop_unmade_batch_(JobId job)
{
  {
    std::lock_guard lk(_batch_mu);
    _batch_stopped.erase(job);
    _batch_seeds.erase(job);
    _batch_seeds_asked.erase(job);
  }
  auto rec = _jobs.get(job);
  if (!rec || rec->companions.empty()) {
    return;
  }
  project::Project* p = project(rec->project);
  if (!p) {
    return;
  }
  // Each of its pictures that never came: its asset goes, in the job's
  // command -- nothing of it was made.
  auto undo = join_(rec->project, job);
  std::vector<AssetId> all{rec->asset};
  for (const auto& c : rec->companions) {
    all.push_back(c.second);
  }
  for (const auto& id : all) {
    auto a = p->asset(id);
    if (a.ok() && a->head == 0 && p->remove_asset(id).ok()) {
      post_("assets.changed", job, {{"project", rec->project},
                                    {"asset", id},
                                    {"reason", "removed"}});
    }
  }
}

void
Controller::drop_unmade_scratch_(JobId job)
{
  auto rec = _jobs.get(job);
  if (!rec) {
    return;
  }
  project::Project* p = project(rec->project);
  if (!p) {
    return;
  }
  // A generation of the Gen screen's that failed or was stopped: what
  // it never made goes -- the tray and the stage left with nothing to
  // remove by hand. A scratch asset alone, with no version: anything
  // made, or of the project's, stays.
  std::vector<AssetId> all{rec->asset};
  for (const auto& c : rec->companions) {
    all.push_back(c.second);
  }
  auto undo = join_(rec->project, job);
  for (const auto& id : all) {
    auto a = p->asset(id);
    if (a.ok() && a->head == 0 && has_tag(*a, kScratchTag) &&
        p->remove_asset(id).ok()) {
      post_("assets.changed", job, {{"project", rec->project},
                                    {"asset", id},
                                    {"reason", "removed"}});
    }
  }
}

}  // namespace valtz
