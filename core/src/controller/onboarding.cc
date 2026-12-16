// THE INTRO's SETUP (DESIGN §10e): what each use a person chooses at
// Valtz's first launch needs downloaded -- one starter model a use, the
// plans of all of them merged, each model once, the drive they go to.
// Downloads themselves are the person's (Settings' download, the same
// jobs); this only says what they would be.

#include "valtz/base/paths.h"
#include "valtz/controller/controller.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace valtz {

namespace {

// The free bytes where a folder that may not be there yet would be.
std::uint64_t
free_at(fs::path p)
{
  std::error_code ec;
  while (!p.empty() && !fs::exists(p, ec)) {
    const fs::path up = p.parent_path();
    if (up == p) {
      break;
    }
    p = up;
  }
  const auto sp = fs::space(p, ec);
  return ec ? 0 : sp.available;
}

// What the person keeps free past a download: a full disk fails jobs.
constexpr std::uint64_t kKeepFree = 10'000'000'000ull;

}  // namespace

Json
Controller::onboarding_plan(const std::vector<std::string>& uses) const
{
  const auto whole = [&](const models::ModelEntry& e) {
    return ready_(e) && !_store->info(e).frame;
  };
  const auto fits = [&](const models::ModelEntry& e) {
    return e.min_ram_gb <= _hw.ram_gb() && e.quantize_from.empty() &&
           !e.by_name;
  };
  // A starter from `order`: its `first` where this Mac runs it, else one
  // ready here (a quantized variant made here too), else the first this
  // Mac runs that is not gated, else the first it runs.
  const auto starter = [&](const std::vector<std::string>& order,
                           bool first = false)
      -> const models::ModelEntry* {
    if (first && !order.empty()) {
      if (const auto* e = _catalog.find(order.front()); e && fits(*e)) {
        return e;
      }
    }
    for (const auto& id : order) {
      if (const auto* e = _catalog.find(id); e && whole(*e)) {
        return e;
      }
    }
    const models::ModelEntry* gated = nullptr;
    for (const auto& id : order) {
      const auto* e = _catalog.find(id);
      if (e == nullptr || !fits(*e)) {
        continue;
      }
      if (!e->gated) {
        return e;
      }
      if (!gated) {
        gated = e;
      }
    }
    return gated;
  };
  // Pictures: Qwen-Image 2.1 Turbo first, already here or not -- no
  // Hugging Face token to give (Krea 2 Turbo, Auto's first, is gated),
  // and it edits too -- then Auto's order.
  std::vector<std::string> image = {"qwen-image-2.1-turbo"};
  for (const auto& id : _catalog.auto_order("image", "generate")) {
    if (std::ranges::find(image, id) == image.end()) {
      image.push_back(id);
    }
  }
  const auto& video = _catalog.auto_order("video", "generate");
  // Speech: a voice cloned or a script performed; songs: sung.
  const std::vector<std::string> voice = {"moss-tts-v1.5-w8g64",
                                          "moss-tts-v1.5", "drama-3-int4",
                                          "drama-3"};
  const std::vector<std::string> music = {"yue2-3b", "ace-music-v1-flash",
                                          "minimax-music3"};

  Json picks = Json::array();
  // Each model once: its plan's line, the uses needing it.
  std::map<std::string, Json> lines;
  std::vector<std::string> order;
  for (const auto& use : uses) {
    const models::ModelEntry* m =
        use == "image"   ? starter(image, true)
        : use == "video" ? starter(video)
        : use == "voice" ? starter(voice)
        : use == "music" ? starter(music)
        : use == "agent" ? assistant_model()
                         : nullptr;
    if (m == nullptr) {
      picks.push_back({{"use", use}, {"model", ""},
                       {"why", "nothing of it runs on this Mac"}});
      continue;
    }
    // What it does better with, in the plan: its live preview, Favor's
    // few-step LoRAs, the eyes of a helper -- not a lossy fast decoder.
    PlanAsk ask;
    const Json first = download_plan(m->id);
    for (const auto& o : jget(first, "optional", Json::array())) {
      const auto* oe = _catalog.find(jget<std::string>(o, "id", ""));
      if (oe && (oe->role == "preview" || oe->role == "lora" ||
                 oe->id == m->eyes)) {
        ask.with.push_back(oe->id);
      }
    }
    const Json plan = ask.with.empty() ? first : download_plan(m->id, ask);
    picks.push_back({{"use", use}, {"model", m->id}, {"name", m->name},
                     {"ready", jget(plan, "ready", false)},
                     {"gated", m->gated},
                     {"about", jget<std::string>(plan, "about", "")}});
    for (const auto& it : jget(plan, "needs", Json::array())) {
      const auto id = jget<std::string>(it, "id", "");
      auto [at, made] = lines.try_emplace(id, it);
      if (made) {
        at->second["uses"] = Json::array();
        order.push_back(id);
      }
      Json& u = at->second["uses"];
      if (std::find(u.begin(), u.end(), Json(use)) == u.end()) {
        u.push_back(use);
      }
    }
  }

  // What each still takes: its size less what came down of it (a paused
  // download goes on from there); measured sizes exact, the rest about.
  Json items = Json::array();
  Json to_download = Json::array();
  Json gated = Json::array();
  std::uint64_t need = 0, credited = 0;
  bool estimated = false;
  for (const auto& id : order) {
    Json it = lines[id];
    const auto* e = _catalog.find(id);
    const auto st = jget<std::string>(it, "state", "");
    const auto info = _store->info(*e);
    const auto total =
        static_cast<std::uint64_t>(std::llround(e->disk_gb * 1e9));
    std::uint64_t have = 0;
    if (st == "partial" && !info.frame) {
      have = std::min(info.bytes, total);
    }
    it["bytes"] = total;
    it["linked"] = info.linked;
    if (st == "to_download" || st == "partial") {
      it["needs_bytes"] = total - have;
      need += total - have;
      credited += have;
      estimated = estimated || !e->disk_measured;
      to_download.push_back(id);
      if (e->gated) {
        gated.push_back(id);
      }
    } else {
      it["needs_bytes"] = 0;
    }
    items.push_back(std::move(it));
  }

  // Where it goes: the models folder's drive.
  const fs::path dest = _store->download_root();
  const auto vol = volume_info(dest);
  const std::uint64_t free = free_at(dest);
  const std::uint64_t after = free > need ? free - need : 0;
  return {{"uses", std::move(picks)},
          {"items", std::move(items)},
          {"to_download", std::move(to_download)},
          {"gated", std::move(gated)},
          {"download_bytes", need},
          {"credited_bytes", credited},
          {"estimated", estimated},
          {"destination",
           {{"path", dest.string()},
            {"drive", vol.name},
            {"internal", vol.internal},
            {"network", vol.network},
            {"free_bytes", free},
            {"after_bytes", after},
            {"keep_bytes", kKeepFree},
            {"short", need > 0 && free < need + kKeepFree}}}};
}

}  // namespace valtz
