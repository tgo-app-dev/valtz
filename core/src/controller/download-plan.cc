// A DOWNLOAD PLANNED (DESIGN §9b): what a model needs to RUN here --
// everything its catalog entry names beside it, and what those name in
// turn -- so that once what the plan lists is down, the feature is
// ready; what it needs ONE of, chosen; what it does better with (a live
// preview, a fast decoder, the few-step LoRA Favor's Fast runs), offered;
// what else does its work (two refiners for one high-res pass); and what
// it gains from another download (a video model's 2K pass). The agent
// shows it to the person and downloads what they approve
// (download_model); valtzctl prints it (`download <id> --plan`).

#include "valtz/base/text.h"
#include "valtz/controller/controller.h"
#include "valtz/models/tuning.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace valtz {

namespace {

// The free bytes where a folder that may not be there yet would be: of
// the nearest folder up that is.
std::uint64_t
free_bytes_at(fs::path p)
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

// Its notes' first sentence.
std::string
first_sentence(std::string_view notes)
{
  std::string_view s = notes;
  if (const auto dot = s.find(". "); dot != std::string_view::npos) {
    s = s.substr(0, dot + 1);
  }
  if (s.size() <= 240) {
    return std::string(s);
  }
  return std::string(utf8_prefix(s, 240)) + "...";
}

// GB to a tenth -- a hundredth under one (a TAE's 0.02).
double
gb1(double v)
{
  return v < 1 ? std::round(v * 100.0) / 100.0 : std::round(v * 10.0) / 10.0;
}

// Each string of a catalog block, with the keys it lies under
// ("vpipe.hyperflow_flash.dit"): where one entry names another.
void
strings_in(const Json& j, const std::string& at,
           const std::function<void(const std::string&,
                                    const std::string&)>& f)
{
  if (j.is_string()) {
    f(j.get<std::string>(), at);
  } else if (j.is_array()) {
    for (const auto& v : j) {
      strings_in(v, at, f);
    }
  } else if (j.is_object()) {
    for (auto it = j.begin(); it != j.end(); ++it) {
      strings_in(it.value(), at.empty() ? it.key() : at + "." + it.key(),
                 f);
    }
  }
}

// A DiT run IN PLACE of a video model's own, the blocks of its engine
// that name it -- and Custom's switch that runs it: of that model its
// FRAME alone is needed (catalog `frame`: its configuration, laid from
// its text encoder's files, no download).
struct InPlace {
  std::string_view block;  // under engine.vpipe
  std::string_view label;  // the switch, as the agent names options
};
constexpr InPlace kInPlace[] = {{"hyperflow_flash", "HyperFlow H3 Flash"},
                                {"pi_h3", "pi-H3"},
                                {"ultraframe", "DWD UltraFrame"}};

const InPlace*
in_place_at(std::string_view at)
{
  for (const auto& p : kInPlace) {
    const std::string pre = std::format("vpipe.{}.", p.block);
    if (at.starts_with(pre)) {
      return &p;
    }
  }
  return nullptr;
}

// pi-H3's adapters, the release's recommendation first (4 steps, DWD).
std::vector<std::string>
pi_adapters(const Json& pi)
{
  std::vector<std::string> out;
  const Json a = jget(pi, "adapters", Json::object());
  for (const char* k : {"4-dwd", "4", "2-dwd", "2"}) {
    if (const auto id = jget<std::string>(a, k, ""); !id.empty()) {
      out.push_back(id);
    }
  }
  for (auto it = a.begin(); a.is_object() && it != a.end(); ++it) {
    if (it.value().is_string() &&
        std::ranges::find(out, it.value().get<std::string>()) == out.end()) {
      out.push_back(it.value().get<std::string>());
    }
  }
  return out;
}

// A model that MAKES something of its own -- not a live preview, which
// shows another's work as it goes.
bool
makes_something(const models::ModelEntry& m)
{
  return std::ranges::any_of(m.capabilities, [](models::Capability c) {
    return c != models::Capability::LivePreview;
  });
}

// A model an ADD-ON runs on, and where that model's entry names it.
struct Host {
  const models::ModelEntry* m = nullptr;
  std::string at;
  const InPlace* in_place = nullptr;  // its DiT in place of the model's
};

// What an add-on -- a LoRA, a DiT, a VAE, an encoder, a drafter, a
// preview, a table, a maker's guide -- RUNS ON: the models that make
// something whose entry names it (its engine block, live preview, eyes,
// needs, what comes with it; a guide by the key Enhance reads it by).
// Named by none, the one model of its family that makes something.
std::vector<Host>
hosts_of(const models::Catalog& cat, const models::ModelEntry& a)
{
  std::vector<Host> out;
  const Json provides = jget(a.prompting, "provides", Json::object());
  const auto names_it = [&](const std::string& s) {
    return !s.empty() &&
           (s == a.id || s == a.version_of ||
            (provides.is_object() && provides.contains(s)));
  };
  for (const auto& m : cat.models()) {
    // Not one made here from another (a quantized pack): its download
    // is the other's.
    if (!makes_something(m) || m.id == a.id || !m.quantize_from.empty()) {
      continue;
    }
    std::string at;
    const auto see = [&](const std::string& s, const std::string& where) {
      if (at.empty() && names_it(s)) {
        at = where;
      }
    };
    strings_in(m.engine, "", see);
    strings_in(m.prompting, "prompting", see);
    see(m.preview_with, "preview_with");
    see(m.eyes, "eyes");
    strings_in(Json(m.requires_models), "requires", see);
    strings_in(Json(m.requires_one_of), "requires_one_of", see);
    strings_in(Json(m.comes_with), "comes_with", see);
    if (!at.empty()) {
      const auto* p = in_place_at(at);
      out.push_back({&m, at, p && !m.frame.empty() ? p : nullptr});
    }
  }
  if (out.empty() && !a.family.empty()) {
    const models::ModelEntry* only = nullptr;
    int makers = 0;
    for (const auto& m : cat.models()) {
      if (m.family == a.family && makes_something(m) &&
          m.quantize_from.empty()) {
        only = &m;
        ++makers;
      }
    }
    if (makers == 1) {
      out.push_back({only, "family", nullptr});
    }
  }
  return out;
}

}  // namespace

Json
Controller::download_plan(const std::string& id, const PlanAsk& ask) const
{
  const models::ModelEntry* asked = _catalog.find(id);
  if (asked == nullptr) {
    return Json{{"error", std::format("no model '{}'", id)}};
  }
  if (!asked->versions.empty()) {
    asked = version_in_use(*asked);
  }
  const auto state = [&](const models::ModelEntry& m) -> std::string {
    if (downloading(m.id)) {
      return "downloading";
    }
    const auto info = _store->info(m);
    switch (info.state) {
    case models::InstallState::Installed:
      // Its configuration alone (catalog `frame`): its weights to come.
      return info.frame ? "to_download" : "here";
    case models::InstallState::Partial:
      return "partial";
    default:
      return "to_download";
    }
  };
  const auto present = [&](const models::ModelEntry& m) {
    const auto s = state(m);
    return s == "here" || s == "downloading";
  };
  const std::set<std::string> choose(ask.choose.begin(), ask.choose.end());
  const std::set<std::string> with(ask.with.begin(), ask.with.end());

  Json items = Json::array();
  Json choices = Json::array();
  Json optional = Json::array();
  std::set<std::string> seen, offered;
  std::vector<const models::ModelEntry*> order;
  std::function<void(const models::ModelEntry&, const std::string&)> walk;
  // Models of the plan needed as their FRAME alone -- a DiT given apart
  // runs them: their own DiT and its few-step LoRAs are not needed.
  std::set<std::string> frames;
  // ONE of these: the one here or coming, else the one chosen, else the
  // first listed (`first`) or the smallest -- said, for the person to
  // choose.
  const auto need_one_of = [&](const models::ModelEntry& m,
                               const std::vector<std::string>& list,
                               const std::string& why, bool first) {
    Json of = Json::array();
    const models::ModelEntry* met = nullptr;
    const models::ModelEntry* picked = nullptr;
    const models::ModelEntry* least = nullptr;
    const models::ModelEntry* in_plan = nullptr;
    for (const auto& r : list) {
      const auto* d = _catalog.find(r);
      if (d == nullptr) {
        continue;
      }
      of.push_back({{"id", d->id}, {"name", d->name},
                    {"disk_gb", gb1(d->disk_gb)}, {"state", state(*d)}});
      if (!met && present(*d)) {
        met = d;
      }
      if (!in_plan && seen.contains(d->id)) {
        in_plan = d;
      }
      if (!picked && choose.contains(d->id)) {
        picked = d;
      }
      if (!least || (!first && d->disk_gb < least->disk_gb)) {
        least = d;
      }
    }
    // One the plan holds already: nothing to choose.
    if (!met && in_plan) {
      return;
    }
    const auto* chosen = met ? met : picked ? picked : least;
    if (!chosen) {
      return;
    }
    choices.push_back(
        {{"for", m.name}, {"why", why}, {"of", std::move(of)},
         {"chosen", chosen->id}, {"settled", met != nullptr},
         {"by", met      ? "already here"
                : picked ? "chosen"
                : first  ? "the one its makers recommend (choose: another)"
                         : "the smallest (choose: another)"}});
    walk(*chosen, std::format("one of what {} needs", m.name));
  };
  // An extra it does better with: offered, laid in the plan where asked.
  const auto offer = [&](const std::string& oid, const std::string& why) {
    const auto* o = _catalog.find(oid);
    // A line of versions (the Turbo LoRAs) is the version that runs: not
    // offered where that one is the plan's.
    const auto* runs = o != nullptr && !o->versions.empty()
                           ? version_in_use(*o)
                           : o;
    if (o == nullptr || seen.contains(oid) || seen.contains(runs->id) ||
        !offered.insert(oid).second || o->min_ram_gb > _hw.ram_gb()) {
      return;
    }
    const bool in = with.contains(oid);
    optional.push_back({{"id", o->id}, {"name", o->name},
                        {"disk_gb", gb1(o->disk_gb)}, {"state", state(*o)},
                        {"why", why}, {"included", in}});
    if (in) {
      walk(*o, why);
    }
  };
  walk = [&](const models::ModelEntry& m, const std::string& why) {
    if (!seen.insert(m.id).second) {
      return;
    }
    order.push_back(&m);
    Json it = {{"id", m.id}, {"name", m.name}, {"role", m.role},
               {"disk_gb", gb1(m.disk_gb)}, {"state", state(m)},
               {"why", why}};
    if (m.gated) {
      it["gated"] = true;
    }
    if (m.min_ram_gb > 0) {
      it["min_ram_gb"] = m.min_ram_gb;
    }
    items.push_back(std::move(it));
    const auto need = [&](const std::string& rid, const std::string& w) {
      if (const auto* r = _catalog.find(rid)) {
        walk(*r, w);
      }
    };
    for (const auto& r : m.requires_models) {
      need(r, std::format("{} needs it", m.name));
    }
    for (const auto& r : m.comes_with) {
      need(r, std::format("comes with {}", m.name));
    }
    // What its graph names beside `requires` (each is there too today;
    // read in case a row leaves one out): the DiT it runs on, its
    // adapter, a refiner's base, upscaler and adapters.
    const Json vp = jget(m.engine, "vpipe", Json::object());
    if (const auto d = jget<std::string>(vp, "dit_from", ""); !d.empty()) {
      need(d, std::format("{} runs on its DiT", m.name));
    }
    if (const auto a = jget<std::string>(vp, "adapter", ""); !a.empty()) {
      need(a, std::format("{}'s adapter", m.name));
    }
    const Json rg = jget(vp, "regenerate", Json());
    if (rg.is_object()) {
      for (const char* k : {"base", "upscaler"}) {
        if (const auto r = jget<std::string>(rg, k, ""); !r.empty()) {
          need(r, std::format("{}'s {}", m.name,
                              std::string(k) == "base" ? "base model"
                                                       : "latent upscaler"));
        }
      }
      for (const auto& a : jget(rg, "adapters", Json::array())) {
        if (a.is_string()) {
          need(a.get<std::string>(), std::format("{}'s adapter", m.name));
        }
      }
    }
    if (!m.requires_one_of.empty()) {
      need_one_of(m, m.requires_one_of,
                  std::format("{} needs one of these", m.name), false);
    }
    // pi-H3's pruned DiT and its adapters run only together: each needs
    // one of the other.
    for (const auto& h : _catalog.models()) {
      const Json pi = jget(jget(h.engine, "vpipe", Json::object()), "pi_h3",
                           Json());
      if (!pi.is_object()) {
        continue;
      }
      std::vector<std::string> dits;
      for (const auto& d : jget(pi, "dits", Json::array())) {
        if (d.is_string()) {
          dits.push_back(d.get<std::string>());
        }
      }
      // An adapter by the version of its line in use (pi-H3 1.0, 1.5);
      // a version asked for is its line's.
      auto adapters = pi_adapters(pi);
      const bool adapter =
          std::ranges::find(adapters, m.id) != adapters.end() ||
          (!m.version_of.empty() &&
           std::ranges::find(adapters, m.version_of) != adapters.end());
      for (auto& a : adapters) {
        if (const auto* ae = _catalog.find(a)) {
          a = version_in_use(*ae)->id;
        }
      }
      if (std::ranges::find(dits, m.id) != dits.end()) {
        need_one_of(m, adapters,
                    std::format("{} runs only under one of pi-H3's "
                                "adapters",
                                m.name),
                    true);
      } else if (adapter) {
        need_one_of(m, dits,
                    std::format("{} runs only over pi-H3's pruned DiT",
                                m.name),
                    true);
      }
    }
    // DWD UltraFrame's adapter runs over a pruned Ref2VA DiT with its LMS
    // upscaler between its stages; the DiT only under the adapter.
    for (const auto& h : _catalog.models()) {
      const Json uf = jget(jget(h.engine, "vpipe", Json::object()),
                           "ultraframe", Json());
      if (!uf.is_object()) {
        continue;
      }
      std::vector<std::string> dits;
      for (const auto& d : jget(uf, "dits", Json::array())) {
        if (d.is_string()) {
          dits.push_back(d.get<std::string>());
        }
      }
      const auto adapter = jget<std::string>(uf, "adapter", "");
      if (m.id == adapter) {
        need_one_of(m, dits,
                    std::format("{} runs only over its pruned Ref2VA DiT",
                                m.name),
                    true);
        need(jget<std::string>(uf, "upscaler", ""),
             std::format("{}'s latent upscaler, between its draft and its "
                         "refine", m.name));
      } else if (std::ranges::find(dits, m.id) != dits.end() &&
                 !adapter.empty()) {
        need_one_of(m, {adapter},
                    std::format("{} runs only under DWD UltraFrame",
                                m.name),
                    true);
      }
    }
  };
  walk(*asked, "asked for");

  // What a model would bring down besides what is here: it and what it
  // needs, walked.
  const auto needs_gb = [&](const models::ModelEntry& o) {
    double sum = 0;
    std::set<std::string> s2;
    std::function<void(const models::ModelEntry&)> w2 =
        [&](const models::ModelEntry& e) {
          if (!s2.insert(e.id).second) {
            return;
          }
          if (!present(e)) {
            sum += e.disk_gb;
          }
          for (const auto& r : e.requires_models) {
            if (const auto* d = _catalog.find(r)) {
              w2(*d);
            }
          }
          for (const auto& r : e.comes_with) {
            if (const auto* d = _catalog.find(r)) {
              w2(*d);
            }
          }
        };
    w2(o);
    return gb1(sum);
  };
  // A model needed as its FRAME: its configuration, laid from its text
  // encoder's files once they are here -- what it needs (the encoder,
  // the VAEs) walked, its own weights not.
  const auto frame_of = [&](const models::ModelEntry& h,
                            const std::string& why) {
    if (!seen.insert(h.id).second) {
      return;
    }
    order.push_back(&h);
    frames.insert(h.id);
    const auto info = _store->info(h);
    const bool whole = info.state == models::InstallState::Installed &&
                       !info.frame;
    items.push_back({{"id", h.id}, {"name", h.name}, {"role", h.role},
                     {"disk_gb", 0},
                     {"state", whole ? "here" : "configuration_only"},
                     {"configuration_only", !whole},
                     {"why", why}});
    for (const auto& r : h.requires_models) {
      if (const auto* d = _catalog.find(r)) {
        walk(*d, std::format("{} needs it", h.name));
      }
    }
  };
  // The cost of a host, as it would be needed.
  const auto host_gb = [&](const Host& h) {
    if (!h.in_place) {
      return needs_gb(*h.m);
    }
    double sum = 0;
    for (const auto& r : h.m->requires_models) {
      if (const auto* d = _catalog.find(r); d && !present(*d)) {
        sum += d->disk_gb;
      }
    }
    return gb1(sum);
  };

  // An ADD-ON -- a LoRA, a DiT, a VAE, an encoder, a drafter, a live
  // preview, a table, a maker's guide -- makes nothing alone: the plan
  // holds a model it runs on, else it would come down to sit unused (the
  // Pika LoRA without MiniMax H3). A DiT run IN PLACE of a video model's
  // own (HyperFlow H3 Flash, pi-H3's) needs that model's frame alone --
  // its text encoder and VAEs, not its 66 GB DiT.
  Json runs_on;
  if (!makes_something(*asked) && asked->quantize_from.empty()) {
    const auto hosts = hosts_of(_catalog, *asked);
    const Host* on = nullptr;
    for (const auto& h : hosts) {
      const auto info = _store->info(*h.m);
      const bool usable =
          (present(*h.m) && !info.frame) ||
          (h.in_place && info.frame) || seen.contains(h.m->id);
      if (usable) {
        on = &h;
        break;
      }
    }
    const bool settled = on != nullptr;
    if (!on && !hosts.empty()) {
      for (const auto& h : hosts) {
        if (choose.contains(h.m->id)) {
          on = &h;
          break;
        }
      }
      const bool picked = on != nullptr;
      for (const auto& h : hosts) {
        if (!picked && (!on || host_gb(h) < host_gb(*on))) {
          on = &h;
        }
      }
      if (hosts.size() > 1) {
        Json of = Json::array();
        for (const auto& h : hosts) {
          of.push_back({{"id", h.m->id}, {"name", h.m->name},
                        {"to_download_gb", host_gb(h)},
                        {"state", state(*h.m)}});
        }
        choices.push_back(
            {{"for", asked->name},
             {"why", std::format("{} runs on one of these", asked->name)},
             {"of", std::move(of)}, {"chosen", on->m->id},
             {"settled", false},
             {"by", picked ? "chosen"
                           : "the least to download (choose: another)"}});
      }
      if (on->in_place) {
        frame_of(*on->m, std::format("{} runs in place of its DiT: its "
                                     "configuration alone, laid from its "
                                     "text encoder's files -- no download",
                                     asked->name));
      } else {
        walk(*on->m, std::format("{} runs on it", asked->name));
      }
    }
    if (on) {
      runs_on = {{"model", on->m->id}, {"name", on->m->name},
                 {"here", settled}};
      if (on->in_place) {
        runs_on["options"] = std::string(on->in_place->label);
        runs_on["note"] = std::format(
            "{} runs in place of {}'s own DiT: {}'s configuration is laid "
            "from its text encoder's files, no download. Every clip on it "
            "then runs with options \"{}\" (a shot on {} turns it on "
            "itself while its own DiT is not here). No 2K / 4K pass on it "
            "(the refiners run on the whole model).",
            asked->name, on->m->name, on->m->name, on->in_place->label,
            on->m->name);
      }
    }
  }

  // What each model of the plan does better with. Walked after the
  // needs, so an extra already needed is not offered.
  const std::vector<const models::ModelEntry*> needed = order;
  for (const auto* m : needed) {
    if (!m->preview_with.empty()) {
      offer(m->preview_with,
            std::format("{}'s live preview while it works", m->name));
    }
    if (!m->eyes.empty()) {
      offer(m->eyes, std::format("{} sees pictures with it", m->name));
    }
    const Json rg = jget(jget(m->engine, "vpipe", Json::object()),
                         "regenerate", Json());
    if (rg.is_object()) {
      if (const auto f = jget<std::string>(rg, "fast_decoder", "");
          !f.empty()) {
        offer(f, std::format("{}'s Fast Decoder: faster, lossy (Settings "
                             "> Upscaling)",
                             m->name));
      }
    }
    // Its transcripts' sound events (BEATs beside Qwen3-ASR).
    const Json vpm = jget(m->engine, "vpipe", Json::object());
    if (const auto t = jget<std::string>(jget(vpm, "listen", Json::object()),
                                         "tagger", "");
        !t.empty()) {
      offer(t, std::format("{}'s transcripts name the sounds heard too "
                           "(music, laughter, a door)",
                           m->name));
    }
    // Enhance for it on its makers' own expander, or by their own guide
    // (a download where its licence keeps it out of Valtz).
    const Json en = jget(m->prompting, "enhance", Json::object());
    if (const auto x = jget<std::string>(jget(en, "expander",
                                              Json::object()),
                                         "model", "");
        !x.empty()) {
      offer(x, std::format("Enhance for {} runs on its makers' own prompt "
                           "expander",
                           m->name));
    }
    for (const auto& g : _catalog.models()) {
      const Json pv = jget(g.prompting, "provides", Json::object());
      bool reads = false;
      strings_in(en, "", [&](const std::string& v, const std::string&) {
        reads = reads || (pv.is_object() && pv.contains(v));
      });
      if (reads) {
        offer(g.id, std::format("Enhance for {} follows its makers' own "
                                "guide in place of Valtz's ({})",
                                m->name, g.license));
      }
    }
    // Favor's Fast and Med on their few-step LoRAs: without one, that
    // preference is refused at Start (Fine runs). Not for a model needed
    // as its frame: a DiT given apart turns them off.
    if (!m->capabilities.empty() && !frames.contains(m->id)) {
      const auto ctx = tuning_context(*m);
      for (const auto& [pref, word] :
           {std::pair{"speed", "Fast"}, std::pair{"balanced", "Med"}}) {
        const Json miss = models::missing_loras(*m, ctx, pref);
        if (miss.is_array() && !miss.empty()) {
          offer(jget<std::string>(miss[0], "id", ""),
                std::format("Favor {} on {} runs with it (without it, {} "
                            "is refused; Fine runs)",
                            word, m->name, word));
        }
      }
    }
  }

  // What the plan comes down to.
  Json to_download = Json::array();
  double gb = 0;
  std::string refused;
  const std::string from = ask.source.empty() ? download_source_()
                                              : ask.source;
  for (const auto& it : items) {
    const auto s = jget<std::string>(it, "state", "");
    if (s != "to_download" && s != "partial") {
      continue;
    }
    const auto* m = _catalog.find(jget<std::string>(it, "id", ""));
    to_download.push_back(m->id);
    gb += m->disk_gb;
    const bool hub_is_hf = from == "huggingface" ||
                           _engine->source_path(from, m->hf_path).empty();
    if (refused.empty() && m->gated && hub_is_hf) {
      refused = std::format(
          "{} is GATED on Hugging Face: its license accepted there and the "
          "person's access token given, which never goes through an agent "
          "-- the person downloads it in Settings > Capabilities",
          m->name);
    }
    if (refused.empty() && m->min_ram_gb > _hw.ram_gb()) {
      refused = std::format("{} needs a Mac of {} GB of memory; this one "
                            "has {} GB: it would not run here",
                            m->name, m->min_ram_gb, _hw.ram_gb());
    }
  }
  const double free_gb =
      static_cast<double>(free_bytes_at(download_base_(*asked,
                                                       ask.storage))) /
      1e9;
  // Room for it and 10 GB besides: a full disk fails every job.
  if (refused.empty() && gb > 0 && free_gb < gb + 10) {
    refused = std::format("{:.1f} GB to download, {:.1f} GB free there: "
                          "room must be made first (Settings > Storage)",
                          gb, free_gb);
  }

  // What ELSE does its work: its family's models of its role and work
  // (the two 2K refiners; FlashVSR+ Turbo and Base), each with what it
  // would need.
  const auto based_on = [&](const models::ModelEntry& o) {
    const auto b = jget<std::string>(
        jget(jget(o.engine, "vpipe", Json::object()), "regenerate",
             Json::object()),
        "base", "");
    const auto* e = b.empty() ? nullptr : _catalog.find(b);
    return e ? e->name : std::string();
  };
  const auto brief = [&](const models::ModelEntry& o) {
    Json j = {{"id", o.id}, {"name", o.name}, {"state", state(o)},
              {"to_download_gb", needs_gb(o)}};
    if (const auto b = based_on(o); !b.empty()) {
      j["based_on"] = b;
    }
    if (!o.notes.empty()) {
      j["about"] = first_sentence(o.notes);
    }
    return j;
  };
  Json alternatives = Json::array();
  for (const auto& o : _catalog.models()) {
    if (alternatives.size() >= 8) {
      break;
    }
    if (o.id == asked->id || seen.contains(o.id) || o.family !=
        asked->family || o.role != asked->role || asked->capabilities.empty()
        || !o.quantize_from.empty() || !o.version_of.empty() ||
        o.id == asked->version_of) {
      continue;
    }
    const bool shares = std::ranges::any_of(o.capabilities, [&](auto c) {
      return asked->has(c);
    });
    if (shares) {
      alternatives.push_back(brief(o));
    }
  }
  // What it GAINS from another download: a video model's high-res pass
  // past 768P, by one refiner or another.
  Json add_ons = Json::array();
  const Json rg = jget(jget(asked->engine, "vpipe", Json::object()),
                       "regenerate", Json());
  if (rg.is_object() && rg.contains("with")) {
    Json pick = Json::array();
    for (const auto& r : jget(rg, "with", Json::array())) {
      if (const auto* o = r.is_string() ? _catalog.find(r.get<std::string>())
                                        : nullptr) {
        pick.push_back(brief(*o));
      }
    }
    if (!pick.empty()) {
      add_ons.push_back(
          {{"feature",
            std::format("clips past {}P -- 2K, 4K: drafted at {}P, then "
                        "regenerated at the size by a high-res pass",
                        jget(rg, "above", 768), jget(rg, "above", 768))},
           {"choose_one", std::move(pick)},
           {"note", "Each a refiner of its own base model: ask the person "
                    "which (how they differ: `about`), then download_plan "
                    "of the one chosen for all it needs."}});
    }
  }

  // LIGHTER: a video model in parts whose own DiT is not here runs from
  // its FRAME -- its configuration, laid from its text encoder's files --
  // with a DiT given apart: HyperFlow H3 Flash (16 GB) or pi-H3's pruned
  // DiT and adapter (25 GB) in place of its 66 GB, its encoder and VAEs
  // as ever. Each with what it would bring down, its own plan.
  Json lighter = Json::array();
  if (!asked->frame.empty() && !present(*asked)) {
    const Json vp = jget(asked->engine, "vpipe", Json::object());
    for (const auto& p : kInPlace) {
      const Json b = jget(vp, std::string(p.block).c_str(), Json());
      if (!b.is_object()) {
        continue;
      }
      std::vector<std::string> dits;
      strings_in(jget(b, "dit", Json()), "", [&](auto& v, auto&) {
        dits.push_back(v);
      });
      strings_in(jget(b, "dits", Json()), "", [&](auto& v, auto&) {
        dits.push_back(v);
      });
      const auto* dit = dits.empty() ? nullptr : _catalog.find(dits[0]);
      if (!dit) {
        continue;
      }
      const auto adapters = pi_adapters(b);
      const auto* with = adapters.empty() ? nullptr
                                          : _catalog.find(adapters[0]);
      with = with ? version_in_use(*with) : nullptr;
      double sum = 0;
      for (const auto& r : asked->requires_models) {
        if (const auto* d = _catalog.find(r); d && !present(*d)) {
          sum += d->disk_gb;
        }
      }
      for (const auto* d : {dit, with}) {
        if (d && !present(*d)) {
          sum += d->disk_gb;
        }
      }
      Json j = {{"options", std::string(p.label)},
                {"dit", dit->id},
                {"dit_name", dit->name},
                {"plan", with ? with->id : dit->id},
                {"to_download_gb", gb1(sum)}};
      if (with) {
        j["adapter"] = with->id;
      }
      if (!dit->notes.empty()) {
        j["about"] = first_sentence(dit->notes);
      }
      lighter.push_back(std::move(j));
    }
  }

  bool ready = true;
  for (const auto& it : items) {
    const auto s = jget<std::string>(it, "state", "");
    // A frame is ready once laid (its text encoder here).
    const auto* m = _catalog.find(jget<std::string>(it, "id", ""));
    ready = ready && (s == "here" || (s == "configuration_only" && m &&
                                      _store->info(*m).frame));
  }
  Json out = {{"model", asked->id},
              {"name", asked->name},
              {"ready", ready},
              {"needs", std::move(items)},
              {"to_download", std::move(to_download)},
              {"to_download_gb", gb1(gb)},
              {"free_gb", gb1(free_gb)}};
  if (!asked->notes.empty()) {
    out["about"] = first_sentence(asked->notes);
  }
  if (!choices.empty()) {
    out["choices"] = std::move(choices);
  }
  if (!optional.empty()) {
    out["optional"] = std::move(optional);
  }
  if (!alternatives.empty()) {
    out["alternatives"] = std::move(alternatives);
  }
  if (!add_ons.empty()) {
    out["add_ons"] = std::move(add_ons);
  }
  if (!runs_on.is_null()) {
    out["runs_on"] = std::move(runs_on);
  }
  if (!lighter.empty()) {
    out["lighter"] = {
        {"note",
         std::format("Less to download: {}'s own DiT ({:.1f} GB) left out, "
                     "its configuration laid from its text encoder's files "
                     "and a DiT given apart run every clip -- with options "
                     "as each says. download_plan its `plan` for all it "
                     "needs. Not for a 2K / 4K pass (the refiners run on "
                     "the whole model), nor P-H3-Image.",
                     asked->name, asked->disk_gb)},
        {"choose_one", std::move(lighter)}};
  }
  if (!refused.empty()) {
    out["refused"] = refused;
  }
  return out;
}

}  // namespace valtz
