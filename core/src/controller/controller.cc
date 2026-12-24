#include "valtz/controller/controller.h"

#include "controller/agent-host.h"
#include "controller/serve-host.h"

#include "valtz/assist/attention-map.h"
#include "valtz/assist/drama3.h"
#include "valtz/assist/magi2.h"
#include "valtz/assist/vidu.h"
#include "valtz/assist/micro.h"
#include "valtz/assist/moss-image.h"
#include "valtz/assist/video-summary.h"
#include "valtz/base/finder.h"
#include "valtz/base/log.h"
#include "valtz/base/text.h"
#include "valtz/base/tree-copy.h"
#include "valtz/project/project-file.h"
#include "valtz/base/version.h"
#include "valtz/media/layers.h"
#include "valtz/media/model-input.h"
#include "valtz/media/movie.h"
#include "valtz/media/shots.h"
#include "valtz/media/sound.h"
#include "valtz/media/stamp.h"
#include "valtz/media/probe.h"
#include "valtz/media/thumbnail.h"
#include "valtz/models/read-speed.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <future>
#include <iterator>
#include <cctype>
#include <random>
#include <set>
#include <sstream>

namespace valtz {

namespace fs = std::filesystem;

namespace {

// Seconds on the steady clock: a job's phase clock (job-timing.h).
double
steady_seconds()
{
  return std::chrono::duration<double>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// The tuning's slots and the engine's are one count: vpipe's.
static_assert(models::kLoraSlots == engine::kLoraSlots);

// A recipe's params that name a weight file of one's own -- each LoRA
// slot's, a DiT's, a VAE's: never sent to a fleet member, nor taken from
// one.
std::vector<std::string>
own_file_keys()
{
  std::vector<std::string> keys = {"lora_file", "dit_file", "vae_file",
                                   "encoder_weights", "vae_weights"};
  for (int k = 2; k <= engine::kLoraSlots; ++k) {
    keys.push_back(std::format("lora{}_file", k));
  }
  return keys;
}

// `what` among a list of strings (a fleet member's ops, models).
bool
listed(const Json& list, std::string_view what)
{
  return std::ranges::any_of(
      list.is_array() ? list : Json::array(), [&](const Json& x) {
        return x.is_string() && x.get_ref<const std::string&>() == what;
      });
}

// A settings file in the support folder (assistant.json): a JSON object,
// read tolerantly -- missing or unreadable is empty -- and written whole,
// through a rename, so a crash leaves the old one or the new.
Json
read_settings(const fs::path& file)
{
  std::ifstream in(file);
  const Json j = in ? Json::parse(in, nullptr, /*allow_exceptions=*/false)
                    : Json();
  return j.is_object() ? j : Json::object();
}

Status
write_settings(const fs::path& file, const Json& j)
{
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  const fs::path tmp = file.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    out << to_text(j, 2) << "\n";
    if (!out) {
      return make_error(Code::Io, std::format("cannot write {}",
                                              tmp.string()));
    }
  }
  fs::rename(tmp, file, ec);
  if (ec) {
    return make_error(Code::Io, std::format("cannot write {}: {}",
                                            file.string(), ec.message()));
  }
  return {};
}

// Assets as a JSON list of their ids (a recorded generation's row).
Json
id_list(const std::vector<AssetId>& ids)
{
  Json out = Json::array();
  for (const auto& id : ids) {
    out.push_back(id.str());
  }
  return out;
}

std::int64_t
random_seed()
{
  std::random_device rd;
  // Seeds stay in 31 bits: every family's sampler takes them as int.
  return static_cast<std::int64_t>(rd() & 0x7fffffff);
}

// How `p` keeps the clips it makes (OutputSettings::intermediate): a
// clip job's "intermediate", recorded with it.
std::string
intermediate_of(project::Project& p)
{
  auto o = p.output();
  return o.ok() ? o->intermediate : project::OutputSettings{}.intermediate;
}

// The most pictures an edit gives the model (catalog `max_references`).
int
max_pictures(const models::ModelEntry& m)
{
  const Json ed = jget(jget(m.engine, "vpipe", Json::object()), "edit",
                       Json::object());
  return std::max(1, jget(ed, "max_references", 1));
}

// What the model calls each inline picture of a prompt: its number among
// `pictures` (the order the edit gives them, the base first), while it
// is one of the first `most` -- the rest are not given to the model.
std::vector<assist::InlinePicture>
inline_numbers(const std::vector<std::optional<AssetId>>& at,
               const std::vector<AssetId>& pictures,
               const std::optional<AssetId>& base, int most)
{
  std::vector<assist::InlinePicture> out;
  for (const auto& id : at) {
    assist::InlinePicture ip;
    if (id) {
      auto it = std::find(pictures.begin(), pictures.end(), *id);
      const auto n = it - pictures.begin();
      if (it != pictures.end() && n < most) {
        ip.number = static_cast<int>(n) + 1;
        ip.base = base && *id == *base;
      }
    }
    out.push_back(ip);
  }
  return out;
}

}

namespace {

// A prompt NAMED by the person (rename_asset, a request's prompt_name;
// DESIGN §10c): its name is kept as its words change, where one named by
// its words follows them.
constexpr const char* kNamedTag = "named";
// A prompt MADE FROM another by the assistant (apply_suggestion): its
// recipe's op; its input "prompt" the words before it.
constexpr const char* kEnhanceOp = "enhance-prompt";
// A prompt BOUND with its references (the Atlas's bind node): its words
// the prompt's, its references the recipe's "reference" inputs.
constexpr const char* kBindOp = "bind-prompt";

bool
is_named(const project::Asset& a)
{
  return std::ranges::find(a.tags, std::string(kNamedTag)) != a.tags.end();
}

void
set_named(project::Asset& a, bool on)
{
  std::erase(a.tags, std::string(kNamedTag));
  if (on) {
    a.tags.push_back(kNamedTag);
  }
}

// A prompt the MICRO AGENT named (DESIGN §9c): a short name its results
// take; dropped when its words change, or the person names it.
constexpr const char* kShortTag = "short-named";

bool
is_short_named(const project::Asset& a)
{
  return std::ranges::find(a.tags, std::string(kShortTag)) != a.tags.end();
}

void
set_short_named(project::Asset& a, bool on)
{
  std::erase(a.tags, std::string(kShortTag));
  if (on) {
    a.tags.push_back(kShortTag);
  }
}

// What a prompt's words name it: its first line, no Markdown -- a
// MOSS-Image layout's, its description.
std::string
words_name(const std::string& text)
{
  const std::string laid = assist::moss_layout_caption(text);
  std::string name =
      !laid.empty()
          ? one_line(laid)
          : one_line(assist::without_markdown(assist::prompt_words(text)));
  return std::string(utf8_prefix(name.empty() ? "Prompt" : name, 64));
}

// "18.2 GB": a size a person reads, as text (DESIGN §10b: no digit
// grouping from the app's formatter).
std::string
gigabytes(std::uint64_t bytes)
{
  return std::format("{:.1f} GB", static_cast<double>(bytes) / (1 << 30));
}

}

Json
out_of_memory_report(const Json& m, const project::Recipe* r)
{
  const Json refusal = jget(m, "refusal", Json::object());
  std::uint64_t need = jget<std::uint64_t>(refusal, "need", 0);
  std::uint64_t have = 0;
  for (const auto& g : jget(refusal, "gates", Json::array())) {
    if (!jget(g, "ok", true)) {
      need = jget<std::uint64_t>(g, "need", need);
      have = jget<std::uint64_t>(g, "have", 0);
      break;
    }
  }
  Json out = message_fields(msg::kOutOfMemory,
                            {{"need", gigabytes(need)},
                             {"have", gigabytes(have)}});
  out["memory"] = m;
  Json suggest = Json::object();
  if (r) {
    const Json& p = r->params;
    const int w = jget(p, "width", 0);
    const int h = jget(p, "height", 0);
    const bool upscale = r->op == engine::kOpUpscaleVideo ||
                         r->op == engine::kOpUpscaleImage;
    // An upscale's size is the layer's scale, not the generation card's.
    if (w > 0 && h > 0 && !upscale) {
      suggest["resolution"] = {{"width", w}, {"height", h}};
    }
    // RelayVSR read at the clip's own size (Read At's default): its ring
    // grows with the frame read, so A Quarter of the Size is what fits --
    // the 4x frames made at the size shown, nothing fitted down.
    const Json t = jget(p, "tuning", Json::object());
    if (upscale && t.contains("read_at") &&
        jget<std::string>(t, "read_at", "source") != "quarter") {
      suggest["read_at"] = {{"model", r->model},
                            {"now", jget<std::string>(t, "read_at", "")},
                            {"to", "quarter"}};
    }
    const int frames = jget(p, "frames", 0);
    const double fps = jget(p, "fps", 24.0);
    if (r->op == engine::kOpGenerateVideo && frames > 0) {
      suggest["length"] = {{"frames", frames},
                           {"seconds", fps > 0 ? frames / fps : 0.0}};
    }
    int refs = 0;
    for (const auto& in : r->inputs) {
      refs += in.role == "reference" || in.role == "continue" ? 1 : 0;
    }
    if (refs > 0) {
      suggest["references"] = {{"count", refs}};
    }
  }
  out["suggest"] = std::move(suggest);
  return out;
}

namespace {

// The words a model is given: its catalog `prompting.template` around
// them ("{prompt}" where they go -- a model trained on captions in a
// frame of its own), else the words as they are.
std::string
templated(const models::ModelEntry& m, std::string words)
{
  const auto t = jget<std::string>(m.prompting, "template", "");
  const auto at = t.find("{prompt}");
  if (at == std::string::npos) {
    return words;
  }
  return t.substr(0, at) + words + t.substr(at + 8);
}

// A TRANSPARENT background asked of `m` (catalog prompting.transparent:
// Qwen-Image 2.1's "This is an RGBA image with transparency. {prompt} The
// image has alpha channel and the background is transparent."): the words
// in its place, a sentence -- left as they are where they already are.
Result<std::string>
transparent_words(const models::ModelEntry& m, std::string words)
{
  const auto t = jget<std::string>(m.prompting, "transparent", "");
  const auto at = t.find("{prompt}");
  if (at == std::string::npos) {
    return make_error(Code::Unsupported, msg::kNoTransparency,
                      {{"model", m.name}});
  }
  if (words.find(t.substr(0, at)) != std::string::npos) {
    return words;
  }
  while (!words.empty() &&
         std::isspace(static_cast<unsigned char>(words.back()))) {
    words.pop_back();
  }
  if (!words.empty() && words.back() != '.' && words.back() != '!' &&
      words.back() != '?') {
    words += '.';
  }
  return t.substr(0, at) + words + t.substr(at + 8);
}

// A tag's form with its number in ("<Picture {n}>", 2: "<Picture 2>").
std::string
numbered(std::string form, int n)
{
  if (const auto at = form.find("{n}"); at != std::string::npos) {
    form.replace(at, 3, std::to_string(n));
  }
  return form;
}

// What a clip model's prompts call the pictures it opens and ends on:
// FL2VA's own form when both are given (catalog `first_last_tag`), else
// its picture tag ("<Picture {n}>").
std::string
keyframe_tag(const models::ModelEntry& m, bool both)
{
  const std::string own =
      both ? jget<std::string>(m.prompting, "first_last_tag", "")
           : std::string();
  return !own.empty()
             ? own
             : jget<std::string>(jget(m.prompting, "reference_tags",
                                      Json::object()),
                                 "image", "");
}

// A model from an extension is recorded with its package and version: a
// project opened without it can say what made it, and what to install.
void
stamp_origin(project::Recipe& r, const models::ModelEntry& m)
{
  if (!m.origin.empty()) {
    r.params["extension"] = {{"id", m.origin},
                             {"version", m.origin_version}};
  }
}

}

// ---- lifecycle --------------------------------------------------------

// What serving needs of the controller, as the fleet asks for it.
class Controller::FleetHost final : public fleet::Host {
public:
  explicit FleetHost(Controller& c) : _c(c) {}

  Json fleet_self() override { return _c.fleet_self_(); }

  Status
  fleet_serve(const fleet::Offer& o, const std::string& from,
              const fs::path& out_dir, engine::JobSink sink) override
  {
    if (o.params.contains("weights_from")) {
      return _c.serve_weights_(o, from, out_dir, std::move(sink));
    }
    return _c.fleet_serve_(o, from, out_dir, std::move(sink));
  }

  void
  fleet_cancel(JobId id) override
  {
    _c.cancel_weights_(id);
    (void)_c._engine->cancel(id);
  }

  Json
  fleet_load() override
  {
    return _c._engine ? _c._engine->throughput() : Json::object();
  }

  void
  fleet_note(std::string kind, Json data) override
  {
    JobId job;
    if (auto id = JobId::parse(jget<std::string>(data, "job", ""))) {
      job = *id;
    }
    // A member came, went or changed: its Thunderbolt probed again.
    if (kind == "fleet.changed") {
      _c.tb_refresh_();
    }
    _c.post_(std::move(kind), job, std::move(data));
  }

private:
  Controller& _c;
};

Result<std::unique_ptr<Controller>>
Controller::create(ControllerConfig cfg)
{
  AppPaths paths = AppPaths::standard(cfg.support_root);
  const AppPaths defaults = AppPaths::defaults(cfg.support_root);
  std::error_code ec;
  for (const auto& d : {paths.support, paths.engine}) {
    fs::create_directories(d, ec);
    if (ec) {
      return make_error(Code::Io, std::format("cannot create {}: {}",
                                              d.string(), ec.message()));
    }
  }
  // A folder put elsewhere (locations.json) is made again where its
  // parent is -- not where a drive not connected would be: Valtz starts
  // without it, saying so (locations()).
  std::set<std::string> missing;
  auto reachable = [&ec](const fs::path& d) {
    if (fs::is_directory(d, ec)) {
      return true;
    }
    if (!fs::is_directory(d.parent_path(), ec)) {
      return false;
    }
    fs::create_directories(d, ec);
    return !ec;
  };
  if (!reachable(paths.models)) {
    if (paths.models == defaults.models) {
      return make_error(Code::Io, std::format("cannot create {}",
                                              paths.models.string()));
    }
    VALTZ_LOG_WARN("models", "the models folder {} is not there",
                   paths.models.string());
    missing.insert("models");
  }

  std::unique_ptr<Controller> c(new Controller());
  c->_cfg = cfg;
  c->_paths = paths;
  c->_keep_working_copies = cfg.keep_working_copies;
  cache::CacheStore::Options copts;
  copts.budget_bytes = cfg.cache_budget_bytes;
  if (paths.cache != defaults.cache && !reachable(paths.cache)) {
    // Meanwhile the default one: a cache must be written.
    VALTZ_LOG_WARN("cache", "the cache folder {} is not there: {} for now",
                   paths.cache.string(), defaults.cache.string());
    missing.insert("cache");
    VALTZ_ASSIGN(c->_cache, cache::CacheStore::open(defaults.cache, copts));
  } else {
    VALTZ_ASSIGN(c->_cache, cache::CacheStore::open(paths.cache, copts));
  }
  c->_locations_missing = std::move(missing);
  c->_hw = models::probe_hardware();
  VALTZ_ASSIGN(c->_catalog, models::Catalog::builtin());
  // The models folder, those kept after it moved and the slow one are
  // Valtz's own.
  std::size_t owned = 1;
  const auto roots = cfg.model_roots.empty()
      ? models::ModelStore::default_roots(paths.models, paths.models_kept,
                                          paths.models_slow, &owned)
      : cfg.model_roots;
  c->_store = std::make_unique<models::ModelStore>(
      roots, paths.support / "model-links.json", owned);
  c->_store->set_catalog(&c->_catalog);
  // A compress a crash stopped (DESIGN §8b): its passes, never marked,
  // never read -- gone. Only one untouched for six hours: another Valtz
  // (the app, valtzctl) may be writing one now.
  {
    std::error_code ec;
    const fs::path dir = c->_store->download_root() / "compressed";
    const auto stale = fs::file_time_type::clock::now() -
                       std::chrono::hours(6);
    for (const auto& d : fs::directory_iterator(dir, ec)) {
      const std::string n = d.path().filename().string();
      if (!n.starts_with(".") || n.find(".compressing") == std::string::npos) {
        continue;
      }
      auto newest = fs::last_write_time(d.path(), ec);
      for (const auto& f : fs::directory_iterator(d.path(), ec)) {
        newest = std::max(newest, fs::last_write_time(f.path(), ec));
      }
      if (newest < stale) {
        VALTZ_LOG_INFO("models", "a stopped compress's {} removed", n);
        fs::remove_all(d.path(), ec);
      }
    }
  }
  {
    const Json helper = read_settings(paths.support / "assistant.json");
    c->_assistant_choice = jget<std::string>(helper, "model", "");
    c->_assistant_keep = std::max(
        0.0, jget(helper, "keep_loaded", kDefaultKeepLoaded));
    c->_assistant_drafter =
        jget<std::string>(helper, "drafter", "") == "dflash" ? "dflash"
                                                              : "mtp";
    c->_assistant_drafter_bits =
        jget(helper, "drafter_bits", 8) == 4 ? 4 : 8;
    c->_video_every = std::max(0.0, jget(helper, "video_every", 0.0));
    if (const auto vs = jget<std::string>(helper, "video_size", "");
        vs == "high" || vs == "highest") {
      c->_video_size = vs;
    }
    c->_assistant_context = std::max<std::int64_t>(
        0, jget<std::int64_t>(helper, "context", 0));
    const Json micro = jget(helper, "micro", Json::object());
    c->_micro_choice = jget<std::string>(micro, "model", "");
    c->_micro_names = jget(micro, "names", true);
    c->_micro_refine = jget(micro, "refine", true);
    c->_micro_enhance = jget(micro, "enhance", false);
    const Json pw = jget(helper, "plan_writing", Json::object());
    c->_plan_people = jget(pw, "people", true);
    c->_plan_summary = jget(pw, "summary", true);
    c->_plan_transcript = jget(pw, "transcript", true);
    c->_plan_tempo = jget(pw, "tempo", true);
    c->_plan_subtitles = jget(pw, "subtitles", true);
    c->_plan_text = jget(pw, "text", true);
    c->_plan_separate = jget(pw, "separate", true);
    c->_plan_every = std::max(0.0, jget(pw, "every", 0.0));
    c->_plan_every_frames = std::clamp(jget(pw, "every_frames", 0), 0, 64);
    c->_plan_size = jget<std::string>(pw, "size", "");
    c->_plan_language =
        jget<std::string>(pw, "language", "") == "zh" ? "zh" : "en";
  }
  // VALTZ_ASSISTANT: another helper for this run only, chosen nowhere --
  // valtzctl's --assistant, for the app too (a 24 GB Mac checked on the
  // 9B whatever the person chose).
  if (const char* a = std::getenv("VALTZ_ASSISTANT"); a && *a) {
    c->_assistant = a;
  }
  c->_upscale_tuning = read_settings(paths.support / "upscale.json");
  c->_interpolate = read_settings(paths.support / "interpolate.json");

  char host[256] = {};
  gethostname(host, sizeof(host) - 1);
  c->_host = host;

  // Warnings and errors also reach the UI.
  Controller* self = c.get();
  set_log_sink([self](LogLevel lvl, std::string_view cat,
                      std::string_view msg) {
    std::string line = std::format("[{}] {}", cat, msg);
    std::fprintf(stderr, "valtz %-5s %s\n", to_str(lvl), line.c_str());
    self->_logbook.add(lvl == LogLevel::Error  ? "error"
                       : lvl == LogLevel::Warn ? "warn"
                       : lvl == LogLevel::Info ? "info"
                                               : "debug",
                       "valtz", line);
    if (lvl >= LogLevel::Warn) {
      self->post_("log", JobId{},
                  {{"level", to_str(lvl)},
                   {"category", std::string(cat)},
                   {"message", std::string(msg)}});
    }
  });

  if (cfg.with_engine) {
    engine::EngineConfig ecfg;
    ecfg.state_dir = paths.engine;
    VALTZ_ASSIGN(ecfg.temp_dir, c->_cache->scratch_dir("vpipe"));
    ecfg.log_level = cfg.engine_log_level;
    // A dev knob: vpipe's own detail (`normal` carries its streaming
    // profiles, `debug` everything) without a build of its own.
    if (const char* lv = std::getenv("VALTZ_ENGINE_LOG");
        lv != nullptr && *lv != '\0') {
      ecfg.log_level = lv;
    }
    ecfg.on_log = [self](int level, std::string_view text) {
      self->_logbook.add(level == 0   ? "error"
                         : level == 1 ? "warn"
                         : level <= 3 || level == 6 ? "info"
                                                    : "debug",
                         "vpipe", text);
    };
    ecfg.language = cfg.language;
    // The wired limit chosen (Settings › General › Memory, DESIGN §10a).
    ecfg.wired_limit_mb = jget<std::uint64_t>(
        read_settings(paths.support / "memory.json"), "wired_limit_mb", 0);
    // A generation's encodings kept between jobs (DESIGN §4l): the cache
    // outlives the engine (declared before it).
    ecfg.cache = c->_cache.get();
    c->load_extensions_(ecfg);
    c->_engine = cfg.engine_factory ? cfg.engine_factory()
                                    : engine::make_default_engine(ecfg);
  } else if (cfg.engine_factory) {
    engine::EngineConfig none;
    c->load_extensions_(none);
    c->_engine = cfg.engine_factory();
  } else {
    engine::EngineConfig none;
    c->load_extensions_(none);
    c->_engine = engine::make_null_engine();
  }
  c->take_extensions_();
  // A member of a fleet, as its configuration says (DESIGN §11).
  if (cfg.fleet) {
    fs::path conf = cfg.fleet_config;
    if (conf.empty()) {
      const char* e = std::getenv("VALTZ_FLEET_CONFIG");
      conf = e != nullptr && *e != '\0' ? fs::path(e)
                                        : paths.support / "fleet.json";
    }
    const fs::path work =
        conf.parent_path() / (conf.stem().string() + "-files");
    c->_fleet_files = work;
    c->_fleet_host = std::make_unique<FleetHost>(*c);
    c->_fleet = fleet::make_fleet(conf, work, *c->_fleet_host);
    c->share_follow_();
    // Members at addresses, without Bonjour ("host:port,..."): a network
    // that does not carry it, or a Mac not allowed to use it.
    if (const char* to = std::getenv("VALTZ_FLEET_CONNECT"); to && *to) {
      std::stringstream in(to);
      std::string one;
      while (std::getline(in, one, ',')) {
        if (const auto colon = one.rfind(':');
            colon != std::string::npos && colon > 0) {
          c->_fleet->connect(one.substr(0, colon),
                             std::atoi(one.c_str() + colon + 1));
        }
      }
    }
  }
  // The agent (DESIGN §9b): its sessions, and the turns it serves for
  // a member's.
  c->_agent = std::make_unique<AgentHost>(*c);
  // Valtz as a server (DESIGN §9e): its MCP server and inference
  // provider, listening as Settings say -- the app's; valtzctl's only when
  // it runs `serve`.
  c->_serve = std::make_unique<ServeHost>(*c);
  // The folders made of parts (MiniMax H3's partitions) laid whole: a
  // part downloaded by another Valtz, or a whole download from before.
  c->fit_all_parts_();
  if (c->_cfg.serve) {
    c->_serve->start_from_settings();
  }
  VALTZ_LOG_INFO("controller", "valtz {} on {} ({} GB, {} GPU cores{}), "
                 "engine: {}", VALTZ_VERSION, c->_hw.chip, c->_hw.ram_gb(),
                 c->_hw.gpu_cores,
                 c->_hw.gpu_matrix_cores ? ", matrix cores" : "",
                 c->_engine->description());
  return c;
}

Controller::~Controller()
{
  shutdown();
}

void
Controller::shutdown()
{
  if (_shutting_down.exchange(true)) {
    return;
  }
  // The server first: its requests wait on jobs and agent sessions.
  if (_serve) {
    _serve->shutdown();
  }
  // The agent's sessions first: a turn in flight is a job of the engine.
  if (_agent) {
    _agent->shutdown();
  }
  // A recording left running: stopped, its file let go.
  {
    std::lock_guard lk(_capture_mu);
    if (_capture) {
      const auto f = _capture->file();
      (void)_capture->stop();
      _capture.reset();
      std::error_code ec;
      fs::remove(f, ec);
    }
  }
  // A Thunderbolt probe under way: done first (it asks the fleet).
  {
    std::unique_lock lk(_tb_mu);
    if (_tb_thread.joinable()) {
      std::thread t = std::move(_tb_thread);
      lk.unlock();
      t.join();
    }
  }
  // Weights being copied for a member's job: stopped, waited for.
  std::vector<std::thread> copies;
  {
    std::lock_guard lk(_weights_mu);
    for (auto& [id, stop] : _weight_stops) {
      *stop = true;
    }
    copies.swap(_weight_threads);
  }
  for (auto& t : copies) {
    if (t.joinable()) {
      t.join();
    }
  }
  // The fleet first: no job comes in, none goes out -- nor a model's
  // files to a member.
  _share.reset();
  _lender.reset();
  if (_fleet) {
    _fleet->stop();
  }
  // Jobs waiting for a download: cancelled, as the engine's queue is.
  std::map<JobId, Waiting> waiting;
  {
    std::lock_guard lk(_downloads_mu);
    waiting.swap(_waiting);
  }
  for (auto& [id, w] : waiting) {
    engine::JobEvent ev;
    ev.job = id;
    ev.kind = engine::JobEventKind::Cancelled;
    w.sink(ev);
  }
  if (_engine) {
    _engine->shutdown();
  }
  std::vector<std::thread> bg;
  {
    std::lock_guard lk(_bg_mu);
    bg.swap(_bg);
  }
  for (auto& t : bg) {
    if (t.joinable()) {
      t.join();
    }
  }
  // The caches left behind this run: vpipe's scratch in them, done with
  // now -- and the folder too, emptied by a move or a drop.
  for (const auto& left : _caches_left) {
    std::error_code ec;
    fs::remove_all(left / "scratch", ec);
    remove_empty_dirs(left);
  }
  set_log_sink(nullptr);
  _bus.close();
  std::lock_guard lk(_projects_mu);
  // A working copy with unsaved changes stays, to be resumed -- every
  // one, where they live on between runs (valtzctl).
  for (auto& [id, op] : _projects) {
    // Its scratch tray emptied (DESIGN §10a Gen), as at any close.
    if (op.ws) {
      db::Env::Unjournaled quiet;
      (void)empty_tray_(op.ws->project(), id);
    }
    if (op.ws && !_keep_working_copies) {
      (void)op.ws->close(false);
    }
  }
  _projects.clear();
}

std::string
Controller::version() const
{
  return VALTZ_VERSION;
}

bool
Controller::engine_supports(std::string_view op) const
{
  return _engine && _engine->supports(op);
}

std::string
Controller::engine_description() const
{
  return _engine ? _engine->description() : "none";
}

bool
Controller::control_beside_conditions() const
{
  return _engine && _engine->control_beside_conditions();
}

bool
Controller::pins_pictures() const
{
  return _engine && _engine->pins_pictures();
}

bool
Controller::video_attention() const
{
  return _engine && _engine->video_attention();
}

bool
Controller::several_controls() const
{
  return _engine && _engine->several_controls();
}

std::string
Controller::software() const
{
  // The engine running, else the one linked: a Valtz that started none
  // (valtzctl's flatten) names the vpipe it would run.
  std::string e = _engine ? _engine->software() : std::string();
  if (e.empty()) {
    e = engine::linked_engine_software();
  }
  return software_stamp(e);
}

Status
Controller::stamp_file(const fs::path& file) const
{
  return media::stamp_software(file, software());
}

Status
Controller::stamp_file(const fs::path& file, ProjectId pid, AssetId asset,
                       const std::string& only, bool prompt_and_seed) const
{
  // One layer alone: what it shows.
  AssetId shown = asset;
  if (!only.empty()) {
    shown = AssetId();
    if (const project::Project* p = project(pid)) {
      if (auto a = p->asset(asset); a.ok()) {
        for (const auto& l : a->layers) {
          if (l.id == only && l.source) {
            shown = *l.source;
          }
        }
      }
    }
  }
  const std::string model =
      shown.is_nil() ? std::string() : made_with(pid, shown);
  media::MadeFrom made;
  if (prompt_and_seed && !shown.is_nil()) {
    made = made_from(pid, shown).value_or(made);
  }
  return media::stamp_software(file, media::with_model(software(), model),
                               false, made);
}

namespace {

// The models `id`'s pixels were made with, into `out` -- "" for what no
// model made (a markup, a photo, a blank still). `depth` bounds nesting.
void
models_of(const project::Project& p, const AssetId& id,
          std::set<std::string>& out, int depth)
{
  auto a = p.asset(id);
  if (!a.ok() || depth > 16) {
    out.insert("");
    return;
  }
  switch (a->cls) {
  case project::AssetClass::Markup:
    out.insert("");
    return;
  case project::AssetClass::Still:
  case project::AssetClass::Composition: {
    bool any = false;
    for (const auto& l : a->layers) {
      // What is drawn: a hidden layer is not, nor a mask's own pixels.
      if (!l.visible || l.mask || !l.source) {
        continue;
      }
      any = true;
      models_of(p, *l.source, out, depth + 1);
    }
    if (!any) {
      out.insert("");
    }
    return;
  }
  default: {
    auto v = p.version(id);
    out.insert(v.ok() ? media::stamped_model(jget<std::string>(
                            v->info.exif, "Software", ""))
                      : std::string());
    return;
  }
  }
}

}

std::string
Controller::made_with(ProjectId pid, AssetId asset) const
{
  const project::Project* p = project(pid);
  if (!p) {
    return {};
  }
  std::set<std::string> models;
  models_of(*p, asset, models, 0);
  return models.size() == 1 ? *models.begin() : std::string();
}

namespace {

// The generations whose pictures `id` shows, into `out` by asset id --
// "" for a picture no generation made (a photo, a broken link). A sound
// and a markup add nothing. `depth` bounds nesting.
void
generations_of(const project::Project& p, const AssetId& id,
               std::set<std::string>& out, int depth)
{
  auto a = p.asset(id);
  if (!a.ok() || depth > 16) {
    out.insert("");
    return;
  }
  if (a->kind == project::AssetKind::Audio ||
      a->cls == project::AssetClass::Markup) {
    return;
  }
  if (a->cls == project::AssetClass::Still ||
      a->cls == project::AssetClass::Composition) {
    for (const auto& l : a->layers) {
      if (l.visible && !l.mask && l.source) {
        generations_of(p, *l.source, out, depth + 1);
      }
    }
    return;
  }
  if (auto r = p.recipe(a->recipe); r.ok()) {
    // An upscale shows its source's picture, larger.
    if (r->op == engine::kOpUpscaleVideo ||
        r->op == engine::kOpUpscaleImage) {
      const auto in = std::ranges::find(r->inputs, std::string("source"),
                                        &project::RecipeInput::role);
      if (in != r->inputs.end()) {
        generations_of(p, in->asset, out, depth + 1);
        return;
      }
    } else if ((r->op == engine::kOpGenerateImage ||
                r->op == engine::kOpEditImage ||
                r->op == engine::kOpGenerateVideo) &&
               r->params.contains("seed")) {
      out.insert(id.str());
      return;
    }
  }
  // A flat copy: of what it was flattened from.
  if (const auto from = AssetId::parse(
          jget<std::string>(a->from, "asset", ""))) {
    generations_of(p, *from, out, depth + 1);
    return;
  }
  out.insert("");
}

}

std::optional<media::MadeFrom>
Controller::made_from(ProjectId pid, AssetId asset) const
{
  const project::Project* p = project(pid);
  if (!p) {
    return std::nullopt;
  }
  std::set<std::string> made;
  generations_of(*p, asset, made, 0);
  if (made.size() != 1 || made.begin()->empty()) {
    return std::nullopt;
  }
  const auto id = AssetId::parse(*made.begin());
  auto a = p->asset(*id);
  auto r = a.ok() ? p->recipe(a->recipe)
                  : Result<project::Recipe>(a.error());
  if (!r.ok()) {
    return std::nullopt;
  }
  media::MadeFrom m;
  m.prompt = jget<std::string>(r->params, "prompt", "");
  if (auto s = r->params.find("seed");
      s != r->params.end() && s->is_number_integer()) {
    m.seed = s->get<std::int64_t>();
  }
  if (m.empty()) {
    return std::nullopt;
  }
  return m;
}

Json
Controller::log_since(std::uint64_t seq, std::size_t max) const
{
  return _logbook.since(seq, max);
}

void
Controller::clear_log()
{
  _logbook.clear();
}

Json
Controller::machine_status()
{
  Json j = _engine ? _engine->machine_status() : Json::object();
  if (!j.is_object()) {
    j = Json::object();
  }
  // The whole Mac's use beside Valtz's own footprint: the OS's, not the
  // engine's, so it is read here, with or without one.
  if (const std::uint64_t used = models::used_ram_bytes(); used > 0) {
    j["sys_used_bytes"] = used;
  }
  if (!j.contains("phys_total_bytes")) {
    j["phys_total_bytes"] = _hw.ram_bytes;
  }
  // The arithmetic achieved, here and -- with a member connected -- in
  // the fleet.
  if (_engine) {
    const Json t = _engine->throughput();
    for (const char* k : {"gpu_tflops", "ane_tflops", "peak_tflops"}) {
      if (t.contains(k)) {
        j[k] = t[k];
      }
    }
  }
  if (_fleet) {
    if (Json f = _fleet->throughput(); jget(f, "connected", 0) > 0) {
      if (Json p = pair_traffic_(); p.is_object()) {
        f["pair"] = std::move(p);
      }
      j["fleet"] = std::move(f);
    }
  }
  return j;
}

namespace {

// A path as the held ones are compared: absolute, normalized, no
// trailing slash.
std::string
held_path(const fs::path& p)
{
  std::error_code ec;
  fs::path c = fs::weakly_canonical(p, ec);
  std::string s = (ec ? p : c).lexically_normal().string();
  while (s.size() > 1 && s.back() == '/') {
    s.pop_back();
  }
  return s;
}

// What a model's weight files take, for one loaded unwired (vpipe counts
// what a language model reads into its own members nowhere): its
// .safetensors, two folders deep at most.
std::uint64_t
weight_files_bytes(const fs::path& dir)
{
  std::error_code ec;
  std::uint64_t n = 0;
  if (fs::is_regular_file(dir, ec)) {
    return fs::file_size(dir, ec);
  }
  fs::recursive_directory_iterator it(
      dir, fs::directory_options::skip_permission_denied, ec), end;
  for (; !ec && it != end; it.increment(ec)) {
    if (it.depth() > 1) {
      it.disable_recursion_pending();
    }
    if (it->is_regular_file(ec) &&
        it->path().extension() == ".safetensors") {
      n += it->file_size(ec);
    }
  }
  return n;
}

}  // namespace

Json
Controller::memory_held()
{
  Json j = _engine ? _engine->memory_held() : Json::object();
  if (!j.is_object()) {
    return Json::object();
  }
  // Every installed model's folders -- its own, a kept original or
  // copy, its parts linked apart -- for the held directories (a model's
  // folder, a component in it, a part's file) to be named by.
  std::vector<std::pair<std::string, const models::ModelEntry*>> dirs;
  for (const auto& e : _catalog.models()) {
    const auto info = _store->info(e);
    if (info.state != models::InstallState::Installed) {
      continue;
    }
    for (const fs::path& p : {info.dir, info.other_dir}) {
      if (!p.empty()) {
        dirs.emplace_back(held_path(p), &e);
      }
    }
    // A one-file model held by its file (a GGUF of a repo of several):
    // that file, the longest match, names it.
    if (!info.file.empty()) {
      dirs.emplace_back(held_path(info.path()), &e);
    }
    for (const auto& [part, link] : info.parts) {
      if (!link.file.empty()) {
        dirs.emplace_back(held_path(link.file), &e);
      }
    }
  }
  // The longest folder holding it: a component's model, not its repo's.
  auto owner = [&](const std::string& dir) -> const models::ModelEntry* {
    const std::string d = held_path(dir);
    const models::ModelEntry* best = nullptr;
    std::size_t len = 0;
    for (const auto& [p, e] : dirs) {
      const bool in = d == p || (d.size() > p.size() &&
                                 d.compare(0, p.size(), p) == 0 &&
                                 d[p.size()] == '/');
      if (in && p.size() > len) {
        best = e;
        len = p.size();
      }
    }
    return best;
  };
  for (const char* list : {"warm", "weights"}) {
    if (!j.contains(list) || !j[list].is_array()) {
      j[list] = Json::array();
    }
    for (auto& w : j[list]) {
      if (const auto* e = owner(jget<std::string>(w, "dir", ""))) {
        w["model"] = e->id;
        w["name"] = e->name;
        w["role"] = e->role;
      }
    }
  }
  // ITEMS, what the popover draws, each byte once: a hold kept warm,
  // the checkpoints of its own model and -- a language model's -- its
  // drafters folded in (inside its wired bytes, or, loaded unwired,
  // added to its files' size); then every other checkpoint resident.
  // Its part, by vpipe's kind: "krea2-dit", "qwen-text-encoder",
  // "flux2-vae-decoder", "language-model".
  auto part_of = [](const std::string& kind) -> std::string {
    auto has = [&](std::string_view t) {
      return kind.find(t) != std::string::npos;
    };
    if (kind == "language-model") return "helper";
    if (has("vae")) return "vae";
    if (has("dit")) return "dit";
    if (has("encoder")) return "text-encoder";
    return kind;
  };
  std::vector<bool> folded(j["weights"].size(), false);
  Json items = Json::array();
  for (const auto& w : j["warm"]) {
    const std::string dir = jget<std::string>(w, "dir", "");
    const std::string model = jget<std::string>(w, "model", "");
    const bool lm = jget<std::string>(w, "kind", "") == "language-model";
    // Its own and, a language model's, its drafters (catalog
    // engine.vpipe's mtp_drafter / dflash_drafter, `requires`).
    std::vector<std::string> own{model};
    if (const auto* e = lm ? _catalog.find(model) : nullptr) {
      const Json vp = jget(e->engine, "vpipe", Json::object());
      for (const char* k :
           {"mtp_drafter", "dflash_drafter", "dflash_drafter_was"}) {
        own.push_back(jget<std::string>(vp, k, ""));
      }
      for (const auto& a : jget(vp, "dflash_drafter_also", Json::array())) {
        if (a.is_string()) { own.push_back(a.get<std::string>()); }
      }
      own.insert(own.end(), e->requires_models.begin(),
                 e->requires_models.end());
    }
    std::uint64_t bytes = jget<std::uint64_t>(w, "bytes", 0);
    // A language model's whole hold where vpipe says it (its memory
    // report's held_bytes): its wired bytes leave out what it filled
    // after its load -- Flash-Next's n-gram table held in memory, 38 GB,
    // never wired -- which would read as working memory.
    if (const auto held = jget<std::uint64_t>(w, "held_bytes", 0);
        lm && held > bytes) {
      bytes = held;
    }
    bool estimated = false;
    // The drafters' weight sets, and all it folds in.
    std::uint64_t folded_bytes = 0, folded_all = 0;
    for (std::size_t i = 0; i < j["weights"].size(); ++i) {
      const auto& c = j["weights"][i];
      const std::string m = jget<std::string>(c, "model", "");
      const bool same_dir = jget<std::string>(c, "dir", "") == dir;
      // A stage's model folds its own folder's set alone: a DiT and a
      // VAE of one model are each their own.
      if (folded[i] || !(same_dir || (lm && !m.empty() &&
          std::find(own.begin(), own.end(), m) != own.end()))) {
        continue;
      }
      folded[i] = true;
      const auto n = jget<std::uint64_t>(c, "bytes", 0);
      folded_all += n;
      if (!same_dir) folded_bytes += n;
    }
    if (lm && bytes == 0) {
      // Loaded unwired: vpipe counts none of what it read -- its files'
      // size stands for it, its drafters' weight sets beside them.
      bytes = weight_files_bytes(dir) + folded_bytes;
      estimated = bytes > 0;
    } else if (bytes < folded_all) {
      // Kept with fewer bytes than its weight sets hold (a VAE kept with
      // none): those, at least.
      bytes = folded_all;
      estimated = true;
    }
    Json it{{"part", part_of(jget<std::string>(w, "kind", ""))},
            {"kind", jget<std::string>(w, "kind", "")},
            {"name", jget<std::string>(w, "name",
                                       fs::path(dir).filename().string())},
            {"model", model},
            {"dir", dir},
            {"bytes", bytes},
            {"kv_bytes", jget<std::uint64_t>(w, "kv_bytes", 0)},
            {"seconds", jget<double>(w, "seconds", 0.0)},
            {"warm", true}};
    if (estimated) it["estimated"] = true;
    items.push_back(std::move(it));
  }
  for (std::size_t i = 0; i < j["weights"].size(); ++i) {
    if (folded[i]) {
      continue;
    }
    const auto& c = j["weights"][i];
    const std::string dir = jget<std::string>(c, "dir", "");
    items.push_back(
        {{"part", "weights"},
         {"name", jget<std::string>(c, "name",
                                    fs::path(dir).filename().string())},
         {"model", jget<std::string>(c, "model", "")},
         {"dir", dir},
         {"bytes", jget<std::uint64_t>(c, "bytes", 0)},
         {"holders", jget<std::int64_t>(c, "holders", 0)},
         {"parked", jget<bool>(c, "parked", false)},
         {"warm", false}});
  }
  // MODELS, what the popover draws: each model once -- its items above
  // (what it keeps) and what it holds while it runs, from vpipe's
  // `owned`: every Metal buffer counted for the checkpoint it was made
  // for, by use -- the weights it keeps, the blocks it streams, its
  // expert cache, its K/V and its scratch (DESIGN §15 0zzz). Without
  // it, all of that was "working memory": 100.7 GB of 106.8 while a
  // MiniMax H3 clip was made (2026-11-05). A model's total is the larger
  // of what its folders own and what its items say it keeps -- mapped
  // weights, a table filled on a thread of its own, are no folder's
  // allocation -- the difference going with its weights. A folder of no
  // model is one of its own, by its name; what no folder owns (a stage
  // holding none, a thread nothing owned) stays working memory.
  struct Held {
    std::string model, name, role;
    std::map<std::string, std::uint64_t> uses;
    std::uint64_t kept = 0;
    std::vector<std::string> parts;
    bool warm = false, estimated = false, parked = true, items = false;
    double seconds = 0;
  };
  std::map<std::string, Held> held;
  auto entry = [&](const std::string& dir, const std::string& model,
                   const std::string& name, const std::string& role)
      -> Held& {
    const std::string key = !model.empty() ? model : "folder:" + dir;
    Held& h = held[key];
    if (h.model.empty() && h.name.empty()) {
      h.model = model;
      h.name = name;
      h.role = role;
    }
    return h;
  };
  auto folder_name = [](const std::string& dir) {
    const fs::path p = fs::path(dir).lexically_normal();
    return (p.has_filename() ? p.filename() : p.parent_path().filename())
        .string();
  };
  for (const auto& it : items) {
    const std::string model = jget<std::string>(it, "model", "");
    const std::string dir = held_path(jget<std::string>(it, "dir", ""));
    const auto* e = model.empty() ? nullptr : _catalog.find(model);
    Held& h = entry(dir, model,
                    e != nullptr ? e->name
                                 : jget<std::string>(it, "name", ""),
                    e != nullptr ? e->role : std::string());
    h.items = true;
    h.kept += jget<std::uint64_t>(it, "bytes", 0) +
              jget<std::uint64_t>(it, "kv_bytes", 0);
    const std::string part = jget<std::string>(it, "part", "");
    if (std::find(h.parts.begin(), h.parts.end(), part) == h.parts.end()) {
      h.parts.push_back(part);
    }
    if (jget<bool>(it, "warm", false)) {
      h.warm = true;
      h.seconds = std::max(h.seconds, jget<double>(it, "seconds", 0.0));
    }
    h.parked = h.parked && jget<bool>(it, "parked", false);
    h.estimated = h.estimated || jget<bool>(it, "estimated", false);
  }
  for (const auto& o : jget(j, "owned", Json::array())) {
    const std::string raw = jget<std::string>(o, "dir", "");
    const auto bytes = jget<std::uint64_t>(o, "bytes", 0);
    if (raw.empty() || bytes == 0) {
      continue;
    }
    const std::string dir = held_path(raw);
    const auto* e = owner(dir);
    Held& h = entry(dir, e != nullptr ? e->id : std::string(),
                    e != nullptr ? e->name : folder_name(dir),
                    e != nullptr ? e->role : std::string());
    h.uses[jget<std::string>(o, "use", "scratch")] += bytes;
  }
  Json out_models = Json::array();
  std::uint64_t attributed = 0;
  for (auto& [key, h] : held) {
    std::uint64_t owned = 0;
    for (const auto& [use, n] : h.uses) {
      owned += n;
    }
    if (h.kept > owned) {
      h.uses["weights"] += h.kept - owned;
    }
    const std::uint64_t total = std::max(h.kept, owned);
    if (total == 0) {
      continue;
    }
    attributed += total;
    Json uses = Json::object();
    for (const auto& [use, n] : h.uses) {
      if (n > 0) {
        uses[use] = n;
      }
    }
    // Set aside only where all it holds is its parked weight sets.
    const bool parked = h.items && h.parked && !h.warm && owned == 0;
    Json m{{"model", h.model}, {"name", h.name}, {"role", h.role},
           {"bytes", total}, {"uses", std::move(uses)},
           {"parts", h.parts}, {"warm", h.warm}, {"parked", parked}};
    if (h.warm) {
      m["seconds"] = h.seconds;
    }
    if (h.estimated) {
      m["estimated"] = true;
    }
    out_models.push_back(std::move(m));
  }
  std::sort(out_models.begin(), out_models.end(),
            [](const Json& a, const Json& b) {
              return jget<std::uint64_t>(a, "bytes", 0) >
                     jget<std::uint64_t>(b, "bytes", 0);
            });
  j["items"] = std::move(items);
  j["models"] = std::move(out_models);
  // What the models hold, together: the rest of the Metal allocations is
  // working memory.
  j["attributed_bytes"] = attributed;
  return j;
}

namespace {

constexpr std::uint64_t kMB = std::uint64_t{1} << 20;
constexpr std::uint64_t kGB = std::uint64_t{1} << 30;
// The least a limit set may be: below it a model's scratch alone goes
// unprotected, and nothing it runs from stays wired.
constexpr std::uint64_t kWiredLimitMin = kGB;

// A size in GB as a person reads it in a message: "17.8 GB", "8 GB".
std::string
gb_words(std::uint64_t bytes)
{
  const double gb = static_cast<double>(bytes) / static_cast<double>(kGB);
  return std::abs(gb - std::round(gb)) < 0.05
             ? std::format("{:.0f} GB", gb)
             : std::format("{:.1f} GB", gb);
}

}  // namespace

std::uint64_t
Controller::wired_limit_max_() const
{
  // What the GPU keeps resident: vpipe caps its pool there -- wiring past
  // it buys a working set the driver pages against.
  return _hw.gpu_working_set_bytes > 0 ? _hw.gpu_working_set_bytes
                                       : _hw.ram_bytes;
}

Json
Controller::wired_limit() const
{
  const std::uint64_t max = wired_limit_max_();
  const std::uint64_t chosen = jget<std::uint64_t>(
      read_settings(_paths.support / "memory.json"), "wired_limit_mb", 0) *
      kMB;
  const Json e = _engine->wired_limit();
  // Automatic is vpipe's own (its wired_pool_pct, 75% of the memory),
  // capped where vpipe caps it; without an engine, its rule.
  std::uint64_t automatic = jget<std::uint64_t>(e, "auto_mb", 0) * kMB;
  if (automatic == 0) {
    automatic = _hw.ram_bytes / 4 * 3;
  }
  automatic = std::min(automatic, max);
  const Json held = _engine->memory_held();
  return {{"chosen", chosen},
          {"automatic", automatic},
          {"min", std::min(kWiredLimitMin, max)},
          {"max", max},
          {"in_force", std::min(jget<std::uint64_t>(e, "limit_mb", 0) * kMB,
                                max)},
          {"used", jget<std::uint64_t>(held, "wired_used", 0)},
          {"pending", jget(e, "pending", false)}};
}

Status
Controller::set_wired_limit(std::uint64_t bytes)
{
  const std::uint64_t max = wired_limit_max_();
  const std::uint64_t min = std::min(kWiredLimitMin, max);
  if (bytes != 0 && (bytes < min || bytes > max)) {
    return make_error(Code::InvalidArgument, msg::kWiredLimitRange,
                      {{"min", gb_words(min)}, {"max", gb_words(max)}});
  }
  const std::uint64_t mb = bytes / kMB;
  const fs::path file = _paths.support / "memory.json";
  Json all = read_settings(file);
  if (mb == 0) {
    all.erase("wired_limit_mb");
  } else {
    all["wired_limit_mb"] = mb;
  }
  VALTZ_TRY(write_settings(file, all));
  _engine->set_wired_limit_mb(mb);
  return ok_status();
}

Json
Controller::reproducibility() const
{
  const Json kept = read_settings(_paths.support / "reproducibility.json");
  const bool i8 = _hw.gpu_matrix_cores;
  return {{"skip_autotune", jget(kept, "skip_autotune", false)},
          {"lock_ane_split", jget(kept, "lock_ane_split", false)},
          {"ane_share", models::ane_share_of(_hw, false, false)},
          {"ane_share_int8", models::ane_share_of(_hw, i8, false)}};
}

Status
Controller::set_reproducibility(const Json& changes)
{
  const fs::path file = _paths.support / "reproducibility.json";
  Json all = read_settings(file);
  for (const char* k : {"skip_autotune", "lock_ane_split"}) {
    if (changes.is_object() && changes.contains(k)) {
      if (!changes[k].is_boolean()) {
        return make_error(Code::InvalidArgument,
                          std::format("{} takes true or false", k));
      }
      all[k] = changes[k].get<bool>();
    }
  }
  return write_settings(file, all);
}

void
Controller::stamp_reproducible_(Json& t) const
{
  if (!t.is_object()) {
    return;
  }
  const Json kept = read_settings(_paths.support / "reproducibility.json");
  if (jget(kept, "skip_autotune", false)) {
    t["autotune"] = false;
  }
  // The share only where the Neural Engine takes a feed-forward: on any
  // other job a key would say nothing to vpipe and change the recipe.
  if (jget(kept, "lock_ane_split", false) && jget(t, "ane_ffn", false)) {
    t["ane_rows"] = models::ane_share_of(
        _hw, jget(t, "i8_gemm", false) && _hw.gpu_matrix_cores,
        jget(t, "ane_int8", false));
  }
}

Json
Controller::gpu_thermal(int window_ms)
{
  return _engine ? _engine->gpu_thermal(window_ms) : Json::object();
}

void
Controller::post_(std::string kind, JobId job, Json data,
                  engine::TensorPtr tensor)
{
  // What the fleet's members read of this one changed: busy or not,
  // the models here.
  const bool tell = _fleet && (kind == "job.queued" ||
                               kind == "job.started" ||
                               kind == "job.finished" ||
                               kind == "job.failed" ||
                               kind == "job.cancelled" ||
                               kind == "models.changed");
  // An agent's picture landing (on the agent's own thread); the prompt
  // enhancer's reply, for the agent's own enhance_prompt.
  if (_agent && (kind == "job.finished" || kind == "job.failed" ||
                 kind == "job.cancelled" || kind == "assist.enhanced")) {
    _agent->on_event(kind, job, data);
  }
  // A running task's latest live preview -- its TAE's frames, a 2K
  // clip's draft, a program's frame -- kept for task_preview (an agent's,
  // an MCP client's) until the task ends.
  if (kind == "job.preview" && tensor) {
    std::lock_guard lk(_previews_mu);
    LivePreview& lp = _previews[job];
    lp.tensor = tensor;
    lp.data = data;
    lp.at = project::now_ms();
    ++lp.count;
  }
  // The server's jobs waited for, its clips' progress followed.
  if (_serve && kind.starts_with("job.")) {
    _serve->on_event(kind, job, data);
  }
  // A job's events name its project: an app showing several projects at
  // once -- a window each -- keeps each one's jobs apart. (No caller
  // holds the job table's lock here.)
  if (!job.is_nil() && kind.starts_with("job.") && data.is_object() &&
      !data.contains("project")) {
    ProjectId pid;
    _jobs.update(job, [&](const JobRecord& r) { pid = r.project; });
    if (!pid.is_nil()) {
      data["project"] = pid.str();
    }
  }
  Event ev;
  ev.kind = std::move(kind);
  ev.job = job;
  ev.data = std::move(data);
  ev.tensor = std::move(tensor);
  _bus.post(std::move(ev));
  if (tell) {
    _fleet->self_changed();
  }
}

void
Controller::finish_job_(JobId id, JobState st, std::string message)
{
  // A failure in the Log too: the app says it for a moment (an
  // upscale's soundtrack refused flashed by, and the Log had nothing).
  if (st == JobState::Failed) {
    const auto r = _jobs.get(id);
    VALTZ_LOG_WARN("jobs", "{} {} failed: {}",
                   r ? (r->title.empty() ? r->op : r->title)
                     : std::string("job"),
                   id.str(), message);
  }
  std::vector<std::string> scratch;
  _jobs.update(id, [&](JobRecord& r) {
    r.state = st;
    r.message = std::move(message);
    r.finished_ms = project::now_ms();
    if (st == JobState::Finished) {
      r.progress = 1.0f;
    }
    scratch.swap(r.scratch);
  });
  // What was laid beside its inputs for it alone.
  for (const auto& f : scratch) {
    std::error_code ec;
    fs::remove(f, ec);
  }
  {
    std::lock_guard lk(_job_commands_mu);
    _withdrawn.erase(id);
  }
  {
    std::lock_guard lk(_timing_mu);
    _timing.erase(id);
  }
  {
    std::lock_guard lk(_previews_mu);
    _previews.erase(id);
  }
  // What was held for it goes on, or fails.
  release_held_(id, st);
  // A plan's Start put together once its last take is made.
  plan_job_finished_(id, st);
  // A plan from a clip goes on with what it read.
  video_plan_job_finished_(id, st);
}

// ---- extensions -------------------------------------------------------

void
Controller::load_extensions_(engine::EngineConfig& ecfg)
{
  if (!_cfg.extensions) {
    return;
  }
  std::vector<ext::Root> roots;
  if (_cfg.extension_roots.empty()) {
    roots = ext::standard_roots(_paths.support);
  } else {
    for (const auto& r : _cfg.extension_roots) {
      roots.push_back({r, false});
    }
  }
  _extensions = ext::discover(
      roots, ext::read_disabled(_paths.support / "extensions.json"));
  for (const auto& e : _extensions) {
    if (!e.admitted()) {
      if (e.state != "disabled") {
        VALTZ_LOG_WARN("extensions", "{} not taken: {} {} ({})",
                       e.id.empty() ? e.dir.filename().string() : e.id,
                       e.why, to_text(e.why_args), e.dir.string());
      }
      continue;
    }
    for (const auto& p : e.plugins) {
      ecfg.backends.push_back({e.id, p.file, p.abi, p.required, p.stages});
    }
  }
}

void
Controller::take_extensions_()
{
  // Whether the engine could have loaded a backend at all: without one,
  // nothing runs anyway, and the package is still listed whole.
  const bool engine_up = _engine && _engine->available();
  const Json backs = _engine ? _engine->backends() : Json::array();
  for (auto& e : _extensions) {
    if (!e.admitted()) {
      continue;
    }
    // One plugin that did not load and nothing the package declares can
    // run: none of it is offered.
    for (const auto& b : engine_up ? backs : Json::array()) {
      if (jget<std::string>(b, "extension", "") == e.id &&
          jget<std::string>(b, "state", "") != "loaded") {
        e.state = "backend-failed";
        e.why = jget<std::string>(b, "why", "");
        e.why_args = jget(b, "args", Json::object());
        break;
      }
    }
    if (e.state == "backend-failed") {
      VALTZ_LOG_WARN("extensions", "{}: its backend did not load ({}); "
                     "none of it is offered", e.id, e.why);
      continue;
    }
    const models::Contributor who{e.id, e.version, e.dir, _cfg.language};
    for (auto& w : _catalog.add(e.doc, who)) {
      e.withheld.push_back(std::move(w));
    }
    if (!e.withheld.empty()) {
      e.state = "partial";
    }
    for (const auto& w : e.withheld) {
      VALTZ_LOG_WARN("extensions", "{}: {} withheld: {} ({})", e.id,
                     w.item, w.why, w.detail);
    }
    VALTZ_LOG_INFO("extensions", "{} {} taken ({} model(s), interface "
                   "{})", e.id, e.version,
                   jget(e.doc, "models", Json::array()).size(),
                   e.interface);
  }
}

Json
Controller::extensions() const
{
  const auto& host = ext::Interface::host();
  const Json backs = _engine ? _engine->backends() : Json::array();
  Json list = Json::array();
  for (const auto& e : _extensions) {
    Json j = ext::to_json(e, _cfg.language);
    Json mine = Json::array();
    for (const auto& b : backs) {
      if (jget<std::string>(b, "extension", "") == e.id) {
        mine.push_back(b);
      }
    }
    j["backends"] = std::move(mine);
    list.push_back(std::move(j));
  }
  return {{"interface", {{"current", host.current},
                         {"oldest", host.oldest},
                         {"features", host.features},
                         {"shapes", host.shapes}}},
          {"extensions", std::move(list)}};
}

Status
Controller::set_extension_enabled(const std::string& id, bool on)
{
  const bool known = std::any_of(_extensions.begin(), _extensions.end(),
                                 [&](const ext::Extension& e) {
                                   return e.id == id;
                                 });
  if (!known) {
    return make_error(Code::NotFound,
                      std::format("no extension {}", id));
  }
  const fs::path file = _paths.support / "extensions.json";
  auto off = ext::read_disabled(file);
  if (on) {
    off.erase(id);
  } else {
    off.insert(id);
  }
  return ext::write_disabled(file, off);
}

Json
Controller::classify_weights(const fs::path& path) const
{
  return models::classify_checkpoint(path, _catalog.recognize_rules());
}

std::string
Controller::skill_text(std::string_view name) const
{
  if (name.empty()) {
    return {};
  }
  if (const std::string* s = _catalog.skill(name)) {
    return *s;
  }
  // A maker's own text, downloaded where it may not ship (a license that
  // bars commercial use): read from where it lies, each time -- it is a
  // few KB, and a download or a removal takes effect at once.
  const std::string key(name);
  for (const auto& e : _catalog.models()) {
    const Json provides = jget(e.prompting, "provides", Json::object());
    if (!provides.is_object() || !provides.contains(key) ||
        !provides[key].is_string()) {
      continue;
    }
    const auto info = _store->info(e);
    if (info.state != models::InstallState::Installed) {
      continue;
    }
    const fs::path at = info.dir / provides[key].get<std::string>();
    const auto read = [](const fs::path& f) {
      std::ifstream in(f, std::ios::binary);
      return std::string((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
    };
    std::error_code ec;
    if (!fs::is_directory(at, ec)) {
      if (std::string text = read(at); !text.empty()) {
        return text;
      }
      continue;
    }
    // A skill as its folder (an agent skill): its SKILL.md, then the
    // guide files it names under references/, each headed by its path
    // -- the skill whole, as an agent reading it would have it.
    std::string text = read(at / "SKILL.md");
    if (text.empty()) {
      continue;
    }
    std::vector<fs::path> refs;
    for (const auto& d : fs::directory_iterator(at / "references", ec)) {
      if (d.is_regular_file(ec) && d.path().extension() == ".md") {
        refs.push_back(d.path());
      }
    }
    std::ranges::sort(refs);
    for (const auto& f : refs) {
      std::string body = read(f);
      while (!text.empty() && text.back() == '\n') {
        text.pop_back();
      }
      text += std::format("\n\n=== references/{} ===\n\n{}",
                          f.filename().string(), body);
    }
    return text;
  }
  return std::string(assist::rewrite_prompt(name));
}

// ---- models -----------------------------------------------------------

std::vector<models::CapabilityStatus>
Controller::capabilities() const
{
  using models::Capability;
  const models::NeedFound found = [this](const models::ModelEntry& m,
                                         const models::ModelEntry& need) {
    return part_found_(m, need);
  };
  auto caps = !_engine || !_engine->available()
                  ? models::resolve_capabilities(_catalog, *_store, _hw,
                                                 nullptr, found)
                  : models::resolve_capabilities(
                        _catalog, *_store, _hw,
                        [this](Capability c) { return engine_runs_(c); },
                        found);
  // What a member taking jobs offers is ready here too: it runs there.
  if (_fleet) {
    std::set<std::string> theirs;
    for (const auto& member : _fleet->members()) {
      const Json self = jget(member, "self", Json::object());
      if (!jget(self, "accepting", false)) {
        continue;
      }
      for (const auto& f : jget(self, "features", Json::array())) {
        if (f.is_string()) {
          theirs.insert(f.get<std::string>());
        }
      }
    }
    for (auto& c : caps) {
      if (c.availability != models::Availability::Ready &&
          theirs.contains(models::to_str(c.capability))) {
        c.availability = models::Availability::Ready;
      }
    }
  }
  // What is on its way: a job asked of it waits for its download.
  for (auto& c : caps) {
    for (auto& o : c.options) {
      o.downloading = o.entry && downloading(o.entry->id);
    }
  }
  return caps;
}

bool
Controller::engine_runs_(models::Capability c) const
{
  using models::Capability;
  if (!_engine || !_engine->available()) {
    return false;
  }
  // Which engine op realizes each capability.
  switch (c) {
  case Capability::TextToImage:
  case Capability::LivePreview:
  case Capability::AlphaOutput:
    return _engine->supports(engine::kOpGenerateImage);
  case Capability::ImageEdit:
    return _engine->supports(engine::kOpEditImage);
  case Capability::TextToVideo:
  case Capability::ImageToVideo:
  case Capability::ReferenceToVideo:
  case Capability::AudioOutput:
    return _engine->supports(engine::kOpGenerateVideo);
  case Capability::TextToAudio:
    return _engine->supports(engine::kOpGenerateAudio);
  case Capability::TextToSpeech:
    return _engine->supports(engine::kOpGenerateSpeech);
  case Capability::Transcribe:
    return _engine->supports(engine::kOpTranscribeAudio);
  case Capability::VideoSummary:
    return _engine->supports(engine::kOpSummarizeVideo);
  case Capability::AudioSeparate:
  case Capability::AudioSeparateLead:
    return _engine->supports(engine::kOpSeparateAudio);
  case Capability::MakeRefMod:
    return _engine->supports(engine::kOpMakeRefMod);
  case Capability::UpscaleVideo:
    return _engine->supports(engine::kOpUpscaleVideo);
  case Capability::UpscaleImage:
    return _engine->supports(engine::kOpUpscaleImage);
  case Capability::InterpolateVideo:
    return _engine->supports(engine::kOpInterpolateVideo);
  case Capability::EstimateDepth:
    return _engine->supports(engine::kOpEstimateDepth);
  case Capability::MakeMesh:
    return _engine->supports(engine::kOpMakeMesh);
  case Capability::MakeGaussians:
    return _engine->supports(engine::kOpMakeGaussians);
  case Capability::EstimatePose:
    return _engine->supports(engine::kOpEstimatePose);
  case Capability::EstimateNormals:
    return _engine->supports(engine::kOpExtractClay);
  case Capability::PromptEnhance:
  case Capability::Intent:
  case Capability::MicroAgent:
    return _engine->supports(engine::kOpChat);
  default:
    return false;
  }
}

Json
Controller::capability_tree() const
{
  const fs::path valtz_root = _store->download_root();
  // In a folder of Valtz's own: the models folder, or one kept.
  auto ours = [this](const fs::path& p) {
    return !_store->own_root_of(p).empty();
  };
  Json families = Json::array();
  const Json sources = _engine->download_sources();
  // The members sharing a model (DESIGN §11d): a row not here offers a
  // copy from each.
  const auto copies = fleet_copies_();
  for (const auto& f : _catalog.families()) {
    Json members = Json::array();
    for (const auto& mem : f.members) {
      const models::ModelEntry* e = _catalog.find(mem.model);
      if (!e) {
        continue;
      }
      // A line of VERSIONS is shown as the version that runs -- its row's
      // download, link, check and delete that version's -- with the
      // others to choose from.
      Json versions;
      if (!e->versions.empty()) {
        versions = model_versions(e->id);
        e = version_in_use(*e);
      }
      const auto info = _store->info(*e);
      const bool installed =
          info.state == models::InstallState::Installed;
      std::string source;
      if (info.state != models::InstallState::Missing) {
        source = info.linked                  ? "link"
                 : ours(info.dir)              ? "valtz"
                                              : "vpipe";
      }
      members.push_back({
        {"model", e->id}, {"label", mem.label}, {"name", e->name},
        {"role", e->role}, {"hf_path", e->hf_path},
        {"url", "https://huggingface.co/" + e->hf_path},
        {"state", models::to_str(info.state)},
        // (A frame's parts linked apart -- ComfyUI's files, what it runs
        // -- counted with it.)
        {"bytes", [&] {
           std::uint64_t b = info.bytes;
           for (const auto& [part, l] : info.frame_laid
                                            ? info.parts
                                            : decltype(info.parts){}) {
             std::error_code pec;
             const auto n = l.present ? fs::file_size(l.file, pec) : 0;
             b += pec ? 0 : n;
           }
           return b;
         }()},
        {"disk_gb", e->disk_gb}, {"fits", e->min_ram_gb <= _hw.ram_gb()},
        {"min_ram_gb", e->min_ram_gb},
        {"path", installed ? info.path().string() : std::string()},
        {"source", source}, {"license", e->license}, {"notes", e->notes},
        {"gated", e->gated},
        // Its configuration alone (catalog `frame`): ready with a DiT
        // given apart; its Download brings the weights.
        {"frame", info.frame},
        // Registered from ComfyUI files (catalog `check.comfy`).
        {"comfy", e->check.contains("comfy")},
        {"origin", e->origin},
        // The parts that can run from Draw Things checkpoints (catalog
        // `check.drawthings`), and the ones linked.
        {"drawthings", [&] {
           Json parts = Json::array();
           const Json dt = jget(e->check, "drawthings", Json::object());
           for (auto it = dt.begin(); dt.is_object() && it != dt.end();
                ++it) {
             parts.push_back(it.key());
           }
           return parts;
         }()},
      });
      for (const auto& [part, l] : info.parts) {
        members.back()["parts"][part] = {{"path", l.file.string()},
                                         {"present", l.present}};
        // Where they are from: Draw Things' .ckpt stores, else ComfyUI
        // files (.safetensors, whole components).
        members.back()["parts_from"] =
            l.file.extension() == ".ckpt" ? "drawthings" : "comfyui";
      }
      if (versions.is_object()) {
        members.back()["line"] = mem.model;
        members.back()["version"] = e->version;
        members.back()["versions"] = versions;
      }
      // Fetched from its makers' own URL (DESIGN §4u): their page, and
      // where it comes from -- no hub's mirrors.
      if (e->source.is_object() && !e->source.empty()) {
        members.back()["url"] = jget<std::string>(e->source, "page", "");
        members.back()["host"] = jget<std::string>(e->source, "host", "");
        members.back()["sources"] = Json::array();
      }
      // A family whose license asks for its makers' name and link: its
      // rows' link is their site.
      if (!f.credit_url.empty()) {
        members.back()["url"] = f.credit_url;
        members.back()["site"] = f.credit_name;
      }
      // Where it can be downloaded from: each source that carries its
      // repo, under its path there (a mirror may name it otherwise).
      if (e->quantize_from.empty() && !e->hf_path.empty() &&
          !(e->source.is_object() && !e->source.empty())) {
        Json from = Json::array();
        for (const auto& s : sources) {
          const auto name = jget<std::string>(s, "name", "");
          if (auto there = _engine->source_path(name, e->hf_path);
              !there.empty()) {
            from.push_back({{"name", name}, {"path", there}});
          }
        }
        members.back()["sources"] = std::move(from);
      }
      // Copied from a member of the fleet that shares it (DESIGN §11d).
      if (e->quantize_from.empty()) {
        if (auto it = copies.find(e->id); it != copies.end()) {
          members.back()["fleet"] = it->second;
        }
      }
      // A quantized variant: made here from its source (no download),
      // which must be here first; no page of its own on Hugging Face.
      if (!e->quantize_from.empty()) {
        const auto* src = _catalog.find(e->quantize_from);
        Json& row = members.back();
        row["url"] = "";
        row["quantize"] = {
            {"from", e->quantize_from},
            {"from_name", src ? src->name : e->quantize_from},
            {"bits", e->quantize_bits},
            {"group_size", e->quantize_group},
            {"ready", src && _store->info(*src).state ==
                                 models::InstallState::Installed}};
      }
      // A compressed copy in its download's place (DESIGN §8b): its
      // width, and what the download took -- or kept beside it, which
      // of the two is in use.
      Json& row = members.back();
      // Which of Valtz's models folders holds it -- "fast", "slow" -- and
      // what came down of it so far; "" a link's or vpipe's.
      if (info.state != models::InstallState::Missing && !info.linked) {
        row["storage"] = storage_of_(info.dir);
      }
      if (const int bits = std::max(info.compressed_bits, info.other_bits);
          bits > 0) {
        const bool in_use = info.compressed_bits > 0;
        const fs::path copy = in_use ? info.dir : info.other_dir;
        std::ifstream in(copy / models::ModelStore::kCompressedMarker);
        const Json mark = in ? Json::parse(in, nullptr, false) : Json();
        row["compressed"] = {
            {"bits", bits},
            {"bytes", in_use ? info.bytes : info.other_bytes},
            {"original_bytes", jget<std::uint64_t>(mark, "original_bytes",
                                                   0)},
            {"in_use", in_use},
            {"original_kept", !info.other_dir.empty()}};
      }
      // Compressible: what each width would take -- or why not here (not
      // installed, compressed already, a link's or vpipe's files).
      if (!e->compress.empty()) {
        const std::string why =
            !installed || info.frame_laid ? "missing"
            : info.compressed_bits > 0 || info.other_bits > 0
                ? "compressed"
            : info.linked              ? "link"
            : !ours(info.dir)          ? "vpipe"
            : !_engine->supports(engine::kOpQuantizeModel) ? "engine"
                                                           : "";
        Json widths = Json::array();
        if (why.empty()) {
          for (const int bits : e->compress_bits) {
            const auto est = compress_estimate_(*e, info.dir, bits);
            widths.push_back(
                {{"bits", bits}, {"bytes", est.total},
                 {"saves", est.original > est.total
                               ? est.original - est.total : 0}});
          }
        }
        // `bits` the widths offered, measured or not (MAGI-2-preview: 8)
        row["compress"] = {{"ready", why.empty()}, {"why", why},
                           {"bits", e->compress_bits},
                           {"widths", std::move(widths)}};
      }
      // Its last read-speed test, while it is still where it was made.
      if (installed) {
        std::lock_guard lk(_read_speed_mu);
        if (auto it = _read_speeds.find(e->id);
            it != _read_speeds.end() &&
            jget<std::string>(it->second, "path", "") ==
                info.path().string()) {
          row["read_speed"] = it->second;
        }
      }
    }
    // A feature is ready where a member makes it here: installed, it
    // fits, and the engine has the graph.
    Json features = Json::array();
    for (const auto& ft : f.features) {
      std::string why = "engine";
      for (const auto& mem : f.members) {
        const models::ModelEntry* e = _catalog.find(mem.model);
        if (!e) {
          continue;
        }
        for (const auto c : models::feature_capabilities(ft)) {
          if (!e->has(c) || !engine_runs_(c) || !upscaler_runs_(*e)) {
            continue;
          }
          const bool fits = e->min_ram_gb <= _hw.ram_gb();
          const bool installed = _store->info(*e).state ==
                                 models::InstallState::Installed;
          const std::string here = !fits        ? "memory"
                                   : !installed ? "download"
                                                : "ready";
          // The best of the members: ready, else a download, else
          // memory.
          auto score = [](const std::string& w) {
            return w == "ready" ? 3 : w == "download" ? 2
                   : w == "memory" ? 1 : 0;
          };
          if (score(here) > score(why)) {
            why = here;
          }
        }
      }
      features.push_back({{"feature", ft}, {"available", why == "ready"},
                          {"why", why}});
    }
    Json fam = {{"id", f.id}, {"name", f.name},
                {"features", std::move(features)},
                {"members", std::move(members)}};
    if (!f.credit_name.empty()) {
      fam["credit"] = {{"name", f.credit_name}, {"url", f.credit_url}};
    }
    families.push_back(std::move(fam));
  }
  // The slow models folder, where one is set: a download can go there,
  // a model be moved there and back.
  Json slow;
  if (const fs::path sp = paths().models_slow; !sp.empty()) {
    std::error_code ec;
    slow = {{"path", sp.string()}, {"there", fs::is_directory(sp, ec)}};
  }
  return {{"families", std::move(families)},
          {"slow_storage", slow},
          {"download_root", valtz_root.string()},
          {"download_sources", sources},
          {"download_source", download_source_()}};
}

namespace {

// What the files under `dir` hold, in bytes; 0 when it is not there.
std::uint64_t
folder_bytes(const fs::path& dir)
{
  std::error_code ec;
  if (fs::is_regular_file(dir, ec)) {
    return fs::file_size(dir, ec);
  }
  std::uint64_t n = 0;
  for (auto it = fs::recursive_directory_iterator(
           dir, fs::directory_options::skip_permission_denied, ec);
       it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (ec) {
      break;
    }
    if (it->is_regular_file(ec) && !it->is_symlink(ec)) {
      n += it->file_size(ec);
    }
  }
  return n;
}

// When `path` was made (its birth time, as the Finder's "Created"), ms
// since 1970; 0 when it cannot be read.
std::int64_t
created_ms(const fs::path& path)
{
  struct stat st {};
  if (::stat(path.c_str(), &st) != 0) {
    return 0;
  }
  return static_cast<std::int64_t>(st.st_birthtimespec.tv_sec) * 1000 +
         st.st_birthtimespec.tv_nsec / 1'000'000;
}

}

Json
Controller::storage_report() const
{
  std::error_code ec;
  Json out = Json::object();
  const auto space = fs::space(_paths.support, ec);
  out["volume"] = {{"path", _paths.support.string()},
                   {"capacity", ec ? 0 : space.capacity},
                   {"free", ec ? 0 : space.available}};

  // Each drive a Valtz folder or one of its items is on -- the internal
  // one first (support's) -- and what Valtz keeps there; a network share
  // left out (its capacity is the server's, and it is no disk of this
  // Mac's). Told apart by device; a folder not there yet by the nearest
  // folder above it that is.
  struct Drive {
    fs::path      path;
    std::uint64_t models = 0, projects = 0, cache = 0;
    bool          network = false;
  };
  std::vector<std::pair<dev_t, Drive>> drives;
  auto drive_of = [&](const fs::path& at) -> Drive* {
    fs::path q = at;
    struct stat st{};
    while (::stat(q.c_str(), &st) != 0) {
      if (!q.has_parent_path() || q.parent_path() == q) {
        return nullptr;
      }
      q = q.parent_path();
    }
    for (auto& [d, v] : drives) {
      if (d == st.st_dev) {
        return v.network ? nullptr : &v;
      }
    }
    Drive v;
    v.path = q;
    v.network = volume_info(q).network;
    drives.emplace_back(st.st_dev, std::move(v));
    return drives.back().second.network ? nullptr : &drives.back().second;
  };
  drive_of(_paths.support);

  // Models: each repo folder in the managed roots -- the models folder,
  // those kept after it moved -- named by the catalog entries it holds.
  const fs::path mroot = _store->download_root();
  Json models = Json::array();
  std::uint64_t mtotal = 0;
  std::vector<fs::directory_entry> orgs;
  for (const auto& root : _store->owned_roots()) {
    for (const auto& org : fs::directory_iterator(root, ec)) {
      orgs.push_back(org);
    }
  }
  for (const auto& org : orgs) {
    if (!org.is_directory(ec)) {
      continue;
    }
    for (const auto& repo : fs::directory_iterator(org.path(), ec)) {
      if (!repo.is_directory(ec)) {
        continue;
      }
      const std::string hf = org.path().filename().string() + "/" +
                             repo.path().filename().string();
      Json names = Json::array();
      // A compressed copy's folder (compressed/<id>-<bits>bit) is named
      // by where its model is, not by its repo.
      // The original kept beside one too, in use or not.
      for (const auto& e : _catalog.models()) {
        const auto info = _store->info(e);
        const auto in = [&](const fs::path& d) {
          return !d.empty() &&
                 d.string().starts_with(repo.path().string());
        };
        if ((e.hf_path == hf || info.compressed_bits > 0 ||
             info.other_bits > 0) &&
            (in(info.dir) || in(info.other_dir))) {
          names.push_back(e.name);
        }
      }
      const std::uint64_t n = folder_bytes(repo.path());
      mtotal += n;
      if (Drive* d = drive_of(repo.path())) { d->models += n; }
      models.push_back({{"repo", hf}, {"names", std::move(names)},
                        {"bytes", n}, {"created", created_ms(repo.path())}});
    }
  }
  out["models"] = {{"root", mroot.string()}, {"bytes", mtotal},
                   {"items", std::move(models)}};

  // Projects: the packages in the projects folder, and the open ones
  // wherever they are -- an open one with its assets, each.
  std::vector<std::pair<fs::path, const OpenProject*>> pkgs;
  {
    std::lock_guard lk(_projects_mu);
    for (const auto& [id, op] : _projects) {
      // Its package -- an untitled one's working copy.
      pkgs.push_back({op.ws->package() ? *op.ws->package() : op.ws->dir(),
                      &op});
    }
  }
  const fs::path proot = paths().projects;
  for (const auto& e : fs::directory_iterator(proot, ec)) {
    if (e.path().extension() == ".valtz" &&
        std::none_of(pkgs.begin(), pkgs.end(), [&](const auto& p) {
          return fs::equivalent(p.first, e.path(), ec);
        })) {
      pkgs.push_back({e.path(), nullptr});
    }
  }
  Json projects = Json::array();
  std::uint64_t ptotal = 0;
  for (const auto& [pkg, op] : pkgs) {
    const std::uint64_t n = folder_bytes(pkg);
    ptotal += n;
    if (Drive* d = drive_of(pkg)) { d->projects += n; }
    Json item = {{"name", op ? op->ws->project().name()
                             : pkg.stem().string()},
                 {"path", pkg.string()}, {"bytes", n},
                 {"created", created_ms(pkg)},
                 {"open", op != nullptr},
                 {"ephemeral", op && op->ephemeral}};
    if (op) {
      project::Project& p = op->ws->project();
      Json assets = Json::array();
      std::uint64_t held = 0;
      if (auto list = p.assets(); list.ok()) {
        for (const auto& a : *list) {
          std::uint64_t b = 0;
          if (auto vs = p.versions(a.id); vs.ok()) {
            for (const auto& v : *vs) {
              b += v.blob.size;
            }
          }
          for (const auto& l : a.layers) {
            if (l.markup && !l.markup->raster.empty()) {
              b += l.markup->raster.size;
            }
          }
          held += b;
          assets.push_back({{"id", a.id}, {"name", a.name},
                            {"kind", project::to_str(a.kind)},
                            {"bytes", b}, {"linked", a.linked},
                            {"created", a.created_ms}});
        }
      }
      item["assets"] = std::move(assets);
      // The records, superseded markup, temporary files.
      item["other"] = n > held ? n - held : 0;
    }
    projects.push_back(std::move(item));
  }
  out["projects"] = {{"root", proot.string()}, {"bytes", ptotal},
                     {"items", std::move(projects)}};

  out["cache"] = {{"root", _cache->root().string()},
                  {"bytes", _cache->size_bytes()},
                  {"budget", _cache->budget_bytes()}};
  if (Drive* d = drive_of(_cache->root())) {
    d->cache += _cache->size_bytes();
  }

  // The folders themselves, empty or not (a slow models folder on an
  // external SSD holding nothing yet has its drive shown too).
  for (const auto& r : _store->owned_roots()) { drive_of(r); }
  drive_of(proot);
  Json vols = Json::array();
  for (const auto& [dev, d] : drives) {
    if (d.network) {
      continue;
    }
    const auto sp = fs::space(d.path, ec);
    const VolumeInfo vi = volume_info(d.path);
    vols.push_back({{"path", d.path.string()}, {"name", vi.name},
                    {"internal", vi.internal}, {"protocol", vi.protocol},
                    {"device", vi.device},
                    {"capacity", ec ? 0 : sp.capacity},
                    {"free", ec ? 0 : sp.available}, {"models", d.models},
                    {"projects", d.projects}, {"cache", d.cache}});
  }
  out["volumes"] = std::move(vols);
  return out;
}

Result<Json>
Controller::link_model(const std::string& id, const fs::path& target)
{
  const models::ModelEntry* e = _catalog.find(id);
  if (!e) {
    return make_error(Code::NotFound, msg::kUnknownModel, {{"model", id}});
  }
  std::error_code ec;
  if (!fs::exists(target, ec)) {
    return make_error(Code::NotFound,
                      std::format("{} is not there", target.string()));
  }
  // Checked before it is linked: a wrong folder is said now, not at the
  // first generation.
  const models::ModelCheck check = models::check_model(
      *e, target, &_catalog,
      [this, e](const models::ModelEntry::Share& sh, const fs::path& dir) {
        return find_part_(*e, dir, nullptr, sh);
      });
  Json out = check.to_json();
  out["linked"] = false;
  if (!check.usable) {
    VALTZ_LOG_INFO("models", "{} not linked to {}: {}", id,
                   target.string(),
                   jget<std::string>(check.error(), "message", ""));
    return out;
  }
  // Its parts (Draw Things checkpoints, ComfyUI files): the model
  // brings the rest -- a ComfyUI layout's, its frame, laid now (its
  // configs, the tokenizer) -- and says so while it is not here.
  if (!check.parts.empty()) {
    for (const auto& [part, file] : check.parts) {
      VALTZ_TRY(_store->link_part(*e, part, file));
    }
    out["linked"] = true;
    fit_frame_(*e);
    fit_parts_(*e);
    _store->rescan();
    if (_store->info(*e).state != models::InstallState::Installed) {
      const models::ModelEntry* tok = nullptr;
      for (const auto& id :
           jget(e->frame, "or_from", std::vector<std::string>{})) {
        tok = tok ? tok : _catalog.find(id);
      }
      Json n = check.parts_from == "comfyui"
          ? message_fields(msg::kModelNeedsTokenizer,
                           {{"model", e->name},
                            {"tokenizer", tok ? tok->name : "tokenizer"}})
          : message_fields(msg::kCheckDrawThingsNeedsModel,
                           {{"model", e->name}});
      n["level"] = "warning";
      out["notes"].insert(out["notes"].begin(), std::move(n));
    }
    for (const auto& [part, file] : check.parts) {
      VALTZ_LOG_INFO("models", "{}'s {} linked to {}", id, part,
                     file.string());
    }
    post_("models.changed", JobId{},
          {{"model", id}, {"reason", "linked"}});
    return out;
  }
  VALTZ_TRY(_store->link(*e, check.path));
  out["linked"] = true;
  VALTZ_LOG_INFO("models", "{} linked to {} ({}{})", id,
                 check.path.string(),
                 check.confirmed ? "confirmed" : "unconfirmed",
                 check.moved.empty() ? "" : ", moved " + check.moved);
  post_("models.changed", JobId{}, {{"model", id}, {"reason", "linked"}});
  return out;
}

Result<Json>
Controller::check_model(const std::string& id, const fs::path& target) const
{
  const models::ModelEntry* e = _catalog.find(id);
  if (!e) {
    return make_error(Code::NotFound, msg::kUnknownModel, {{"model", id}});
  }
  fs::path at = target;
  if (at.empty()) {
    const auto info = _store->info(*e);
    if (info.state != models::InstallState::Installed) {
      return make_error(Code::NotFound, msg::kModelNotInstalled,
                        {{"model", e->name}});
    }
    at = info.path();
  }
  std::error_code ec;
  if (!fs::exists(at, ec)) {
    return make_error(Code::NotFound,
                      std::format("{} is not there", at.string()));
  }
  const auto info = _store->info(*e);
  Json out = models::check_model(
      *e, at, &_catalog,
      [&](const models::ModelEntry::Share& sh, const fs::path& dir) {
        return find_part_(*e, dir, target.empty() ? &info : nullptr, sh);
      }).to_json();
  out["installed"] = target.empty();
  return out;
}

Result<Json>
Controller::tp_bench(const Json& tp, const std::vector<std::size_t>& sizes,
                     int rounds) const
{
  if (!_engine || !_engine->available()) {
    return make_error(Code::Unsupported, "no engine");
  }
  return _engine->tp_bench(tp, sizes, rounds);
}

Result<Json>
Controller::far_bench(const Json& params,
                      const std::vector<std::size_t>& sizes, int rounds,
                      int parallel) const
{
  if (!_engine || !_engine->available()) {
    return make_error(Code::Unsupported, "no engine");
  }
  return _engine->far_bench(params, sizes, rounds, parallel);
}

Result<Json>
Controller::measure_read_speed(const std::string& id, double seconds) const
{
  const models::ModelEntry* e = _catalog.find(id);
  if (!e) {
    return make_error(Code::NotFound, msg::kUnknownModel, {{"model", id}});
  }
  const auto info = _store->info(*e);
  if (info.state != models::InstallState::Installed) {
    return make_error(Code::NotFound, msg::kModelNotInstalled,
                      {{"model", e->name}});
  }
  // Work beside it shares the drive (a generation reading its weights, a
  // download writing): said, so a low figure is read as such.
  auto busy = [this] {
    return std::ranges::any_of(_jobs.list(), [](const JobRecord& j) {
      return j.state == JobState::Running;
    });
  };
  const bool busy_before = busy();
  models::ReadSpeedOptions opt;
  opt.max_seconds = std::clamp(seconds, 1.0, 120.0);
  // Read as the engine reads it as it loads the model.
  if (_engine) {
    opt.reader = [engine = _engine.get()](const std::filesystem::path& f) {
      return engine->checkpoint_reader(f);
    };
  }
  const models::ReadSpeed r =
      models::measure_read_speed(models::files_to_load(info), opt);
  Json out = r.to_json();
  out["model"] = e->id;
  out["path"] = info.path().string();
  out["at"] = static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::system_clock::now().time_since_epoch()).count());
  out["busy"] = busy_before || busy();
  {
    std::lock_guard lk(_read_speed_mu);
    _read_speeds[e->id] = out;
  }
  return out;
}

Status
Controller::unlink_model(const std::string& id, bool parts)
{
  if (!_catalog.find(id)) {
    return make_error(Code::NotFound, msg::kUnknownModel, {{"model", id}});
  }
  if (parts) {
    _store->unlink_parts(id);
  } else {
    _store->unlink(id);
  }
  post_("models.changed", JobId{}, {{"model", id}, {"reason", "unlinked"}});
  return ok_status();
}

// ---- the asset list ---------------------------------------------------

Result<Json>
Controller::folders(ProjectId pid)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  return p->folders();
}

Result<Json>
Controller::view_state(ProjectId pid)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  return p->view_state();
}

Status
Controller::set_view_state(ProjectId pid, const Json& view)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(Json was, p->view_state());
  if (was == view) {
    return ok_status();
  }
  VALTZ_TRY(p->set_view_state(view));
  post_state_(pid);
  return ok_status();
}

Result<std::string>
Controller::create_folder(ProjectId pid, std::string name)
{
  auto undo = command_(pid, "folder.add", {}, "", {{"name", name}});
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(Json fs, p->folders());
  const std::string id = AssetId::make().str();
  fs.push_back({{"id", id},
                {"name", std::string(utf8_prefix(one_line(name), 64))}});
  VALTZ_TRY(p->set_folders(fs));
  post_("assets.changed", JobId{}, {{"project", pid}, {"reason", "folders"}});
  return id;
}

Status
Controller::rename_folder(ProjectId pid, const std::string& folder,
                          std::string name)
{
  auto undo = command_(pid, "folder.rename", {}, "", {{"name", name}});
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(Json fs, p->folders());
  for (auto& f : fs) {
    if (jget<std::string>(f, "id", "") == folder) {
      f["name"] = std::string(utf8_prefix(one_line(name), 64));
      VALTZ_TRY(p->set_folders(fs));
      post_("assets.changed", JobId{},
            {{"project", pid}, {"reason", "folders"}});
      return ok_status();
    }
  }
  return make_error(Code::NotFound, msg::kFolderUnknown);
}

Status
Controller::delete_folder(ProjectId pid, const std::string& folder)
{
  auto undo = command_(pid, "folder.remove");
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(Json fs, p->folders());
  Json kept = Json::array();
  for (const auto& f : fs) {
    if (jget<std::string>(f, "id", "") != folder) {
      kept.push_back(f);
    }
  }
  if (kept.size() == fs.size()) {
    return make_error(Code::NotFound, msg::kFolderUnknown);
  }
  // Its assets, to the top of the list.
  VALTZ_ASSIGN(auto all, p->assets());
  for (const auto& a : all) {
    if (a.folder == folder) {
      VALTZ_TRY(p->set_asset_folder(a.id, ""));
    }
  }
  VALTZ_TRY(p->set_folders(kept));
  post_("assets.changed", JobId{}, {{"project", pid}, {"reason", "folders"}});
  return ok_status();
}

Status
Controller::move_asset(ProjectId pid, AssetId aid, const std::string& folder)
{
  auto undo = command_(pid, "asset.move", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (!folder.empty()) {
    VALTZ_ASSIGN(Json fs, p->folders());
    if (!std::ranges::any_of(fs, [&](const Json& f) {
          return jget<std::string>(f, "id", "") == folder;
        })) {
      return make_error(Code::NotFound, msg::kFolderUnknown);
    }
  }
  VALTZ_TRY(p->set_asset_folder(aid, folder));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "folder"}});
  return ok_status();
}

Status
Controller::rename_asset(ProjectId pid, AssetId aid, std::string name)
{
  auto undo = command_(pid, "asset.rename", aid, "", {{"name", name}});
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  name = one_line(name);
  if (is_prompt(a)) {
    // Named by the person; "" -- by its words again.
    const bool given = !name.empty();
    if (!given) {
      VALTZ_ASSIGN(std::string text, p->read_text(aid));
      name = words_name(text);
    }
    name = std::string(utf8_prefix(name, 200));
    if (name == a.name && is_named(a) == given) {
      return ok_status();
    }
    VALTZ_TRY(p->update_asset(aid, [&](project::Asset& r) {
      r.name = name;
      set_named(r, given);
      set_short_named(r, false);
      return ok_status();
    }));
    post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                      {"reason", "renamed"}});
    return ok_status();
  }
  if (name.empty()) {
    return make_error(Code::InvalidArgument, msg::kAssetNameEmpty);
  }
  name = std::string(utf8_prefix(name, 200));
  if (name == a.name) {
    return ok_status();
  }
  VALTZ_TRY(p->rename_asset(aid, std::move(name)));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "renamed"}});
  return ok_status();
}

Status
Controller::remove_asset(ProjectId pid, AssetId aid)
{
  auto undo = command_(pid, "asset.remove", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (project_composition(pid) == aid) {
    return make_error(Code::Busy, msg::kProjectCompositionStays);
  }
  VALTZ_ASSIGN(auto all, p->assets());
  for (const auto& o : all) {
    if (o.id == aid) {
      continue;
    }
    for (const auto& l : o.layers) {
      if (l.source == aid) {
        return make_error(Code::Busy, msg::kAssetInUse, {{"name", a.name}});
      }
    }
  }
  if (auto st = p->remove_asset(aid); !st.ok()) {
    return st.error().code == Code::Busy
               ? make_error(Code::Busy, msg::kAssetInUse, {{"name", a.name}})
               : st;
  }
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", aid},
                                    {"reason", "removed"}});
  return ok_status();
}

namespace {

// The TASKS of a fleet (DESIGN §11): the engine ops a member runs for
// another -- what this Mac offers, what its offload policies are set for.
constexpr std::string_view kFleetTasks[] = {
    engine::kOpGenerateImage,   engine::kOpEditImage,
    engine::kOpGenerateVideo,   engine::kOpGenerateAudio,
    engine::kOpGenerateSpeech,  engine::kOpTranscribeAudio,
    engine::kOpSummarizeVideo,  engine::kOpUpscaleVideo,
    engine::kOpUpscaleImage,    engine::kOpChat,
    engine::kOpAgentTurn};

// A job of `op` can name `m` as its model. (A chat names none: a member
// writes with its own helper.)
bool
does_task(const models::ModelEntry& m, std::string_view op)
{
  using models::Capability;
  if (op == engine::kOpGenerateImage) return m.has(Capability::TextToImage);
  if (op == engine::kOpEditImage) return m.has(Capability::ImageEdit);
  if (op == engine::kOpGenerateVideo) {
    return m.has(Capability::TextToVideo) ||
           m.has(Capability::ImageToVideo) ||
           m.has(Capability::ReferenceToVideo);
  }
  if (op == engine::kOpGenerateAudio) return m.has(Capability::TextToAudio);
  if (op == engine::kOpGenerateSpeech) {
    return m.has(Capability::TextToSpeech);
  }
  if (op == engine::kOpTranscribeAudio) return m.has(Capability::Transcribe);
  if (op == engine::kOpSummarizeVideo) {
    return m.has(Capability::VideoSummary);
  }
  if (op == engine::kOpUpscaleVideo) return m.has(Capability::UpscaleVideo);
  if (op == engine::kOpUpscaleImage) return m.has(Capability::UpscaleImage);
  if (op == engine::kOpInterpolateVideo) {
    return m.has(Capability::InterpolateVideo);
  }
  if (op == engine::kOpEstimateDepth) {
    return m.has(Capability::EstimateDepth);
  }
  if (op == engine::kOpEstimatePose) {
    return m.has(Capability::EstimatePose);
  }
  // The clay: its people's normals, or its depth (the scene alone).
  if (op == engine::kOpExtractClay) {
    return m.has(Capability::EstimateNormals) ||
           m.has(Capability::EstimateDepth);
  }
  if (op == engine::kOpMakeMesh) return m.has(Capability::MakeMesh);
  if (op == engine::kOpMakeGaussians) {
    return m.has(Capability::MakeGaussians);
  }
  return false;
}

// The engine op that runs `m` for "<modality>/<op>" (runs()' words).
std::string_view
task_of(const models::ModelEntry& m, std::string_view modality,
        std::string_view op)
{
  if (modality == "image") {
    return op == "edit" ? engine::kOpEditImage : engine::kOpGenerateImage;
  }
  if (modality == "video") {
    return engine::kOpGenerateVideo;
  }
  return m.has(models::Capability::TextToSpeech) ? engine::kOpGenerateSpeech
                                                 : engine::kOpGenerateAudio;
}

// A model of clips from references that also makes one from the prompt
// alone, given an empty reference list (catalog `references.prompt_only`:
// MiniMax H3 Ref2VA, vpipe's prompt-only request). It cannot open on a
// picture: that sequence has no keyframe.
bool
prompt_only_references(const models::ModelEntry& m)
{
  const Json rv = jget(jget(m.engine, "vpipe", Json::object()), "references",
                       Json());
  return m.has(models::Capability::ReferenceToVideo) && rv.is_object() &&
         jget(rv, "prompt_only", false);
}

}  // namespace

bool
Controller::runs(const models::ModelEntry& m, std::string_view modality,
                 std::string_view op) const
{
  const std::string key = std::format("{}/{}/{}", modality, op, m.id);
  // Set to run on the fleet only: where a member runs it.
  if (offload_policy_(task_of(m, modality, op), m.id) ==
      fleet::kOffloadAlways) {
    return fleet_runs_(key);
  }
  if (runs_here(m, modality, op)) {
    return true;
  }
  // A member taking jobs runs it (what it says it runs).
  return fleet_runs_(key);
}

bool
Controller::runs_here(const models::ModelEntry& m, std::string_view modality,
                      std::string_view op) const
{
  return runs_here_(m, modality, op, false);
}

bool
Controller::runs_soon(const models::ModelEntry& m, std::string_view modality,
                      std::string_view op) const
{
  if (runs(m, modality, op)) {
    return true;
  }
  return offload_policy_(task_of(m, modality, op), m.id) !=
             fleet::kOffloadAlways &&
         runs_here_(m, modality, op, true);
}

bool
Controller::runs_here_(const models::ModelEntry& m, std::string_view modality,
                       std::string_view op, bool soon) const
{
  // Installed -- or, `soon`, on its way.
  const auto here = [&](const models::ModelEntry& e) {
    return soon ? coming_(e)
                : _store->info(e).state == models::InstallState::Installed;
  };
  if (!_engine || !_engine->available() || !here(m) ||
      _hw.ram_gb() < m.min_ram_gb) {
    return false;
  }
  // Vidu S3 (DESIGN §4y): on a vpipe with its stage, never Auto's clip
  // from words or references (its row is read as its own).
  if (jget<std::string>(jget(m.engine, "vpipe", Json::object()), "shape",
                        "") == "vidu-s3") {
    return false;
  }
  if (modality == "image" && op == "generate") {
    return m.has(models::Capability::TextToImage) &&
           _engine->supports(engine::kOpGenerateImage);
  }
  if (modality == "image" && op == "edit") {
    return can_edit_(m, false);
  }
  // A clip from words: a text-to-video model's, or a reference model
  // that takes an empty reference list (catalog `references.prompt_only`:
  // vpipe runs Ref2VA's weights from the prompt alone) -- Auto's last
  // resort, where FL2VA is not here.
  if (modality == "video" && op == "generate") {
    return (m.has(models::Capability::TextToVideo) ||
            prompt_only_references(m)) &&
           _engine->supports(engine::kOpGenerateVideo);
  }
  if (modality == "audio" && (op == "generate" || op == "edit")) {
    // Its latents (or codes) are another checkpoint's to decode: YuE2's
    // VAE, MOSS-TTS's audio tokenizer.
    const auto* d = _catalog.find(jget<std::string>(
        jget(m.engine, "vpipe", Json::object()), "decoder", ""));
    const bool decodes = !d || here(*d);
    // A song from words; speech from words -- or, with a voice to clone
    // (`edit`), speech alone.
    const bool song = op == "generate" &&
                      m.has(models::Capability::TextToAudio) &&
                      _engine->supports(engine::kOpGenerateAudio);
    const bool speech = m.has(models::Capability::TextToSpeech) &&
                        _engine->supports(engine::kOpGenerateSpeech);
    return (song || speech) && decodes;
  }
  // A clip from references (MiniMax H3 Ref2VA): the catalog says how
  // its graph reads them.
  if (modality == "video" && op == "edit") {
    return m.has(models::Capability::ReferenceToVideo) &&
           jget(jget(m.engine, "vpipe", Json::object()), "references",
                Json()).is_object() &&
           _engine->supports(engine::kOpGenerateVideo);
  }
  // A RefMod made of the row (DESIGN §4s): H3's VAEs, its folder's.
  if (modality == "video" && op == "refmod") {
    return m.has(models::Capability::MakeRefMod) &&
           _engine->supports(engine::kOpMakeRefMod);
  }
  return false;
}

const models::ModelEntry*
Controller::turbo_adapter(const models::ModelEntry& m) const
{
  const Json turbo = jget(jget(m.engine, "vpipe", Json::object()), "turbo",
                          Json::object());
  const auto* a = _catalog.find(jget<std::string>(turbo, "lora", ""));
  a = a ? version_in_use(*a) : nullptr;
  return a && _store->info(*a).state == models::InstallState::Installed
             ? a
             : nullptr;
}

int
Controller::steps_for(const models::ModelEntry& m,
                      std::string_view preference, bool edit,
                      bool turbo) const
{
  return models::preset_steps(m, preference, edit,
                              turbo && turbo_adapter(m) != nullptr);
}

models::TuningContext
Controller::tuning_context(const models::ModelEntry& m) const
{
  const Json vp = jget(m.engine, "vpipe", Json::object());
  // Installed -- or downloading: a job asked now waits for it (DESIGN
  // §3a), so a preset is settled as it will run.
  auto adapter = [&](const char* block, const char* key)
      -> const models::ModelEntry* {
    const auto* e = _catalog.find(jget<std::string>(
        jget(vp, block, Json::object()), key, ""));
    return e ? version_in_use(*e) : nullptr;
  };
  auto installed = [&](const char* block, const char* key) {
    const auto* e = adapter(block, key);
    return e && coming_(*e);
  };
  models::TuningContext c;
  c.turbo_installed = installed("turbo", "lora");
  if (const auto* t = adapter("turbo", "lora"); t && coming_(*t)) {
    c.turbo_name = t->name;
    c.turbo_path = model_path_(*t).string();
    c.turbo_config = jget(jget(t->engine, "vpipe", Json::object()),
                          "config", Json::object());
  }
  c.hyperflow_installed = installed("hyperflow", "lora");
  c.pika_installed = installed("pika_flex", "lora");
  c.anyflow2_installed = installed("anyflow2", "lora");
  // pi-H3: a pruned DiT here (the first of `dits`), and which adapters.
  if (const Json pi = jget(vp, "pi_h3", Json()); pi.is_object()) {
    for (const auto& d : jget(pi, "dits", std::vector<std::string>{})) {
      const auto* e = _catalog.find(d);
      c.pi_dit_installed = c.pi_dit_installed || (e && coming_(*e));
    }
    // A local: items() of jget's temporary dangles.
    const Json adapters = jget(pi, "adapters", Json::object());
    for (const auto& [k, id] : adapters.items()) {
      const auto* e = id.is_string() ? _catalog.find(id.get<std::string>())
                                     : nullptr;
      e = e ? version_in_use(*e) : nullptr;
      if (e) {
        c.pi_adapter_ids[k] = e->id;
      }
      if (e && coming_(*e)) {
        c.pi_adapters.insert(k);
      }
    }
  }
  // Spark-Attn, where the engine runs it (Sol's alternative, H3's).
  c.spark = _engine && _engine->spark_attention();
  // Two passes: what can enlarge the draft here.
  if (const Json tp = jget(vp, "two_pass", Json()); tp.is_object()) {
    c.two_pass = _engine && _engine->second_passes();
    c.two_pass_grids = _engine && _engine->second_pass_grids();
    for (const auto& id : jget(tp, "latent", std::vector<std::string>{})) {
      if (const auto* e = _catalog.find(id); e && coming_(*e)) {
        c.two_pass_upscalers.insert("latent");
      }
    }
    if (_engine && _engine->pixel_upscaled_drafts()) {
      const Json ups = jget(tp, "upscalers", Json::object());
      for (const auto& [k, id] : ups.items()) {
        const auto* e = id.is_string()
                            ? _catalog.find(id.get<std::string>())
                            : nullptr;
        if (e && coming_(*e) && upscaler_runs_(*e)) {
          c.two_pass_upscalers.insert(k);
        }
      }
    }
  }
  // DWD UltraFrame: its adapter, a pruned Ref2VA DiT and its upscaler.
  if (const Json uf = jget(vp, "ultraframe", Json()); uf.is_object()) {
    const auto here = [&](const std::string& id) {
      const auto* e = _catalog.find(id);
      return e != nullptr && coming_(*e);
    };
    bool dit = false;
    for (const auto& d : jget(uf, "dits", std::vector<std::string>{})) {
      dit = dit || here(d);
    }
    c.ultraframe_installed =
        dit && here(jget<std::string>(uf, "adapter", "")) &&
        here(jget<std::string>(uf, "upscaler", ""));
    if (_engine && _engine->pixel_upscaled_drafts()) {
      const Json ups = jget(uf, "upscalers", Json::object());
      for (const auto& [k, id] : ups.items()) {
        const auto* e = id.is_string()
                            ? _catalog.find(id.get<std::string>())
                            : nullptr;
        if (e && coming_(*e) && upscaler_runs_(*e)) {
          c.ultraframe_upscalers.insert(k);
        }
      }
    }
  }
  c.taomate_installed = installed("taomate", "lora");
  c.flash_installed = installed("hyperflow_flash", "dit");
  c.vdn_installed = installed("vdn", "branch");
  // the models a declared option may name (`requires_model`)
  for (const auto& d : jget(vp, "options", Json::array())) {
    const auto rm = jget<std::string>(d, "requires_model", "");
    if (const auto* e = rm.empty() ? nullptr : _catalog.find(rm);
        e && coming_(*e)) {
      c.models_here.insert(rm);
    }
  }
  c.matrix_cores = _hw.gpu_matrix_cores;
  c.gpu_cores = _hw.gpu_cores;
  c.ane_cores = _hw.ane_cores;
  c.ram_gb = _hw.ram_gb();
  // The family's LoRAs: what a preset's table picks its adapter from --
  // each labelled as Settings > Capabilities lists it.
  // A line of VERSIONS (lightx2v's Turbo LoRAs) is the version that
  // runs, under the line's id, which the presets name; the other
  // versions are not listed.
  for (const auto& line : _catalog.models()) {
    if (line.role != "lora" || line.family != m.family ||
        !line.version_of.empty()) {
      continue;
    }
    const models::ModelEntry& e = *version_in_use(line);
    std::string label;
    for (const auto& f : _catalog.families()) {
      for (const auto& mem : f.members) {
        if (mem.model == line.id) {
          label = mem.label;
        }
      }
    }
    if (!label.empty() && !e.version.empty()) {
      label += " " + e.version;
    }
    c.loras[line.id] = {e.name,
                        coming_(e) ? model_path_(e).string() : std::string(),
                        label,
                        jget(jget(e.engine, "vpipe", Json::object()),
                             "config", Json::object())};
  }
  // Its REFINER past its trained size, where it runs here (DESIGN §4q):
  // the refine's options in its Custom, preset at the refiner's own
  // values (Settings › Upscaling's). And a refiner's -- or a model's
  // refiner's -- fast decoder, its Fast Decoder offered once it is here.
  if (const auto* re = refiner_of_(m)) {
    c.refiner = re;
    c.refiner_values = upscale_tuning(*re);
    c.refiner_by = refiner_by_(*re);
    for (const auto* r : refiners_of_(m)) {
      if (refiner_runs_(*r)) {
        c.two_pass_refiners.insert(refiner_by_(*r));
      }
    }
  }
  if (const Json rg = jget(vp, "regenerate", Json()); rg.is_object()) {
    const models::ModelEntry* re = &m;
    if (rg.contains("with")) {
      const auto all = refiners_of_(m);
      re = c.refiner ? c.refiner : all.empty() ? nullptr : all.front();
    }
    const Json own = re ? jget(jget(re->engine, "vpipe", Json::object()),
                               "regenerate", Json::object())
                        : Json::object();
    if (const auto* fd = _catalog.find(
            jget<std::string>(own, "fast_decoder", ""))) {
      c.fast_decoder_installed = coming_(*fd);
    }
  }
  return c;
}

Status
Controller::check_preset_loras_(const models::ModelEntry& m,
                                std::string_view preference,
                                const Json& overrides,
                                bool continuation) const
{
  // Not on this Mac, nor on its way: a fleet member runs it, with its
  // own (DESIGN §11).
  if (!coming_(m)) {
    return ok_status();
  }
  // Custom's own LoRAs, or the adapter turned off, say otherwise.
  if (overrides.is_object() &&
      (overrides.contains("loras") || overrides.contains("turbo"))) {
    return ok_status();
  }
  auto ctx = tuning_context(m);
  ctx.continuation = continuation;
  const Json miss = models::missing_loras(m, ctx, preference, overrides);
  if (miss.empty()) {
    return ok_status();
  }
  std::string names;
  for (const auto& l : miss) {
    if (!names.empty()) {
      names += " / ";
    }
    names += jget<std::string>(l, "name", "");
  }
  return make_error(Code::NotFound, msg::kPresetLoraMissing,
                    {{"model", m.name}, {"loras", names}});
}

void
Controller::apply_tuning_(project::Recipe& r, const models::ModelEntry& m,
                          const Json& t, int steps) const
{
  const Json vp = jget(m.engine, "vpipe", Json::object());
  r.params["steps"] = steps > 0 ? steps : jget(t, "steps", 8);
  // A checkpoint with a schedule of its own runs its own count: that is
  // what is recorded, whatever was asked.
  if (jget(vp, "steps_fixed", false)) {
    r.params["steps"] = jget(jget(vp, "defaults", Json::object()), "steps",
                             8);
  }
  // The LoRA slots (vpipe's eight): HyperFlow's adapter first when it is
  // on (Pika H3 Flex's, AnyFlow 2.0's, TaoMate's), then the LoRAs on, in list order. The catalog's Turbo LoRA in the
  // first is recorded by its id; anything else by its file. The job is
  // given the files.
  struct Slot {
    std::string id, file;
    double      scale = 1.0;
    int         pass = 0;  // of two, the one it runs in (0: both)
    double      second = 0.0;  // both: its strength in the second, unlike
  };
  std::vector<Slot> slots;
  if (jget(t, "hyperflow", false)) {
    slots.push_back({jget<std::string>(jget(vp, "hyperflow", Json::object()),
                                       "lora", ""), "", 1.0});
  } else if (jget(t, "pika_flex", false)) {
    // Pika H3 Flex's adapter, at 1.0: its manifest's sampling runs only
    // while it is live (vpipe reads it beside the file).
    slots.push_back({jget<std::string>(jget(vp, "pika_flex", Json::object()),
                                       "lora", ""), "", 1.0});
  } else if (jget(t, "anyflow2", false)) {
    // AnyFlow 2.0's adapter, at 1.0: its grid (inference.yml) runs only
    // while it is live, and its curvature heads are distilled at 1 --
    // vpipe reads both beside the file.
    slots.push_back({jget<std::string>(jget(vp, "anyflow2", Json::object()),
                                       "lora", ""), "", 1.0});
  } else if (jget(t, "pi_h3", false)) {
    // pi-H3's adapter, at 1.0 (its overwrites apply whole while it is
    // live), over the PRUNED DiT it was trained on -- recorded by its id
    // (resolved where the job runs, ModelRef::dit), the first here.
    // The version of its line in use (pi-H3 1.0, 1.5), recorded by
    // its own id: a rebuild makes that file again.
    const Json pi = jget(vp, "pi_h3", Json::object());
    const std::string key = models::pi_h3_key(t);
    std::string pid = jget<std::string>(jget(pi, "adapters", Json::object()),
                                        key.c_str(), "");
    if (const auto* pe = _catalog.find(pid)) {
      pid = version_in_use(*pe)->id;
    }
    slots.push_back({pid, "", 1.0});
    // With HyperFlow H3 Flash too (BennyDaBall930's pi-H3 Adapter for
    // HyperFlow, its pi-H3 time path): Flash's blocks are the DiT, the
    // pruned DiT their time curve and AdaLN (`curve_model`).
    const auto flash_dit = jget(t, "hyperflow_flash", false)
        ? jget<std::string>(jget(vp, "hyperflow_flash", Json::object()),
                            "dit", "")
        : std::string();
    const auto* fe = flash_dit.empty() ? nullptr : _catalog.find(flash_dit);
    if (!r.params.contains("dit_file")) {
      for (const auto& d : jget(pi, "dits", std::vector<std::string>{})) {
        if (const auto* e = _catalog.find(d); e && coming_(*e)) {
          if (fe != nullptr && coming_(*fe)) {
            r.params["dit_model"] = flash_dit;
            r.params["curve_model"] = d;
          } else {
            r.params["dit_model"] = d;
          }
          break;
        }
      }
    }
  } else if (jget(t, "ultraframe", false)) {
    // DWD UltraFrame's adapter, at 1.0 (its overwrites apply whole while
    // it is live), over the PRUNED Ref2VA DiT it was trained on -- the
    // first here, recorded by its id -- and its LMS latent upscaler,
    // which the graph builder lays between the draft and the refine.
    const Json uf = jget(vp, "ultraframe", Json::object());
    slots.push_back({jget<std::string>(uf, "adapter", ""), "", 1.0});
    if (!r.params.contains("dit_file")) {
      for (const auto& d : jget(uf, "dits", std::vector<std::string>{})) {
        if (const auto* e = _catalog.find(d); e && coming_(*e)) {
          r.params["dit_model"] = d;
          break;
        }
      }
    }
    // ...or the PIXEL upscaler asked for, over the draft's frames, as
    // Settings › Upscaling has it run -- recorded, so a rebuild is alike.
    const auto up = jget<std::string>(t, "ultraframe_upscaler", "latent");
    const auto px = jget<std::string>(
        jget(uf, "upscalers", Json::object()), up.c_str(), "");
    r.params["ultraframe_upscaler"] =
        px.empty() ? jget<std::string>(uf, "upscaler", "") : px;
    if (!px.empty()) {
      // RelayVSR 2x's arithmetic is RelayVSR's: it has no settings apart.
      const auto* e = _catalog.find(px == "relayvsr-x2" ? "relayvsr" : px);
      if (e) {
        r.params["ultraframe_upscale_tuning"] = upscale_tuning(*e);
      }
    }
  } else if (jget(t, "hyperflow_flash", false)) {
    // HyperFlow H3 Flash: no adapter -- a DiT of its own, recorded by its
    // id (resolved where the job runs, ModelRef::dit), its grid chosen by
    // the job's steps.
    if (!r.params.contains("dit_file")) {
      const auto d = jget<std::string>(
          jget(vp, "hyperflow_flash", Json::object()), "dit", "");
      if (const auto* e = _catalog.find(d); e && coming_(*e)) {
        r.params["dit_model"] = d;
      }
    }
  } else if (jget(t, "taomate", false)) {
    // TaoMate's adapter, which vpipe's model-config `taomate` then runs
    // as its streaming method (the graph builder says so).
    slots.push_back({jget<std::string>(jget(vp, "taomate", Json::object()),
                                       "lora", ""), "", 1.0});
  }
  // A model that IS another's DiT under an adapter (catalog `adapter`:
  // P-H3-Image's, on FL2VA): always on, first, whatever Custom says.
  if (const auto a = jget<std::string>(vp, "adapter", ""); !a.empty()) {
    slots.insert(slots.begin(), Slot{a, "", 1.0});
  }
  // A LoRA of the catalog (the family's, installed) is recorded by its
  // id, so a rebuild finds it wherever it is kept.
  // A line of versions by the version it ran: that file, made again.
  std::map<std::string, std::string> catalog_ids;
  for (const auto& [id, l] : tuning_context(m).loras) {
    if (!l.path.empty()) {
      const auto* e = _catalog.find(id);
      catalog_ids[models::lora_file(l.path)] =
          e ? version_in_use(*e)->id : id;
    }
  }
  for (const auto& l : jget(t, "loras", Json::array())) {
    if (slots.size() >= static_cast<std::size_t>(engine::kLoraSlots)) {
      break;
    }
    if (jget(l, "on", false)) {
      const auto path = jget<std::string>(l, "path", "");
      const auto cat = catalog_ids.find(path);
      const bool known = cat != catalog_ids.end();
      slots.push_back({known ? cat->second : "", known ? "" : path,
                       jget(l, "scale", 1.0),
                       models::own_two_pass(t) ? jget(l, "pass", 0) : 0,
                       jget(l, "second_scale", 0.0)});
    }
  }
  if (!slots.empty()) {
    if (!slots[0].id.empty()) {
      r.params["lora"] = slots[0].id;
    } else {
      r.params["lora_file"] = slots[0].file;
    }
    r.params["lora_scale"] = slots[0].scale;
  }
  for (std::size_t i = 0; i < slots.size(); ++i) {
    if (slots[i].pass != 0) {
      r.params[i == 0 ? std::string("lora_pass")
                      : std::format("lora{}_pass", i + 1)] = slots[i].pass;
    }
    if (slots[i].second != 0.0) {
      r.params[i == 0 ? std::string("lora_second_scale")
                      : std::format("lora{}_second_scale", i + 1)] =
          slots[i].second;
    }
  }
  // TWO PASSES: what enlarges the draft, recorded by its id -- a pixel
  // upscaler as Settings › Upscaling has it run.
  if (models::own_two_pass(t)) {
    const Json tp = jget(vp, "two_pass", Json::object());
    const auto way = jget<std::string>(t, "two_pass_upscaler", "latent");
    std::string up = jget<std::string>(
        jget(tp, "upscalers", Json::object()), way.c_str(), "");
    if (!up.empty()) {
      if (const auto* e =
              _catalog.find(up == "relayvsr-x2" ? "relayvsr" : up)) {
        r.params["two_pass_upscale_tuning"] = upscale_tuning(*e);
      }
    } else {
      const auto ids = jget(tp, "latent", std::vector<std::string>{});
      const auto here = std::ranges::find_if(ids, [&](const auto& id) {
        const auto* e = _catalog.find(id);
        return e && coming_(*e);
      });
      up = here != ids.end() ? *here : ids.empty() ? "" : ids.front();
    }
    r.params["two_pass_upscaler"] = up;
  }
  // The slots after it take files (a catalog adapter by its file too):
  // "lora2_file" .. "lora8_file".
  for (std::size_t i = 1; i < slots.size(); ++i) {
    std::string file = slots[i].file;
    if (file.empty()) {
      for (const auto& [f, id] : catalog_ids) {
        if (id == slots[i].id) {
          file = f;
        }
      }
    }
    r.params[std::format("lora{}_file", i + 1)] = file;
    r.params[std::format("lora{}_scale", i + 1)] = slots[i].scale;
  }
  // Community checkpoints in place of the model's DiT and VAE: the one on
  // in each list.
  for (const auto& [list, key] : {std::pair{"dits", "dit_file"},
                                  std::pair{"vaes", "vae_file"}}) {
    for (const auto& c : jget(t, list, Json::array())) {
      if (jget(c, "on", false)) {
        r.params[key] = jget<std::string>(c, "path", "");
        break;
      }
    }
  }
  // A DiT another model's (catalog `dit_from`: P-H3-Image runs FL2VA's),
  // recorded by its id where Custom names none of its own: resolved
  // where the job runs (resolve_build_), its files wherever they are.
  if (const auto d = jget<std::string>(vp, "dit_from", "");
      !d.empty() && !r.params.contains("dit_file")) {
    r.params["dit_model"] = d;
  }
  // A text encoder another model carries (catalog `encoder_from`:
  // MiniMax-H3-Image conditions on MiniMax-H3's, which its repository
  // leaves out): the first of them here with its own encoder files -- not
  // one whose encoder is linked apart, a Draw Things file -- recorded by
  // its id and resolved where the job runs (ModelRef::encoder). None
  // here: the first named, which the job is refused for by its name.
  if (const auto from = jget(vp, "encoder_from", std::vector<std::string>{});
      !from.empty()) {
    std::string pick = from.front();
    for (const auto& id : from) {
      const auto* ee = _catalog.find(id);
      if (ee && ready_(*ee) && _store->info(*ee).part("encoder").empty()) {
        pick = id;
        break;
      }
    }
    r.params["encoder"] = pick;
  }
  // The parts the model is linked to apart (Draw Things checkpoints,
  // Settings > Capabilities), recorded: its DiT and VAE where Custom
  // names none of its own (its VAE is read as a whole model's, by
  // model-select), its text encoder always.
  const auto info = _store->info(m);
  if (const auto d = info.part("dit");
      !d.empty() && !r.params.contains("dit_file")) {
    r.params["dit_file"] = d.string();
  }
  if (const auto v = info.part("vae");
      !v.empty() && !r.params.contains("vae_file")) {
    r.params["vae_weights"] = v.string();
  }
  if (const auto c = info.part("encoder"); !c.empty()) {
    r.params["encoder_weights"] = c.string();
  }
  if (jget(t, "vdn", false)) {
    r.params["branch"] = jget<std::string>(jget(vp, "vdn", Json::object()),
                                           "branch", "");
  }
  // Weights Custom had on whose files are gone: left out (the settled
  // values say so, "wanted"), and said -- the app warns at Start.
  for (const auto& f : models::left_out(t)) {
    VALTZ_LOG_WARN("tuning", "{} not found: {} runs without it", f, m.name);
  }
  // The rest as settled: what the graph builder lays on the stages --
  // and what Settings' Reproducibility asks of them.
  r.params["tuning"] = t;
  stamp_reproducible_(r.params["tuning"]);
  // Made by a compressed copy of the model (DESIGN §8b): its width, for
  // whoever compares it with the original's.
  if (const int bits = _store->info(m).compressed_bits; bits > 0) {
    r.params["weights_bits"] = bits;
  }
}

Json
Controller::preset_summary(const models::ModelEntry& m,
                           std::string_view preference) const
{
  const Json t = models::tuning_options(m, tuning_context(m), preference,
                                        false);
  const Json v = jget(t, "values", Json::object());
  const Json turbo = jget(t, "turbo", Json());
  return {{"steps", jget(v, "steps", 0)},
          {"turbo", turbo.is_object() ? jget<std::string>(turbo, "name", "")
                                      : std::string()},
          {"missing", jget(t, "missing", Json::array())},
          {"sol_attn", jget(v, "sol_attn", false)},
          {"w8", jget(v, "w8_weights", false)},
          {"sage_attn", jget(v, "sage_attn", false)},
          {"i8_gemm", jget(v, "i8_gemm", false)},
          {"ane_ffn", jget(v, "ane_ffn", false)},
          {"ane_qkv", jget(v, "ane_qkv", false)},
          {"motion_cache", jget(v, "motion_cache", false)},
          {"pika_flex", jget(v, "pika_flex", false)},
          {"anyflow2", jget(v, "anyflow2", false)},
          {"taomate", jget(v, "taomate", false)},
          {"taomate_lora", jget(v, "taomate_lora", false)}};
}

Result<Json>
Controller::tuning(const std::string& model_id, std::string_view preference,
                   bool edit, const Json& overrides,
                   bool continuation, bool control, int width, int height,
                   bool regenerate) const
{
  const auto* m = _catalog.find(model_id);
  if (!m) {
    return make_error(Code::NotFound, msg::kUnknownModel,
                      {{"model", model_id}});
  }
  auto ctx = tuning_context(*m);
  ctx.continuation = continuation;
  ctx.control = control;
  refine_with_(*m, ctx, overrides, width, height, regenerate);
  Json r = models::tuning_options(*m, ctx, preference, edit, overrides);
  if (r.contains("options")) {
    tuning_parts_(*m, r["options"]);
  }
  return r;
}

void
Controller::tuning_parts_(const models::ModelEntry& m, Json& options) const
{
  const Json vp = jget(m.engine, "vpipe", Json::object());
  const auto state = [&](const models::ModelEntry& e) -> std::string {
    if (downloading(e.id)) {
      return "downloading";
    }
    const auto info = _store->info(e);
    switch (info.state) {
    case models::InstallState::Installed:
      return info.frame ? "to_download" : "here";
    case models::InstallState::Partial:
      return "partial";
    default:
      return "to_download";
    }
  };
  // A part by its catalog id -- the version of its line in use.
  const auto part = [&](const std::string& id, const char* role,
                        const std::string& mode = {}) -> Json {
    const auto* e = _catalog.find(id);
    e = e ? version_in_use(*e) : nullptr;
    if (e == nullptr) {
      return Json();
    }
    Json j{{"id", e->id},         {"name", e->name},
           {"disk_gb", e->disk_gb}, {"state", state(*e)},
           {"gated", e->gated},   {"role", role}};
    if (!mode.empty()) {
      j["mode"] = mode;
    }
    return j;
  };
  const auto one = [&](const char* block, const char* key) {
    Json a = Json::array();
    if (Json p = part(jget<std::string>(jget(vp, block, Json::object()),
                                        key, ""),
                      "needs");
        !p.is_null()) {
      a.push_back(std::move(p));
    }
    return a;
  };
  const auto list = [&](const Json& ids, const char* role, Json& into) {
    if (!ids.is_array()) {
      return;
    }
    for (const auto& id : ids) {
      if (id.is_string()) {
        if (Json p = part(id.get<std::string>(), role); !p.is_null()) {
          into.push_back(std::move(p));
        }
      }
    }
  };
  for (Json& o : options) {
    const std::string key = jget<std::string>(o, "key", "");
    Json parts = Json::array();
    if (key == "hyperflow" || key == "pika_flex" || key == "anyflow2" ||
        key == "taomate") {
      parts = one(key.c_str(), "lora");
    } else if (key == "vdn") {
      parts = one("vdn", "branch");
    } else if (key == "hyperflow_flash") {
      parts = one("hyperflow_flash", "dit");
    } else if (key == "pi_h3") {
      const Json pi = jget(vp, "pi_h3", Json::object());
      list(jget(pi, "dits", Json::array()), "one_of", parts);
      // A local: items() of jget's temporary dangles.
      const Json adapters = jget(pi, "adapters", Json::object());
      for (const auto& [k, id] : adapters.items()) {
        if (!id.is_string()) {
          continue;
        }
        if (Json p = part(id.get<std::string>(), "mode", k); !p.is_null()) {
          parts.push_back(std::move(p));
        }
      }
    } else if (key == "ultraframe") {
      const Json uf = jget(vp, "ultraframe", Json::object());
      if (Json p = part(jget<std::string>(uf, "adapter", ""), "needs");
          !p.is_null()) {
        parts.push_back(std::move(p));
      }
      list(jget(uf, "dits", Json::array()), "one_of", parts);
      if (Json p = part(jget<std::string>(uf, "upscaler", ""), "needs");
          !p.is_null()) {
        parts.push_back(std::move(p));
      }
    } else if (key == "two_pass" || key == "two_pass_upscaler") {
      // Two passes need one way of enlarging the draft; each its own.
      const Json tp = jget(vp, "two_pass", Json::object());
      const bool ways = key == "two_pass_upscaler";
      // (Its latent way's upscaler: the one here, else the first.)
      const auto ids = jget(tp, "latent", std::vector<std::string>{});
      const auto here = std::ranges::find_if(ids, [&](const auto& id) {
        const auto* e = _catalog.find(id);
        return e && coming_(*e);
      });
      if (Json p = part(here != ids.end() ? *here
                        : ids.empty()     ? std::string()
                                          : ids.front(),
                        ways ? "mode" : "one_of", "latent");
          !p.is_null()) {
        parts.push_back(std::move(p));
      }
      const Json ups = jget(tp, "upscalers", Json::object());
      for (const char* k : {"relayvsr", "relayvsr-x2", "kandinsky",
                            "ultrasharp"}) {
        if (Json p = part(jget<std::string>(ups, k, ""),
                          ways ? "mode" : "one_of", k);
            !p.is_null()) {
          parts.push_back(std::move(p));
        }
      }
    } else if (key == "two_pass_by") {
      // Each refiner, and what it needs beside it and is not here.
      for (const auto* re : refiners_of_(m)) {
        const std::string by = refiner_by_(*re);
        if (Json p = part(re->id, "mode", by); !p.is_null()) {
          parts.push_back(std::move(p));
        }
        for (const auto& id : re->requires_models) {
          const bool listed = std::ranges::any_of(parts, [&](const Json& p) {
            return jget<std::string>(p, "id", "") == id;
          });
          if (Json p = part(id, "mode", by);
              !listed && !p.is_null() && p["state"] != "here") {
            parts.push_back(std::move(p));
          }
        }
      }
    } else if (key == "ultraframe_upscaler") {
      // Each way of enlarging the draft, its own download.
      const Json uf = jget(vp, "ultraframe", Json::object());
      if (Json p = part(jget<std::string>(uf, "upscaler", ""), "mode",
                        "latent");
          !p.is_null()) {
        parts.push_back(std::move(p));
      }
      const Json ups = jget(uf, "upscalers", Json::object());
      for (const char* k : {"relayvsr", "relayvsr-x2", "kandinsky",
                            "ultrasharp"}) {
        if (Json p = part(jget<std::string>(ups, k, ""), "mode", k);
            !p.is_null()) {
          parts.push_back(std::move(p));
        }
      }
    }
    if (!parts.empty()) {
      o["parts"] = std::move(parts);
    }
  }
}

// ---- the upscalers' options (Settings › Upscaling) ---------------------

namespace {

// An upscale runs as Med would: int8 GEMMs where the GPU has matrix
// cores, the rest off -- unless Settings › Upscaling says otherwise.
constexpr std::string_view kUpscalePreference = "balanced";

// The kinds an upscaler restores, as Settings › Upscaling names them.
constexpr std::pair<std::string_view, models::Capability> kUpscaleKinds[] = {
    {"video", models::Capability::UpscaleVideo},
    {"image", models::Capability::UpscaleImage}};

// upscale.json's key for the pick of each kind: {"video": id, ...} --
// beside the upscalers' own values, which are keyed by model id.
constexpr char kUpscaleUse[] = "use";

// What a clip regenerated by Open-H3-Regenerate-2K reads when nothing
// says what it shows (an import never summarized): the refine re-noises
// it to sigma 0.909, so the words steer what detail comes back.
constexpr char kRegenerateWords[] =
    "A clear, detailed, high-quality video, sharp and natural.";

}

Json
Controller::upscale_settings() const
{
  // What an upscale of each kind runs: the pick where it is installed
  // (with what it needs beside it), else Auto's -- the best installed by
  // rank that is not chosen by name alone (operation_model_'s order, by
  // what is on disk alone: valtzctl lists this without an engine).
  const auto installed = [&](const models::ModelEntry* e) {
    return e && ready_(*e) && upscaler_runs_(*e);
  };
  Json kinds = Json::array();
  std::vector<std::string> running;
  for (const auto& [kind, cap] : kUpscaleKinds) {
    const models::ModelEntry* chosen = chosen_upscaler_(cap);
    const models::ModelEntry* any = nullptr;
    for (const auto& e : _catalog.models()) {
      if (e.role == "upscale" && e.has(cap) && !e.by_name &&
          installed(&e) && (!any || e.rank > any->rank)) {
        any = &e;
      }
    }
    const models::ModelEntry* runs = installed(chosen) ? chosen : any;
    if (runs) {
      running.push_back(runs->id);
    }
    kinds.push_back({{"kind", std::string(kind)},
                     {"chosen", chosen ? chosen->id : std::string()},
                     {"auto", any ? any->id : std::string()},
                     {"runs", runs ? runs->id : std::string()}});
  }
  // The REFINER a clip past 768P is regenerated by (DESIGN §4q): the
  // pick where it runs here, else the first of the refiners that does --
  // by what is on disk alone where no engine runs to ask.
  {
    const auto here = [&](const models::ModelEntry& e) {
      return _engine && _engine->available() ? refiner_runs_(e)
                                             : ready_(e);
    };
    std::string chosen;
    {
      std::lock_guard lk(_upscale_tuning_mu);
      chosen = jget<std::string>(jget(_upscale_tuning, kUpscaleUse, Json()),
                                 "regenerate", "");
    }
    const models::ModelEntry* first = nullptr;
    const models::ModelEntry* picked = nullptr;
    for (const auto& e : _catalog.models()) {
      if (e.role != "upscale" ||
          !jget(jget(e.engine, "vpipe", Json::object()), "regenerate",
                Json()).is_object() ||
          !here(e)) {
        continue;
      }
      first = first ? first : &e;
      picked = e.id == chosen ? &e : picked;
    }
    const models::ModelEntry* runs = picked ? picked : first;
    if (runs) {
      running.push_back(runs->id);
    }
    kinds.push_back({{"kind", "regenerate"},
                     {"chosen", chosen},
                     {"auto", first ? first->id : std::string()},
                     {"runs", runs ? runs->id : std::string()}});
  }
  // Listed by kind, then as Auto ranks them (FlashVSR+ Turbo, Base, 1.1).
  // (a part of another -- RelayVSR's 2x checkpoint, its Model Scale --
  // upscales nothing alone: not listed)
  std::vector<const models::ModelEntry*> ups;
  for (const auto& e : _catalog.models()) {
    const bool own = e.has(models::Capability::UpscaleVideo) ||
                     e.has(models::Capability::UpscaleImage) ||
                     jget(jget(e.engine, "vpipe", Json::object()),
                          "regenerate", Json()).is_object();
    if (e.role == "upscale" && own) {
      ups.push_back(&e);
    }
  }
  std::ranges::stable_sort(ups, [](const auto* a, const auto* b) {
    const bool va = a->has(models::Capability::UpscaleVideo);
    const bool vb = b->has(models::Capability::UpscaleVideo);
    return va != vb ? va : a->rank > b->rank;
  });
  Json list = Json::array();
  for (const auto* ep : ups) {
    const auto& e = *ep;
    Json kept;
    {
      std::lock_guard lk(_upscale_tuning_mu);
      kept = jget(_upscale_tuning, e.id.c_str(), Json::object());
    }
    // A refiner (Open-H3-Regenerate-2K: catalog `regenerate`) runs only
    // with its upscaler and model beside it, on a vpipe that has the
    // latent upscaler: "ready" says so (by what is on disk alone where
    // no engine runs to ask); "family" is where Settings › Capabilities
    // lists it.
    const bool refines = jget(jget(e.engine, "vpipe", Json::object()),
                              "regenerate", Json()).is_object();
    // What it needs beside it that is not here, by name (catalog
    // `requires`): VOSR its DINOv2, the refiner its latent upscaler and
    // FL2VA -- the page said the refiner's of every upscaler not ready.
    Json needs = Json::array();
    for (const auto& r : e.requires_models) {
      if (const auto* m = _catalog.find(r); m && !ready_(*m)) {
        needs.push_back(m->name);
      }
    }
    // Its CHECKLIST (Settings › Upscaling, while it is not ready): itself,
    // what it needs beside it, what it may use (optional), and the engine,
    // each with its state -- installed | downloading | partial | missing;
    // the engine's ok | missing (a vpipe without its stage). It was a
    // sentence naming some of them, where what was still to get was
    // unclear.
    Json checklist = Json::array();
    {
      std::vector<std::string> seen;
      const Json vp = jget(e.engine, "vpipe", Json::object());
      const Json rg = jget(vp, "regenerate", Json::object());
      const Json up = jget(vp, "upscale", Json::object());
      auto item = [&](const std::string& id, const char* role,
                      bool optional) {
        if (id.empty() || std::ranges::find(seen, id) != seen.end()) {
          return;
        }
        const auto* m = _catalog.find(id);
        if (m == nullptr) { return; }
        seen.push_back(id);
        const auto st = _store->info(*m).state;
        const std::string state =
            st == models::InstallState::Installed ? "installed"
            : coming_(*m)                          ? "downloading"
                                                   : models::to_str(st);
        checklist.push_back({{"id", m->id}, {"name", m->name},
                             {"role", role}, {"optional", optional},
                             {"gated", m->gated}, {"state", state}});
      };
      item(e.id, "model", false);
      for (const auto& r : e.requires_models) { item(r, "needs", false); }
      item(jget<std::string>(rg, "upscaler", ""), "needs", false);
      item(jget<std::string>(rg, "base", ""), "needs", false);
      for (const auto& a : jget(rg, "adapters", Json::array())) {
        if (a.is_string()) { item(a.get<std::string>(), "needs", false); }
      }
      item(jget<std::string>(up, "encoder", ""), "needs", false);
      item(jget<std::string>(rg, "fast_decoder", ""), "fast-decoder", true);
      item(jget<std::string>(up, "x2", ""), "x2", true);
      item(jget<std::string>(up, "int8", ""), "int8", true);
      // the engine's support, where an engine runs to ask
      if (_engine && _engine->available()) {
        const bool ok = upscaler_runs_(e) && (!refines || refiner_runs_(e));
        checklist.push_back({{"id", ""}, {"role", "engine"},
                             {"optional", false},
                             {"state", ok ? "ok" : "missing"}});
      }
    }
    list.push_back(
        {{"id", e.id},
         {"name", e.name},
         {"checklist", std::move(checklist)},
         {"kind", e.has(models::Capability::UpscaleVideo) ? "video"
                                                          : "image"},
         // every kind it restores (RelayVSR: both), for the pickers
         {"kinds", [&] {
            Json k = Json::array();
            if (e.has(models::Capability::UpscaleVideo)) k.push_back("video");
            if (e.has(models::Capability::UpscaleImage)) k.push_back("image");
            return k;
          }()},
         {"family", e.family},
         {"refines", refines},
         {"in_context",
          jget(jget(jget(e.engine, "vpipe", Json::object()), "regenerate",
                    Json::object()),
               "in_context", false)},
         {"needs", std::move(needs)},
         {"ready", ready_(e) && upscaler_runs_(e) &&
                       (!refines || !_engine || !_engine->available() ||
                        refiner_runs_(e))},
         {"state", models::to_str(_store->info(e).state)},
         {"runs", std::ranges::find(running, e.id) != running.end()},
         {"custom", kept.is_object() && !kept.empty()},
         {"tuning", models::tuning_options(e, tuning_context(e),
                                           kUpscalePreference, false,
                                           kept)}});
  }
  return {{"upscalers", std::move(list)}, {"kinds", std::move(kinds)}};
}

const models::ModelEntry*
Controller::chosen_upscaler_(models::Capability cap) const
{
  const auto kind = std::ranges::find(
      kUpscaleKinds, cap,
      &std::pair<std::string_view, models::Capability>::second);
  if (kind == std::ranges::end(kUpscaleKinds)) {
    return nullptr;
  }
  std::string id;
  {
    std::lock_guard lk(_upscale_tuning_mu);
    id = jget<std::string>(jget(_upscale_tuning, kUpscaleUse, Json()),
                           std::string(kind->first).c_str(), "");
  }
  const auto* e = id.empty() ? nullptr : _catalog.find(id);
  return e && e->role == "upscale" && e->has(cap) ? e : nullptr;
}

Status
Controller::use_upscaler(std::string_view kind, const std::string& model)
{
  const auto k = std::ranges::find(
      kUpscaleKinds, kind,
      &std::pair<std::string_view, models::Capability>::first);
  const bool refiner = kind == "regenerate";
  if (k == std::ranges::end(kUpscaleKinds) && !refiner) {
    return make_error(Code::InvalidArgument,
                      std::format("an upscaler restores video or image, "
                                  "or regenerates a clip past 768P, not "
                                  "{}", kind));
  }
  const bool any = model.empty() || model == "auto";
  if (!any) {
    const auto* m = _catalog.find(model);
    if (!m) {
      return make_error(Code::NotFound, msg::kUnknownModel,
                        {{"model", model}});
    }
    const bool refines =
        jget(jget(m->engine, "vpipe", Json::object()), "regenerate",
             Json()).is_object();
    if (m->role != "upscale" || (refiner ? !refines : !m->has(k->second))) {
      return make_error(Code::InvalidArgument,
                        refiner ? std::format("{} regenerates no clip",
                                              m->name)
                                : std::format("{} does not upscale {}",
                                              m->name, kind));
    }
  }
  const fs::path file = _paths.support / "upscale.json";
  {
    std::lock_guard lk(_upscale_tuning_mu);
    Json all = read_settings(file);
    Json use = jget(all, kUpscaleUse, Json::object());
    if (!use.is_object()) {
      use = Json::object();
    }
    if (any) {
      use.erase(std::string(kind));
    } else {
      use[std::string(kind)] = model;
    }
    if (use.empty()) {
      all.erase(kUpscaleUse);
    } else {
      all[kUpscaleUse] = std::move(use);
    }
    VALTZ_TRY(write_settings(file, all));
    _upscale_tuning = std::move(all);
  }
  post_("upscale.changed", JobId{},
        {{"kind", std::string(kind)}, {"use", any ? "" : model}});
  return ok_status();
}

Status
Controller::set_upscale_tuning(const std::string& model, const Json& values,
                               bool reset)
{
  const auto* m = _catalog.find(model);
  if (!m) {
    return make_error(Code::NotFound, msg::kUnknownModel, {{"model", model}});
  }
  if (m->role != "upscale") {
    return make_error(Code::InvalidArgument,
                      std::format("{} is not an upscaler", m->name));
  }
  if (!values.is_object()) {
    return make_error(Code::InvalidArgument,
                      "an upscaler's options are {key: value}");
  }
  const fs::path file = _paths.support / "upscale.json";
  const auto ctx = tuning_context(*m);
  const Json defaults = models::resolve_tuning(*m, ctx, kUpscalePreference,
                                               false);
  Json kept = Json::object();
  {
    std::lock_guard lk(_upscale_tuning_mu);
    Json all = read_settings(file);
    // The values kept, these laid on them -- as it would run: a key it
    // does not take, a value out of range, one this Mac cannot have, is
    // not kept -- and only where they differ from the defaults: none
    // kept, none changed.
    Json asked = reset ? Json::object()
                       : jget(all, model.c_str(), Json::object());
    if (!asked.is_object()) {
      asked = Json::object();
    }
    for (const auto& [k, v] : values.items()) {
      asked[k] = v;
    }
    const Json settled = models::resolve_tuning(*m, ctx, kUpscalePreference,
                                                false, asked);
    for (const auto& [k, v] : asked.items()) {
      if (settled.contains(k) &&
          settled[k] != jget(defaults, k.c_str(), Json())) {
        kept[k] = settled[k];
      }
    }
    if (kept.empty()) {
      all.erase(model);
    } else {
      all[model] = kept;
    }
    VALTZ_TRY(write_settings(file, all));
    _upscale_tuning = std::move(all);
  }
  post_("upscale.changed", JobId{}, {{"model", model}, {"values", kept}});
  return ok_status();
}

Json
Controller::upscale_tuning(const models::ModelEntry& m) const
{
  Json kept;
  {
    std::lock_guard lk(_upscale_tuning_mu);
    kept = jget(_upscale_tuning, m.id.c_str(), Json::object());
  }
  return models::resolve_tuning(m, tuning_context(m), kUpscalePreference,
                                false, kept);
}

// interpolate.json's key for the person's pick.
constexpr char kInterpolateUse[] = "use";

Json
Controller::interpolate_settings() const
{
  std::vector<const models::ModelEntry*> rifes;
  for (const auto& e : _catalog.models()) {
    if (e.role == "interpolate") {
      rifes.push_back(&e);
    }
  }
  std::ranges::stable_sort(rifes, [](const auto* a, const auto* b) {
    return a->rank > b->rank;
  });
  const models::ModelEntry* chosen = chosen_interpolator_();
  const models::ModelEntry* any = nullptr;
  for (const auto* e : rifes) {
    if (!e->by_name && ready_(*e) && (!any || e->rank > any->rank)) {
      any = e;
    }
  }
  const models::ModelEntry* runs = chosen && ready_(*chosen) ? chosen : any;
  Json list = Json::array();
  for (const auto* ep : rifes) {
    const auto& e = *ep;
    Json kept;
    {
      std::lock_guard lk(_interpolate_mu);
      kept = jget(_interpolate, e.id.c_str(), Json::object());
    }
    list.push_back(
        {{"id", e.id},
         {"name", e.name},
         {"family", e.family},
         {"ready", ready_(e)},
         {"state", models::to_str(_store->info(e).state)},
         {"runs", runs == ep},
         {"source", {{"host", jget<std::string>(e.source, "host", "")},
                     {"page", jget<std::string>(e.source, "page", "")}}},
         {"custom", kept.is_object() && !kept.empty()},
         {"tuning", models::tuning_options(e, tuning_context(e),
                                           kUpscalePreference, false,
                                           kept)}});
  }
  return {{"interpolators", std::move(list)},
          {"chosen", chosen ? chosen->id : std::string()},
          {"auto", any ? any->id : std::string()},
          {"runs", runs ? runs->id : std::string()},
          {"engine", !_engine || !_engine->available() ||
                         _engine->supports(engine::kOpInterpolateVideo)}};
}

const models::ModelEntry*
Controller::chosen_interpolator_() const
{
  std::string id;
  {
    std::lock_guard lk(_interpolate_mu);
    id = jget<std::string>(_interpolate, kInterpolateUse, "");
  }
  const auto* e = id.empty() ? nullptr : _catalog.find(id);
  return e && e->role == "interpolate" ? e : nullptr;
}

Status
Controller::use_interpolator(const std::string& model)
{
  const bool any = model.empty() || model == "auto";
  if (!any) {
    const auto* m = _catalog.find(model);
    if (!m) {
      return make_error(Code::NotFound, msg::kUnknownModel,
                        {{"model", model}});
    }
    if (m->role != "interpolate") {
      return make_error(Code::InvalidArgument,
                        std::format("{} does not interpolate frames",
                                    m->name));
    }
  }
  const fs::path file = _paths.support / "interpolate.json";
  {
    std::lock_guard lk(_interpolate_mu);
    Json all = read_settings(file);
    if (any) {
      all.erase(kInterpolateUse);
    } else {
      all[kInterpolateUse] = model;
    }
    VALTZ_TRY(write_settings(file, all));
    _interpolate = std::move(all);
  }
  post_("interpolate.changed", JobId{}, {{"use", any ? "" : model}});
  return ok_status();
}

Status
Controller::set_interpolate_tuning(const std::string& model,
                                   const Json& values, bool reset)
{
  const auto* m = _catalog.find(model);
  if (!m) {
    return make_error(Code::NotFound, msg::kUnknownModel, {{"model", model}});
  }
  if (m->role != "interpolate") {
    return make_error(Code::InvalidArgument,
                      std::format("{} does not interpolate frames",
                                  m->name));
  }
  if (!values.is_object()) {
    return make_error(Code::InvalidArgument,
                      "an interpolator's options are {key: value}");
  }
  const fs::path file = _paths.support / "interpolate.json";
  const auto ctx = tuning_context(*m);
  const Json defaults = models::resolve_tuning(*m, ctx, kUpscalePreference,
                                               false);
  Json kept = Json::object();
  {
    std::lock_guard lk(_interpolate_mu);
    Json all = read_settings(file);
    Json asked = reset ? Json::object()
                       : jget(all, model.c_str(), Json::object());
    if (!asked.is_object()) {
      asked = Json::object();
    }
    for (const auto& [k, v] : values.items()) {
      asked[k] = v;
    }
    // As it would run, and only where it differs from the defaults.
    const Json settled = models::resolve_tuning(*m, ctx, kUpscalePreference,
                                                false, asked);
    for (const auto& [k, v] : asked.items()) {
      if (settled.contains(k) &&
          settled[k] != jget(defaults, k.c_str(), Json())) {
        kept[k] = settled[k];
      }
    }
    if (kept.empty()) {
      all.erase(model);
    } else {
      all[model] = kept;
    }
    VALTZ_TRY(write_settings(file, all));
    _interpolate = std::move(all);
  }
  post_("interpolate.changed", JobId{}, {{"model", model}});
  return ok_status();
}

Json
Controller::interpolate_tuning(const models::ModelEntry& m) const
{
  Json kept;
  {
    std::lock_guard lk(_interpolate_mu);
    kept = jget(_interpolate, m.id.c_str(), Json::object());
  }
  return models::resolve_tuning(m, tuning_context(m), kUpscalePreference,
                                false, kept);
}

std::vector<Controller::AutoPick>
Controller::auto_models() const
{
  std::vector<AutoPick> out;
  for (const char* modality : {"image", "video", "audio"}) {
    for (const char* op : {"generate", "edit"}) {
      // A sound's `edit` is speech in a voice the row holds: a model
      // that speaks (DESIGN §4g).
      AutoPick a;
      a.modality = modality;
      a.op = op;
      a.order = _catalog.auto_order(modality, op);
      for (const auto& id : a.order) {
        const auto* m = _catalog.find(id);
        if (m && runs(*m, modality, op)) {
          a.chosen = id;
          break;
        }
      }
      // None runs now: the first that will once downloaded -- the
      // feature itself is on its way, and its job waits for it.
      for (const auto& id : a.order) {
        const auto* m = _catalog.find(id);
        if (!a.chosen.empty()) {
          break;
        }
        if (m && runs_soon(*m, modality, op)) {
          a.chosen = id;
          a.waits = true;
        }
      }
      out.push_back(std::move(a));
    }
  }
  return out;
}

const models::ModelEntry*
Controller::assistant_model() const
{
  // A line of VERSIONS (a GGUF's quantizations) runs the one in use.
  if (!_assistant.empty()) {
    if (const auto* m = _catalog.find(_assistant);
        m && m->role == "assistant") {
      return m->versions.empty() ? m : version_in_use(*m);
    }
  }
  // Chosen, it runs where it is READY -- what it reads beside it here
  // too (DeepSeek's GGUFs their n-gram table).
  if (!_assistant_choice.empty()) {
    if (const auto* m = _catalog.find(_assistant_choice)) {
      m = version_in_use(*m);
      if (m->role == "assistant" && ready_(*m)) {
        return m;
      }
    }
  }
  return models::pick_assistant(_catalog, *_store, _hw);
}

const models::ModelEntry*
Controller::agent_model() const
{
  // A helper for this run (VALTZ_ASSISTANT, valtzctl --assistant) is the
  // agent's too: the 9B on a 24 GB Mac whatever is chosen.
  if (_agent && _assistant.empty()) {
    if (const auto* m = _catalog.find(_agent->model_choice())) {
      m = version_in_use(*m);
      if (m->role == "assistant" && ready_(*m)) {
        return m;
      }
    }
  }
  return assistant_model();
}

std::uint64_t
Controller::agent_memory_limit_(const models::ModelEntry& m) const
{
  if (!_agent) {
    return 0;
  }
  const int gb = _agent->memory_gb();
  const auto* a = gb > 0 ? agent_model() : nullptr;
  return a != nullptr && a->id == m.id
             ? static_cast<std::uint64_t>(gb) << 30
             : 0;
}

std::uint64_t
Controller::agent_expert_cache_(const models::ModelEntry& m) const
{
  if (!_agent || m.resident_gb <= 0) {
    return 0;
  }
  // GB as Settings shows them, and as the catalog sizes the model:
  // decimal (32 GB, not 34.4).
  const int gb = _agent->expert_cache_gb();
  const auto* a = gb > 0 ? agent_model() : nullptr;
  return a != nullptr && a->id == m.id
             ? static_cast<std::uint64_t>(gb) * 1'000'000'000
             : 0;
}

int
Controller::agent_i8_prefill_(const models::ModelEntry& m) const
{
  if (!_agent) {
    return -1;
  }
  const std::string v = _agent->i8_prefill();
  if (v != "on" && v != "off") {
    return -1;
  }
  const auto* a = agent_model();
  return a != nullptr && a->id == m.id ? (v == "on" ? 1 : 0) : -1;
}

bool
Controller::agent_ngram_asked_(const models::ModelEntry& m) const
{
  if (!_agent || m.ngram_gb <= 0 || !_agent->ngram_resident()) {
    return false;
  }
  const auto* a = agent_model();
  return a != nullptr && a->id == m.id;
}

namespace {

// The working memory vpipe books beside a streamed model's context --
// a long prompt's piece, its picture encoder's scratch: DeepSeek's, ~7
// GB, read off its loads on the M5 Ultra (its run less its context at
// 131,072 and 1,048,576 tokens); Qwen4 35B-A3B's alike, ~7.8 GB on a 24
// GB M6 (2.1 of a prompt's piece, 5.3 its tower's encode of the largest
// picture, booked whether a picture comes or not). A figure to size by,
// vpipe deciding at the load.
constexpr std::uint64_t kStreamedWorking = 7'000'000'000;

// ...where its catalog says otherwise (`stream_working_gb`): Qwen4
// 35B-A3B's 3.6 GB with its pictures held to kChatPictureTokens -- 2.2 of
// a prompt's piece, 1.3 its tower's encode at ~4 MP, against 5.3 at the
// checkpoint's 16.7 MP.
std::uint64_t
working_of(const models::ModelEntry& m)
{
  return m.stream_working_gb > 0
             ? static_cast<std::uint64_t>(m.stream_working_gb * 1e9)
             : kStreamedWorking;
}

// Each picture a helper's chat reads, at most (vpipe's text-chat
// max_picture_tokens): ~4 MP on a Qwen tower, past every picture Valtz
// shows one (768 a side attached, 640 a thumbnail), so nothing seen is
// changed -- and the tower's encode is booked at 1.3 GB, not the 5.3 its
// checkpoint's 16.7 MP would take, the room going to a Mixture of
// Experts' cache: 4.3 -> ~8 GB on a 24 GB Mac (DESIGN §15 0zzzzy).
constexpr int kChatPictureTokens = assist::kMostPictureTokens;

// What a chat's pictures take of the helper's context, each by its own
// size: a clip's frames (576 x 320) ~190, not the 1,600 each was counted
// at whatever its size -- 30 of them 48,000, refusing an Enhance that fit
// (2026-12-17).
std::int64_t
pictures_tokens(const std::vector<engine::JobInput>& images)
{
  std::int64_t n = 0;
  for (const auto& in : images) {
    const auto s = media::oriented_size(in.path);
    n += s.ok() ? assist::picture_tokens(s->width, s->height)
                : assist::picture_tokens(0, 0);
  }
  return n;
}

// A model's routed experts, GB: the catalog's, else what it has on disk
// past its resident part and its table.
double
experts_of(const models::ModelEntry& m)
{
  return m.experts_gb > 0
             ? m.experts_gb
             : std::max(0.0, m.disk_gb - m.resident_gb - m.ngram_gb);
}

}  // namespace

bool
Controller::agent_ngram_held_(const models::ModelEntry& m) const
{
  if (!agent_ngram_asked_(m)) {
    return false;
  }
  // vpipe takes it only with every expert resident: never under a cache
  // asked for that holds fewer (MetalQwenModel::lm_ngram_resident).
  const double experts = experts_of(m);
  if (const auto asked = agent_expert_cache_(m);
      asked > 0 && static_cast<double>(asked) < experts * 1e9) {
    return false;
  }
  // The model whole -- what it holds beside its experts, all of them, the
  // table -- its context beside it as it would be given then, and the
  // working memory, within the memory vpipe sizes it in. A figure to show
  // by: vpipe decides at the load, beside what its plan holds then.
  auto lc = models::language_context(_store->info(m).path());
  if (m.context_bytes_per_token > 0) {
    lc.kv_bytes = static_cast<std::uint64_t>(m.context_bytes_per_token);
  }
  std::int64_t n = helper_context_fits_(m, true);
  if (m.context_tokens > 0) {
    n = std::min<std::int64_t>(n, m.context_tokens);
  }
  if (_assistant_context > 0) {
    n = std::min<std::int64_t>(n, _assistant_context);
  }
  const double held = m.held_beside_cache_gb() + experts + m.ngram_gb;
  const std::uint64_t need =
      static_cast<std::uint64_t>(held * 1e9) +
      static_cast<std::uint64_t>(std::max<std::int64_t>(0, n)) *
          lc.kv_bytes +
      working_of(m);
  return need <= streamed_budget_(m);
}

Json
Controller::agent_memory_plan_() const
{
  const auto* m = agent_model();
  if (m == nullptr) {
    return nullptr;
  }
  const auto info = _store->info(*m);
  if (info.state != models::InstallState::Installed) {
    return nullptr;
  }
  auto lc = models::language_context(info.path());
  if (m->context_bytes_per_token > 0) {
    lc.kv_bytes = static_cast<std::uint64_t>(m->context_bytes_per_token);
  }
  const double disk = std::max(0.0, m->disk_gb);
  const bool streams = m->resident_gb > 0 && m->resident_gb < disk;
  const int here = helper_context_(*m);
  const double context_gb =
      static_cast<double>(here) * static_cast<double>(lc.kv_bytes) / 1e9;
  Json p = {{"model", m->id},
            {"name", m->name},
            {"streams", streams},
            {"disk_gb", disk},
            {"resident_gb", m->resident_gb},
            {"context", {{"model", lc.tokens},
                         {"auto", helper_context_(*m, false)},
                         {"fits", helper_context_fits_(*m)},
                         {"here", here},
                         {"kv_bytes", lc.kv_bytes}}},
            {"context_gb", context_gb}};
  // A table it reads by row from disk (catalog `ngram_gb`: Flash-Next's)
  // and where it is: "off" (read from disk, as asked), "held" (the
  // Agent's N-gram Table on, and it fits), "disk" -- asked, but vpipe
  // will not take it: a cache asked for under every expert ("cache"), or
  // not room for it beside the model, every expert and the context
  // ("memory").
  const bool table = agent_ngram_held_(*m);
  if (m->ngram_gb > 0) {
    p["ngram_gb"] = m->ngram_gb;
    const bool asked_table = agent_ngram_asked_(*m);
    p["ngram"] = !asked_table ? "off" : table ? "held" : "disk";
    if (asked_table && !table) {
      const auto c = agent_expert_cache_(*m);
      p["ngram_why"] =
          c > 0 && static_cast<double>(c) < experts_of(*m) * 1e9
              ? "cache"
              : "memory";
    }
  }
  if (!streams) {
    return p;
  }
  // Auto's cache as vpipe sizes it with nothing planned beside it: the
  // memory it sizes in (streamed_budget_) less its run -- its context and
  // the working memory of a long prompt's piece -- and its resident part.
  // A figure to choose by: vpipe decides at the load, beside what else its
  // plan holds then, and never under its floor (two layers' experts).
  const double mem = static_cast<double>(streamed_budget_(*m)) / 1e9;
  const double run =
      context_gb + static_cast<double>(working_of(*m)) / 1e9;
  // What it reads from the SSD (its experts, and DeepSeek's n-gram rows,
  // which are never cached) and its experts alone, where the catalog says;
  // what it holds beside them.
  const double ssd = disk - m->resident_gb;
  const double experts = experts_of(*m);
  const double floor = m->expert_cache_floor_gb;
  const double rest = m->held_beside_cache_gb();
  const double auto_cache =
      std::min(experts, std::max(floor, mem - run - rest));
  // The most a size asked for gets: the GPU's working set beside the run
  // and the rest, past the headroom Auto keeps (asked_budget_) -- on a
  // 24 GB M6, Qwen4 35B-A3B's Q4_K_M: Auto ~4.5 GB, asked ~6.
  const double most = std::min(
      experts,
      std::max(auto_cache,
               static_cast<double>(asked_budget_(*m)) / 1e9 - run - rest));
  const double asked =
      static_cast<double>(agent_expert_cache_(*m)) / 1e9;
  // Its table held: every expert resident beside it (vpipe takes it only
  // so), the table in what it holds.
  const double cache =
      table ? experts
      : asked > 0 ? std::max(floor, std::min(asked, most))
                  : auto_cache;
  p["ssd_gb"] = ssd;
  p["rest_gb"] = rest;
  p["working_gb"] = static_cast<double>(working_of(*m)) / 1e9;
  p["experts_gb"] = experts;
  p["floor_gb"] = floor;
  p["memory_gb"] = std::max(0.0, mem);
  p["cache_auto_gb"] = auto_cache;
  p["cache_most_gb"] = std::max(floor, most);
  if (asked > 0) {
    p["cache_asked_gb"] = asked;
  }
  p["cache_gb"] = cache;
  p["all_resident"] = cache >= experts;
  p["holds_gb"] = rest + cache + run + (table ? m->ngram_gb : 0.0);
  return p;
}

void
Controller::rescan_models()
{
  _store->rescan();
  fit_all_parts_();
  {
    std::lock_guard lk(_downloads_mu);
    _compress_est.clear();
  }
  post_("models.changed", JobId{});
}

Result<engine::ModelRef>
Controller::resolve_model_(const models::ModelEntry& e,
                           bool want_preview) const
{
  fit_parts_(e);
  auto inst = _store->info(e);
  if (inst.state != models::InstallState::Installed) {
    return make_error(Code::NotFound, msg::kModelNotInstalled,
                      {{"model", e.name}});
  }
  engine::ModelRef ref;
  ref.id = e.id;
  ref.family = e.family;
  ref.dir = inst.dir;
  // The parts it reads (catalog `shares`: MiniMax H3's partitions' text
  // encoder and VAEs): in its folder, else where they are -- or the
  // model is not whole yet: its own files land before the text encoder
  // and VAE they come with (find_part_, parts_apart_).
  VALTZ_TRY(parts_apart_(e, inst, ref));
  // The models it reads beside its own (catalog `supplements`: Vidu S3's
  // T5Gemma, Wan2.2's VAE, wav2vec2), downloads of their own, by the
  // key its stage names them: each its folder, or its one file.
  const Json sup = jget(jget(e.engine, "vpipe", Json::object()),
                        "supplements", Json::object());
  for (auto it = sup.begin(); sup.is_object() && it != sup.end(); ++it) {
    const auto* part = it->is_string()
                           ? _catalog.find(it->get<std::string>())
                           : nullptr;
    const auto pi = part ? _store->info(*part) : models::InstallInfo{};
    if (!part || pi.state != models::InstallState::Installed) {
      return make_error(Code::NotFound, msg::kModelPartMissing,
                        {{"model", e.name},
                         {"part", part ? part->name : it.key()}});
    }
    ref.parts.emplace(it.key(), pi.path());
  }
  // A GGUF of a repo of several (orcarouter's quantizations side by
  // side): its file -- a split one's first shard, which opens the rest --
  // as vpipe's catalogue registers it; its folder would name them all.
  if (inst.file.extension() == ".gguf") {
    ref.dir = inst.path();
  }
  ref.engine = e.engine;
  if (want_preview && !e.preview_with.empty()) {
    if (const auto* tae = _catalog.find(e.preview_with)) {
      auto ti = _store->info(*tae);
      if (ti.state == models::InstallState::Installed) {
        ref.preview = ti.path();
      }
    }
  }
  return ref;
}

Json
Controller::download_sources() const
{
  return {{"sources", _engine->download_sources()},
          {"chosen", download_source_()}};
}

std::string
Controller::download_source_() const
{
  const Json offered = _engine->download_sources();
  const auto chosen = jget<std::string>(
      read_settings(_paths.support / "downloads.json"), "source", "");
  std::string fallback = "huggingface";
  for (const auto& s : offered) {
    const auto name = jget<std::string>(s, "name", "");
    if (name == chosen) {
      return name;
    }
    if (jget(s, "default", false)) {
      fallback = name;
    }
  }
  return fallback;
}

Status
Controller::set_download_source(const std::string& name)
{
  bool offered = false;
  for (const auto& s : _engine->download_sources()) {
    offered = offered || jget<std::string>(s, "name", "") == name;
  }
  if (!offered) {
    return make_error(Code::InvalidArgument, msg::kUnknownDownloadSource,
                      {{"source", name}});
  }
  const fs::path file = _paths.support / "downloads.json";
  Json all = read_settings(file);
  all["source"] = name;
  VALTZ_TRY(write_settings(file, all));
  post_("models.changed", JobId{});
  return ok_status();
}

const models::ModelEntry*
Controller::version_in_use(const models::ModelEntry& e) const
{
  const models::ModelEntry* line =
      e.version_of.empty() ? &e : _catalog.find(e.version_of);
  if (!line || line->versions.empty()) {
    return &e;
  }
  const Json chosen = jget(read_settings(_paths.support / "downloads.json"),
                           "versions", Json::object());
  if (const auto* c = _catalog.find(
          jget<std::string>(chosen, line->id.c_str(), ""));
      c && (c == line || c->version_of == line->id)) {
    return c;
  }
  // Auto: the newest here (or on its way), else the newest.
  for (const auto& v : line->versions) {
    if (const auto* ve = _catalog.find(v); ve && coming_(*ve)) {
      return ve;
    }
  }
  const auto* newest = _catalog.find(line->versions.front());
  return newest ? newest : line;
}

Json
Controller::model_versions(const std::string& id) const
{
  const auto* e = _catalog.find(id);
  const models::ModelEntry* line =
      !e ? nullptr : e->version_of.empty() ? e : _catalog.find(e->version_of);
  if (!line || line->versions.empty()) {
    return Json();
  }
  const Json chosen = jget(read_settings(_paths.support / "downloads.json"),
                           "versions", Json::object());
  std::string pick = jget<std::string>(chosen, line->id.c_str(), "");
  if (std::ranges::find(line->versions, pick) == line->versions.end()) {
    pick.clear();
  }
  Json vs = Json::array();
  for (const auto& v : line->versions) {
    if (const auto* ve = _catalog.find(v)) {
      vs.push_back({{"model", ve->id}, {"version", ve->version},
                    {"name", ve->name},
                    {"state", models::to_str(_store->info(*ve).state)},
                    {"disk_gb", ve->disk_gb}});
    }
  }
  return {{"line", line->id}, {"chosen", pick},
          {"in_use", version_in_use(*line)->id},
          {"versions", std::move(vs)}};
}

Status
Controller::set_model_version(const std::string& line_id,
                              const std::string& version)
{
  const auto* line = _catalog.find(line_id);
  if (line && !line->version_of.empty()) {
    line = _catalog.find(line->version_of);
  }
  if (!line || line->versions.empty() ||
      (!version.empty() &&
       std::ranges::find(line->versions, version) == line->versions.end())) {
    return make_error(Code::NotFound, msg::kUnknownModel,
                      {{"model", version.empty() ? line_id : version}});
  }
  const fs::path file = _paths.support / "downloads.json";
  Json all = read_settings(file);
  if (!all.contains("versions") || !all["versions"].is_object()) {
    all["versions"] = Json::object();
  }
  if (version.empty()) {
    all["versions"].erase(line->id);
  } else {
    all["versions"][line->id] = version;
  }
  VALTZ_TRY(write_settings(file, all));
  post_("models.changed", JobId{});
  return ok_status();
}

namespace {
Json compress_parts(const models::ModelEntry& e, int bits);
}

Result<JobId>
Controller::download_model(const std::string& model_id,
                           const std::string& hf_token,
                           const std::string& source_in,
                           const std::string& storage)
{
  const auto* e = _catalog.find(model_id);
  if (!e) {
    return make_error(Code::NotFound, msg::kUnknownModel,
                      {{"model", model_id}});
  }
  // A line of versions asked for by its own id (a preset's LoRA, asked
  // for at Start): the version that runs.
  if (!e->versions.empty()) {
    e = version_in_use(*e);
  }
  if (!_engine->supports(engine::kOpFetchModel)) {
    return make_error(Code::Unsupported, msg::kNoEngineForDownload);
  }
  // COPIED from a member of the fleet (DESIGN §11d): its files over the
  // cables to it, into the folder a download goes to.
  const bool by_fleet = source_in.starts_with("fleet:");
  // Fetched from its makers' own URL (catalog `source`, DESIGN §4u:
  // Practical-RIFE's zips on Google Drive): no hub, no source to choose.
  const bool by_url = !by_fleet && e->source.is_object() &&
                      !e->source.empty();
  // Where from: the one named, else the one chosen -- passed over for
  // Hugging Face where vpipe knows it not to carry the repo.
  std::string source = source_in.empty() || by_fleet ? download_source_()
                                                    : source_in;
  std::string label = source;
  bool offered = false;
  for (const auto& s : _engine->download_sources()) {
    if (jget<std::string>(s, "name", "") == source) {
      offered = true;
      label = jget<std::string>(s, "label", source);
    }
  }
  if (!offered && !source_in.empty() && !by_fleet) {
    return make_error(Code::InvalidArgument, msg::kUnknownDownloadSource,
                      {{"source", source_in}});
  }
  if (!by_url && !by_fleet && offered &&
      _engine->source_path(source, e->hf_path).empty()) {
    if (!source_in.empty()) {
      return make_error(Code::NotFound, msg::kNotOnDownloadSource,
                        {{"model", e->name}, {"source", label}});
    }
    VALTZ_LOG_INFO("models", "{} is not on {}: downloaded from Hugging "
                   "Face", e->name, label);
    source = "huggingface";
  }
  if (models_moving_()) {
    return make_error(Code::Busy, msg::kModelsMoving);
  }
  if (storage != "" && storage != "fast" && storage != "slow") {
    return make_error(Code::InvalidArgument,
                      std::format("download to fast or slow, not {}",
                                  storage));
  }
  if (storage == "slow") {
    const fs::path slow = paths().models_slow;
    std::error_code ec;
    if (slow.empty()) {
      return make_error(Code::InvalidArgument, msg::kSlowModelsNone);
    }
    if (!fs::is_directory(slow, ec)) {
      return make_error(Code::NotFound, msg::kSlowModelsNotThere,
                        {{"path", slow.string()}});
    }
  }
  {
    std::lock_guard lk(_paths_mu);
    if (_moving_model == e->id) {
      return make_error(Code::Busy, msg::kLocationMoving);
    }
  }
  // Asked again while it downloads: that download.
  {
    std::lock_guard lk(_downloads_mu);
    if (auto it = _downloads.find(e->id); it != _downloads.end()) {
      return it->second;
    }
  }
  // Its MTP drafter, shipped apart (engine.vpipe.mtp_drafter), comes with
  // it: a download of its own, queued after this one.
  const auto drafter = jget<std::string>(
      jget(e->engine, "vpipe", Json::object()), "mtp_drafter", "");
  engine::JobSpec spec;
  spec.id = JobId::make();
  spec.op = std::string(engine::kOpFetchModel);
  spec.model.id = e->id;
  spec.params = {{"hf_path", e->hf_path},
                 {"base_path", download_base_(*e, storage).string()}};
  if (by_url) {
    // The URL, its hash and the files kept, into the model's folder.
    fs::path dir = download_base_(*e, storage) / e->hf_path;
    if (!e->subdir.empty()) {
      dir /= e->subdir;
    }
    spec.params = {{"url_source", e->source}, {"dest", dir.string()},
                   {"label", e->name}};
  }
  std::string copied_from;
  // "fleet:<member>@<bits>bit": the member's COMPRESSED copy (DESIGN
  // §8b), into the folder a compress here makes, marked as it lands.
  std::string member_in = by_fleet ? source_in.substr(6) : std::string();
  int copy_bits = 0;
  for (const int bits : {8, 4}) {
    const auto tail = std::format("@{}bit", bits);
    if (member_in.ends_with(tail)) {
      member_in.resize(member_in.size() - tail.size());
      copy_bits = bits;
    }
  }
  Json copy_shared;
  if (by_fleet) {
    fs::path dir = download_base_(*e, storage) / e->hf_path;
    if (!e->subdir.empty()) {
      dir /= e->subdir;
    }
    if (copy_bits > 0) {
      // Here already: a copy would sit beside it unmarked as its own.
      if (_store->info(*e).state == models::InstallState::Installed) {
        return make_error(Code::InvalidArgument,
                          msg::kFleetCopyCompressedHere,
                          {{"model", e->name},
                           {"bits", std::to_string(copy_bits)}});
      }
      // In the folder asked for: a compressed copy is found in any of
      // Valtz's own models folders, the slow one too.
      dir = storage == "slow"
                ? paths().models_slow / "compressed" /
                      std::format("{}-{}bit", e->id, copy_bits)
                : _store->compressed_dir(e->id, copy_bits);
    }
    VALTZ_ASSIGN(fleet::CopyPlan plan,
                 copy_plan_(*e, member_in, dir, copy_bits, &copy_shared));
    for (const auto& m : _fleet->members()) {
      if (jget<std::string>(m, "id", "") == member_in ||
          jget<std::string>(m, "name", "") == member_in) {
        copied_from = jget<std::string>(m, "name", "");
      }
    }
    spec.params = {{"fleet_source", fleet::to_json(plan)},
                   {"label", e->name},
                   {"from", copied_from}};
  }
  const bool by_hub = !by_url && !by_fleet;
  if (by_hub && !e->fetch_variant.empty()) {
    spec.params["variant"] = e->fetch_variant;
  }
  // The person's Hugging Face token goes to Hugging Face alone -- never
  // to a mirror (hf-mirror.com is a third party; ModelScope has tokens of
  // its own): another source is fetched without it.
  if (by_hub && !hf_token.empty() && source == "huggingface") {
    spec.params["hf_token"] = hf_token;
  } else if (by_hub && !hf_token.empty()) {
    VALTZ_LOG_INFO("models", "{}: the Hugging Face token is not sent to "
                   "{}", e->name, label);
  }
  // Said always: Valtz's choice, not vpipe's $VPIPE_MODEL_SOURCE.
  if (by_hub && (offered || source == "huggingface")) {
    spec.params["source"] = source;
  }

  JobRecord rec;
  rec.id = spec.id;
  rec.op = spec.op;
  rec.purpose = "download";
  const std::string member_name =
      copied_from.empty() && by_fleet ? member_in : copied_from;
  rec.title = by_fleet && copy_bits > 0
                  ? std::format("Copy {} ({}-bit) from {}", e->name,
                                copy_bits, member_name)
              : by_fleet ? std::format("Copy {} from {}", e->name,
                                       member_name)
                         : std::format("Download {}", e->name);
  rec.created_ms = project::now_ms();
  _jobs.add(rec);
  // On its way from now: what needs it waits for it -- before the
  // engine has it, which may end it at once.
  {
    std::lock_guard lk(_downloads_mu);
    _downloads[e->id] = spec.id;
  }
  post_("job.queued", spec.id, {{"title", rec.title}, {"op", rec.op},
                                {"purpose", rec.purpose},
                                {"model", e->id}});

  // Hugging Face's gate: another source answers in its own terms.
  const bool gated = by_hub && e->gated && source == "huggingface";
  const std::string name = e->name;
  const std::string id = e->id;
  // A compressed copy landed: checked as a compress's is, then MARKED --
  // the mark is what makes the folder the model's (models/model-store.h).
  // Its original is not here (nothing to keep beside it).
  const auto mark_copy = [this, id, copy_bits, copy_shared,
                          member_name]() -> std::string {
    const auto* d = _catalog.find(id);
    if (!d) {
      return "not a model of this Valtz";
    }
    const fs::path dir = _store->compressed_dir(id, copy_bits);
    const models::ModelCheck check = models::check_model(*d, dir,
                                                         &_catalog);
    if (!check.usable) {
      return jget<std::string>(check.error(), "message", "");
    }
    std::ofstream out(dir / models::ModelStore::kCompressedMarker);
    out << to_text({{"model", id},
                    {"bits", copy_bits},
                    {"group_size", 64},
                    {"parts", compress_parts(*d, copy_bits)},
                    {"from", ""},
                    {"original_bytes",
                     jget<std::uint64_t>(copy_shared, "original_bytes", 0)},
                    {"original_kept", false},
                    {"in_use", true},
                    {"copied_from", member_name},
                    {"made", project::now_ms()}}, 2) << "\n";
    return out ? std::string() : std::string("its mark could not be "
                                             "written");
  };
  // Cancelled to be deleted (stop_download): its files go once the job
  // has let go of them -- unless it finished first, whole.
  const auto discarded = [this, id](bool finished) {
    bool drop = false;
    {
      std::lock_guard lk(_downloads_mu);
      drop = _discards.erase(id) > 0;
    }
    if (drop && !finished) {
      if (const auto* d = _catalog.find(id)) {
        (void)discard_download_(*d);
      }
    }
  };
  // Under way from now until it finishes (ModelStore::download_mark):
  // paused, stopped or cut short, the model reads as Partial -- a sharded
  // one paused between shards has no `.part` to say so.
  fs::path mark;
  // Whole before it began (a download asked again -- Retry, a version,
  // another source): what came down is all there still if it fails or
  // stops, so its mark goes with it. Left, it read the model Partial for
  // good (2026-12-14, reported: a ModelScope fetch of a repo not there).
  bool was_whole = false;
  if (copy_bits == 0 && !e->hf_path.empty()) {
    was_whole = _store->info(*e).state == models::InstallState::Installed &&
                _store->info(*e).compressed_bits == 0;
    mark = models::ModelStore::download_mark(download_base_(*e, storage),
                                             *e);
    std::error_code ec;
    fs::create_directories(mark.parent_path(), ec);
    std::ofstream(mark) << to_text({{"model", e->id},
                                    {"job", spec.id.str()},
                                    {"begun", project::now_ms()}})
                        << "\n";
    _store->rescan();
  }
  Status submitted = _engine->submit(
      std::move(spec),
      [this, gated, name, id, discarded, copy_bits, mark, was_whole,
       mark_copy](const engine::JobEvent& ev) {
    const auto unmark_if_whole = [&] {
      if (was_whole && !mark.empty()) {
        std::error_code ec;
        fs::remove(mark, ec);
      }
    };
    switch (ev.kind) {
    case engine::JobEventKind::Started:
      _jobs.update(ev.job, [](JobRecord& r) { r.state = JobState::Running; });
      post_("job.started", ev.job, {{"engine", ev.text}});
      break;
    case engine::JobEventKind::Progress: {
      // The file being fetched, and how much of it.
      if (ev.progress >= 0) {
        _jobs.update(ev.job, [&](JobRecord& r) { r.progress = ev.progress; });
      }
      Json d = {{"progress", ev.progress}};
      if (ev.data.is_object()) {
        d.update(ev.data);
      }
      post_("job.progress", ev.job, d);
      break;
    }
    case engine::JobEventKind::Finished:
      if (copy_bits > 0) {
        // A member's compressed copy: marked, or failed saying why.
        if (const std::string why = mark_copy(); !why.empty()) {
          VALTZ_LOG_ERROR("models", "{}'s {}-bit copy not kept: {}", id,
                          copy_bits, why);
          finish_job_(ev.job, JobState::Failed, why);
          discarded(false);
          _store->rescan();
          download_ended_(id, false, false);
          post_("job.failed", ev.job, {{"message", why}});
          post_("models.changed", JobId{});
          break;
        }
        finish_job_(ev.job, JobState::Finished, "");
        discarded(true);
        _store->rescan();
        download_ended_(id, true, false);
        post_("job.finished", ev.job);
        post_("models.changed", JobId{});
        break;
      }
      finish_job_(ev.job, JobState::Finished, "");
      discarded(true);
      // Whole: no longer under way.
      if (!mark.empty()) {
        std::error_code ec;
        fs::remove(mark, ec);
      }
      // Fetched again over a compressed copy (DESIGN §8b): the original
      // is back, the copy goes.
      for (const auto& root : _store->owned_roots()) {
        for (const int bits : {8, 4}) {
          std::error_code ec;
          const fs::path d = root / "compressed" /
                             std::format("{}-{}bit", id, bits);
          if (fs::exists(d / models::ModelStore::kCompressedMarker, ec)) {
            VALTZ_LOG_INFO("models", "{} downloaded: its {}-bit copy at "
                           "{} deleted", id, bits, d.string());
            fs::remove_all(d, ec);
          }
        }
      }
      _store->rescan();
      download_ended_(id, true, false);
      post_("job.finished", ev.job);
      post_("models.changed", JobId{});
      break;
    case engine::JobEventKind::Failed: {
      finish_job_(ev.job, JobState::Failed, ev.text);
      discarded(false);
      unmark_if_whole();
      _store->rescan();
      download_ended_(id, false, false);
      // A gated repo refused: its file list is public, its files are
      // not -- vpipe names the status of the first one refused ("HTTP
      // 401": no token or not valid; 403: the license not accepted).
      // Why, in words the person can act on.
      Json d = {{"message", ev.text}};
      if (gated && ev.text.find("HTTP 401") != std::string::npos) {
        d = message_fields(msg::kDownloadNeedsToken, {{"model", name}});
      } else if (gated && ev.text.find("HTTP 403") != std::string::npos) {
        d = message_fields(msg::kDownloadNotGranted, {{"model", name}});
      }
      d["code"] = to_str(ev.error);
      post_("job.failed", ev.job, d);
      post_("models.changed", JobId{});
      break;
    }
    case engine::JobEventKind::Cancelled:
      finish_job_(ev.job, JobState::Cancelled, "");
      discarded(false);
      unmark_if_whole();
      _store->rescan();
      download_ended_(id, false, true);
      post_("job.cancelled", ev.job);
      post_("models.changed", JobId{});
      break;
    default:
      break;
    }
  });
  if (!submitted.ok()) {
    if (!mark.empty()) {
      std::error_code ec;
      fs::remove(mark, ec);
      _store->rescan();
    }
    finish_job_(rec.id, JobState::Failed, submitted.error().message);
    download_ended_(id, false, false);
    return submitted.error();
  }
  // ...and what comes with it (catalog `comes_with`: DeepSeek's GGUFs'
  // n-gram table, Flash-Next's GGUFs' vision projector), each a download
  // of its own after it. One GATED in the model's own repo takes the
  // token given for it (the same terms accepted, the same hub): without
  // it Flash-Next's projector was refused, the model blind.
  std::vector<std::string> with{drafter};
  with.insert(with.end(), e->comes_with.begin(), e->comes_with.end());
  for (const auto& w : with) {
    if (const auto* d = _catalog.find(w);
        d && _store->info(*d).state != models::InstallState::Installed) {
      // From where the model came, where that carries it (named only
      // where the engine offers it: else the one chosen).
      const bool there = !_engine->source_path(source, d->hf_path).empty();
      const bool same = d->gated && d->hf_path == e->hf_path;
      (void)download_model(d->id, same ? hf_token : std::string(),
                           there && offered ? source : "", storage);
    }
  }
  return rec.id;
}

bool
Controller::downloading(const std::string& id) const
{
  std::lock_guard lk(_downloads_mu);
  return _downloads.contains(id);
}

Status
Controller::stop_download(const std::string& model_id, bool discard)
{
  const auto* e = _catalog.find(model_id);
  if (!e) {
    return make_error(Code::NotFound, msg::kUnknownModel,
                      {{"model", model_id}});
  }
  if (!e->versions.empty()) {
    e = version_in_use(*e);
  }
  std::optional<JobId> job;
  {
    std::lock_guard lk(_downloads_mu);
    if (auto it = _downloads.find(e->id); it != _downloads.end()) {
      job = it->second;
      if (discard) {
        _discards.insert(e->id);
      }
    }
  }
  if (job) {
    VALTZ_LOG_INFO("models", "{}'s download {}", e->id,
                   discard ? "cancelled: its files go as it stops"
                           : "paused: its files kept");
    // A queued one ends at once, a running one at the fetch's next look
    // (a transfer's progress callback): the job's end deletes it.
    if (Status st = cancel(*job); !st.ok()) {
      std::lock_guard lk(_downloads_mu);
      _discards.erase(e->id);
      return st;
    }
    return ok_status();
  }
  if (!discard) {
    return make_error(Code::NotFound, msg::kNoDownloadRunning,
                      {{"model", e->name}});
  }
  // Paused before: nothing holds its files.
  (void)discard_download_(*e);
  _store->rescan();
  post_("models.changed", JobId{});
  return ok_status();
}

bool
Controller::coming_(const models::ModelEntry& e) const
{
  return _store->info(e).state == models::InstallState::Installed ||
         downloading(e.id);
}

fs::path
Controller::model_path_(const models::ModelEntry& e) const
{
  const auto info = _store->info(e);
  if (info.state == models::InstallState::Installed) {
    return info.path();
  }
  // Where its download puts it: <download root>/<hf_path>[/<subdir>],
  // its file in it.
  fs::path dir = download_base_(e) / e.hf_path;
  if (!e.subdir.empty()) {
    dir /= e.subdir;
  }
  return e.file.empty() ? dir : dir / e.file;
}

std::vector<std::string>
Controller::awaited_(const std::vector<std::string>& needs) const
{
  std::vector<std::string> out;
  for (const auto& id : needs) {
    const auto* e = _catalog.find(id);
    if (!e ||
        _store->info(*e).state == models::InstallState::Installed) {
      continue;
    }
    if (!downloading(id)) {
      return {};  // lacking, and not coming: nothing to wait for
    }
    out.push_back(id);
  }
  return out;
}

bool
Controller::waiting_(JobId job) const
{
  std::lock_guard lk(_downloads_mu);
  return _waiting.contains(job);
}

void
Controller::download_ended_(const std::string& model, bool ok, bool stopped)
{
  // A part landed: the folders that read it laid whole.
  if (ok) {
    fit_all_parts_();
  }
  std::vector<Waiting> go;
  std::vector<Waiting> fail;
  {
    std::lock_guard lk(_downloads_mu);
    _downloads.erase(model);
    for (auto it = _waiting.begin(); it != _waiting.end();) {
      Waiting& w = it->second;
      if (!w.awaits.contains(model)) {
        ++it;
        continue;
      }
      w.awaits.erase(model);
      if (!ok) {
        fail.push_back(std::move(w));
      } else if (w.awaits.empty()) {
        go.push_back(std::move(w));
      } else {
        ++it;
        continue;
      }
      it = _waiting.erase(it);
    }
  }
  const auto* e = _catalog.find(model);
  const std::string name = e ? e->name : model;
  const auto failed = [](Waiting& w, Code code, Json fields) {
    engine::JobEvent ev;
    ev.job = w.spec.id;
    ev.kind = engine::JobEventKind::Failed;
    ev.error = code;
    ev.text = jget<std::string>(fields, "message", "");
    ev.data = std::move(fields);
    w.sink(ev);
  };
  for (auto& w : fail) {
    VALTZ_LOG_INFO("build", "job {}: {} did not download", w.spec.id.str(),
                   name);
    failed(w, stopped ? Code::Cancelled : Code::NotFound,
           message_fields(stopped ? msg::kAwaitedDownloadStopped
                                  : msg::kAwaitedDownloadFailed,
                          {{"model", name}}));
  }
  // Here now: its models resolved as they are on disk, and into the
  // engine's queue.
  for (auto& w : go) {
    Json helpers = Json::object();
    Status st = resolve_build_(w.model, w.params, w.spec.model, helpers);
    if (!st.ok()) {
      failed(w, st.code(), message_fields(st.error()));
      continue;
    }
    w.spec.params.update(helpers);
    VALTZ_LOG_INFO("build", "job {}: {} downloaded, queued",
                   w.spec.id.str(), name);
    const JobId id = w.spec.id;
    engine::JobSink sink = w.sink;
    if (Status sub = _engine->submit(std::move(w.spec), sink); !sub.ok()) {
      engine::JobEvent ev;
      ev.job = id;
      ev.kind = engine::JobEventKind::Failed;
      ev.error = sub.code();
      ev.text = sub.error().message;
      sink(ev);
    }
  }
}

Result<JobId>
Controller::quantize_model(const std::string& model_id)
{
  const auto* e = _catalog.find(model_id);
  if (!e) {
    return make_error(Code::NotFound, msg::kUnknownModel,
                      {{"model", model_id}});
  }
  if (e->quantize_from.empty()) {
    return make_error(Code::InvalidArgument, msg::kNotQuantizable,
                      {{"model", e->name}});
  }
  if (models_moving_()) {
    return make_error(Code::Busy, msg::kModelsMoving);
  }
  const auto* src = _catalog.find(e->quantize_from);
  const auto si = src ? _store->info(*src) : models::InstallInfo{};
  if (!src || si.state != models::InstallState::Installed) {
    return make_error(Code::NotFound, msg::kQuantizeNeedsSource,
                      {{"source", src ? src->name : e->quantize_from},
                       {"model", e->name}});
  }
  if (_store->info(*e).state == models::InstallState::Installed) {
    return make_error(Code::AlreadyExists, std::format(
        "{} is already installed ({})", e->name,
        _store->info(*e).path().string()));
  }
  if (!_engine->supports(engine::kOpQuantizeModel)) {
    return make_error(Code::Unsupported, msg::kEngineCannotRun,
                      {{"operation",
                        std::string(engine::kOpQuantizeModel)}});
  }
  // Made beside where it goes, under a name the store does not read, and
  // moved in whole when it is done.
  const fs::path dest = _store->download_root() / e->hf_path;
  const fs::path staging =
      dest.parent_path() / std::format(".{}.quantizing",
                                       dest.filename().string());
  std::error_code ec;
  fs::remove_all(staging, ec);
  fs::create_directories(dest.parent_path(), ec);

  engine::JobSpec spec;
  spec.id = JobId::make();
  spec.op = std::string(engine::kOpQuantizeModel);
  spec.model.id = e->id;
  spec.model.dir = si.path();
  spec.params = {{"output", staging.string()},
                 {"bits", e->quantize_bits},
                 {"group_size", e->quantize_group}};

  JobRecord rec;
  rec.id = spec.id;
  rec.op = spec.op;
  rec.purpose = "quantize";
  rec.title = std::format("Quantize {}", e->name);
  rec.destination = dest.string();
  rec.created_ms = project::now_ms();
  _jobs.add(rec);
  post_("job.queued", spec.id, {{"title", rec.title}, {"op", rec.op},
                                {"purpose", rec.purpose},
                                {"model", e->id}});
  VALTZ_LOG_INFO("models", "quantizing {} from {} ({} bits, groups of {})"
                 " into {}", e->id, si.path().string(), e->quantize_bits,
                 e->quantize_group, dest.string());

  VALTZ_TRY(_engine->submit(std::move(spec),
                            [this, staging, dest](
                                const engine::JobEvent& ev) {
    std::error_code ec;
    switch (ev.kind) {
    case engine::JobEventKind::Started:
      _jobs.update(ev.job, [](JobRecord& r) { r.state = JobState::Running; });
      post_("job.started", ev.job, {{"engine", ev.text}});
      break;
    case engine::JobEventKind::Progress: {
      if (ev.progress >= 0) {
        _jobs.update(ev.job, [&](JobRecord& r) { r.progress = ev.progress; });
      }
      Json d = {{"progress", ev.progress}};
      if (ev.data.is_object()) {
        d.update(ev.data);
      }
      post_("job.progress", ev.job, d);
      break;
    }
    case engine::JobEventKind::Finished: {
      // In place, whole: what was there (a stopped one's) goes first.
      fs::remove_all(dest, ec);
      ec.clear();
      fs::rename(staging, dest, ec);
      _store->rescan();
      if (ec || !fs::is_directory(dest)) {
        const std::string why = ec ? ec.message()
                                   : std::string("nothing was written");
        VALTZ_LOG_ERROR("models", "quantized model not kept: {}", why);
        finish_job_(ev.job, JobState::Failed, why);
        post_("job.failed", ev.job, {{"code", "io"}, {"message", why}});
      } else {
        finish_job_(ev.job, JobState::Finished, dest.string());
        post_("job.finished", ev.job, {{"path", dest.string()}});
      }
      post_("models.changed", JobId{});
      break;
    }
    case engine::JobEventKind::Failed:
      fs::remove_all(staging, ec);
      finish_job_(ev.job, JobState::Failed, ev.text);
      post_("job.failed", ev.job, {{"code", to_str(ev.error)},
                                   {"message", ev.text}});
      break;
    case engine::JobEventKind::Cancelled:
      fs::remove_all(staging, ec);
      finish_job_(ev.job, JobState::Cancelled, "");
      post_("job.cancelled", ev.job);
      break;
    default:
      break;
    }
  }));
  return rec.id;
}

namespace {

// `p` inside `root` (or it).
bool
inside(const fs::path& p, const fs::path& root)
{
  const auto rel = p.lexically_normal().lexically_relative(
      root.lexically_normal());
  return !rel.empty() && *rel.begin() != "..";
}

// The passes a compressed copy is made in, as the engine takes them: a
// part's options, and at 4 bits its 4-bit ones over them.
Json
compress_parts(const models::ModelEntry& e, int bits)
{
  Json parts = Json::array();
  for (const auto& p : e.compress) {
    Json options = p.options;
    if (bits == 4) {
      options.update(p.options_4bit);
    }
    parts.push_back({{"target", p.target}, {"options", std::move(options)}});
  }
  return parts;
}

}

fs::path
Controller::compress_dest_(const fs::path& original, const std::string& id,
                           int bits) const
{
  const fs::path root = _store->own_root_of(original);
  return root.empty()
             ? _store->compressed_dir(id, bits)
             : root / "compressed" / std::format("{}-{}bit", id, bits);
}

models::CompressEstimate
Controller::compress_estimate_(const models::ModelEntry& e,
                               const fs::path& dir, int bits) const
{
  const std::string key = std::format("{}|{}", dir.string(), bits);
  {
    std::lock_guard lk(_downloads_mu);
    if (auto it = _compress_est.find(key); it != _compress_est.end()) {
      return it->second;
    }
  }
  const auto est = models::estimate_compressed(dir, e.compress, bits);
  std::lock_guard lk(_downloads_mu);
  _compress_est[key] = est;
  return est;
}

Result<JobId>
Controller::compress_model(const std::string& model_id, int bits,
                           bool keep_original)
{
  const auto* e = _catalog.find(model_id);
  if (!e) {
    return make_error(Code::NotFound, msg::kUnknownModel,
                      {{"model", model_id}});
  }
  if (e->compress.empty()) {
    return make_error(Code::InvalidArgument, msg::kNotCompressible,
                      {{"model", e->name}});
  }
  if (bits != 8 && bits != 4) {
    return make_error(Code::InvalidArgument, msg::kCompressBits);
  }
  // A width its engine runs (catalog `compress.bits`: MAGI-2-preview 8).
  if (std::ranges::find(e->compress_bits, bits) == e->compress_bits.end()) {
    std::string offered;
    for (const int b : e->compress_bits) {
      offered += (offered.empty() ? "" : " / ") + std::to_string(b);
    }
    return make_error(Code::InvalidArgument, msg::kCompressBitsFor,
                      {{"model", e->name}, {"bits", offered}});
  }
  if (models_moving_()) {
    return make_error(Code::Busy, msg::kModelsMoving);
  }
  {
    std::lock_guard lk(_downloads_mu);
    if (auto it = _compressing.find(e->id); it != _compressing.end()) {
      return it->second;
    }
  }
  const auto info = _store->info(*e);
  if (info.state != models::InstallState::Installed) {
    return make_error(Code::NotFound, msg::kModelNotInstalled,
                      {{"model", e->name}});
  }
  // A copy kept beside its original: one of the two kept first.
  if (const int b = std::max(info.compressed_bits, info.other_bits);
      b > 0 && !info.other_dir.empty()) {
    return make_error(Code::AlreadyExists, msg::kCompressedBesideOriginal,
                      {{"model", e->name}, {"bits", std::to_string(b)}});
  }
  if (info.compressed_bits > 0) {
    return make_error(Code::AlreadyExists, msg::kAlreadyCompressed,
                      {{"model", e->name},
                       {"bits", std::to_string(info.compressed_bits)}});
  }
  // Valtz's own download only: the copy replaces it, and a link's files
  // or vpipe's are not Valtz's to delete.
  if (info.linked || _store->own_root_of(info.dir).empty()) {
    return make_error(Code::InvalidArgument, msg::kCompressNotOurs,
                      {{"model", e->name}, {"path", info.dir.string()}});
  }
  if (!_engine->supports(engine::kOpQuantizeModel)) {
    return make_error(Code::Unsupported, msg::kEngineCannotRun,
                      {{"operation",
                        std::string(engine::kOpQuantizeModel)}});
  }
  // Both on disk while it runs: what the passes write (vpipe hard-links
  // the rest), and room to spare.
  const auto est = compress_estimate_(*e, info.dir, bits);
  constexpr std::uint64_t kSpare = 2'000'000'000ULL;
  std::error_code ec;
  const fs::path dest = compress_dest_(info.dir, e->id, bits);
  const auto space = fs::space(_store->own_root_of(info.dir), ec);
  if (!ec && space.available < est.written + kSpare) {
    return make_error(Code::Io, msg::kCompressNoRoom,
                      {{"model", e->name},
                       {"need", models::size_text(est.written + kSpare)},
                       {"free", models::size_text(space.available)}});
  }
  // Written beside where it goes, under a name the store does not read,
  // and moved in whole once it passed its check.
  const fs::path staging =
      dest.parent_path() / std::format(".{}.compressing",
                                       dest.filename().string());
  const std::size_t passes = e->compress.size();
  const auto clear = [staging, passes] {
    std::error_code ec;
    fs::remove_all(staging, ec);
    for (std::size_t i = 1; i <= passes; ++i) {
      fs::remove_all(std::format("{}.pass{}", staging.string(), i), ec);
    }
  };
  clear();
  fs::create_directories(dest.parent_path(), ec);

  engine::JobSpec spec;
  spec.id = JobId::make();
  spec.op = std::string(engine::kOpQuantizeModel);
  spec.model.id = e->id;
  fit_parts_(*e);
  spec.model.dir = info.dir;
  spec.params = {{"output", staging.string()},
                 {"bits", bits},
                 {"group_size", 64},
                 {"parts", compress_parts(*e, bits)}};

  JobRecord rec;
  rec.id = spec.id;
  rec.op = spec.op;
  rec.purpose = "compress";
  rec.title = std::format("Compress {} to {}-bit", e->name, bits);
  rec.destination = dest.string();
  rec.created_ms = project::now_ms();
  _jobs.add(rec);
  {
    std::lock_guard lk(_downloads_mu);
    _compressing[e->id] = spec.id;
  }
  post_("job.queued", spec.id, {{"title", rec.title}, {"op", rec.op},
                                {"purpose", rec.purpose},
                                {"model", e->id}, {"bits", bits},
                                {"keep_original", keep_original}});
  VALTZ_LOG_INFO("models", "compressing {} at {} to {} bits ({} parts) "
                 "into {}: about {} of {}{}", e->id, info.dir.string(),
                 bits, passes, dest.string(), models::size_text(est.total),
                 models::size_text(est.original),
                 keep_original ? ", the original kept" : "");

  const models::ModelEntry entry = *e;
  const fs::path original = info.dir;
  const auto ended = [this, id = e->id] {
    std::lock_guard lk(_downloads_mu);
    _compressing.erase(id);
  };
  Status submitted = _engine->submit(
      std::move(spec), [this, entry, bits, staging, original, clear,
                        ended, keep_original](const engine::JobEvent& ev) {
    switch (ev.kind) {
    case engine::JobEventKind::Started:
      _jobs.update(ev.job, [](JobRecord& r) { r.state = JobState::Running; });
      post_("job.started", ev.job, {{"engine", ev.text}});
      break;
    case engine::JobEventKind::Progress: {
      if (ev.progress >= 0) {
        _jobs.update(ev.job, [&](JobRecord& r) { r.progress = ev.progress; });
      }
      Json d = {{"progress", ev.progress}};
      if (ev.data.is_object()) {
        d.update(ev.data);
      }
      post_("job.progress", ev.job, d);
      break;
    }
    case engine::JobEventKind::Finished: {
      std::uint64_t freed = 0;
      const std::string why = compress_finished_(
          entry, bits, staging, original, keep_original, &freed);
      clear();
      ended();
      if (!why.empty()) {
        finish_job_(ev.job, JobState::Failed, why);
        Json d = message_fields(msg::kCompressBadCopy,
                                {{"model", entry.name}, {"why", why}});
        d["code"] = "io";
        post_("job.failed", ev.job, d);
      } else {
        const fs::path dest = compress_dest_(original, entry.id, bits);
        finish_job_(ev.job, JobState::Finished, dest.string());
        post_("job.finished", ev.job,
              {{"path", dest.string()}, {"model", entry.id},
               {"bits", bits}, {"freed", freed},
               {"kept_original", keep_original}});
      }
      post_("models.changed", JobId{}, {{"model", entry.id}});
      break;
    }
    case engine::JobEventKind::Failed:
      clear();
      ended();
      finish_job_(ev.job, JobState::Failed, ev.text);
      post_("job.failed", ev.job, {{"code", to_str(ev.error)},
                                   {"message", ev.text}});
      break;
    case engine::JobEventKind::Cancelled:
      clear();
      ended();
      finish_job_(ev.job, JobState::Cancelled, "");
      post_("job.cancelled", ev.job);
      break;
    default:
      break;
    }
  });
  if (!submitted.ok()) {
    clear();
    ended();
    finish_job_(rec.id, JobState::Failed, submitted.error().message);
    return submitted.error();
  }
  return rec.id;
}

std::string
Controller::compress_finished_(const models::ModelEntry& e, int bits,
                               const fs::path& staging,
                               const fs::path& original,
                               bool keep_original, std::uint64_t* freed)
{
  std::error_code ec;
  // The copy checked as a link is: the same model, whole. Until it is,
  // the download stays.
  const models::ModelCheck check = models::check_model(e, staging,
                                                       &_catalog);
  if (!check.usable || check.path != staging.lexically_normal()) {
    const std::string why = check.usable
        ? std::string("the copy was not where it was written")
        : jget<std::string>(check.error(), "message", "");
    VALTZ_LOG_ERROR("models", "compressed {} not kept: {}", e.id, why);
    return why;
  }
  const auto est = compress_estimate_(e, original, bits);
  {
    std::ofstream out(staging / models::ModelStore::kCompressedMarker);
    out << to_text({{"model", e.id},
                    {"bits", bits},
                    {"group_size", 64},
                    {"parts", compress_parts(e, bits)},
                    {"from", original.string()},
                    {"original_bytes", est.original},
                    {"original_kept", keep_original},
                    {"in_use", true},
                    {"made", project::now_ms()}}, 2) << "\n";
    if (!out) {
      return "its mark could not be written";
    }
  }
  const fs::path dest = compress_dest_(original, e.id, bits);
  fs::remove_all(dest, ec);
  ec.clear();
  fs::rename(staging, dest, ec);
  if (ec) {
    return ec.message();
  }
  _store->rescan();
  const auto now = _store->info(e);
  if (now.compressed_bits != bits) {
    fs::remove_all(dest, ec);
    _store->rescan();
    return "the copy is not where the model is looked for";
  }
  // Kept, to be tried first: both on disk until one is kept
  // (keep_compressed).
  if (keep_original) {
    VALTZ_LOG_INFO("models", "{} compressed to {} bits: {} at {}, its "
                   "download kept at {}", e.id, bits,
                   models::size_text(now.bytes), dest.string(),
                   original.string());
    return "";
  }
  std::string kept_for;
  if (delete_original_(e, original, &kept_for)) {
    const std::uint64_t before = est.original;
    *freed = before > now.bytes ? before - now.bytes : 0;
  }
  _store->rescan();
  {
    std::lock_guard lk(_downloads_mu);
    _compress_est.clear();
  }
  VALTZ_LOG_INFO("models", "{} compressed to {} bits: {} at {}, {} freed",
                 e.id, bits, models::size_text(now.bytes), dest.string(),
                 models::size_text(*freed));
  return "";
}

bool
Controller::delete_original_(const models::ModelEntry& e,
                             const fs::path& original,
                             std::string* kept_for)
{
  for (const auto& o : _catalog.models()) {
    if (o.id == e.id) {
      continue;
    }
    const auto oi = _store->info(o);
    if (oi.state != models::InstallState::Missing &&
        (inside(oi.dir, original) || inside(original, oi.dir))) {
      VALTZ_LOG_INFO("models", "{}'s download kept: {} is in it", e.id,
                     o.id);
      *kept_for = o.name;
      return false;
    }
  }
  std::error_code ec;
  fs::remove_all(original, ec);
  if (ec) {
    VALTZ_LOG_ERROR("models", "{}'s download not deleted: {}", e.id,
                    ec.message());
    return false;
  }
  // Its folders left empty, up to the models folder it is in.
  const fs::path root = _store->own_root_of(original);
  for (fs::path up = original.parent_path();
       inside(up, root) && up != root && fs::is_empty(up, ec);
       up = up.parent_path()) {
    fs::remove(up, ec);
  }
  return true;
}

namespace {

// A compressed copy's mark with `fields` laid over it.
bool
remark_copy(const fs::path& dir, const Json& fields)
{
  const fs::path f = dir / models::ModelStore::kCompressedMarker;
  Json m;
  {
    std::ifstream in(f);
    m = in ? Json::parse(in, nullptr, false) : Json();
  }
  if (!m.is_object()) {
    return false;
  }
  m.update(fields);
  const fs::path tmp = f.string() + ".new";
  {
    std::ofstream out(tmp);
    out << to_text(m, 2) << "\n";
    if (!out) {
      return false;
    }
  }
  std::error_code ec;
  fs::rename(tmp, f, ec);
  return !ec;
}

}

Status
Controller::use_compressed(const std::string& model_id, bool compressed)
{
  const auto* e = _catalog.find(model_id);
  if (!e) {
    return make_error(Code::NotFound, msg::kUnknownModel,
                      {{"model", model_id}});
  }
  const auto info = _store->info(*e);
  if (info.other_dir.empty()) {
    return make_error(Code::InvalidArgument, msg::kNotBothKept,
                      {{"model", e->name}});
  }
  // In use already as asked.
  if ((info.compressed_bits > 0) == compressed) {
    return {};
  }
  const fs::path copy = compressed ? info.other_dir : info.dir;
  if (!remark_copy(copy, {{"in_use", compressed}})) {
    return make_error(Code::Io, msg::kCompressBadCopy,
                      {{"model", e->name},
                       {"why", "its mark could not be written"}});
  }
  _store->rescan();
  VALTZ_LOG_INFO("models", "{}: its {} in use", e->id,
                 compressed ? "compressed copy" : "original");
  post_("models.changed", JobId{}, {{"model", e->id}});
  return {};
}

Result<std::uint64_t>
Controller::keep_compressed(const std::string& model_id, bool compressed)
{
  const auto* e = _catalog.find(model_id);
  if (!e) {
    return make_error(Code::NotFound, msg::kUnknownModel,
                      {{"model", model_id}});
  }
  const auto info = _store->info(*e);
  if (info.other_dir.empty()) {
    return make_error(Code::InvalidArgument, msg::kNotBothKept,
                      {{"model", e->name}});
  }
  // A job reading its files -- or about to -- keeps them.
  if (busy_here_()) {
    return make_error(Code::Busy, msg::kWeightsBusy, {{"model", e->name}});
  }
  const bool copy_in_use = info.compressed_bits > 0;
  const fs::path copy = copy_in_use ? info.dir : info.other_dir;
  const fs::path original = copy_in_use ? info.other_dir : info.dir;
  const std::uint64_t copy_bytes =
      copy_in_use ? info.bytes : info.other_bytes;
  const std::uint64_t original_bytes =
      copy_in_use ? info.other_bytes : info.bytes;
  std::uint64_t freed = 0;
  if (compressed) {
    // In use, and its original's place taken, as a compress that does
    // not keep it leaves them.
    if (!remark_copy(copy, {{"in_use", true}, {"original_kept", false}})) {
      return make_error(Code::Io, msg::kCompressBadCopy,
                        {{"model", e->name},
                         {"why", "its mark could not be written"}});
    }
    std::string kept_for;
    if (!delete_original_(*e, original, &kept_for)) {
      _store->rescan();
      post_("models.changed", JobId{}, {{"model", e->id}});
      return make_error(Code::Busy, msg::kOriginalShared,
                        {{"model", e->name}, {"other", kept_for}});
    }
    freed = original_bytes;
  } else {
    std::error_code ec;
    fs::remove_all(copy, ec);
    if (ec) {
      return make_error(Code::Io, msg::kCompressBadCopy,
                        {{"model", e->name}, {"why", ec.message()}});
    }
    // The compressed folder too, once nothing else is in it.
    fs::remove(copy.parent_path(), ec);
    freed = copy_bytes;
  }
  _store->rescan();
  {
    std::lock_guard lk(_downloads_mu);
    _compress_est.clear();
  }
  VALTZ_LOG_INFO("models", "{}: its {} kept, {} freed", e->id,
                 compressed ? "compressed copy" : "original",
                 models::size_text(freed));
  post_("models.changed", JobId{}, {{"model", e->id}});
  return freed;
}

void
Controller::fit_parts_(const models::ModelEntry& e) const
{
  if (e.shares.empty()) {
    return;
  }
  const auto info = _store->info(e);
  if (info.state != models::InstallState::Installed || info.linked ||
      info.compressed_bits > 0 || info.dir.empty()) {
    return;
  }
  const fs::path own = _store->own_root_of(info.dir);
  if (own.empty()) {
    return;
  }
  for (const auto& sh : e.shares) {
    const fs::path here = info.dir / sh.path;
    std::error_code ec;
    // Its own copy there (a whole download), or a link that leads to one.
    if (fs::exists(here, ec)) {
      continue;
    }
    const models::ModelEntry* m = _catalog.find(sh.model);
    if (m == nullptr) {
      continue;
    }
    const auto mi = _store->info(*m);
    if (mi.state != models::InstallState::Installed ||
        mi.compressed_bits > 0 || mi.dir.empty()) {
      continue;
    }
    const fs::path to = (sh.at.empty() ? mi.dir : mi.dir / sh.at)
                            .lexically_normal();
    if (to == here.lexically_normal() || !fs::is_directory(to, ec)) {
      continue;
    }
    // A link left leading nowhere (its part moved or deleted): laid again.
    if (fs::is_symlink(here, ec)) {
      fs::remove(here, ec);
    }
    // Relative where both are in one models folder, so that folder moved
    // whole keeps them.
    const fs::path target = _store->own_root_of(to) == own
                                ? to.lexically_relative(here.parent_path())
                                : to;
    fs::create_directory_symlink(target, here, ec);
    if (ec) {
      VALTZ_LOG_ERROR("models", "{}: {} not laid to {}: {}", e.id,
                      here.string(), target.string(), ec.message());
    } else {
      VALTZ_LOG_INFO("models", "{}: {} laid from {}'s {}", e.id,
                     here.string(), m->id, to.string());
    }
  }
}

fs::path
Controller::find_part_(const models::ModelEntry& e, const fs::path& dir,
                       const models::InstallInfo* inst,
                       const models::ModelEntry::Share& sh) const
{
  std::error_code ec;
  // (0) A file of it linked apart: the person's choice (ComfyUI's).
  if (inst != nullptr) {
    if (const fs::path f = inst->part(sh.path); !f.empty()) {
      return f;
    }
  }
  // (1) In the model's folder: a whole download's, or a link laid there
  // -- or as the engine reads it from another layout of it there.
  if (!dir.empty()) {
    if (fs::exists(dir / sh.path, ec)) {
      return dir / sh.path;
    }
    for (const auto& a : sh.also) {
      if (fs::exists(dir / a, ec)) {
        return dir / a;
      }
    }
  }
  const models::ModelEntry* m = _catalog.find(sh.model);
  if (m == nullptr) {
    return {};
  }
  // (2) Where the part's own download is.
  const auto mi = _store->info(*m);
  if (mi.state == models::InstallState::Installed &&
      mi.compressed_bits == 0 && !mi.dir.empty()) {
    const fs::path to = sh.at.empty() ? mi.dir : mi.dir / sh.at;
    if (fs::is_directory(to, ec)) {
      return to;
    }
  }
  // (3) None: beside the model's folder -- its repo's folder, a
  // partition next to it (MiniMax-H3/FL2VA/video_vae for its Ref2VA) --
  // where the part's own check finds it.
  if (dir.empty() || !dir.has_parent_path()) {
    return {};
  }
  const fs::path up = dir.parent_path();
  if (models::part_folder_is(*m, sh.at, up / sh.path)) {
    return up / sh.path;
  }
  std::vector<fs::path> beside;
  for (const auto& d : fs::directory_iterator(up, ec)) {
    if (d.is_directory(ec) && d.path() != dir &&
        !d.path().filename().string().starts_with(".")) {
      beside.push_back(d.path());
    }
  }
  std::ranges::sort(beside);
  for (const auto& b : beside) {
    if (models::part_folder_is(*m, sh.at, b / sh.path)) {
      return b / sh.path;
    }
  }
  return {};
}

Status
Controller::parts_apart_(const models::ModelEntry& e,
                         const models::InstallInfo& inst,
                         engine::ModelRef& ref) const
{
  // A compressed copy's layout is the quantizer's, whole.
  if (e.shares.empty() || inst.compressed_bits > 0) {
    return ok_status();
  }
  for (const auto& sh : e.shares) {
    const fs::path at = find_part_(e, inst.dir, &inst, sh);
    const models::ModelEntry* part = _catalog.find(sh.model);
    const std::string name = part ? part->name : sh.model;
    if (at.empty()) {
      return make_error(Code::NotFound, msg::kModelPartMissing,
                        {{"model", e.name}, {"part", name}});
    }
    // In its folder: the engine finds it there itself.
    if (path_within(at, inst.dir)) {
      continue;
    }
    if (!_engine->reads_parts_apart()) {
      return make_error(Code::Unsupported, msg::kModelPartsNeedEngine,
                        {{"model", e.name}, {"part", name},
                         {"path", at.string()}});
    }
    ref.parts.emplace(sh.path, at);
  }
  if (!ref.parts.empty()) {
    ref.parts_for.push_back(ref.dir);
  }
  return ok_status();
}

void
Controller::fit_frame_(const models::ModelEntry& e) const
{
  if (e.frame.empty()) {
    return;
  }
  const auto info = _store->info(e);
  // Downloaded over a frame laid before: whole now, its marker stale.
  if (info.state == models::InstallState::Installed && !info.frame_laid &&
      !info.dir.empty()) {
    std::error_code ec;
    if (fs::remove(info.dir / models::ModelStore::kFrameMarker, ec)) {
      VALTZ_LOG_INFO("models", "{}: downloaded over its frame in {}",
                     e.id, info.dir.string());
    }
    return;
  }
  // Missing -- or its own folder holding only files of no weight (its
  // tokenizer, downloaded alone into it).
  if (info.linked || (info.state != models::InstallState::Missing &&
                       !(info.state == models::InstallState::Partial &&
                         info.configs_only))) {
    return;
  }
  // Its own download queued or under way: it brings the real files, and
  // a frame laid first would be fetched over, its marker left behind.
  if (downloading(e.id)) {
    return;
  }
  std::error_code ec;
  for (const auto& r : _store->owned_roots()) {
    if (fs::exists(models::ModelStore::download_mark(r, e), ec)) {
      return;
    }
  }
  if (e.hf_path.empty()) {
    return;
  }
  // Where its tokenizer and processor come from: the model it is laid
  // from (catalog `from`: MiniMax H3's text encoder, its files at its
  // top) -- else, its parts linked apart (ComfyUI files), a model that
  // carries them in folders (`or_from`: the tokenizer downloaded alone)
  // or the ComfyUI folder's own `tokenizer/` (vpipe's fetch of Comfy-
  // Org's repo lays one).
  const Json copy = jget(e.frame, "copy", Json::object());
  struct Source {
    fs::path dir;
    bool     nested = false;  // <dir>/<folder>/<file>, else <dir>/<file>
  };
  std::optional<Source> src;
  fs::path own;
  if (const models::ModelEntry* from =
          _catalog.find(jget<std::string>(e.frame, "from", ""))) {
    const auto fi = _store->info(*from);
    // All of it or none: a frame missing its tokenizer would be refused
    // by the engine at a job's launch.
    bool all = fi.state == models::InstallState::Installed &&
               fi.compressed_bits == 0 && !fi.dir.empty();
    for (const auto& [folder, files] : copy.items()) {
      for (const auto& name : files) {
        all = all && (!name.is_string() ||
                      fs::is_regular_file(fi.dir / name.get<std::string>(),
                                          ec));
      }
    }
    if (all) {
      src = Source{fi.dir, false};
      // Beside it, in a folder of Valtz's own -- where a download of it
      // lands; its parts then laid relative.
      own = _store->own_root_of(fi.dir);
    }
  }
  if (!src && !info.parts.empty()) {
    const auto tokenized = [&](const fs::path& d) {
      return fs::is_regular_file(d / "tokenizer" / "tokenizer.json", ec);
    };
    for (const auto& id :
         jget(e.frame, "or_from", std::vector<std::string>{})) {
      const models::ModelEntry* m = _catalog.find(id);
      const auto mi = m ? _store->info(*m) : models::InstallInfo{};
      if (mi.state == models::InstallState::Installed &&
          tokenized(mi.dir)) {
        src = Source{mi.dir, true};
        break;
      }
    }
    // The ComfyUI folder: the one its DiT's role folder is in.
    for (const auto& [part, l] : info.parts) {
      for (fs::path d = l.file.parent_path(); !src && d.has_parent_path() &&
                                              d != d.parent_path();
           d = d.parent_path()) {
        if (d.filename() == "diffusion_models" ||
            d.filename() == "text_encoders" || d.filename() == "vae") {
          if (tokenized(d.parent_path())) {
            src = Source{d.parent_path(), true};
          }
          break;
        }
      }
    }
  }
  if (!src) {
    return;
  }
  // (Else -- it is linked from elsewhere -- the models folder.)
  if (own.empty()) {
    own = _store->download_root();
  }
  const fs::path dir = own / e.hf_path / e.subdir;
  fs::create_directories(dir, ec);
  // (Bound first: a range-for over a temporary's items() dangles.)
  const Json files = jget(e.frame, "files", Json::object());
  for (const auto& [path, content] : files.items()) {
    const fs::path f = dir / path;
    fs::create_directories(f.parent_path(), ec);
    std::ofstream out(f, std::ios::binary | std::ios::trunc);
    out << to_text(content, 2);
  }
  // COPIED, not linked: a download over the frame writes these places,
  // which must not lead into the model they came from. A folder's
  // source: what it holds of them (vpipe reads tokenizer.json alone).
  for (const auto& [folder, names] : copy.items()) {
    fs::create_directories(dir / folder, ec);
    for (const auto& name : names) {
      if (!name.is_string()) {
        continue;
      }
      const fs::path from = src->nested
          ? src->dir / folder / name.get<std::string>()
          : src->dir / name.get<std::string>();
      const fs::path to = dir / folder / name.get<std::string>();
      if (!fs::is_regular_file(from, ec) ||
          (fs::exists(to, ec) && fs::equivalent(from, to, ec))) {
        continue;
      }
      fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
      if (ec) {
        VALTZ_LOG_ERROR("models", "{}'s frame: {} not copied: {}", e.id,
                        from.string(), ec.message());
      }
    }
  }
  std::ofstream(dir / models::ModelStore::kFrameMarker) << e.id << "\n";
  _store->rescan();
  VALTZ_LOG_INFO("models", "{}: its frame laid in {} (no weights: a DiT "
                 "given apart runs it)", e.id, dir.string());
}

void
Controller::fit_all_parts_() const
{
  // Frames first: their parts are then laid in them as any.
  for (const auto& e : _catalog.models()) {
    fit_frame_(e);
  }
  for (const auto& e : _catalog.models()) {
    fit_parts_(e);
  }
}

std::uint64_t
Controller::discard_download_(const models::ModelEntry& e)
{
  // Its download's mark, wherever it began: nothing of it under way now.
  if (!e.hf_path.empty()) {
    for (const auto& root : _store->owned_roots()) {
      std::error_code ec;
      fs::remove(models::ModelStore::download_mark(root, e), ec);
    }
    _store->rescan();
  }
  // A member's compressed copy part way (DESIGN §8b): its folder, never
  // marked -- a marked one is a copy whole, kept.
  for (const int bits : {8, 4}) {
    std::error_code ec;
    const fs::path d = _store->compressed_dir(e.id, bits);
    if (fs::is_directory(d, ec) &&
        !fs::exists(d / models::ModelStore::kCompressedMarker, ec)) {
      fs::remove_all(d, ec);
      VALTZ_LOG_INFO("models", "{}'s {}-bit copy part way deleted: {}",
                     e.id, bits, d.string());
    }
  }
  const fs::path root = download_base_(e).lexically_normal();
  const fs::path repo = (root / e.hf_path).lexically_normal();
  // Never the models folder itself, nor anything outside it: a link's
  // files and vpipe's folders are not a download of Valtz's.
  if (e.hf_path.empty() || repo == root || !inside(repo, root)) {
    return 0;
  }
  fs::path own = repo;
  if (!e.subdir.empty()) {
    own = (own / e.subdir).lexically_normal();
  }
  const fs::path file = e.file.empty() ? fs::path() : own / e.file;
  const fs::path mine = file.empty() ? own : file;
  std::error_code ec;
  // Another model in `dir` (or `dir` in its place): its download going
  // there, or -- `files` -- its files there. One of the very same place
  // (an extension's model framed from the same weights) is this one.
  const auto taken = [&](const fs::path& dir, bool files) {
    for (const auto& o : _catalog.models()) {
      if (o.id == e.id || o.hf_path.empty()) {
        continue;
      }
      for (const fs::path& place : models::places_in(o, root)) {
        if (!inside(place, dir) && !inside(dir, place)) {
          continue;
        }
        if (downloading(o.id)) {
          return true;
        }
        fs::path part = place;
        part += ".part";
        // A link there is one laid to another model's files
        // (fit_parts_), never its own.
        if (files && place != mine && !fs::is_symlink(place, ec) &&
            (fs::exists(place, ec) || fs::exists(part, ec))) {
          return true;
        }
      }
    }
    return false;
  };
  // Installed there already, and fetched over itself: only what the
  // fetch had not finished goes.
  const auto info = _store->info(e);
  const bool whole = info.state == models::InstallState::Installed &&
                     (inside(info.dir, repo) || inside(repo, info.dir));
  std::uint64_t freed = 0;
  const auto drop = [&](const fs::path& p) {
    if (!fs::exists(fs::symlink_status(p, ec))) {
      return;
    }
    const std::uint64_t n = folder_bytes(p);
    fs::remove_all(p, ec);
    if (ec) {
      VALTZ_LOG_ERROR("models", "{} not deleted: {}", p.string(),
                      ec.message());
    } else {
      freed += n;
    }
  };
  std::string what;
  if (!whole && !taken(repo, true)) {
    what = repo.string();
    drop(repo);
    // Its folders left empty, up to the models folder.
    for (fs::path up = repo.parent_path();
         inside(up, root) && up != root && fs::is_empty(up, ec);
         up = up.parent_path()) {
      fs::remove(up, ec);
    }
  } else if (!file.empty()) {
    what = file.string();
    fs::path part = file;
    part += ".part";
    drop(part);
    if (!whole) {
      drop(file);
    }
  } else if (!e.only.empty()) {
    // A folder it shares (catalog `only`): its own paths in it, those not
    // whole already, and the links laid in it for its parts (fit_parts_).
    for (const auto& o : e.only) {
      const fs::path p = (own / o).lexically_normal();
      if (!whole && !fs::is_symlink(p, ec) && !taken(p, true)) {
        what += (what.empty() ? "" : ", ") + p.string();
        drop(p);
      }
    }
    if (!whole) {
      for (const auto& sh : e.shares) {
        if (fs::is_symlink(own / sh.path, ec)) {
          fs::remove(own / sh.path, ec);
        }
      }
      if (fs::is_directory(own, ec) && fs::is_empty(own, ec)) {
        fs::remove(own, ec);
      }
    }
  } else if (!whole && own != repo && !taken(own, true)) {
    what = own.string();
    drop(own);
  } else if (!taken(own, false)) {
    // Only its partial files: the whole ones may be another's too.
    what = "the partial files in " + own.string();
    std::vector<fs::path> parts;
    for (auto it = fs::recursive_directory_iterator(
             own, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (ec) {
        break;
      }
      if (it->path().extension() == ".part") {
        parts.push_back(it->path());
      }
    }
    for (const auto& p : parts) {
      drop(p);
    }
  }
  VALTZ_LOG_INFO("models", "{}'s download deleted: {} ({} freed)", e.id,
                 what.empty() ? std::string("nothing") : what,
                 models::size_text(freed));
  return freed;
}

// ---- projects ---------------------------------------------------------

namespace {

// Where working copies live: the app's support folder, apart from the
// managed cache (which evicts).
fs::path
working_copies(const AppPaths& paths)
{
  return paths.support / "projects";
}

// The history may hold media past this: min(4 GB, 5 % of the volume's
// free space).
std::uint64_t
history_budget(const fs::path& where)
{
  std::error_code ec;
  const auto space = fs::space(where, ec);
  const std::uint64_t four = std::uint64_t{4} << 30;
  return ec ? four
            : std::min<std::uint64_t>(four, space.available / 20);
}

}

Result<ProjectId>
Controller::adopt_(std::unique_ptr<project::Workspace> ws,
                   const project::WorkspaceReport& report)
{
  project::Workspace* w = ws.get();
  const ProjectId id = w->project().id();
  Json data = {{"project", id}, {"name", w->project().name()},
               {"path", w->package() ? w->package()->string()
                                     : w->dir().string()},
               {"untitled", w->untitled()},
               {"recovered", report.recovered},
               {"legacy", report.legacy},
               {"migrated", report.migrated}};
  // The extensions the save holds data of that are not here: opened all
  // the same, their parts passed over (DESIGN §5b).
  Json missing = Json::array();
  for (const auto& e : report.extensions) {
    const auto eid = jget<std::string>(e, "id", "");
    const bool here = std::ranges::any_of(
        _extensions,
        [&](const ext::Extension& x) { return x.id == eid && x.admitted(); });
    if (!eid.empty() && !here) {
      missing.push_back(e);
    }
  }
  data["missing_extensions"] = std::move(missing);
  // The files it uses that are not there: opened all the same, to be
  // looked at -- drawn without them -- not changed (write_guard_).
  Json lacking = missing_media_json_(w->project());
  if (!lacking.empty()) {
    VALTZ_LOG_WARN("project", "{} of its files are missing (first: {}): "
                   "open to be looked at, not changed", lacking.size(),
                   jget<std::string>(lacking[0], "path", ""));
  }
  data["missing_media"] = lacking;
  w->undo().on_change([this, id] { post_state_(id); });
  // An agent at work on it: the person's writes refused (agent_hold_).
  w->project().env().set_guard(
      [this, id, w] { return write_guard_(id, *w); });
  {
    std::lock_guard lk(_projects_mu);
    _projects[id] = OpenProject{std::move(ws), false, data,
                                std::move(lacking)};
  }
  post_("project.opened", JobId{}, data);
  post_state_(id);
  return id;
}

Result<ProjectId>
Controller::create_project(const fs::path& package, std::string name)
{
  VALTZ_ASSIGN(auto ws, project::Workspace::create(
                            package, std::move(name),
                            working_copies(_paths)));
  return adopt_(std::move(ws), {});
}

Result<ProjectId>
Controller::create_untitled(const fs::path& dir, std::string name)
{
  VALTZ_ASSIGN(auto ws, project::Workspace::create_untitled(
                            dir, std::move(name)));
  return adopt_(std::move(ws), {});
}

Result<ProjectId>
Controller::open_project(const fs::path& package)
{
  {
    // One working copy per package in a process.
    std::lock_guard lk(_projects_mu);
    for (const auto& [id, op] : _projects) {
      std::error_code ec;
      if (op.ws->package() &&
          fs::equivalent(*op.ws->package(), package, ec)) {
        return id;
      }
    }
  }
  project::WorkspaceReport report;
  VALTZ_ASSIGN(auto ws, project::Workspace::open(
                            package, working_copies(_paths), &report));
  {
    // The same project as one open -- the original a Save As left, a
    // package copied in the Finder -- opened beside it as a project of
    // its own: an id of its own, which its next save keeps. (They were
    // refused as one project; Save As then read as never letting go of
    // the file it was saved from.)
    std::lock_guard lk(_projects_mu);
    if (_projects.contains(ws->project().id())) {
      const ProjectId was = ws->project().id();
      if (Status st = ws->project().set_id(ProjectId::make()); !st.ok()) {
        (void)ws->close(false);
        return st.error();
      }
      VALTZ_LOG_INFO("project", "{} holds the id of a project open ({}): "
                     "opened as {}", package.string(), was.str(),
                     ws->project().id().str());
    }
  }
  VALTZ_ASSIGN(const ProjectId id, adopt_(std::move(ws), report));
  // Originals on other drives may have moved, changed or gone offline
  // since the project was last open.
  auto r = refresh_links(id);
  (void)r;
  return id;
}

project::Workspace*
Controller::workspace_(ProjectId id) const
{
  std::lock_guard lk(_projects_mu);
  auto it = _projects.find(id);
  return it == _projects.end() ? nullptr : it->second.ws.get();
}

project::UndoLog::Scope
Controller::command_(ProjectId pid, std::string kind, AssetId asset,
                     std::string layer, Json args)
{
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return {};
  }
  return w->undo().command(std::move(kind), std::move(args),
                           asset.is_nil() ? "" : asset.str(),
                           std::move(layer));
}

namespace {

// The core's own writes on this thread (Controller::CoreWrites).
thread_local int t_core_writes = 0;

}  // namespace

Controller::CoreWrites::CoreWrites() { ++t_core_writes; }
Controller::CoreWrites::~CoreWrites() { --t_core_writes; }

void
Controller::agent_hold_(ProjectId pid, const std::string& session,
                        bool held)
{
  bool changed = false;
  {
    std::lock_guard lk(_agent_holds_mu);
    auto& sessions = _agent_holds[pid];
    const bool was = !sessions.empty();
    if (held) {
      sessions.insert(session);
    } else {
      sessions.erase(session);
    }
    changed = was != !sessions.empty();
    if (sessions.empty()) {
      _agent_holds.erase(pid);
    }
  }
  // The app's read-only state follows project.changed's "agent".
  if (changed) {
    post_state_(pid);
  }
}

bool
Controller::agent_holds_(ProjectId pid) const
{
  std::lock_guard lk(_agent_holds_mu);
  auto it = _agent_holds.find(pid);
  return it != _agent_holds.end() && !it->second.empty();
}

Status
Controller::write_guard_(ProjectId pid, project::Workspace& w) const
{
  // The core's own, or in no command (a view, the playhead, the guides).
  if (t_core_writes > 0 || w.undo().recording() == 0) {
    return ok_status();
  }
  if (agent_holds_(pid)) {
    return make_error(Code::Busy, msg::kAgentAtWork);
  }
  // Files it uses are missing: looked at, not changed.
  if (const std::size_t n = missing_count_(pid); n > 0) {
    return make_error(Code::NotFound, msg::kProjectMissingMedia,
                      {{"count", std::to_string(n)}});
  }
  // Its file locked: looked at, not changed (the app asks to unlock it).
  if (w.package() && finder_locked(*w.package())) {
    return make_error(Code::Busy, msg::kProjectLocked,
                      {{"name", w.project().name()}});
  }
  return ok_status();
}

Json
Controller::missing_media_json_(const project::Project& p)
{
  Json out = Json::array();
  auto list = p.missing_media();
  if (!list.ok()) {
    VALTZ_LOG_WARN("project", "its media not looked for: {}",
                   list.error().message);
    return out;
  }
  for (const auto& m : *list) {
    out.push_back({{"asset", m.id.str()}, {"name", m.name},
                   {"path", m.path.string()}, {"how", m.how}});
  }
  return out;
}

void
Controller::recheck_missing_(ProjectId pid)
{
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return;
  }
  Json now = missing_media_json_(w->project());
  bool changed = false;
  {
    std::lock_guard lk(_projects_mu);
    if (auto it = _projects.find(pid); it != _projects.end()) {
      changed = it->second.missing != now;
      it->second.missing = std::move(now);
    }
  }
  if (changed) {
    VALTZ_LOG_INFO("project", "its missing files read again: {} missing",
                   missing_count_(pid));
    post_("assets.changed", JobId{}, {{"project", pid},
                                      {"reason", "missing-media"}});
    post_state_(pid);
  }
}

std::size_t
Controller::missing_count_(ProjectId pid) const
{
  std::lock_guard lk(_projects_mu);
  auto it = _projects.find(pid);
  return it == _projects.end() ? 0 : it->second.missing.size();
}

project::UndoLog::Scope
Controller::join_(ProjectId pid, JobId job)
{
  project::Workspace* w = workspace_(pid);
  std::uint64_t seq = 0;
  {
    std::lock_guard lk(_job_commands_mu);
    if (auto it = _job_commands.find(job); it != _job_commands.end()) {
      seq = it->second;
    }
  }
  if (!w || seq == 0) {
    return command_(pid, "generate");
  }
  auto s = w->undo().join(seq);
  {
    // Joined elsewhere (a command of its own), later joins follow it.
    std::lock_guard lk(_job_commands_mu);
    _job_commands[job] = s.seq();
  }
  return s;
}

Json
Controller::extensions_used_(const project::Project& p) const
{
  Json out = Json::array();
  std::set<std::string> seen;
  auto assets = p.assets();
  if (!assets.ok()) {
    return out;
  }
  for (const auto& a : *assets) {
    if (a.recipe.is_nil()) {
      continue;
    }
    auto r = p.recipe(a.recipe);
    if (!r.ok()) {
      continue;
    }
    const auto* m = _catalog.find(r->model);
    if (!m || m->origin.empty() || !seen.insert(m->origin).second) {
      continue;
    }
    Json e = {{"id", m->origin}, {"version", m->origin_version}};
    for (const auto& x : _extensions) {
      if (x.id == m->origin) {
        e["name"] = x.name;
      }
    }
    out.push_back(std::move(e));
  }
  return out;
}

bool
Controller::project_busy_(ProjectId pid) const
{
  for (const auto& j : _jobs.list()) {
    if (j.project == pid && (j.state == JobState::Queued ||
                             j.state == JobState::Running)) {
      return true;
    }
  }
  return false;
}

Json
Controller::project_state(ProjectId pid) const
{
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return Json::object();
  }
  auto brief = [](const std::optional<project::UndoCommand>& c) -> Json {
    if (!c) {
      return nullptr;
    }
    return {{"kind", c->kind}, {"args", c->args}, {"asset", c->asset}};
  };
  return {{"project", pid},
          {"dirty", w->dirty()},
          {"untitled", w->untitled()},
          {"package", w->package() ? w->package()->string() : ""},
          {"name", w->project().name()},
          // Its file locked (the Finder's): read-only to the person.
          {"locked", w->package() && finder_locked(*w->package())},
          // Saved by itself as the title panel says ("off" untitled).
          {"autosave", project_autosave(pid)},
          {"busy", project_busy_(pid)},
          // An agent at work on it: read-only to the person.
          {"agent", agent_holds_(pid)},
          // Files it uses that are missing: read-only too, and which.
          {"missing_media", [&] {
             std::lock_guard lk(_projects_mu);
             auto it = _projects.find(pid);
             return it == _projects.end() ? Json::array()
                                          : it->second.missing;
           }()},
          {"undo", brief(w->undo().next_undo())},
          {"redo", brief(w->undo().next_redo())}};
}

Json
Controller::undo_history(ProjectId pid) const
{
  Json out = Json::array();
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return out;
  }
  for (const auto& c : w->undo().list()) {
    out.push_back({{"seq", c.seq},     {"kind", c.kind},
                   {"args", c.args},   {"asset", c.asset},
                   {"layer", c.layer}, {"at", c.at_ms},
                   {"done", c.done}});
  }
  return out;
}

std::vector<ProjectId>
Controller::open_projects() const
{
  std::lock_guard lk(_projects_mu);
  std::vector<ProjectId> out;
  for (const auto& [id, op] : _projects) {
    out.push_back(id);
  }
  return out;
}

Json
Controller::open_report(ProjectId pid) const
{
  std::lock_guard lk(_projects_mu);
  auto it = _projects.find(pid);
  return it == _projects.end() ? Json::object() : it->second.opened;
}

void
Controller::post_state_(ProjectId pid)
{
  Json s = project_state(pid);
  if (!s.empty()) {
    post_("project.changed", JobId{}, std::move(s));
  }
}

Status
Controller::save_project(ProjectId pid)
{
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (w->untitled()) {
    return make_error(Code::InvalidArgument, msg::kProjectUntitled);
  }
  if (finder_locked(*w->package())) {
    return make_error(Code::Busy, msg::kProjectLocked,
                      {{"name", w->project().name()}});
  }
  VALTZ_TRY(w->save(extensions_used_(w->project())));
  (void)w->collect_garbage(history_budget(w->dir()));
  post_state_(pid);
  return ok_status();
}

Status
Controller::save_project_as(ProjectId pid, const fs::path& package)
{
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_TRY(w->save_as(package, extensions_used_(w->project())));
  (void)w->collect_garbage(history_budget(w->dir()));
  {
    // A named project from now on: its thumbnails go where every
    // project's go.
    std::lock_guard lk(_projects_mu);
    if (auto it = _projects.find(pid); it != _projects.end()) {
      it->second.ephemeral = false;
    }
  }
  post_("project.renamed", JobId{},
        {{"project", pid}, {"name", w->project().name()},
         {"path", w->package()->string()}});
  post_state_(pid);
  return ok_status();
}

Status
Controller::move_project(ProjectId pid, const fs::path& package)
{
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (w->untitled()) {
    return make_error(Code::InvalidArgument, msg::kProjectUntitled);
  }
  if (agent_holds_(pid)) {
    return make_error(Code::Busy, msg::kAgentAtWork);
  }
  if (finder_locked(*w->package())) {
    return make_error(Code::Busy, msg::kProjectLocked,
                      {{"name", w->project().name()}});
  }
  fs::path to = package;
  if (to.extension() != ".valtz") {
    to += ".valtz";
  }
  VALTZ_TRY(w->relocate(to));
  post_("project.renamed", JobId{},
        {{"project", pid}, {"name", w->project().name()},
         {"path", w->package()->string()}});
  post_state_(pid);
  return ok_status();
}

Status
Controller::set_project_tags(ProjectId pid,
                             const std::vector<std::string>& tags)
{
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (w->untitled()) {
    return make_error(Code::InvalidArgument, msg::kProjectUntitled);
  }
  // (the Finder lets a locked file's tags change: so does Valtz)
  VALTZ_TRY(set_finder_tags(*w->package(), tags));
  post_state_(pid);
  return ok_status();
}

Status
Controller::set_project_locked(ProjectId pid, bool locked)
{
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (w->untitled()) {
    return make_error(Code::InvalidArgument, msg::kProjectUntitled);
  }
  if (locked && w->dirty()) {
    return make_error(Code::InvalidArgument, msg::kProjectLockEdited,
                      {{"name", w->project().name()}});
  }
  VALTZ_TRY(set_finder_locked(*w->package(), locked));
  post_state_(pid);
  return ok_status();
}

Status
Controller::duplicate_project(ProjectId pid, const fs::path& package)
{
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (w->untitled()) {
    return make_error(Code::InvalidArgument, msg::kProjectUntitled);
  }
  fs::path to = package;
  if (to.extension() != ".valtz") {
    to += ".valtz";
  }
  std::error_code ec;
  if (fs::exists(to, ec)) {
    return make_error(Code::AlreadyExists,
                      std::format("{} is there already", to.string()));
  }
  std::vector<fs::path> made;
  if (Status st = copy_tree(*w->package(), to, {}, &made); !st.ok()) {
    fs::remove_all(to, ec);
    return st;
  }
  (void)set_finder_locked(to, false);
  // A project of its own: a new id, its file's name.
  const fs::path file = to / "project.cbor";
  if (fs::exists(file, ec)) {
    auto doc = project::read_project_file(file);
    if (!doc.ok()) {
      fs::remove_all(to, ec);
      return doc.error();
    }
    (*doc)["project"]["id"] = ProjectId::make();
    (*doc)["project"]["name"] = to.stem().string();
    if (Status st = project::write_project_file(file, *doc); !st.ok()) {
      fs::remove_all(to, ec);
      return st;
    }
  }
  return ok_status();
}

Json
Controller::project_file(ProjectId pid) const
{
  project::Workspace* w = workspace_(pid);
  if (!w || w->untitled()) {
    return Json::object();
  }
  const fs::path& p = *w->package();
  Json tags = Json::array();
  if (auto t = finder_tags(p); t.ok()) {
    for (const auto& x : *t) {
      tags.push_back(x);
    }
  }
  return {{"path", p.string()}, {"folder", p.parent_path().string()},
          {"tags", std::move(tags)}, {"locked", finder_locked(p)},
          {"autosave", project_autosave(pid)}};
}

std::string
Controller::project_autosave(ProjectId pid) const
{
  project::Project* p = project(pid);
  if (!p) {
    return "off";
  }
  auto view = p->view_state();
  if (!view.ok() || !view->is_object()) {
    return "off";
  }
  const std::string m = jget<std::string>(*view, "autosave", "off");
  return m == "generation" || m == "5m" || m == "1m" ? m : "off";
}

Status
Controller::set_project_autosave(ProjectId pid, const std::string& mode)
{
  if (mode != "off" && mode != "generation" && mode != "5m" &&
      mode != "1m") {
    return make_error(Code::InvalidArgument,
                      "auto save is off, generation, 5m or 1m");
  }
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (w->untitled()) {
    return make_error(Code::InvalidArgument, msg::kProjectUntitled);
  }
  if (finder_locked(*w->package())) {
    return make_error(Code::Busy, msg::kProjectLocked,
                      {{"name", w->project().name()}});
  }
  if (project_autosave(pid) == mode) {
    return ok_status();
  }
  // A setting of the file's, not a change to its work: a clean project
  // stays clean -- saved again with it.
  const bool clean = !w->dirty();
  VALTZ_ASSIGN(Json view, w->project().view_state());
  if (!view.is_object()) {
    view = Json::object();
  }
  view["autosave"] = mode;
  VALTZ_TRY(w->project().set_view_state(view));
  if (clean) {
    return save_project(pid);
  }
  post_state_(pid);
  return ok_status();
}

Status
Controller::revert_project(ProjectId pid)
{
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (agent_holds_(pid)) {
    return make_error(Code::Busy, msg::kAgentAtWork);
  }
  if (const std::size_t n = missing_count_(pid); n > 0) {
    return make_error(Code::NotFound, msg::kProjectMissingMedia,
                      {{"count", std::to_string(n)}});
  }
  if (project_busy_(pid)) {
    return make_error(Code::Busy, msg::kProjectBusy);
  }
  VALTZ_TRY(w->revert());
  post_("assets.changed", JobId{}, {{"project", pid},
                                    {"reason", "revert"}});
  post_state_(pid);
  return ok_status();
}

Status
Controller::undo(ProjectId pid)
{
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  // An agent at work: its steps are not taken back under it (undo
  // writes unjournaled, so the write guard does not see it).
  if (agent_holds_(pid)) {
    return make_error(Code::Busy, msg::kAgentAtWork);
  }
  if (const std::size_t n = missing_count_(pid); n > 0) {
    return make_error(Code::NotFound, msg::kProjectMissingMedia,
                      {{"count", std::to_string(n)}});
  }
  // Taking back a task's request withdraws the task.
  if (const auto next = w->undo().next_undo()) {
    withdraw_tasks_(pid, next->seq);
  }
  VALTZ_ASSIGN(auto c, w->undo().undo());
  post_("assets.changed", JobId{}, {{"project", pid},
                                    {"asset", c.asset},
                                    {"reason", "undo"},
                                    {"kind", c.kind}});
  return ok_status();
}

Status
Controller::redo(ProjectId pid)
{
  project::Workspace* w = workspace_(pid);
  if (!w) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (agent_holds_(pid)) {
    return make_error(Code::Busy, msg::kAgentAtWork);
  }
  if (const std::size_t n = missing_count_(pid); n > 0) {
    return make_error(Code::NotFound, msg::kProjectMissingMedia,
                      {{"count", std::to_string(n)}});
  }
  VALTZ_ASSIGN(auto c, w->undo().redo());
  post_("assets.changed", JobId{}, {{"project", pid},
                                    {"asset", c.asset},
                                    {"reason", "redo"},
                                    {"kind", c.kind}});
  return ok_status();
}

void
Controller::withdraw_tasks_(ProjectId pid, std::uint64_t seq)
{
  std::vector<JobId> live;
  {
    std::lock_guard lk(_job_commands_mu);
    for (const auto& [job, s] : _job_commands) {
      if (s != seq) {
        continue;
      }
      const auto rec = _jobs.get(job);
      if (rec && rec->project == pid &&
          (rec->state == JobState::Queued ||
           rec->state == JobState::Running)) {
        _withdrawn.insert(job);
        live.push_back(job);
      }
    }
  }
  for (const JobId& job : live) {
    VALTZ_LOG_INFO("build", "job {}: its request undone, withdrawn",
                   job.str());
    (void)cancel(job, "an undo of its request");
  }
}

bool
Controller::withdrawn_(JobId job) const
{
  std::lock_guard lk(_job_commands_mu);
  return _withdrawn.contains(job);
}

Result<Json>
Controller::task_preview(JobId job, const fs::path& out,
                         std::int64_t frame) const
{
  const auto rec = _jobs.get(job);
  if (!rec) {
    return make_error(Code::NotFound,
                      std::format("no task {}: it is no task, or it ended "
                                  "long ago", job.str()));
  }
  Json r = {{"job", job.str()}, {"state", to_str(rec->state)},
            {"op", rec->op}, {"title", rec->title},
            {"model", rec->recipe.model},
            {"asked", jget(rec->recipe.params, "preview", true)}};
  if (const auto* e = _catalog.find(rec->recipe.model);
      e && !e->preview_with.empty()) {
    const auto* tae = _catalog.find(e->preview_with);
    r["tae"] = {{"id", e->preview_with},
                {"name", tae ? tae->name : e->preview_with},
                {"installed", tae && _store->info(*tae).state ==
                                         models::InstallState::Installed}};
  } else {
    r["tae"] = nullptr;
  }
  LivePreview lp;
  {
    std::lock_guard lk(_previews_mu);
    if (auto it = _previews.find(job); it != _previews.end()) {
      lp = it->second;
    }
  }
  r["previews"] = lp.count;
  if (!lp.tensor) {
    const bool running = rec->state == JobState::Running;
    const bool ended = rec->state == JobState::Finished ||
                       rec->state == JobState::Failed ||
                       rec->state == JobState::Cancelled;
    r["note"] =
        ended ? "It has ended: its result is the asset it made, its "
                "previews gone with it."
        : !jget(rec->recipe.params, "preview", true)
            ? "Its live preview is off (asked so: Custom's Live Preview)."
        : r["tae"].is_null()
            ? "Its model has no previewer: nothing is shown until it is "
              "made (a 2K clip shows its draft once drafted)."
        : !jget(r["tae"], "installed", false)
            ? "Its previewer is not downloaded: no preview."
        : running ? "No preview yet: one comes with its first denoising "
                    "step."
                  : "It waits its turn: no preview yet.";
    return r;
  }
  const engine::Tensor& t = *lp.tensor;
  const auto n = t.shape.size();
  if (n < 3 || t.data == nullptr ||
      (t.dtype != engine::Tensor::DType::U8 &&
       t.dtype != engine::Tensor::DType::F16)) {
    r["note"] = "Its latest preview cannot be read here.";
    return r;
  }
  media::PlanarFrames f;
  f.data = t.data;
  f.frames = n >= 4 ? t.shape[n - 4] : 1;
  f.channels = t.shape[n - 3];
  f.height = t.shape[n - 2];
  f.width = t.shape[n - 1];
  f.half = t.dtype == engine::Tensor::DType::F16;
  for (const char* k : {"step", "steps", "progress", "phase", "fps",
                        "draft", "refine_steps", "mosaic", "batch_size"}) {
    if (lp.data.is_object() && lp.data.contains(k)) {
      r[k] = lp.data[k];
    }
  }
  r["frames"] = f.frames;
  r["kind"] = f.frames > 1 ? "clip" : "picture";
  r["width"] = f.width;
  r["height"] = f.height;
  r["age_ms"] = std::max<std::int64_t>(0, project::now_ms() - lp.at);
  if (!out.empty()) {
    const double fps = jget(lp.data, "fps", 24.0);
    VALTZ_TRY(media::write_frames(f, out, fps, frame));
    r["file"] = out.string();
  }
  return r;
}

Json
Controller::tasks() const
{
  std::vector<JobRecord> live;
  for (auto& j : _jobs.list()) {
    if ((j.purpose == "build" || j.purpose == "export") &&
        (j.state == JobState::Queued || j.state == JobState::Running) &&
        !withdrawn_(j.id)) {
      live.push_back(std::move(j));
    }
  }
  // Those waiting for downloads, and the names of what they wait for;
  // those held for an input being made, and its name.
  std::map<JobId, Json> waits;
  std::map<JobId, Json> held;
  {
    std::lock_guard lk(_downloads_mu);
    for (const auto& [id, w] : _waiting) {
      Json names = Json::array();
      for (const auto& m : w.awaits) {
        const auto* e = _catalog.find(m);
        names.push_back(e ? e->name : m);
      }
      waits[id] = std::move(names);
    }
    for (const auto& [id, h] : _held) {
      held[id] = h.names;
    }
  }
  // The order the engine takes them: the running ones, then as asked
  // (an id is made in time order) -- and last those waiting for a
  // download, which the engine has not been given.
  std::ranges::sort(live, [&](const JobRecord& a, const JobRecord& b) {
    const bool ra = a.state == JobState::Running;
    const bool rb = b.state == JobState::Running;
    if (ra != rb) {
      return ra;
    }
    const bool wa = waits.contains(a.id) || held.contains(a.id);
    const bool wb = waits.contains(b.id) || held.contains(b.id);
    if (wa != wb) {
      return wb;
    }
    if (a.created_ms != b.created_ms) {
      return a.created_ms < b.created_ms;
    }
    return a.id.str() < b.id.str();
  });
  Json out = Json::array();
  // Positions count per LINE: each Mac runs one task at a time, and its
  // exports one at a time beside it (the engine's export lane). One
  // waiting for a download is in no line yet.
  std::map<std::string, int> positions;
  for (const auto& j : live) {
    const std::string runner = j.runner.empty() ? "local" : j.runner_name;
    const auto wait = waits.find(j.id);
    const auto hold = held.find(j.id);
    const bool upscale = j.op == engine::kOpUpscaleVideo ||
                         j.op == engine::kOpUpscaleImage;
    const bool exp = j.purpose == "export";
    // Exports and programs drawn each in a line of their own beside the
    // engine's work (procedural.cc).
    const std::string line = exp && j.runner.empty() ? runner + " exports"
                             : j.op == "render-program"
                                 ? runner + " programs"
                                 : runner;
    // An asset operation's (asset-ops.h): its name -- a separation's by
    // its split.
    const AssetOperation* aop = asset_operation_of(
        j.op, jget<std::string>(j.recipe.params, "split", ""));
    Json t = {{"job", j.id.str()},
              {"project", j.project.str()},
              {"asset", exp ? std::string() : j.asset.str()},
              {"kind", exp       ? "export"
                       : upscale ? "upscale"
                       : j.op == engine::kOpInterpolateVideo
                           ? "interpolate"
                       : j.op == engine::kOpEstimateDepth ||
                               j.op == engine::kOpEstimatePose ||
                               j.op == engine::kOpExtractEdges ||
                               j.op == engine::kOpExtractClay
                           ? "extract"
                       : j.op == engine::kOpMakeMesh ||
                               j.op == engine::kOpMakeGaussians
                           ? "to3d"
                           : "generate"},
              {"operation", aop ? std::string(aop->name) : std::string()},
              {"op", j.op},
              {"title", j.title},
              {"state", to_str(j.state)},
              {"position", wait != waits.end() || hold != held.end()
                               ? positions[line]
                               : positions[line]++},
              {"runner", runner},
              {"progress", j.progress}};
    if (!j.split_with.empty()) {
      t["split"] = j.split_with;
    }
    if (wait != waits.end()) {
      t["waiting"] = wait->second;
    }
    if (hold != held.end()) {
      t["waiting_for"] = hold->second;
    }
    // Every asset it makes (a separation's sources), its own first.
    if (!exp) {
      Json all = Json::array({j.asset.str()});
      for (const auto& c : j.companions) {
        all.push_back(c.second.str());
      }
      t["assets"] = std::move(all);
    }
    if (exp) {
      t["source"] = j.asset.str();
      t["destination"] = j.destination;
    } else if (upscale) {
      std::lock_guard lk(_upscale_mu);
      if (auto it = _upscale_targets.find(j.asset);
          it != _upscale_targets.end()) {
        t["source"] = it->second.composition.str();
        t["layer"] = it->second.layer;
      }
    }
    out.push_back(std::move(t));
  }
  return out;
}

Result<JobId>
Controller::refresh_links(ProjectId pid)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(auto assets, p->assets());
  std::vector<AssetId> linked;
  // Clips, their turn read where a record from before does not say it
  // (2026-10-24): a phone's portrait clip was recorded landscape.
  std::vector<AssetId> clips;
  for (const auto& a : assets) {
    if (a.linked) {
      linked.push_back(a.id);
    }
    if (a.kind == project::AssetKind::Video &&
        a.cls == project::AssetClass::Flat) {
      clips.push_back(a.id);
    }
  }
  JobId jid = JobId::make();
  if (linked.empty() && clips.empty()) {
    // No original to look for: its blobs only (put back by hand, say).
    recheck_missing_(pid);
    return jid;  // nothing to do; no events
  }
  JobRecord rec;
  rec.id = jid;
  rec.op = "refresh-links";
  rec.purpose = "refresh-links";
  rec.title = "Check linked originals";
  rec.project = pid;
  rec.state = JobState::Running;
  rec.created_ms = project::now_ms();
  _jobs.add(rec);

  std::lock_guard lk(_bg_mu);
  _bg.emplace_back([this, p, pid, jid, linked, clips] {
    int missing = 0;
    for (const auto& id : linked) {
      if (_shutting_down.load()) {
        break;
      }
      auto r = p->refresh_link(id);
      if (!r.ok()) {
        VALTZ_LOG_WARN("link", "{}: {}", id.str(), r.error().message);
        continue;
      }
      if (r->state == project::LinkState::Missing) {
        ++missing;
      }
      if (r->state != project::LinkState::Ok) {
        post_("assets.changed", jid,
              {{"project", pid}, {"asset", id},
               {"reason", std::string("link-") + to_str(r->state)}});
      }
    }
    for (const auto& id : clips) {
      if (_shutting_down.load()) {
        break;
      }
      if (auto r = p->read_turns(id); !r.ok()) {
        VALTZ_LOG_WARN("link", "{}: {}", id.str(), r.error().message);
      } else if (*r) {
        post_("assets.changed", jid,
              {{"project", pid}, {"asset", id}, {"reason", "turn"}});
      }
    }
    // What is missing now -- an original found again, or gone since.
    recheck_missing_(pid);
    finish_job_(jid, JobState::Finished,
                missing ? std::format("{} originals missing", missing) : "");
    post_("job.finished", jid, {{"project", pid}, {"missing", missing}});
  });
  return jid;
}

Result<fs::path>
Controller::thumbnail(ProjectId pid, AssetId aid, int max_px, bool plain)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  max_px = std::clamp(max_px, 32, 2048);
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  // A composition or a markup shows as it is drawn (a timeline: its first
  // frame), keyed by what it draws; anything else, its file. (`plain`
  // has no meaning for a drawn asset: it has no file underneath.)
  (void)plain;
  const bool drawn = a.cls == project::AssetClass::Still ||
                     a.cls == project::AssetClass::Composition ||
                     a.cls == project::AssetClass::Markup;
  ContentHash content;
  media::MediaType type = media::MediaType::Image;
  std::function<Result<fs::path>()> drawn_file;
  fs::path src;
  if (drawn) {
    VALTZ_ASSIGN(content, p->content_key(aid));
    if (a.kind == project::AssetKind::Audio) {
      type = media::MediaType::Audio;
      drawn_file = [&]() { return rendered_(pid, aid, 0, 0); };
    } else {
      drawn_file = [&]() { return rendered_frame_(pid, aid, 0, 0, 0); };
    }
  } else {
    VALTZ_ASSIGN(project::AssetVersion v, p->version(aid));
    if (v.content.is_zero()) {
      return make_error(Code::NotFound, msg::kAssetHasNoContent);
    }
    content = v.content;
    type = v.info.type;
    VALTZ_ASSIGN(src, p->media_path(aid));
    drawn_file = [&]() -> Result<fs::path> { return src; };
  }
  // A timeline's, of its frame on black and its compositions' movies in
  // Core Video's 709 (2026-10-12): one cached of its frame drawn clear --
  // white -- or lighter is not found.
  const bool timeline = a.cls == project::AssetClass::Composition &&
                        a.kind == project::AssetKind::Video;
  const std::string key = cache::CacheStore::key_for(
      content, std::format("thumb-{}{}.jpg", max_px,
                           timeline ? "-black-709" : ""));
  // One of a key at a time: two views asking at once -- a tray's tile and
  // the planner, for a take just made -- staged the same file, the second
  // commit finding it gone and its view left without a picture.
  struct Making {
    Controller& c;
    const std::string& key;
    Making(Controller& ctl, const std::string& k) : c(ctl), key(k)
    {
      std::unique_lock lk(c._thumbs_mu);
      c._thumbs_cv.wait(lk, [&] { return !c._thumbs_making.contains(key); });
      c._thumbs_making.insert(key);
    }
    ~Making()
    {
      {
        std::lock_guard lk(c._thumbs_mu);
        c._thumbs_making.erase(key);
      }
      c._thumbs_cv.notify_all();
    }
  } making(*this, key);
  if (is_ephemeral_(pid)) {
    // Kept in the package: nothing of the session in the shared cache.
    const fs::path dir = p->blobs().tmp_dir() / "thumbs";
    const fs::path out = dir / (key + ".jpg");
    std::error_code ec;
    if (fs::exists(out, ec)) {
      return out;
    }
    fs::create_directories(dir, ec);
    VALTZ_ASSIGN(fs::path from, drawn_file());
    VALTZ_TRY(media::write_thumbnail(from, type, max_px, out));
    return out;
  }
  if (auto hit = _cache->find(key)) {
    return *hit;
  }
  VALTZ_ASSIGN(fs::path from, drawn_file());
  VALTZ_TRY(media::write_thumbnail(from, type, max_px,
                                   _cache->staging_path(key)));
  return _cache->commit(key);
}

Status
Controller::set_ephemeral(ProjectId id, bool on)
{
  std::lock_guard lk(_projects_mu);
  auto it = _projects.find(id);
  if (it == _projects.end()) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  it->second.ephemeral = on;
  return ok_status();
}

bool
Controller::is_ephemeral_(ProjectId id) const
{
  std::lock_guard lk(_projects_mu);
  auto it = _projects.find(id);
  return it != _projects.end() && it->second.ephemeral;
}

Status
Controller::close_project(ProjectId id, bool discard)
{
  // Its agent sessions stopped: they work in it.
  if (_agent) {
    _agent->project_closing(id);
  }
  // Its jobs stopped -- a queued one dropped, a running one asked to
  // stop: nothing works on a project that is gone. They ran on before,
  // holding the machine, their results dropped (2026-10-15). The app
  // asks first and waits for them; this is for any close.
  for (const auto& j : _jobs.list()) {
    if (j.project == id &&
        (j.state == JobState::Queued || j.state == JobState::Running)) {
      VALTZ_LOG_INFO("jobs", "job {}: its project closed, stopped",
                     j.id.str());
      (void)cancel(j.id);
    }
  }
  // The scratch tray (DESIGN §10a Gen) goes with it: what was never
  // accepted is removed -- never saved, it is lost -- and the accepted
  // leave the tray.
  empty_tray_at_close_(id);
  std::unique_ptr<project::Workspace> ws;
  {
    std::lock_guard lk(_projects_mu);
    auto it = _projects.find(id);
    if (it == _projects.end()) {
      return make_error(Code::NotFound, msg::kProjectNotOpen);
    }
    ws = std::move(it->second.ws);
    _projects.erase(it);
  }
  if (ws) {
    if (!discard) {
      (void)ws->collect_garbage(history_budget(ws->dir()));
    }
    // Kept for its history (valtzctl), or when dirty -- to be resumed.
    if (_keep_working_copies && !discard) {
      ws.reset();
    } else {
      (void)ws->close(discard);
    }
  }
  post_("project.closed", JobId{}, {{"project", id}});
  return ok_status();
}

project::Project*
Controller::project(ProjectId id) const
{
  project::Workspace* w = workspace_(id);
  return w ? &w->project() : nullptr;
}

namespace {

// A container AVFoundation does not open, and its name for a person.
const char*
container_name_(const fs::path& f)
{
  std::string e = f.extension().string();
  std::ranges::transform(e, e.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  if (e == ".mkv" || e == ".mka" || e == ".mk3d") { return "Matroska"; }
  if (e == ".webm") { return "WebM"; }
  if (e == ".avi") { return "AVI"; }
  return "";
}

}  // namespace

namespace {

// A file told apart from the same path changed since: its size and time.
std::string
remux_key_(const fs::path& f)
{
  std::error_code ec;
  const auto size = fs::file_size(f, ec);
  const auto t = fs::last_write_time(f, ec).time_since_epoch().count();
  return std::format("{}|{}|{}", f.string(), size, t);
}

}  // namespace

Result<Json>
Controller::import_audio_tracks(const fs::path& f)
{
  fs::path read = f;
  if (needs_remux(f)) {
    const std::string key = remux_key_(f);
    std::error_code ec;
    {
      std::lock_guard lk(_remux_mu);
      auto it = _remux_kept.find(key);
      if (it != _remux_kept.end() && fs::is_regular_file(it->second, ec)) {
        read = it->second;
      }
    }
    if (read == f) {
      VALTZ_ASSIGN(fs::path made, remux_for_import_(f, {}));
      std::lock_guard lk(_remux_mu);
      _remux_kept[key] = made;
      read = made;
    }
  }
  VALTZ_ASSIGN(auto tracks, media::audio_tracks(read));
  Json list = Json::array();
  for (const auto& t : tracks) {
    list.push_back({{"index", t.index}, {"codec", t.codec},
                    {"channels", t.channels}, {"rate", t.rate},
                    {"seconds", t.seconds}, {"language", t.language},
                    {"title", t.title}});
  }
  return Json{{"tracks", std::move(list)}};
}

Result<JobId>
Controller::import_files(ProjectId pid, std::vector<fs::path> files,
                         project::ImportOptions opts,
                         std::map<std::string, int> audio_tracks)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  if (files.empty()) {
    return make_error(Code::InvalidArgument, msg::kNothingToImport);
  }
  JobRecord rec;
  rec.id = JobId::make();
  rec.op = "import";
  rec.purpose = "import";
  rec.title = files.size() == 1
                  ? std::format("Import {}", files[0].filename().string())
                  : std::format("Import {} files", files.size());
  rec.project = pid;
  rec.state = JobState::Running;
  rec.created_ms = project::now_ms();
  _jobs.add(rec);
  post_("job.queued", rec.id, {{"title", rec.title}, {"op", rec.op},
                               {"purpose", rec.purpose}});

  JobId jid = rec.id;
  std::lock_guard lk(_bg_mu);
  _bg.emplace_back([this, p, pid, jid, files = std::move(files), opts,
                    audio_tracks = std::move(audio_tracks)] {
    // An import ADDS: nothing an agent at work has looked at changes, so
    // its hold lets it through -- a picture attached to a chat's words
    // while the agent with Valtz's tools works (DESIGN §9b).
    CoreWrites adds;
    // One command, every file of it.
    auto undo = command_(pid, "import", {}, "",
                         {{"count", files.size()}});
    Json failed = Json::array();
    int n = 0;
    std::error_code remux_ec;
    for (std::size_t i = 0; i < files.size(); ++i) {
      if (_shutting_down.load()) {
        break;
      }
      // A big file's bytes told every second -- its name, how far -- so
      // a long import is seen moving (the app's notice).
      project::ImportOptions told = opts;
      // A file of half a gigabyte or more told at once, at its start: the
      // first second of it is seen moving too.
      std::error_code size_ec;
      const bool big = fs::file_size(files[i], size_ec) >= (512ull << 20);
      auto last = std::chrono::steady_clock::now() -
                  (big ? std::chrono::seconds(1) : std::chrono::seconds(0));
      const std::string name = files[i].filename().string();
      const std::size_t count = files.size();
      told.progress = [&, i](std::uint64_t done, std::uint64_t total) {
        const auto now = std::chrono::steady_clock::now();
        if (now - last < std::chrono::seconds(1) || total == 0) {
          return;
        }
        last = now;
        const double of_file = static_cast<double>(done) /
                               static_cast<double>(total);
        const auto prog = static_cast<float>((i + of_file) / count);
        _jobs.update(jid, [&](JobRecord& rr) { rr.progress = prog; });
        post_("job.progress", jid,
              {{"progress", prog}, {"file", name},
               {"file_progress", of_file},
               {"bytes", done}, {"of", total}});
      };
      // A Matroska or an AVI: its streams copied into a QuickTime file
      // first, that imported in its name (the first half of its progress;
      // the copy's hashing the second).
      fs::path made;
      if (needs_remux(files[i])) {
        const std::uint64_t whole = std::max<std::uint64_t>(
            1, static_cast<std::uint64_t>(
                   fs::file_size(files[i], remux_ec)));
        // Copied already, to read its audio tracks: that copy.
        Result<fs::path> m = make_error(Code::NotFound, "");
        {
          std::lock_guard lk(_remux_mu);
          auto it = _remux_kept.find(remux_key_(files[i]));
          if (it != _remux_kept.end()) {
            m = it->second;
            _remux_kept.erase(it);
          }
        }
        if (!m.ok() || !fs::is_regular_file(*m, remux_ec)) {
          m = remux_for_import_(files[i], told.progress);
        }
        if (!m.ok()) {
          VALTZ_LOG_WARN("import", "{}: {}", files[i].string(),
                         m.error().message);
          failed.push_back({{"file", files[i].string()},
                            {"message", m.error().message}});
          continue;
        }
        made = *m;
        told.origin = files[i];
        told.placement = project::Placement::Copy;
        if (told.name.empty()) {
          told.name = files[i].filename().string();
        }
        const auto first = told.progress;
        told.progress = [first, whole](std::uint64_t d, std::uint64_t t) {
          if (first && t > 0) {
            first(whole + d * whole / t, 2 * whole);
          }
        };
      }
      // One of several audio tracks chosen: a copy of it with that one
      // alone, imported in its name.
      if (auto at = audio_tracks.find(files[i].string());
          at != audio_tracks.end() && at->second >= 0) {
        const fs::path from = made.empty() ? files[i] : made;
        auto tracks = media::audio_tracks(from);
        if (tracks.ok() && tracks->size() > 1 &&
            at->second < static_cast<int>(tracks->size())) {
          const fs::path dir = fs::temp_directory_path() /
                               "valtz-import-track" / JobId::make().str();
          fs::create_directories(dir, remux_ec);
          const fs::path kept = dir / (files[i].stem().string() + ".mov");
          if (auto st = media::remux_with_software(from, kept, {}, {},
                                                   at->second);
              st.ok()) {
            if (!made.empty()) {
              fs::remove_all(made.parent_path(), remux_ec);
            }
            made = kept;
            told.origin = files[i];
            told.placement = project::Placement::Copy;
            if (told.name.empty()) {
              told.name = files[i].filename().string();
            }
          } else {
            VALTZ_LOG_WARN("import", "{}: its audio track kept: {}",
                           files[i].string(), st.error().message);
          }
        }
      }
      auto r = p->import_file(made.empty() ? files[i] : made, told);
      if (!made.empty()) {
        fs::remove_all(made.parent_path(), remux_ec);
        if (!r.ok()) {
          r = make_error(Code::Unsupported, msg::kImportNotDecodable,
                         {{"name", files[i].filename().string()},
                          {"container", container_name_(files[i])},
                          {"why", r.error().message}});
        }
      }
      if (r.ok()) {
        ++n;
        post_("assets.changed", jid, {{"project", pid}, {"asset", r->id},
                                      {"reason", "imported"}});
      } else {
        VALTZ_LOG_WARN("import", "{}: {}", files[i].string(),
                       r.error().message);
        failed.push_back({{"file", files[i].string()},
                          {"message", r.error().message}});
      }
      float prog = static_cast<float>(i + 1) / files.size();
      _jobs.update(jid, [&](JobRecord& rr) { rr.progress = prog; });
      post_("job.progress", jid, {{"progress", prog}});
    }
    finish_job_(jid, failed.empty() ? JobState::Finished : JobState::Failed,
                "");
    if (failed.empty()) {
      post_("job.finished", jid, {{"project", pid}, {"imported", n}});
    } else {
      Json d = message_fields(msg::kImportFailedSome,
                              {{"failed", std::to_string(failed.size())},
                               {"total", std::to_string(n + failed.size())}});
      d["code"] = "io";
      d["imported"] = n;
      d["failed"] = failed;
      post_("job.failed", jid, d);
    }
  });
  return jid;
}


bool
Controller::needs_remux(const fs::path& f)
{
  return *container_name_(f) != '\0';
}

Result<fs::path>
Controller::remux_for_import_(const fs::path& src, const ByteProgress& told)
{
  if (!_engine || !_engine->supports(engine::kOpRemuxMedia)) {
    return make_error(Code::Unsupported, msg::kImportNeedsRemux,
                      {{"name", src.filename().string()},
                       {"container", container_name_(src)}});
  }
  engine::JobSpec spec;
  spec.id = JobId::make();
  spec.op = std::string(engine::kOpRemuxMedia);
  spec.inputs.push_back({"source", src, {}, {}});
  spec.output_dir =
      fs::temp_directory_path() / "valtz-remux" / spec.id.str();
  std::error_code ec;
  fs::create_directories(spec.output_dir, ec);
  // What the job said, kept past this call's frame (its events come on
  // the engine's thread).
  struct Said {
    std::promise<void> done;
    fs::path           out;
    Code               code = Code::Ok;
    std::string        why;
  };
  auto said = std::make_shared<Said>();
  auto ended = said->done.get_future();
  const auto whole = std::max<std::uint64_t>(
      1, static_cast<std::uint64_t>(fs::file_size(src, ec)));
  const fs::path dir = spec.output_dir;
  VALTZ_TRY(_engine->submit(
      std::move(spec), [said, told, whole](const engine::JobEvent& ev) {
        using K = engine::JobEventKind;
        if (ev.kind == K::Progress && told) {
          const auto done = jget<std::uint64_t>(ev.data, "done", 0);
          const auto total = jget<std::uint64_t>(ev.data, "total", 0);
          if (total > 0) {
            told(std::min(done, total) * whole / total, 2 * whole);
          }
        } else if (ev.kind == K::Output) {
          said->out = ev.output;
        } else if (ev.terminal()) {
          if (ev.kind != K::Finished) {
            said->code = ev.kind == K::Cancelled ? Code::Cancelled
                                                 : ev.error;
            said->why = ev.text.empty() ? "the copy failed" : ev.text;
          }
          said->done.set_value();
        }
      }));
  ended.wait();
  if (said->code != Code::Ok || said->out.empty() ||
      !fs::is_regular_file(said->out, ec)) {
    fs::remove_all(dir, ec);
    // The stage's words without its name ("MediaRemuxStage('remux'): ").
    std::string why = said->why.empty() ? "no file was written" : said->why;
    if (const auto at = why.find("'): "); at != std::string::npos) {
      why.erase(0, at + 4);
    }
    if (const auto nl = why.find('\n'); nl != std::string::npos) {
      why.resize(nl);
    }
    return make_error(Code::Unsupported, msg::kImportNotCopied,
                      {{"name", src.filename().string()},
                       {"container", container_name_(src)},
                       {"why", why}});
  }
  return said->out;
}

// ---- assistant --------------------------------------------------------

bool
Controller::assistant_mtp(const models::ModelEntry& m) const
{
  return _assistant_mtp &&
         jget(jget(m.engine, "vpipe", Json::object()), "mtp", true);
}

const models::ModelEntry*
Controller::dflash_drafter_of(const models::ModelEntry& m) const
{
  const Json vp = jget(m.engine, "vpipe", Json::object());
  const auto* d = _catalog.find(jget<std::string>(vp, "dflash_drafter", ""));
  if (d && _store->info(*d).state == models::InstallState::Installed) {
    return d;
  }
  // Another drafter it can draft with too (catalog dflash_drafter_also:
  // AtomicChat's Muse with the release's): where its own is not here.
  for (const auto& id : jget(vp, "dflash_drafter_also", Json::array())) {
    const auto* a = id.is_string() ? _catalog.find(id.get<std::string>())
                                   : nullptr;
    if (a && _store->info(*a).state == models::InstallState::Installed) {
      return a;
    }
  }
  if (const auto* was = _catalog.find(
          jget<std::string>(vp, "dflash_drafter_was", ""));
      was && _store->info(*was).state == models::InstallState::Installed) {
    return was;
  }
  return d;
}

Status
Controller::choose_assistant(const std::string& id)
{
  if (!id.empty()) {
    const auto* m = _catalog.find(id);
    if (!m) {
      return make_error(Code::NotFound, msg::kUnknownModel, {{"model", id}});
    }
    if (m->role != "assistant") {
      return make_error(Code::InvalidArgument, msg::kNotAnAssistant,
                        {{"model", m->name}});
    }
  }
  // A VERSION chosen (a GGUF line's quantization): the line kept, that
  // version the one in use.
  std::string line = id;
  if (const auto* m = id.empty() ? nullptr : _catalog.find(id);
      m && !m->version_of.empty()) {
    VALTZ_TRY(set_model_version(m->version_of, m->id));
    line = m->version_of;
  }
  const fs::path file = _paths.support / "assistant.json";
  Json j = read_settings(file);
  if (!j.is_object()) {
    j = Json::object();
  }
  j["model"] = line;
  VALTZ_TRY(write_settings(file, j));
  _assistant_choice = line;
  post_("assistant.changed", JobId{}, {{"choice", line}});
  return ok_status();
}

Status
Controller::set_assistant_keep_loaded(double seconds)
{
  seconds = std::max(0.0, seconds);
  const fs::path file = _paths.support / "assistant.json";
  Json j = read_settings(file);
  j["keep_loaded"] = seconds;
  VALTZ_TRY(write_settings(file, j));
  _assistant_keep = seconds;
  post_("assistant.changed", JobId{}, {{"keep_loaded", seconds}});
  return ok_status();
}

Status
Controller::set_assistant_context(std::int64_t tokens)
{
  tokens = tokens > 0 ? std::max<std::int64_t>(tokens, 16384) : 0;
  const fs::path file = _paths.support / "assistant.json";
  Json j = read_settings(file);
  if (!j.is_object()) {
    j = Json::object();
  }
  j["context"] = tokens;
  VALTZ_TRY(write_settings(file, j));
  _assistant_context = tokens;
  post_("assistant.changed", JobId{}, {{"context", tokens}});
  return ok_status();
}

std::vector<std::string>
Controller::thinking_levels(const models::ModelEntry& m) const
{
  const Json th = jget(jget(m.engine, "vpipe", Json::object()), "thinking",
                       Json::object());
  auto levels = jget(th, "levels", std::vector<std::string>{});
  if (levels.empty()) {
    levels = {"off", "on"};
  }
  return levels;
}

std::string
Controller::thinking_of(const models::ModelEntry& m) const
{
  const Json set = jget(read_settings(_paths.support / "assistant.json"),
                        "thinking", Json::object());
  // A line's versions share one: kept under the line's id.
  const std::string& key = m.version_of.empty() ? m.id : m.version_of;
  const auto level = jget<std::string>(
      set, key.c_str(), jget<std::string>(set, m.id.c_str(), ""));
  const auto levels = thinking_levels(m);
  if (std::ranges::find(levels, level) != levels.end()) {
    return level;
  }
  return "off";
}

Status
Controller::set_helper_thinking(const std::string& model,
                                const std::string& level)
{
  const auto* m = _catalog.find(model);
  if (!m) {
    return make_error(Code::NotFound, msg::kUnknownModel,
                      {{"model", model}});
  }
  const auto levels = thinking_levels(*m);
  if (std::ranges::find(levels, level) == levels.end()) {
    std::string list;
    for (const auto& l : levels) {
      list += (list.empty() ? "" : ", ") + l;
    }
    return make_error(Code::InvalidArgument, std::format(
        "{} thinks at {}, not {}", m->name, list, level));
  }
  const fs::path file = _paths.support / "assistant.json";
  Json j = read_settings(file);
  if (!j["thinking"].is_object()) {
    j["thinking"] = Json::object();
  }
  j["thinking"][m->version_of.empty() ? m->id : m->version_of] = level;
  VALTZ_TRY(write_settings(file, j));
  post_("assistant.changed", JobId{},
        {{"thinking", level}, {"model", model}});
  return ok_status();
}

void
Controller::thinking_params_(const models::ModelEntry& m,
                             Json& params) const
{
  const std::string level = thinking_of(m);
  params["disable_thinking"] = level == "off";
  params.erase("reasoning_effort");
  if (level == "low" || level == "medium" || level == "high") {
    params["reasoning_effort"] = level == "high" ? "xhigh" : level;
  }
  // Room for the reasoning, past each reply's own budget (the graph
  // adds it): by how hard it thinks and the model (models::
  // reasoning_room), never below what a model that always reasons
  // writes. The reply's room in the context is fitted after
  // (chat_spec_, the agent's compaction reserve).
  if (const int room = models::reasoning_room(m, level); room > 0) {
    params["reasoning_tokens"] = room;
  } else {
    params.erase("reasoning_tokens");
  }
  // Thinking, the sampler its makers give for it where it differs
  // (engine.vpipe.sampling_thinking: Qwen4's temperature 1.0, top-p
  // 0.95, no presence penalty, against 0.7 / 0.8 / 1.5 without).
  if (level != "off") {
    const Json st = jget(jget(m.engine, "vpipe", Json::object()),
                         "sampling_thinking", Json());
    if (st.is_object() && !st.empty()) {
      params["sampling"] = st;
    }
  }
}

Status
Controller::set_assistant_drafter(const std::string& kind, int bits)
{
  if (kind != "mtp" && kind != "dflash") {
    return make_error(Code::InvalidArgument,
                      std::format("no drafter {} (mtp or dflash)", kind));
  }
  bits = bits == 4 ? 4 : 8;
  const fs::path file = _paths.support / "assistant.json";
  Json j = read_settings(file);
  j["drafter"] = kind;
  j["drafter_bits"] = bits;
  VALTZ_TRY(write_settings(file, j));
  _assistant_drafter = kind;
  _assistant_drafter_bits = bits;
  post_("assistant.changed", JobId{}, {{"drafter", kind}, {"bits", bits}});
  return ok_status();
}

Status
Controller::set_video_every(double seconds)
{
  seconds = seconds > 0 ? std::clamp(seconds, 0.125, 60.0) : 0.0;
  const fs::path file = _paths.support / "assistant.json";
  Json j = read_settings(file);
  if (!j.is_object()) {
    j = Json::object();
  }
  j["video_every"] = seconds;
  VALTZ_TRY(write_settings(file, j));
  _video_every = seconds;
  post_("assistant.changed", JobId{}, {{"video_every", seconds}});
  return ok_status();
}

double
Controller::video_every(double clip_seconds) const
{
  if (_video_every > 0) {
    return _video_every;
  }
  const bool slow = _hw.memory_bandwidth_gbs > 0 &&
                    _hw.memory_bandwidth_gbs < kFastMemoryGbs;
  const double floor = slow ? 2.0 : 1.0;
  // The densest of the offered rates that reads the clip in about its
  // frames (a tenth over: a "10 s" clip runs 10.04).
  const double frames = (slow ? 0.5 : 1.0) * kSummaryFrames * 1.1;
  if (clip_seconds > 0) {
    for (const double every : {0.125, 0.25, 0.5, 1.0}) {
      if (every < floor && clip_seconds / every <= frames) {
        return every;
      }
    }
  }
  return floor;
}

media::PixelSize
Controller::video_frame_most(std::string_view level)
{
  if (level == "highest") {
    return {1152, 640};
  }
  if (level == "high") {
    return {864, 480};
  }
  return {576, 320};
}

Status
Controller::set_video_size(const std::string& level)
{
  if (level != "standard" && level != "high" && level != "highest") {
    return make_error(Code::InvalidArgument, std::format(
        "a video summary's frame size is standard, high or highest, not "
        "'{}'", level));
  }
  const fs::path file = _paths.support / "assistant.json";
  Json j = read_settings(file);
  if (!j.is_object()) {
    j = Json::object();
  }
  j["video_size"] = level;
  VALTZ_TRY(write_settings(file, j));
  _video_size = level;
  post_("assistant.changed", JobId{}, {{"video_size", level}});
  return ok_status();
}

Json
Controller::assistants() const
{
  const auto* pick = models::pick_assistant(_catalog, *_store, _hw);
  const auto* in_use = assistant_model();
  Json list = Json::array();
  for (const auto* listed :
       _catalog.serving(models::Capability::PromptEnhance)) {
    // A line of VERSIONS (a GGUF's quantizations) listed once, under its
    // id, as the version in use -- chosen in Capabilities' pop-up.
    if (listed->role != "assistant" || !listed->version_of.empty()) {
      continue;
    }
    const auto* e = listed->versions.empty() ? listed
                                             : version_in_use(*listed);
    const Json vp = jget(e->engine, "vpipe", Json::object());
    // pick_assistant's measure.
    const bool fits = models::fits_as_assistant(*e, _hw);
    Json row = {{"id", listed->id},
                {"name", e->name},
                {"state", models::to_str(_store->info(*e).state)},
                {"fits", fits},
                {"disk_gb", e->disk_gb},
                {"min_ram_gb", e->min_ram_gb},
                {"rank", e->rank},
                {"by_name", e->by_name},
                {"mtp", jget(vp, "mtp", true)},
                {"sampling", jget(vp, "sampling", Json::object())}};
    // Its context: its own, what this Mac's memory holds (Auto), and
    // what it is given (no more than Settings' Context); installed only.
    if (const auto lc = models::language_context(_store->info(*e).path());
        lc.tokens > 0) {
      row["context"] = {{"model", lc.tokens},
                        {"auto", helper_context_(*e, false)},
                        {"fits", helper_context_fits_(*e)},
                        {"here", helper_context_(*e)},
                        {"kv_bytes", e->context_bytes_per_token > 0
                                         ? static_cast<std::uint64_t>(
                                               e->context_bytes_per_token)
                                         : lc.kv_bytes}};
    }
    // Its thinking: the levels it takes, the one set, whether it reasons
    // whatever is asked (Inkling 2: "off" its least).
    row["thinking"] = {
        {"levels", thinking_levels(*e)},
        {"level", thinking_of(*e)},
        {"always", jget(jget(jget(e->engine, "vpipe", Json::object()),
                             "thinking", Json::object()),
                        "always", false)}};
    // Its MTP drafter shipped apart (engine.vpipe.mtp_drafter, named to
    // the chat), or a draft head the ENGINE finds by itself beside the
    // checkpoint (engine.vpipe.mtp_head: DeepSeek's GGUF's DSpark, the
    // release's mtp.* shards) -- either drafts once it is here.
    if (const auto* d = _catalog.find(jget<std::string>(
            vp, "mtp_drafter", jget<std::string>(vp, "mtp_head", "")))) {
      row["drafter"] = {{"id", d->id},
                        {"name", d->name},
                        {"state", models::to_str(_store->info(*d).state)}};
    }
    if (const auto* d = dflash_drafter_of(*e)) {
      // What it holds beside the model at 8 and 4 bits (catalog
      // engine.vpipe.held_gb): the Drafter pop-up's sizes.
      row["mtp_is_dflash"] = jget(vp, "mtp_is_dflash", false);
      row["dflash"] = {{"id", d->id},
                       {"name", d->name},
                       {"state", models::to_str(_store->info(*d).state)},
                       {"disk_gb", d->disk_gb},
                       {"held_gb", jget(jget(d->engine, "vpipe",
                                             Json::object()),
                                        "held_gb", Json::object())}};
    }
    // Its versions (the quantizations of a GGUF line), the one in use.
    if (!listed->versions.empty()) {
      row["versions"] = model_versions(listed->id);
      row["version"] = e->version;
    }
    list.push_back(std::move(row));
  }
  // A version in use reported as its line: the row it is listed as.
  return {{"choice", _assistant_choice},
          {"auto", pick ? pick->id : std::string()},
          {"using", !in_use ? std::string()
                    : in_use->version_of.empty() ? in_use->id
                                                 : in_use->version_of},
          {"keep_loaded", _assistant_keep},
          {"drafter", _assistant_drafter},
          {"drafter_bits", _assistant_drafter_bits},
          {"context", _assistant_context},
          {"video_every", _video_every},
          {"video_every_now", video_every()},
          {"video_size", _video_size},
          {"memory_bandwidth_gbs", _hw.memory_bandwidth_gbs},
          {"models", std::move(list)},
          {"micro", micro_settings()},
          {"plan_writing", plan_writing()}};
}

const models::ModelEntry*
Controller::micro_model() const
{
  if (_micro_choice == "off") {
    return nullptr;
  }
  const auto here = [&](const models::ModelEntry* m) {
    return m && m->role == "micro" &&
           _store->info(*m).state == models::InstallState::Installed;
  };
  if (!_micro_choice.empty()) {
    if (const auto* m = _catalog.find(_micro_choice); here(m)) {
      return m;
    }
  }
  // Auto: the best ranked one here -- never a download of its own.
  const models::ModelEntry* best = nullptr;
  for (const auto* e : _catalog.serving(models::Capability::MicroAgent)) {
    if (here(e) && (!best || e->rank > best->rank)) {
      best = e;
    }
  }
  return best;
}

Json
Controller::micro_settings() const
{
  const auto* in_use = micro_model();
  Json list = Json::array();
  for (const auto* e : _catalog.serving(models::Capability::MicroAgent)) {
    if (e->role != "micro") {
      continue;
    }
    list.push_back({{"id", e->id},
                    {"name", e->name},
                    {"state", models::to_str(_store->info(*e).state)},
                    {"disk_gb", e->disk_gb},
                    {"min_ram_gb", e->min_ram_gb},
                    {"license", e->license}});
  }
  return {{"model", _micro_choice},
          {"using", in_use ? in_use->id : std::string()},
          {"names", _micro_names},
          {"refine", _micro_refine},
          {"enhance", _micro_enhance},
          {"models", std::move(list)}};
}

Status
Controller::set_micro(const Json& changes)
{
  if (!changes.is_object()) {
    return make_error(Code::InvalidArgument, "micro settings: an object");
  }
  if (changes.contains("model")) {
    const auto id = jget<std::string>(changes, "model", "");
    if (!id.empty() && id != "off") {
      const auto* m = _catalog.find(id);
      if (!m) {
        return make_error(Code::NotFound, msg::kUnknownModel,
                          {{"model", id}});
      }
      if (m->role != "micro") {
        return make_error(Code::InvalidArgument, msg::kNotAMicroAgent,
                          {{"model", m->name}});
      }
    }
  }
  const fs::path file = _paths.support / "assistant.json";
  Json j = read_settings(file);
  Json micro = jget(j, "micro", Json::object());
  if (changes.contains("model")) {
    micro["model"] = jget<std::string>(changes, "model", "");
    _micro_choice = micro["model"].get<std::string>();
  }
  for (const auto& [k, field] :
       {std::pair{"names", &_micro_names},
        std::pair{"refine", &_micro_refine},
        std::pair{"enhance", &_micro_enhance}}) {
    if (changes.contains(k)) {
      *field = jget(changes, k, *field);
      micro[k] = *field;
    }
  }
  j["micro"] = micro;
  VALTZ_TRY(write_settings(file, j));
  post_("assistant.changed", JobId{}, {{"micro", micro_settings()}});
  return ok_status();
}

Json
Controller::plan_writing() const
{
  const auto row = [&](const models::ModelEntry* e, const char* need) {
    return Json{{"id", e->id},
                {"name", e->name},
                {"state", models::to_str(_store->info(*e).state)},
                {"need", need}};
  };
  const auto by_id = [&](const char* id) { return _catalog.find(id); };
  const bool engine = _engine && _engine->available();
  Json f = Json::array();
  // Shots and camera: always (no model) where the engine has the stage.
  f.push_back({{"id", "shots"},
               {"on", true},
               {"switchable", false},
               {"ready", engine && _engine->supports(
                                       engine::kOpDetectShots)},
               {"by", ""},
               {"models", Json::array()}});
  // People: PersonViT and its detector; named by a model that sees.
  {
    Json ms = Json::array();
    const auto* reid = people_model_();
    const auto* vitb = by_id("personvit-msmt-vitb");
    if (const auto* shown = reid ? reid : vitb) {
      ms.push_back(row(shown, "needs"));
      if (const auto* d = shown->requires_models.empty()
                              ? nullptr
                              : _catalog.find(shown->requires_models.front())) {
        ms.push_back(row(d, "needs"));
      }
    }
    // Who names them: the helper where it sees and is here, else what
    // captions pictures here -- else, to download, the small LFM3-VL.
    const Captioner who = captioner_();
    const auto* helper = assistant_model();
    const auto* namer =
        helper && sees_(*helper) &&
                _store->info(*helper).state ==
                    models::InstallState::Installed
            ? helper
        : who.model ? who.model
                    : by_id("lfm3-vl-2b");
    if (namer) {
      ms.push_back(row(namer, "names"));
    }
    f.push_back({{"id", "people"},
                 {"on", _plan_people},
                 {"switchable", true},
                 {"ready", engine && reid != nullptr},
                 {"by", reid ? reid->name : std::string()},
                 {"models", std::move(ms)}});
  }
  // Each shot told: a helper that watches video.
  {
    const auto* m = operation_model_(models::Capability::VideoSummary, "",
                                     assistant_model());
    Json ms = Json::array();
    const bool here =
        m && _store->info(*m).state == models::InstallState::Installed;
    if (m) {
      ms.push_back(row(m, "needs"));
    } else if (const auto* q = by_id("qwen3.5-9b")) {
      ms.push_back(row(q, "needs"));
    }
    f.push_back({{"id", "summary"},
                 {"on", _plan_summary},
                 {"switchable", true},
                 {"ready", engine && here},
                 {"by", here ? m->name : std::string()},
                 {"models", std::move(ms)}});
  }
  // What is said and heard: a speech model, its voice detector, the
  // sound tagger (optional: the sounds alone).
  {
    const auto* m = operation_model_(models::Capability::Transcribe, "");
    const auto* shown = m ? m : by_id("qwen3-asr-0.6b");
    Json ms = Json::array();
    bool ready = engine && m &&
                 _store->info(*m).state == models::InstallState::Installed;
    if (shown) {
      ms.push_back(row(shown, "needs"));
      const Json listen = jget(jget(shown->engine, "vpipe", Json::object()),
                               "listen", Json::object());
      for (const auto& [key, need] :
           {std::pair{"vad", "needs"}, std::pair{"tagger", "optional"}}) {
        const auto id = jget<std::string>(listen, key, "");
        if (const auto* e = id.empty() ? nullptr : _catalog.find(id)) {
          ms.push_back(row(e, need));
          if (std::string_view(need) == "needs" &&
              _store->info(*e).state != models::InstallState::Installed) {
            ready = false;
          }
        }
      }
    }
    f.push_back({{"id", "transcript"},
                 {"on", _plan_transcript},
                 {"switchable", true},
                 {"ready", ready},
                 {"by", ready ? m->name : std::string()},
                 {"models", std::move(ms)}});
  }
  // The voice taken out of the music before it is heard: a vocals
  // separator (BS-RoFormer).
  {
    const auto vocals_split = [](const models::ModelEntry& e) {
      return jget<std::string>(
                 jget(jget(e.engine, "vpipe", Json::object()), "separate",
                      Json::object()),
                 "split", "") == "vocals";
    };
    const auto* m = operation_model_(models::Capability::AudioSeparate, "",
                                     nullptr, vocals_split);
    const bool here =
        m && _store->info(*m).state == models::InstallState::Installed;
    Json ms = Json::array();
    if (const auto* shown = m ? m : by_id("bs-roformer-vocals")) {
      ms.push_back(row(shown, "needs"));
    }
    f.push_back({{"id", "separate"},
                 {"on", _plan_separate},
                 {"switchable", true},
                 {"ready", engine && here},
                 {"by", here ? m->name : std::string()},
                 {"models", std::move(ms)}});
  }
  // The music's tempo: the engine's beat tracker, no model.
  f.push_back({{"id", "tempo"},
               {"on", _plan_tempo},
               {"switchable", true},
               {"ready", engine && _engine->supports(engine::kOpTrackBeats)},
               {"by", ""},
               {"models", Json::array()}});
  // The subtitles and the words on screen: Vision, on this Mac.
  for (const auto& [id, on] : {std::pair{"subtitles", _plan_subtitles},
                               std::pair{"text", _plan_text}}) {
    f.push_back({{"id", id},
                 {"on", on},
                 {"switchable", true},
                 {"ready", true},
                 {"by", ""},
                 {"models", Json::array()}});
  }
  return {{"features", std::move(f)},
          {"every", _plan_every},
          {"every_frames", _plan_every_frames},
          {"size", _plan_size},
          {"language", _plan_language},
          {"video_size", _video_size}};
}

Status
Controller::set_plan_writing(const Json& changes)
{
  if (!changes.is_object()) {
    return make_error(Code::InvalidArgument, "plan writing: an object");
  }
  const fs::path file = _paths.support / "assistant.json";
  Json j = read_settings(file);
  Json pw = jget(j, "plan_writing", Json::object());
  for (const auto& [k, field] :
       {std::pair{"people", &_plan_people},
        std::pair{"summary", &_plan_summary},
        std::pair{"transcript", &_plan_transcript},
        std::pair{"tempo", &_plan_tempo},
        std::pair{"subtitles", &_plan_subtitles},
        std::pair{"text", &_plan_text},
        std::pair{"separate", &_plan_separate}}) {
    if (changes.contains(k)) {
      *field = jget(changes, k, *field);
      pw[k] = *field;
    }
  }
  if (changes.contains("every")) {
    _plan_every = std::clamp(jget(changes, "every", 0.0), 0.0, 60.0);
    pw["every"] = _plan_every;
    _plan_every_frames = 0;
    pw["every_frames"] = 0;
  }
  if (changes.contains("every_frames")) {
    const int n = jget(changes, "every_frames", 0);
    if (n < 0 || n > 64) {
      return make_error(Code::InvalidArgument,
                        "plan writing: every_frames 0 ... 64");
    }
    _plan_every_frames = n;
    pw["every_frames"] = n;
    if (n > 0) {
      _plan_every = 0;
      pw["every"] = 0.0;
    }
  }
  if (changes.contains("size")) {
    const auto s = jget<std::string>(changes, "size", "");
    if (!s.empty() && s != "standard" && s != "high" && s != "highest") {
      return make_error(Code::InvalidArgument,
                        "plan writing: size standard | high | highest");
    }
    _plan_size = s;
    pw["size"] = s;
  }
  if (changes.contains("language")) {
    const auto l = jget<std::string>(changes, "language", "");
    if (l != "en" && l != "zh") {
      return make_error(Code::InvalidArgument,
                        "plan writing: language en | zh");
    }
    _plan_language = l;
    pw["language"] = l;
  }
  j["plan_writing"] = pw;
  VALTZ_TRY(write_settings(file, j));
  post_("assistant.changed", JobId{},
        {{"plan_writing", plan_writing()}});
  return ok_status();
}

Json
Controller::asset_naming() const
{
  const std::string who = summarizer_();
  const models::ModelEntry* m = who == "micro"    ? micro_model()
                                : who == "helper" ? assistant_model()
                                                  : nullptr;
  return {{"generated", names_by_type_() ? "type" : "summary"},
          {"summarizer", who},
          {"model", m ? m->name : std::string()}};
}

Status
Controller::set_asset_naming(const Json& changes)
{
  const fs::path file = _paths.support / "naming.json";
  Json all = read_settings(file);
  if (changes.is_object() && changes.contains("generated")) {
    const auto g = jget<std::string>(changes, "generated", "");
    if (g != "type" && g != "summary") {
      return make_error(Code::InvalidArgument,
                        "generated: \"type\" or \"summary\"");
    }
    all["generated"] = g;
  }
  VALTZ_TRY(write_settings(file, all));
  post_("naming.changed", JobId{}, asset_naming());
  return ok_status();
}

bool
Controller::names_by_type_() const
{
  return jget<std::string>(read_settings(_paths.support / "naming.json"),
                           "generated", "summary") == "type";
}

std::string
Controller::summarizer_() const
{
  // The micro agent where it names (Agentic Helper › Micro Agent), else
  // the Agentic Helper -- each only where it runs here: installed, and
  // run by the engine (with none started -- valtzctl's settings -- by the
  // models alone: nothing is named without one anyway).
  const bool engine = _engine && _engine->available();
  if (_micro_names && micro_model() &&
      (!engine || engine_runs_(models::Capability::MicroAgent))) {
    return "micro";
  }
  const auto* h = assistant_model();
  if (h && _store->info(*h).state == models::InstallState::Installed &&
      (!engine || _engine->supports(engine::kOpChat))) {
    return "helper";
  }
  return {};
}

namespace {

// A kind's word for a result named by its type, in the UI's language.
std::string
kind_word(project::AssetKind k, const std::string& language)
{
  const bool zh = language.starts_with("zh");
  switch (k) {
  case project::AssetKind::Image: return zh ? "图片" : "Image";
  case project::AssetKind::Video: return zh ? "视频" : "Video";
  case project::AssetKind::Audio: return zh ? "音频" : "Audio";
  case project::AssetKind::RefMod: return "RefMod";
  case project::AssetKind::Scene: return zh ? "场景" : "Scene";
  default: return zh ? "素材" : "Asset";
  }
}

}

std::string
Controller::result_name_(project::AssetKind k, std::string words) const
{
  return names_by_type_() ? kind_word(k, _cfg.language) : std::move(words);
}

void
Controller::name_from_prompt_(ProjectId pid, project::Project& p,
                              AssetId made)
{
  auto a = p.asset(made);
  auto r = a.ok() ? p.recipe(a->recipe)
                  : Result<project::Recipe>(a.error());
  if (!r.ok()) {
    return;
  }
  const auto in = std::ranges::find(r->inputs, std::string("prompt"),
                                    &project::RecipeInput::role);
  auto pa = in != r->inputs.end() ? p.asset(in->asset)
                                  : Result<project::Asset>(r.error());
  if (in == r->inputs.end() || !pa.ok() || !is_prompt(*pa) ||
      is_named(*pa)) {
    return;
  }
  // Named by its kind (Settings › General): as it is.
  if (names_by_type_()) {
    return;
  }
  const AssetId prompt = pa->id;
  // Summed up before: by that summary now, numbered as a new asset is.
  if (is_short_named(*pa)) {
    if (auto got = p.rename_unique(made, pa->name, 48, true);
        got.ok() && *got != a->name) {
      post_("assets.changed", JobId{}, {{"project", pid},
                                        {"asset", made},
                                        {"reason", "renamed"}});
    }
    return;
  }
  // Who sums it up: the micro agent where it names, else the helper.
  const std::string who = summarizer_();
  if (who.empty()) {
    return;
  }
  {
    // Being named already (a Start after a Start): this one waits with
    // the others.
    std::lock_guard lk(_naming_mu);
    if (auto it = _naming.find(prompt); it != _naming.end()) {
      it->second.made.emplace_back(made, a->name);
      return;
    }
    _naming[prompt] = Naming{pid, pa->name, {{made, a->name}}};
  }
  const JobId id = JobId::make();
  // Its renames join the request's command: one undo with it.
  if (project::Workspace* w = workspace_(pid)) {
    if (const auto seq = w->undo().recording()) {
      std::lock_guard lk(_job_commands_mu);
      _job_commands[id] = seq;
    }
  }
  auto text = p.read_text(prompt);
  auto job = text.ok()
      ? submit_micro_(
            id, "Name the prompt", assist::micro_name_request(*text), {},
            32,
            [this, id, prompt](std::optional<std::string> reply) {
              Naming n;
              {
                std::lock_guard lk(_naming_mu);
                auto it = _naming.find(prompt);
                if (it == _naming.end()) {
                  return;
                }
                n = std::move(it->second);
                _naming.erase(it);
                ++_naming_writing;
              }
              // Written -- its command ended, `undo` below gone first --
              // before wait_micro lets valtzctl save and end: it saw the
              // naming over as the renames began, and saved too soon.
              struct Writing {
                Controller* c;
                ~Writing()
                {
                  std::lock_guard lk(c->_naming_mu);
                  --c->_naming_writing;
                }
              } writing{this};
              const std::string name =
                  reply ? assist::micro_name(*reply) : std::string();
              project::Project* p = project(n.project);
              if (name.empty() || !p) {
                return;
              }
              // Each still there and as it was named: the person's
              // names, and assets undone away, left alone.
              auto pa = p->asset(prompt);
              const bool rename_prompt = pa.ok() && !is_named(*pa) &&
                                         pa->name == n.was;
              std::vector<AssetId> results;
              for (const auto& [id2, was] : n.made) {
                if (auto m = p->asset(id2); m.ok() && m->name == was) {
                  results.push_back(id2);
                }
              }
              if (!rename_prompt && results.empty()) {
                return;
              }
              // The results first, made unique among the rest; the
              // prompt -- a text, not counted -- by the same name.
              auto undo = join_(n.project, id);
              std::map<AssetId, std::pair<std::string, std::string>> named;
              for (const auto& m : results) {
                const auto was = std::ranges::find(
                    n.made, m, &std::pair<AssetId, std::string>::first);
                if (auto got = p->rename_unique(m, name, 48, true);
                    got.ok()) {
                  named[m] = {was->second, *got};
                  post_("assets.changed", JobId{}, {{"project", n.project},
                                                    {"asset", m},
                                                    {"reason", "renamed"}});
                }
              }
              // The layers that landed showing them -- named after them
              // as they were then -- named so too.
              if (auto all = p->assets(); all.ok() && !named.empty()) {
                for (const auto& c : *all) {
                  const auto renamed = [&](const project::Layer& l) {
                    const auto it = l.source ? named.find(*l.source)
                                             : named.end();
                    return it != named.end() && l.name == it->second.first
                               ? &it->second.second
                               : nullptr;
                  };
                  const bool shows = std::ranges::any_of(
                      c.layers, [&](const project::Layer& l) {
                        return renamed(l) != nullptr;
                      });
                  if (!shows) {
                    continue;
                  }
                  (void)p->update_asset(c.id, [&](project::Asset& r) {
                    for (auto& l : r.layers) {
                      if (const auto* to = renamed(l)) {
                        l.name = *to;
                      }
                    }
                    return ok_status();
                  });
                  post_("assets.changed", JobId{}, {{"project", n.project},
                                                    {"asset", c.id},
                                                    {"reason", "layers"}});
                }
              }
              if (rename_prompt &&
                  p->update_asset(prompt, [&](project::Asset& r) {
                     r.name = name;
                     set_short_named(r, true);
                     return ok_status();
                   }).ok()) {
                post_("assets.changed", JobId{}, {{"project", n.project},
                                                  {"asset", prompt},
                                                  {"reason", "renamed"}});
              }
            },
            who == "helper")
      : Result<JobId>(text.error());
  if (!job.ok()) {
    VALTZ_LOG_INFO("micro", "the prompt is not named: {}",
                   job.error().message);
    std::lock_guard lk(_naming_mu);
    _naming.erase(prompt);
  }
}

Result<std::string>
Controller::ask_micro(std::string text,
                      const std::vector<fs::path>& images,
                      int max_new_tokens)
{
  std::vector<engine::JobInput> shown;
  for (const auto& f : images) {
    shown.push_back({"image", f, {}, {}});
  }
  auto said = std::make_shared<std::promise<std::optional<std::string>>>();
  auto got = said->get_future();
  VALTZ_TRY(submit_micro_(JobId::make(), "Ask", std::move(text),
                          std::move(shown), max_new_tokens,
                          [said](std::optional<std::string> r) {
                            said->set_value(std::move(r));
                          }));
  auto r = got.get();
  if (!r) {
    return make_error(Code::Engine, "the micro agent said nothing");
  }
  return *r;
}

bool
Controller::wait_micro(int timeout_ms)
{
  const auto until = std::chrono::steady_clock::now() +
                     std::chrono::milliseconds(timeout_ms);
  for (;;) {
    {
      std::lock_guard lk(_naming_mu);
      if (_naming.empty() && _naming_writing == 0) {
        return true;
      }
    }
    if (std::chrono::steady_clock::now() >= until) {
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
}

Result<JobId>
Controller::submit_micro_(JobId id, std::string title, std::string text,
                          std::vector<engine::JobInput> images,
                          int max_new_tokens, MicroReply reply,
                          bool on_helper,
                          const models::ModelEntry* helper)
{
  engine::JobSpec spec;
  if (on_helper) {
    // The Agentic Helper, decoded as it is set to (chat_spec_).
    if (!_engine || !_engine->supports(engine::kOpChat)) {
      return make_error(Code::Unsupported, msg::kEngineCannotRun,
                        {{"operation", std::string(engine::kOpChat)}});
    }
    VALTZ_ASSIGN(spec, chat_spec_(id, std::move(text), std::move(images),
                                  max_new_tokens, helper));
  } else {
    const auto* m = micro_model();
    if (!m || !engine_runs_(models::Capability::MicroAgent)) {
      return make_error(Code::Unsupported, msg::kNoMicroAgent);
    }
    VALTZ_ASSIGN(engine::ModelRef ref, resolve_model_(*m, false));
    spec.id = id;
    spec.op = std::string(engine::kOpChat);
    spec.model = ref;
    // Its own sampler (catalog engine.vpipe.sampling: Liquid AI's), kept
    // loaded as the helper is, no drafter, a context its tasks fill a
    // fraction of; without thinking -- a line or three sections.
    const Json vp = jget(m->engine, "vpipe", Json::object());
    spec.params = {{"mtp", false},
                   {"sampling", jget(vp, "sampling", Json::object())},
                   {"keep_loaded", _assistant_keep},
                   {"context_tokens", 16384},
                   {"text", std::move(text)},
                   {"disable_thinking", true},
                   {"max_new_tokens", max_new_tokens}};
    if (const auto d = jget<std::string>(vp, "compute_dtype", "");
        !d.empty()) {
      spec.params["compute_dtype"] = d;
    }
    spec.inputs = std::move(images);
  }
  JobRecord rec;
  rec.id = id;
  rec.op = std::string(engine::kOpChat);
  rec.purpose = "micro";
  rec.title = std::move(title);
  rec.created_ms = project::now_ms();
  _jobs.add(rec);
  auto said = std::make_shared<std::string>();
  engine::JobSink sink = [this, said, reply = std::move(reply)](
                             const engine::JobEvent& ev) {
    switch (ev.kind) {
    case engine::JobEventKind::Started:
      _jobs.update(ev.job,
                   [](JobRecord& r) { r.state = JobState::Running; });
      break;
    case engine::JobEventKind::Output:
      *said = ev.text;
      break;
    case engine::JobEventKind::Finished:
      VALTZ_LOG_INFO("micro", "job {} said: {}", ev.job.str(),
                     std::string(utf8_prefix(one_line(*said), 200)));
      // Its answer, its reasoning left out where it closed: a reasoning
      // model's quotes and drafts read as JSON before its answer (Qwen4
      // writing a plan's actions: the reply read as one of its places).
      if (const std::string after = assist::outside_thinking(*said);
          after.find_first_not_of(" \t\r\n") != std::string::npos) {
        *said = after;
      }
      reply(said->empty() ? std::nullopt
                          : std::optional<std::string>(*said));
      finish_job_(ev.job, JobState::Finished, "");
      break;
    case engine::JobEventKind::Failed:
      reply(std::nullopt);
      finish_job_(ev.job, JobState::Failed, ev.text);
      break;
    case engine::JobEventKind::Cancelled:
      reply(std::nullopt);
      finish_job_(ev.job, JobState::Cancelled, "");
      break;
    default:
      break;
    }
  };
  VALTZ_TRY(_engine->submit(std::move(spec), std::move(sink)));
  return id;
}

std::string
Controller::ReplyForm::apply(std::string prompt) const
{
  if (!lead.empty() && !prompt.empty()) {
    // "{last_shot}": the number of the reply's final [Shot N].
    std::string l = lead;
    if (const auto at = l.find("{last_shot}"); at != std::string::npos) {
      int last = 1;
      for (auto s = prompt.find("[Shot "); s != std::string::npos;
           s = prompt.find("[Shot ", s + 1)) {
        last = std::max(last, std::atoi(prompt.c_str() + s + 6));
      }
      l.replace(at, 11, std::to_string(last));
    }
    prompt = l + "\n\n" + prompt;
  }
  if (!segments.empty() && !prompt.empty()) {
    assist::PromptSegments written = assist::prompt_segments(prompt);
    auto all = segments;
    for (auto& [k, v] : written.segments) {
      all[k] = std::move(v);
    }
    prompt = assist::with_segments(written.body, all);
  }
  return assist::retag(prompt, names);
}

Result<engine::JobSpec>
Controller::chat_spec_(JobId id, std::string text,
                       std::vector<engine::JobInput> images,
                       int max_new_tokens,
                       const models::ModelEntry* model,
                       const OwnChat* own) const
{
  const auto* m = own && own->model ? own->model
                  : model           ? model
                                    : assistant_model();
  if (!m) {
    return make_error(Code::Unsupported, msg::kNoAssistantModel);
  }
  VALTZ_ASSIGN(engine::ModelRef ref, resolve_model_(*m, false));

  engine::JobSpec spec;
  spec.id = id;
  spec.op = std::string(engine::kOpChat);
  spec.model = ref;
  // Without thinking, decoded as the helper is set to.
  spec.params = helper_params_(*m);
  spec.params["text"] = std::move(text);
  // Its thinking as Settings › Agentic Helper sets it for the model
  // (off by default: it answers straight away); what it says after its
  // reasoning is read (outside_thinking).
  thinking_params_(*m, spec.params);
  spec.params["max_new_tokens"] = max_new_tokens;
  // Its makers' way: their system message, their sampler, their
  // thinking -- and room for that thinking past the reply: their
  // request's max_tokens counts the reasoning in it on their server, and
  // at its effort (MiniMax-H3-Image-PE's xhigh) the reasoning alone may
  // run past it.
  if (own) {
    if (!own->system.empty()) { spec.params["system"] = own->system; }
    spec.params["sampling"] = own->sampling;
    spec.params["disable_thinking"] = !own->thinking;
    if (!own->reasoning_effort.empty()) {
      spec.params["reasoning_effort"] = own->reasoning_effort;
    }
    const int room = models::reasoning_room(
        *m, !own->thinking                  ? std::string_view("off")
            : own->reasoning_effort.empty() ? std::string_view("on")
                                            : std::string_view(
                                                  own->reasoning_effort));
    if (room > 0) {
      spec.params["reasoning_tokens"] = room;
    } else {
      spec.params.erase("reasoning_tokens");
    }
  }
  // The reply fitted in the helper's context beside the prompt (assist::
  // reply_room): vpipe stops a reply at the context's end, mid-JSON --
  // read as "could not be read". Refused here when not even half its
  // answer's budget is left. The context as the graph gives it (its
  // default where the model's files say none).
  {
    const std::int64_t ctx = jget<std::int64_t>(spec.params,
                                                "context_tokens", 65536);
    const std::int64_t prompt = assist::prompt_tokens(
        jget<std::string>(spec.params, "text", "") +
            jget<std::string>(spec.params, "system", ""),
        pictures_tokens(images));
    const int reasoning = jget(spec.params, "reasoning_tokens", 0);
    const assist::ReplyRoom rr =
        assist::reply_room(max_new_tokens, reasoning, ctx, prompt);
    if (!rr.fits) {
      return make_error(Code::OutOfMemory, msg::kHelperPromptTooLong,
                        {{"tokens", std::to_string(prompt)},
                         {"context", std::to_string(ctx)}});
    }
    if (rr.answer != max_new_tokens || rr.reasoning != reasoning) {
      VALTZ_LOG_INFO("assist", "reply fitted to the context of {}: ~{} "
                     "read, answer {} (asked {}), reasoning {} (asked {})",
                     ctx, prompt, rr.answer, max_new_tokens, rr.reasoning,
                     reasoning);
      spec.params["max_new_tokens"] = rr.answer;
      if (reasoning > 0) {
        spec.params["reasoning_tokens"] = rr.reasoning;
      }
    }
  }
  spec.inputs = std::move(images);
  return spec;
}

std::optional<Controller::ExpanderChat>
Controller::expander_chat_(const models::ModelEntry& m,
                           std::string_view prompt) const
{
  const Json ex = jget(jget(m.prompting, "enhance", Json::object()),
                       "expander", Json::object());
  const Json files = jget(ex, "generate", Json::object());
  const models::ModelEntry* pe =
      _catalog.find(jget<std::string>(ex, "model", ""));
  if (pe == nullptr || !files.is_object() || files.empty() ||
      _hw.ram_gb() < pe->min_ram_gb) {
    return std::nullopt;
  }
  const auto info = _store->info(*pe);
  if (info.state != models::InstallState::Installed) {
    return std::nullopt;
  }
  // Its own prompts, read where its download put them each time (a few
  // KB): they are MiniMax's, licensed with the model, never Valtz's.
  auto read = [&](const char* key) {
    std::ifstream in(info.dir / jget<std::string>(files, key, ""),
                     std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)),
                       std::istreambuf_iterator<char>());
  };
  std::string system = read("system");
  const std::string task = read("task");
  if (task.empty()) {
    return std::nullopt;
  }
  while (!system.empty() &&
         (system.back() == '\n' || system.back() == '\r')) {
    system.pop_back();
  }
  ExpanderChat out;
  out.chat.model = pe;
  out.chat.system = std::move(system);
  out.chat.thinking = true;
  out.text = assist::py_format(task, prompt);
  // Its request's sampling, thinking and budget, as its script sends
  // them (request_params.json); the release's values where it cannot be
  // read.
  Json rq = Json::object();
  try {
    const std::string t = read("request");
    if (!t.empty()) { rq = Json::parse(t); }
  } catch (...) {
    rq = Json::object();
  }
  for (const char* k : {"temperature", "top_p", "top_k", "min_p",
                        "presence_penalty", "repetition_penalty"}) {
    if (rq.contains(k) && rq[k].is_number()) {
      out.chat.sampling[k] = rq[k];
    }
  }
  if (out.chat.sampling.empty()) {
    out.chat.sampling = {{"temperature", 1.0}, {"top_p", 0.95},
                         {"top_k", 20}};
  }
  out.chat.reasoning_effort =
      jget<std::string>(rq, "reasoning_effort", "xhigh");
  const Json kw = jget(rq, "chat_template_kwargs", Json::object());
  out.chat.thinking = jget(kw, "enable_thinking", true);
  out.max_tokens = jget(rq, "max_tokens", 4096);
  return out;
}

Json
Controller::helper_params_(const models::ModelEntry& m) const
{
  // Decoded with the model's own sampler (catalog engine.vpipe.sampling:
  // Qwen's non-thinking recommendation); MTP drafts under it as it does
  // greedy. Kept loaded as Settings say.
  const Json vp = jget(m.engine, "vpipe", Json::object());
  Json p = {{"mtp", assistant_mtp(m)},
            {"sampling", jget(vp, "sampling", Json::object())},
            {"keep_loaded", _assistant_keep},
            {"max_picture_tokens", kChatPictureTokens}};
  // A long prompt's GEMMs in int8 where the catalog asks (engine.vpipe.
  // i8_prefill: Flash-Next's) -- or, the agent's model, as the Agent's
  // Int8 Prefill says: a prefill of 1,024 rows or more, lossy as a
  // prefill may be; a decode step and a verify untouched.
  bool i8 = jget(vp, "i8_prefill", false);
  if (const int a = agent_i8_prefill_(m); a >= 0) { i8 = a == 1; }
  if (i8) { p["i8_prefill"] = true; }
  // Room for reasoning it writes whatever is asked (Inkling 2's), past
  // each reply's own budget (the graph adds it).
  if (const int r = jget(vp, "reasoning_tokens", 0); r > 0) {
    p["reasoning_tokens"] = r;
  }
  // How its tower reads a clip's frames (catalog engine.vpipe.
  // video_frames: Muse Glimmer's each alone, a token a 28-pixel cell, 256
  // at most), for a summary's frames to be counted as it reads them.
  if (const Json vf = jget(vp, "video_frames", Json());
      vf.is_object()) {
    p["video_frames"] = vf;
  }
  // The dtype it computes in (catalog engine.vpipe.compute_dtype):
  // Ternary-Bonsai's f16, which holds its f16 scales exactly -- 0.0007
  // from the reference's fp32 against bf16's 0.011 (vpipe f34a6ce8).
  if (const auto d = jget<std::string>(vp, "compute_dtype", "");
      !d.empty()) {
    p["compute_dtype"] = d;
  }
  // The agent's model held within the agent's Memory (vpipe's
  // memory_limit_mb, DESIGN §15 0zzd): its expert cache what the limit
  // leaves, every use of it alike -- a model kept warm is handed over at
  // the size it loaded at.
  if (const auto lim = agent_memory_limit_(m); lim > 0) {
    p["memory_limit_mb"] = lim >> 20;
  }
  // And its experts' cache as the Agent's Expert Cache asks (vpipe's
  // expert_cache_mb): at most that, within the Memory and the Mac.
  if (const auto c = agent_expert_cache_(m); c > 0) {
    p["expert_cache_mb"] = c >> 20;
  }
  // Its n-gram table in memory as the Agent's N-gram Table asks (vpipe's
  // ngram_resident): vpipe takes it where the model with every expert and
  // the table fit, else reads its rows from disk as before.
  if (agent_ngram_asked_(m)) {
    p["ngram_resident"] = true;
  }
  // FAR MEMORY for its expert cache (DESIGN §11e): another Mac's memory
  // lent over Thunderbolt, its experts read from there in place of the
  // drive. VALTZ_FAR_MEMORY=<valtz-far params> names a lender by hand.
  // VALTZ_FAR_MEMORY=off: none, paired or not.
  const char* fv = std::getenv("VALTZ_FAR_MEMORY");
  if (fv != nullptr && std::string_view(fv) == "off") {
    // none
  } else if (const char* v = fv; v != nullptr && *v != '\0') {
    Json fp = Json::parse(v, nullptr, false);
    if (fp.is_object()) {
      p["far_memory"] = Json{{"transport", "valtz-far"},
                             {"params", std::move(fp)}};
    } else {
      VALTZ_LOG_WARN("controller", "VALTZ_FAR_MEMORY is not a JSON object");
    }
  } else if (Json fp = far_params_(m); fp.is_object()) {
    p["far_memory"] = Json{{"transport", "valtz-far"},
                           {"params", std::move(fp)}};
  }
  // Its whole context where this Mac holds it (Qwen3.5's and 3.8's
  // 262,144): an agent's long session runs to the model's limit, not
  // ours. Its K/V grows as it fills.
  if (const int n = helper_context_(m); n > 0) {
    p["context_tokens"] = n;
  }
  // A model whose MTP head ships apart (engine.vpipe.mtp_drafter): the
  // drafter's directory, when it is installed.
  if (assistant_mtp(m)) {
    if (const auto* d = _catalog.find(
            jget<std::string>(vp, "mtp_drafter", ""));
        d && _store->info(*d).state == models::InstallState::Installed) {
      p["mtp_model"] = _store->info(*d).path().string();
    }
  }
  // DFlash 2 when chosen and here (it takes over from MTP in text-chat);
  // else MTP, as above.
  if (_assistant_drafter == "dflash") {
    if (const auto* d = dflash_drafter_of(m);
        d && _store->info(*d).state == models::InstallState::Installed) {
      p["draft_model"] = _store->info(*d).path().string();
      p["draft_bits"] = _assistant_drafter_bits;
    }
  } else if (jget(vp, "mtp_is_dflash", false) && assistant_mtp(m)) {
    // No MTP head: its "MTP" is its DFlash 2 drafter as released (catalog
    // mtp_is_dflash, Muse Glimmer's) -- named, so one beside another
    // model (the release's for AtomicChat's) drafts too; held as read.
    if (const auto* d = dflash_drafter_of(m);
        d && _store->info(*d).state == models::InstallState::Installed) {
      p["draft_model"] = _store->info(*d).path().string();
      p["draft_bits"] = 0;
    }
  }
  // Its EYES where its checkpoint carries none (catalog `eyes`: a GGUF's
  // vision tower, the release's), when they are here: named to the chat,
  // wherever the two lie (a link, another models folder).
  if (const auto* e = m.eyes.empty() ? nullptr : _catalog.find(m.eyes);
      e && _store->info(*e).state == models::InstallState::Installed) {
    p["vision_model"] = _store->info(*e).path().string();
  }
  return p;
}

std::uint64_t
Controller::streamed_budget_(const models::ModelEntry& m) const
{
  constexpr std::uint64_t kHeldBack = std::uint64_t{8} << 30;
  std::uint64_t b = _hw.ram_bytes > kHeldBack ? _hw.ram_bytes - kHeldBack
                                              : 0;
  // DeepSeek's: within its share of the GPU's working set too (a Qwen
  // MoE's Auto is the memory's alone -- vpipe's two executors differ).
  if (_hw.gpu_working_set_bytes > 0 && m.expert_cache_gpu_share > 0) {
    b = std::min(b, static_cast<std::uint64_t>(
                        static_cast<double>(_hw.gpu_working_set_bytes) *
                        m.expert_cache_gpu_share));
  }
  if (const auto lim = agent_memory_limit_(m); lim > 0) {
    b = std::min(b, lim);
  }
  return b;
}

std::uint64_t
Controller::asked_budget_(const models::ModelEntry& m) const
{
  std::uint64_t b = streamed_budget_(m);
  // A Qwen MoE's: the larger of Auto's and the GPU's whole working set
  // (from 64 GB Auto's is the larger). DeepSeek keeps its share -- past
  // it, a cache paged per command buffer (46 s a token, measured).
  if (_hw.gpu_working_set_bytes > 0 && m.expert_cache_gpu_share <= 0) {
    b = std::max(b, _hw.gpu_working_set_bytes);
  }
  if (const auto lim = agent_memory_limit_(m); lim > 0) {
    b = std::min(b, lim);
  }
  return b;
}

int
Controller::helper_context_fits_(const models::ModelEntry& m,
                                 std::optional<bool> table) const
{
  // The memory it is counted in: the Mac's, or the agent's Memory.
  std::uint64_t ram = _hw.ram_bytes;
  if (const auto lim = agent_memory_limit_(m); lim > 0) {
    ram = std::min(ram, lim);
  }
  auto lc = models::language_context(_store->info(m).path());
  // A token as vpipe books it where its config cannot say (DeepSeek's
  // ~7.9 KB -- its compressed latents and its indexer's scores -- not the
  // 80 KB its heads read as).
  if (m.context_bytes_per_token > 0) {
    lc.kv_bytes = static_cast<std::uint64_t>(m.context_bytes_per_token);
  }
  const std::uint64_t asked = agent_expert_cache_(m);
  // What it holds beside its context: beside its experts' cache (a model
  // whose experts stream), else -- held whole -- its size on disk
  // (Inkling 2's, its K/V counted as the catalog says).
  const auto rest = static_cast<std::uint64_t>(
      (m.resident_gb > 0 ? m.held_beside_cache_gb()
                         : std::max(0.0, m.disk_gb)) * 1e9);
  const auto floor =
      static_cast<std::uint64_t>(m.expert_cache_floor_gb * 1e9);
  // A context booked as the catalog says (DeepSeek's): vpipe books it
  // whole at the load, before its cache, and takes it from the cache --
  // never under the floor. So the most that fits is what the memory it
  // sizes in leaves past what it holds beside its cache, the cache (the
  // one asked for, kept whole; Auto's, down to its floor) and the working
  // memory: no share held back, the trade being the cache's.
  if (m.context_bytes_per_token > 0) {
    constexpr std::uint64_t kPage = 16;
    constexpr std::uint64_t kLeast = 32768;
    if (lc.tokens <= 0) {
      return 0;
    }
    const std::uint64_t budget =
        asked > 0 ? asked_budget_(m) : streamed_budget_(m);
    const std::uint64_t used =
        rest + std::max(floor, asked) + working_of(m);
    const std::uint64_t left = budget > used ? budget - used : 0;
    const std::uint64_t n = left / lc.kv_bytes / kPage * kPage;
    return static_cast<int>(std::min<std::uint64_t>(
        static_cast<std::uint64_t>(lc.tokens), std::max(n, kLeast)));
  }
  // Else what it holds beside its context: its size on disk -- a Mixture
  // of Experts streaming its experts keeps its cache first, sized after
  // the context (Flash-Next, whose K/V is a dense model's) -- or, with a
  // cache asked for, what it holds beside the cache and the cache, in the
  // memory vpipe sizes it in (as much of it as the budget leaves). The
  // context gets its share of what they leave.
  //
  // A table it reads by row from disk (catalog `ngram_gb`: Flash-Next's
  // 38.4 GB) is held only where the Agent's N-gram Table has vpipe take it
  // (agent_ngram_held_), and counted then alone.
  const bool held_table =
      m.ngram_gb > 0 && (table ? *table : agent_ngram_held_(m));
  const auto table_bytes = static_cast<std::uint64_t>(
      held_table ? 0.0 : m.ngram_gb * 1e9);
  std::uint64_t held =
      static_cast<std::uint64_t>(std::max(0.0, m.disk_gb) * 1e9);
  held = held > table_bytes ? held - table_bytes : 0;
  if (m.resident_gb > 0 && asked > 0) {
    ram = asked_budget_(m);
    const std::uint64_t used = rest + working_of(m);
    const std::uint64_t room = ram > used ? ram - used : 0;
    held = rest + std::max(floor, std::min(asked, room)) +
           static_cast<std::uint64_t>(held_table ? m.ngram_gb * 1e9 : 0.0);
  }
  return models::helper_context(lc, ram, held);
}

int
Controller::helper_context_(const models::ModelEntry& m, bool chosen) const
{
  const int fits = helper_context_fits_(m);
  int n = fits;
  // Auto's, where the model's own is far past what a session needs and
  // the room it takes is the cache's (DeepSeek V4.1 Flash's 131,072 of
  // 1,048,576): no more than the catalog's. Chosen, up to what fits.
  if (m.context_tokens > 0) {
    n = n > 0 ? std::min(m.context_tokens, n) : m.context_tokens;
  }
  // Settings' Context: what fits at most -- more than Auto's where Auto
  // is held below it.
  if (chosen && _assistant_context > 0 && fits > 0) {
    n = static_cast<int>(std::min<std::int64_t>(fits, _assistant_context));
  }
  // VALTZ_HELPER_CONTEXT=<tokens>: less for this run -- an agent's
  // compaction reached by a short session.
  if (const char* v = std::getenv("VALTZ_HELPER_CONTEXT"); v && *v) {
    if (const long long t = std::atoll(v); t > 0 && n > 0) {
      n = static_cast<int>(std::min<long long>(n, t));
    }
  }
  return n;
}

std::string
Controller::plain_caption_(std::string_view text)
{
  // Blank lines and spaces around it dropped; the words as written.
  std::size_t a = 0, b = text.size();
  while (a < b && std::isspace(static_cast<unsigned char>(text[a]))) { ++a; }
  while (b > a && std::isspace(static_cast<unsigned char>(text[b - 1]))) {
    --b;
  }
  return std::string(text.substr(a, b - a));
}

namespace {

// A chat's reply cut off, asked again -- or not (none). Thinking on (the
// helper's own, not a model's makers' way): off, the helper's plain
// sampler back, its reasoning's room given to the answer -- a model that
// always reasons keeps its least. Thinking off and cut at its budget:
// twice the budget, as far as the context leaves (assist::reply_room).
// Cut at the context's end with nothing to give back: none -- it would
// be cut the same way.
std::optional<engine::JobSpec>
retry_cut_reply(engine::JobSpec spec, bool by_context, int floor,
                const Json& plain_sampling, bool own)
{
  Json& p = spec.params;
  const int answer = jget(p, "max_new_tokens", 0);
  const int reasoning = jget(p, "reasoning_tokens", 0);
  const auto ctx = jget<std::int64_t>(p, "context_tokens", 65536);
  const std::int64_t prompt = assist::prompt_tokens(
      jget<std::string>(p, "text", "") + jget<std::string>(p, "system", ""),
      pictures_tokens(spec.inputs));
  assist::ReplyRoom rr;
  if (!own && !jget(p, "disable_thinking", true)) {
    p["disable_thinking"] = true;
    p.erase("reasoning_effort");
    if (plain_sampling.is_object() && !plain_sampling.empty()) {
      p["sampling"] = plain_sampling;
    }
    const int keep = std::min(floor, reasoning);
    rr = assist::reply_room(answer + reasoning - keep, keep, ctx, prompt);
  } else if (by_context) {
    return std::nullopt;
  } else {
    rr = assist::reply_room(answer * 2, reasoning * 2, ctx, prompt);
    if (rr.answer + rr.reasoning <= answer + reasoning) {
      return std::nullopt;
    }
  }
  if (!rr.fits) {
    return std::nullopt;
  }
  p["max_new_tokens"] = rr.answer;
  if (rr.reasoning > 0) {
    p["reasoning_tokens"] = rr.reasoning;
  } else {
    p.erase("reasoning_tokens");
  }
  return spec;
}

}  // namespace

Result<JobId>
Controller::submit_chat_(JobId id, std::string purpose, std::string text,
                         std::vector<engine::JobInput> images,
                         int max_new_tokens, std::string song,
                         ReplyForm form, std::optional<OwnChat> own)
{
  // Written by this Mac's assistant -- or, in a fleet, by a member's
  // when this Mac has none or is busy (DESIGN §11). An enhance by the
  // micro agent where Settings ask (DESIGN §9c), or by a model's own
  // expander (OwnChat): here, never a member's.
  const models::ModelEntry* micro =
      !own && purpose == "enhance" && _micro_enhance ? micro_model()
                                                     : nullptr;
  auto spec = chat_spec_(id, text, images, max_new_tokens, micro,
                         own ? &*own : nullptr);
  const bool here = spec.ok() && _engine->supports(engine::kOpChat);
  const bool local_only = micro != nullptr || own.has_value();
  auto members =
      local_only ? std::vector<Json>()
                 : fleet_candidates_(std::string(engine::kOpChat), {}, here);
  const bool fleet_only =
      !local_only &&
      offload_policy_(engine::kOpChat, "") == fleet::kOffloadAlways;
  if (fleet_only && members.empty()) {
    return make_error(Code::Unsupported, msg::kFleetOnlyNoMember);
  }
  if (members.empty() && !spec.ok()) {
    return spec.error();
  }
  if (members.empty() && !here) {
    return make_error(Code::Unsupported, msg::kEngineCannotRun,
                      {{"operation", std::string(engine::kOpChat)}});
  }

  JobRecord rec;
  rec.id = id;
  rec.op = std::string(engine::kOpChat);
  rec.purpose = purpose;
  rec.title = purpose == "enhance" ? "Enhance prompt" : "Understand request";
  rec.created_ms = project::now_ms();
  _jobs.add(rec);
  post_("job.queued", id, {{"title", rec.title}, {"op", rec.op},
                           {"purpose", purpose}});
  // What the assistant has written so far, and the suggestion read out of
  // it each time it grows (assist.partial): the person watches it come
  // rather than waiting for the whole reply. And its speed, as an agent's
  // turn's (agent::turn_stats): from the request, its first words.
  //
  // A reply CUT OFF -- vpipe's "length" at its budget or the context's
  // end, "error" where its pages ran out -- that does not read is asked
  // ONCE more where it ran here: thinking off, its room the answer's;
  // or, thinking off already, twice the budget the context leaves
  // (retry_cut_reply). Else it fails saying where it was cut
  // (on_chat_event_), not "could not be read" -- the same request
  // tried again would be cut the same way.
  struct Written {
    std::mutex mu;
    std::string text;
    std::string shown;
    std::chrono::steady_clock::time_point asked =
        std::chrono::steady_clock::now();
    double first_ms = -1;
    std::optional<engine::JobSpec> run;  // as it ran here
    engine::JobSink self;                // for the retry
    std::optional<engine::JobSpec> again;
    bool retried = false;
    bool held = false;
    Json plain_sampling;
    int reasoning_floor = 0;
  };
  auto written = std::make_shared<Written>();
  if (spec.ok()) {
    const auto* used = own && own->model ? own->model
                       : micro           ? micro
                                         : assistant_model();
    if (used) {
      written->plain_sampling = jget(helper_params_(*used), "sampling",
                                     Json::object());
      written->reasoning_floor = models::reasoning_room(*used, "off");
    }
  }
  engine::JobSink sink = [this, purpose, song = std::move(song),
                          form = std::move(form), own = own.has_value(),
                          written](const engine::JobEvent& ev) {
    const auto ms = [&] {
      return std::chrono::duration<double, std::milli>(
                 std::chrono::steady_clock::now() - written->asked)
          .count();
    };
    // Its ends: the retry's sink let go (it holds this one's state).
    const auto let_go = [&] {
      engine::JobSink gone;
      std::lock_guard lk(written->mu);
      gone = std::move(written->self);
    };
    if (ev.kind == engine::JobEventKind::Output && purpose == "enhance") {
      const auto finish = jget<std::string>(ev.data, "finish", "");
      if ((finish == "length" || finish == "error") &&
          !read_enhance_reply_(ev.text, song, form).ok()) {
        engine::JobEvent cut = ev;
        bool held = false;
        {
          std::lock_guard lk(written->mu);
          const Json& p = written->run ? written->run->params : Json();
          const auto cap = jget<std::int64_t>(p, "context_tokens", 65536);
          const auto pos = jget<std::int64_t>(ev.data, "ctx_pos", 0);
          const bool by_context =
              finish == "error" || (pos > 0 && pos + 16 >= cap);
          cut.data["cut_by_context"] = by_context;
          cut.data["context_tokens"] = cap;
          cut.data["budget"] = jget(p, "max_new_tokens", 0) +
                               jget(p, "reasoning_tokens", 0);
          if (written->run && !written->retried && written->self) {
            written->again = retry_cut_reply(
                *written->run, by_context, written->reasoning_floor,
                written->plain_sampling, own);
          }
          if (written->again) {
            written->retried = true;
            written->held = true;
            held = true;
          }
          VALTZ_LOG_WARN("assist", "the reply was cut off ({}, ctx_pos {} "
                         "of {}, {} decoded){}", finish, pos, cap,
                         jget(ev.data, "decoded", 0),
                         held ? "; asked again" : "");
        }
        if (held) {
          return;  // asked again as this one finishes
        }
        let_go();
        on_chat_event_(cut, purpose, song, form, Json::object());
        return;
      }
    }
    if (ev.kind == engine::JobEventKind::Finished) {
      std::optional<engine::JobSpec> again;
      engine::JobSink next;
      {
        std::lock_guard lk(written->mu);
        if (written->held) {
          written->held = false;
          again = std::move(written->again);
          written->again.reset();
          next = written->self;
          written->run = again;
          written->text.clear();
          written->shown.clear();
          written->first_ms = -1;
          written->asked = std::chrono::steady_clock::now();
        }
      }
      if (again) {
        const bool thinking_off =
            jget(again->params, "disable_thinking", true);
        post_("assist.retrying", ev.job,
              {{"thinking_off", thinking_off},
               {"max_new_tokens", jget(again->params, "max_new_tokens", 0)}});
        auto st = _engine->submit(std::move(*again), std::move(next));
        if (st.ok()) {
          return;
        }
        engine::JobEvent failed;
        failed.job = ev.job;
        failed.kind = engine::JobEventKind::Failed;
        failed.error = st.error().code;
        failed.text = st.error().message;
        let_go();
        on_chat_event_(failed, purpose, song, form, Json::object());
        return;
      }
    }
    if (ev.kind == engine::JobEventKind::Finished ||
        ev.kind == engine::JobEventKind::Failed ||
        ev.kind == engine::JobEventKind::Cancelled) {
      let_go();
    }
    if (ev.kind == engine::JobEventKind::Text) {
      std::lock_guard lk(written->mu);
      if (written->first_ms < 0) {
        written->first_ms = ms();
      }
    }
    if (ev.kind == engine::JobEventKind::Text && purpose == "enhance") {
      std::string now;
      {
        std::lock_guard lk(written->mu);
        written->text += ev.text;
        // A model that thinks (an expander) streams its reasoning first:
        // only what it says after is the suggestion -- the caption itself
        // where it writes no object.
        const std::string after = assist::outside_thinking(written->text);
        // (A MAGI-2 template's JSON is rendered whole, at its end.)
        std::string part =
            form.magi2 ? std::string()
            : form.vidu ? plain_caption_(after)
                        : assist::partial_enhance_reply(after);
        if (part.empty() && form.plain_caption &&
            after.find('{') == std::string::npos) {
          part = plain_caption_(after);
        }
        now = form.apply(std::move(part));
        if (now.empty() || now == written->shown) {
          now.clear();
        } else {
          written->shown = now;
        }
      }
      if (!now.empty()) {
        post_("assist.partial", ev.job, {{"prompt", std::move(now)}});
      }
    }
    Json stats = Json::object();
    if (ev.kind == engine::JobEventKind::Output) {
      std::lock_guard lk(written->mu);
      stats = agent::turn_stats(ev.data, written->first_ms, ms());
    }
    on_chat_event_(ev, purpose, song, form, stats);
  };
  if (members.empty()) {
    {
      std::lock_guard lk(written->mu);
      written->run = *spec;
      written->self = sink;
    }
    if (auto st = _engine->submit(std::move(*spec), std::move(sink));
        !st.ok()) {
      std::lock_guard lk(written->mu);
      written->self = nullptr;
      return st.error();
    }
    return id;
  }
  fleet::Offer offer{id, std::string(engine::kOpChat), "", rec.title,
                     {{"text", text}, {"max_new_tokens", max_new_tokens}},
                     images};
  std::optional<engine::JobSpec> local;
  if (here && !fleet_only) {
    local = std::move(*spec);
  }
  VALTZ_TRY(run_remote_(std::move(members), std::move(offer),
                        fs::temp_directory_path(), std::move(local),
                        std::move(sink)));
  return id;
}

// An enhancer's reply read -- the helper's, or an external agent's
// written to a brief (apply_enhancement) -- into the prompt, as the
// skill it followed asks: its JSON, a MAGI-2 template's rendered, a
// MOSS-Image draft compiled, a song's own lyrics and the person's
// segments put back.
Result<assist::EnhanceResult>
Controller::read_enhance_reply_(std::string_view raw, const std::string& song,
                                const ReplyForm& form) const
{
  const std::string after = assist::outside_thinking(raw);
  auto r = assist::parse_enhance_reply(after);
  // Nothing read outside its thinking, and the block never closed: the
  // answer written inside it.
  if (!r.ok()) {
    if (const std::string open = assist::open_thinking(raw);
        !open.empty()) {
      if (auto in = assist::parse_enhance_reply(open); in.ok()) {
        r = std::move(in);
      }
    }
  }
  if ((!r.ok() || r->prompt.empty()) && form.plain_caption &&
      !plain_caption_(after).empty()) {
    assist::EnhanceResult e;
    e.prompt = plain_caption_(after);
    r = std::move(e);
  }
  if (form.vidu) {
    // Vidu S3's prompt as its skill writes it -- sections, or Avatar's
    // timeline -- the reply itself (no object of Valtz's around it).
    auto vp = assist::vidu_prompt(after, form.vidu == 1);
    if (vp.ok()) {
      assist::EnhanceResult e;
      e.prompt = std::move(*vp);
      r = std::move(e);
    } else {
      r = vp.error();
    }
  }
  if (form.magi2) {
    // MAGI-2's JSON rendered as its makers' pe_markdown renders it;
    // a reply in another shape refused (its words would be no
    // caption of theirs).
    auto md = assist::magi2_prompt(after, form.magi2 == 2);
    if (md.ok()) {
      assist::EnhanceResult e;
      e.prompt = std::move(*md);
      r = std::move(e);
    } else {
      r = md.error();
    }
  }
  if (form.canvas.first > 0) {
    // A MOSS-Image draft -- a caption, or a layout -- compiled for
    // the picture's canvas, as its skill's script compiles it; a
    // reply in another shape (a helper ignoring the skill) read as
    // any other.
    if (auto j = assist::extract_json_object(raw); j.ok()) {
      auto p = assist::moss_image_prompt(*j, form.canvas.first,
                                         form.canvas.second);
      if (p.ok()) {
        assist::EnhanceResult e;
        e.prompt = std::move(*p);
        e.title = jget<std::string>(*j, "title", "");
        r = std::move(e);
      } else if (!r.ok() || r->prompt.empty()) {
        r = p.error();
      }
    }
  }
  if (r.ok()) {
    if (!song.empty()) {
      r->prompt = assist::keep_song_lyrics(r->prompt, song,
                                           form.song_style == "caption");
    }
    r->prompt = form.apply(std::move(r->prompt));
  }
  return r;
}

void
Controller::on_chat_event_(const engine::JobEvent& ev,
                           const std::string& purpose,
                           const std::string& song, const ReplyForm& form,
                           const Json& stats)
{
  switch (ev.kind) {
  case engine::JobEventKind::Started:
    _jobs.update(ev.job, [](JobRecord& r) { r.state = JobState::Running; });
    post_("job.started", ev.job, {{"engine", ev.text}});
    break;
  case engine::JobEventKind::Text:
    post_("job.text", ev.job, {{"text", ev.text}});
    break;
  case engine::JobEventKind::Output:
    if (purpose == "enhance") {
      auto r = read_enhance_reply_(ev.text, song, form);
      if (r.ok()) {
        // An Atlas enhance node's: its prompt made.
        enhance_node_done_(ev.job, r->prompt);
        plan_enhance_done_(ev.job, r->prompt);
        Json d = Json(*r);
        if (!stats.empty()) {
          d["stats"] = stats;
        }
        post_("assist.enhanced", ev.job, std::move(d));
      } else {
        // The detail (why the reply did not parse) is for the log. A
        // reply cut off (submit_chat_) says where it was cut: at its
        // budget, or at the context's end.
        // What it wrote, for the log: past its thinking, its start --
        // a reply that did not parse is triaged from it.
        {
          const std::string after = assist::outside_thinking(ev.text);
          VALTZ_LOG_WARN("assist",
                         "unreadable reply: {} ({} bytes, {} past its "
                         "thinking): {}",
                         r.error().message, ev.text.size(), after.size(),
                         utf8_prefix(after.empty() ? ev.text : after,
                                     4000));
        }
        enhance_node_failed_(ev.job);
        const auto finish = jget<std::string>(ev.data, "finish", "");
        Json d;
        if (finish == "length" || finish == "error") {
          const bool ctx = jget(ev.data, "cut_by_context", false);
          const auto n = ctx ? jget<std::int64_t>(ev.data, "context_tokens",
                                                  0)
                             : jget<std::int64_t>(
                                   ev.data, "budget",
                                   jget<std::int64_t>(ev.data, "decoded",
                                                      0));
          d = message_fields(ctx ? msg::kEnhanceCutAtContext
                                 : msg::kEnhanceCutAtBudget,
                             {{"tokens", std::to_string(n)}});
          d["code"] = "cut_off";
        } else {
          d = message_fields(msg::kEnhanceUnreadable);
          d["code"] = "corrupt";
        }
        d["raw"] = ev.text;
        post_("job.failed", ev.job, d);
      }
    } else if (purpose == "intent") {
      auto r = assist::parse_intent_reply(ev.text);
      if (r.ok()) {
        post_("assist.intent", ev.job, Json(*r));
      }
    }
    break;
  case engine::JobEventKind::Finished:
    finish_job_(ev.job, JobState::Finished, "");
    post_("job.finished", ev.job);
    break;
  case engine::JobEventKind::Failed: {
    enhance_node_failed_(ev.job);
    finish_job_(ev.job, JobState::Failed, ev.text);
    Json d = {{"code", to_str(ev.error)}, {"message", ev.text}};
    if (const auto key = jget<std::string>(ev.data, "key", "");
        !key.empty()) {
      d["key"] = key;
      d["args"] = jget(ev.data, "args", Json::object());
    }
    post_("job.failed", ev.job, d);
    break;
  }
  case engine::JobEventKind::Cancelled:
    enhance_node_failed_(ev.job);
    finish_job_(ev.job, JobState::Cancelled, "");
    post_("job.cancelled", ev.job);
    break;
  default:
    break;
  }
}

Result<JobId>
Controller::enhance_prompt(EnhancePromptRequest req)
{
  VALTZ_ASSIGN(EnhanceChat c, enhance_chat_(std::move(req)));
  return submit_chat_(JobId::make(), "enhance", std::move(c.text),
                      std::move(c.images), c.max_tokens, std::move(c.song),
                      std::move(c.form), std::move(c.own));
}

// ENHANCE BY THE CLIENT (DESIGN §9e): what the helper would be sent, for
// an external agent to write instead -- the skill file whole, apart, and
// the task with the skill's place marked, so it is read once.
Result<Controller::EnhanceBrief>
Controller::enhance_brief(EnhancePromptRequest req)
{
  VALTZ_ASSIGN(EnhanceChat c, enhance_chat_(std::move(req)));
  EnhanceBrief b;
  b.id = "brief-" + JobId::make().str();
  b.skill = c.skill;
  b.skill_text = c.skill_text;
  b.task = std::move(c.text);
  if (!c.skill_text.empty()) {
    // The skill as the task holds it (its trailing space trimmed).
    std::string_view whole = c.skill_text;
    while (!whole.empty() &&
           std::isspace(static_cast<unsigned char>(whole.back()))) {
      whole.remove_suffix(1);
    }
    const auto at = whole.empty() ? std::string::npos : b.task.find(whole);
    if (at != std::string::npos) {
      b.task.replace(at, whole.size(),
                     std::format("[The prompt-writing skill \"{}\" goes "
                                 "here, whole: it is `skill` beside this "
                                 "task.]",
                                 c.skill));
    } else if (c.form.magi2) {
      b.task = std::format(
          "[Follow the prompt-writing template \"{}\" -- `skill` beside "
          "this task -- whole: its {{user_input_text}} is the request "
          "below, its {{variation_seed}} empty.]\n\n{}",
          c.skill, c.request);
    } else if (c.own) {
      // A model's own expander: its system message, the task its user
      // turn.
      b.task = std::format("[Your instructions: the prompt-writing skill "
                           "\"{}\", `skill` beside this task.]\n\n{}",
                           c.skill, b.task);
    }
  }
  for (const auto& in : c.images) {
    b.pictures.push_back(in.path);
  }
  b.max_tokens = c.max_tokens;
  {
    std::lock_guard lk(_briefs_mu);
    // A few kept: a brief not answered within the session's next ones
    // is gone (asked again).
    while (_briefs.size() >= 64) {
      auto oldest = _briefs.begin();
      for (auto it = _briefs.begin(); it != _briefs.end(); ++it) {
        if (it->second.made_ms < oldest->second.made_ms) {
          oldest = it;
        }
      }
      _briefs.erase(oldest);
    }
    _briefs[b.id] = {std::move(c.song), std::move(c.form),
                     project::now_ms()};
  }
  return b;
}

Result<assist::EnhanceResult>
Controller::apply_enhancement(const std::string& brief,
                              std::string_view reply)
{
  KeptBrief k;
  {
    std::lock_guard lk(_briefs_mu);
    const auto it = _briefs.find(brief);
    if (it == _briefs.end()) {
      return make_error(Code::NotFound,
                        std::format("no brief '{}': ask for another "
                                    "(enhance_prompt)",
                                    brief));
    }
    k = it->second;
  }
  return read_enhance_reply_(reply, k.song, k.form);
}

Json
Controller::prompt_skills(const models::ModelEntry& m) const
{
  // Each use its makers' guide is for (generate, edit, a clip opening on
  // a picture: first) -- and a model's own expander's.
  Json out = Json::array();
  const Json en = jget(m.prompting, "enhance", Json::object());
  if (!en.is_object()) {
    return out;
  }
  for (const auto& [use, v] : en.items()) {
    if (!v.is_string() || v.get<std::string>().empty()) {
      continue;
    }
    const std::string name = v.get<std::string>();
    if (!prompt_skill_text(m, name).empty()) {
      out.push_back({{"use", use}, {"skill", name}});
    }
  }
  if (en.contains("expander")) {
    if (auto ex = expander_chat_(m, ""); ex && !ex->chat.system.empty()) {
      out.push_back({{"use", "generate"},
                     {"skill", jget<std::string>(en["expander"], "model",
                                                 "expander")},
                     {"expander", true}});
    }
  }
  return out;
}

std::string
Controller::prompt_skill_text(const models::ModelEntry& m,
                              const std::string& skill) const
{
  const Json en = jget(m.prompting, "enhance", Json::object());
  if (en.is_object() && en.contains("expander") &&
      jget<std::string>(en["expander"], "model", "") == skill) {
    auto ex = expander_chat_(m, "");
    return ex ? ex->chat.system : std::string();
  }
  if (skill == "magi2-t2v" || skill == "magi2-i2v") {
    return assist::magi2_request(skill == "magi2-i2v", "{user_input_text}");
  }
  return skill_text(skill);
}

Result<Controller::EnhanceChat>
Controller::enhance_chat_(EnhancePromptRequest req)
{
  // Auto's pick for what Start would make: a clip from references is
  // its video `edit` list's (Ref2VA), as generate_video picks.
  const bool clip_refs = req.target == "video" &&
                         (!req.references.empty() || req.continue_from);
  // Sound with a voice in its row to clone: speech (Auto's audio
  // `edit` list), as generate_audio picks.
  bool voice = false;
  int voices = 0;
  if (req.target == "audio" && req.project) {
    if (project::Project* vp = project(*req.project)) {
      for (const auto& id : req.row.empty() ? req.references : req.row) {
        const bool v = voiced_(*vp, id);
        voice = voice || v;
        voices += v;
      }
    }
  }
  if (req.model == "auto") {
    req.model.clear();
    const char* op = clip_refs || voice ? "edit" : "generate";
    for (const auto& a : auto_models()) {
      if (a.modality == req.target && a.op == op) {
        req.model = a.chosen;
      }
    }
  }
  const models::ModelEntry* m =
      req.model.empty() ? nullptr : _catalog.find(req.model);
  project::Project* p = req.project ? project(*req.project) : nullptr;
  std::vector<AssetId> row = req.row;
  if (row.empty()) {
    if (req.base) {
      row.push_back(*req.base);
    }
    if (req.last) {
      row.push_back(*req.last);
    }
    row.insert(row.end(), req.references.begin(), req.references.end());
  }
  // Valtz's own segments (assist/segments.h) are not the helper's to
  // rewrite: kept, and put back after the suggestion unless it writes
  // its own (ReplyForm::apply).
  assist::PromptSegments segs = assist::prompt_segments(req.prompt);
  req.prompt = std::move(segs.body);
  // Its tags as mentions of what they name (none: dropped).
  if (p) {
    VALTZ_ASSIGN(PromptForm pf, prompt_form_(*p, req.prompt,
                                             req.inline_pictures, row,
                                             false));
    req.prompt = pf.text;
    req.inline_pictures = pf.inline_media;
  }
  if (assist::prompt_words(req.prompt).empty()) {
    return make_error(Code::InvalidArgument, msg::kPromptEmpty);
  }
  std::vector<AssetId> pictures;
  if (p) {
    pictures = edit_pictures_(*p, req.base, req.references);
  }
  const bool edit = m && m->has(models::Capability::ImageEdit) &&
                    (req.mode == "edit" ||
                     (req.mode == "auto" && !pictures.empty()));
  // The language and the form chosen, where the model reads both.
  const auto offered = [&](const char* key, std::string& v) {
    const Json of = m ? jget(m->prompting, key, Json::array())
                      : Json::array();
    if (std::ranges::find(of, Json(v)) == of.end()) {
      v.clear();
    }
  };
  offered("languages", req.language);
  offered("formats", req.format);
  const std::string in_language = assist::language_note(req.language);
  // A picture written up by its makers' own expander where it is here
  // and this Mac holds it (MiniMax-H3-Image-PE, 32 GB): its prompts, its
  // thinking, its caption and ratio -- not the helper's. Edits stay the
  // helper's: MiniMax publishes the edit expander as a prompt only.
  if (m && !edit && req.target == "image") {
    if (auto ex = expander_chat_(*m, req.prompt)) {
      EnhanceChat c;
      c.form.segments = std::move(segs.segments);
      c.form.plain_caption = true;
      c.text = std::move(ex->text);
      if (!in_language.empty()) { c.text += "\n\n" + in_language; }
      c.max_tokens = ex->max_tokens;
      c.skill = jget<std::string>(
          jget(jget(m->prompting, "enhance", Json::object()), "expander",
               Json::object()),
          "model", "expander");
      c.skill_text = ex->chat.system;
      c.own = std::move(ex->chat);
      return c;
    }
  }
  // A clip written to its makers' own templates (MAGI-2-preview's: words
  // alone, or opening on a picture), sent as their enhancer sends them --
  // the template, the request in its place, one message, the picture
  // beside it -- and the JSON it asks for rendered as their pe_markdown
  // renders it (assist/magi2.h). Their reply budget too.
  if (m && req.target == "video") {
    const Json en = jget(m->prompting, "enhance", Json::object());
    bool opens = false;
    std::vector<engine::JobInput> shown;
    if (p && req.base && !jget<std::string>(en, "first", "").empty()) {
      auto a = p->asset(*req.base);
      if (a.ok() && a->kind == project::AssetKind::Image) {
        if (auto t = thumbnail(*req.project, *req.base, 1024); t.ok()) {
          shown.push_back({"image", *t, {}, {}});
          opens = true;
        }
      }
    }
    const auto skill =
        jget<std::string>(en, opens ? "first" : "generate", "");
    if (skill == "magi2-t2v" || skill == "magi2-i2v") {
      // The words alone: no inline picture's placeholder.
      std::string words = req.prompt;
      for (std::size_t at = words.find("\xEF\xBF\xBC");
           at != std::string::npos; at = words.find("\xEF\xBF\xBC", at)) {
        words.erase(at, 3);
      }
      EnhanceChat c;
      c.form.segments = std::move(segs.segments);
      c.form.magi2 = skill == "magi2-i2v" ? 2 : 1;
      c.text = assist::magi2_request(c.form.magi2 == 2, words);
      if (c.form.magi2 == 2) {
        c.images = std::move(shown);
      }
      if (!in_language.empty()) { c.text += "\n\n" + in_language; }
      c.max_tokens = 16384;
      // Their template IS the skill, the request in its place.
      c.skill = skill;
      c.skill_text = assist::magi2_request(c.form.magi2 == 2,
                                           "{user_input_text}");
      c.request = std::move(words);
      return c;
    }
    // A Vidu S3 clip written to its makers' agent skill (downloaded:
    // assist/vidu.h) -- told the clip's length and which picture is which
    // label, shown them in that order; its reply the prompt itself.
    if ((skill == "vidu-s3-avatar" || skill == "vidu-s3-editing") && p) {
      if (std::string text = skill_text(skill); !text.empty()) {
        const Json d = jget(jget(m->engine, "vpipe", Json::object()),
                            "defaults", Json::object());
        const int asked = req.frames > 0 ? req.frames
                          : req.seconds > 0
                              ? static_cast<int>(std::lround(
                                    req.seconds * 24)) + 1
                              : jget(d, "frames", 121);
        VALTZ_ASSIGN(ViduInputs in, vidu_inputs_(*req.project, *p, *m, row,
                                                 asked, false));
        std::vector<engine::JobInput> pics;
        const auto show = [&](const AssetId& id) {
          if (auto t = thumbnail(*req.project, id, 1024); t.ok()) {
            pics.push_back({"image", *t, {}, {}});
            return true;
          }
          return false;
        };
        assist::ViduBrief b;
        b.avatar = in.avatar;
        b.seconds = in.duration;
        if (in.avatar ? in.picture.has_value() : in.clip.has_value()) {
          b.first_shown = show(in.avatar ? in.picture->id : in.clip->id);
        }
        for (const auto& id : in.pictures) {
          b.references += show(id) ? 1 : 0;
        }
        b.request = assist::prompt_words(req.prompt);
        EnhanceChat c;
        c.form.segments = std::move(segs.segments);
        c.form.vidu = in.avatar ? 1 : 2;
        c.text = assist::vidu_request(text, b);
        if (!in_language.empty()) { c.text += "\n\n" + in_language; }
        c.images = std::move(pics);
        // A timeline's segments run to some 600 tokens each.
        c.max_tokens = in.avatar && !assist::vidu_one_segment(b.seconds)
                           ? 8192 : 4096;
        c.skill = skill;
        c.skill_text = std::move(text);
        return c;
      }
    }
  }

  assist::EnhanceRequest er;
  er.target = req.target;
  er.style = req.style;
  er.size = req.size;
  er.seconds = req.seconds;
  er.language = req.language;
  er.format = req.format;
  er.scope = req.scope;
  er.speech = m && m->has(models::Capability::TextToSpeech);
  er.sound_effect =
      m && jget<std::string>(jget(jget(m->engine, "vpipe", Json::object()),
                                  "song", Json::object()),
                             "kind", "song") == "effect";
  er.voice = voice;
  // A script of several speakers (Drama 3): how many voices it is given.
  if (er.speech && jget(jget(jget(m->engine, "vpipe", Json::object()),
                             "speech", Json::object()),
                        "speakers", 1) > 1) {
    er.speakers = true;
    er.voices = voices;
  }
  // Translated only for a model that reads English alone.
  er.english = m && jget<std::string>(m->prompting, "language", "") ==
                        "english";
  // The model's makers' rewriter when they publish one; a skill of
  // Valtz's own (YuE2's song writer) or an extension's.
  const std::string skill = m ? jget<std::string>(
      jget(m->prompting, "enhance", Json::object()),
      edit ? "edit" : "generate", "") : std::string();
  if (m) {
    er.system = skill_text(skill);
  }
  // MOSS-Image's skill has an agent write a JSON draft and run a script
  // on it: here the helper replies with the draft, and Valtz compiles it
  // (on_chat_event_) for the picture's own canvas -- the size asked for,
  // else the model's -- since a layout's boxes are that picture's pixels.
  ReplyForm form{};
  form.segments = std::move(segs.segments);
  if (skill == "moss-image" && !er.system.empty()) {
    int w = 0, h = 0;
    if (std::sscanf(req.size.c_str(), "%dx%d", &w, &h) != 2 || w <= 0 ||
        h <= 0) {
      const Json d = jget(jget(m->engine, "vpipe", Json::object()),
                          "defaults", Json::object());
      w = jget(d, "width", 1024);
      h = jget(d, "height", 1024);
    }
    auto grid = [](int v) { return std::max(16, (v + 8) / 16 * 16); };
    form.canvas = {grid(w), grid(h)};
    er.skill_note = std::format(
        "Valtz runs this skill for you, and there are no files, no shell "
        "and no script here: reply with the draft ITSELF and nothing else "
        "-- one JSON object, no prose, no code fence. A caption: "
        "{{\"caption\": \"...\"}}. A Layout: the draft as "
        "references/layout.md describes it, with \"width\": {0}, "
        "\"height\": {1} -- the picture is made at exactly {0} x {1} "
        "pixels, so every box is drawn on that canvas. Valtz checks and "
        "compiles it as scripts/compile_prompt.py does; what it makes is "
        "MOSS-Image's prompt.",
        form.canvas.first, form.canvas.second);
  }
  // A song's description in lines (MiniMax-Music3's caption).
  if (m) {
    form.song_style = jget<std::string>(
        jget(jget(m->engine, "vpipe", Json::object()), "song",
             Json::object()),
        "style", "");
  }
  const int most = m ? max_pictures(*m) : 0;
  er.prompt = assist::tag_pictures(
      req.prompt, inline_numbers(req.inline_pictures, pictures, req.base,
                                 most),
      edit && m ? jget<std::string>(m->prompting, "reference_tag", "")
                : std::string());
  // A rewriter that reads pictures is shown them, in the model's order.
  std::vector<engine::JobInput> images;
  if (edit && p && !er.system.empty()) {
    for (const auto& id : pictures) {
      if (static_cast<int>(images.size()) >= most) {
        break;
      }
      auto path = p->media_path(id);
      auto v = p->version(id);
      if (path.ok() && v.ok()) {
        images.push_back({"image", *path, v->content, v->info});
      }
    }
    er.pictures = static_cast<int>(images.size());
  }
  // A clip written to MiniMax H3's own guide (an extension's H3 may
  // name it too): what the guide leaves to the writer -- the mode, the
  // length, the references by the model's names -- a reply a section
  // at a time, and those names put back as the row's tags. Any other
  // skill keeps its own reply (docs/EXTENSIONS.md).
  const bool clip_skill = req.target == "video" && m &&
                          !er.system.empty() &&
                          (skill == "minimax-h3-base" ||
                           skill == "minimax-h3-ref");
  if (clip_skill) {
    clip_request_(p, *m, req, row, er, images, form);
  }
  // Its instructions ask for a long description, reasoned toward first
  // (a full-reference clip's runs to 500 words and more); a song's, for
  // its lyrics. A picture with no skill of its own (Krea 2, FLUX.2
  // klein, P-H3-Image) 1,024: its JSON and a long caption -- P-H3-Image
  // reads long ones, and Chinese takes more tokens a word -- where 512
  // left ~180 written of a 512 budget for English alone. Fitted to the
  // helper's context as it is sent (chat_spec_).
  const int tokens = clip_skill || form.canvas.first > 0 ? 4096
                     : !er.system.empty()   ? 2048
                     : er.target == "audio" ? 1536
                                            : 1024;
  // A song's own lyrics are the person's words: kept as written,
  // whatever the reply did with them.
  EnhanceChat c;
  c.text = assist::build_enhance_prompt(er);
  c.images = std::move(images);
  c.max_tokens = tokens;
  c.song = er.target == "audio" && !er.speech ? er.prompt : "";
  c.form = std::move(form);
  if (!er.system.empty()) {
    c.skill = skill;
    c.skill_text = er.system;
  }
  return c;
}

Result<std::vector<double>>
Controller::sampled_frames_(ProjectId pid, project::Project& p, AssetId id,
                            double from, double to, double every,
                            std::vector<engine::JobInput>& images)
{
  VALTZ_ASSIGN(fs::path src, rendered_(pid, id, 0, 0));
  VALTZ_ASSIGN(ContentHash key, render_key_(p, id, 0, 0));
  VALTZ_ASSIGN(media::PixelSize size,
               media::sampled_size(src, video_frame_most(_video_size), 32));
  // Drawn into memory in one read of the part, then each frame kept in
  // the cache as a file of its own (a chat reads files), by the clip's
  // rendering, the part, the rate and the size.
  const std::size_t bytes = static_cast<std::size_t>(size.width) *
                            static_cast<std::size_t>(size.height) * 3;
  std::vector<std::vector<std::uint8_t>> frames;
  std::vector<double> times;
  VALTZ_TRY(media::sample_movie(
      src, every, size,
      [&](std::int64_t, double t) -> Result<media::FrameBuffer> {
        frames.emplace_back(bytes);
        times.push_back(t);
        return media::FrameBuffer{frames.back().data(), bytes, {}};
      },
      [](std::int64_t) { return ok_status(); }, from, to));
  const std::string tag =
      std::format("enhance-{}x{}-{:.3f}-{:.3f}-{:.4f}", size.width,
                  size.height, from, to, every);
  std::vector<double> shown;
  for (std::size_t i = 0; i < frames.size(); ++i) {
    auto out = cached_(
        pid, cache::CacheStore::key_for(key, std::format("{}-{}.jpg", tag, i)),
        [&](const fs::path& o) {
          return media::write_planar_jpeg(frames[i].data(), size, o);
        });
    if (!out.ok()) {
      return out.error();
    }
    images.push_back({"image", *out, {}, {}});
    shown.push_back(times[i]);
  }
  return shown;
}

void
Controller::clip_request_(
    project::Project* p, const models::ModelEntry& m,
    const EnhancePromptRequest& req, const std::vector<AssetId>& row,
    assist::EnhanceRequest& er, std::vector<engine::JobInput>& images,
    ReplyForm& form)
{
  auto& names = form.names;
  const Json vp = jget(m.engine, "vpipe", Json::object());
  const Json defaults = jget(vp, "defaults", Json::object());
  const double fps = req.fps > 0 ? req.fps : jget(defaults, "fps", 24.0);
  const int frames =
      req.frames > 0 ? req.frames : jget(defaults, "frames", 124);
  er.seconds = fps > 0 ? frames / fps : 0;
  // Where each of the row's media is, as the prompt box tags it.
  auto row_tag = [&](const std::string& id) -> std::string {
    if (!p) {
      return {};
    }
    std::map<project::AssetKind, int> seen;
    for (const auto& r : row) {
      auto a = p->asset(r);
      if (!a.ok()) {
        continue;
      }
      const int n = seen[a->kind]++;
      if (r.str() != id) {
        continue;
      }
      using K = project::AssetKind;
      const auto k = a->kind == K::Image   ? assist::RefKind::Image
                     : a->kind == K::Video ? assist::RefKind::Video
                     : a->kind == K::Audio ? assist::RefKind::Audio
                                           : assist::RefKind::Other;
      return k == assist::RefKind::Other ? std::string()
                                         : assist::ref_tag(k, n);
    }
    return {};
  };
  auto seconds_of = [&](AssetId id) {
    auto v = p->version(id);
    return v.ok() ? v->info.duration.seconds() : 0.0;
  };
  // What the assistant is shown: a picture as it looks, a frame of a
  // clip (its thumbnail, from the managed cache) -- it cannot watch one.
  auto show = [&](AssetId id) -> bool {
    auto path = thumbnail(*req.project, id, 512);
    if (!path.ok()) {
      return false;
    }
    images.push_back({"image", *path, {}, {}});
    return true;
  };
  // CLIPS are shown as Summarize Video reads one (2026-12-13): a frame
  // of each was not enough -- the prompt said what the clip did not.
  // The part the video model reads, at the Video Summary's rate (Auto by
  // that part's length, or Settings') and frame size; every clip's frames
  // within two fifths of the helper's context, the rate thinned evenly
  // where they would not fit.
  const models::ModelEntry* helper =
      _micro_enhance && micro_model() ? micro_model() : assistant_model();
  const int context = helper ? helper_context_(*helper) : 0;
  const auto most = video_frame_most(_video_size);
  // (Counted as the prompt's fit counts them: chat_spec_.)
  const auto per_frame = assist::picture_tokens(most.width, most.height);
  const double budget = static_cast<double>(std::max<std::int64_t>(
      8, context > 0 ? context * 2 / 5 / per_frame : 64));
  double thin = 1.0;  // every clip's rate times this
  auto every_for = [&](double span) { return video_every(span) * thin; };
  auto plan = [&](const std::vector<double>& spans) {
    double frames = 0;
    for (const double sp : spans) {
      if (sp > 0) {
        frames += std::ceil(sp / video_every(sp));
      }
    }
    thin = frames > budget ? frames / budget : 1.0;
  };
  auto clock = [](double t) { return std::format("{:.2f} s", t); };
  // A clip's part [from, to) shown, its frames in order; "" where none
  // could be drawn.
  auto show_part = [&](AssetId id, double from, double to) -> std::string {
    const double every = every_for(to - from);
    const auto first = images.size() + 1;
    auto times = sampled_frames_(*req.project, *p, id, from, to, every,
                                 images);
    if (!times.ok() || times->empty()) {
      if (!times.ok()) {
        VALTZ_LOG_WARN("controller", "enhance: {} not sampled: {}",
                       id.str(), times.error().message);
      }
      return {};
    }
    const auto last = images.size();
    if (last == first) {
      return std::format("image {} shown above, at {}", first,
                         clock(times->front()));
    }
    return std::format(
        "images {}-{} shown above, its frames in order as it plays, one "
        "every {:.3g} s, from {} (image {}) to {} (image {})",
        first, last, every, clock(times->front()), first,
        clock(times->back()), last);
  };
  auto clip_seconds = [&](AssetId id) -> double {
    if (!p) {
      return 0;
    }
    auto a = p->asset(id);
    auto n = a.ok() ? clip_frames_(*p, *a)
                    : Result<std::pair<std::int64_t, Rational>>(a.error());
    if (n.ok() && n->first > 0 && n->second.num > 0) {
      return static_cast<double>(n->first) / n->second.to_double();
    }
    return seconds_of(id);
  };
  // A CONTINUED clip is shown where it ends, not its thumbnail (a frame
  // ~10% in -- a timeline's first): the part read sampled, then its LAST
  // frame, so the assistant writes on from there and not from what the
  // clip showed before (reported, 2026-12-07). `tail`: the part read, in
  // seconds. The last frame 512 at most, as a thumbnail's.
  struct Shown {
    std::string part;  // the part read, sampled ("" none)
    int last = 0;      // the last frame's image
  };
  auto show_end = [&](AssetId id, double tail) -> Shown {
    Shown shown;
    if (!p) {
      return shown;
    }
    auto a = p->asset(id);
    if (!a.ok()) {
      return shown;
    }
    auto n = clip_frames_(*p, *a);
    auto key = render_key_(*p, id, 0, 0);
    if (!n.ok() || n->first <= 0 || !key.ok()) {
      return shown;
    }
    const double rate = n->second.num > 0 ? n->second.to_double() : 24.0;
    const std::int64_t last = n->first - 1;
    const std::int64_t from = std::clamp<std::int64_t>(
        last + 1 - std::llround(tail * rate), 0, last);
    auto frame = [&](std::int64_t f) -> int {
      auto out = cached_(
          *req.project,
          cache::CacheStore::key_for(
              *key, std::format("enhance-frame-{}-512.jpg", f)),
          [&](const fs::path& o) -> Status {
            VALTZ_ASSIGN(fs::path png,
                         rendered_frame_(*req.project, id, 0, f, 0));
            return media::write_thumbnail(png, media::MediaType::Image,
                                          512, o);
          });
      if (!out.ok()) {
        return 0;
      }
      images.push_back({"image", *out, {}, {}});
      return static_cast<int>(images.size());
    };
    // The part read up to its last frame -- two samples of it at least,
    // else the last frame alone.
    const double span = static_cast<double>(last - from) / rate;
    if (span >= 2 * every_for(span)) {
      shown.part = show_part(id, static_cast<double>(from) / rate,
                             static_cast<double>(last) / rate);
    }
    shown.last = frame(last);
    return shown;
  };
  auto said_end = [](const Shown& shown) -> std::string {
    if (!shown.last) {
      return {};
    }
    std::string s = " (";
    if (!shown.part.empty()) {
      s += std::format("the part read: {}; ", shown.part);
    }
    return s + std::format("its LAST frame, where the target video "
                           "begins: image {}, shown above)",
                           shown.last);
  };
  auto is_picture = [&](AssetId id) {
    auto a = p->asset(id);
    return a.ok() && a->kind == project::AssetKind::Image;
  };
  // Each mention as the model names its medium; the rest dropped, as
  // generate_video drops them.
  std::map<std::string, std::string> tag_of;
  const Json fmt = jget(m.prompting, "reference_tags", Json::object());
  if (m.has(models::Capability::ReferenceToVideo)) {
    er.video_mode = "Ref2VA";
    // Past 768P, drafted and refined on another model (FL2VA, which reads
    // no references): the reply tells it in words too, the refine's
    // segment (DESIGN §4q) -- a continuation's too, regenerated as the
    // clip it continues was (DESIGN §4e).
    {
      const Json rg = jget(jget(m.engine, "vpipe", Json::object()),
                           "regenerate", Json());
      int w = 0, h = 0;
      const auto* re = rg.is_object() ? refiner_of_(m) : nullptr;
      const auto base = re ? jget<std::string>(
                                 jget(jget(re->engine, "vpipe",
                                           Json::object()),
                                      "regenerate", Json::object()),
                                 "base", "")
                           : std::string();
      er.regenerate =
          re && !base.empty() && base != m.id &&
          std::sscanf(req.size.c_str(), "%dx%d", &w, &h) == 2 &&
          std::min(w, h) > jget(rg, "above", 768);
    }
    GenerateVideoRequest v;
    v.references = req.references;
    v.continue_from = req.continue_from;
    v.whole = req.whole;
    auto media = p ? video_references_(*p, v, m, fps)
                   : Result<Json>(Json::object());
    // A row the model cannot take is Start's to say; written without.
    const Json list = media.ok() ? jget(*media, "list", Json::array())
                                 : Json::array();
    const auto sound = media.ok() ? jget<std::string>(*media, "sound", "")
                                  : std::string();
    // The part of each clip the video model reads: a reference cut to
    // the clip's length unless kept whole, a continued clip's tail.
    auto read_of = [&](const Json& e, AssetId id) -> double {
      const double whole = clip_seconds(id);
      if (jget<std::string>(e, "role", "") == "continue") {
        const int tf = jget(e, "tail_frames", 0);
        return std::min(whole, (tf > 0 ? tf : 22) / fps);
      }
      return jget(e, "whole", false) || er.seconds <= 0
                 ? whole
                 : std::min(whole, er.seconds);
    };
    {
      std::vector<double> spans;
      for (const auto& e : list) {
        const auto id = AssetId::parse(jget<std::string>(e, "asset", ""));
        if (id && jget<std::string>(e, "kind", "") == "video") {
          spans.push_back(read_of(e, *id));
        }
      }
      plan(spans);
    }
    int audio = 0;
    // The summary's task types (the guide's), as each is used here.
    bool continues = false, guided = false, reused = false, heard = false;
    for (const auto& e : list) {
      const auto id = AssetId::parse(jget<std::string>(e, "asset", ""));
      if (!id) {
        continue;
      }
      auto a = p->asset(*id);
      if (!a.ok()) {
        continue;
      }
      const auto kind = jget<std::string>(e, "kind", "");
      const std::string tag = jget<std::string>(
          jget(*media, "tags", Json::object()), id->str().c_str(), "");
      tag_of[id->str()] = tag;
      if (const auto t = row_tag(id->str()); !t.empty() && !tag.empty()) {
        names.emplace_back(tag, t);
      }
      std::string line;
      if (kind == "refmod") {
        // Latents alone: nothing of it can be shown here. What it says
        // it is, its makers' words.
        guided = true;
        line = std::format("{}: a stored reference (RefMod), \"{}\"", tag,
                           a->name);
        if (auto v = p->version(*id); v.ok()) {
          for (const auto& mm : jget(v->info.refmod, "members",
                                     Json::array())) {
            const auto d = jget<std::string>(mm, "description", "");
            if (!d.empty()) {
              line += std::format(" -- {}", d);
              break;
            }
          }
        }
        line += " -- its subjects to follow, each used defined as a "
                "<Subject N> in it";
      } else if (kind == "image") {
        guided = true;
        line = std::format("{}: a picture, \"{}\"", tag, a->name);
        if (show(*id)) {
          line += std::format(" (image {} shown above)", images.size());
        }
        line += " -- who or what to show, defined as a <Subject N> in it; "
                "not a frame of the video";
      } else if (kind == "video") {
        line = std::format("{}: a clip, \"{}\"", tag, a->name);
        if (const double s = seconds_of(*id); s > 0) {
          line += std::format(", {:.1f} s", s);
        }
        const bool cont = jget<std::string>(e, "role", "") == "continue";
        if (cont) {
          line += said_end(show_end(*id, read_of(e, *id)));
        } else if (const double rd = read_of(e, *id);
                   rd > 0 && p) {
          const auto part = show_part(*id, 0, rd);
          if (!part.empty()) {
            line += std::format(" ({}, the part the video model reads: "
                                "{})",
                                rd < clip_seconds(*id) - 0.05
                                    ? std::format("its first {}",
                                                  clock(rd))
                                    : std::string("all of it"),
                                part);
          } else if (show(*id)) {
            line += std::format(" (a frame of it: image {} shown above)",
                                images.size());
          }
        } else if (show(*id)) {
          line += std::format(" (a frame of it: image {} shown above)",
                              images.size());
        }
        if (cont) {
          continues = heard = true;
          const double tail = jget(e, "tail_frames", 0) / fps;
          line += std::format(
              " -- the clip the target video continues from: it picks up "
              "where it ends, after its LAST frame (its last {:.2f} "
              "seconds are read); what the clip already showed is not "
              "to be written again", tail);
        } else {
          guided = true;
          line += " -- its subjects, motion or camera to follow, each "
                  "used defined as a <Subject N> in it";
        }
        if (jget(e, "audio", false)) {
          line += std::format("; its sound is <Audio {}>", ++audio);
        }
      } else {
        ++audio;
        line = std::format("{}: a sound, \"{}\"", tag, a->name);
        if (const double s = seconds_of(*id); s > 0) {
          line += std::format(", {:.1f} s", s);
        }
        if (req.reference_sound && id->str() == sound) {
          reused = true;
          line += " -- the video's soundtrack, copied whole (audio "
                  "reuse: fully_copy)";
        } else {
          heard = true;
          line += " -- followed, not copied: a voice's timbre, a song's "
                  "style or tempo, as the request says (audio reference)";
        }
      }
      er.references.push_back(std::move(line));
    }
    std::string tasks;
    auto task = [&](bool on, const char* t) {
      if (on) {
        tasks += (tasks.empty() ? "" : " + ") + std::string(t);
      }
    };
    task(continues, "video continuation");
    task(guided || list.empty(), "reference generation");
    task(reused, "audio reuse");
    task(heard, "audio reference");
    er.video_tasks = tasks;
  } else if (p && req.continue_from &&
             jget(jget(vp, "continuation", Json::object()), "guide", Json())
                 .is_object()) {
    // CONTINUED through the clip's tail (FL2VA's guide, DESIGN §4e): a
    // clip from words that picks up where that one ends -- told so, and
    // shown a frame of it; what it showed is not to be written again.
    er.video_mode = "T2VA";
    auto c = p->asset(*req.continue_from);
    std::string line = std::format(
        "The target video CONTINUES the clip \"{}\": it picks up exactly "
        "where that clip ends, the same subjects, place, light, camera and "
        "sound carried on -- write what happens next, not what the clip "
        "already showed",
        c.ok() ? c->name : std::string());
    const int guide = jget(jget(jget(vp, "continuation", Json::object()),
                                "guide", Json::object()),
                           "frames", 22);
    plan({guide / fps});
    line += said_end(show_end(*req.continue_from, guide / fps));
    er.references.push_back(std::move(line));
  } else if (p && req.base && req.last &&
             m.has(models::Capability::ImageToVideo) &&
             jget(vp, "first_frame", false) &&
             jget(vp, "last_frame", false) && is_picture(*req.base) &&
             is_picture(*req.last)) {
    er.video_mode = "FL2VA";
    // The guide's FL2VA instruction, word for word -- its pictures bare,
    // as that case names them; the last shot's number is the reply's
    // (ReplyForm::apply).
    const std::string named = keyframe_tag(m, true);
    const std::string tags[] = {numbered(named, 1), numbered(named, 2)};
    form.lead = std::format(
        "How the reference pictures align with the target video — {} "
        "(from Shot 1) aligns with the 0.00-second mark of the target "
        "video; {} (from Shot {{last_shot}}) aligns with the {:.2f}-second "
        "mark of the target video.",
        tags[0], tags[1], er.seconds);
    const AssetId ends[] = {*req.base, *req.last};
    for (int i = 0; i < 2; ++i) {
      tag_of[ends[i].str()] = tags[i];
      if (const auto t = row_tag(ends[i].str()); !t.empty()) {
        names.emplace_back(tags[i], t);
      }
      std::string line = std::format(
          "{}: the picture the video {}, \"{}\"", tags[i],
          i == 0 ? "opens on (its first frame)"
                 : "ends on (its last frame)",
          p->asset(ends[i])->name);
      if (show(ends[i])) {
        line += std::format(" -- image {} shown above", images.size());
      }
      er.references.push_back(std::move(line));
    }
  } else if (p && !req.base && req.last &&
             m.has(models::Capability::ImageToVideo) &&
             jget(vp, "last_frame", false) && is_picture(*req.last)) {
    er.video_mode = "L2VA";
    // The guide's L2VA instruction, word for word: the picture it ends
    // on is <Picture 1>, of the reply's final shot.
    const std::string tag = numbered(keyframe_tag(m, false), 1);
    form.lead = std::format(
        "How the reference pictures align with the target video — {} "
        "(from [Shot {{last_shot}}]) aligns with the {:.2f}-second mark "
        "of the target video.",
        tag, er.seconds);
    tag_of[req.last->str()] = tag;
    if (const auto t = row_tag(req.last->str()); !t.empty()) {
      names.emplace_back(tag, t);
    }
    std::string line = std::format(
        "{}: the picture the video ends on (its last frame), \"{}\"", tag,
        p->asset(*req.last)->name);
    if (show(*req.last)) {
      line += std::format(" -- image {} shown above", images.size());
    }
    er.references.push_back(std::move(line));
  } else if (p && req.base && m.has(models::Capability::ImageToVideo) &&
             jget(vp, "first_frame", false)) {
    auto a = p->asset(*req.base);
    if (a.ok() && a->kind == project::AssetKind::Image) {
      er.video_mode = "I2VA";
      std::string tag = jget<std::string>(fmt, "image", "<Picture {n}>");
      if (const auto at = tag.find("{n}"); at != std::string::npos) {
        tag.replace(at, 3, "1");
      }
      // The guide's I2VA instruction, word for word: Valtz's to write.
      form.lead = std::format("For the target video, at 0.00 seconds into "
                              "the target video, {} (from [Shot 1]) is "
                              "fully referenced.", tag);
      tag_of[req.base->str()] = tag;
      if (const auto t = row_tag(req.base->str()); !t.empty()) {
        names.emplace_back(tag, t);
      }
      std::string line =
          std::format("{}: the picture the video opens on, \"{}\"", tag,
                      a->name);
      if (show(*req.base)) {
        line += std::format(" -- image {} shown above", images.size());
      }
      er.references.push_back(std::move(line));
    } else {
      er.video_mode = "T2VA";
    }
  } else {
    er.video_mode = "T2VA";
  }
  std::vector<std::string> tags;
  for (const auto& id : req.inline_pictures) {
    auto it = id ? tag_of.find(id->str()) : tag_of.end();
    tags.push_back(it != tag_of.end() ? it->second : std::string());
  }
  er.prompt = assist::tag_inline(req.prompt, tags);
  er.pictures = static_cast<int>(images.size());
}

std::vector<AssetId>
Controller::edit_pictures_(project::Project& p,
                           const std::optional<AssetId>& base,
                           const std::vector<AssetId>& refs)
{
  auto is_picture = [&](AssetId id) {
    auto a = p.asset(id);
    return a.ok() && a->kind == project::AssetKind::Image;
  };
  std::vector<AssetId> out;
  const bool b = base && is_picture(*base);
  if (b) {
    out.push_back(*base);
  }
  for (const auto& ref : refs) {
    if (is_picture(ref) && !(b && ref == *base)) {
      out.push_back(ref);
    }
  }
  return out;
}

Result<JobId>
Controller::detect_intent(std::string text,
                          std::vector<assist::Attachment> atts,
                          bool use_model)
{
  JobId id = JobId::make();
  post_("assist.intent", id, Json(assist::heuristic_intent(text, atts)));
  const auto* m = use_model ? assistant_model() : nullptr;
  if (m && _store->info(*m).state == models::InstallState::Installed) {
    auto r = submit_chat_(id, "intent",
                          assist::build_intent_prompt(text, atts));
    if (!r.ok()) {
      VALTZ_LOG_WARN("assist", "intent model unavailable: {}",
                     r.error().message);
    }
  }
  return id;
}

// ---- generation -------------------------------------------------------

// ---- prompts ------------------------------------------------------------

bool
Controller::is_prompt(const project::Asset& a)
{
  return a.kind == project::AssetKind::Text &&
         std::ranges::find(a.tags, std::string("prompt")) != a.tags.end();
}

// A RefMod asset's references (media/refmod.h, DESIGN §4s): its members'
// kinds -- "image", "video", "audio" -- in its order, from its probe.
std::vector<std::string>
Controller::refmod_kinds_(project::Project& p, AssetId id)
{
  std::vector<std::string> out;
  if (auto v = p.version(id); v.ok()) {
    for (const auto& m : jget(v->info.refmod, "members", Json::array())) {
      out.push_back(jget<std::string>(m, "kind", ""));
    }
  }
  return out;
}

std::string
Controller::refmod_words_(project::Project& p, AssetId id)
{
  auto v = p.version(id);
  if (v.ok()) {
    const Json& rm = v->info.refmod;
    for (const auto& m : jget(rm, "members", Json::array())) {
      if (auto d = one_line(jget<std::string>(m, "description", ""));
          !d.empty()) {
        return d;
      }
    }
    if (auto n = one_line(jget<std::string>(rm, "name", "")); !n.empty()) {
      return n;
    }
  }
  auto a = p.asset(id);
  return a.ok() ? fs::path(a->name).stem().string() : std::string();
}

// What a RefMod is named by in the prompt: its first picture's or clip's
// label, else its first sound's.
static assist::RefKind
refmod_ref_kind(const std::vector<std::string>& kinds)
{
  for (const auto& k : kinds) {
    if (k == "image") { return assist::RefKind::Image; }
    if (k == "video") { return assist::RefKind::Video; }
  }
  return kinds.empty() ? assist::RefKind::Other : assist::RefKind::Audio;
}

Result<Controller::PromptForm>
Controller::prompt_form_(project::Project& p, const std::string& prompt,
                         const std::vector<std::optional<AssetId>>&
                             inline_media,
                         const std::vector<AssetId>& row, bool bound)
{
  // The row's kinds, for the tags' places in it.
  std::vector<assist::RefKind> kinds;
  for (const auto& id : row) {
    auto a = p.asset(id);
    using K = project::AssetKind;
    kinds.push_back(!a.ok()                ? assist::RefKind::Other
                    : a->kind == K::Image ? assist::RefKind::Image
                    : a->kind == K::Video ? assist::RefKind::Video
                    : a->kind == K::Audio ? assist::RefKind::Audio
                    : a->kind == K::RefMod
                        ? refmod_ref_kind(refmod_kinds_(p, id))
                        : assist::RefKind::Other);
  }
  // Each mention where its medium sits now (its first place).
  std::vector<int> mentions;
  for (const auto& m : inline_media) {
    int at = -1;
    for (std::size_t i = 0; m && i < row.size(); ++i) {
      if (row[i] == *m) {
        at = static_cast<int>(i);
        break;
      }
    }
    mentions.push_back(at);
  }
  PromptForm f;
  f.positional = assist::positional_prompt(prompt, mentions, kinds);
  if (bound) {
    if (const auto un = assist::unbound_ref_tags(f.positional, kinds);
        !un.empty()) {
      return make_error(Code::InvalidArgument, msg::kPromptRefUnbound,
                        {{"tag", un.front()}});
    }
  }
  std::vector<int> at;
  f.text = assist::mention_form(f.positional, kinds, {}, &at);
  for (int i : at) {
    f.inline_media.push_back(
        i >= 0 ? std::optional<AssetId>(row[static_cast<std::size_t>(i)])
               : std::nullopt);
  }
  return f;
}

Result<project::RecipeInput>
Controller::capture_prompt_(project::Project& p, ProjectId pid,
                            const std::string& text,
                            std::optional<AssetId> from,
                            const std::string& person)
{
  // Pinned to the version it is now: what was made from it says which.
  auto pinned = [&](AssetId id) -> Result<project::RecipeInput> {
    VALTZ_ASSIGN(project::Asset a, p.asset(id));
    return project::RecipeInput{"prompt", id, a.head};
  };
  auto told = [&](AssetId id, const char* reason) {
    post_("assets.changed", JobId{}, {{"project", pid},
                                      {"asset", id},
                                      {"reason", reason}});
  };
  const std::string name = words_name(text);
  // The person's name for it, if they gave one: the prompt it is is
  // named so, whichever it is.
  const std::string given(utf8_prefix(one_line(person), 200));
  auto give = [&](const project::Asset& a) -> Status {
    if (given.empty() || (a.name == given && is_named(a))) {
      return ok_status();
    }
    VALTZ_TRY(p.update_asset(a.id, [&](project::Asset& r) {
      r.name = given;
      set_named(r, true);
      return ok_status();
    }));
    told(a.id, "renamed");
    return ok_status();
  };
  if (from) {
    auto a = p.asset(*from);
    if (a.ok() && is_prompt(*a)) {
      if (auto cur = p.read_text(*from); cur.ok() && *cur == text) {
        VALTZ_TRY(give(*a));
        return pinned(*from);
      }
      // Nothing made from it yet: it is still a draft, changed in place
      // -- named by its words, unless the person named it.
      if (auto deps = p.dependents(*from, false); deps.ok() &&
                                                  deps->empty()) {
        VALTZ_TRY(retext_prompt_(p, *from, text));
        if (given.empty() && !is_named(*a)) {
          (void)p.update_asset(*from, [&](project::Asset& r) {
            r.name = name;
            set_short_named(r, false);
            return ok_status();
          });
        }
        VALTZ_TRY(give(*a));
        told(*from, "edited");
        return pinned(*from);
      }
    }
  }
  // A text that is not a prompt -- a transcript, a summary -- given as
  // the prompt (an Atlas generate node's) with these very words: itself,
  // pinned, so what was made is made from it.
  if (from) {
    auto a = p.asset(*from);
    if (a.ok() && a->kind == project::AssetKind::Text && !is_prompt(*a)) {
      if (auto cur = p.read_text(*from); cur.ok() && *cur == text) {
        return pinned(*from);
      }
    }
  }
  // The same words captured before: that prompt, not another.
  VALTZ_ASSIGN(auto all, p.assets());
  for (const auto& a : all) {
    if (is_prompt(a)) {
      if (auto t = p.read_text(a.id); t.ok() && *t == text) {
        VALTZ_TRY(give(a));
        return pinned(a.id);
      }
    }
  }
  if (!given.empty()) {
    VALTZ_ASSIGN(project::Asset a,
                 p.add_text(given, text, {"prompt", kNamedTag}));
    told(a.id, "defined");
    return pinned(a.id);
  }
  VALTZ_ASSIGN(project::Asset a, p.add_text(name, text, {"prompt"}));
  told(a.id, "defined");
  return pinned(a.id);
}

Result<AssetId>
Controller::capture_prompt(ProjectId pid, const std::string& prompt,
                           const std::vector<std::optional<AssetId>>&
                               inline_media,
                           const std::vector<AssetId>& row,
                           std::optional<AssetId> from,
                           const std::string& name)
{
  auto undo = command_(pid, "prompt.capture");
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  // Tags that name nothing yet are kept: a form, filled in later.
  VALTZ_ASSIGN(PromptForm f, prompt_form_(*p, prompt, inline_media, row,
                                          /*bound=*/false));
  if (assist::prompt_words(f.positional).empty() &&
      assist::find_ref_tags(f.positional).empty()) {
    return make_error(Code::InvalidArgument, msg::kPromptEmpty);
  }
  VALTZ_ASSIGN(project::RecipeInput in,
               capture_prompt_(*p, pid, f.positional, from, name));
  return in.asset;
}

Status
Controller::set_prompt_text(ProjectId pid, AssetId id,
                            const std::string& text)
{
  auto undo = command_(pid, "prompt.text", id);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(id));
  if (!is_prompt(a)) {
    return make_error(Code::InvalidArgument, msg::kNotAPrompt,
                      {{"name", a.name}});
  }
  VALTZ_ASSIGN(auto deps, p->dependents(id, false));
  if (!deps.empty()) {
    return make_error(Code::InvalidArgument, msg::kPromptInUse,
                      {{"name", a.name}});
  }
  VALTZ_TRY(retext_prompt_(*p, id, text));
  // Named by its words -- unless the person named it.
  if (!is_named(a)) {
    (void)p->rename_asset(id, words_name(text));
  }
  post_("assets.changed", JobId{}, {{"project", pid},
                                    {"asset", id},
                                    {"reason", "edited"}});
  return ok_status();
}

Result<AssetId>
Controller::new_prompt(ProjectId pid)
{
  auto undo = command_(pid, "prompt.new");
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  // Named apart first: renamed to its own name, it would keep it.
  VALTZ_ASSIGN(project::Asset a, p->add_text("", "", {"prompt"}));
  (void)p->rename_unique(a.id, "Prompt", 0, /*numbered=*/true);
  post_("assets.changed", JobId{}, {{"project", pid},
                                    {"asset", a.id},
                                    {"reason", "defined"}});
  return a.id;
}

Result<AssetId>
Controller::duplicate_prompt(ProjectId pid, AssetId id)
{
  auto undo = command_(pid, "prompt.duplicate", id);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset src, p->asset(id));
  if (!is_prompt(src)) {
    return make_error(Code::InvalidArgument, msg::kNotAPrompt,
                      {{"name", src.name}});
  }
  VALTZ_ASSIGN(std::string text, p->read_text(id));
  std::vector<std::string> tags = {"prompt"};
  if (is_named(src)) {
    tags.push_back(kNamedTag);
  }
  VALTZ_ASSIGN(project::Asset a, p->add_text("", text, tags));
  (void)p->rename_unique(a.id, src.name, 0, /*numbered=*/true);
  if (!src.folder.empty()) {
    (void)p->update_asset(a.id, [&](project::Asset& r) {
      r.folder = src.folder;
      return ok_status();
    });
  }
  post_("assets.changed", JobId{}, {{"project", pid},
                                    {"asset", a.id},
                                    {"reason", "defined"}});
  return a.id;
}

Status
Controller::retext_prompt_(project::Project& p, AssetId id,
                           const std::string& text)
{
  VALTZ_ASSIGN(project::Asset a, p.asset(id));
  if (a.origin != project::Origin::Derived) {
    VALTZ_TRY(p.update_text(id, text));
    return ok_status();
  }
  // A derived prompt's words are a build of its recipe as it is: its
  // inputs as they resolve now, so it stays fresh, its upstream kept.
  VALTZ_ASSIGN(project::Recipe r, p.recipe(a.recipe));
  VALTZ_ASSIGN(auto inputs, p.resolve_inputs(r));
  const fs::path out =
      p.blobs().tmp_dir() / (AssetId::make().str() + ".txt");
  {
    std::ofstream f(out, std::ios::binary);
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!f) {
      return make_error(Code::Io,
                        std::format("cannot write {}", out.string()));
    }
  }
  project::Project::BuildRecord b;
  b.recipe = std::move(r);
  b.inputs = std::move(inputs);
  b.output = out;
  b.info.type = media::MediaType::Text;
  b.info.uti = "public.utf8-plain-text";
  VALTZ_TRY(p.commit_build(id, std::move(b)));
  return ok_status();
}

std::vector<AssetId>
Controller::bound_references(ProjectId pid, AssetId id) const
{
  std::vector<AssetId> out;
  const project::Project* p = project(pid);
  if (!p) {
    return out;
  }
  // Through enhancements of it (each made from one prompt), to the
  // binding: a few steps at most.
  for (int depth = 0; depth < 16; ++depth) {
    auto a = p->asset(id);
    if (!a.ok() || a->kind != project::AssetKind::Text ||
        a->origin != project::Origin::Derived || a->recipe.is_nil()) {
      return out;
    }
    auto r = p->recipe(a->recipe);
    if (!r.ok()) {
      return out;
    }
    if (r->op == kBindOp) {
      for (const auto& in : r->inputs) {
        if (in.role == "reference" && p->asset(in.asset).ok()) {
          out.push_back(in.asset);
        }
      }
      return out;
    }
    if (r->op != kEnhanceOp || r->inputs.empty()) {
      return out;
    }
    id = r->inputs.front().asset;
  }
  return out;
}

Result<AssetId>
Controller::bind_prompt_(project::Project& p, ProjectId pid, AssetId prompt,
                         const std::vector<AssetId>& refs)
{
  VALTZ_ASSIGN(project::Asset src, p.asset(prompt));
  if (src.kind != project::AssetKind::Text) {
    return make_error(Code::InvalidArgument, msg::kGenerateTakesPrompt,
                      {{"name", src.name}});
  }
  VALTZ_ASSIGN(std::string words, p.read_text(prompt));
  project::Recipe r;
  r.op = kBindOp;
  r.inputs.push_back({"prompt", prompt, 0});
  for (const auto& a : refs) {
    if (auto x = p.asset(a); !x.ok()) {
      return x.error();
    }
    r.inputs.push_back({"reference", a, 0});
  }
  VALTZ_ASSIGN(project::Asset b,
               p.define_derived(words_name(words), project::AssetKind::Text,
                                std::move(r), 64, /*numbered=*/true));
  VALTZ_TRY(p.update_asset(b.id, [&](project::Asset& a) {
    a.tags.push_back("prompt");
    a.tags.push_back("bound");
    a.folder = src.folder;
    return ok_status();
  }));
  VALTZ_TRY(retext_prompt_(p, b.id, words));
  post_("assets.changed", JobId{}, {{"project", pid},
                                    {"asset", b.id},
                                    {"reason", "defined"}});
  return b.id;
}

void
Controller::enhance_node_done_(JobId job, const std::string& words)
{
  EnhanceNodeJob e;
  {
    std::lock_guard lk(_enhance_nodes_mu);
    auto it = _enhance_nodes.find(job);
    if (it == _enhance_nodes.end()) {
      return;
    }
    e = it->second;
    _enhance_nodes.erase(it);
  }
  project::Project* p = project(e.project);
  if (!p) {
    return;
  }
  CoreWrites core;
  auto undo = command_(e.project, "prompt.enhance");
  auto made = [&]() -> Result<AssetId> {
    VALTZ_ASSIGN(project::Asset src, p->asset(e.prompt));
    project::Recipe r;
    r.op = kEnhanceOp;
    r.inputs.push_back({"prompt", e.prompt, 0});
    r.params["for"] = e.target;
    if (!e.model.empty()) {
      r.params["written_for"] = e.model;
    }
    VALTZ_ASSIGN(project::Asset a,
                 p->define_derived(words_name(words),
                                   project::AssetKind::Text, std::move(r),
                                   64, /*numbered=*/true));
    VALTZ_TRY(p->update_asset(a.id, [&](project::Asset& x) {
      x.tags.push_back("prompt");
      x.folder = src.folder;
      return ok_status();
    }));
    VALTZ_TRY(retext_prompt_(*p, a.id, words));
    return a.id;
  }();
  if (!made.ok()) {
    VALTZ_LOG_WARN("atlas", "an enhanced prompt not made: {}",
                   made.error().message);
    enhance_node_failed_(job);
    return;
  }
  if (auto nodes = p->generate_nodes(); nodes.ok()) {
    for (auto& n : *nodes) {
      if (jget<std::string>(n, "id", "") == e.node &&
          n.contains("started")) {
        n["started"]["asset"] = made->str();
      }
    }
    (void)p->set_generate_nodes(*nodes);
  }
  post_("assets.changed", JobId{}, {{"project", e.project},
                                    {"asset", *made},
                                    {"reason", "defined"}});
}

void
Controller::enhance_node_failed_(JobId job)
{
  EnhanceNodeJob e;
  {
    std::lock_guard lk(_enhance_nodes_mu);
    auto it = _enhance_nodes.find(job);
    if (it == _enhance_nodes.end()) {
      return;
    }
    e = it->second;
    _enhance_nodes.erase(it);
  }
  project::Project* p = project(e.project);
  if (!p) {
    return;
  }
  CoreWrites core;
  // A draft again, to be run again (no command: nothing to take back).
  if (auto nodes = p->generate_nodes(); nodes.ok()) {
    for (auto& n : *nodes) {
      if (jget<std::string>(n, "id", "") == e.node) {
        n.erase("started");
      }
    }
    (void)p->set_generate_nodes(*nodes);
  }
  post_("assets.changed", JobId{}, {{"project", e.project},
                                    {"reason", "generate"}});
}

Result<Controller::AppliedPrompts>
Controller::apply_suggestion(const SuggestionApplied& req)
{
  auto undo = command_(req.project, "prompt.enhance");
  project::Project* p = project(req.project);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(PromptForm before,
               prompt_form_(*p, req.before, req.before_inline, req.row,
                            /*bound=*/false));
  VALTZ_ASSIGN(PromptForm after,
               prompt_form_(*p, req.enhanced, req.enhanced_inline, req.row,
                            /*bound=*/false));
  for (const PromptForm* f : {&before, &after}) {
    if (assist::prompt_words(f->positional).empty() &&
        assist::find_ref_tags(f->positional).empty()) {
      return make_error(Code::InvalidArgument, msg::kPromptEmpty);
    }
  }
  // The words before it, kept as the box's would be at Start -- named as
  // they were: the person's name for the box goes with the box's words,
  // the suggestion's now.
  VALTZ_ASSIGN(project::RecipeInput up,
               capture_prompt_(*p, req.project, before.positional,
                               req.from, {}));
  const std::string given(utf8_prefix(one_line(req.name), 200));
  auto name_it = [&](AssetId id) -> Status {
    return p->update_asset(id, [&](project::Asset& a) {
      if (std::ranges::find(a.tags, std::string("prompt")) ==
          a.tags.end()) {
        a.tags.push_back("prompt");
      }
      if (!given.empty()) {
        a.name = given;
        set_named(a, true);
      }
      return ok_status();
    });
  };
  auto told = [&](AssetId id, const char* reason) {
    post_("assets.changed", JobId{}, {{"project", req.project},
                                      {"asset", id},
                                      {"reason", reason}});
  };
  // The same suggestion applied to it before: that prompt.
  VALTZ_ASSIGN(auto made, p->dependents(up.asset, false));
  for (const AssetId& d : made) {
    auto a = p->asset(d);
    if (!a.ok() || !is_prompt(*a) ||
        a->origin != project::Origin::Derived) {
      continue;
    }
    auto r = p->recipe(a->recipe);
    auto t = p->read_text(d);
    if (r.ok() && r->op == kEnhanceOp && t.ok() && *t == after.positional) {
      VALTZ_TRY(name_it(d));
      told(d, "renamed");
      return AppliedPrompts{up.asset, d};
    }
  }
  project::Recipe r;
  r.op = kEnhanceOp;
  r.inputs = {up};
  if (!req.written_for.empty()) {
    r.params["written_for"] = req.written_for;
  }
  VALTZ_ASSIGN(project::Asset e,
               p->define_derived(words_name(after.positional),
                                 project::AssetKind::Text, std::move(r),
                                 64));
  VALTZ_TRY(name_it(e.id));
  VALTZ_TRY(retext_prompt_(*p, e.id, after.positional));
  told(e.id, "defined");
  return AppliedPrompts{up.asset, e.id};
}

Result<JobId>
Controller::generate_image(GenerateImageRequest req)
{
  auto undo = command_(req.project,
                       req.base ? "edit.image" : "generate.image");
  project::Project* p = project(req.project);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  // The prompt against its row: the base, then the references, unless
  // the request says. Mentions and tags in the mention form; the words
  // alone name the result.
  std::vector<AssetId> row = req.row;
  if (row.empty()) {
    if (req.base) {
      row.push_back(*req.base);
    }
    for (const auto& ref : req.references) {
      if (!(req.base && ref == *req.base)) {
        row.push_back(ref);
      }
    }
  }
  VALTZ_ASSIGN(PromptForm pf, prompt_form_(*p, req.prompt,
                                           req.inline_pictures, row, true));
  const std::string words = assist::prompt_words(pf.positional);
  if (words.empty()) {
    return make_error(Code::InvalidArgument, msg::kPromptEmpty);
  }
  if (req.mode != "auto" && req.mode != "edit" && req.mode != "generate") {
    return make_error(Code::InvalidArgument, std::format(
        "mode '{}' is not auto, edit or generate", req.mode));
  }
  // The pictures an edit can use (a video reference stays a compare-only
  // input until video graphs land): the base, if it is a picture, then
  // the references.
  const std::vector<AssetId> pictures =
      edit_pictures_(*p, req.base, req.references);
  const bool base = req.base && !pictures.empty() &&
                    pictures.front() == *req.base;
  const bool want_edit = req.mode == "edit" ||
                         (req.mode == "auto" && !pictures.empty());
  const models::ModelEntry* m = nullptr;
  if (!req.model.empty() && req.model != "auto") {
    m = _catalog.find(req.model);
    if (!m) {
      return make_error(Code::NotFound, msg::kUnknownModel,
                        {{"model", req.model}});
    }
  } else {
    // Auto: its edit pick when there are pictures to edit; with none that
    // can edit here, its generate pick -- the pictures stay compare-only
    // (and an edit asked for outright fails below).
    auto pick = [&](const char* op) -> const models::ModelEntry* {
      for (const auto& a : auto_models()) {
        if (a.modality == "image" && a.op == op && !a.chosen.empty()) {
          return _catalog.find(a.chosen);
        }
      }
      return nullptr;
    };
    m = want_edit ? pick("edit") : nullptr;
    if (!m) {
      m = pick("generate");
    }
  }
  const bool edit = want_edit && m && can_edit_(*m);
  if (req.mode == "edit" && !edit) {
    return m ? make_error(Code::Unsupported, msg::kModelCannotEdit,
                          {{"model", m->name}})
             : make_error(Code::Unsupported, msg::kNoEditModel);
  }
  if (edit && pictures.empty()) {
    return make_error(Code::InvalidArgument, msg::kEditNeedsReference);
  }
  if (!edit && (!m || !m->has(models::Capability::TextToImage))) {
    return make_error(Code::NotFound, msg::kNoImageModel);
  }
  // Past the longest side the model makes (FLUX.3: 4096), said here --
  // not left to a graph that would fail at its first stage.
  if (const int edge = models::max_edge(*m);
      edge > 0 && std::max(req.width, req.height) > edge) {
    return make_error(Code::InvalidArgument, msg::kSizeTooLarge,
                      {{"model", m->name},
                       {"size", std::format("{} x {}", req.width,
                                            req.height)},
                       {"edge", std::to_string(edge)}});
  }
  // An edit's inline pictures become what the model calls them.
  const std::string prompt = assist::tag_pictures(
      pf.text,
      inline_numbers(pf.inline_media, pictures, req.base,
                     max_pictures(*m)),
      edit ? jget<std::string>(m->prompting, "reference_tag", "")
           : std::string());

  project::Recipe r;
  r.op = std::string(edit ? engine::kOpEditImage : engine::kOpGenerateImage);
  r.model = m->id;
  r.deterministic = false;
  r.params = {{"prompt", templated(*m, prompt)},
              {"seed", req.seed >= 0 ? req.seed : random_seed()}};
  if (req.transparent) {
    VALTZ_ASSIGN(std::string wrapped, transparent_words(*m, prompt));
    r.params["prompt"] = templated(*m, std::move(wrapped));
    r.params["transparent"] = true;
  }
  stamp_origin(r, *m);
  if (!req.negative.empty()) {
    r.params["negative"] = req.negative;
  }
  if (req.width > 0) {
    r.params["width"] = req.width;
  }
  if (req.height > 0) {
    r.params["height"] = req.height;
  }
  if (!req.preview) {
    r.params["preview"] = false;
  }
  // One rank of a DiT split with another Mac (DESIGN §11c), as asked
  // (valtzctl --tp): an H3 picture's, as a clip's.
  if (req.tensor_parallel.is_object()) {
    r.params["tensor_parallel"] = req.tensor_parallel;
  }
  // Steps are always recorded explicitly, so a snapshot says exactly
  // what ran even if the catalog's defaults change later; so are the
  // Favor options (models/tuning.h).
  VALTZ_TRY(check_preset_loras_(*m, req.preference, req.tuning));
  apply_tuning_(r, *m, models::resolve_tuning(*m, tuning_context(*m),
                                              req.preference, edit,
                                              req.tuning),
                req.steps);
  // Custom's Live Preview switched off (models/tuning.h): as the
  // request's -- the engine's key, not a stage's.
  if (Json& t = r.params["tuning"]; t.is_object() && t.contains("preview")) {
    if (!jget(t, "preview", true)) {
      r.params["preview"] = false;
    }
    t.erase("preview");
  }
  // A TRANSPARENT picture decodes its VAE in f16: the codec's int8 (Fast's
  // vae_i8_gemm) wipes Qwen-Image 2.1's fourth channel -- every pixel
  // clear, measured -- whatever the preset says.
  if (Json& t = r.params["tuning"]; req.transparent && t.is_object() &&
                                    jget(t, "vae_i8_gemm", false)) {
    t["vae_i8_gemm"] = false;
    t.erase("vae_i8_gemm_tier");
  }
  // The base first: the engine reads input order.
  if (base) {
    r.inputs.push_back({"base", *req.base, 0});
    // What the request says, over the base as it looks: a look of the
    // base's own (its modifiers, a stack) is rendered into the picture
    // the model gets (submit_build_), so it is not asked for again here.
    if (!req.base_adjust.identity()) {
      r.params["base_adjust"] = media::to_json(req.base_adjust);
    }
    if (!req.base_crop.identity()) {
      r.params["base_crop"] = media::to_json(req.base_crop);
    }
  }
  for (const auto& ref : req.references) {
    if (!(base && ref == *req.base)) {
      r.inputs.push_back({"reference", ref, 0});
    }
  }
  // Made from its prompt as well as its pictures: the prompt, captured.
  VALTZ_ASSIGN(project::RecipeInput pin,
               capture_prompt_(*p, req.project, pf.positional,
                               req.prompt_asset, req.prompt_name));
  r.inputs.push_back(pin);
  // The prompt on one line, cut to 48 bytes and made unique by the
  // project ("…", " (2)") -- a MOSS-Image layout by its description,
  // not its JSON.
  // Settings › General's names: by its kind instead, numbered either way
  // (a name asked for, as it is).
  const std::string laid = assist::moss_layout_caption(words);
  std::string name = !req.name.empty() ? req.name
                     : result_name_(project::AssetKind::Image,
                                    !laid.empty()
                                        ? one_line(laid)
                                        : one_line(assist::without_markdown(
                                              words)));
  // A BATCH: one picture an asset, picture i at the seed plus i (vpipe's
  // seed_sequence "increment"), each said by its output.
  const int batch = std::clamp(req.batch, 1, 9);
  if (batch > 1) {
    if (jget<std::string>(jget(m->engine, "vpipe", Json::object()),
                          "shape", "") == "h3-image" ||
        req.tensor_parallel.is_object()) {
      return make_error(Code::Unsupported, msg::kBatchNotForModel,
                        {{"model", m->name}});
    }
    // Its pictures come back as one job's outputs, any of them stopped
    // here: never sent to a member, nor split.
    if (req.run_on == "split" || req.run_on.starts_with("member:")) {
      return make_error(Code::Unsupported, msg::kBatchHereOnly);
    }
    r.params["output"] = "picture-0";
    // How many it was asked for: each picture's share of the time the
    // batch took (the Gen tray's label).
    r.params["batch_size"] = batch;
    r.params["batch_seeds"] =
        req.batch_seeds == "random" ? "random" : "increment";
    r.params["batch_mode"] =
        req.batch_mode == "serial" ? "serial" : "parallel";
    // Made here: its pictures come back as one job's outputs.
    if (req.run_on.empty()) {
      req.run_on = "here";
    }
  }
  const std::string base_name = name;
  VALTZ_ASSIGN(project::Asset a,
               p->define_derived(std::move(name), project::AssetKind::Image,
                                 r, 48, req.name.empty()));
  post_("assets.changed", JobId{}, {{"project", req.project},
                                    {"asset", a.id},
                                    {"reason", "defined"}});
  note_run_on_(a.id, req.run_on);
  VALTZ_TRY(scratch_made_(*p, req.project, a.id, pin.asset, req.scratch));
  std::vector<std::pair<std::string, AssetId>> companions;
  const std::int64_t seed0 = jget<std::int64_t>(r.params, "seed", 0);
  for (int i = 1; i < batch; ++i) {
    project::Recipe ri = r;
    ri.params["seed"] = seed0 + i;
    ri.params["output"] = std::format("picture-{}", i);
    VALTZ_ASSIGN(project::Asset c,
                 p->define_derived(base_name, project::AssetKind::Image,
                                   std::move(ri), 48, req.name.empty()));
    post_("assets.changed", JobId{}, {{"project", req.project},
                                      {"asset", c.id},
                                      {"reason", "defined"}});
    VALTZ_TRY(scratch_made_(*p, req.project, c.id, pin.asset,
                            req.scratch));
    companions.emplace_back(std::format("picture-{}", i), c.id);
  }
  VALTZ_ASSIGN(JobId job, submit_build_(req.project, a.id, a.name,
                                        std::move(companions)));
  // Recorded as a node that ran, to be recalled and made again from the
  // Atlas: its pictures in the row's order -- the one edited named, the
  // whole row where it holds more than them -- and what else it asked.
  if (req.node.empty()) {
    std::vector<AssetId> refs;
    for (const auto& id : row) {
      if (std::ranges::find(pictures, id) != pictures.end() &&
          std::ranges::find(refs, id) == refs.end()) {
        refs.push_back(id);
      }
    }
    for (const auto& id : pictures) {
      if (std::ranges::find(refs, id) == refs.end()) {
        refs.push_back(id);
      }
    }
    Json x = Json::object();
    if (base) {
      x["base_asset"] = req.base->str();
    } else if (!pictures.empty()) {
      x["no_base"] = true;
    }
    if (row != refs) {
      x["row"] = id_list(row);
    }
    if (req.steps > 0) {
      x["steps"] = req.steps;
    }
    if (req.mode != "auto") {
      x["mode"] = req.mode;
    }
    if (!req.negative.empty()) {
      x["negative"] = req.negative;
    }
    record_generation_(
        req.project, job,
        {{"target", "image"}, {"prompt", pin.asset.str()},
         {"refs", id_list(refs)}, {"model", m->id},
         {"preference", req.preference},
         {"custom", req.tuning.is_object() && !req.tuning.empty()},
         {"tuning", req.tuning}, {"width", req.width},
         {"height", req.height}, {"seed", req.seed}, {"extra", x}});
  }
  // Named after its prompt: the micro agent's short name (DESIGN §9c).
  if (req.name.empty()) {
    name_from_prompt_(req.project, *p, a.id);
  }
  return job;
}

Result<JobId>
Controller::generate_video(GenerateVideoRequest req)
{
  auto undo = command_(req.project, "generate.video");
  project::Project* p = project(req.project);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  // The RefMod maker (DESIGN §4s): the row made a RefMod, not a clip.
  if (const auto* mk = req.model.empty() ? nullptr
                                         : _catalog.find(req.model);
      mk && jget<std::string>(jget(mk->engine, "vpipe", Json::object()),
                              "shape", "") == "refmod") {
    return make_refmod_(req, *p, *mk);
  }
  // Vidu S3 (DESIGN §4y): a talking picture, or a clip edited.
  if (const auto* vm = req.model.empty() ? nullptr
                                         : _catalog.find(req.model);
      vm && jget<std::string>(jget(vm->engine, "vpipe", Json::object()),
                              "shape", "") == "vidu-s3") {
    return vidu_clip_(req, *p, *vm);
  }
  // A clip reads the words: inline media are dropped (or, with
  // references, named as the model names them -- below). Its row: the
  // clip continued, then the references -- or the picture it opens on.
  std::vector<AssetId> row = req.row;
  if (row.empty()) {
    if (req.continue_from) {
      row.push_back(*req.continue_from);
    }
    row.insert(row.end(), req.references.begin(), req.references.end());
    if (req.first) {
      row.push_back(*req.first);
    }
    if (req.last) {
      row.push_back(*req.last);
    }
    if (req.control) {
      row.push_back(*req.control);
    }
    row.insert(row.end(), req.more_controls.begin(),
               req.more_controls.end());
  }
  // Valtz's own segments out of what the model reads (assist/
  // segments.h: "regenerate_prompt:", the refine's words); the prompt
  // captured holds them, as written.
  const assist::PromptSegments segs = assist::prompt_segments(req.prompt);
  VALTZ_ASSIGN(PromptForm pf, prompt_form_(*p, segs.body, req.inline_media,
                                           row, true));
  VALTZ_ASSIGN(PromptForm whole, prompt_form_(*p, req.prompt,
                                              req.inline_media, row, true));
  const std::string words = assist::prompt_words(pf.positional);
  if (words.empty()) {
    return make_error(Code::InvalidArgument, msg::kPromptEmpty);
  }
  bool refs = !req.references.empty() || req.continue_from;
  // With references, Auto's video `edit` pick (Ref2VA); else its
  // generate -- and with keyframes or a sound beside them too: a model
  // that keeps those beside references (FL2VA, below).
  const bool kept_beside = req.first || req.last || req.audio_guide;
  const char* op = refs && !kept_beside ? "edit" : "generate";
  const models::ModelEntry* m = nullptr;
  const auto auto_pick = [&](std::string_view o) {
    for (const auto& a : auto_models()) {
      if (a.modality == "video" && a.op == o && !a.chosen.empty()) {
        return _catalog.find(a.chosen);
      }
    }
    return static_cast<const models::ModelEntry*>(nullptr);
  };
  if (!req.model.empty() && req.model != "auto") {
    m = _catalog.find(req.model);
    if (!m) {
      return make_error(Code::NotFound, msg::kUnknownModel,
                        {{"model", req.model}});
    }
  } else {
    m = auto_pick(op);
  }
  // A clip continued THROUGH its tail (DESIGN §4e): on a model that
  // takes a guide (catalog `continuation.guide`: FL2VA) -- chosen, or
  // Auto's clip model where none reads references -- the tail's latent
  // frames and sound pinned over the new clip's first frames, which
  // redo them; no references beside it.
  const auto guide_of = [](const models::ModelEntry* e) {
    return e ? jget(jget(jget(e->engine, "vpipe", Json::object()),
                         "continuation", Json::object()),
                    "guide", Json())
             : Json();
  };
  Json guide;
  const bool chosen = !req.model.empty() && req.model != "auto";
  // A model that reads references as Ref2VA does without being Ref2VA
  // (catalog `references` on FL2VA: Ref2VA-like, zero-shot), and one
  // that keeps keyframes and a guide beside them (`with_keyframes`).
  const auto refs_of = [](const models::ModelEntry* e) {
    return e ? jget(jget(e->engine, "vpipe", Json::object()), "references",
                    Json())
             : Json();
  };
  const auto beside = [&](const models::ModelEntry* e) {
    return jget(refs_of(e), "with_keyframes", false);
  };
  // A guide ASKED for (Ref2VA's): only where the request says through.
  const auto asked_for = [](const Json& g) {
    return jget(g, "asked", false);
  };
  if (req.continue_through &&
      !(req.continue_from && chosen && guide_of(m).is_object())) {
    return make_error(Code::Unsupported, msg::kContinueThroughNotForModel,
                      {{"model", m ? m->name : req.model}});
  }
  if (req.continue_from &&
      (req.references.empty() || (chosen && beside(m)))) {
    if (chosen && guide_of(m).is_object() &&
        (!asked_for(guide_of(m)) || req.continue_through)) {
      guide = guide_of(m);
    } else if (!chosen && (!m || !runs_soon(*m, "video", "edit"))) {
      if (const auto* g = auto_pick("generate"); guide_of(g).is_object()) {
        m = g;
        guide = guide_of(g);
      }
    }
  }
  // Guided through the clip's tail, it is no reference: the references
  // asked for are read beside it.
  if (guide.is_object()) {
    refs = !req.references.empty();
  }
  if (refs && (!m || !(runs_soon(*m, "video", "edit") ||
                       (refs_of(m).is_object() &&
                        runs_soon(*m, "video", "generate"))))) {
    return make_error(Code::NotFound, msg::kNoReferenceModel);
  }
  // Keyframes, a guide or a sound BESIDE references: where the model
  // keeps them so and vpipe lays them beside references (generate-
  // video's `keyframes_with_references`).
  // A sound HELD as the clip's own soundtrack (catalog `soundtrack`)
  // lies in the soundtrack's own rows, beside nothing.
  const bool held =
      req.audio_guide && pins_pictures() && m &&
      jget(jget(m->engine, "vpipe", Json::object()), "soundtrack", false);
  // A model that only HOLDS one (Ref2VA) has no guide to fall back on.
  if (req.audio_guide && !held && m) {
    const Json of = jget(m->engine, "vpipe", Json::object());
    if (jget(of, "soundtrack", false) && !jget(of, "audio_guide", false)) {
      return make_error(Code::Unsupported, msg::kPinsNeedEngine);
    }
  }
  const bool beside_refs =
      refs && (req.first || req.last || (req.audio_guide && !held) ||
               guide.is_object());
  if (beside_refs && !beside(m)) {
    return make_error(Code::InvalidArgument, msg::kVideoFirstOrReferences);
  }
  if (beside_refs &&
      !(_engine && _engine->keyframes_with_references())) {
    return make_error(Code::Unsupported, msg::kKeyframesBesideReferences,
                      {{"model", m->name}});
  }
  if (!refs && (!m || !runs_soon(*m, "video", "generate"))) {
    return make_error(Code::NotFound, msg::kNoVideoModel);
  }
  const Json vp = jget(m->engine, "vpipe", Json::object());
  if (req.first) {
    VALTZ_ASSIGN(project::Asset fa, p->asset(*req.first));
    if (fa.kind != project::AssetKind::Image ||
        !m->has(models::Capability::ImageToVideo) ||
        !jget(vp, "first_frame", false)) {
      return make_error(Code::Unsupported, msg::kVideoStartsFromPicture);
    }
  }
  if (req.last) {
    VALTZ_ASSIGN(project::Asset la, p->asset(*req.last));
    if (la.kind != project::AssetKind::Image ||
        !jget(vp, "last_frame", false)) {
      return make_error(Code::Unsupported, msg::kVideoEndsOnPicture);
    }
  }
  // Made to a sound (catalog `audio_guide`): not with a clip continued
  // through its end, which keeps that clip's.
  if (req.audio_guide) {
    if (!held && !jget(vp, "audio_guide", false)) {
      return make_error(Code::Unsupported, msg::kAudioGuideNotForModel,
                        {{"model", m->name}});
    }
    if (guide.is_object()) {
      return make_error(Code::InvalidArgument, msg::kAudioGuideWithContinue);
    }
    VALTZ_ASSIGN(project::Asset ga, p->asset(*req.audio_guide));
    if (!sounds_(*p, ga, 0)) {
      return make_error(Code::InvalidArgument, msg::kAudioGuideNeedsSound,
                        {{"name", ga.name}});
    }
  }
  // PICTURES PINNED at its frames (catalog `pins`); their frames are
  // checked against the length made, below.
  if (!req.pins.empty()) {
    const int most = jget(jget(vp, "pins", Json::object()), "most", 0);
    if (most <= 0) {
      return make_error(Code::Unsupported, msg::kPinsNotForModel,
                        {{"model", m->name}});
    }
    if (!pins_pictures()) {
      return make_error(Code::Unsupported, msg::kPinsNeedEngine);
    }
    if (req.pins.size() > static_cast<std::size_t>(most)) {
      return make_error(Code::InvalidArgument, msg::kPinsTooMany,
                        {{"model", m->name},
                         {"count", std::to_string(most)}});
    }
    if (jget(req.tuning, "ultraframe", false)) {
      return make_error(Code::InvalidArgument, msg::kPinsWithOption,
                        {{"option", "DWD UltraFrame"}});
    }
    for (const auto& pin : req.pins) {
      VALTZ_ASSIGN(project::Asset pa, p->asset(pin.picture));
      if (pa.kind != project::AssetKind::Image) {
        return make_error(Code::InvalidArgument, msg::kPinNeedsPicture,
                          {{"name", pa.name}});
      }
    }
  }
  // FOLLOWING A CONTROL CLIP (catalog `controlnet`: FL2VA's ControlNet,
  // vpipe 09df9cab). Beside a first or last frame, references, a sound or
  // a clip continued through its end only where vpipe lays it beside them
  // (minimax-h3-control-beside-conditions/1: the control over the whole
  // clip made, a continuation's redone tail included) -- an older one runs
  // such a request without the condition, so it is refused there rather
  // than made unlike what was asked.
  const models::ModelEntry* controlnet = nullptr;
  bool control_beside = false;
  // INPAINTED (the ControlNet's inpaint condition): the clip and its mask
  // -- a timeline drawn over a clip names it -- checked as a control is.
  std::optional<AssetId> inpaint = req.inpaint;
  if (req.inpaint && !req.inpaint_mask) {
    return make_error(Code::InvalidArgument, msg::kInpaintNeedsMask);
  }
  if (req.inpaint_mask) {
    VALTZ_ASSIGN(project::Asset ma, p->asset(*req.inpaint_mask));
    const bool maskable =
        ma.kind == project::AssetKind::Video ||
        ma.kind == project::AssetKind::Image ||
        ma.cls == project::AssetClass::Markup;
    if (!maskable) {
      return make_error(Code::InvalidArgument, msg::kInpaintMaskKind,
                        {{"name", ma.name}});
    }
    if (!inpaint) {
      inpaint = masked_clip_(*p, *req.inpaint_mask);
    }
    if (!inpaint) {
      return make_error(Code::InvalidArgument, msg::kInpaintNeedsClip,
                        {{"name", ma.name}});
    }
    VALTZ_ASSIGN(project::Asset ia, p->asset(*inpaint));
    if (ia.kind != project::AssetKind::Video) {
      return make_error(Code::InvalidArgument, msg::kControlNeedsClip,
                        {{"name", ia.name}});
    }
    if (req.regenerate.value_or(false)) {
      return make_error(Code::InvalidArgument, msg::kInpaintOnePass);
    }
  }
  if (!req.more_controls.empty() && !req.control) {
    return make_error(Code::InvalidArgument, msg::kControlNeedsClip,
                      {{"name", "-"}});
  }
  if (req.control || inpaint) {
    const Json cn = jget(vp, "controlnet", Json());
    if (!cn.is_object()) {
      return make_error(Code::Unsupported, msg::kControlNotForModel,
                        {{"model", m->name}});
    }
    control_beside = refs || req.first || req.last || req.audio_guide ||
                     req.continue_from;
    if (control_beside &&
        !(_engine && _engine->control_beside_conditions())) {
      return make_error(Code::InvalidArgument, msg::kControlAlone);
    }
    if (req.control) {
      VALTZ_ASSIGN(project::Asset ca, p->asset(*req.control));
      if (ca.kind != project::AssetKind::Video) {
        return make_error(Code::InvalidArgument, msg::kControlNeedsClip,
                          {{"name", ca.name}});
      }
    }
    // SEVERAL control clips (a depth and a pose): each a clip, beside a
    // first, only where vpipe runs them together; a strength each or none.
    if (!req.more_controls.empty()) {
      if (!(_engine && _engine->several_controls())) {
        return make_error(Code::Unsupported, msg::kSeveralControls);
      }
      for (const AssetId& id : req.more_controls) {
        VALTZ_ASSIGN(project::Asset ca, p->asset(id));
        if (ca.kind != project::AssetKind::Video) {
          return make_error(Code::InvalidArgument, msg::kControlNeedsClip,
                            {{"name", ca.name}});
        }
      }
    }
    const std::size_t n_controls =
        (req.control ? 1 : 0) + req.more_controls.size();
    if (!req.control_strengths.empty() &&
        req.control_strengths.size() != n_controls) {
      return make_error(Code::InvalidArgument, msg::kControlStrengths,
                        {{"count", std::to_string(n_controls)}});
    }
    if (!_engine || !_engine->supports(engine::kOpFollowControl)) {
      return make_error(Code::Unsupported, msg::kControlNeedsEngine,
                        {{"model", m->name}});
    }
    const auto cid = jget<std::string>(cn, "model", "");
    controlnet = _catalog.find(cid);
    if (!controlnet) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", cid}});
    }
    if (!coming_(*controlnet)) {
      return make_error(Code::NotFound, msg::kControlNotInstalled,
                        {{"model", controlnet->name}});
    }
  }

  // Recorded as made: edges up to the model's grid, the length up to one
  // it makes (17n + 5 frames for H3), so the recipe says what ran. A
  // length is the model's `max_frames` at most where it names one; H3
  // names none -- trained on 15 s, it makes longer clips, TaoMate's
  // stream without a bound -- so only memory (vpipe's preflight) limits
  // it.
  const Json defaults = jget(vp, "defaults", Json::object());
  const int align = std::max(16, jget(vp, "align", 16));
  auto up = [align](int v) {
    return std::max(align, (v + align - 1) / align * align);
  };
  // Guided, at the size of the clip it continues -- the plain clip a
  // guide or a timeline ends on, whose latents those are: its tail lies
  // on the new clip's own frames.
  int ask_w = req.width, ask_h = req.height;
  if (guide.is_object()) {
    VALTZ_ASSIGN(project::Asset c, p->asset(*req.continue_from));
    if (c.kind != project::AssetKind::Video) {
      return make_error(Code::InvalidArgument, msg::kContinueNeedsClip);
    }
    VALTZ_ASSIGN(auto cc, continued_clip_(req.project, *p, c,
                                          jget<std::int64_t>(guide, "frames",
                                                             22)));
    project::Asset shown = c;
    if (cc) {
      VALTZ_ASSIGN(shown, p->asset(cc->clip));
    }
    VALTZ_ASSIGN(media::PixelSize own, own_frame_(*p, shown, 0));
    ask_w = own.width;
    ask_h = own.height;
  }
  const int width = up(ask_w > 0 ? ask_w : jget(defaults, "width", 960));
  const int height = up(ask_h > 0 ? ask_h : jget(defaults, "height", 544));
  const Json grid = jget(vp, "frame_grid", Json::object());
  const int step = std::max(1, jget(grid, "step", 1));
  const int offset = std::max(1, jget(grid, "offset", 1));
  int frames = req.frames > 0 ? req.frames : jget(defaults, "frames", 124);
  if (const int most = jget(vp, "max_frames", 0); most > 0) {
    frames = std::min(frames, most);
  }
  // Guided, the length asked is what comes AFTER the tail it redoes:
  // the two together on the grid.
  const std::int64_t overlap =
      guide.is_object() ? jget<std::int64_t>(guide, "frames", 22) : 0;
  frames += static_cast<int>(overlap);
  frames = frames <= offset
               ? offset
               : offset + (frames - offset + step - 1) / step * step;
  const double fps = req.fps > 0 ? req.fps : jget(defaults, "fps", 24.0);
  // Each pin's frame in the clip as MADE: after a tail it redoes, and
  // within it.
  Json pins = Json::array();
  for (const auto& pin : req.pins) {
    const std::int64_t at =
        pin.frame < 0 ? frames + pin.frame : overlap + pin.frame;
    if (at < overlap || at >= frames) {
      VALTZ_ASSIGN(project::Asset pa, p->asset(pin.picture));
      return make_error(Code::InvalidArgument, msg::kPinOutside,
                        {{"name", pa.name},
                         {"frame", std::to_string(pin.frame)},
                         {"last", std::to_string(frames - overlap - 1)}});
    }
    for (const auto& q : pins) {
      if (jget<std::int64_t>(q, "frame", 0) == at) {
        return make_error(Code::InvalidArgument, msg::kPinTwice,
                          {{"frame", std::to_string(pin.frame)}});
      }
    }
    pins.push_back({{"frame", at}, {"steps", std::max(0, pin.steps)}});
  }
  // Past the size the model was trained at (catalog `regenerate`'s
  // `above`: 768 on H3's short side) a clip from words or pictures is
  // DRAFTED there and REGENERATED at the size asked -- the draft's
  // latent enlarged and refined by its refiner (Open-H3-Regenerate-2K,
  // DESIGN §4q) -- where the refiner is here; else it is made at that
  // size, as it always was. Whether the refine fits is vpipe's preflight
  // to say, at the graph's launch: refused, nothing is drafted. A clip
  // from references (Ref2VA) is drafted by its model and refined by the
  // refiner's (FL2VA).
  const Json rg = jget(vp, "regenerate", Json());
  const int above = jget(rg, "above", 768);
  const bool past = rg.is_object() && std::min(width, height) > above;
  // Favor's options: Custom's, else the preference's -- and a request
  // that asks for no Turbo has none.
  Json overrides = req.tuning.is_object() ? req.tuning : Json::object();
  if (!req.turbo && !overrides.contains("turbo")) {
    overrides["turbo"] = false;
  }
  // TaoMate's method makes a clip from words alone: one that opens on a
  // picture takes the preset's Turbo LoRA instead -- unless its adapter
  // runs as a plain LoRA, which an ordinary denoise opens on a picture
  // with.
  if ((req.first || req.last || refs || req.audio_guide ||
       !req.pins.empty()) &&
      !jget(overrides, "taomate_lora", false)) {
    overrides["taomate"] = false;
  }
  // Regenerated asked for outright: over a Custom that has it off.
  if (req.regenerate.value_or(false) &&
      !jget(overrides, "two_pass", true)) {
    overrides.erase("two_pass");
  }
  // A clip CONTINUED is settled as one (TuningContext::continuation): the
  // catalog's continuation presets, not the ones that keep a picture.
  auto tctx = tuning_context(*m);
  tctx.continuation = req.continue_from.has_value();
  tctx.control = req.control.has_value();
  const auto* refine_by =
      refine_with_(*m, tctx, overrides, width, height,
                   req.regenerate.value_or(true) && !req.inpaint_mask);
  Json settled = models::resolve_tuning(*m, tctx, req.preference, false,
                                        overrides);
  // A continuation too: drafted from the clip's own latents -- a
  // regenerated clip keeps its draft's -- and regenerated as it was.
  // pi-H3's DWD adapter decodes its last step's FEATURES to frames, no
  // latent: there is none for a refine to enlarge, nor to keep -- such a
  // clip is made at its size in one pass.
  const bool pi_dwd = jget(req.tuning, "pi_h3", false) &&
                      !jget(req.tuning, "pi_h3_vae", false);
  // HyperFlow H3 Flash samples only its own grids (4, 6, 8) and is the
  // refine's DiT as well as the draft's: no 3-step refine. One pass.
  const bool flash = jget(req.tuning, "hyperflow_flash", false);
  // DWD UltraFrame is a draft and a refine of its own (the graph builder
  // lays both): no refiner after it.
  const bool ultra = jget(req.tuning, "ultraframe", false);
  // TWO PASSES are too. Asked for by name and not to be had, refused:
  // never quietly made in one, nor enlarged another way.
  // -- by the model's own DiT here; by a refiner, below.
  const bool two_pass = models::own_two_pass(req.tuning) && !ultra;
  if (const auto by = jget<std::string>(req.tuning, "two_pass_by", "own");
      jget(req.tuning, "two_pass", false) && !ultra && by != "own" &&
      !tctx.two_pass_refiners.contains(by)) {
    for (const auto* re : refiners_of_(*m)) {
      if (refiner_by_(*re) == by) {
        return make_error(Code::NotFound, msg::kRegenerateNotHere,
                          {{"model", m->name}});
      }
    }
  }
  if (two_pass && jget(vp, "two_pass", Json()).is_object()) {
    if (!_engine || !_engine->second_passes()) {
      return make_error(Code::Unsupported, msg::kTwoPassEngine);
    }
    if (req.continue_from) {
      return make_error(Code::InvalidArgument, msg::kTwoPassContinues);
    }
    if (req.control || req.inpaint_mask || !req.more_controls.empty()) {
      return make_error(Code::InvalidArgument, msg::kControlWithOption,
                        {{"option", "Two Passes"}});
    }
    const Json tp = jget(vp, "two_pass", Json::object());
    const auto here = tuning_context(*m).two_pass_upscalers;
    const auto way = jget<std::string>(req.tuning, "two_pass_upscaler", "");
    if (way.empty() ? here.empty() : !here.contains(way)) {
      std::string id = jget<std::string>(
          jget(tp, "upscalers", Json::object()), way.c_str(), "");
      if (id.empty()) {
        const auto ls = jget(tp, "latent", std::vector<std::string>{});
        id = ls.empty() ? std::string() : ls.front();
      }
      const auto* e = _catalog.find(id);
      if (e && coming_(*e)) {
        return make_error(Code::Unsupported, msg::kPixelDraftEngine);
      }
      return make_error(Code::NotFound, msg::kModelNotInstalled,
                        {{"model", e ? e->name : way}});
    }
  }
  // Its draft enlarged by a PIXEL upscaler asked for by name: refused
  // where it cannot be, never quietly the latent's.
  if (const auto way = jget<std::string>(req.tuning, "ultraframe_upscaler",
                                         "latent");
      ultra && way != "latent") {
    const Json ups = jget(jget(vp, "ultraframe", Json::object()),
                          "upscalers", Json::object());
    if (const auto* e =
            _catalog.find(jget<std::string>(ups, way.c_str(), ""))) {
      if (!_engine || !_engine->pixel_upscaled_drafts() ||
          !upscaler_runs_(*e)) {
        return make_error(Code::Unsupported, msg::kPixelDraftEngine);
      }
      if (!coming_(*e)) {
        return make_error(Code::NotFound, msg::kModelNotInstalled,
                          {{"model", e->name}});
      }
    }
  }
  // BY A REFINER: by itself past the trained size, or asked for (Custom's
  // two passes) -- of a draft smaller than the clip: one as large is the
  // clip, made in one pass. (`regenerate: false` is in `settled` already:
  // no pass by itself, but one asked for is made.)
  const auto [draft_w, draft_h] =
      models::draft_size(settled, width, height, align);
  const bool refined =
      jget(settled, "two_pass", false) && !models::own_two_pass(settled);
  const models::ModelEntry* refiner =
      refined && !pi_dwd && !flash && !ultra && !req.inpaint_mask &&
              std::min(draft_w, draft_h) < std::min(width, height)
          ? refine_by : nullptr;
  if (past && pi_dwd) {
    VALTZ_LOG_INFO("generate", "pi-H3 DWD past {}P: made at its size in "
                   "one pass (no latent to refine)", above);
  }
  if (past && flash) {
    VALTZ_LOG_INFO("generate", "HyperFlow H3 Flash past {}P: made at its "
                   "size in one pass (its own grids only)", above);
  }
  if (req.regenerate.value_or(false) && !refiner) {
    if (!past) {
      return make_error(Code::InvalidArgument, msg::kRegenerateNotPast,
                        {{"edge", std::to_string(above)}});
    }
    return make_error(Code::NotFound, msg::kRegenerateNotHere,
                      {{"model", m->name}});
  }
  // A FRAME (catalog `frame`) is first refused for want of a DiT: the
  // preset's LoRAs are for one.
  const bool frame = _store->info(*m).frame;
  if (!frame) {
    VALTZ_TRY(check_preset_loras_(*m, req.preference, overrides,
                                  tctx.continuation));
  }

  project::Recipe r;
  r.op = std::string(engine::kOpGenerateVideo);
  r.model = m->id;
  r.deterministic = false;
  r.params = {{"prompt", templated(*m, words)},
              {"seed", req.seed >= 0 ? req.seed : random_seed()},
              {"width", width},
              {"height", height},
              {"frames", frames},
              {"fps", fps},
              {"intermediate", intermediate_of(*p)}};
  stamp_origin(r, *m);
  // The adapter or branch is part of what made the clip: a rebuild
  // applies it too.
  // (Refined by a refiner, or in one pass: the two passes' own values say
  // nothing of the clip -- `draft` and `regenerate` below do.)
  if (!models::own_two_pass(settled)) {
    for (auto it = settled.begin(); it != settled.end();) {
      const bool size = it.key().starts_with("two_pass_size_by") ||
                        it.key() == "two_pass_scale" ||
                        it.key() == "two_pass_edge";
      it = it.key().starts_with("two_pass") &&
                   !(size && jget(settled, "ultraframe", false))
               ? settled.erase(it) : std::next(it);
    }
  }
  apply_tuning_(r, *m, settled, req.steps);
  // A VIDEO TOKEN ATTENTION MAP: its groups in the clip's LATENT frames,
  // now its length is known -- the tail it redoes joins the first group.
  // Not beside VDN's linear branch or TaoMate's streaming DiT: each
  // replaces the attention the map shapes (vpipe refuses them).
  if (req.video_attention.is_object()) {
    if (!jget(vp, "video_attention", false)) {
      return make_error(Code::Unsupported, msg::kAttentionMapNotForModel,
                        {{"model", m->name}});
    }
    if (!video_attention()) {
      return make_error(Code::Unsupported, msg::kAttentionMapNeedsEngine);
    }
    const Json t = jget(r.params, "tuning", Json::object());
    if (jget(t, "vdn", false)) {
      return make_error(Code::InvalidArgument, msg::kAttentionMapWithOption,
                        {{"option", "VDN"}});
    }
    if (jget(t, "taomate", false) && !jget(t, "taomate_lora", false)) {
      return make_error(Code::InvalidArgument, msg::kAttentionMapWithOption,
                        {{"option", "TaoMate"}});
    }
    VALTZ_ASSIGN(auto keys,
                 assist::attention_keys(req.video_attention,
                                        static_cast<int>(overlap), frames));
    r.params["video_attention"] = {{"map", keys.map},
                                   {"chunk_frames", keys.chunk_frames},
                                   {"pins", keys.pins_follow ? "chunk"
                                                             : "all"},
                                   {"asked", req.video_attention}};
  }
  // Its FRAME alone (catalog `frame`: its configs, no weights): a DiT
  // given apart runs it -- HyperFlow H3 Flash, pi-H3's pruned DiT, one
  // dropped on Custom, a Draw Things file -- else nothing would.
  if (frame) {
    if (!r.params.contains("dit_file") && !r.params.contains("dit_model")) {
      return make_error(Code::NotFound, msg::kNeedsDit,
                        {{"model", m->name}});
    }
    VALTZ_TRY(check_preset_loras_(*m, req.preference, overrides,
                                  tctx.continuation));
  }
  // The control blocks run beside the released DiT's own dense stack:
  // vpipe refuses them on a pruned or Flash DiT, VDN's linear branch,
  // TaoMate's streaming and a DiT split across Macs -- said here, by
  // name, before anything is queued.
  if (controlnet) {
    const Json t = jget(r.params, "tuning", Json::object());
    const bool taomate_streams = jget(t, "taomate", false) &&
                                 !jget(t, "taomate_lora", false);
    for (const auto& [key, label] :
         {std::pair{"pi_h3", "pi-H3"},
          std::pair{"hyperflow_flash", "HyperFlow H3 Flash"},
          std::pair{"vdn", "VDN"},
          std::pair{"ultraframe", "DWD UltraFrame"}}) {
      if (jget(t, key, false)) {
        return make_error(Code::InvalidArgument, msg::kControlWithOption,
                          {{"option", label}});
      }
    }
    if (taomate_streams) {
      return make_error(Code::InvalidArgument, msg::kControlWithOption,
                        {{"option", "TaoMate"}});
    }
    r.params["controlnet"] = controlnet->id;
    if (req.control) {
      r.inputs.push_back({"control", *req.control, 0});
    }
    for (const AssetId& id : req.more_controls) {
      r.inputs.push_back({"control", id, 0});
    }
    // A strength each control: given, else -- several -- Custom's
    // ControlNet strength SHARED between them (their contributions sum;
    // past ~1 the clip washes out). One control given none: Custom's.
    {
      const std::size_t n = (req.control ? 1 : 0) + req.more_controls.size();
      Json scales = Json::array();
      if (!req.control_strengths.empty()) {
        for (double s : req.control_strengths) {
          scales.push_back(std::clamp(s, 0.0, 2.0));
        }
      } else if (n > 1) {
        const double s = jget(jget(r.params, "tuning", Json::object()),
                              "controlnet_scale", 1.0);
        for (std::size_t i = 0; i < n; ++i) {
          scales.push_back(s / static_cast<double>(n));
        }
      }
      if (!scales.empty()) {
        r.params["controlnet_scales"] = scales;
      }
    }
    // Inpainted: the clip kept outside its mask, the mask drawn white
    // where it is made again (mask_rendered_, at submit).
    if (inpaint) {
      r.inputs.push_back({"inpaint", *inpaint, 0});
      r.inputs.push_back({"mask", *req.inpaint_mask, 0});
    }
    // Beside other conditions: recorded, so a rebuild lays it alike.
    if (control_beside) {
      r.params["control_beside"] = true;
    }
  }
  // The refine's own arithmetic, settled with the model's under
  // kRegeneratePrefix (Custom's, else the refiner's as Settings ›
  // Upscaling keeps it), taken out of the model's.
  Json refine_tuning = Json::object();
  if (Json& t = r.params["tuning"]; t.is_object()) {
    const std::string pre(models::kRegeneratePrefix);
    for (auto it = t.begin(); it != t.end();) {
      if (it.key().starts_with(pre)) {
        refine_tuning[it.key().substr(pre.size())] = it.value();
        it = t.erase(it);
      } else {
        ++it;
      }
    }
  }
  // Custom's Live Preview switched off (models/tuning.h): as the
  // request's -- the engine's key, not a stage's.
  bool preview = req.preview;
  if (Json& t = r.params["tuning"]; t.is_object() && t.contains("preview")) {
    preview = preview && jget(t, "preview", true);
    t.erase("preview");
  }
  if (!preview) {
    r.params["preview"] = false;
  }
  // Its latents kept with it, asked for where the family keeps them
  // (DESIGN §4e): what a continuation of it may pick up from.
  if (req.keep_latents && jget(vp, "keeps_latents", false) && !pi_dwd &&
      !jget(jget(r.params, "tuning", Json::object()), "ultraframe",
            false) &&
      // (Two passes keep the second's, the clip's size: past what one
      // pass makes, a continuation is drafted smaller and could not
      // take them.)
      !(models::own_two_pass(settled) && past)) {
    r.params["keep_latents"] = true;
  }
  if (req.tensor_parallel.is_object()) {
    r.params["tensor_parallel"] = req.tensor_parallel;
  }
  // Regenerated: the draft's size, the refiner, and its arithmetic --
  // recorded, so a rebuild refines alike.
  if (refiner) {
    r.params["draft"] = {{"width", draft_w}, {"height", draft_h}};
    r.params["regenerate"] = refiner->id;
    r.params["regenerate_tuning"] = refine_tuning.empty()
                                        ? upscale_tuning(*refiner)
                                        : refine_tuning;
    stamp_reproducible_(r.params["regenerate_tuning"]);
  }
  if (req.first || req.last) {
    // The picture it opens on is <Picture 1> to the model (H3's I2VA:
    // "<Picture 1> (from [Shot 1]) is fully referenced"): its mentions
    // and tags so named, any other dropped. Opening on one and ending on
    // another (FL2VA), the two are named as that case of the guide names
    // them: "Picture 1", "Picture 2". Ending on one alone (L2VA, vpipe
    // 4a4a1f3a), it is <Picture 1>: "<Picture 1> (from [Shot N]) aligns
    // with the S.SS-second mark".
    const bool both = req.first && req.last;
    const std::string form = keyframe_tag(*m, both);
    if (form.find("{n}") != std::string::npos) {
      std::vector<std::string> tags;
      for (const auto& id : pf.inline_media) {
        const bool first = id && req.first && *id == *req.first;
        const bool last = id && req.last && *id == *req.last;
        tags.push_back(first ? numbered(form, 1)
                       : last ? numbered(form, both ? 2 : 1)
                              : std::string());
      }
      r.params["prompt"] = templated(*m, assist::tag_inline(pf.text, tags));
    }
    if (req.first) {
      r.inputs.push_back({"first", *req.first, 0});
    }
    if (req.last) {
      r.inputs.push_back({"last", *req.last, 0});
    }
    // As for an edit's base: what the request says, over the picture it
    // opens on as it looks (rendered for the job, submit_build_).
    if (req.first && !req.first_adjust.identity()) {
      r.params["base_adjust"] = media::to_json(req.first_adjust);
    }
    if (req.first && !req.first_crop.identity()) {
      r.params["base_crop"] = media::to_json(req.first_crop);
    }
  }
  // Guided: the clip it continues, its tail redone in the first
  // `frames` (a landing marks them out: their layer starts after).
  if (guide.is_object()) {
    r.params["continue_guide"] = {{"frames", overlap},
                                  {"latents", jget(guide, "latents", 7)}};
    r.inputs.push_back({"continue", *req.continue_from, 0});
    // ...asked for (Ref2VA's): recorded, so a rebuild is made alike.
    if (req.continue_through) {
      r.params["continue_through"] = true;
    }
  }
  // Made to a sound: pinned from its first frame, kept as its sound.
  if (req.audio_guide) {
    r.params["audio_guide"] = true;
    r.inputs.push_back({"audio_guide", *req.audio_guide, 0});
    if (held) {
      r.params["audio_held"] = true;
    }
  }
  // Its pictures pinned, one a frame, in order.
  if (!pins.empty()) {
    r.params["pins"] = pins;
    for (const auto& pin : req.pins) {
      r.inputs.push_back({"pin", pin.picture, 0});
    }
  }
  if (beside_refs) {
    r.params["keyframes_with_references"] = true;
  }
  if (refs) {
    // Guided, the clip continued is the guide, not a reference.
    GenerateVideoRequest read = req;
    if (guide.is_object()) {
      read.continue_from.reset();
    }
    VALTZ_ASSIGN(Json media, video_references_(*p, read, *m, fps));
    r.params["reference_media"] = media["list"];
    // The order the model reads them in: the recipe's inputs.
    for (const auto& e : media["list"]) {
      auto id = AssetId::parse(jget<std::string>(e, "asset", ""));
      r.inputs.push_back({jget<std::string>(e, "role", "reference"), *id,
                          0});
    }
    if (req.reference_sound && media["sound"].is_string()) {
      r.params["reference_sound"] = true;
    }
    // Each mention and tag named as the model names its medium -- a
    // RefMod the model is never told of (latents only) by its name, in
    // words.
    std::vector<std::string> tags;
    for (const auto& id : pf.inline_media) {
      const std::string key = id ? id->str() : std::string();
      std::string t = jget<std::string>(media["tags"], key.c_str(), "");
      if (t.empty() && id &&
          std::ranges::find(req.latents_only, *id) !=
              req.latents_only.end()) {
        t = refmod_words_(*p, *id);
      }
      tags.push_back(std::move(t));
    }
    r.params["prompt"] = templated(*m, assist::tag_inline(pf.text, tags));
  }
  // From the latents the clip kept: they cover its tail, or it is
  // refused now -- as it is built, they are carried.
  if (req.continue_from && req.continue_latents) {
    r.params["continue_latents"] = true;
    VALTZ_TRY(latent_carry_(req.project, *p, r, *req.continue_from));
  }
  // Its guide CLEANED (DESIGN §4e): through the end, from kept latents --
  // their frames are what is restored, and what the ramp starts from.
  if (req.clean_guide) {
    if (!guide.is_object() || !req.continue_latents) {
      return make_error(Code::InvalidArgument,
                        msg::kCleanGuideNeedsLatents);
    }
    VALTZ_ASSIGN(r.params["clean_guide"], clean_guide_spec_(*m));
  }
  // The words the refine reads, recorded so a rebuild refines alike.
  // Made by rule where none were given: the micro agent rewrites them in
  // their place (DESIGN §9c), the reference pictures shown to it, a step
  // of the request -- its build held for it, going on with the rule's
  // words if it says nothing usable.
  std::optional<JobId> rewrite;
  if (refiner) {
    const auto [refine, from] = refine_words_(
        *m, *refiner, segs, jget<std::string>(r.params, "prompt", ""),
        refs);
    if (!refine.empty()) {
      r.params["regenerate_prompt"] = refine;
      r.params["regenerate_prompt_from"] = from;
    }
    // Only where it has a picture to look at.
    const auto pictured = [&] {
      for (const auto& e : jget(r.params, "reference_media",
                                Json::array())) {
        if (jget<std::string>(e, "kind", "") == "image") {
          return true;
        }
      }
      return false;
    };
    if (from == "made" && _micro_refine && micro_model() && pictured()) {
      rewrite = JobId::make();
    }
  }
  // Made from its prompt as well as its media: the prompt, captured --
  // Valtz's segments with it.
  VALTZ_ASSIGN(project::RecipeInput pin,
               capture_prompt_(*p, req.project, whole.positional,
                               req.prompt_asset, req.prompt_name));
  r.inputs.push_back(pin);
  std::string name = req.name.empty()
                         ? result_name_(project::AssetKind::Video,
                                        one_line(assist::without_markdown(
                                            words)))
                         : req.name;
  VALTZ_ASSIGN(project::Asset a,
               p->define_derived(std::move(name), project::AssetKind::Video,
                                 r, 48, req.name.empty()));
  post_("assets.changed", JobId{}, {{"project", req.project},
                                    {"asset", a.id},
                                    {"reason", "defined"}});
  note_run_on_(a.id, req.run_on);
  VALTZ_TRY(scratch_made_(*p, req.project, a.id, pin.asset, req.scratch));
  VALTZ_ASSIGN(JobId job, submit_build_(req.project, a.id, a.name, {},
                                        std::nullopt, rewrite));
  // Recorded as a node that ran (as a picture's): its keyframes or its
  // references, the clip it continues and how, what it keeps whole.
  if (req.node.empty()) {
    std::vector<AssetId> refs;
    Json x = Json::object();
    if (req.first || req.last) {
      if (req.first) {
        refs.push_back(*req.first);
      }
      if (req.last) {
        refs.push_back(*req.last);
      }
      if (!req.first) {
        x["keyframes"] = "last";
      }
      if (!req.references.empty()) {
        x["references"] = id_list(req.references);
      }
    } else {
      refs = req.references;
    }
    if (req.audio_guide) {
      x["audio_guide"] = req.audio_guide->str();
    }
    if (!req.pins.empty()) {
      Json list = Json::array();
      for (const auto& pin : req.pins) {
        list.push_back({{"picture", pin.picture.str()},
                        {"frame", pin.frame},
                        {"steps", pin.steps}});
      }
      x["pins"] = list;
    }
    if (req.control) {
      x["control"] = req.control->str();
    }
    if (!req.more_controls.empty()) {
      x["more_controls"] = id_list(req.more_controls);
    }
    if (!req.control_strengths.empty()) {
      x["control_strengths"] = req.control_strengths;
    }
    if (row != refs) {
      x["row"] = id_list(row);
    }
    if (req.continue_from) {
      x["continue_from"] = req.continue_from->str();
    }
    if (req.tail_seconds > 0) {
      x["tail_seconds"] = req.tail_seconds;
    }
    if (req.continue_latents) {
      x["continue_latents"] = true;
    }
    if (req.continue_through) {
      x["continue_through"] = true;
    }
    if (req.clean_guide) {
      x["clean_guide"] = true;
    }
    if (req.keep_latents) {
      x["keep_latents"] = true;
    }
    if (req.reference_sound) {
      x["reference_sound"] = true;
    }
    if (!req.whole.empty()) {
      x["whole"] = id_list(req.whole);
    }
    if (!req.latents_only.empty()) {
      x["latents_only"] = id_list(req.latents_only);
    }
    if (req.regenerate) {
      x["regenerate"] = *req.regenerate;
    }
    if (req.steps > 0) {
      x["steps"] = req.steps;
    }
    if (!req.turbo) {
      x["turbo"] = false;
    }
    if (req.fps > 0) {
      x["fps"] = req.fps;
    }
    // Its length in seconds at the rate the node runs it at.
    const double rate =
        req.fps > 0 ? req.fps
                    : jget(jget(jget(m->engine, "vpipe", Json::object()),
                                "defaults", Json::object()),
                           "fps", 24.0);
    record_generation_(
        req.project, job,
        {{"target", "video"}, {"prompt", pin.asset.str()},
         {"refs", id_list(refs)}, {"model", m->id},
         {"preference", req.preference},
         {"custom", req.tuning.is_object() && !req.tuning.empty()},
         {"tuning", req.tuning}, {"width", req.width},
         {"height", req.height},
         {"seconds", req.frames > 0 ? req.frames / rate : 0.0},
         {"seed", req.seed}, {"extra", x}});
  }
  if (rewrite) {
    // Its writes join the request's command; the pictures as the model
    // numbers them (<Picture 1>, ...), each as it looks.
    if (project::Workspace* w = workspace_(req.project)) {
      if (const auto seq = w->undo().recording()) {
        std::lock_guard lk(_job_commands_mu);
        _job_commands[*rewrite] = seq;
      }
    }
    std::vector<engine::JobInput> pictures;
    for (const auto& e : jget(r.params, "reference_media", Json::array())) {
      const auto id = AssetId::parse(jget<std::string>(e, "asset", ""));
      if (jget<std::string>(e, "kind", "") != "image" || !id) {
        continue;
      }
      if (auto t = thumbnail(req.project, *id, 512); t.ok()) {
        pictures.push_back({"image", *t, {}, {}});
      }
    }
    const ProjectId pid = req.project;
    const AssetId clip = a.id;
    const JobId wid = *rewrite;
    // Asked what each picture shows; Valtz puts that in the labels'
    // place, the prompt's action kept as it is.
    const int shown = static_cast<int>(pictures.size());
    const std::string read = jget<std::string>(r.params, "prompt", "");
    const auto landed = [this, pid, clip, wid, shown,
                         read](std::optional<std::string> reply) {
      const std::string w =
          reply ? assist::micro_refine_words(
                      read, assist::micro_pictures(*reply, shown))
                : std::string();
      project::Project* p = project(pid);
      auto ca = p ? p->asset(clip)
                  : Result<project::Asset>(
                        make_error(Code::NotFound, "closed"));
      auto cr = ca.ok() ? p->recipe(ca->recipe)
                        : Result<project::Recipe>(ca.error());
      if (w.empty() || !cr.ok()) {
        return;
      }
      auto undo = join_(pid, wid);
      project::Recipe nr = std::move(*cr);
      nr.params["regenerate_prompt"] = w;
      nr.params["regenerate_prompt_from"] = "micro";
      if (auto st = p->set_recipe(clip, std::move(nr)); !st.ok()) {
        VALTZ_LOG_WARN("micro", "the 2K pass's words not kept: {}",
                       st.error().message);
      }
    };
    auto asked =
        shown == 0
            ? Result<JobId>(make_error(Code::NotFound, "no picture shown"))
            : submit_micro_(wid, "Say what the references show",
                            assist::micro_refine_request(shown),
                            std::move(pictures), 256, landed);
    if (!asked.ok()) {
      // Not asked after all: the build goes on with the rule's words.
      VALTZ_LOG_INFO("micro", "the 2K pass's words by rule: {}",
                     asked.error().message);
      release_held_(wid, JobState::Finished);
    }
  }
  // Named after its prompt: the micro agent's short name (DESIGN §9c).
  if (req.name.empty()) {
    name_from_prompt_(req.project, *p, a.id);
  }
  return job;
}

Result<std::string>
Controller::prompt_outline(const std::string& model,
                           const std::vector<assist::RefKind>& row,
                           std::string_view language,
                           assist::OutlineFrames frames) const
{
  const models::ModelEntry* m = _catalog.find(model);
  if (!m) {
    return make_error(Code::NotFound, msg::kUnknownModel,
                      {{"model", model}});
  }
  // A clip model opens on a picture, and ends on the next, as it can --
  // each where it is said to be (-2: none), else as the model takes the
  // row. A last frame said and no first: it ends on that one alone
  // (L2VA).
  const Json vp = jget(m->engine, "vpipe", Json::object());
  const auto picture = [&](int from, int skip) {
    for (int i = std::max(0, from); i < static_cast<int>(row.size()); ++i) {
      if (row[i] == assist::RefKind::Image && i != skip) {
        return i;
      }
    }
    return -1;
  };
  const bool ends = jget(vp, "last_frame", false);
  if (!jget(vp, "first_frame", false) || frames.first < -1) {
    frames.first = -1;
  } else if (frames.first == -1) {
    frames.first = picture(0, ends && frames.last >= 0 ? frames.last : -1);
  }
  if (!ends || frames.last < -1 || (frames.last == -1 && frames.first < 0)) {
    frames.last = -1;
  } else if (frames.last == -1) {
    frames.last = picture(0, frames.first);
  }
  if (frames.seconds <= 0) {
    const Json d = jget(vp, "defaults", Json::object());
    const double fps = jget(d, "fps", 24.0);
    frames.seconds = fps > 0 ? jget(d, "frames", 0) / fps : 0;
  }
  return assist::prompt_outline(jget(m->prompting, "outline", Json()),
                                language.empty() ? _cfg.language : language,
                                row, frames);
}

namespace {

// Vidu S3's area presets (vpipe's vidu-s3-media: the release's
// RESOLUTION_PRESETS), each its backbone's side; the clip is twice it.
struct ViduPreset {
  const char* name;
  int         side;
};
constexpr ViduPreset kViduPresets[] = {
    {"384", 384},  {"360p", 480}, {"512", 512},  {"480p", 640},
    {"540p", 720}, {"768", 768},  {"720p", 960}, {"1080p", 1440}};

// The preset whose doubled area lies nearest the one asked.
const ViduPreset&
vidu_preset(int width, int height)
{
  const double want =
      std::sqrt(std::max(1.0, static_cast<double>(width) * height)) / 2;
  const ViduPreset* best = &kViduPresets[0];
  for (const auto& p : kViduPresets) {
    if (std::abs(std::log(p.side / want)) <
        std::abs(std::log(best->side / want))) {
      best = &p;
    }
  }
  return *best;
}

// Python's round(): to nearest, ties to even (the release's sizes).
long long
py_round(double x)
{
  const double f = std::floor(x);
  const double d = x - f;
  if (d != 0.5) {
    return static_cast<long long>(d > 0.5 ? f + 1 : f);
  }
  const auto i = static_cast<long long>(f);
  return i % 2 == 0 ? i : i + 1;
}

// The clip's size for a picture (Avatar: each side rounded to 16) or a
// source (Editing: cut down to 16) of w x h at the preset: twice the
// backbone's grid, as vpipe makes it.
media::PixelSize
vidu_size(int side, int w, int h, bool avatar)
{
  if (w <= 0 || h <= 0) {
    return {side * 2, side * 2};
  }
  const double s = std::sqrt(static_cast<double>(side) * side /
                             (static_cast<double>(w) * h));
  const auto snap = [&](double v) -> int {
    const long long n = avatar ? py_round(v / 16.0)
                               : static_cast<long long>(v / 16.0);
    return static_cast<int>(std::max(1LL, n)) * 16;
  };
  return {snap(w * s) * 2, snap(h * s) * 2};
}

}  // namespace

Result<Controller::ViduInputs>
Controller::vidu_inputs_(const ProjectId& pid, project::Project& p,
                         const models::ModelEntry& m,
                         const std::vector<AssetId>& row, int asked_frames,
                         bool strict)
{
  const Json vp = jget(m.engine, "vpipe", Json::object());
  const bool avatar = jget<std::string>(vp, "task", "") == "avatar";
  const auto composed = [](const project::Asset& a) {
    return a.cls == project::AssetClass::Still ||
           a.cls == project::AssetClass::Composition;
  };
  // How long a sound or a clip is, seconds (0: not known).
  const auto seconds_of = [&](const project::Asset& a) -> double {
    if (composed(a)) {
      auto n = length_of_(pid, a.id, 0);
      const double rate = rate_of_(p, a).to_double();
      return n.ok() && rate > 0 ? static_cast<double>(*n) / rate : 0.0;
    }
    auto v = p.version(a.id);
    return v.ok() && v->info.duration.valid() ? v->info.duration.seconds()
                                              : 0.0;
  };
  std::optional<project::Asset> picture, sound, clip;
  std::vector<AssetId> pictures;
  for (const auto& id : row) {
    VALTZ_ASSIGN(project::Asset a, p.asset(id));
    if (a.kind == project::AssetKind::Image) {
      if (avatar && !picture) {
        picture = a;
      } else {
        pictures.push_back(a.id);
      }
    } else if (a.kind == project::AssetKind::Audio) {
      if (avatar && !sound) {
        sound = a;
      }
    } else if (a.kind == project::AssetKind::Video) {
      if (!avatar && !clip) {
        clip = a;
      } else if (avatar && !sound && sounds_(p, a, 0)) {
        sound = a;
      }
    }
  }
  const std::size_t most = avatar ? 3 : 2;
  if (pictures.size() > most) {
    pictures.resize(most);
  }
  if (strict && avatar && !picture) {
    return make_error(Code::InvalidArgument, msg::kViduNeedsPicture,
                      {{"model", m.name}});
  }
  if (strict && avatar && !sound) {
    return make_error(Code::InvalidArgument, msg::kViduNeedsSound,
                      {{"model", m.name}});
  }
  if (strict && !avatar && !clip) {
    return make_error(Code::InvalidArgument, msg::kViduNeedsClip,
                      {{"model", m.name}});
  }
  // Its length: Avatar's in half seconds, as long as its sound at most;
  // Editing's the clip's, the Length at most.
  const int asked = asked_frames;
  double duration = 0;
  int frames = 0;
  if (avatar) {
    duration = std::max(0.5, std::round((asked - 1) / 24.0 * 2) / 2);
    if (const double have = sound ? seconds_of(*sound) : 0.0; have > 0) {
      duration = std::min(duration, std::floor(have * 2) / 2);
    }
    if (duration < 0.5 && !strict) {
      duration = 0.5;
    } else if (duration < 0.5) {
      return make_error(Code::InvalidArgument, msg::kViduSoundTooShort,
                        {{"model", m.name},
                         {"name", sound ? sound->name : std::string()}});
    }
    frames = static_cast<int>(std::lround(duration * 24)) + 1;
  } else {
    duration = asked / 24.0;
    if (const double have = clip ? seconds_of(*clip) : 0.0; have > 0) {
      duration = std::min(duration, have);
    }
    frames = std::max(1, static_cast<int>(py_round(duration * 24)));
  }
  ViduInputs in;
  in.avatar = avatar;
  in.picture = std::move(picture);
  in.sound = std::move(sound);
  in.clip = std::move(clip);
  in.pictures = std::move(pictures);
  in.duration = duration;
  in.frames = frames;
  return in;
}

// A VIDU S3 clip (DESIGN §4y): Avatar Pro makes the row's first picture
// speak the row's first sound (or a clip's), its other pictures brought
// in from the start, as long as the Length in half seconds -- the sound
// at most; Editing Pro edits the row's first clip as the words instruct,
// its first two pictures what it brings in, the Length at most. Each at
// its picture's or clip's shape, the card's size choosing the area
// preset nearest it.
Result<JobId>
Controller::vidu_clip_(const GenerateVideoRequest& req, project::Project& p,
                       const models::ModelEntry& m)
{
  const Json vp = jget(m.engine, "vpipe", Json::object());
  const bool avatar = jget<std::string>(vp, "task", "") == "avatar";
  if (!_engine || !_engine->supports(engine::kOpGenerateVidu)) {
    return make_error(Code::Unsupported, msg::kViduNeedsEngine,
                      {{"model", m.name}});
  }
  if (req.continue_from) {
    return make_error(Code::Unsupported, msg::kViduNotContinued,
                      {{"model", m.name}});
  }
  // What the request names first -- the picture that speaks, its sound,
  // the references -- then the rest of the row, in its order.
  std::vector<AssetId> row;
  const auto add = [&](const AssetId& id) {
    if (std::ranges::find(row, id) == row.end()) {
      row.push_back(id);
    }
  };
  if (req.first) {
    add(*req.first);
  }
  if (req.audio_guide) {
    add(*req.audio_guide);
  }
  for (const auto& id : req.references) {
    add(id);
  }
  for (const auto& id : req.row) {
    add(id);
  }
  const Json defaults = jget(vp, "defaults", Json::object());
  VALTZ_ASSIGN(ViduInputs in,
               vidu_inputs_(req.project, p, m, row,
                            req.frames > 0 ? req.frames
                                           : jget(defaults, "frames", 121),
                            true));
  const auto& picture = in.picture;
  const auto& sound = in.sound;
  const auto& clip = in.clip;
  const auto& pictures = in.pictures;
  const double duration = in.duration;
  const int frames = in.frames;
  VALTZ_ASSIGN(PromptForm pf, prompt_form_(p, req.prompt, req.inline_media,
                                           row, true));
  const std::string words = assist::prompt_words(pf.positional);
  if (words.empty()) {
    return make_error(Code::InvalidArgument, msg::kPromptEmpty);
  }
  const int ask_w = req.width > 0 ? req.width : jget(defaults, "width", 1024);
  const int ask_h =
      req.height > 0 ? req.height : jget(defaults, "height", 1024);
  const ViduPreset& preset = vidu_preset(ask_w, ask_h);
  VALTZ_ASSIGN(media::PixelSize shape,
               own_frame_(p, avatar ? *picture : *clip, 0));
  const media::PixelSize size =
      vidu_size(preset.side, shape.width, shape.height, avatar);

  project::Recipe r;
  r.op = std::string(engine::kOpGenerateVideo);
  r.model = m.id;
  r.deterministic = false;
  r.params = {{"prompt", words},
              {"seed", req.seed >= 0 ? req.seed : random_seed()},
              {"width", size.width},
              {"height", size.height},
              {"frames", frames},
              {"fps", 24.0},
              {"duration", duration},
              {"resolution", preset.name},
              {"intermediate", intermediate_of(p)}};
  stamp_origin(r, m);
  apply_tuning_(r, m,
                models::resolve_tuning(m, tuning_context(m), req.preference,
                                       false,
                                       req.tuning.is_object()
                                           ? req.tuning
                                           : Json::object()),
                0);
  // Its live preview (taew2_2's), as a clip's: Custom's Live Preview the
  // engine's key, not a stage's.
  bool preview = req.preview;
  if (Json& t = r.params["tuning"]; t.is_object() && t.contains("preview")) {
    preview = preview && jget(t, "preview", true);
    t.erase("preview");
  }
  if (!preview) {
    r.params["preview"] = false;
  }
  if (avatar) {
    r.inputs.push_back({"first", picture->id, 0});
    r.inputs.push_back({"audio_guide", sound->id, 0});
    // The picture that speaks as it looks, the Adjust panel's over it.
    if (req.first && *req.first == picture->id) {
      if (!req.first_adjust.identity()) {
        r.params["base_adjust"] = media::to_json(req.first_adjust);
      }
      if (!req.first_crop.identity()) {
        r.params["base_crop"] = media::to_json(req.first_crop);
      }
    }
  } else {
    r.inputs.push_back({"source", clip->id, 0});
  }
  for (const auto& id : pictures) {
    r.inputs.push_back({"reference", id, 0});
  }
  VALTZ_ASSIGN(project::RecipeInput pin,
               capture_prompt_(p, req.project, pf.positional,
                               req.prompt_asset, req.prompt_name));
  r.inputs.push_back(pin);
  std::string name = req.name.empty()
                         ? result_name_(project::AssetKind::Video,
                                        one_line(assist::without_markdown(
                                            words)))
                         : req.name;
  VALTZ_ASSIGN(project::Asset a,
               p.define_derived(std::move(name), project::AssetKind::Video,
                                r, 48, req.name.empty()));
  post_("assets.changed", JobId{}, {{"project", req.project},
                                    {"asset", a.id},
                                    {"reason", "defined"}});
  note_run_on_(a.id, req.run_on);
  VALTZ_TRY(scratch_made_(p, req.project, a.id, pin.asset, req.scratch));
  VALTZ_ASSIGN(JobId job, submit_build_(req.project, a.id, a.name));
  if (req.node.empty()) {
    record_generation_(
        req.project, job,
        {{"target", "video"}, {"prompt", pin.asset.str()},
         {"refs", id_list(row)}, {"model", m.id},
         {"preference", req.preference},
         {"custom", req.tuning.is_object() && !req.tuning.empty()},
         {"tuning", req.tuning}, {"width", req.width},
         {"height", req.height}, {"seconds", frames / 24.0},
         {"seed", req.seed}, {"extra", Json::object()}});
  }
  if (req.name.empty()) {
    name_from_prompt_(req.project, p, a.id);
  }
  return job;
}

// A RefMod MADE (DESIGN §4s) as ComfyUI-MiniMaxH3Mod's creators make one:
// the row's pictures, clips and sounds -- in its order -- each fitted as
// the pack fits it (its short edge brought down to `refmod_resolution`,
// its sides onto 32's, 320 at least; several in Full Reference covered
// and centre-cropped onto the first's canvas), a clip's frames sampled
// onto H3's 17k + 5 grid, a sound's first seconds; encoded by H3's VAEs
// and made one file by the engine. The words, if any, are its
// description and its name.
Result<JobId>
Controller::make_refmod_(const GenerateVideoRequest& req, project::Project& p,
                         const models::ModelEntry& m)
{
  std::vector<AssetId> row = req.row;
  if (row.empty()) {
    row = req.references;
    for (const auto& k : {req.first, req.last}) {
      if (k) {
        row.push_back(*k);
      }
    }
  }
  if (row.empty()) {
    return make_error(Code::InvalidArgument, msg::kRefModNeedsMedia);
  }
  if (!runs_soon(m, "video", "refmod")) {
    return make_error(Code::NotFound, msg::kNoReferenceModel);
  }
  project::Recipe r;
  r.op = std::string(engine::kOpMakeRefMod);
  r.model = m.id;
  r.deterministic = true;
  apply_tuning_(r, m,
                models::resolve_tuning(m, tuning_context(m), req.preference,
                                       false,
                                       req.tuning.is_object()
                                           ? req.tuning
                                           : Json::object()),
                0);
  const Json t = jget(r.params, "tuning", Json::object());
  const bool full = jget(t, "refmod_full", false);
  const int res = jget(t, "refmod_resolution", 1024);
  const int frames = jget(t, "refmod_frames", 16);
  const double seconds = jget(t, "refmod_seconds", 30.0);
  // The pack's rounding: Python's, half to even.
  const auto grid32 = [](double v) {
    return std::max(32, static_cast<int>(std::nearbyint(v / 32)) * 32);
  };
  const auto fitted = [&](int w, int h) {
    const double s = std::min(1.0, res / static_cast<double>(std::min(w,
                                                                    h)));
    int tw = grid32(w * s), th = grid32(h * s);
    // At least 320 a side (the pack's ensure_min_size: H3's VAE tiles).
    if (std::min(tw, th) < 320) {
      const double u = 320.0 / std::min(tw, th);
      tw = std::max(320, static_cast<int>(std::nearbyint(tw * u / 32)) * 32);
      th = std::max(320, static_cast<int>(std::nearbyint(th * u / 32)) * 32);
    }
    return std::pair{tw, th};
  };
  // H3's reference-video grid: 5, 22, 39 ... frames; under 5, a still.
  const auto snap = [](std::int64_t n) -> std::int64_t {
    return n < 5 ? 1 : (n - 5) / 17 * 17 + 5;
  };
  int visual = 0;
  std::optional<std::pair<int, int>> canvas;
  Json sources = Json::array();
  std::vector<std::string> names;
  for (const auto& id : row) {
    VALTZ_ASSIGN(project::Asset a, p.asset(id));
    VALTZ_ASSIGN(project::AssetVersion v, p.version(id));
    const auto& info = v.info;
    Json s = Json::object();
    std::string role;
    if (a.kind == project::AssetKind::Audio ||
        (a.kind == project::AssetKind::Video && info.frame.width == 0)) {
      role = "sound";
      const double have = info.duration.seconds();
      s["duration_s"] = have > 0 ? std::min(seconds, have) : seconds;
    } else if (a.kind == project::AssetKind::Image ||
               a.kind == project::AssetKind::Video) {
      const int w = info.frame.width, h = info.frame.height;
      if (w <= 0 || h <= 0) {
        return make_error(Code::InvalidArgument, msg::kRefModSource,
                          {{"name", a.name}});
      }
      // Several in Full Reference share the first one's canvas, each
      // covered and centre-cropped onto it.
      if (full && !canvas && visual == 0 && row.size() > 1) {
        canvas = fitted(w, h);
      }
      const auto [tw, th] = canvas ? *canvas : fitted(w, h);
      s["width"] = tw;
      s["height"] = th;
      s["fit"] = canvas ? "crop" : "stretch";
      role = "picture";
      if (a.kind == project::AssetKind::Video) {
        std::int64_t have = info.frame_count;
        if (have <= 0 && info.frame_rate.num > 0) {
          have = std::llround(info.duration.seconds() *
                              info.frame_rate.to_double());
        }
        // Full Reference: the frames asked for; Compressed: the clip,
        // 240 frames at most, pooled after.
        const std::int64_t count =
            snap(std::max<std::int64_t>(1, std::min<std::int64_t>(
                                               have, full ? frames : 240)));
        s["first"] = 0;
        s["count"] = count;
        s["step"] = count > 1 ? std::max<std::int64_t>(
                                    1, (have - 1) / (count - 1))
                              : 1;
        role = "clip";
      }
      ++visual;
    } else {
      return make_error(Code::InvalidArgument, msg::kRefModSource,
                        {{"name", a.name}});
    }
    names.push_back(a.name);
    sources.push_back(std::move(s));
    r.inputs.push_back({role, id, 0});
  }
  const std::string words = one_line(assist::without_markdown(
      assist::prompt_words(req.prompt)));
  std::string name = !req.name.empty() ? req.name
                     : result_name_(project::AssetKind::RefMod,
                                    !words.empty()
                                        ? words
                                        : names.front() + " RefMod");
  name = std::string(utf8_prefix(name, 60));
  r.params["sources"] = std::move(sources);
  r.params["refmod"] = {
      {"name", name},
      {"compressed", !full},
      {"pool", jget(t, "refmod_grid", 16)},
      {"frames", frames},
      {"refine", jget(t, "refmod_refine", 500)},
      {"max_tokens", jget(t, "refmod_tokens", 5120)},
      {"resolution", res},
      {"description", words},
      {"concept_type", "generic"}};
  VALTZ_ASSIGN(project::Asset a,
               p.define_derived(name, project::AssetKind::RefMod, r, 48,
                                req.name.empty()));
  post_("assets.changed", JobId{}, {{"project", req.project},
                                    {"asset", a.id},
                                    {"reason", "defined"}});
  note_run_on_(a.id, req.run_on);
  return submit_build_(req.project, a.id, a.name);
}

Result<Json>
Controller::video_reference_tags(ProjectId pid, const std::string& model,
                                 const std::vector<AssetId>& refs,
                                 std::optional<AssetId> continue_from,
                                 const std::vector<AssetId>& latents_only)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  const models::ModelEntry* m = reference_model_(model);
  if (!m) {
    return make_error(Code::NotFound, msg::kNoReferenceModel);
  }
  GenerateVideoRequest req;
  req.references = refs;
  req.continue_from = continue_from;
  req.latents_only = latents_only;
  VALTZ_ASSIGN(Json media, video_references_(*p, req, *m, 24.0));
  return media["tags"];
}

const models::ModelEntry*
Controller::reference_model_(const std::string& model)
{
  if (!model.empty() && model != "auto") {
    return _catalog.find(model);
  }
  const models::ModelEntry* m = nullptr;
  for (const auto& a : auto_models()) {
    if (a.modality == "video" && a.op == "edit" && !a.chosen.empty()) {
      m = _catalog.find(a.chosen);
    }
  }
  return m;
}

Result<Json>
Controller::video_references_(project::Project& p,
                              const GenerateVideoRequest& req,
                              const models::ModelEntry& m, double fps)
{
  const Json vp = jget(m.engine, "vpipe", Json::object());
  const Json lim = jget(vp, "references", Json::object());
  // A reference read whole, by its file (vpipe's `references` list:
  // pictures, sounds), or a SPAN -- a clip, a trimmed sound, a clip's
  // tail -- cut exactly by vpipe's own stages into a reference port.
  // The list is read first, then the ports: that is the order the model
  // numbers them in, so it is the order recorded.
  Json listed = Json::array(), ported = Json::array();
  int pictures = 0, clips = 0, sounds = 0, ports = 0;
  // A clip or a sound is CUT to the clip's length by the model's encoder
  // unless the request keeps it whole ("whole": the encoder told so).
  const auto kept_whole = [&](AssetId id, const std::string& role) {
    return role == "reference" &&
           std::ranges::find(req.whole, id) != req.whole.end();
  };
  // A reference is WHOLE: a span of something is a composition whose
  // layer marks it, drawn as it is when the job starts (DESIGN §6a).
  auto add = [&](AssetId id, const std::string& role) -> Status {
    VALTZ_ASSIGN(project::Asset a, p.asset(id));
    Json e = {{"asset", id.str()}, {"role", role}};
    if (a.kind != project::AssetKind::Image && kept_whole(id, role)) {
      e["whole"] = true;
    }
    switch (a.kind) {
    case project::AssetKind::Image:
      e["kind"] = "image";
      e["route"] = "list";
      ++pictures;
      listed.push_back(std::move(e));
      return ok_status();
    case project::AssetKind::Video: {
      const bool audio = sounds_(p, a, 0);
      e["kind"] = "video";
      e["route"] = "port";
      e["audio"] = audio;
      ++clips;
      sounds += audio ? 1 : 0;
      ports += audio ? 2 : 1;
      ported.push_back(std::move(e));
      return ok_status();
    }
    case project::AssetKind::Audio:
      e["kind"] = "audio";
      e["route"] = "list";
      ++sounds;
      listed.push_back(std::move(e));
      return ok_status();
    case project::AssetKind::RefMod: {
      // A RefMod (DESIGN §4s): each member a reference of its own, on
      // ports -- a picture's or a clip's two (its latent decoded for the
      // vision tower, then the latent itself attached), a sound's one --
      // read whole, as they were made. Given to the video model ALONE,
      // a port each: the latent, nothing decoded, nothing named.
      const auto kinds = refmod_kinds_(p, id);
      if (kinds.empty() || role != "reference") {
        return make_error(Code::InvalidArgument, msg::kVideoReferenceKind,
                          {{"name", a.name}});
      }
      const bool alone =
          std::ranges::find(req.latents_only, id) != req.latents_only.end();
      int used = 0;
      for (const auto& k : kinds) {
        (k == "image" ? pictures : k == "video" ? clips : sounds) += 1;
        used += k == "audio" || alone ? 1 : 2;
      }
      e["kind"] = "refmod";
      e["route"] = "port";
      e["members"] = kinds;
      e["ports"] = used;
      e["whole"] = true;
      if (alone) {
        e["latents_only"] = true;
      }
      ports += used;
      ported.push_back(std::move(e));
      return ok_status();
    }
    default:
      return make_error(Code::InvalidArgument, msg::kVideoReferenceKind,
                        {{"name", a.name}});
    }
  };
  // The clip continued first among the spans: <Video 1>.
  if (req.continue_from) {
    VALTZ_ASSIGN(project::Asset c, p.asset(*req.continue_from));
    if (c.kind != project::AssetKind::Video) {
      return make_error(Code::InvalidArgument, msg::kContinueNeedsClip);
    }
    VALTZ_TRY(add(*req.continue_from, "continue"));
    // Its tail: whole grid lengths (17n + 5 frames for H3: the encoder
    // keeps a clip's FIRST such frames, so any other count would lose the
    // moment it picks up from), at most what it has. A clip's is the
    // catalog's (or `tail_seconds`); a COMPOSITION -- a guide
    // (continuation_guide) or any timeline -- is read whole, as every
    // span is (DESIGN §6a).
    std::int64_t have = 0;
    double rate = fps;
    if (auto n = clip_frames_(p, c); n.ok()) {
      have = n->first;
      rate = n->second.num > 0 ? static_cast<double>(n->second.num) /
                                     n->second.den
                               : fps;
    }
    // In the model's frames.
    have = static_cast<std::int64_t>(
        std::floor(static_cast<double>(have) * fps / rate + 1e-6));
    std::int64_t want = jget(lim, "tail_frames", 90);
    if (c.cls == project::AssetClass::Composition) {
      want = have;
    } else if (req.tail_seconds > 0) {
      want = std::lround(req.tail_seconds * fps);
    }
    const Json grid = jget(vp, "frame_grid", Json::object());
    const std::int64_t step = std::max(1, jget(grid, "step", 1));
    const std::int64_t off = std::max(1, jget(grid, "offset", 1));
    std::int64_t tail = std::min<std::int64_t>(want, have > 0 ? have : want);
    tail = tail < off + step ? tail : off + (tail - off) / step * step;
    ported.back()["tail_frames"] = tail;
  }
  for (const auto& id : req.references) {
    if (req.continue_from && id == *req.continue_from) {
      continue;  // read once, as the clip continued
    }
    VALTZ_TRY(add(id, "reference"));
  }
  const int total = pictures + clips + sounds;
  if (pictures > jget(lim, "max_pictures", 9) ||
      clips > jget(lim, "max_clips", 3) ||
      sounds > jget(lim, "max_sounds", 3) ||
      total > jget(lim, "max_total", 12) || ports > jget(lim, "ports", 6)) {
    return make_error(Code::InvalidArgument, msg::kVideoTooManyReferences,
                      {{"pictures", std::to_string(jget(lim, "max_pictures",
                                                        9))},
                       {"clips", std::to_string(jget(lim, "max_clips", 3))},
                       {"sounds", std::to_string(jget(lim, "max_sounds", 3))},
                       {"total", std::to_string(jget(lim, "max_total", 12))}});
  }
  if (pictures + clips == 0) {
    return make_error(Code::InvalidArgument,
                      msg::kVideoReferencesNeedPicture);
  }
  // Each one's tag, counted within its kind in the order read; a clip
  // with its sound is its <Video k> and an <Audio j>.
  const Json fmt = jget(m.prompting, "reference_tags", Json::object());
  auto tag = [&](const std::string& kind, int n) {
    std::string t = jget<std::string>(fmt, kind.c_str(), "");
    if (const auto at = t.find("{n}"); at != std::string::npos) {
      t.replace(at, 3, std::to_string(n));
    }
    return t;
  };
  Json out = {{"list", Json::array()}, {"tags", Json::object()},
              {"sound", Json()}};
  int n_image = 0, n_video = 0, n_audio = 0;
  for (Json* group : {&listed, &ported}) {
    for (auto& e : *group) {
      const auto kind = jget<std::string>(e, "kind", "");
      // A RefMod's members each numbered in their kind; it is named by
      // its first picture or clip, else its first sound. Given to the
      // video model alone it is in no presentation: not numbered, not
      // named, the ones after it numbered without it.
      if (kind == "refmod" && jget(e, "latents_only", false)) {
        const auto id = jget<std::string>(e, "asset", "");
        if (!out["tags"].contains(id)) {
          out["tags"][id] = "";
        }
        out["list"].push_back(e);
        continue;
      }
      if (kind == "refmod") {
        Json numbers = Json::array();
        std::string named, sound_tag;
        for (const auto& k : jget(e, "members", Json::array())) {
          const auto mk = k.get<std::string>();
          const int n = mk == "image"   ? ++n_image
                        : mk == "video" ? ++n_video
                                        : ++n_audio;
          numbers.push_back(n);
          if (mk != "audio" && named.empty()) {
            named = tag(mk, n);
          } else if (mk == "audio" && sound_tag.empty()) {
            sound_tag = tag(mk, n);
          }
        }
        e["numbers"] = std::move(numbers);
        const auto id = jget<std::string>(e, "asset", "");
        if (!out["tags"].contains(id)) {
          out["tags"][id] = named.empty() ? sound_tag : named;
        }
        out["list"].push_back(e);
        continue;
      }
      const int n = kind == "image"   ? ++n_image
                    : kind == "video" ? ++n_video
                                      : ++n_audio;
      if (kind == "video" && jget(e, "audio", false)) {
        ++n_audio;
      }
      e["number"] = n;
      const auto id = jget<std::string>(e, "asset", "");
      if (!out["tags"].contains(id)) {
        out["tags"][id] = tag(kind, n);
      }
      // The first sound reference: what `reference_sound` keeps.
      if (kind == "audio" && out["sound"].is_null()) {
        out["sound"] = jget<std::string>(e, "asset", "");
      }
      out["list"].push_back(e);
    }
  }
  return out;
}

// ---- ASSET OPERATIONS (asset-ops.h, DESIGN §4j) ------------------------

Result<Controller::AssetOpResult>
Controller::run_asset_operation(AssetOpRequest req)
{
  const AssetOperation* op = find_asset_operation(req.operation);
  if (!op) {
    return make_error(Code::InvalidArgument, msg::kUnknownOperation,
                      {{"operation", req.operation}});
  }
  // One command each, its kind the operation's name: undone, the request
  // goes -- its assets, its task -- and, once made, what it made.
  auto undo = command_(req.project, std::string(op->name), req.asset,
                       req.layer);
  project::Project* p = project(req.project);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(req.asset));
  if (req.model.empty()) {
    req.model = "auto";
  }
  if (!req.options.is_object()) {
    req.options = Json::object();
  }
  if (op->name == "transcribe") {
    return transcribe_(req, *p, a);
  }
  if (op->name == "summarize") {
    return summarize_(req, *p, a);
  }
  if (op->name == "separate" || op->name == "separate-lead") {
    return separate_(req, *op, *p, a);
  }
  if (op->name == "interpolate") {
    return interpolate_(req, *p, a);
  }
  if (op->name == "beats") {
    return track_beats_(req, *p, a);
  }
  if (op->name == "shots") {
    return detect_shots_(req, *p, a);
  }
  if (op->name == "clay") {
    return clay_(req, *op, *p, a);
  }
  if (op->name == "depth" || op->name == "pose" || op->name == "edges") {
    return guide_(req, *op, *p, a);
  }
  if (op->name == "mesh" || op->name == "gaussians") {
    return to_3d_(req, *op, *p, a);
  }
  return upscale_(req, *p, a);
}

Json
Controller::asset_operations_json() const
{
  const auto caps = capabilities();
  // The helper, which watches video when it can (summarize's first pick).
  const models::ModelEntry* helper = assistant_model();
  Json out = Json::array();
  for (const auto& op : asset_operations()) {
    Json takes = Json::array();
    for (const auto& t : op.takes) {
      // No model (a sound's beats): it runs where the engine has its op.
      if (!t.capability) {
        const bool runs = _engine && _engine->available() &&
                          _engine->supports(t.op);
        const auto avail = !_engine || !_engine->available()
                               ? models::Availability::NoEngine
                           : runs ? models::Availability::Ready
                                  : models::Availability::NotWired;
        takes.push_back({{"kind", project::to_str(t.kind)},
                         {"op", std::string(t.op)},
                         {"capability", ""},
                         {"ready", runs},
                         {"availability", models::to_str(avail)},
                         {"model", ""},
                         {"model_name", ""},
                         {"family", ""}});
        continue;
      }
      const auto it = std::ranges::find(
          caps, *t.capability, &models::CapabilityStatus::capability);
      const auto avail = it != caps.end()
                             ? it->availability
                             : models::Availability::NotOffered;
      // What Auto runs -- or, none here, what it would once downloaded:
      // an upscale Settings › Upscaling's pick where it is installed.
      const bool up = t.capability == models::Capability::UpscaleVideo ||
                      t.capability == models::Capability::UpscaleImage;
      const bool frames =
          t.capability == models::Capability::InterpolateVideo;
      const models::ModelEntry* m = operation_model_(
          *t.capability, "auto",
          up       ? chosen_upscaler_(*t.capability)
          : frames ? chosen_interpolator_()
                   : helper);
      if (!m && it != caps.end() && !it->chosen.empty()) {
        m = _catalog.find(it->chosen);
      }
      Json tk = {{"kind", project::to_str(t.kind)},
                 {"op", std::string(t.op)},
                 {"capability", models::to_str(*t.capability)},
                 {"ready", avail == models::Availability::Ready},
                 {"availability", models::to_str(avail)},
                 {"model", m ? m->id : std::string()},
                 {"model_name", m ? m->name : std::string()},
                 {"family", m ? m->family : std::string()}};
      takes.push_back(std::move(tk));
    }
    Json makes = Json::array();
    for (const auto& k : op.makes) {
      makes.push_back(std::string(k));
    }
    out.push_back({{"name", std::string(op.name)},
                   {"label", std::string(op.label)},
                   {"on_layer", op.on_layer},
                   {"makes", std::move(makes)},
                   {"takes", std::move(takes)}});
  }
  return out;
}

const models::ModelEntry*
Controller::operation_model_(
    models::Capability cap, const std::string& model,
    const models::ModelEntry* prefer,
    const std::function<bool(const models::ModelEntry&)>& fits) const
{
  if (!engine_runs_(cap)) {
    return nullptr;
  }
  const auto serves = [&](const models::ModelEntry& e) {
    return e.has(cap) && upscaler_runs_(e) && (!fits || fits(e));
  };
  // With what it needs beside it (catalog `requires`).
  const auto installed = [&](const models::ModelEntry& e) {
    return ready_(e);
  };
  // Named: installed, or downloading (its job waits for it).
  if (!model.empty() && model != "auto") {
    const auto* e = _catalog.find(model);
    return e && serves(*e) && coming_(*e) ? e : nullptr;
  }
  if (prefer && serves(*prefer) && installed(*prefer)) {
    return prefer;
  }
  // Auto's: never one chosen by name alone (catalog `by_name`: Open-H3-
  // Regenerate-2K, hours where FlashVSR takes minutes).
  const models::ModelEntry* best = nullptr;
  for (const bool soon : {false, true}) {
    for (const auto& e : _catalog.models()) {
      if (serves(e) && !e.by_name && (soon ? coming_(e) : installed(e)) &&
          (!best || e.rank > best->rank)) {
        best = &e;
      }
    }
    if (best) {
      break;
    }
  }
  return best;
}

bool
Controller::ready_(const models::ModelEntry& e) const
{
  const auto installed = [&](const models::ModelEntry& x) {
    return _store->info(x).state == models::InstallState::Installed;
  };
  // What it needs, with its weights: a FRAME (catalog `frame`: configs,
  // no DiT) is ready itself -- a DiT of Custom's runs it -- but serves
  // no model that needs it (a refiner, P-H3-Image read its DiT).
  const auto whole = [&](const models::ModelEntry& x) {
    const auto i = _store->info(x);
    return (i.state == models::InstallState::Installed && !i.frame) ||
           part_found_(e, x);
  };
  return installed(e) && models::needs_met(_catalog, e, whole);
}

// A part `e` reads (catalog `shares`) counts where it is found for it --
// a ComfyUI file of it, the folder itself (a repack's text_encoders/ and
// vae/), a folder beside it (find_part_) -- not only as its own row.
bool
Controller::part_found_(const models::ModelEntry& e,
                        const models::ModelEntry& part) const
{
  if (e.shares.empty()) {
    return false;
  }
  const auto ei = _store->info(e);
  return std::ranges::any_of(e.shares, [&](const auto& sh) {
    return sh.model == part.id && !find_part_(e, ei.dir, &ei, sh).empty();
  });
}

std::pair<std::string, std::string>
Controller::refine_words_(const models::ModelEntry& m,
                          const models::ModelEntry& refiner,
                          const assist::PromptSegments& segs,
                          const std::string& prompt, bool referenced) const
{
  // The words a clip's regenerate pass reads (DESIGN §4q), in ONE place:
  //  1. the prompt's own "regenerate_prompt:" segment -- the person's, or
  //     the enhancer's, which writes one for a clip refined on another
  //     model;
  //  2. (later: a small model of Valtz's own -- a micro agent of the 2B
  //     tier -- rewriting the model's words for the refine, a text task
  //     run as a step of the generation before its graph; it goes here,
  //     and the recipe says it wrote them);
  //  3. where the refine runs another model than the draft (a Ref2VA
  //     clip's runs FL2VA, which reads no references), words made from
  //     the model's own (assist::refine_prompt), else a neutral line --
  //     as Render Upscaled makes them;
  //  4. none: the refine reads the draft's own conditioning (FL2VA's).
  // Returned with where they came from: "segment", "made" -- or none.
  const auto it = segs.segments.find(std::string(assist::kRegeneratePrompt));
  if (it != segs.segments.end()) {
    const std::string w = assist::prompt_words(it->second);
    if (!w.empty()) {
      return {w, "segment"};
    }
  }
  const Json spec = jget(jget(refiner.engine, "vpipe", Json::object()),
                         "regenerate", Json::object());
  const auto base = jget<std::string>(spec, "base", "");
  // In context (Open-H3-Regenerate-2K-IC) the refine reads words always
  // -- the scene after the release's task -- and only the draft as a
  // reference: <Picture 1> and the rest named in words.
  // A draft that read references (Ref2VA-like on FL2VA) is no
  // conditioning its refine can read: words of its own, as Ref2VA's.
  if ((base.empty() || base == m.id) && !jget(spec, "in_context", false) &&
      !referenced) {
    return {};
  }
  std::string made = assist::refine_prompt(prompt);
  return {made.empty() ? std::string(kRegenerateWords) : std::move(made),
          "made"};
}

std::vector<const models::ModelEntry*>
Controller::refiners_of_(const models::ModelEntry& m) const
{
  std::vector<const models::ModelEntry*> out;
  const Json rg = jget(jget(m.engine, "vpipe", Json::object()),
                       "regenerate", Json());
  const Json with = jget(rg, "with", Json());
  const auto add = [&](const Json& id) {
    if (const auto* e = id.is_string()
            ? _catalog.find(id.get<std::string>()) : nullptr) {
      out.push_back(e);
    }
  };
  if (with.is_array()) {
    for (const auto& id : with) {
      add(id);
    }
  } else {
    add(with);
  }
  return out;
}

bool
Controller::refiner_runs_(const models::ModelEntry& re) const
{
  if (!ready_(re) || !_engine ||
      !_engine->supports(engine::kOpRegenerateVideo)) {
    return false;
  }
  const bool ic = jget(jget(jget(re.engine, "vpipe", Json::object()),
                            "regenerate", Json::object()),
                       "in_context", false);
  return !ic || _engine->supports(engine::kOpRegenerateInContext);
}

bool
Controller::upscaler_runs_(const models::ModelEntry& e) const
{
  if (!_engine || !_engine->available()) {
    return true;
  }
  // A scene's Gaussians (Depth Anything 3), a moving scene's (NoPo4D):
  // on a vpipe with its stage.
  if (e.role == "gaussians") {
    const Json g = jget(jget(e.engine, "vpipe", Json::object()), "gaussians",
                        Json::object());
    if (jget(g, "moving", false)) {
      return _engine->supports(engine::kOpMovingGaussians);
    }
    if (jget(g, "picture_only", false)) {
      return _engine->supports(engine::kOpScenePicture);
    }
    return !jget(g, "scene", false) ||
           _engine->supports(engine::kOpSceneGaussians);
  }
  if (e.role != "upscale") {
    return true;
  }
  const auto kind = jget<std::string>(
      jget(jget(e.engine, "vpipe", Json::object()), "upscale",
           Json::object()),
      "kind", "");
  if (kind == "relayvsr") {
    return _engine->supports(engine::kOpUpscaleRelay);
  }
  if (kind == "seedvr2") {
    return _engine->supports(engine::kOpUpscaleSeedVR2);
  }
  if (kind == "esrgan") {
    return _engine->supports(engine::kOpUpscaleEsrgan);
  }
  return kind != "kandinsky" ||
         _engine->supports(engine::kOpUpscaleKandinsky);
}

std::string
Controller::refiner_by_(const models::ModelEntry& re)
{
  return jget(jget(jget(re.engine, "vpipe", Json::object()), "regenerate",
                   Json::object()),
              "in_context", false)
             ? "regenerate-ic" : "regenerate";
}

const models::ModelEntry*
Controller::refine_with_(const models::ModelEntry& m,
                         models::TuningContext& ctx, const Json& overrides,
                         int width, int height, bool itself) const
{
  // The size says whether a refiner is taken by itself; the values, which
  // one -- its options laid in the first's place.
  const Json rg = jget(jget(m.engine, "vpipe", Json::object()),
                       "regenerate", Json());
  ctx.past = itself && rg.is_object() &&
             std::min(width, height) > jget(rg, "above", 768);
  const auto by = overrides.is_object()
                      ? jget<std::string>(overrides, "two_pass_by", "")
                      : std::string();
  if (ctx.two_pass_refiners.contains(by) && by != ctx.refiner_by) {
    for (const auto* r : refiners_of_(m)) {
      if (refiner_by_(*r) == by && refiner_runs_(*r)) {
        ctx.refiner = r;
        ctx.refiner_values = upscale_tuning(*r);
        ctx.refiner_by = by;
        const auto* fd = _catalog.find(jget<std::string>(
            jget(jget(r->engine, "vpipe", Json::object()), "regenerate",
                 Json::object()),
            "fast_decoder", ""));
        ctx.fast_decoder_installed = fd && coming_(*fd);
        break;
      }
    }
  }
  return ctx.refiner;
}

const models::ModelEntry*
Controller::refiner_of_(const models::ModelEntry& m) const
{
  const auto all = refiners_of_(m);
  std::string chosen;
  {
    std::lock_guard lk(_upscale_tuning_mu);
    chosen = jget<std::string>(jget(_upscale_tuning, "use", Json()),
                               "regenerate", "");
  }
  for (const auto* re : all) {
    if (re->id == chosen && refiner_runs_(*re)) {
      return re;
    }
  }
  for (const auto* re : all) {
    if (refiner_runs_(*re)) {
      return re;
    }
  }
  return nullptr;
}

std::string
Controller::clip_words_(project::Project& p, const project::Asset& clip,
                        const std::string& fallback) const
{
  // What made it: a generation's prompt as its model read it -- through
  // an edited copy's original, a few steps up at most -- made fit for the
  // refine, which reads no references (assist::refine_prompt); the words
  // its own refine read, where it was regenerated with some.
  project::Asset a = clip;
  for (int up = 0; up < 4 && a.origin == project::Origin::Derived; ++up) {
    auto r = p.recipe(a.recipe);
    if (!r.ok()) {
      break;
    }
    if (const auto w = jget<std::string>(r->params, "regenerate_prompt", "");
        !w.empty()) {
      return w;
    }
    if (const auto w = assist::refine_prompt(
            jget<std::string>(r->params, "prompt", ""));
        !w.empty()) {
      return w;
    }
    const auto src = std::ranges::find(r->inputs, std::string("source"),
                                       &project::RecipeInput::role);
    if (src == r->inputs.end()) {
      break;
    }
    auto next = p.asset(src->asset);
    if (!next.ok()) {
      break;
    }
    a = std::move(*next);
  }
  // What was said of it: its summary (Summarize Video), the newest.
  if (auto deps = p.dependents(clip.id, false); deps.ok()) {
    std::string said;
    std::int64_t when = -1;
    for (const auto& id : *deps) {
      auto d = p.asset(id);
      if (!d.ok() || d->kind != project::AssetKind::Text || d->head == 0) {
        continue;
      }
      auto r = p.recipe(d->recipe);
      if (!r.ok() || r->op != engine::kOpSummarizeVideo ||
          d->modified_ms <= when) {
        continue;
      }
      if (auto text = p.read_text(id); text.ok() && !text->empty()) {
        said = std::string(utf8_prefix(*text, 4000));
        when = d->modified_ms;
      }
    }
    if (!said.empty()) {
      return said;
    }
  }
  return fallback;
}

Result<Controller::AssetOpResult>
Controller::make_from_(
    ProjectId pid, project::Project& p, const project::Asset& src,
    std::vector<OpMade> made, bool beside,
    const std::function<void(const std::vector<AssetId>&)>& before,
    const std::function<void(const std::vector<AssetId>&)>& failed)
{
  if (made.empty()) {
    return make_error(Code::Internal, "an operation that makes nothing");
  }
  AssetOpResult out;
  std::string title;
  for (auto& m : made) {
    // Each says which of the job's outputs it holds: rebuilt alone, it
    // keeps that one.
    if (!m.output.empty()) {
      m.recipe.params["output"] = m.output;
    }
    VALTZ_ASSIGN(project::Asset a,
                 p.define_derived(m.name, m.kind, m.recipe, 96));
    // Beside what it is made from, in the list.
    if (beside && !src.folder.empty()) {
      (void)p.set_asset_folder(a.id, src.folder);
    }
    post_("assets.changed", JobId{}, {{"project", pid},
                                      {"asset", a.id},
                                      {"reason", "defined"}});
    if (out.made.empty()) {
      title = a.name;
    }
    out.made.push_back(a.id);
  }
  if (before) {
    before(out.made);
  }
  std::vector<std::pair<std::string, AssetId>> companions;
  for (std::size_t i = 1; i < made.size(); ++i) {
    companions.emplace_back(made[i].output, out.made[i]);
  }
  auto job = submit_build_(pid, out.made.front(), title,
                           std::move(companions));
  if (!job.ok()) {
    if (failed) {
      failed(out.made);
    }
    return job.error();
  }
  out.job = *job;
  return out;
}

Result<Controller::AssetOpResult>
Controller::transcribe_(const AssetOpRequest& req, project::Project& p,
                        const project::Asset& src)
{
  // A sound, or a clip with one (a composition's: its mix).
  const bool timed = src.kind == project::AssetKind::Audio ||
                     src.kind == project::AssetKind::Video;
  if (!timed || !sounds_(p, src, 0) ||
      ((src.cls == project::AssetClass::Flat ||
        src.cls == project::AssetClass::Generated) && src.head == 0)) {
    return make_error(Code::InvalidArgument, msg::kTranscribeNeedsSound,
                      {{"name", src.name}});
  }
  // The speech model; its voice detector; the tagger when there is one.
  const models::ModelEntry* m =
      operation_model_(models::Capability::Transcribe, req.model);
  if (!m) {
    return make_error(Code::NotFound, msg::kNoTranscriber);
  }
  const Json listen = jget(jget(m->engine, "vpipe", Json::object()),
                           "listen", Json::object());
  const auto installed = [&](const std::string& id) {
    const auto* e = _catalog.find(id);
    return e && coming_(*e);
  };
  const auto vad = jget<std::string>(listen, "vad", "");
  if (vad.empty() || !installed(vad)) {
    return make_error(Code::NotFound, msg::kNoTranscriber);
  }
  const auto tagger = jget<std::string>(listen, "tagger", "");
  project::Recipe r;
  r.op = std::string(engine::kOpTranscribeAudio);
  r.model = m->id;
  r.deterministic = true;
  r.params = {{"name", src.name}, {"vad", vad}};
  if (!tagger.empty() && installed(tagger)) {
    r.params["tagger"] = tagger;
  }
  // Its VOICE apart, where one is given (a separator's vocals of it):
  // what the speech is heard from, the music out of the way; the sounds
  // still heard in the whole (DESIGN §4ab).
  std::optional<project::Asset> voice;
  if (const auto v = jget<std::string>(req.options, "voice", "");
      !v.empty()) {
    auto id = AssetId::parse(v);
    auto a = id ? p.asset(*id) : Result<project::Asset>(make_error(
                                     Code::NotFound, "no voice"));
    if (!a.ok() || a->kind != project::AssetKind::Audio) {
      return make_error(Code::InvalidArgument, msg::kTranscribeNeedsSound,
                        {{"name", v}});
    }
    voice = *a;
  }
  if (const auto language = jget<std::string>(req.options, "language", "");
      !language.empty()) {
    r.params["language"] = language;
  }
  const bool drawn = src.cls == project::AssetClass::Composition;
  r.inputs.push_back({"source", src.id, drawn ? 0 : src.head});
  if (voice) {
    r.inputs.push_back({"voice", voice->id,
                        voice->cls == project::AssetClass::Composition
                            ? 0
                            : voice->head});
  }
  stamp_origin(r, *m);
  std::vector<OpMade> made;
  made.push_back({std::format("{} transcript", src.name),
                  project::AssetKind::Text, std::move(r), ""});
  return make_from_(req.project, p, src, std::move(made), true);
}

Result<Controller::AssetOpResult>
Controller::track_beats_(const AssetOpRequest& req, project::Project& p,
                         const project::Asset& src)
{
  // A sound, or a clip with one (a composition's: its mix) -- heard
  // whole, as the transcriber hears it.
  const bool timed = src.kind == project::AssetKind::Audio ||
                     src.kind == project::AssetKind::Video;
  if (!timed || !sounds_(p, src, 0) ||
      ((src.cls == project::AssetClass::Flat ||
        src.cls == project::AssetClass::Generated) && src.head == 0)) {
    return make_error(Code::InvalidArgument, msg::kBeatsNeedSound,
                      {{"name", src.name}});
  }
  if (!_engine || !_engine->supports(engine::kOpTrackBeats)) {
    return make_error(Code::Unsupported, msg::kEngineCannotRun,
                      {{"operation", std::string(engine::kOpTrackBeats)}});
  }
  // No model: vpipe's own arithmetic, the same beats every time.
  project::Recipe r;
  r.op = std::string(engine::kOpTrackBeats);
  r.deterministic = true;
  r.params = {{"name", src.name}};
  const bool drawn = src.cls == project::AssetClass::Composition;
  r.inputs.push_back({"source", src.id, drawn ? 0 : src.head});
  std::vector<OpMade> made;
  made.push_back({std::format("{} beats", src.name),
                  project::AssetKind::Text, std::move(r), ""});
  // Attached to what it is made from in the same command (an undo takes
  // both back): its timelines show them once they are found.
  const std::optional<AssetId> was = src.beats;
  const ProjectId pid = req.project;
  const AssetId media = src.id;
  return make_from_(
      req.project, p, src, std::move(made), true,
      [&](const std::vector<AssetId>& ids) {
        (void)p.update_asset(ids.front(), [](project::Asset& b) {
          b.tags.push_back("beats");
          return ok_status();
        });
        (void)p.update_asset(media, [&](project::Asset& a) {
          a.beats = ids.front();
          return ok_status();
        });
        post_("assets.changed", JobId{}, {{"project", pid},
                                          {"asset", media},
                                          {"reason", "beats"}});
      },
      [&](const std::vector<AssetId>&) {
        (void)p.update_asset(media, [&](project::Asset& a) {
          a.beats = was;
          return ok_status();
        });
      });
}

Result<Controller::AssetOpResult>
Controller::detect_shots_(const AssetOpRequest& req, project::Project& p,
                          const project::Asset& src)
{
  // A clip, or a timeline with a picture: every frame of it read.
  const bool drawn = src.cls == project::AssetClass::Composition;
  if (src.kind != project::AssetKind::Video ||
      (!drawn && src.head == 0)) {
    return make_error(Code::InvalidArgument, msg::kShotsNeedPicture,
                      {{"name", src.name}});
  }
  if (!_engine || !_engine->supports(engine::kOpDetectShots)) {
    return make_error(Code::Unsupported, msg::kEngineCannotRun,
                      {{"operation", std::string(engine::kOpDetectShots)}});
  }
  // No model: the plugin's own arithmetic, the same shots every time.
  project::Recipe r;
  r.op = std::string(engine::kOpDetectShots);
  r.deterministic = true;
  r.params = {{"name", src.name}};
  for (const char* k : {"cut_threshold", "min_shot_frames",
                        "detector_units"}) {
    if (req.options.contains(k) && req.options[k].is_number()) {
      r.params[k] = req.options[k];
    }
  }
  // PEOPLE, where a re-identifier and its detector are here (unless
  // asked not to): who is in each shot -- the plan's subjects -- and
  // their boxes left out of the camera's motion.
  // (Its reading's version: 2 the picture's area and each person's views
  // -- a plan reuses no older one.)
  r.params["shots_version"] = 2;
  if (jget(req.options, "people", true)) {
    if (const auto* reid = people_model_()) {
      r.params["reid"] = reid->id;
      r.params["detector"] = reid->requires_models.front();
    }
  }
  r.inputs.push_back({"source", src.id, drawn ? 0 : src.head});
  std::vector<OpMade> made;
  made.push_back({std::format("{} shots", src.name),
                  project::AssetKind::Text, std::move(r), ""});
  // Attached to the clip as its bookmarks in the same command (an undo
  // takes both back): its timelines show where each shot begins.
  const ProjectId pid = req.project;
  const AssetId media = src.id;
  return make_from_(
      req.project, p, src, std::move(made), true,
      [&](const std::vector<AssetId>& ids) {
        (void)p.update_asset(ids.front(), [](project::Asset& b) {
          b.tags.push_back("shots");
          return ok_status();
        });
        (void)p.update_asset(media, [&](project::Asset& a) {
          if (std::ranges::find(a.bookmarks, ids.front()) ==
              a.bookmarks.end()) {
            a.bookmarks.push_back(ids.front());
          }
          return ok_status();
        });
        post_("assets.changed", JobId{}, {{"project", pid},
                                          {"asset", media},
                                          {"reason", "bookmarks"}});
      },
      [&](const std::vector<AssetId>& ids) {
        (void)p.update_asset(media, [&](project::Asset& a) {
          std::erase(a.bookmarks, ids.front());
          return ok_status();
        });
      });
}

std::optional<media::Beats>
Controller::beats_of_(const project::Project& p, const project::Asset& a)
{
  if (!a.beats) {
    return std::nullopt;
  }
  auto b = p.asset(*a.beats);
  if (!b.ok() || b->head == 0) {
    return std::nullopt;
  }
  auto v = p.version(b->id, b->head);
  if (!v.ok()) {
    return std::nullopt;
  }
  const Json j = jget(v->outputs, "beats", Json());
  if (!j.is_object()) {
    return std::nullopt;
  }
  return media::beats_from_json(j);
}

Status
Controller::attach_beats(ProjectId pid, AssetId media,
                         std::optional<AssetId> beats)
{
  auto undo = command_(pid, "beats.attach", media, "");
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(media));
  if (a.kind != project::AssetKind::Audio &&
      a.kind != project::AssetKind::Video) {
    return make_error(Code::InvalidArgument, msg::kBeatsGoOnSound,
                      {{"name", a.name}});
  }
  if (beats) {
    // Detect Beats' text: its recipe the tracker's (found, or still
    // being found).
    VALTZ_ASSIGN(project::Asset b, p->asset(*beats));
    auto r = b.origin == project::Origin::Derived
                 ? p->recipe(b.recipe)
                 : Result<project::Recipe>(make_error(Code::NotFound, ""));
    if (b.kind != project::AssetKind::Text || !r.ok() ||
        r->op != engine::kOpTrackBeats) {
      return make_error(Code::InvalidArgument, msg::kNotBeats,
                        {{"name", b.name}});
    }
  }
  if (a.beats == beats) {
    return ok_status();
  }
  VALTZ_TRY(p->update_asset(media, [&](project::Asset& r) {
    r.beats = beats;
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", media},
                                    {"reason", "beats"}});
  return ok_status();
}

std::optional<media::Beats>
Controller::attached_beats(ProjectId pid, AssetId media)
{
  project::Project* p = project(pid);
  if (!p) {
    return std::nullopt;
  }
  auto a = p->asset(media);
  return a.ok() ? beats_of_(*p, *a) : std::nullopt;
}

std::vector<media::Bookmark>
Controller::bookmarks_in_(const project::Project& p, const project::Asset& t)
{
  if (t.kind != project::AssetKind::Text || t.head == 0 ||
      t.origin != project::Origin::Derived) {
    return {};
  }
  auto r = p.recipe(t.recipe);
  auto v = p.version(t.id, t.head);
  if (!r.ok() || !v.ok()) {
    return {};
  }
  if (r->op == engine::kOpTranscribeAudio) {
    return media::bookmarks_from_transcript(
        jget(v->outputs, "transcript", Json()));
  }
  if (r->op == engine::kOpSummarizeVideo) {
    return media::bookmarks_from_summary(
        jget(v->outputs, "summary", Json()));
  }
  if (r->op == engine::kOpDetectShots) {
    return media::bookmarks_from_shots(jget(v->outputs, "shots", Json()));
  }
  return {};
}

std::vector<media::Bookmark>
Controller::bookmarks_of_(const project::Project& p, const project::Asset& a)
{
  std::vector<media::Bookmark> out;
  for (const auto& id : a.bookmarks) {
    // One taken away since (removed, undone) marks nothing.
    if (auto t = p.asset(id); t.ok()) {
      auto marks = bookmarks_in_(p, *t);
      out.insert(out.end(), std::make_move_iterator(marks.begin()),
                 std::make_move_iterator(marks.end()));
    }
  }
  std::ranges::stable_sort(out, {}, &media::Bookmark::start);
  return out;
}

Status
Controller::attach_bookmarks(ProjectId pid, AssetId media, AssetId text,
                             bool on)
{
  auto undo = command_(pid, "bookmarks.attach", media, "");
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(media));
  if (a.kind != project::AssetKind::Audio &&
      a.kind != project::AssetKind::Video) {
    return make_error(Code::InvalidArgument, msg::kBookmarksGoOnSound,
                      {{"name", a.name}});
  }
  const auto at = std::ranges::find(a.bookmarks, text);
  if (on) {
    // A transcript's or a summary's text: its recipe Transcribe's or
    // Summarize Video's (made, or still being made).
    VALTZ_ASSIGN(project::Asset t, p->asset(text));
    auto r = t.origin == project::Origin::Derived
                 ? p->recipe(t.recipe)
                 : Result<project::Recipe>(make_error(Code::NotFound, ""));
    if (t.kind != project::AssetKind::Text || !r.ok() ||
        (r->op != engine::kOpTranscribeAudio &&
         r->op != engine::kOpSummarizeVideo &&
         r->op != engine::kOpDetectShots)) {
      return make_error(Code::InvalidArgument, msg::kNotBookmarks,
                        {{"name", t.name}});
    }
    if (at != a.bookmarks.end()) {
      return ok_status();
    }
  } else if (at == a.bookmarks.end()) {
    return ok_status();
  }
  VALTZ_TRY(p->update_asset(media, [&](project::Asset& r) {
    if (on) {
      r.bookmarks.push_back(text);
    } else {
      std::erase(r.bookmarks, text);
    }
    return ok_status();
  }));
  post_("assets.changed", JobId{}, {{"project", pid}, {"asset", media},
                                    {"reason", "bookmarks"}});
  return ok_status();
}

std::vector<media::Bookmark>
Controller::attached_bookmarks(ProjectId pid, AssetId media)
{
  project::Project* p = project(pid);
  if (!p) {
    return {};
  }
  auto a = p->asset(media);
  if (!a.ok()) {
    return {};
  }
  return bookmarks_of_(*p, *a);
}

Result<Controller::AssetOpResult>
Controller::summarize_(const AssetOpRequest& req, project::Project& p,
                       const project::Asset& src)
{
  // A clip, or a timeline with a picture (one of sound alone is kind
  // audio): what it shows, as it plays.
  const bool drawn = src.cls == project::AssetClass::Composition;
  if (src.kind != project::AssetKind::Video ||
      (!drawn && src.head == 0)) {
    return make_error(Code::InvalidArgument, msg::kSummarizeNeedsPicture,
                      {{"name", src.name}});
  }
  // The model: the one named; else the helper, when it watches video;
  // else the best that does.
  const models::ModelEntry* m = operation_model_(
      models::Capability::VideoSummary, req.model, assistant_model());
  if (!m) {
    VALTZ_LOG_WARN("summary", "no watcher: engine {} runs {} model '{}'",
                   _engine && _engine->available(),
                   engine_runs_(models::Capability::VideoSummary), req.model);
    return make_error(Code::NotFound, msg::kNoVideoWatcher);
  }
  // How often: as asked, else the setting -- Auto by the clip's length,
  // a timeline's by its own frames.
  double every = jget(req.options, "every", 0.0);
  // Every so many of its own frames: at its rate, so each mark falls on a
  // frame (the sampler takes the first at or past it, half a frame early
  // on time) -- its frames themselves, none between.
  const int every_frames = jget(req.options, "every_frames", 0);
  if (every_frames > 0) {
    if (auto n = clip_frames_(p, src); n.ok() && n->second.num > 0) {
      every = every_frames / n->second.to_double();
    }
  }
  if (every > 0) {
    // Eight a second at most -- but its own frames as asked (every two of
    // a 60 fps clip: thirty a second).
    every = std::clamp(every, every_frames > 0 ? 1.0 / 120 : 0.125, 60.0);
  } else {
    double seconds = 0;
    if (auto n = clip_frames_(p, src); n.ok() && n->second.num > 0) {
      seconds = static_cast<double>(n->first) / n->second.to_double();
    }
    if (seconds <= 0 && !drawn) {
      if (auto v = p.version(src.id);
          v.ok() && v->info.duration.valid()) {
        seconds = v->info.duration.seconds();
      }
    }
    every = video_every(seconds);
  }
  // How large: as asked, else the setting; the long edge and the short,
  // a portrait clip's turned.
  const auto level = jget<std::string>(req.options, "size", _video_size);
  const media::PixelSize most = video_frame_most(level);
  project::Recipe r;
  r.op = std::string(engine::kOpSummarizeVideo);
  r.model = m->id;
  // Its sampler draws afresh each time: asked again, it may say it
  // otherwise.
  r.deterministic = false;
  r.params = {{"name", src.name},
              {"every", every},
              {"max_width", most.width},
              {"max_height", most.height},
              {"language", assist::language_name(_cfg.language)}};
  // Told shot by shot (a plan written from the clip, DESIGN §4ab): cut
  // where its shots begin, each described to be made again, in the
  // language asked.
  if (const Json cuts = jget(req.options, "cuts", Json());
      cuts.is_array() && !cuts.empty()) {
    r.params["cuts"] = cuts;
  }
  if (every_frames > 0) {
    r.params["every_frames"] = every_frames;
  }
  if (jget<std::string>(req.options, "prompt", "") == "shots") {
    r.params["prompt"] = "shots";
    // Its shot prompt's version: 2 asks each shot's lighting too, 3
    // leaves the subtitles over the picture out (read apart), 4 watches
    // each shot whole (its frames thinned over it, not cut in pieces), 5
    // tells it in timed MOMENTS too, its frames fitted to the tower's
    // video budget, 6 its SETTING (the places it is set in).
    r.params["shot_prompt"] = 6;
  }
  if (auto lang = jget<std::string>(req.options, "language", "");
      !lang.empty()) {
    r.params["language"] = lang;
  }
  r.inputs.push_back({"source", src.id, drawn ? 0 : src.head});
  stamp_origin(r, *m);
  std::vector<OpMade> made;
  made.push_back({std::format("{} summary", src.name),
                  project::AssetKind::Text, std::move(r), ""});
  return make_from_(req.project, p, src, std::move(made), true);
}

Result<Controller::AssetOpResult>
Controller::separate_(const AssetOpRequest& req, const AssetOperation& op,
                      project::Project& p, const project::Asset& src)
{
  // A sound: imported, made, or a composition of sound alone -- its mix;
  // or a clip with sound (a composition's: its mix).
  const bool drawn = src.cls == project::AssetClass::Composition;
  if ((src.kind != project::AssetKind::Audio &&
       src.kind != project::AssetKind::Video) ||
      !sounds_(p, src, 0) || (!drawn && src.head == 0)) {
    return make_error(Code::InvalidArgument, msg::kSeparateNeedsSound,
                      {{"name", src.name}});
  }
  // The SPLIT asked for (catalog engine.vpipe.separate `split`): the
  // operation's -- "vocals", the voice and the accompaniment; "lead", the
  // lead voice and the backing. A model serves it when it is its split;
  // each of its two outputs is one of the split's sources.
  const auto split = jget<std::string>(req.options, "split",
                                       std::string(op.split));
  const auto block = [](const models::ModelEntry& e) {
    return jget(jget(e.engine, "vpipe", Json::object()), "separate",
                Json::object());
  };
  const AssetOpTake* take = asset_op_take(op, project::AssetKind::Audio);
  const auto need = take && take->capability
                        ? *take->capability
                        : models::Capability::AudioSeparate;
  const models::ModelEntry* m = operation_model_(
      need, req.model, nullptr, [&](const models::ModelEntry& e) {
        return jget<std::string>(block(e), "split", "") == split;
      });
  if (!m) {
    return make_error(Code::NotFound,
                      need == models::Capability::AudioSeparateLead
                          ? msg::kNoLeadSeparator
                          : msg::kNoSeparator);
  }
  std::vector<std::string> sources;
  for (const auto& s : jget(block(*m), "sources", Json::array())) {
    if (s.is_string()) {
      sources.push_back(s.get<std::string>());
    }
  }
  if (sources.empty()) {
    return make_error(Code::Internal, std::format(
        "{} names no sources for its split", m->name));
  }
  project::Recipe r;
  r.op = std::string(engine::kOpSeparateAudio);
  r.model = m->id;
  r.deterministic = true;
  // The checkpoint by its file: its folder may hold another model.
  r.params = {{"name", src.name}, {"split", split}, {"checkpoint", m->file}};
  r.inputs.push_back({"source", src.id, drawn ? 0 : src.head});
  stamp_origin(r, *m);
  std::vector<OpMade> made;
  for (const auto& source : sources) {
    made.push_back({std::format("{} {}", src.name, source),
                    project::AssetKind::Audio, r, source});
  }
  return make_from_(req.project, p, src, std::move(made), true);
}

Result<Controller::AssetOpResult>
Controller::clay_(const AssetOpRequest& req, const AssetOperation& op,
                  project::Project& p, const project::Asset& src)
{
  // A picture or a clip -- a file, or a composition drawn whole -- as the
  // other guides take one.
  const bool clip = src.kind == project::AssetKind::Video;
  const bool drawn = src.cls == project::AssetClass::Composition ||
                     src.cls == project::AssetClass::Still ||
                     src.cls == project::AssetClass::Markup;
  if ((!clip && src.kind != project::AssetKind::Image) ||
      (!drawn && src.head == 0)) {
    return make_error(Code::InvalidArgument, msg::kGuideKind,
                      {{"name", src.name}});
  }
  if (!_engine || !_engine->supports(engine::kOpExtractClay)) {
    return make_error(Code::Unsupported, msg::kClayNeedsEngine);
  }
  const Json& o = req.options;
  // Its people by a normal model (the one asked, else Auto's), the rest
  // by a depth model -- the subject as asked, else people where a normal
  // model is here, else the scene.
  // A depth model asked for by `model` is the depth's.
  const models::ModelEntry* asked =
      req.model.empty() || req.model == "auto" ? nullptr
                                               : _catalog.find(req.model);
  const bool asked_depth =
      asked && asked->has(models::Capability::EstimateDepth) &&
      !asked->has(models::Capability::EstimateNormals);
  const models::ModelEntry* normal =
      operation_model_(models::Capability::EstimateNormals,
                       asked && !asked_depth ? req.model : "auto");
  if (normal && !normal->has(models::Capability::EstimateNormals)) {
    normal = nullptr;
  }
  std::string subject = jget<std::string>(o, "subject", "");
  if (subject != "people" && subject != "scene" && subject != "both") {
    subject = normal ? "people" : "scene";
  }
  const models::ModelEntry* depth =
      subject == "people"
          ? nullptr
          : operation_model_(models::Capability::EstimateDepth,
                             asked_depth
                                 ? req.model
                                 : jget<std::string>(o, "depth_model",
                                                     "auto"));
  if (subject != "scene" && !normal) {
    return make_error(Code::NotFound, msg::kNoNormalModel);
  }
  if (subject != "people" && !depth) {
    return make_error(Code::NotFound, msg::kNoDepthModel);
  }
  project::Recipe r;
  r.op = std::string(engine::kOpExtractClay);
  r.model = subject == "scene" ? depth->id : normal->id;
  r.deterministic = true;
  r.params = {{"name", src.name}, {"intermediate", intermediate_of(p)},
              {"subject", subject}};
  if (subject == "both") {
    r.params["depth_model"] = depth->id;
  }
  r.params["short_side"] = std::clamp(
      jget(o, "short_side", clip ? 768 : 0), 0, 4320);
  const auto light = jget<std::string>(o, "light", "left");
  r.params["light"] = light == "right" || light == "top" || light == "front"
                          ? light
                          : "left";
  r.inputs.push_back({"source", src.id, drawn ? 0 : src.head});
  stamp_origin(r, subject == "scene" ? *depth : *normal);
  std::vector<OpMade> made;
  made.push_back({std::format("{} {}", src.name, op.makes.front()),
                  src.kind, std::move(r), ""});
  return make_from_(req.project, p, src, std::move(made), true);
}

Result<Controller::AssetOpResult>
Controller::guide_(const AssetOpRequest& req, const AssetOperation& op,
                   project::Project& p, const project::Asset& src)
{
  // A picture or a clip -- a file, or a composition drawn whole (a
  // timeline as it plays, a still as it shows) -- never a sound.
  const bool clip = src.kind == project::AssetKind::Video;
  const bool drawn = src.cls == project::AssetClass::Composition ||
                     src.cls == project::AssetClass::Still ||
                     src.cls == project::AssetClass::Markup;
  if ((!clip && src.kind != project::AssetKind::Image) ||
      (!drawn && src.head == 0)) {
    return make_error(Code::InvalidArgument, msg::kGuideKind,
                      {{"name", src.name}});
  }
  const AssetOpTake* take = asset_op_take(op, src.kind);
  if (!take) {
    return make_error(Code::InvalidArgument, msg::kGuideKind,
                      {{"name", src.name}});
  }
  // EDGES: no model -- vpipe's Canny, wherever the engine has it.
  if (!take->capability) {
    if (!_engine || !_engine->supports(take->op)) {
      return make_error(Code::Unsupported, msg::kEdgesNeedEngine);
    }
    const Json& o = req.options;
    project::Recipe r;
    r.op = std::string(take->op);
    r.deterministic = true;
    r.params = {{"name", src.name}, {"intermediate", intermediate_of(p)}};
    r.params["short_side"] = std::clamp(
        jget(o, "short_side", clip ? 768 : 0), 0, 4320);
    // OpenCV's scale: ControlNet's annotator's 100 / 200 by default.
    const double lo = std::clamp(jget(o, "low_threshold", 100.0), 0.0,
                                 2000.0);
    const double hi = std::clamp(jget(o, "high_threshold", 200.0), 0.0,
                                 2000.0);
    r.params["low_threshold"] = std::min(lo, hi);
    r.params["high_threshold"] = std::max(lo, hi);
    r.params["aperture"] = jget(o, "aperture", 3) == 5 ? 5 : 3;
    r.params["l2_gradient"] = jget(o, "l2_gradient", false);
    r.params["channels"] =
        jget<std::string>(o, "channels", "color") == "luma" ? "luma"
                                                            : "color";
    r.params["invert"] = jget(o, "invert", false);
    r.inputs.push_back({"source", src.id, drawn ? 0 : src.head});
    std::vector<OpMade> made;
    made.push_back({std::format("{} {}", src.name, op.makes.front()),
                    src.kind, std::move(r), ""});
    return make_from_(req.project, p, src, std::move(made), true);
  }
  const bool depth = *take->capability == models::Capability::EstimateDepth;
  const models::ModelEntry* m =
      operation_model_(*take->capability, req.model);
  if (!m) {
    return make_error(Code::NotFound,
                      depth ? msg::kNoDepthModel : msg::kNoPoseModel);
  }
  const Json& o = req.options;
  const Json vp = jget(m->engine, "vpipe", Json::object());
  project::Recipe r;
  r.op = std::string(take->op);
  r.model = m->id;
  r.deterministic = true;
  r.params = {{"name", src.name}, {"intermediate", intermediate_of(p)}};
  // The size it is read at: its short side at most this (0: its own; a
  // picture then at 4 MP at most, as Depth Pro 2's examples read one).
  r.params["short_side"] = std::clamp(
      jget(o, "short_side", clip ? 768 : 0), 0, 4320);
  if (depth) {
    const auto look = jget<std::string>(o, "look", "gray");
    r.params["look"] = look == "color" ? "color" : "gray";
    const auto mode = jget<std::string>(o, "video_mode", "buffered");
    r.params["video_mode"] = mode == "unbuffered" ? "unbuffered"
                                                  : "buffered";
    r.params["window"] = std::clamp(jget(o, "window", 16), 2, 64);
  } else {
    const Json pose = jget(vp, "pose", Json::object());
    const auto detector = jget<std::string>(pose, "detector", "");
    const auto* de = _catalog.find(detector);
    if (!detector.empty() && (!de || !coming_(*de))) {
      return make_error(Code::NotFound, msg::kNoPoseDetector,
                        {{"model", m->name}});
    }
    if (!detector.empty()) {
      r.params["detector"] = detector;
    }
    // The checkpoint by its file, where a row names one (a folder of
    // several; Sapiens 2's are each a repo's folder, read whole).
    if (!m->file.empty()) {
      r.params["checkpoint"] = m->file;
    }
    // Its family's own: a model-config stage of its own, a batch its
    // forward takes, and the flip test's default -- RTMW's is cheap,
    // Sapiens' doubles a clip's work.
    const auto family = jget<std::string>(pose, "family", "sapiens");
    r.params["family"] = family;
    const bool rtmw = family == "rtmw";
    r.params["batch"] = jget(pose, "batch", rtmw ? 8 : 4);
    // Its scores onto 0...1 (catalog pose `score_scale`: RTMW's raw SimCC
    // peaks run to ~10, Sapiens' heatmap peaks to ~1): the Confidence
    // below means the same whichever model reads (the plugin's
    // pose-tidy.h).
    r.params["score_scale"] = std::clamp(jget(pose, "score_scale", 1.0),
                                         0.001, 1000.0);
    r.params["flip_test"] = jget(o, "flip_test", rtmw || !clip);
    const auto style = jget<std::string>(o, "style", "openpose");
    r.params["style"] = style == "skeleton" ? "skeleton" : "openpose";
    for (const auto& [k, on] : {std::pair{"body", true},
                                std::pair{"hands", true},
                                std::pair{"face", true},
                                std::pair{"feet", false}}) {
      r.params[k] = jget(o, k, on);
    }
    r.params["confidence"] = std::clamp(jget(o, "confidence", 0.3), 0.05,
                                        0.95);
    r.params["keypoint_score"] =
        std::clamp(jget(o, "keypoint_score", 0.3), 0.0, 1.0);
    r.params["line_scale"] = std::clamp(jget(o, "line_scale", 1.0), 0.25,
                                        4.0);
    const auto over = jget<std::string>(o, "over", "black");
    r.params["over"] = over == "picture" ? "picture" : "black";
    // A dancer and their mirror read as one: the reflection's readout
    // taken out, the kept one filled from it (the plugin's mirror-pose.h)
    // -- by the mirror twins of a layout it knows: COCO-WholeBody, COCO,
    // Goliath (Sapiens 2's).
    if (jget(o, "mirror", false)) {
      const auto sk = jget<std::string>(pose, "skeleton", "");
      if (sk != "coco_wholebody" && sk != "coco" && sk != "goliath") {
        return make_error(Code::InvalidArgument, msg::kMirrorNeedsTwins,
                          {{"model", m->name}});
      }
      r.params["mirror"] = true;
      r.params["mirror_window"] = std::clamp(jget(o, "mirror_window", 90),
                                             1, 900);
    }
  }
  r.inputs.push_back({"source", src.id, drawn ? 0 : src.head});
  stamp_origin(r, *m);
  std::vector<OpMade> made;
  made.push_back({std::format("{} {}", src.name, op.makes.front()),
                  src.kind, std::move(r), ""});
  return make_from_(req.project, p, src, std::move(made), true);
}

Result<Controller::AssetOpResult>
Controller::to_3d_(const AssetOpRequest& req, const AssetOperation& op,
                   project::Project& p, const project::Asset& src)
{
  // One picture -- a file, or a still drawn as it shows -- its object
  // made 3-D. The subject is cut out by the engine (Vision's mask), a
  // picture already transparent taken as it is.
  const bool drawn = src.cls == project::AssetClass::Still ||
                     src.cls == project::AssetClass::Markup;
  // A CLIP -- its own, no layers -- for Gaussians alone: a model that
  // reads a SCENE from views (catalog gaussians `scene`: Depth Anything 3)
  // takes its frames spread over it.
  const bool clip = src.kind == project::AssetKind::Video;
  const bool mesh = op.name == "mesh";
  if ((src.kind != project::AssetKind::Image && !clip) ||
      (clip && (mesh || src.cls == project::AssetClass::Composition)) ||
      (!drawn && src.head == 0)) {
    return make_error(Code::InvalidArgument, msg::kTo3DKind,
                      {{"name", src.name}});
  }
  const AssetOpTake* take = asset_op_take(op, src.kind);
  const auto scene_of = [](const models::ModelEntry& e) {
    return jget(jget(jget(e.engine, "vpipe", Json::object()), "gaussians",
                     Json::object()),
                "scene", false);
  };
  // A MOVING scene's model (NoPo4D, catalog gaussians `moving`) reads a
  // clip's motion: a picture never gets it, and is refused it by name.
  const auto moving_of = [](const models::ModelEntry& e) {
    return jget(jget(jget(e.engine, "vpipe", Json::object()), "gaussians",
                     Json::object()),
                "moving", false);
  };
  // A PICTURE's model alone (DA3 Mono / Metric, catalog gaussians
  // `picture_only`): a clip never gets it, and is refused it by name.
  const auto picture_of = [](const models::ModelEntry& e) {
    return jget(jget(jget(e.engine, "vpipe", Json::object()), "gaussians",
                     Json::object()),
                "picture_only", false);
  };
  if (!clip && !req.model.empty() && req.model != "auto") {
    if (const auto* named = _catalog.find(req.model);
        named && moving_of(*named)) {
      return make_error(Code::InvalidArgument, msg::kMovingNeedsClip,
                        {{"model", named->name}, {"name", src.name}});
    }
  }
  if (clip && !req.model.empty() && req.model != "auto") {
    if (const auto* named = _catalog.find(req.model);
        named && picture_of(*named)) {
      return make_error(Code::InvalidArgument, msg::kPictureOnlyModel,
                        {{"model", named->name}, {"name", src.name}});
    }
  }
  const models::ModelEntry* m =
      clip ? operation_model_(*take->capability, req.model, nullptr,
                              [&](const models::ModelEntry& e) {
                                return scene_of(e) && !picture_of(e);
                              })
           : operation_model_(*take->capability, req.model, nullptr,
                              [&](const models::ModelEntry& e) {
                                return !moving_of(e);
                              });
  if (!m) {
    return make_error(Code::NotFound,
                      clip   ? msg::kNoSceneModel
                      : mesh ? msg::kNoMeshModel
                             : msg::kNoGaussiansModel);
  }
  const bool scene = scene_of(*m);
  const Json& o = req.options;
  const Json vp = jget(m->engine, "vpipe", Json::object());
  project::Recipe r;
  r.op = std::string(take->op);
  r.model = m->id;
  r.deterministic = true;
  std::int64_t seed = jget<std::int64_t>(o, "seed", -1);
  if (seed < 0) {
    seed = static_cast<std::int64_t>(std::random_device{}() & 0x7fffffff);
  }
  r.params = {{"name", src.name}, {"seed", seed}};
  // Favor: Fast the int8 Per Token tier (with SageAttention where the
  // family takes it), Med int8 Accurate, Fine as the release runs. vpipe
  // declines both on a GPU without matrix cores.
  const auto favor = jget<std::string>(o, "favor", "med");
  r.params["favor"] = favor == "fast" || favor == "fine" ? favor : "med";
  Json tuning = Json::object();
  if (favor != "fine") {
    tuning["i8_gemm"] = true;
    if (favor == "fast") {
      tuning["i8_gemm_tier"] = "token";
      if (mesh) {
        tuning["sage_attn"] = true;
        tuning["sage_pv8"] = true;
      }
    }
  }
  r.params["tuning"] = std::move(tuning);
  if (mesh) {
    // Its companions its `mesh` block names, by catalog id -- TRELLIS.2's
    // sparse-structure decoder, the image encoder, Pixal3D's NAF:
    // resolve_build_ hands their folders to the stage.
    const Json comp = jget(vp, "mesh", Json::object());
    for (const char* k : {"ss_decoder", "image_encoder", "naf"}) {
      const auto id = jget<std::string>(comp, k, "");
      if (id.empty()) {
        continue;
      }
      const auto* ce = _catalog.find(id);
      if (!ce || !coming_(*ce)) {
        return make_error(Code::NotFound, msg::kModelNotInstalled,
                          {{"model", ce ? ce->name : id}});
      }
      r.params[k] = id;
    }
    // Pixal3D reads POSED VIEWS: the engine lays the picture out as the
    // front one.
    if (jget(comp, "views", false)) {
      r.params["views"] = true;
    }
    // A model whose mesh faces elsewhere than the viewport's front
    // (Pixal3D's +Y) is turned about the up axis as it lands.
    if (const double t = jget(comp, "turn", 0.0); t != 0) {
      r.params["turn"] = t;
    }
    // Draft: TRELLIS.2's 512; a model without one (Pixal3D) its 1024
    // cascade either way.
    std::vector<std::string> pipes;
    for (const auto& v : jget(comp, "pipelines", Json::array())) {
      if (v.is_string()) pipes.push_back(v.get<std::string>());
    }
    const bool has512 = pipes.empty() ||
        std::ranges::find(pipes, "512") != pipes.end();
    // Fine: its 1536 cascade where it has one (Pixal3D's, vpipe's auto).
    const bool has1536 = std::ranges::find(pipes, "auto") != pipes.end();
    const auto detail = jget<std::string>(o, "detail", "full");
    r.params["pipeline"] = detail == "draft" && has512  ? "512"
                           : detail == "fine" && has1536 ? "auto"
                                                         : "1024_cascade";
    const auto tex = jget<std::string>(o, "texture", "uv");
    r.params["texture"] = tex == "vertex" || tex == "none" ? tex : "uv";
    r.params["faces"] = std::clamp(jget(o, "faces", 1000000), 10000,
                                   4000000);
    const int ts = jget(o, "texture_size", 2048);
    r.params["texture_size"] = ts == 1024 || ts == 4096 ? ts : 2048;
    r.params["steps"] = std::clamp(jget(o, "steps", 0), 0, 50);
  } else if (scene) {
    // A SCENE (Depth Anything 3): read at a long side its `sizes` offer
    // (option `size`, the first by default: 504, the release's), a clip
    // as `views` frames spread over it (2 .. its most, 12 asked unsaid).
    const Json g = jget(vp, "gaussians", Json::object());
    std::vector<int> sizes;
    for (const auto& v : jget(g, "sizes", Json::array())) {
      if (v.is_number_integer()) sizes.push_back(v.get<int>());
    }
    if (sizes.empty()) sizes.push_back(504);
    const int size = jget(o, "size", sizes.front());
    r.params["process_res"] =
        std::find(sizes.begin(), sizes.end(), size) != sizes.end()
            ? size : sizes.front();
    r.params["scene"] = true;
    if (clip) {
      const int most = std::max(2, jget(g, "views", 24));
      // A moving scene's frames: its `frames` unasked (16, NoPo4D's).
      const int asked = jget(o, "views", jget(g, "frames", 12));
      r.params["views"] = std::clamp(asked, 2, most);
    }
    // Moving (NoPo4D): the clip's frames one camera's, its motion kept --
    // Valtz's moving cloud (DESIGN §6c), baked only on export.
    if (moving_of(*m)) {
      r.params["moving"] = true;
    } else {
      // Its OUTPUT (option `output`): "photo" -- the default -- each
      // pixel placed at its depth in the photo's own colour, as ComfyUI's
      // nodes show it; "gaussians" the model's Gaussian head's. Either
      // keeps the nearest `far_keep` of each view's depths (0.5 .. 1,
      // 0.85: the frustum's wide end left out).
      // A picture's model (DA3 Mono / Metric) has no Gaussian head: a
      // photo's cloud, its sky dropped, and always a lens -- its EXIF's,
      // else a standard one (it guesses none).
      const bool pic = picture_of(*m);
      const auto out = jget<std::string>(o, "output", "photo");
      r.params["output"] =
          out == "gaussians" && !pic ? "gaussians" : "photo";
      if (pic) {
        r.params["picture_only"] = true;
        // DEPTH PRO 2 (catalog gaussians `depth_pro`): its own config,
        // no sky head; its focal-length estimator (`focal`) where it is
        // here -- a picture's lens when its EXIF records none -- else a
        // standard lens. The others (DA3 Mono / Metric): their sky.
        const Json gb = jget(vp, "gaussians", Json::object());
        if (jget(gb, "depth_pro", false)) {
          r.params["depth_pro"] = true;
          if (const auto f = jget<std::string>(gb, "focal", "");
              !f.empty()) {
            if (const auto* fe = _catalog.find(f);
                fe && _store->info(*fe).state ==
                          models::InstallState::Installed) {
              r.params["focal_model"] = f;
            }
          }
        } else {
          r.params["sky"] = true;
        }
      }
      r.params["far_keep"] =
          std::clamp(jget(o, "far_keep", 0.85), 0.5, 1.0);
      // A photo's cloud drops each view's least confident share
      // (`drop_confidence`, 0 .. 0.95; 0.4 as DA3's own exporter); a
      // picture taken through its own LENS where its EXIF records one
      // (`lens` auto), or the model's guess ("model").
      r.params["drop_confidence"] =
          std::clamp(jget(o, "drop_confidence", 0.4), 0.0, 0.95);
      r.params["lens"] =
          jget<std::string>(o, "lens", "auto") == "model" ? "model" : "auto";
    }
  } else {
    r.params["steps"] = std::clamp(jget(o, "steps", 20), 4, 50);
    r.params["guidance_scale"] =
        std::clamp(jget(o, "guidance_scale", 3.0), 1.0, 10.0);
    // 32,768 .. 262,144, a multiple of 32.
    const int n = std::clamp(jget(o, "gaussians", 262144), 32768, 262144);
    r.params["gaussians"] = n / 32 * 32;
  }
  // CLEAN UP (option clean_up): "vision" -- the default -- the subject
  // Vision finds (a transparent picture as it is); "none" the picture
  // whole, nothing cut out; a model's id -- or true, the first here of
  // Qwen-Image 2.1 Turbo and 2.1 -- an image edit first leaving the
  // object alone on a clear ground, whole, the 3-D job made from that
  // picture once it lands (a build waits for an input being made).
  // Lighter cut-outs (a matting model) are to come as more choices.
  // A scene is read WHOLE: nothing cut out or cleaned up (its ground is
  // what it is made of).
  std::string clean = scene ? "none" : "vision";
  std::string clean_model;
  if (const Json c = scene ? Json() : jget(o, "clean_up", Json());
      c.is_boolean()) {
    if (c.get<bool>()) clean = "model";
  } else if (c.is_string()) {
    const auto v = c.get<std::string>();
    if (v == "none" || v == "off") {
      clean = "none";
    } else if (v == "model" || v == "auto") {
      clean = "model";
    } else if (v != "vision" && !v.empty()) {
      clean = "model";
      clean_model = v;
    }
  }
  // The cut-out: "auto" (Vision's subject, a transparent picture as it
  // is), "keep" (its own alpha, none refused by the stage), "none" (the
  // picture as it is).
  const std::string cut = jget<std::string>(o, "cut_out", "auto");
  r.params["cut_out"] = clean == "none" ? "none"
                        : cut == "keep" ? "keep" : "auto";
  AssetId from = src.id;
  std::uint32_t from_head = drawn ? 0 : src.head;
  if (clean == "model") {
    GenerateImageRequest g;
    g.project = req.project;
    g.base = src.id;
    g.model = clean_model.empty()
                  ? jget<std::string>(o, "clean_up_model", "")
                  : clean_model;
    if (!g.model.empty()) {
      const auto* e = _catalog.find(g.model);
      if (!e || !e->has(models::Capability::ImageEdit) ||
          jget<std::string>(e->prompting, "transparent", "").empty() ||
          !coming_(*e)) {
        return make_error(Code::NotFound, msg::kNoCleanUpModel);
      }
    }
    if (g.model.empty()) {
      for (const char* id : {"qwen-image-2.1-turbo", "qwen-image-2.1"}) {
        const auto* e = _catalog.find(id);
        if (e && coming_(*e)) {
          g.model = id;
          break;
        }
      }
    }
    if (g.model.empty()) {
      return make_error(Code::NotFound, msg::kNoCleanUpModel);
    }
    g.preference = "speed";
    // Qwen-Image 2.1's own transparency (its four-channel VAE): the
    // object alone on nothing, its alpha the model's -- taken by the
    // cut-out as it is, Vision's mask only where none came.
    g.transparent = true;
    g.prompt = jget<std::string>(
        o, "clean_up_prompt",
        "Keep only the main object, whole and unobstructed, exactly as it "
        "is -- its shape, colours, materials and details. Remove "
        "everything else: the background, other objects, people, hands "
        "and text.");
    g.name = std::format("{} cleaned", src.name);
    g.seed = seed;
    VALTZ_ASSIGN(JobId gj, generate_image(std::move(g)));
    const auto rec = _jobs.get(gj);
    if (!rec) {
      return make_error(Code::Internal, "the clean-up was not queued");
    }
    from = rec->asset;
    from_head = 0;
    r.params["cleaned_up"] = true;
  }
  r.inputs.push_back({"source", from, from_head});
  stamp_origin(r, *m);
  std::vector<OpMade> made;
  made.push_back({std::format("{} {}", src.name, op.makes.front()),
                  mesh ? project::AssetKind::Mesh
                       : project::AssetKind::Gaussians,
                  std::move(r), ""});
  return make_from_(req.project, p, src, std::move(made), true);
}

Result<Controller::AssetOpResult>
Controller::upscale_(const AssetOpRequest& req, project::Project& p,
                     const project::Asset& comp)
{
  // On the ASSET itself (the Gen stage's Super Resolution): a picture or
  // a clip with no layers, made at option `scale` times its size, whole,
  // its result beside it -- no layer to show it.
  const bool whole = comp.layers.empty() && req.options.contains("scale");
  VALTZ_TRY(unlocked_(comp, req.layer));
  if (comp.layers.empty() && !whole) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", comp.name}});
  }
  const project::Layer* layer = nullptr;
  for (const auto& l : comp.layers) {
    if (l.id == req.layer) {
      layer = &l;
    }
  }
  if (!whole && (!layer || !layer->source)) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  VALTZ_ASSIGN(project::Asset src,
               whole ? Result<project::Asset>(comp)
                     : p.asset(*layer->source));
  // A composition is many things drawn: flat first (flatten_layer).
  if (src.cls == project::AssetClass::Composition ||
      src.cls == project::AssetClass::Still ||
      src.cls == project::AssetClass::Markup) {
    return make_error(Code::InvalidArgument, msg::kUpscaleFlattenFirst,
                      {{"name", src.name}});
  }
  const bool clip = src.kind == project::AssetKind::Video;
  if (!clip && src.kind != project::AssetKind::Image) {
    return make_error(Code::Unsupported, msg::kUpscaleKind);
  }
  const auto need = clip ? models::Capability::UpscaleVideo
                         : models::Capability::UpscaleImage;
  VALTZ_ASSIGN(project::AssetVersion v, p.version(src.id));
  // One size: the crop's one key (or none: nothing to upscale) -- or,
  // whole, the scale asked for.
  const media::KeyedCrop keys =
      whole ? media::KeyedCrop{} : crop_keys_of(comp, req.layer);
  if (keys.place.keys.size() > 1) {
    return make_error(Code::InvalidArgument, msg::kUpscaleKeyed,
                      {{"name", src.name}});
  }
  const media::Crop c = keys.place.at(0);
  const media::PixelSize from{v.info.frame.width, v.info.frame.height};
  const double asked = std::clamp(jget(req.options, "scale", 1.0), 1.0, 8.0);
  // Its size either way: a flip is not a scale.
  const double sx = whole ? asked : std::max(1.0, std::abs(c.scale_x));
  const double sy = whole ? asked : std::max(1.0, std::abs(c.scale_y));
  if ((sx <= 1.0 && sy <= 1.0) || from.width <= 0 || from.height <= 0) {
    return make_error(Code::InvalidArgument, msg::kUpscaleNotScaled,
                      {{"name", src.name}});
  }
  // Even sides, as the writer takes them.
  auto even = [](double x) {
    return std::max(2, static_cast<int>(std::lround(x / 2)) * 2);
  };
  const media::PixelSize to{even(from.width * sx), even(from.height * sy)};
  // The upscaler: the one named, else Settings › Upscaling's pick where
  // it is installed, else the best installed that runs -- else one
  // downloading (its job waits for it).
  const models::ModelEntry* m =
      operation_model_(need, req.model, chosen_upscaler_(need));
  if (!m) {
    return make_error(Code::NotFound, msg::kNoUpscaler);
  }
  // Its span: the layer's marks (at their own rate), else the whole clip.
  const Rational own = v.info.frame_rate;
  const project::LayerTime time = whole ? project::LayerTime{}
                                        : layer->time;
  const Rational marks = time.rate;
  auto in_source = [&](std::int64_t f) {
    if (f < 0 || marks.num <= 0 || own.num <= 0 || marks == own) {
      return f;
    }
    return static_cast<std::int64_t>(std::llround(
        f * own.to_double() / marks.to_double()));
  };
  const std::int64_t first =
      std::max<std::int64_t>(0, in_source(time.in));
  const std::int64_t out = in_source(time.out);
  const std::int64_t last = out >= first ? out : v.info.frame_count - 1;
  const std::int64_t count = std::max<std::int64_t>(1, last - first + 1);
  const Json up = jget(jget(m->engine, "vpipe", Json::object()), "upscale",
                       Json::object());
  const auto seed = jget<std::int64_t>(req.options, "seed", 0);
  // Open-H3-Regenerate-2K (DESIGN §4q): the clip REFINED at the size it
  // is shown, by its base model (MiniMax H3 FL2VA) against words -- the
  // ones asked for, else what made it or was said of it.
  const Json regen = jget(jget(m->engine, "vpipe", Json::object()),
                          "regenerate", Json());
  // RelayVSR's MODEL SCALE (Settings › Upscaling): x2 runs its 2x
  // checkpoint (catalog `upscale.x2`) where the layer is scaled 2x or
  // less and it is here (or coming), its arithmetic RelayVSR's own; else
  // the 4x model, fitted down.
  const Json tuning = upscale_tuning(*m);
  const models::ModelEntry* run = m;
  if (jget<std::string>(up, "kind", "") == "relayvsr" &&
      jget<std::string>(tuning, "model_scale", "x4") == "x2" &&
      std::max(sx, sy) <= 2.0 + 1e-9) {
    const auto* x2 = _catalog.find(jget<std::string>(up, "x2", ""));
    if (x2 && coming_(*x2)) {
      run = x2;
    }
  }
  // SeedVR2's WEIGHTS (Settings › Upscaling): int8 runs ComfyUI's int8
  // ConvRot file of the same transformer (catalog `upscale.int8`) where
  // it is here (or coming) -- half the bytes, its arithmetic the fp16
  // one's settings; else the fp16 file.
  if (jget<std::string>(up, "kind", "") == "seedvr2" &&
      jget<std::string>(tuning, "weights", "fp16") == "int8") {
    const auto* i8 = _catalog.find(jget<std::string>(up, "int8", ""));
    if (i8 && coming_(*i8)) {
      run = i8;
    }
  }
  project::Recipe r;
  r.model = run->id;
  r.deterministic = false;
  if (clip && regen.is_object()) {
    if (!refiner_runs_(*m)) {
      return make_error(Code::NotFound, msg::kRegenerateNotHere,
                        {{"model", m->name}});
    }
    // Read at its own size, its short side at most 768 (as the release
    // fits a draft), on the VAE's 32-pixel grid.
    const int most = jget(regen, "encode_short_edge", 768);
    const double k = std::min(
        1.0, static_cast<double>(most) /
                 std::min(from.width, from.height));
    auto grid = [&](int v) {
      return std::max(32, static_cast<int>(std::lround(v * k / 32)) * 32);
    };
    const std::string words = jget<std::string>(req.options, "prompt", "");
    r.op = std::string(engine::kOpUpscaleVideo);
    r.params = {{"width", to.width},
                {"height", to.height},
                {"encode", {{"width", grid(from.width)},
                            {"height", grid(from.height)}}},
                {"first", first},
                {"count", count},
                {"seed", seed},
                {"prompt", !words.empty()
                               ? words
                               : clip_words_(p, src, kRegenerateWords)},
                {"regenerate", m->id},
                {"base", jget<std::string>(regen, "base", "")},
                {"intermediate", intermediate_of(p)}};
  } else if (clip) {
    r.op = std::string(engine::kOpUpscaleVideo);
    r.params = {{"width", to.width},
                {"height", to.height},
                {"first", first},
                {"count", count},
                {"seed", seed},
                {"group", jget(up, "group", 25)},
                {"overlap", jget(up, "overlap", 4)},
                {"intermediate", intermediate_of(p)}};
  } else {
    r.op = std::string(engine::kOpUpscaleImage);
    r.params = {{"width", to.width},
                {"height", to.height},
                {"seed", seed}};
    // Its eyes (VOSR's DINOv2), by catalog id: resolved at submit.
    if (const auto enc = jget<std::string>(up, "encoder", "");
        !enc.empty()) {
      r.params["encoder"] = enc;
    }
  }
  // Its arithmetic, as Settings › Upscaling has it: the stages' int8
  // GEMMs, Sage, Sol (graph-builder's accel_of).
  r.params["tuning"] = tuning;
  stamp_reproducible_(r.params["tuning"]);
  r.inputs.push_back({"source", src.id, v.number});
  stamp_origin(r, *run);
  std::vector<OpMade> made;
  made.push_back({std::format("{} {}×{}", src.name, to.width, to.height),
                  clip ? project::AssetKind::Video
                       : project::AssetKind::Image,
                  std::move(r), ""});
  // Its layer, to show it once it is made (apply_upscale_); whole, none.
  const UpscaleTarget target{req.asset, req.layer, from, to};
  return make_from_(
      req.project, p, src, std::move(made), false,
      [&](const std::vector<AssetId>& ids) {
        if (whole) {
          return;
        }
        std::lock_guard lk(_upscale_mu);
        _upscale_targets[ids.front()] = target;
      },
      [&](const std::vector<AssetId>& ids) {
        std::lock_guard lk(_upscale_mu);
        _upscale_targets.erase(ids.front());
      });
}

// RENDER INTERPOLATED (DESIGN §4u): a layer's clip made at the rate its
// timeline shows it -- the timeline's, over the layer's slowest speed (a
// clip at half speed on a 24 fps timeline wants 48 a second) -- or the
// rate asked for (option "fps"); its frames between its own made by
// RIFE, its length and sound kept. Its span: the layer's marks. Landed
// as an upscale lands: the layer shows it, its look as it was.
Result<Controller::AssetOpResult>
Controller::interpolate_(const AssetOpRequest& req, project::Project& p,
                         const project::Asset& comp)
{
  // On the CLIP itself (the Gen stage's Interpolate): a clip with no
  // layers made at option `fps` -- twice its own rate where none is
  // asked -- whole, its result beside it.
  const bool whole = comp.layers.empty() &&
                     comp.kind == project::AssetKind::Video;
  VALTZ_TRY(unlocked_(comp, req.layer));
  if (comp.layers.empty() && !whole) {
    return make_error(Code::InvalidArgument, msg::kNotComposition,
                      {{"name", comp.name}});
  }
  const project::Layer* layer = nullptr;
  for (const auto& l : comp.layers) {
    if (l.id == req.layer) {
      layer = &l;
    }
  }
  if (!whole && (!layer || !layer->source)) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  VALTZ_ASSIGN(project::Asset src,
               whole ? Result<project::Asset>(comp)
                     : p.asset(*layer->source));
  if (src.cls == project::AssetClass::Composition ||
      src.cls == project::AssetClass::Still) {
    return make_error(Code::InvalidArgument, msg::kInterpolateFlattenFirst,
                      {{"name", src.name}});
  }
  if (src.kind != project::AssetKind::Video) {
    return make_error(Code::InvalidArgument, msg::kInterpolateKind);
  }
  VALTZ_ASSIGN(project::AssetVersion v, p.version(src.id));
  const Rational own = v.info.frame_rate.num > 0 ? v.info.frame_rate
                                                 : Rational{24, 1};
  // The rate it is shown at: the timeline's over its slowest speed --
  // whole, twice its own.
  double fps = jget(req.options, "fps", 0.0);
  if (fps <= 0 && whole) {
    fps = 2 * own.to_double();
  }
  if (fps <= 0) {
    const double tl = rate_of_(p, comp).to_double();
    double slowest = 1.0;
    for (const auto& k : speed_keys_of(comp, req.layer).keys) {
      if (k.value.rate > 0) {
        slowest = std::min(slowest, k.value.rate);
      }
    }
    fps = (tl > 0 ? tl : own.to_double()) / slowest;
    if (fps <= own.to_double() + 1e-3) {
      return make_error(Code::InvalidArgument, msg::kInterpolateNothing,
                        {{"name", src.name},
                         {"fps", std::format("{:g}", own.to_double())}});
    }
  }
  fps = std::min(fps, 240.0);
  const models::ModelEntry* m = operation_model_(
      models::Capability::InterpolateVideo, req.model,
      chosen_interpolator_());
  if (!m) {
    return make_error(Code::NotFound, msg::kNoInterpolator);
  }
  // Its span: the layer's marks (at their own rate), else the whole clip.
  const project::LayerTime time = whole ? project::LayerTime{}
                                        : layer->time;
  const Rational marks = time.rate;
  auto in_source = [&](std::int64_t f) {
    if (f < 0 || marks.num <= 0 || marks == own) {
      return f;
    }
    return static_cast<std::int64_t>(std::llround(
        f * own.to_double() / marks.to_double()));
  };
  const std::int64_t first =
      std::max<std::int64_t>(0, in_source(time.in));
  const std::int64_t out = in_source(time.out);
  const std::int64_t last = out >= first ? out : v.info.frame_count - 1;
  const std::int64_t count = std::max<std::int64_t>(1, last - first + 1);
  project::Recipe r;
  r.model = m->id;
  r.deterministic = true;
  r.op = std::string(engine::kOpInterpolateVideo);
  r.params = {{"fps", fps},
              {"first", first},
              {"count", count},
              {"intermediate", intermediate_of(p)},
              {"tuning", interpolate_tuning(*m)}};
  r.inputs.push_back({"source", src.id, v.number});
  stamp_origin(r, *m);
  const media::PixelSize size{v.info.frame.width, v.info.frame.height};
  std::vector<OpMade> made;
  made.push_back({std::format("{} {:g} fps", src.name, fps),
                  project::AssetKind::Video, std::move(r), ""});
  // Its layer, to show it once it is made -- as an upscale's, the same
  // size: its look unchanged (apply_upscale_); whole, none.
  const UpscaleTarget target{req.asset, req.layer, size, size};
  return make_from_(
      req.project, p, src, std::move(made), false,
      [&](const std::vector<AssetId>& ids) {
        if (whole) {
          return;
        }
        std::lock_guard lk(_upscale_mu);
        _upscale_targets[ids.front()] = target;
      },
      [&](const std::vector<AssetId>& ids) {
        std::lock_guard lk(_upscale_mu);
        _upscale_targets.erase(ids.front());
      });
}

Result<fs::path>
Controller::coreml_package_(const models::ModelEntry& e,
                            const models::InstallInfo& info) const
{
  const fs::path dir = info.dir / (e.package.empty() ? e.id : e.package);
  std::error_code ec;
  if (fs::is_directory(dir, ec)) {
    for (auto it = fs::recursive_directory_iterator(dir, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (ec) {
        break;
      }
      const auto ext = it->path().extension().string();
      if (ext == ".mlpackage" || ext == ".mlmodelc") {
        return it->path();
      }
    }
  }
  return make_error(Code::NotFound, msg::kModelNotUnpacked,
                    {{"model", e.name}});
}

Result<AssetId>
Controller::flatten_layer(ProjectId pid, AssetId comp_id,
                          const std::string& layer_id)
{
  auto undo = command_(pid, "layer.flatten", comp_id, layer_id);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset comp, p->asset(comp_id));
  VALTZ_TRY(unlocked_(comp, layer_id));
  const auto it = std::ranges::find(comp.layers, layer_id,
                                    &project::Layer::id);
  if (it == comp.layers.end() || !it->source) {
    return make_error(Code::InvalidArgument, "no such layer");
  }
  const project::LayerTime time = it->time;
  VALTZ_ASSIGN(project::Asset src, p->asset(*it->source));
  const bool pages = src.cls == project::AssetClass::Still && src.pages > 1;
  // A still with pages: the page the layer shows (its mark-in), alone.
  Result<AssetId> made =
      pages ? flat_page_(pid, src, std::max<std::int64_t>(0, time.in),
                         std::format("{}, page {} (flat)", src.name,
                                     std::max<std::int64_t>(0, time.in) +
                                         1))
            : flatten_asset(pid, src.id, std::format("{} (flat)", src.name));
  VALTZ_ASSIGN(AssetId flat, std::move(made));
  // The same picture or clip, drawn: the same size and length, so the
  // layer's crop and marks mean what they meant.
  VALTZ_TRY(set_layer_source(pid, comp_id, layer_id, flat));
  if (!pages && (time.in >= 0 || time.out >= 0)) {
    VALTZ_TRY(set_layer_time(pid, comp_id, layer_id, time));
  }
  return flat;
}

void
Controller::apply_upscale_(ProjectId pid, AssetId made, JobId job)
{
  UpscaleTarget t;
  {
    std::lock_guard lk(_upscale_mu);
    auto it = _upscale_targets.find(made);
    if (it == _upscale_targets.end()) {
      return;
    }
    t = it->second;
    _upscale_targets.erase(it);
  }
  // In the job's own command: undone with the result, as one.
  auto undo = join_(pid, job);
  project::Project* p = project(pid);
  if (!p) {
    return;
  }
  auto comp = p->asset(t.composition);
  if (!comp.ok()) {
    return;
  }
  // The crop taken before the source changes: the same frame, the content
  // larger, its scale smaller by as much.
  media::KeyedCrop keys = crop_keys_of(*comp, t.layer);
  for (auto& k : keys.place.keys) {
    k.value.content = t.to;
    k.value.scale_x *= static_cast<double>(t.from.width) / t.to.width;
    k.value.scale_y *= static_cast<double>(t.from.height) / t.to.height;
  }
  if (auto st = set_layer_source(pid, t.composition, t.layer, made);
      !st.ok()) {
    VALTZ_LOG_WARN("upscale", "the layer kept its clip: {}",
                   st.error().message);
    return;
  }
  if (!keys.place.keys.empty()) {
    if (auto st = set_crop_keys(pid, t.composition, keys, t.layer);
        !st.ok()) {
      VALTZ_LOG_WARN("upscale", "the layer's scale stayed: {}",
                     st.error().message);
    }
  }
}

Result<JobId>
Controller::generate_audio(GenerateAudioRequest req)
{
  project::Project* p = project(req.project);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  // A song reads the words: inline pictures are dropped. The prompt is
  // its style and, under section headers, its lyrics.
  VALTZ_ASSIGN(PromptForm pf, prompt_form_(*p, req.prompt, {}, req.row,
                                           true));
  const std::string words = assist::prompt_words(pf.positional);
  // The voice to speak in: given, else the row's first sound -- which
  // makes Auto's pick its audio `edit` list's (a model that speaks).
  if (!req.voice && !req.voices.empty()) {
    req.voice = req.voices.front();
  }
  if (!req.voice) {
    for (const auto& id : req.row) {
      if (voiced_(*p, id)) {
        req.voice = id;
        break;
      }
    }
  }
  const models::ModelEntry* m = nullptr;
  if (!req.model.empty() && req.model != "auto") {
    m = _catalog.find(req.model);
    if (!m) {
      return make_error(Code::NotFound, msg::kUnknownModel,
                        {{"model", req.model}});
    }
  } else {
    const char* op = req.voice ? "edit" : "generate";
    for (const auto& a : auto_models()) {
      if (a.modality == "audio" && a.op == op && !a.chosen.empty()) {
        m = _catalog.find(a.chosen);
        break;
      }
    }
  }
  // Its command: what it makes, known now (everything above only read).
  const bool speech = m && m->has(models::Capability::TextToSpeech);
  auto undo = command_(req.project,
                       speech ? "generate.speech" : "generate.audio");
  // Recorded as a node that ran (as a picture's): the voice it spoke in,
  // the voices of a scene and their words, lyrics given apart, a score.
  const auto record = [&](JobId job, const project::RecipeInput& pin,
                          const models::ModelEntry& made_by) {
    if (!req.node.empty()) {
      return;
    }
    Json x = Json::object();
    if (req.voice) {
      x["voice"] = req.voice->str();
    }
    if (!req.voices.empty()) {
      x["voices"] = id_list(req.voices);
    }
    if (!req.voice_texts.empty()) {
      x["voice_texts"] = req.voice_texts;
    }
    if (!req.lyrics.empty()) {
      x["lyrics"] = req.lyrics;
    }
    if (!req.score.empty()) {
      x["score"] = req.score;
    }
    if (req.steps > 0) {
      x["steps"] = req.steps;
    }
    const bool speaks = made_by.has(models::Capability::TextToSpeech);
    record_generation_(
        req.project, job,
        {{"target", "audio"}, {"prompt", pin.asset.str()},
         {"refs", id_list(req.row)},
         {"model", made_by.quantize_from.empty() ? made_by.id
                                                 : made_by.quantize_from},
         {"preference", req.preference},
         {"custom", req.tuning.is_object() && !req.tuning.empty()},
         {"tuning", req.tuning},
         {"seconds", speaks ? req.seconds : req.max_seconds},
         {"plan", req.plan}, {"seed", req.seed}, {"extra", x}});
  };
  if (speech) {
    // The file its weights are held at: Fast and Med its 8-bit pack.
    m = &weights_variant_(*m, models::resolve_tuning(
                                  *m, tuning_context(*m), req.preference,
                                  false, req.tuning));
    if (!runs_soon(*m, "audio", "generate")) {
      return make_error(Code::NotFound, msg::kNoSpeechModel);
    }
    VALTZ_ASSIGN(project::RecipeInput pin,
                 capture_prompt_(*p, req.project, pf.positional,
                                 req.prompt_asset, req.prompt_name));
    auto job = generate_speech_(req, *m, *p, words, pin);
    if (job.ok()) {
      record(*job, pin, *m);
    }
    return job;
  }
  // Words first, then a model to sing them.
  if (const assist::SongText any = assist::split_song(words);
      any.style.empty() && any.lyrics.empty() &&
      one_line(req.lyrics).empty()) {
    return make_error(Code::InvalidArgument, msg::kPromptEmpty);
  }
  if (!m || !m->has(models::Capability::TextToAudio)) {
    return make_error(Code::NotFound, msg::kNoAudioModel);
  }
  const Json vp = jget(m->engine, "vpipe", Json::object());
  // How it reads a song (catalog engine.vpipe.song): YuE2 its style as
  // tags, lyrics or none, a score planned first; MiniMax-Music3 a
  // description in lines, lyrics always, no score.
  const Json sb = jget(vp, "song", Json::object());
  const bool caption = jget<std::string>(sb, "style", "tags") == "caption";
  const bool plans = jget(sb, "score", true);
  assist::SongText song = assist::split_song(words, caption);
  // A SOUND EFFECT (MOSS-SoundEffect: catalog song.kind "effect"): the
  // whole prompt is its caption -- nothing sung, no sections to read.
  const bool effect = jget<std::string>(sb, "kind", "song") == "effect";
  if (effect) {
    song = {};
    song.style = one_line(words);
  } else if (!req.lyrics.empty()) {
    // Lyrics given apart -- all of them sung, headers or not -- replace
    // any the prompt holds.
    song.lyrics = assist::tag_pictures(req.lyrics, {}, "");
  }
  if (song.style.empty() && song.lyrics.empty()) {
    return make_error(Code::InvalidArgument, msg::kPromptEmpty);
  }
  if (jget(sb, "lyrics_required", false) && song.lyrics.empty()) {
    return make_error(Code::InvalidArgument, msg::kSongNeedsLyrics,
                      {{"model", m->name}});
  }
  // ACE Music plans from its description: none, no song.
  if (jget(sb, "style_required", false) && song.style.empty()) {
    return make_error(Code::InvalidArgument, msg::kSongNeedsStyle,
                      {{"model", m->name}});
  }
  if (plans && req.plan != "full" && req.plan != "melody" &&
      req.plan != "off") {
    return make_error(Code::InvalidArgument, std::format(
        "plan '{}' is not full, melody or off", req.plan));
  }
  if (!req.score.empty() && (!plans || req.plan == "off")) {
    return make_error(Code::InvalidArgument,
                      plans ? "a score to follow needs a plan: full or "
                              "melody"
                            : std::format("{} follows no score",
                                          m->name));
  }
  const auto* decoder = _catalog.find(jget<std::string>(vp, "decoder", ""));
  if (decoder && !coming_(*decoder)) {
    return make_error(Code::NotFound, msg::kModelNotInstalled,
                      {{"model", decoder->name}});
  }
  if (!runs_soon(*m, "audio", "generate")) {
    return make_error(Code::NotFound, msg::kNoAudioModel);
  }
  // A cap the model would pass anyway is no cap. A sound effect's is its
  // LENGTH, always sent: as asked, at most its longest, else its own.
  const double most = jget(vp, "max_seconds", 360.0);
  const double cap =
      effect ? std::min(req.max_seconds > 0
                            ? req.max_seconds
                            : jget(sb, "default_seconds", 10.0),
                        most)
      : req.max_seconds > 0 && req.max_seconds < most ? req.max_seconds
                                                      : 0.0;

  project::Recipe r;
  r.op = std::string(engine::kOpGenerateAudio);
  r.model = m->id;
  r.deterministic = false;
  r.params = {{"prompt", words},
              {"style", song.style},
              {"lyrics", song.lyrics},
              {"seed", req.seed >= 0 ? req.seed : random_seed()}};
  // The score it plans first: one that plans none records no plan; one
  // that tells only a score from none (ACE Music: catalog score_plans)
  // writes its whole score for a melody asked.
  if (plans) {
    std::string plan = req.plan;
    if (const Json sp = jget(sb, "score_plans", Json());
        sp.is_array() && std::ranges::find(sp, Json(plan)) == sp.end()) {
      plan = "full";
    }
    r.params["cot"] = plan;
  }
  // The lyrics' language, where the model is told it (ACE Music sings
  // English unless told, warning): by their script -- English (plain
  // ASCII letters), Chinese, Japanese, Korean, Russian -- Custom's own
  // choice winning (the graph's).
  if (jget(sb, "language", false) && !song.lyrics.empty()) {
    const std::string l = assist::speech_language(song.lyrics);
    const std::string code = l == "English"    ? "en"
                             : l == "Chinese"  ? "zh"
                             : l == "Japanese" ? "ja"
                             : l == "Korean"   ? "ko"
                             : l == "Russian"  ? "ru"
                                               : "";
    if (!code.empty()) {
      r.params["lyrics_language"] = code;
    }
  }
  stamp_origin(r, *m);
  if (cap > 0) {
    r.params["max_seconds"] = cap;
  }
  if (!req.score.empty()) {
    r.params["abc"] = req.score;
  }
  // The decoder is part of what made it: a rebuild decodes with it too.
  if (decoder) {
    r.params["decoder"] = decoder->id;
  }
  // The flow matching's steps and tiers (Favor; models/tuning.h).
  apply_tuning_(r, *m, models::resolve_tuning(*m, tuning_context(*m),
                                              req.preference, false,
                                              req.tuning),
                req.steps);
  // Made from its prompt: the prompt, captured.
  VALTZ_ASSIGN(project::RecipeInput pin,
               capture_prompt_(*p, req.project, pf.positional,
                               req.prompt_asset, req.prompt_name));
  r.inputs.push_back(pin);
  // Named after its style, else its first sung line.
  std::string name = req.name;
  if (name.empty()) {
    name = song.style;
    if (name.empty()) {
      for (std::size_t at = 0; at < song.lyrics.size();) {
        auto end = song.lyrics.find('\n', at);
        if (end == std::string::npos) {
          end = song.lyrics.size();
        }
        const std::string line = song.lyrics.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.front() != '[') {
          name = line;
          break;
        }
      }
    }
    name = result_name_(project::AssetKind::Audio,
                        one_line(assist::without_markdown(name)));
  }
  VALTZ_ASSIGN(project::Asset a,
               p->define_derived(std::move(name), project::AssetKind::Audio,
                                 r, 48, req.name.empty()));
  post_("assets.changed", JobId{}, {{"project", req.project},
                                    {"asset", a.id},
                                    {"reason", "defined"}});
  note_run_on_(a.id, req.run_on);
  VALTZ_TRY(scratch_made_(*p, req.project, a.id, pin.asset, req.scratch));
  VALTZ_ASSIGN(JobId job, submit_build_(req.project, a.id, a.name));
  record(job, pin, *m);
  // Named after its prompt: the micro agent's short name (DESIGN §9c).
  if (req.name.empty()) {
    name_from_prompt_(req.project, *p, a.id);
  }
  return job;
}

bool
Controller::voiced_(project::Project& p, AssetId id) const
{
  auto a = p.asset(id);
  if (!a.ok()) {
    return false;
  }
  if (a->kind == project::AssetKind::Audio) {
    return true;
  }
  if (a->kind != project::AssetKind::Video) {
    return false;
  }
  if (a->cls == project::AssetClass::Flat ||
      a->cls == project::AssetClass::Generated) {
    auto v = p.version(id);
    return v.ok() && v->info.has_audio;
  }
  return false;  // a composition's clip: its mix is its sound layers'
}

Result<JobId>
Controller::generate_speech_(GenerateAudioRequest& req,
                             const models::ModelEntry& m,
                             project::Project& p, const std::string& words,
                             const project::RecipeInput& prompt)
{
  const Json vp = jget(m.engine, "vpipe", Json::object());
  const Json spc = jget(vp, "speech", Json::object());
  if (jget<std::string>(spc, "format", "") == "drama3") {
    return drama_speech_(req, m, p, words, prompt);
  }
  // Its fields, then its words (DESIGN §4g); the language named when the
  // prompt does not -- the model speaks markedly better told it.
  assist::SpeechText sp = assist::split_speech(words);
  if (assist::prompt_words(sp.text).empty()) {
    return make_error(Code::InvalidArgument, msg::kPromptEmpty);
  }
  if (sp.language.empty()) {
    sp.language = assist::speech_language(sp.text);
  }
  const double tps = jget(spc, "tokens_per_second", 12.5);
  const double most = jget(spc, "max_seconds", 300.0);
  const double seconds = std::clamp(req.seconds, 0.0, most);

  project::Recipe r;
  r.op = std::string(engine::kOpGenerateSpeech);
  r.model = m.id;
  r.deterministic = false;
  r.params = {{"prompt", words},
              {"text", sp.text},
              {"instruction", sp.instruction},
              {"quality", sp.quality},
              {"sound_event", sp.sound_event},
              {"ambient_sound", sp.ambient_sound},
              {"language", sp.language},
              {"duration_tokens",
               seconds > 0 ? static_cast<int>(std::lround(seconds * tps))
                           : 0},
              {"seed", req.seed >= 0 ? req.seed : random_seed()}};
  stamp_origin(r, m);
  // The codec is part of what made it: a rebuild decodes with it too.
  if (const auto* codec = _catalog.find(jget<std::string>(vp, "decoder",
                                                          ""))) {
    r.params["decoder"] = codec->id;
  }
  // Favor: the weights held at 8 bits, the int8 GEMMs (models/tuning.h:
  // Fast and Med on, Fine off) -- what the graph builder lays on.
  r.params["tuning"] = models::resolve_tuning(m, tuning_context(m),
                                              req.preference, false,
                                              req.tuning);
  stamp_reproducible_(r.params["tuning"]);
  r.inputs.push_back(prompt);
  if (req.voice) {
    VALTZ_ASSIGN(project::Asset v, p.asset(*req.voice));
    if (!voiced_(p, *req.voice)) {
      return make_error(Code::InvalidArgument, msg::kVoiceKind,
                        {{"name", v.name}});
    }
    r.inputs.push_back({"voice", *req.voice, 0});
  }
  // Named after its words (or its kind: Settings › General).
  std::string name = req.name;
  if (name.empty()) {
    name = one_line(assist::without_markdown(sp.text));
    name = result_name_(project::AssetKind::Audio,
                        std::string(utf8_prefix(name, 80)));
  }
  VALTZ_ASSIGN(project::Asset a,
               p.define_derived(std::move(name), project::AssetKind::Audio,
                                r, 48, req.name.empty()));
  post_("assets.changed", JobId{}, {{"project", req.project},
                                    {"asset", a.id},
                                    {"reason", "defined"}});
  note_run_on_(a.id, req.run_on);
  VALTZ_TRY(scratch_made_(p, req.project, a.id, prompt.asset, req.scratch));
  VALTZ_ASSIGN(JobId job, submit_build_(req.project, a.id, a.name));
  // Named after its prompt: the micro agent's short name (DESIGN §9c).
  if (req.name.empty()) {
    name_from_prompt_(req.project, p, a.id);
  }
  return job;
}

Result<JobId>
Controller::drama_speech_(GenerateAudioRequest& req,
                          const models::ModelEntry& m, project::Project& p,
                          const std::string& words,
                          const project::RecipeInput& prompt)
{
  const Json spc = jget(jget(m.engine, "vpipe", Json::object()), "speech",
                        Json::object());
  const int most = std::clamp(jget(spc, "speakers", 16), 1,
                              assist::kDrama3Speakers);
  // The voices, speaker 0 first: those given; else the one asked for,
  // then every other sound in the row.
  std::vector<AssetId> voices = req.voices;
  if (voices.empty()) {
    if (req.voice) {
      voices.push_back(*req.voice);
    }
    for (const auto& id : req.row) {
      if (std::ranges::find(voices, id) == voices.end() && voiced_(p, id)) {
        voices.push_back(id);
      }
    }
  }
  if (voices.size() > static_cast<std::size_t>(most)) {
    voices.resize(static_cast<std::size_t>(most));
  }
  // The script as the model reads it: MOSS's fields, should the prompt
  // have them, its words only -- the instruction a direction over them
  // -- and a scene's names made its speakers' tags.
  const assist::SpeechText sp = assist::split_speech(words);
  if (assist::prompt_words(sp.text).empty()) {
    return make_error(Code::InvalidArgument, msg::kPromptEmpty);
  }
  const assist::Drama3Script script = assist::drama3_script(
      sp.text, static_cast<int>(voices.size()));
  std::string text = script.text;
  if (!sp.instruction.empty() && script.names.empty() &&
      text.find("<|speaker:") == std::string::npos) {
    text = std::format("[{}] {}", one_line(sp.instruction), text);
  }

  project::Recipe r;
  r.op = std::string(engine::kOpGenerateSpeech);
  r.model = m.id;
  r.deterministic = false;
  r.params = {{"prompt", words},
              {"text", text},
              {"speakers", script.names},
              {"seed", req.seed >= 0 ? req.seed : random_seed()}};
  stamp_origin(r, m);
  r.inputs.push_back(prompt);
  // Each voice and its words: given, else heard -- its transcript, made
  // now when it has none (the speech then waits for it).
  Json vs = Json::array();
  for (std::size_t i = 0; i < voices.size(); ++i) {
    VALTZ_ASSIGN(project::Asset v, p.asset(voices[i]));
    if (!voiced_(p, voices[i])) {
      return make_error(Code::InvalidArgument, msg::kVoiceKind,
                        {{"name", v.name}});
    }
    r.inputs.push_back({"voice", voices[i], 0});
    const std::string given =
        i < req.voice_texts.size() ? one_line(req.voice_texts[i])
                                   : std::string();
    if (!given.empty()) {
      vs.push_back({{"words", given}});
      continue;
    }
    std::optional<AssetId> t = transcript_of_(p, voices[i]);
    if (!t) {
      AssetOpRequest heard;
      heard.project = req.project;
      heard.asset = voices[i];
      heard.operation = "transcribe";
      auto made = transcribe_(heard, p, v);
      if (!made.ok()) {
        if (made.error().key == msg::kNoTranscriber.key) {
          return make_error(Code::NotFound, msg::kVoiceNeedsWords,
                            {{"name", v.name}});
        }
        return made.error();
      }
      t = made->made.front();
    }
    r.inputs.push_back({"voice_text", *t, 0});
    vs.push_back({{"transcript", t->str()}});
  }
  r.params["voices"] = std::move(vs);
  // Named after its words (or its kind: Settings › General).
  std::string name = req.name;
  if (name.empty()) {
    name = one_line(assist::without_markdown(sp.text));
    name = result_name_(project::AssetKind::Audio,
                        std::string(utf8_prefix(name, 80)));
  }
  VALTZ_ASSIGN(project::Asset a,
               p.define_derived(std::move(name), project::AssetKind::Audio,
                                r, 48, req.name.empty()));
  post_("assets.changed", JobId{}, {{"project", req.project},
                                    {"asset", a.id},
                                    {"reason", "defined"}});
  note_run_on_(a.id, req.run_on);
  VALTZ_TRY(scratch_made_(p, req.project, a.id, prompt.asset, req.scratch));
  VALTZ_ASSIGN(JobId job, submit_build_(req.project, a.id, a.name));
  // Named after its prompt: the micro agent's short name (DESIGN §9c).
  if (req.name.empty()) {
    name_from_prompt_(req.project, p, a.id);
  }
  return job;
}

std::optional<AssetId>
Controller::transcript_of_(project::Project& p, AssetId voice) const
{
  auto deps = p.dependents(voice, false);
  if (!deps.ok()) {
    return std::nullopt;
  }
  std::optional<AssetId> built;
  std::optional<AssetId> coming;
  for (const auto& d : *deps) {
    auto a = p.asset(d);
    auto r = a.ok() ? p.recipe(a->recipe)
                    : Result<project::Recipe>(a.error());
    if (!r.ok() || r->op != engine::kOpTranscribeAudio) {
      continue;
    }
    if (a->head > 0) {
      // Heard as it is now -- not of an earlier version.
      auto st = p.staleness(d);
      if (st.ok() && st->fresh()) {
        built = d;
      }
    } else if (building_(p.id(), d)) {
      coming = d;
    }
  }
  return built ? built : coming;
}

Status
Controller::voice_words_(project::Project& p, Json& params,
                         double keep) const
{
  Json vs = jget(params, "voices", Json::array());
  if (!vs.is_array()) {
    return ok_status();
  }
  for (auto& v : vs) {
    if (const auto w = jget<std::string>(v, "words", ""); !w.empty()) {
      v["text"] = w;
      continue;
    }
    const auto id = AssetId::parse(jget<std::string>(v, "transcript", ""));
    if (!id) {
      return make_error(Code::InvalidArgument,
                        "a voice to clone needs the words said in it");
    }
    VALTZ_ASSIGN(project::Asset t, p.asset(*id));
    VALTZ_ASSIGN(project::AssetVersion tv, p.version(*id));
    const assist::Drama3Voice heard = assist::drama3_voice(
        jget(tv.outputs, "transcript", Json::object()), keep);
    if (heard.text.empty()) {
      // Named by what it is of: "Voice transcript" was heard in "Voice".
      std::string of = t.name;
      if (of.ends_with(" transcript")) {
        of.resize(of.size() - std::string_view(" transcript").size());
      }
      return make_error(Code::InvalidArgument, msg::kVoiceNoSpeech,
                        {{"name", of}});
    }
    v["text"] = heard.text;
    v["seconds"] = heard.seconds;
  }
  params["voices"] = std::move(vs);
  return ok_status();
}

std::optional<JobId>
Controller::building_(ProjectId pid, AssetId asset) const
{
  for (const auto& j : _jobs.list()) {
    if (j.project == pid && j.asset == asset && j.purpose == "build" &&
        (j.state == JobState::Queued || j.state == JobState::Running)) {
      return j.id;
    }
  }
  return std::nullopt;
}

void
Controller::release_held_(JobId job, JobState st)
{
  std::vector<std::pair<JobId, HeldBuild>> go;
  std::vector<std::pair<JobId, HeldBuild>> fail;
  {
    std::lock_guard lk(_downloads_mu);
    for (auto it = _held.begin(); it != _held.end();) {
      if (it->second.after.erase(job) == 0) {
        ++it;
        continue;
      }
      if (st != JobState::Finished && !it->second.soft.contains(job)) {
        fail.emplace_back(it->first, std::move(it->second));
      } else if (it->second.after.empty()) {
        go.emplace_back(it->first, std::move(it->second));
      } else {
        ++it;
        continue;
      }
      it = _held.erase(it);
    }
  }
  auto failed = [&](JobId id, const Error& e) {
    engine::JobEvent ev;
    ev.job = id;
    ev.kind = engine::JobEventKind::Failed;
    ev.error = e.code;
    ev.text = e.message;
    ev.data = message_fields(e);
    on_build_event_(ev);
  };
  for (auto& [id, h] : fail) {
    const std::string names = h.names.empty() ? std::string()
                                              : h.names.front();
    VALTZ_LOG_INFO("build", "job {}: {} was not made", id.str(), names);
    failed(id, make_error(Code::NotFound, msg::kHeldInputFailed,
                          {{"name", names}}));
  }
  for (auto& [id, h] : go) {
    VALTZ_LOG_INFO("build", "job {}: what it waited for is made, queued",
                   id.str());
    auto r = submit_build_(h.project, h.asset, h.title,
                           std::move(h.companions), id);
    if (!r.ok()) {
      failed(id, r.error());
    }
  }
}

bool
Controller::can_edit_(const models::ModelEntry& m, bool fleet) const
{
  // The catalog says the model edits; the engine must also have an edit
  // graph, and the family must say how that graph takes references.
  const Json vp = jget(m.engine, "vpipe", Json::object());
  if (!m.has(models::Capability::ImageEdit) ||
      !jget(vp, "edit", Json()).is_object()) {
    return false;
  }
  return (_engine->available() && _engine->supports(engine::kOpEditImage)) ||
         (fleet && fleet_runs_(std::format("image/edit/{}", m.id)));
}

bool
Controller::fleet_runs_(const std::string& key) const
{
  if (!_fleet) {
    return false;
  }
  // Never sent: what only a member runs does not run.
  const auto a = key.find('/');
  const auto b = key.find('/', a + 1);
  if (a != std::string::npos && b != std::string::npos) {
    const auto* m = _catalog.find(key.substr(b + 1));
    if (m && offload_policy_(task_of(*m, key.substr(0, a),
                                     key.substr(a + 1, b - a - 1)),
                             m->id) == fleet::kOffloadNever) {
      return false;
    }
  }
  for (const auto& member : _fleet->members()) {
    const Json self = jget(member, "self", Json::object());
    if (jget(self, "accepting", false) &&
        listed(jget(self, "runs", Json()), key)) {
      return true;
    }
  }
  return false;
}

const models::ModelEntry&
Controller::weights_variant_(const models::ModelEntry& m,
                             const Json& tuning) const
{
  if (!tuning.is_object() || !tuning.contains("w8_weights")) {
    return m;
  }
  const models::ModelEntry* src =
      m.quantize_from.empty() ? &m : _catalog.find(m.quantize_from);
  if (!src) {
    return m;
  }
  auto installed = [&](const models::ModelEntry& e) {
    return _store->info(e).state == models::InstallState::Installed;
  };
  const models::ModelEntry* pack = nullptr;
  for (const auto& e : _catalog.models()) {
    if (e.quantize_from == src->id && e.quantize_bits == 8 &&
        installed(e)) {
      pack = &e;
      break;
    }
  }
  if (jget(tuning, "w8_weights", true) && pack) {
    return *pack;
  }
  if (installed(*src)) {
    return *src;
  }
  return pack ? *pack : m;
}

Result<JobId>
Controller::build_asset(ProjectId pid, AssetId aid)
{
  auto undo = command_(pid, "build", aid);
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  // A program's rendering (procedural.cc): drawn again, its own way.
  if (auto r = p->recipe(a.recipe); r.ok() && r->op == "render-program") {
    VALTZ_ASSIGN(ProceduralJob j, procedural_job_(pid, aid));
    const JobId id = j.job;
    std::lock_guard lk(_bg_mu);
    _bg.emplace_back([this, j = std::move(j)] {
      CoreWrites own;
      (void)procedural_run_(j);
    });
    return id;
  }
  return submit_build_(pid, aid, a.name);
}

namespace {

// A tensor file's shape, as vpipe's save-tensor writes it: "VPTENSOR",
// u32 version, dtype, rank and a zero, u64 count, the rank's i64 dims,
// then its bytes and its sideband. Empty when it is not one.
std::vector<std::int64_t>
tensor_shape(const fs::path& path)
{
  std::ifstream f(path, std::ios::binary);
  char magic[8] = {};
  std::uint32_t head[4] = {};
  std::uint64_t count = 0;
  if (!f.read(magic, 8) || std::string_view(magic, 8) != "VPTENSOR" ||
      !f.read(reinterpret_cast<char*>(head), sizeof head) ||
      !f.read(reinterpret_cast<char*>(&count), sizeof count) ||
      head[2] == 0 || head[2] > 8) {
    return {};
  }
  std::vector<std::int64_t> dims(head[2]);
  if (!f.read(reinterpret_cast<char*>(dims.data()),
              static_cast<std::streamsize>(dims.size() * 8))) {
    return {};
  }
  return dims;
}

}  // namespace

std::optional<Json>
Controller::latent_windows(std::int64_t frames, std::int64_t end,
                           std::int64_t tail, std::int64_t video_latents,
                           std::int64_t audio_latents)
{
  // MiniMax H3's video VAE: 17-frame chunks of five latent frames, a
  // clip of 17n + 5 frames 5n + 2 of them. A tail is whole chunks from a
  // chunk's first frame, else its latent frames were made with frames
  // it does not hold.
  constexpr std::int64_t kChunk = 17, kChunkLatents = 5;
  constexpr std::int64_t kEnd = 5, kEndLatents = 2;
  if (tail < kEnd || (tail - kEnd) % kChunk != 0) {
    return std::nullopt;
  }
  const std::int64_t start = end - tail;
  if (start < 0 || end > frames || start % kChunk != 0) {
    return std::nullopt;
  }
  const std::int64_t v0 = start / kChunk * kChunkLatents;
  const std::int64_t vn = (tail - kEnd) / kChunk * kChunkLatents + kEndLatents;
  if (v0 + vn > video_latents) {
    return std::nullopt;
  }
  Json out = {{"video", {{"start", v0}, {"count", vn}}}};
  // The soundtrack at 40 latents a second, 5/3 a frame at 24, on the
  // clip's own boundaries.
  const std::int64_t a0 = std::llround(static_cast<double>(start) * 5 / 3);
  const std::int64_t a1 = std::min(
      audio_latents, std::llround(static_cast<double>(end) * 5 / 3));
  if (a1 > a0) {
    out["audio"] = {{"start", a0}, {"count", a1 - a0}};
  }
  return out;
}

std::optional<Controller::KeptLatent>
Controller::kept_latent_(project::Project& p, const Json& latents)
{
  if (!latents.is_object()) {
    return std::nullopt;
  }
  // A blob of the project, where it is (the working copy's, else the
  // package's).
  const auto file = [&](const char* k) {
    const auto b = jget(jget(latents, k, Json::object()), "blob",
                        project::BlobRef{});
    std::error_code ec;
    fs::path f = b.empty() ? fs::path() : p.blobs().path_of(b);
    return !f.empty() && fs::is_regular_file(f, ec) ? f : fs::path();
  };
  KeptLatent k;
  k.video = file("video");
  k.shape = k.video.empty() ? std::vector<std::int64_t>{}
                            : tensor_shape(k.video);
  if (k.shape.size() != 4) {
    return std::nullopt;
  }
  if (const fs::path a = file("audio"); !a.empty()) {
    if (auto sh = tensor_shape(a); sh.size() == 3) {
      k.audio = a;
      k.audio_shape = std::move(sh);
    }
  }
  return k;
}

Json
Controller::keep_latents_(project::Project& p, const Json& files)
{
  Json out = Json::object();
  if (!files.is_object()) {
    return out;
  }
  for (const char* k : {"video", "audio"}) {
    const fs::path from = jget<std::string>(files, k, "");
    std::error_code ec;
    if (from.empty() || !fs::is_regular_file(from, ec)) {
      continue;
    }
    const auto shape = tensor_shape(from);
    auto b = p.blobs().ingest_file(from);
    fs::remove(from, ec);
    if (!b.ok()) {
      VALTZ_LOG_WARN("build", "a clip's {} latent not kept: {}", k,
                     b.error().message);
      continue;
    }
    out[k] = {{"blob", *b}, {"shape", shape}};
  }
  // A soundtrack's alone carries nothing.
  if (!out.contains("video")) {
    out = Json::object();
  }
  return out;
}

Result<Json>
Controller::clean_guide_spec_(const models::ModelEntry& m) const
{
  const Json spec = jget(jget(jget(m.engine, "vpipe", Json::object()),
                              "continuation", Json::object()),
                         "clean", Json::object());
  const Json c = jget(spec, "models", Json::array());
  const std::string pref = jget<std::string>(spec, "preference", "speed");
  std::vector<std::string> names;
  for (const auto& id : c) {
    const auto* e = id.is_string() ? _catalog.find(id.get<std::string>())
                                   : nullptr;
    if (!e) {
      continue;
    }
    names.push_back(e->name);
    if (!ready_(*e) || !can_edit_(*e) ||
        !_engine->supports(engine::kOpEditImage) ||
        !check_preset_loras_(*e, pref, Json::object()).ok()) {
      continue;
    }
    return Json{{"model", e->id},
                {"preference", pref},
                {"prompt", jget<std::string>(spec, "prompt", "")},
                {"seed", jget<std::int64_t>(spec, "seed", 7015)},
                {"tone_sigma", jget(spec, "tone_sigma", 24.0)},
                {"ramp", jget(spec, "ramp", true)}};
  }
  std::string listed;
  for (std::size_t i = 0; i < names.size(); ++i) {
    listed += (i == 0 ? "" : i + 1 == names.size() ? " or " : ", ") +
              names[i];
  }
  return make_error(Code::NotFound, msg::kCleanGuideNoModel,
                    {{"models", listed.empty() ? m.name : listed}});
}

Result<Controller::LatentCarry>
Controller::latent_carry_(ProjectId pid, project::Project& p,
                          const project::Recipe& r, AssetId continued)
{
  // FL2VA's guide takes its catalog's frames; Ref2VA's reference the
  // tail it reads.
  const Json guide = jget(r.params, "continue_guide", Json());
  const bool guided = guide.is_object();
  std::int64_t tail = 0;
  Json entry = Json::object();
  if (guided) {
    tail = jget<std::int64_t>(guide, "frames", 22);
  } else {
    for (const auto& e : jget(r.params, "reference_media", Json::array())) {
      if (jget<std::string>(e, "role", "") == "continue") {
        tail = jget<std::int64_t>(e, "tail_frames", 0);
        entry = e;
      }
    }
  }
  VALTZ_ASSIGN(project::Asset a, p.asset(continued));
  VALTZ_ASSIGN(auto cc, continued_clip_(pid, p, a, tail));
  std::string name = a.name;
  if (cc) {
    if (auto c = p.asset(cc->clip); c.ok()) {
      name = c->name;
    }
  }
  const auto refused = [&](const Message& why) {
    return make_error(Code::Unsupported, why, {{"clip", name}});
  };
  const auto kept = cc ? kept_latent_(p, cc->latents) : std::nullopt;
  if (!kept || tail <= 0) {
    return refused(msg::kNoKeptLatents);
  }
  auto win = latent_windows(cc->frames, cc->end, tail, kept->shape[1],
                            kept->audio.empty() ? 0 : kept->audio_shape[2]);
  if (!win) {
    return refused(msg::kLatentsDoNotFit);
  }
  const models::ModelEntry* m = _catalog.find(r.model);
  const Json vp = m ? jget(m->engine, "vpipe", Json::object())
                    : Json::object();
  if (guided) {
    // Pinned over the new clip's own frames: the latent the size the
    // model makes it at (a regenerated clip's draft's).
    const int align = std::max(16, jget(vp, "align", 32));
    const Json d = jget(r.params, "draft", Json());
    const Json& sz = d.is_object() ? d : r.params;
    const auto up = [align](int v) { return (v + align - 1) / align * align; };
    if (kept->shape[2] * 16 != up(jget(sz, "height", 0)) ||
        kept->shape[3] * 16 != up(jget(sz, "width", 0))) {
      return refused(msg::kLatentsDoNotFit);
    }
  } else {
    // A port more for the video rows; the soundtrack's take the sound's
    // port -- the encoder's ports permitting.
    int ports = 0;
    for (const auto& e : jget(r.params, "reference_media", Json::array())) {
      if (jget<std::string>(e, "route", "") == "port") {
        ports += jget(e, "ports", jget(e, "audio", false) ? 2 : 1);
      }
    }
    if (ports + 1 > jget(jget(vp, "references", Json::object()), "ports",
                         6)) {
      return refused(msg::kLatentsNoPort);
    }
    if (!jget(entry, "audio", false)) {
      win->erase("audio");
    }
  }
  return LatentCarry{*kept, *win, cc->clip};
}

Result<Json>
Controller::carry_latents_(ProjectId pid, project::Project& p,
                           const project::Recipe& r,
                           const std::vector<project::ResolvedInput>& inputs,
                           engine::JobSpec& spec,
                           std::vector<std::string>& scratch)
{
  const auto in = std::ranges::find(inputs, std::string("continue"),
                                    &project::ResolvedInput::role);
  if (in == inputs.end()) {
    return Json::object();
  }
  // FL2VA's guide reads the tail's latents -- encoded in its graph when
  // none were kept, unless they were asked for; Ref2VA's reference its
  // pixels, the latents beside only when asked for.
  const bool guided = jget(r.params, "continue_guide", Json()).is_object();
  const bool asked = jget(r.params, "continue_latents", false);
  Json out = {{"latent", guided ? "encoded" : "pixels"}};
  if (!guided && !asked) {
    return out;
  }
  auto plan = latent_carry_(pid, p, r, in->asset);
  if (!plan.ok()) {
    if (asked) {
      return plan.error();
    }
    return out;
  }
  Json& win = plan->windows;
  // Beside the job's other files, for it alone.
  for (const auto& [role, w, from] :
       {std::tuple{"continue_latent", "video", plan->kept.video},
        std::tuple{"continue_audio_latent", "audio", plan->kept.audio}}) {
    if (from.empty() || !win.contains(w)) {
      win.erase(w);
      continue;
    }
    const fs::path to = spec.output_dir / std::format("{}-{}.vpt",
                                                      spec.id.str(), role);
    std::error_code ec;
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    if (ec) {
      if (asked) {
        return make_error(Code::Io, ec.message());
      }
      return out;
    }
    scratch.push_back(to.string());
    VALTZ_ASSIGN(ContentHash h, hash_file(to));
    spec.inputs.push_back({role, to, h, {}});
  }
  spec.params["continue_latent"] = win;
  return Json{{"latent", "kept"},
              {"clip", plan->clip.str()},
              {"windows", win}};
}

Result<Json>
Controller::kept_latents(ProjectId pid, AssetId asset,
                         const std::vector<std::int64_t>& tails)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(asset));
  // A composition: the clip a continuation of it would carry, by
  // FL2VA's 22-frame guide.
  VALTZ_ASSIGN(auto cc, continued_clip_(pid, *p, a, 22));
  Json out = {{"kept", false}, {"fits", Json::array()}};
  const auto k = cc ? kept_latent_(*p, cc->latents) : std::nullopt;
  for (const auto tail : tails) {
    bool fits = false;
    if (k) {
      auto at = continued_clip_(pid, *p, a, tail);
      fits = at.ok() && *at && (*at)->clip == cc->clip &&
             latent_windows((*at)->frames, (*at)->end, tail, k->shape[1],
                            k->audio.empty() ? 0 : k->audio_shape[2]);
    }
    out["fits"].push_back(fits);
  }
  if (!cc) {
    return out;
  }
  out["clip"] = cc->clip.str();
  out["frames"] = cc->frames;
  out["end"] = cc->end;
  if (k) {
    out["kept"] = true;
    out["video"] = {{"file", k->video.string()}, {"shape", k->shape}};
    if (!k->audio.empty()) {
      out["audio"] = {{"file", k->audio.string()},
                      {"shape", k->audio_shape}};
    }
  }
  return out;
}

Result<JobId>
Controller::submit_build_(
    ProjectId pid, AssetId aid, std::string title,
    std::vector<std::pair<std::string, AssetId>> companions,
    std::optional<JobId> reuse, std::optional<JobId> words)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(aid));
  if (a.origin != project::Origin::Derived) {
    return make_error(Code::InvalidArgument, msg::kSourceNotBuilt);
  }
  VALTZ_ASSIGN(project::Recipe r, p->recipe(a.recipe));
  const JobId id = reuse ? *reuse : JobId::make();
  // What its commit joins: the command it is submitted in -- now, for a
  // build held to be submitted later.
  if (project::Workspace* w = workspace_(pid); w && !reuse) {
    if (const auto seq = w->undo().recording()) {
      std::lock_guard lk(_job_commands_mu);
      _job_commands[id] = seq;
    }
  }
  // An input still being made (a voice's transcript): held until it is.
  if (!reuse) {
    HeldBuild h{pid, aid, title, companions, {}, {}, {}};
    if (words) {
      h.after.insert(*words);
      h.soft.insert(*words);
      h.names.push_back("its words (the micro agent)");
    }
    for (const auto& in : r.inputs) {
      auto ia = p->asset(in.asset);
      if (!ia.ok() || ia->origin != project::Origin::Derived ||
          ia->head > 0 || in.version > 0) {
        continue;
      }
      if (const auto j = building_(pid, in.asset)) {
        h.after.insert(*j);
        h.names.push_back(ia->name);
      }
    }
    if (!h.after.empty()) {
      JobRecord rec;
      rec.id = id;
      rec.op = r.op;
      rec.purpose = "build";
      rec.title = std::move(title);
      rec.project = pid;
      rec.asset = aid;
      rec.companions = std::move(companions);
      rec.recipe = r;
      rec.created_ms = project::now_ms();
      _jobs.add(rec);
      VALTZ_LOG_INFO("build", "job {}: waits for {} to be made", id.str(),
                     h.names.front());
      {
        std::lock_guard lk(_downloads_mu);
        _held.emplace(id, std::move(h));
      }
      post_("job.queued", rec.id, {{"title", rec.title}, {"op", rec.op},
                                   {"purpose", rec.purpose},
                                   {"project", pid}, {"asset", aid}});
      return id;
    }
  }
  VALTZ_ASSIGN(auto inputs, p->resolve_inputs(r));
  // An op of no model (a sound's beats: vpipe's own arithmetic) runs
  // here, where the engine has it -- nothing to send, nothing to wait for.
  const bool no_model = r.model.empty() &&
                        (r.op == engine::kOpTrackBeats ||
                         r.op == engine::kOpDetectShots ||
                         r.op == engine::kOpExtractEdges);
  if (!no_model && !_catalog.find(r.model)) {
    return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                      {{"model", r.model}});
  }
  // Speech in voices cloned by their words (Drama 3): what each says, as
  // its transcript heard it -- in what is sent, here or to a member.
  if (r.op == engine::kOpGenerateSpeech && r.params.contains("voices")) {
    const auto* sm = _catalog.find(r.model);
    const double keep = jget(
        jget(jget(sm->engine, "vpipe", Json::object()), "speech",
             Json::object()),
        "voice_seconds", 12.0);
    VALTZ_TRY(voice_words_(*p, r.params, keep));
  }
  // Where it runs (DESIGN §11): here, when this Mac has what it needs
  // and is free; else, in a fleet, a member that has it and is idle. A
  // weight file of one's own stays here: it is not sent.
  engine::ModelRef ref;
  Json helpers = Json::object();
  Status here = !_engine->supports(r.op)
                    ? Status(make_error(Code::Unsupported,
                                        msg::kEngineCannotRun,
                                        {{"operation", r.op}}))
                : no_model ? resolve_people_(r.params, helpers)
                           : resolve_build_(r.model, r.params, ref, helpers);
  bool own_files = false;
  for (const auto& k : own_file_keys()) {
    own_files = own_files ||
                !jget<std::string>(r.params, k.c_str(), "").empty();
  }
  std::vector<std::string> needs = {r.model};
  for (const char* k : {"lora", "decoder", "encoder", "branch", "vad",
                        "tagger", "dit_model", "controlnet", "detector",
                        "reid", "depth_model"}) {
    if (const auto id = jget<std::string>(r.params, k, ""); !id.empty()) {
      needs.push_back(id);
    }
  }
  // ...and what those need beside them that is on its way: a download of
  // MiniMax H3's partition brings its text encoder and VAE after its own
  // files (catalog `comes_with`), and a job waiting for it alone would
  // be released with its folder not whole. Only those downloading: one
  // not here and not coming is resolve_build_'s to refuse, as before.
  for (std::size_t i = 0; i < needs.size(); ++i) {
    const auto* ne = _catalog.find(needs[i]);
    if (ne == nullptr) {
      continue;
    }
    std::vector<std::string> more = ne->requires_models;
    more.insert(more.end(), ne->requires_one_of.begin(),
                ne->requires_one_of.end());
    for (const auto& sh : ne->shares) {
      more.push_back(sh.model);
    }
    for (const auto& id : more) {
      if (downloading(id) && std::ranges::find(needs, id) == needs.end()) {
        needs.push_back(id);
      }
    }
  }
  // Where Start's menu said it runs (GenerateImageRequest::run_on): ""
  // the offload policy; "here"; "member:<id>"; "split".
  const std::string run_on = take_run_on_(aid);
  const bool run_here = run_on == "here";
  const bool run_split = run_on == "split";
  const std::string run_member =
      run_on.starts_with("member:") ? run_on.substr(7) : std::string();
  if (!run_on.empty() && !run_here && !run_split && run_member.empty()) {
    return make_error(Code::InvalidArgument, msg::kRunOnUnknown,
                      {{"run_on", run_on}});
  }
  if ((run_here || run_split) && !here.ok()) {
    return here.error();
  }
  std::vector<Json> members;
  // Its own weight files sent with it, where Settings › Fleet says so
  // (DESIGN §11d): served for the job by this Mac's model share, copied
  // by the member first -- one with the disk for them.
  Json weights_from;
  std::uint64_t own_bytes = 0;
  if (own_files && !no_model && _share && _fleet &&
      _fleet->config().send_weights &&
      !r.params.contains("tensor_parallel")) {
    if (auto w = own_weights_(r.params, id, &own_bytes); w.ok()) {
      weights_from = std::move(*w);
    } else {
      VALTZ_LOG_WARN("fleet", "its weights not sent: {}",
                     w.error().message);
    }
  }
  // A rank of a split asked for by hand (valtzctl --tp) is this Mac's.
  if ((!own_files || weights_from.is_object()) && !no_model &&
      !r.params.contains("tensor_parallel") && !run_here && !run_split) {
    // (A build held until now is listed already: not its own reason to
    // be sent.)
    members = fleet_candidates_(r.op, needs, here.ok(), own_bytes, id,
                                run_member);
    // A member whose vpipe pins no picture would make the clip without.
    if (r.params.contains("pins") || jget(r.params, "audio_held", false)) {
      std::erase_if(members, [](const Json& mb) {
        return !jget(jget(mb, "self", Json::object()), "pins", false);
      });
    }
    // One whose vpipe has no second pass would make it without its sound.
    if (jget(jget(r.params, "tuning", Json::object()), "two_pass", false)) {
      std::erase_if(members, [](const Json& mb) {
        return !jget(jget(mb, "self", Json::object()), "second_pass",
                     false);
      });
    }
  }
  // One member asked for, and it cannot take it: said, not run here.
  if (!run_member.empty() && members.empty()) {
    std::string name = run_member;
    for (const auto& mb : _fleet ? _fleet->members() : std::vector<Json>{}) {
      if (jget<std::string>(mb, "id", "") == run_member ||
          jget<std::string>(mb, "name", "") == run_member) {
        name = jget<std::string>(mb, "name", run_member);
      }
    }
    return make_error(Code::Unsupported, msg::kRunOnNoMember,
                      {{"member", name}});
  }
  if (weights_from.is_object() && members.empty()) {
    unshare_job_(id);
    weights_from = Json();
  }
  // Set to run on the fleet only: never here, and refused while no member
  // can take it (a weight file of one's own included: it is not sent).
  const bool fleet_only =
      !run_member.empty() ||
      (!no_model && !run_here && !run_split &&
       offload_policy_(r.op, r.model) == fleet::kOffloadAlways);
  if (fleet_only && members.empty()) {
    return make_error(Code::Unsupported, msg::kFleetOnlyNoMember);
  }
  // What it lacks here is downloading (DESIGN §3a): it waits for those
  // downloads -- and nothing else does.
  std::vector<std::string> awaits;
  if (members.empty() && !here.ok() && _engine->supports(r.op) &&
      !no_model) {
    awaits = awaited_(needs);
  }
  if (members.empty() && !here.ok() && awaits.empty()) {
    return here.error();
  }

  engine::JobSpec spec;
  spec.id = id;
  spec.op = r.op;
  spec.model = ref;
  spec.params = r.params;
  spec.params.update(helpers);
  // A BATCH's pictures, its companions "picture-<i>": made by one
  // generate-image, together -- an asset made again alone is one picture.
  if (!companions.empty() &&
      std::ranges::all_of(companions, [](const auto& c) {
        return c.first.starts_with("picture-");
      })) {
    spec.params["batch_size"] = static_cast<int>(companions.size()) + 1;
  }
  spec.output_dir = p->blobs().tmp_dir();
  project::BlobRef rendered_base;
  for (const auto& in : inputs) {
    VALTZ_ASSIGN(project::Asset ia, p->asset(in.asset));
    const bool picture_in = in.role == "base" || in.role == "reference" ||
                            in.role == "first" || in.role == "last" ||
                            in.role == "pin" || in.role == "mask";
    // The history's "base as sent": an edit's base, a clip's opening.
    const bool opening = in.role == "base" || in.role == "first";
    const bool drawn = ia.cls == project::AssetClass::Still ||
                       ia.cls == project::AssetClass::Composition ||
                       ia.cls == project::AssetClass::Markup;
    // An INPAINT MASK drawn white where the clip is made again: a markup,
    // or a timeline's markup over the clip, as a silhouette.
    if (in.role == "mask" && drawn) {
      engine::JobInput ji;
      ji.role = in.role;
      VALTZ_ASSIGN(ji.path, mask_rendered_(pid, in.asset));
      VALTZ_ASSIGN(ji.info, media::probe_file(ji.path));
      VALTZ_ASSIGN(ji.hash, hash_file(ji.path));
      VALTZ_LOG_INFO("build", "{} drawn as an inpaint mask", ia.name);
      spec.inputs.push_back(std::move(ji));
      continue;
    }
    if (drawn) {
      // A composition or a markup goes in AS IT IS DRAWN -- a picture, a
      // movie with its mix, a mix -- flattened only now, and kept in the
      // managed cache by what it draws: the next generation from it
      // finds it made (DESIGN §6a).
      engine::JobInput ji;
      ji.role = in.role;
      VALTZ_ASSIGN(ji.path, rendered_(pid, in.asset, 0, 0));
      VALTZ_ASSIGN(ji.info, media::probe_file(ji.path));
      VALTZ_ASSIGN(ji.hash, hash_file(ji.path));
      VALTZ_LOG_INFO("build", "{} ({}) drawn for the model", ia.name,
                     in.role);
      if (opening && ia.kind == project::AssetKind::Image &&
          rendered_base.empty()) {
        if (auto b = p->blobs().ingest_file(ji.path); b.ok()) {
          rendered_base = *b;
        }
      }
      spec.inputs.push_back(std::move(ji));
      continue;
    }
    VALTZ_ASSIGN(fs::path path, p->media_path(in.asset, in.version));
    VALTZ_ASSIGN(project::AssetVersion v, p->version(in.asset, in.version));
    engine::JobInput ji{in.role, path, in.hash, v.info};
    if (ia.kind == project::AssetKind::Video) {
      // A clip's references and the clip it continues are vpipe's to
      // read: a turned one is handed over upright.
      VALTZ_TRY(upright_input_(pid, ji, r.op == engine::kOpGenerateVideo));
    }
    if (picture_in && ia.kind == project::AssetKind::Image) {
      // A clip's reference picture is read by vpipe itself, which takes
      // a PNG, a JPEG, a TIFF as they are: a RAW or a HEIC is drawn
      // first, as it shows.
      std::string ext = path.extension().string();
      std::ranges::transform(ext, ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
      });
      const bool unread = r.op == engine::kOpGenerateVideo &&
                          ext != ".png" && ext != ".jpg" &&
                          ext != ".jpeg" && ext != ".tif" &&
                          ext != ".tiff" && ext != ".webp";
      if (unread) {
        const fs::path flat =
            p->blobs().tmp_dir() /
            std::format("{}-in{}.png", spec.id.str(), spec.inputs.size());
        VALTZ_TRY(flatten(pid, in.asset, flat));
        VALTZ_ASSIGN(ji.info, media::probe_file(flat));
        VALTZ_ASSIGN(ji.hash, hash_file(flat));
        ji.path = flat;
        if (opening && rendered_base.empty()) {
          if (auto b = p->blobs().ingest_file(flat); b.ok()) {
            rendered_base = *b;
          }
        }
      }
    }
    spec.inputs.push_back(std::move(ji));
  }

  // A continuation's clip carried as the latents it kept, where it can
  // be (DESIGN §4e).
  Json carried = Json::object();
  std::vector<std::string> scratch;
  if (r.op == engine::kOpGenerateVideo) {
    VALTZ_ASSIGN(carried, carry_latents_(pid, *p, r, inputs, spec,
                                         scratch));
  }
  // Its guide CLEANED (DESIGN §4e): the edit that restores each frame
  // settled here, as one of the person's own -- its model's files, its
  // preference's options -- and handed to the engine as data, which runs
  // it inside this job (a frame at a time, its frames' encodings kept
  // nowhere, no preview).
  if (const Json cg = jget(r.params, "clean_guide", Json());
      cg.is_object() && r.op == engine::kOpGenerateVideo) {
    if (jget<std::string>(carried, "latent", "") != "kept") {
      return make_error(Code::InvalidArgument,
                        msg::kCleanGuideNeedsLatents);
    }
    const auto* em = _catalog.find(jget<std::string>(cg, "model", ""));
    if (!em || !ready_(*em) || !can_edit_(*em)) {
      return make_error(Code::NotFound, msg::kCleanGuideNoModel,
                        {{"models", jget<std::string>(cg, "model", "")}});
    }
    const std::string pref = jget<std::string>(cg, "preference", "speed");
    VALTZ_TRY(check_preset_loras_(*em, pref, Json::object()));
    project::Recipe er;
    er.op = std::string(engine::kOpEditImage);
    er.model = em->id;
    er.params = {{"prompt", templated(*em, jget<std::string>(cg, "prompt",
                                                             ""))},
                 {"seed", jget<std::int64_t>(cg, "seed", 7015)},
                 {"width", jget(r.params, "width", 0)},
                 {"height", jget(r.params, "height", 0)}};
    stamp_origin(er, *em);
    apply_tuning_(er, *em,
                  models::resolve_tuning(*em, tuning_context(*em), pref,
                                         true, Json::object()),
                  0);
    engine::ModelRef eref;
    Json eh = Json::object();
    VALTZ_TRY(resolve_build_(em->id, er.params, eref, eh));
    er.params.update(eh);
    er.params["preview"] = false;
    er.params["keep_encodings"] = false;
    spec.params["clean_guide"]["edit"] = {{"model", engine::to_json(eref)},
                                          {"params", er.params}};
    carried["cleaned"] = {{"model", em->id},
                          {"ramp", jget(cg, "ramp", true)}};
  }

  // Its phase clock, with how the last of its kind went.
  {
    const double frames = std::max(1, jget(r.params, "frames", 1));
    const double volume = jget(r.params, "width", 0.0) *
                          jget(r.params, "height", 0.0) * frames;
    Json prior = timing_prior_(*p, r);
    JobTiming timing(steady_seconds(), std::move(prior), volume, frames);
    // A clip refined in its own denoise (catalog engine.vpipe.refine):
    // what a refine step costs in preview steps, measured at its size,
    // for a Mac with no refined clip of the model behind it.
    if (const auto* me = _catalog.find(r.model)) {
      const Json rf = jget(jget(me->engine, "vpipe", Json::object()),
                           "refine", Json::object());
      const int above = jget(rf, "above", 0);
      const int w = jget(r.params, "width", 0);
      const int h = jget(r.params, "height", 0);
      const Json at = jget(rf, "step_cost_at", Json::array());
      if (above > 0 && std::min(w, h) > above && at.is_array() &&
          at.size() == 2 && at[0].is_number() && at[1].is_number()) {
        timing.set_refine_cost(jget(rf, "step_cost", 0.0),
                               at[0].get<double>() * at[1].get<double>());
      }
    }
    std::lock_guard lk(_timing_mu);
    _timing.insert_or_assign(spec.id, std::move(timing));
  }

  JobRecord rec;
  rec.id = spec.id;
  rec.op = r.op;
  rec.purpose = "build";
  rec.title = std::move(title);
  rec.project = pid;
  rec.asset = aid;
  rec.companions = std::move(companions);
  rec.recipe = r;
  rec.inputs = inputs;
  rec.rendered_base = rendered_base;
  rec.carried = carried;
  rec.scratch = scratch;
  rec.created_ms = project::now_ms();
  if (reuse) {
    // Held until now: listed since it was asked for.
    _jobs.update(id, [&](JobRecord& j) {
      j.recipe = rec.recipe;
      j.inputs = rec.inputs;
      j.rendered_base = rec.rendered_base;
      j.carried = rec.carried;
      j.scratch = rec.scratch;
    });
  } else {
    _jobs.add(rec);
    post_("job.queued", rec.id, {{"title", rec.title}, {"op", rec.op},
                                 {"purpose", rec.purpose},
                                 {"project", pid}, {"asset", aid}});
  }

  engine::JobSink sink = [this](const engine::JobEvent& ev) {
    on_build_event_(ev);
  };
  // Past here the job is LISTED (its task, its tile): a refusal ends it
  // as a FAILURE, said through its events as one mid-run is -- never an
  // error returned that the record outlives. A split asked for whose
  // member lacked a model left a task "Queued" for good, in no engine
  // queue and no split: no Stop reached it, nothing removed it.
  const auto refused = [this, id = rec.id](const Error& e) -> JobId {
    engine::JobEvent ev;
    ev.job = id;
    ev.kind = engine::JobEventKind::Failed;
    ev.error = e.code;
    ev.text = e.message;
    ev.data = message_fields(e);
    on_build_event_(ev);
    return id;
  };
  if (!awaits.empty()) {
    std::string names;
    for (const auto& id : awaits) {
      names += (names.empty() ? "" : ", ") + _catalog.find(id)->name;
    }
    VALTZ_LOG_INFO("build", "job {}: waits for {} to download",
                   rec.id.str(), names);
    bool ended = false;
    {
      std::lock_guard lk(_downloads_mu);
      // A download that ended since awaited_ looked: resolved below.
      std::erase_if(awaits, [&](const std::string& id) {
        return !_downloads.contains(id);
      });
      ended = awaits.empty();
      if (!ended) {
        _waiting.emplace(rec.id,
                         Waiting{std::move(spec), std::move(sink), r.model,
                                 r.params,
                                 {awaits.begin(), awaits.end()}});
      }
    }
    if (!ended) {
      return rec.id;
    }
    // It ended before the job was held: as it ended for a waiting one.
    if (Status st = resolve_build_(r.model, r.params, spec.model, helpers);
        !st.ok()) {
      engine::JobEvent ev;
      ev.job = rec.id;
      ev.kind = engine::JobEventKind::Failed;
      ev.error = st.code();
      ev.text = st.error().message;
      ev.data = message_fields(st.error());
      sink(ev);
      return rec.id;
    }
    spec.params.update(helpers);
  }
  // SPLIT with the Mac this one is paired with over Thunderbolt (DESIGN
  // §11c, split.cc): a clip whose DiT splits runs one rank here and the
  // other there -- or, not this time, as ever, why said.
  if (here.ok() && awaits.empty() && !fleet_only && !run_here) {
    auto plan = split_plan_(r, spec.model, carried, rec.id);
    if (plan.ok()) {
      if (Status st = run_split_(std::move(*plan), std::move(spec), r,
                                 rec.title, std::move(sink));
          !st.ok()) {
        return refused(st.error());
      }
      return rec.id;
    }
    // Asked to split: why not, said -- not made whole.
    if (run_split) {
      const auto* sm = _catalog.find(r.model);
      if (plan.error().code == Code::Unsupported) {
        return refused(plan.error());
      }
      return refused(make_error(Code::Unsupported, msg::kRunOnNoSplit,
                                {{"model", sm ? sm->name : r.model}}));
    }
    if (plan.error().code == Code::Unsupported) {
      VALTZ_LOG_INFO("fleet", "{}: not split -- {}", rec.title,
                     plan.error().message);
      post_("job.runner", rec.id,
            {{"runner", "local"},
             {"unsplit", message_fields(plan.error())}});
    }
  }
  if (members.empty()) {
    if (Status st = _engine->submit(std::move(spec), std::move(sink));
        !st.ok()) {
      return refused(st.error());
    }
    return rec.id;
  }
  fleet::Offer offer{spec.id, r.op, r.model, rec.title, r.params,
                     spec.inputs};
  if (weights_from.is_object()) {
    // Its weights named by the share, not by this Mac's paths -- and let
    // go of there as the job ends, wherever it ran.
    for (const auto& k : own_file_keys()) {
      offer.params.erase(k);
    }
    offer.params["weights_from"] = weights_from;
    sink = [this, job = spec.id, inner = std::move(sink)](
               const engine::JobEvent& ev) {
      if (ev.kind == engine::JobEventKind::Finished ||
          ev.kind == engine::JobEventKind::Failed ||
          ev.kind == engine::JobEventKind::Cancelled) {
        unshare_job_(job);
      }
      inner(ev);
    };
  }
  const fs::path out = spec.output_dir;
  std::optional<engine::JobSpec> local;
  if (here.ok() && !fleet_only) {
    local = std::move(spec);
  }
  if (Status st = run_remote_(std::move(members), std::move(offer), out,
                              std::move(local), std::move(sink));
      !st.ok()) {
    return refused(st.error());
  }
  return rec.id;
}

const models::ModelEntry*
Controller::people_model_() const
{
  for (const char* id : {"personvit-msmt-vitb", "personvit-msmt-vits"}) {
    const auto* e = _catalog.find(id);
    if (!e || e->requires_models.empty() ||
        _store->info(*e).state != models::InstallState::Installed) {
      continue;
    }
    const auto* d = _catalog.find(e->requires_models.front());
    if (d && _store->info(*d).state == models::InstallState::Installed) {
      return e;
    }
  }
  return nullptr;
}

Status
Controller::resolve_people_(const Json& params, Json& helpers) const
{
  // A model-free reading that looks for PEOPLE (Detect Shots): its
  // detector's CoreML package and its re-identifier's folder, by catalog
  // id -- each refused by name where it is not here.
  for (const auto& [key, out] : {std::pair{"detector", "detector_path"},
                                 std::pair{"reid", "reid_dir"}}) {
    const auto id = jget<std::string>(params, key, "");
    if (id.empty()) {
      continue;
    }
    const auto* e = _catalog.find(id);
    if (!e) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", id}});
    }
    const auto info = _store->info(*e);
    if (info.state != models::InstallState::Installed) {
      return make_error(Code::NotFound, msg::kModelNotInstalled,
                        {{"model", e->name}});
    }
    if (std::string_view(key) == "detector") {
      VALTZ_ASSIGN(fs::path pkg, coreml_package_(*e, info));
      helpers[out] = pkg.string();
    } else {
      helpers[out] = info.path().string();
    }
  }
  return ok_status();
}

Status
Controller::resolve_build_(const std::string& model, const Json& params,
                           engine::ModelRef& ref, Json& helpers) const
{
  const auto* m = _catalog.find(model);
  if (!m) {
    return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                      {{"model", model}});
  }
  // A model at work for another (an upscale by Open-H3-Regenerate-2K is
  // MiniMax H3 FL2VA's refine: param "base"): that model's files.
  if (const auto base = jget<std::string>(params, "base", "");
      !base.empty()) {
    m = _catalog.find(base);
    if (!m) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", base}});
    }
  }
  VALTZ_ASSIGN(ref, resolve_model_(*m, true));
  const Json& rp = params;
  // A clip REGENERATED (DESIGN §4q): the refiner's merged LoRA, its
  // latent upscaler and -- its Fast Decoder on -- the fast decoder, each
  // by its file; its catalog block for the graph.
  if (const auto rg = jget<std::string>(rp, "regenerate", "");
      !rg.empty()) {
    const auto* re = _catalog.find(rg);
    if (!re) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", rg}});
    }
    const Json spec = jget(jget(re->engine, "vpipe", Json::object()),
                           "regenerate", Json::object());
    auto file_of = [&](const std::string& id) -> Result<fs::path> {
      const auto* e = _catalog.find(id);
      if (!e) {
        return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                          {{"model", id}});
      }
      const auto info = _store->info(*e);
      if (info.state != models::InstallState::Installed) {
        return make_error(Code::NotFound, msg::kModelNotInstalled,
                          {{"model", e->name}});
      }
      return info.path();
    };
    VALTZ_ASSIGN(ref.regenerate_lora, file_of(re->id));
    VALTZ_ASSIGN(ref.latent_upscaler,
                 file_of(jget<std::string>(spec, "upscaler", "")));
    // In context: the adapters it runs beside its own LoRA (HyperFlow,
    // LMS Sharp), in their slots' order -- and only on an engine that
    // refines so.
    if (jget(spec, "in_context", false)) {
      if (!_engine || !_engine->supports(engine::kOpRegenerateInContext)) {
        return make_error(Code::NotFound, msg::kRegenerateNotHere,
                          {{"model", re->name}});
      }
      Json adapters = Json::array();
      for (const auto& a : jget(spec, "adapters", Json::array())) {
        VALTZ_ASSIGN(fs::path f, file_of(a.get<std::string>()));
        adapters.push_back(f.string());
      }
      helpers["regenerate_adapters"] = std::move(adapters);
    }
    // Its arithmetic: a draft's refine its own ("regenerate_tuning"), an
    // upscale's the job's.
    const Json t = jget(rp, "regenerate_tuning",
                        jget(rp, "tuning", Json::object()));
    if (jget(t, "fast_decoder", false)) {
      VALTZ_ASSIGN(ref.fast_decoder,
                   file_of(jget<std::string>(spec, "fast_decoder", "")));
    }
    // VDN in place of Sol for the refine (DESIGN §4q): the branch its
    // DiT runs, the refiner's own `vdn.branch`.
    if (jget(t, "vdn", false)) {
      VALTZ_ASSIGN(ref.regenerate_branch,
                   file_of(jget<std::string>(
                       jget(jget(re->engine, "vpipe", Json::object()), "vdn",
                            Json::object()),
                       "branch", "")));
    }
    // A refine on another model than the draft's (the refiner's `base`:
    // a Ref2VA clip's is FL2VA's): its folder, its parts linked apart, its
    // catalog block -- the conditioner the refine's words go through.
    if (const auto bid = jget<std::string>(spec, "base", "");
        !bid.empty() && bid != m->id) {
      const auto* be = _catalog.find(bid);
      if (!be) {
        return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                          {{"model", bid}});
      }
      VALTZ_ASSIGN(engine::ModelRef base, resolve_model_(*be, false));
      ref.regenerate_base = base.dir;
      // Its parts apart too: the same files (one text encoder and VAE
      // for both partitions), given to its stages as to the draft's.
      for (const auto& [k, f] : base.parts) {
        ref.parts.emplace(k, f);
      }
      if (!base.parts.empty()) {
        ref.parts_for.push_back(base.dir);
      }
      ref.regenerate_base_engine = base.engine;
      const auto bi = _store->info(*be);
      ref.regenerate_base_dit = bi.part("dit");
      ref.regenerate_base_encoder = bi.part("encoder");
    }
    helpers["regenerate_spec"] = spec;
  }
  // DWD UltraFrame (Ref2VA's two stages): its LMS latent upscaler -- or
  // what enlarges the draft of a clip made in two passes.
  const Json rpt = jget(rp, "tuning", Json::object());
  if (const auto up =
          jget(rpt, "ultraframe", false)
              ? jget<std::string>(rp, "ultraframe_upscaler", "")
          : jget(rpt, "two_pass", false)
              ? jget<std::string>(rp, "two_pass_upscaler", "")
              : std::string();
      !up.empty()) {
    const auto* e = _catalog.find(up);
    if (!e) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", up}});
    }
    const auto info = _store->info(*e);
    if (info.state != models::InstallState::Installed) {
      return make_error(Code::NotFound, msg::kModelNotInstalled,
                        {{"model", e->name}});
    }
    ref.latent_upscaler = info.path();
  }
  // A helper at work on a build (a video summary): loaded as its chat
  // loads it -- the same drafter, sampler and warm hold -- so either finds
  // the model the other kept.
  if (m->role == "assistant") {
    helpers.update(helper_params_(*m));
  }

  // A run-time adapter the recipe applies (the Turbo LoRA), by its file.
  if (const auto lora = jget<std::string>(rp, "lora", "");
      !lora.empty()) {
    const auto* le = _catalog.find(lora);
    if (!le) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", lora}});
    }
    const auto li = _store->info(*le);
    if (li.state != models::InstallState::Installed) {
      return make_error(Code::NotFound, msg::kModelNotInstalled,
                        {{"model", le->name}});
    }
    ref.lora = li.path();
  }
  // LoRAs by their files, in their slots: "lora_file" the first,
  // "lora2_file" .. "lora8_file" the rest -- a slot left out kept empty
  // in its place (a slot is its index).
  for (int k = 1; k <= engine::kLoraSlots; ++k) {
    const std::string key =
        k == 1 ? std::string("lora_file") : std::format("lora{}_file", k);
    const auto f = jget<std::string>(rp, key.c_str(), "");
    if (f.empty()) {
      continue;
    }
    std::error_code ec;
    if (!fs::is_regular_file(f, ec)) {
      return make_error(Code::NotFound, msg::kLoraMissing, {{"file", f}});
    }
    if (k == 1) {
      ref.lora = f;
    } else {
      ref.more_loras.resize(std::max<std::size_t>(ref.more_loras.size(),
                                                  k - 1));
      ref.more_loras[k - 2] = f;
    }
  }
  // A generator's own decoder (YuE2's VAE), by its folder -- unless a
  // checkpoint of one's own takes its place (below).
  if (const auto dec = jget<std::string>(rp, "decoder", "");
      !dec.empty()) {
    const auto* de = _catalog.find(dec);
    if (!de) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", dec}});
    }
    const auto di = _store->info(*de);
    if (di.state != models::InstallState::Installed) {
      return make_error(Code::NotFound, msg::kModelNotInstalled,
                        {{"model", de->name}});
    }
    ref.vae = di.path();
  }
  // A vision tower its conditioner reads (VOSR's DINOv2), by its folder.
  if (const auto enc = jget<std::string>(rp, "encoder", "");
      !enc.empty()) {
    const auto* ee = _catalog.find(enc);
    if (!ee) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", enc}});
    }
    const auto ei = _store->info(*ee);
    if (ei.state != models::InstallState::Installed) {
      return make_error(Code::NotFound, msg::kModelNotInstalled,
                        {{"model", ee->name}});
    }
    ref.encoder = ei.path();
    // A partition whose text encoder is a part of its own (catalog
    // `shares`): that part, where it is -- MiniMax-H3-Image conditions on
    // it whether or not it lies in the partition's folder.
    for (const auto& sh : ee->shares) {
      if (sh.path == "text_encoder") {
        if (const fs::path at = find_part_(*ee, ei.dir, &ei, sh);
            !at.empty()) {
          ref.encoder = at;
        }
      }
    }
  }
  // A listener's helpers (DESIGN §4h): the voice detector and the
  // tagger, CoreML packages unpacked beside their archives (catalog
  // `package`), by catalog id -- the stages are handed the package.
  for (const auto& [key, out] : {std::pair{"vad", "vad_path"},
                                 std::pair{"tagger", "tagger_path"},
                                 std::pair{"detector", "detector_path"}}) {
    const auto id = jget<std::string>(rp, key, "");
    if (id.empty()) {
      continue;
    }
    const auto* he = _catalog.find(id);
    if (!he) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", id}});
    }
    const auto hi = _store->info(*he);
    if (hi.state != models::InstallState::Installed) {
      return make_error(Code::NotFound, msg::kModelNotInstalled,
                        {{"model", he->name}});
    }
    VALTZ_ASSIGN(fs::path pkg, coreml_package_(*he, hi));
    helpers[out] = pkg.string();
  }
  // TO 3D's companions (TRELLIS.2's sparse-structure decoder and image
  // encoder), by catalog id: their folders, wherever they were put.
  for (const auto& [key, out] : {std::pair{"ss_decoder", "ss_decoder_dir"},
                                 std::pair{"image_encoder",
                                           "image_encoder_dir"},
                                 std::pair{"naf", "naf_dir"},
                                 std::pair{"focal_model", "focal_dir"},
                                 std::pair{"depth_model", "depth_dir"}}) {
    const auto id = jget<std::string>(rp, key, "");
    if (id.empty()) {
      continue;
    }
    const auto* ce = _catalog.find(id);
    if (!ce) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", id}});
    }
    const auto ci = _store->info(*ce);
    if (ci.state != models::InstallState::Installed) {
      return make_error(Code::NotFound, msg::kModelNotInstalled,
                        {{"model", ce->name}});
    }
    helpers[out] = ci.path().string();
  }
  // Community checkpoints for its DiT and VAE, files or folders.
  for (const auto& [key, slot] :
       {std::pair{"dit_file", &ref.dit}, std::pair{"vae_file", &ref.vae},
        std::pair{"encoder_weights", &ref.encoder_weights},
        std::pair{"vae_weights", &ref.vae_weights}}) {
    const auto f = jget<std::string>(rp, key, "");
    if (f.empty()) {
      continue;
    }
    std::error_code ec;
    if (!fs::exists(f, ec)) {
      return make_error(Code::NotFound, msg::kWeightsMissing, {{"file", f}});
    }
    *slot = f;
  }
  // Another model's DiT (P-H3-Image's FL2VA, param "dit_model"): its
  // DiT linked apart (a Draw Things checkpoint), else its folder -- the
  // one in use, a compressed copy's -- unless a checkpoint of one's own
  // is given (above).
  if (const auto dm = jget<std::string>(rp, "dit_model", "");
      !dm.empty() && ref.dit.empty()) {
    const auto* de = _catalog.find(dm);
    if (!de) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", dm}});
    }
    const auto di = _store->info(*de);
    if (di.state != models::InstallState::Installed) {
      return make_error(Code::NotFound, msg::kModelNotInstalled,
                        {{"model", de->name}});
    }
    const fs::path part = di.part("dit");
    ref.dit = part.empty() ? di.path() : part;
  }
  // pi-H3 on HyperFlow H3 Flash (param "curve_model"): the stock pruned
  // DiT whose curve and AdaLN Flash's blocks take.
  if (const auto cm = jget<std::string>(rp, "curve_model", "");
      !cm.empty()) {
    const auto* ce = _catalog.find(cm);
    if (!ce) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", cm}});
    }
    const auto ci = _store->info(*ce);
    if (ci.state != models::InstallState::Installed) {
      return make_error(Code::NotFound, msg::kModelNotInstalled,
                        {{"model", ce->name}});
    }
    const fs::path part = ci.part("dit");
    ref.curve_dit = part.empty() ? ci.path() : part;
  }
  // A second checkpoint beside the model (H3's VDN branch), by its
  // folder.
  if (const auto branch = jget<std::string>(rp, "branch", "");
      !branch.empty()) {
    const auto* be = _catalog.find(branch);
    if (!be) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", branch}});
    }
    const auto bi = _store->info(*be);
    if (bi.state != models::InstallState::Installed) {
      return make_error(Code::NotFound, msg::kModelNotInstalled,
                        {{"model", be->name}});
    }
    ref.branch = bi.path();
  }
  // A ControlNet beside the DiT (MiniMax H3's), by its file.
  if (const auto cn = jget<std::string>(rp, "controlnet", "");
      !cn.empty()) {
    const auto* ce = _catalog.find(cn);
    if (!ce) {
      return make_error(Code::NotFound, msg::kRecipeModelUnknown,
                        {{"model", cn}});
    }
    const auto ci = _store->info(*ce);
    if (ci.state != models::InstallState::Installed) {
      return make_error(Code::NotFound, msg::kModelNotInstalled,
                        {{"model", ce->name}});
    }
    ref.controlnet = ci.path();
  }
  return ok_status();
}

Json
Controller::timing_prior_(project::Project& p, const project::Recipe& r)
{
  const std::string key = r.op + "|" + r.model;
  {
    std::lock_guard lk(_timing_mu);
    if (const auto it = _priors.find(key); it != _priors.end()) {
      return it->second;
    }
  }
  // The project's newest result of the kind that kept its timing.
  auto assets = p.assets();
  if (!assets.ok()) {
    return Json();
  }
  std::vector<project::Asset> made;
  for (const auto& a : *assets) {
    if (a.origin == project::Origin::Derived && a.head > 0) {
      made.push_back(a);
    }
  }
  std::sort(made.begin(), made.end(), [](const auto& x, const auto& y) {
    return x.modified_ms > y.modified_ms;
  });
  for (const auto& a : made) {
    auto ar = p.recipe(a.recipe);
    if (!ar.ok() || ar->op != r.op || ar->model != r.model) {
      continue;
    }
    auto v = p.version(a.id);
    if (!v.ok() || jget(v->timing, "phases", Json()).is_null()) {
      continue;
    }
    const double frames = std::max(1, jget(v->executed, "frames", 1));
    Json prior = v->timing;
    prior["frames"] = frames;
    prior["volume"] = jget(v->executed, "width", 0.0) *
                      jget(v->executed, "height", 0.0) * frames;
    return prior;
  }
  return Json();
}

void
Controller::on_build_event_(const engine::JobEvent& ev)
{
  // A result committed is the job's, asked for before any hold an agent
  // took since: never refused by it.
  CoreWrites own;
  switch (ev.kind) {
  case engine::JobEventKind::Started:
    _jobs.update(ev.job, [](JobRecord& r) { r.state = JobState::Running; });
    {
      std::lock_guard lk(_timing_mu);
      if (auto it = _timing.find(ev.job); it != _timing.end()) {
        it->second.start(steady_seconds());
      }
    }
    post_("job.started", ev.job, {{"engine", ev.text}});
    break;
  case engine::JobEventKind::Progress:
  case engine::JobEventKind::Preview: {
    // A batch of random seeds: what vpipe drew, asked once it denoises
    // (its stage takes commands from then on).
    if (ev.kind == engine::JobEventKind::Preview ||
        jget<std::string>(ev.data, "phase", "") == engine::kPhaseDenoise) {
      ask_batch_seeds_(ev.job);
    }
    _jobs.update(ev.job, [&](JobRecord& r) {
      if (ev.progress >= 0) {
        r.progress = ev.progress;
      }
    });
    Json d = {{"step", ev.step}, {"steps", ev.steps},
              {"progress", ev.progress}};
    if (ev.kind == engine::JobEventKind::Preview) {
      // A clip's frame count and rate -- a regenerated clip's decoded
      // draft says so -- an export's frame and phase; a refined clip's
      // refine steps (after the preview's own).
      for (const char* k : {"frames", "fps", "frame", "phase", "draft",
                            "refine_steps", "mosaic", "batch_index",
                            "batch_size"}) {
        if (ev.data.is_object() && ev.data.contains(k)) {
          d[k] = ev.data[k];
        }
      }
      post_("job.preview", ev.job, d, ev.tensor);
    } else {
      // The phase and its count (engine.h, kPhase*), and the seconds
      // left once there is an estimate (job-timing.h).
      if (ev.data.is_object()) {
        d.update(ev.data);
      }
      std::lock_guard lk(_timing_mu);
      if (auto it = _timing.find(ev.job); it != _timing.end()) {
        const double now = steady_seconds();
        it->second.note(d, now);
        if (const auto left = it->second.left(now)) {
          d["left"] = *left;
        }
      }
      post_("job.progress", ev.job, d);
    }
    break;
  }
  case engine::JobEventKind::Output: {
    auto rec = _jobs.get(ev.job);
    project::Project* p = rec ? project(rec->project) : nullptr;
    if (!p) {
      VALTZ_LOG_WARN("build", "output for a closed project dropped");
      break;
    }
    if (withdrawn_(ev.job)) {
      // Its request was undone while it ran: nothing to commit it to.
      VALTZ_LOG_INFO("build", "job {}: withdrawn, its result dropped",
                     ev.job.str());
      break;
    }
    // A batch's picture at a seed vpipe drew: that seed its recipe's.
    if (auto seed = batch_seed_(ev.job,
                                jget<std::string>(ev.data, "output", ""))) {
      const auto out = jget<std::string>(ev.data, "output", "");
      AssetId id = jget<std::string>(rec->recipe.params, "output", "") == out
                       ? rec->asset : AssetId{};
      for (const auto& [name, cid] : rec->companions) {
        if (name == out) {
          id = cid;
        }
      }
      if (auto a = id.is_nil() ? Result<project::Asset>(
                                     make_error(Code::NotFound, ""))
                               : p->asset(id);
          a.ok()) {
        if (auto r = p->recipe(a->recipe); r.ok()) {
          r->params["seed"] = *seed;
          (void)p->set_recipe(id, *r);
        }
      }
    }
    // A batch's picture stopped while it was made: vpipe's all-zero
    // stand-in, dropped -- its asset goes as the job ends.
    if (batch_stopped_(ev.job, jget<std::string>(ev.data, "output", ""))) {
      std::error_code ec;
      fs::remove(ev.output, ec);
      break;
    }
    // A job that makes several assets (a separation's sources): the one
    // this output is -- by its recipe's "output" -- else none asked for it
    // (one rebuilt alone: its own kept, the other dropped).
    AssetId target = rec->asset;
    project::Recipe recipe = rec->recipe;
    if (const auto out = jget<std::string>(ev.data, "output", "");
        !out.empty() &&
        jget<std::string>(rec->recipe.params, "output", "") != out) {
      target = AssetId{};
      for (const auto& [name, id] : rec->companions) {
        if (name != out) {
          continue;
        }
        auto a = p->asset(id);
        auto r = a.ok() ? p->recipe(a->recipe)
                        : Result<project::Recipe>(a.error());
        if (r.ok()) {
          target = id;
          recipe = std::move(*r);
        }
      }
      if (target.is_nil()) {
        VALTZ_LOG_INFO("build", "job {}: its {} is not asked for, dropped",
                       ev.job.str(), out);
        std::error_code ec;
        fs::remove(ev.output, ec);
        break;
      }
    }
    project::Project::BuildRecord b;
    b.recipe = recipe;
    b.inputs = rec->inputs;
    b.output = ev.output;
    b.info = ev.output_info;
    // Made by a fleet member: its engine, its name.
    b.engine = rec->runner.empty() ? engine_description()
                                   : rec->runner_engine;
    b.host = rec->runner.empty() ? _host : rec->runner_name;
    b.model_digest = rec->model_digest;
    // What it made beside its file: a song's score; a transcript's
    // lines and events, a clip's shots, as data.
    if (const auto score = jget<std::string>(ev.data, "score", "");
        !score.empty()) {
      b.outputs["score"] = score;
    }
    for (const char* key : {"transcript", "summary", "beats", "shots"}) {
      if (const Json t = jget(ev.data, key, Json()); t.is_object()) {
        b.outputs[key] = t;
      }
    }
    // A continuation: how the clip it continues reached the model.
    if (!rec->carried.empty()) {
      b.outputs["continued"] = rec->carried;
    }
    // Its latents, asked to be kept, as generate-video made them: blobs
    // of the project beside its file, for a continuation from them
    // (DESIGN §4e). A fleet member's stay where it made them.
    if (rec->runner.empty() && jget(recipe.params, "keep_latents", false)) {
      if (Json l = keep_latents_(*p, jget(ev.data, "latents", Json()));
          !l.empty()) {
        b.outputs["latents"] = std::move(l);
      }
    }
    {
      // How long it took; the prior of the next of its kind.
      std::lock_guard lk(_timing_mu);
      if (auto it = _timing.find(ev.job); it != _timing.end()) {
        const double now = steady_seconds();
        b.timing = it->second.record(now);
        _priors[rec->recipe.op + "|" + rec->recipe.model] =
            it->second.prior(now);
      }
    }
    // Into the command it was submitted in (its place in the history).
    auto undo = join_(rec->project, ev.job);
    auto v = p->commit_build(target, std::move(b));
    if (!v.ok()) {
      VALTZ_LOG_ERROR("build", "could not store the result: {}",
                      v.error().message);
      break;
    }
    record_history_(*p, *rec, *v);
    _jobs.update(ev.job, [&](JobRecord& r) {
      r.message = std::format("version {}", v->number);
    });
    post_("assets.changed", ev.job, {{"project", rec->project},
                                     {"asset", target},
                                     {"version", v->number},
                                     {"reason", "built"}});
    // An upscale: its layer shows it now.
    apply_upscale_(rec->project, rec->asset, ev.job);
    break;
  }
  case engine::JobEventKind::Finished: {
    drop_unmade_batch_(ev.job);
    auto rec = _jobs.get(ev.job);
    if (withdrawn_(ev.job)) {
      // Done before the cancel reached it: as far as anyone asked, it
      // was cancelled.
      finish_job_(ev.job, JobState::Cancelled, "");
      drop_unmade_scratch_(ev.job);
      post_("job.cancelled", ev.job);
      break;
    }
    finish_job_(ev.job, JobState::Finished, rec ? rec->message : "");
    Json d = Json::object();
    if (rec) {
      d = {{"project", rec->project}, {"asset", rec->asset}};
      // Every asset it made, its own first.
      if (!rec->companions.empty()) {
        // Those made: a batch's stopped pictures are gone.
        project::Project* p = project(rec->project);
        Json all = Json::array();
        auto made = [&](AssetId id) { return p && p->asset(id).ok(); };
        if (made(rec->asset)) {
          all.push_back(rec->asset.str());
        }
        for (const auto& c : rec->companions) {
          if (made(c.second)) {
            all.push_back(c.second.str());
          }
        }
        d["assets"] = std::move(all);
      }
    }
    post_("job.finished", ev.job, d);
    break;
  }
  case engine::JobEventKind::Failed: {
    finish_job_(ev.job, JobState::Failed, ev.text);
    if (auto rec = _jobs.get(ev.job)) {
      std::lock_guard lk(_upscale_mu);
      _upscale_targets.erase(rec->asset);
    }
    drop_unmade_scratch_(ev.job);
    Json d = {{"code", to_str(ev.error)}, {"message", ev.text}};
    // Worded for the person where it says how (a fleet member's refusal).
    if (const auto key = jget<std::string>(ev.data, "key", "");
        !key.empty()) {
      d["key"] = key;
      d["args"] = jget(ev.data, "args", Json::object());
    }
    // Refused for memory: what vpipe asked for and had, and what to
    // change in the request.
    if (const Json m = jget(ev.data, "memory", Json());
        ev.error == Code::OutOfMemory && m.is_object()) {
      auto rec = _jobs.get(ev.job);
      d.update(out_of_memory_report(m, rec ? &rec->recipe : nullptr));
    }
    post_("job.failed", ev.job, d);
    break;
  }
  case engine::JobEventKind::Cancelled:
    finish_job_(ev.job, JobState::Cancelled, "");
    if (auto rec = _jobs.get(ev.job)) {
      std::lock_guard lk(_upscale_mu);
      _upscale_targets.erase(rec->asset);
    }
    drop_unmade_scratch_(ev.job);
    post_("job.cancelled", ev.job);
    break;
  case engine::JobEventKind::Text:
    break;
  }
}

namespace {

// A still the app and the history read as it is: no development, no
// decoder of Valtz's own in between.
bool
plain_still(std::string_view ext)
{
  std::string e(ext);
  std::ranges::transform(e, e.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return e == "png" || e == "jpg" || e == "jpeg" || e == "tif" ||
         e == "tiff" || e == "heic" || e == "webp";
}

}

void
Controller::record_history_(project::Project& p, const JobRecord& rec,
                            const project::AssetVersion& made)
{
  const auto op = rec.recipe.op;
  const bool clip = op == engine::kOpGenerateVideo;
  // A song or speech: a sound made, a state as a song is.
  const bool song = op == engine::kOpGenerateAudio ||
                    op == engine::kOpGenerateSpeech;
  if (op != engine::kOpGenerateImage && op != engine::kOpEditImage &&
      !clip && !song) {
    return;
  }
  auto known = p.history();
  if (!known.ok()) {
    VALTZ_LOG_WARN("history", "not read: {}", known.error().message);
    return;
  }
  auto seen = [&](const ContentHash& h) {
    return std::ranges::any_of(*known, [&](const auto& e) {
      return e.picture.hash == h;
    });
  };
  auto name_of = [&](AssetId id) {
    auto a = p.asset(id);
    return a.ok() ? a->name : std::string();
  };
  std::vector<project::HistoryEntry> add;

  // The base, as the model got it: the file it was given, adjusted and
  // cropped as the recipe says -- what Start sent, whatever has been
  // done to the asset since. A plain file of the asset is that file. A
  // clip's is the picture it opens on.
  auto base = std::ranges::find(rec.inputs,
                                std::string(clip ? "first" : "base"),
                                &project::ResolvedInput::role);
  if (op != engine::kOpGenerateImage && !song &&
      base != rec.inputs.end()) {
    auto bv = p.version(base->asset, base->version);
    auto path = p.media_path(base->asset, base->version);
    const auto adj = media::adjustments_from_json(
        jget(rec.recipe.params, "base_adjust", Json::object()));
    const auto crop = media::crop_from_json(
        jget(rec.recipe.params, "base_crop", Json::object()));
    if (bv.ok() && path.ok()) {
      project::HistoryEntry e;
      e.id = HistoryId::make();
      e.created_ms = rec.created_ms;
      e.role = "base";
      e.asset = base->asset;
      e.version = base->version;
      e.label = name_of(base->asset);
      if (!rec.rendered_base.empty() && adj.identity() &&
          crop.identity()) {
        // Rendered for the job (a look of its own): that picture.
        e.picture = rec.rendered_base;
        e.rendered = true;
        if (auto sz = media::oriented_size(
                p.blobs().path_of(rec.rendered_base));
            sz.ok()) {
          e.width = sz->width;
          e.height = sz->height;
        }
      } else if (adj.identity() && crop.identity() && !bv->blob.empty() &&
                 plain_still(bv->blob.ext)) {
        e.picture = bv->blob;
        e.width = bv->info.frame.width;
        e.height = bv->info.frame.height;
      } else {
        // Adjusted, cropped, a camera RAW, a linked original: drawn as
        // the model got it, into a picture of the project's own.
        const auto tmp = p.blobs().make_tmp_path("png");
        media::LayerPicture pic;
        pic.file = *path;
        pic.adjust = adj;
        pic.crop = crop;
        auto st = media::flatten_layers({pic}, tmp);
        auto blob = st.ok() ? p.blobs().adopt_file(tmp, "png")
                            : Result<project::BlobRef>(st.error());
        if (blob.ok()) {
          e.picture = *blob;
          e.rendered = true;
          if (auto sz = media::oriented_size(p.blobs().path_of(*blob));
              sz.ok()) {
            e.width = sz->width;
            e.height = sz->height;
          }
        } else {
          std::error_code ec;
          fs::remove(tmp, ec);
          VALTZ_LOG_WARN("history", "base not kept: {}",
                         blob.error().message);
        }
      }
      if (!e.picture.empty() && !seen(e.picture.hash)) {
        add.push_back(std::move(e));
      }
    }
  }

  // The result, as it was made.
  if (!made.blob.empty() && !seen(made.blob.hash)) {
    project::HistoryEntry e;
    e.id = HistoryId::make();
    e.created_ms = made.created_ms;
    e.role = "result";
    e.picture = made.blob;
    e.width = made.info.frame.width;
    e.height = made.info.frame.height;
    e.asset = rec.asset;
    e.version = made.number;
    e.label = name_of(rec.asset);
    if (clip) {
      // Its picture's frames (a soundtrack may run longer).
      e.kind = "video";
      e.frames = std::max<std::int64_t>(made.info.frame_count, 1);
      const auto& r = made.info.frame_rate;
      e.seconds = r.num > 0
          ? static_cast<double>(e.frames) * r.den / r.num
          : made.info.duration.seconds();
    } else if (song) {
      // A sound: no picture, its length.
      e.kind = "audio";
      e.width = e.height = 0;
      e.seconds = made.info.duration.seconds();
    }
    add.push_back(std::move(e));
  }
  for (auto& e : add) {
    e.generation = rec.asset;
    e.generation_version = made.number;
    if (auto st = p.add_history(e); !st.ok()) {
      VALTZ_LOG_WARN("history", "not kept: {}", st.error().message);
      return;
    }
  }
  if (!add.empty()) {
    post_("history.changed", rec.id, {{"project", rec.project}});
  }
}

Result<std::vector<Controller::HistoryState>>
Controller::history(ProjectId pid)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(auto entries, p->history());
  std::vector<HistoryState> out;
  out.reserve(entries.size());
  for (auto& e : entries) {
    auto file = p->blobs().path_of(e.picture);
    out.push_back({std::move(e), std::move(file)});
  }
  return out;
}

fs::path
page_path(const fs::path& destination, std::int64_t page,
          std::int64_t pages)
{
  const int width = static_cast<int>(std::to_string(pages).size());
  const std::string n = std::to_string(page + 1);
  const std::string num =
      std::string(std::max<int>(0, width - static_cast<int>(n.size())),
                  '0') + n;
  return destination.parent_path() /
         std::format("{}-{}{}", destination.stem().string(), num,
                     destination.extension().string());
}

Status
Controller::save_refmod(ProjectId pid, AssetId id, const fs::path& to)
{
  project::Project* p = project(pid);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(id));
  if (a.kind != project::AssetKind::RefMod) {
    return make_error(Code::InvalidArgument,
                      std::format("{} is not a RefMod", a.name));
  }
  VALTZ_ASSIGN(fs::path from, p->media_path(id));
  std::error_code ec;
  fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
  if (ec) {
    return make_error(Code::Io, std::format("{}: {}", to.string(),
                                            ec.message()));
  }
  return ok_status();
}

Result<JobId>
Controller::export_asset(ExportRequest req)
{
  project::Project* p = project(req.project);
  if (!p) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  const engine::ExportFormat* f = engine::export_format(req.format);
  if (!f) {
    return make_error(Code::InvalidArgument, msg::kExportFormatUnknown,
                      {{"format", req.format}});
  }
  VALTZ_ASSIGN(project::Asset a, p->asset(req.asset));
  const bool video = a.kind == project::AssetKind::Video;
  const bool sound = a.kind == project::AssetKind::Audio;
  if (video != f->video || sound != f->sound) {
    // What the format is for, said of the format.
    return make_error(Code::InvalidArgument,
                      f->sound   ? msg::kExportNeedsSound
                      : f->video ? msg::kExportNeedsVideo
                                 : msg::kExportNeedsPicture,
                      {{"format", req.format}});
  }
  if (req.destination.empty()) {
    return make_error(Code::InvalidArgument, msg::kExportNotSaved,
                      {{"path", ""}});
  }
  if (!_engine->supports(engine::kOpExportMedia)) {
    return make_error(Code::Unsupported, msg::kEngineCannotRun,
                      {{"operation", std::string(engine::kOpExportMedia)}});
  }
  engine::JobSpec spec;
  spec.id = JobId::make();
  spec.op = std::string(engine::kOpExportMedia);
  spec.params = {{"format", req.format}};
  spec.output_dir = p->blobs().tmp_dir();
  if (req.quality > 0) {
    spec.params["quality"] = std::clamp(req.quality, 1, 100);
  }
  if (!req.video.empty()) {
    if (!f->video) {
      return make_error(Code::InvalidArgument, msg::kExportEncodingInvalid,
                        {{"format", req.format},
                         {"why", "it is not a movie"}});
    }
    if (auto why = engine::video_encoding_problem(req.video, req.format);
        !why.empty()) {
      return make_error(Code::InvalidArgument, msg::kExportEncodingInvalid,
                        {{"format", req.format}, {"why", why}});
    }
    spec.params["video"] = engine::to_json(req.video);
  }
  const bool drawn = a.cls == project::AssetClass::Still ||
                     a.cls == project::AssetClass::Composition ||
                     a.cls == project::AssetClass::Markup;
  auto source = [&](const fs::path& file) -> Status {
    VALTZ_ASSIGN(media::MediaInfo info, media::probe_file(file));
    VALTZ_ASSIGN(ContentHash h, hash_file(file));
    spec.inputs.push_back({"source", file, h, info});
    return ok_status();
  };
  // The PROJECT exported: in its output (DESIGN §6b) -- its colour, its
  // sound's channels and rate. Any other asset as it is.
  std::optional<project::OutputSettings> output;
  // A movie's frame, as it is written: an H.264 level too small for it
  // has VideoToolbox refuse every frame (engine::h264_level_problem) --
  // refused here, before anything is drawn or mixed.
  auto level_holds = [&](std::int64_t w, std::int64_t h) -> Status {
    if (!video || req.format != "h264") {
      return ok_status();
    }
    if (auto why = engine::h264_level_problem(req.video.level, w, h);
        !why.empty()) {
      return make_error(Code::InvalidArgument, msg::kExportEncodingInvalid,
                        {{"format", req.format}, {"why", why}});
    }
    return ok_status();
  };
  if (project_composition(req.project) == req.asset) {
    VALTZ_ASSIGN(project::OutputSettings o, p->output());
    output = o;
  }
  int made = 0;
  auto as_output_sound = [&](const fs::path& mix) -> Result<fs::path> {
    if (!output || (output->channels == 2 &&
                    output->sample_rate == media::kMixRate)) {
      return mix;
    }
    const fs::path out = p->blobs().tmp_dir() /
        std::format("{}-sound-{}.wav", spec.id.str(), made++);
    VALTZ_TRY(media::convert_sound(mix, out, output->channels,
                                   output->sample_rate));
    return out;
  };
  auto as_output_picture = [&](const fs::path& pic) -> Result<fs::path> {
    // OpenEXR keeps the light itself (scene-linear): no display space.
    const auto c = output ? media::output_color(output->color)
                          : std::nullopt;
    if (!c || req.format == "exr") {
      return pic;
    }
    const fs::path out = p->blobs().tmp_dir() /
        std::format("{}-picture-{}.png", spec.id.str(), made++);
    VALTZ_TRY(media::convert_picture(pic, out, *c));
    return out;
  };
  if (req.format == "pdf") {
    // A still as a PDF: its pages in one file, its vectors kept -- drawn
    // in the export lane (media::write_pdf) from the files it reads.
    VALTZ_ASSIGN(media::PdfDocument doc,
                 pdf_document(req.project, req.asset));
    for (const auto& file : media::files_of(doc)) {
      VALTZ_ASSIGN(ContentHash h, hash_file(file));
      spec.inputs.push_back({"file", file, h, {}});
    }
    spec.params["pdf"] = media::to_json(doc);
  } else if (!drawn) {
    // A flat or generated asset: its file, as it is (a turned clip drawn
    // upright on its way: the graph's).
    VALTZ_ASSIGN(fs::path path, p->media_path(req.asset));
    VALTZ_ASSIGN(project::AssetVersion v, p->version(req.asset));
    // Its upright size (a turned clip's recorded so).
    VALTZ_TRY(level_holds(v.info.frame.width, v.info.frame.height));
    spec.inputs.push_back({"source", path, v.content, v.info});
    VALTZ_TRY(upright_input_(req.project, spec.inputs.back(), false));
  } else if (a.cls == project::AssetClass::Still && a.pages > 1) {
    // A still's PAGES: each one's rendering, a file a page.
    for (std::int64_t i = 0; i < a.pages; ++i) {
      VALTZ_ASSIGN(fs::path drawn_page,
                   rendered_page_(req.project, req.asset, i, 0));
      VALTZ_ASSIGN(fs::path file, as_output_picture(drawn_page));
      VALTZ_TRY(source(file));
      spec.inputs.back().role = "page";
    }
    spec.params["pages"] = a.pages;
  } else if (!video) {
    // A still, a markup, a timeline of sound: its rendering (cached),
    // written as the format says.
    VALTZ_ASSIGN(fs::path drawn_file,
                 rendered_(req.project, req.asset, 0, 0));
    fs::path file = drawn_file;
    if (sound) {
      VALTZ_ASSIGN(file, as_output_sound(drawn_file));
    } else {
      VALTZ_ASSIGN(file, as_output_picture(drawn_file));
    }
    VALTZ_TRY(source(file));
  } else {
    // A timeline with a frame: drawn by Valtz frame by frame into the
    // engine's writer, its mix joined after.
    VALTZ_ASSIGN(media::MovieStack stack,
                 movie_stack(req.project, req.asset, /*for_job=*/true));
    VALTZ_ASSIGN(std::int64_t n, length_of_(req.project, req.asset, 0));
    VALTZ_ASSIGN(media::PixelSize size, shown_size_(*p, req.asset, 0, 0));
    VALTZ_TRY(level_holds(size.width, size.height));
    stack.frames = n;
    spec.params["stack"] = media::to_json(stack);
    spec.params["composition"] = true;
    spec.params["frames"] = n;
    spec.params["width"] = size.width;
    spec.params["height"] = size.height;
    if (output) {
      spec.params["color"] = output->color;
    }
    VALTZ_ASSIGN(fs::path mixed, mixed_(req.project, req.asset, 0));
    fs::path mix = mixed;
    if (!mix.empty()) {
      VALTZ_ASSIGN(mix, as_output_sound(mixed));
      VALTZ_ASSIGN(media::MediaInfo info, media::probe_file(mix));
      VALTZ_ASSIGN(ContentHash h, hash_file(mix));
      spec.inputs.push_back({"sound", mix, h, info});
    }
  }

  // Its clock: a long clip's export says how long it has left (its
  // frames' pace; no prior).
  {
    std::lock_guard lk(_timing_mu);
    _timing.insert_or_assign(spec.id, JobTiming(steady_seconds(), Json(),
                                                0, 1));
  }

  // Who made it, for the writer's name it is stamped with: the one model
  // its pixels were made with, else none (made_with) -- and, asked, what
  // the one generation it shows was made from (made_from).
  spec.params["made_with"] = made_with(req.project, req.asset);
  if (req.prompt_and_seed) {
    if (auto m = made_from(req.project, req.asset)) {
      Json j = {{"prompt", m->prompt}};
      if (m->seed) {
        j["seed"] = *m->seed;
      }
      spec.params["made_from"] = std::move(j);
    }
  }

  JobRecord rec;
  rec.id = spec.id;
  rec.op = spec.op;
  rec.purpose = "export";
  rec.title = a.name;
  rec.project = req.project;
  rec.asset = req.asset;
  rec.destination = req.destination.string();
  rec.created_ms = project::now_ms();
  _jobs.add(rec);
  post_("job.queued", rec.id, {{"title", rec.title}, {"op", rec.op},
                               {"purpose", rec.purpose},
                               {"project", req.project},
                               {"asset", req.asset}});
  VALTZ_TRY(_engine->submit(std::move(spec),
                            [this](const engine::JobEvent& ev) {
    on_export_event_(ev);
  }));
  return rec.id;
}

void
Controller::on_export_event_(const engine::JobEvent& ev)
{
  switch (ev.kind) {
  case engine::JobEventKind::Output: {
    // The engine wrote into the project's scratch; the file moves to
    // where it was asked to go (copied, when that is another volume).
    auto rec = _jobs.get(ev.job);
    if (!rec) { break; }
    // A still's page: beside the destination, numbered.
    const auto page = jget<std::int64_t>(ev.data, "page", -1);
    const fs::path dst =
        page >= 0 ? page_path(rec->destination, page,
                              jget<std::int64_t>(ev.data, "pages", 1))
                  : fs::path(rec->destination);
    std::error_code ec;
    if (dst.has_parent_path()) {
      fs::create_directories(dst.parent_path(), ec);
    }
    fs::remove(dst, ec);
    fs::rename(ev.output, dst, ec);
    if (ec) {
      ec.clear();
      fs::copy_file(ev.output, dst, fs::copy_options::overwrite_existing,
                    ec);
      std::error_code ignore;
      fs::remove(ev.output, ignore);
    }
    _jobs.update(ev.job, [&](JobRecord& r) {
      // A page not saved is an empty one: the export failed.
      r.outputs.push_back(ec ? std::string() : dst.string());
      if (page < 0) {
        r.message = ec ? std::string() : dst.string();
      } else if (!ec && r.message.empty()) {
        r.message = dst.string();
      }
    });
    if (ec) {
      VALTZ_LOG_ERROR("export", "could not save {}: {}", dst.string(),
                      ec.message());
    }
    break;
  }
  case engine::JobEventKind::Finished: {
    auto rec = _jobs.get(ev.job);
    if (!rec || rec->message.empty() ||
        std::ranges::any_of(rec->outputs, &std::string::empty)) {
      // Finished, but the file did not reach its destination.
      const std::string where = rec ? rec->destination : std::string();
      finish_job_(ev.job, JobState::Failed, "not saved");
      Json d = message_fields(msg::kExportNotSaved, {{"path", where}});
      d["code"] = "io";
      post_("job.failed", ev.job, d);
      break;
    }
    finish_job_(ev.job, JobState::Finished, rec->message);
    Json d = {{"project", rec->project}, {"asset", rec->asset},
              {"path", rec->message}};
    if (rec->outputs.size() > 1) {
      d["paths"] = rec->outputs;  // a still's pages, in order
    }
    post_("job.finished", ev.job, d);
    break;
  }
  default:
    // Started, progress, failures: as for any build.
    on_build_event_(ev);
    break;
  }
}

Status
Controller::cancel(JobId id, std::string_view by)
{
  VALTZ_LOG_INFO("controller", "{}: stop asked by {}", id.str(), by);
  // A program being drawn (procedural.cc): its renderer killed.
  {
    std::lock_guard lk(_procedural_stops_mu);
    if (auto it = _procedural_stops.find(id);
        it != _procedural_stops.end()) {
      it->second->store(true);
      return ok_status();
    }
  }
  // Its weights being pushed to a member (DESIGN §11d): stopped there.
  {
    std::lock_guard lk(_weights_mu);
    if (auto it = _weight_stops.find(id); it != _weight_stops.end()) {
      it->second->store(true);
      return ok_status();
    }
  }
  // A folder being moved: it stops copying, the move undone.
  {
    std::lock_guard lk(_paths_mu);
    if (!id.is_nil() && id == _moving) {
      _moving_stop = true;
      return ok_status();
    }
  }
  // Waiting for a download: it waits no more.
  std::optional<Waiting> w;
  bool held = false;
  {
    std::lock_guard lk(_downloads_mu);
    if (auto it = _waiting.find(id); it != _waiting.end()) {
      w = std::move(it->second);
      _waiting.erase(it);
    }
    held = _held.erase(id) > 0;
  }
  // Held for an input being made: nothing was sent.
  if (held) {
    engine::JobEvent ev;
    ev.job = id;
    ev.kind = engine::JobEventKind::Cancelled;
    on_build_event_(ev);
    return ok_status();
  }
  if (w) {
    engine::JobEvent ev;
    ev.job = id;
    ev.kind = engine::JobEventKind::Cancelled;
    w->sink(ev);
    return ok_status();
  }
  // Split with the paired member (split.cc): both halves stopped -- or,
  // the member's not begun, the clip at once.
  std::shared_ptr<Split> split;
  {
    std::lock_guard lk(_splits_mu);
    if (auto it = _splits.find(id); it != _splits.end()) {
      split = it->second;
    }
  }
  if (split) {
    std::unique_lock lk(split->mu);
    split->cancelled = true;
    const bool started = split->started;
    const bool ended = split->ended;
    if (!started) {
      split->ended = true;
    }
    lk.unlock();
    // Its own weights on their way to the member: stopped.
    cancel_weights_(id);
    if (_fleet) {
      _fleet->cancel(id);
    }
    if (started) {
      return _engine->cancel(id);
    }
    if (!ended) {
      {
        std::lock_guard g(_splits_mu);
        _splits.erase(id);
      }
      engine::JobEvent ev;
      ev.job = id;
      ev.kind = engine::JobEventKind::Cancelled;
      split->sink(ev);
    }
    return ok_status();
  }
  // Sent to a fleet member: told to stop there.
  if (auto r = _jobs.get(id); r && !r->runner.empty() && _fleet) {
    _fleet->cancel(id);
    return ok_status();
  }
  return _engine->cancel(id);
}

// ---- the fleet (fleet/fleet.h, DESIGN §11) ------------------------------


namespace {

// The engine ops that hold the machine while they run: a Mac running
// one is busy.
bool
holds_engine(std::string_view op)
{
  return op == engine::kOpGenerateImage || op == engine::kOpEditImage ||
         op == engine::kOpGenerateVideo || op == engine::kOpGenerateAudio ||
         op == engine::kOpGenerateSpeech || op == engine::kOpUpscaleVideo ||
         op == engine::kOpUpscaleImage || op == engine::kOpChat ||
         op == engine::kOpTranscribeAudio || op == engine::kOpExportMedia ||
         op == engine::kOpQuantizeModel || op == engine::kOpSummarizeVideo ||
         op == engine::kOpSeparateAudio || op == engine::kOpTrainLora;
}

// A member's refusal, worded for the person.
const Message&
refusal(std::string_view why)
{
  return why == "busy"                               ? msg::kFleetBusy
         : why == "schedule" || why == "not-accepting" ? msg::kFleetNotTaking
         : why == "cannot-run"                       ? msg::kFleetCannotRun
         : why == "no-room"                          ? msg::kFleetNoRoom
         : why == "lost" || why == "left" || why == "stopped"
             ? msg::kFleetLost
             : msg::kFleetDeclined;
}

}  // namespace

bool
Controller::busy_here_(JobId except) const
{
  for (const auto& j : _jobs.list()) {
    // (One waiting for a download holds nothing yet.)
    // A background chat (DESIGN §9c: the micro agent's; an intent read
    // as words are typed) is seconds on the lane: a clip asked behind it
    // waits that long, no more -- not reason to send it away or make it
    // whole. A held build's release came behind the micro agent's naming
    // chat and was sent whole to the paired Mac (reported, 2026-11-15).
    if (j.purpose == "micro" || j.purpose == "intent") {
      continue;
    }
    if ((j.state == JobState::Queued || j.state == JobState::Running) &&
        j.runner.empty() && holds_engine(j.op) && !waiting_(j.id) &&
        j.id != except) {
      return true;
    }
  }
  return false;
}

void
Controller::note_run_on_(AssetId aid, const std::string& run_on)
{
  if (run_on.empty()) {
    return;
  }
  std::lock_guard lk(_run_on_mu);
  _run_on[aid] = run_on;
}

std::string
Controller::take_run_on_(AssetId aid)
{
  std::lock_guard lk(_run_on_mu);
  auto it = _run_on.find(aid);
  if (it == _run_on.end()) {
    return {};
  }
  std::string out = std::move(it->second);
  _run_on.erase(it);
  return out;
}

std::vector<Json>
Controller::fleet_candidates_(const std::string& op,
                              const std::vector<std::string>& models,
                              bool here, std::uint64_t weights,
                              JobId except, const std::string& only) const
{
  std::vector<Json> out;
  if (!_fleet) {
    return out;
  }
  // A dev knob: as if this Mac were busy, to send what it could run.
  static const bool prefer = [] {
    const char* e = std::getenv("VALTZ_FLEET_PREFER");
    return e != nullptr && std::string_view(e) == "remote";
  }();
  // Its offload policy (fleet::Config): never sent; sent when this Mac
  // cannot run it or is busy (local first); else a member first.
  const std::string policy =
      offload_policy_(op, models.empty() ? "" : models.front());
  // (one member asked for by name: whatever the policy says)
  if (only.empty() && policy == fleet::kOffloadNever) {
    return out;
  }
  if (only.empty() && policy == fleet::kOffloadLocalFirst && here &&
      !busy_here_(except) && !prefer) {
    return out;
  }
  const auto* m = models.empty() ? nullptr : _catalog.find(models.front());
  for (auto& member : _fleet->members()) {
    // (by its id, or the name it goes by)
    if (!only.empty() && jget<std::string>(member, "id", "") != only &&
        jget<std::string>(member, "name", "") != only) {
      continue;
    }
    const Json self = jget(member, "self", Json::object());
    if (!jget(self, "accepting", false) || jget(self, "busy", false) ||
        jget(self, "serving", false) ||
        !listed(jget(self, "ops", Json()), op)) {
      continue;
    }
    if (op == engine::kOpChat || op == engine::kOpAgentTurn) {
      if (jget<std::string>(self, "assistant", "").empty()) {
        continue;
      }
    } else if (!std::ranges::all_of(models, [&](const std::string& id) {
                 return listed(jget(self, "installed", Json()), id);
               })) {
      continue;
    }
    const Json machine = jget(self, "machine", Json::object());
    if (m && jget(machine, "ram_gb", 0u) < m->min_ram_gb) {
      continue;
    }
    // The job's own weights sent with it: a member that takes them, with
    // the disk for them and some to spare.
    if (weights > 0 &&
        (!jget(self, "takes_weights", false) ||
         jget<std::uint64_t>(self, "free_bytes", 0) <
             weights + weights / 10 + (2ull << 30))) {
      continue;
    }
    out.push_back(std::move(member));
  }
  // The roomiest first.
  std::ranges::stable_sort(out, [](const Json& a, const Json& b) {
    auto ram = [](const Json& x) {
      return jget(jget(jget(x, "self", Json::object()), "machine",
                       Json::object()),
                  "ram_gb", 0);
    };
    return ram(a) > ram(b);
  });
  return out;
}

std::string
Controller::offload_policy_(std::string_view op, std::string_view model) const
{
  if (!_fleet) {
    return fleet::kOffloadLocalFirst;
  }
  const fleet::Config c = _fleet->config();
  return c.joined() ? c.offload(op, model) : fleet::kOffloadLocalFirst;
}

Status
Controller::run_remote_(std::vector<Json> members, fleet::Offer offer,
                        fs::path out_dir,
                        std::optional<engine::JobSpec> local,
                        engine::JobSink sink)
{
  if (members.empty()) {
    if (!local) {
      return make_error(Code::Unsupported, msg::kEngineCannotRun,
                        {{"operation", offer.op}});
    }
    VALTZ_LOG_INFO("fleet", "{}: here after all", offer.title);
    _jobs.update(offer.id, [](JobRecord& r) {
      r.runner.clear();
      r.runner_name.clear();
      r.runner_engine.clear();
    });
    post_("job.runner", offer.id, {{"runner", "local"}});
    return _engine->submit(std::move(*local), std::move(sink));
  }
  // Its inputs go by content: each named by its hash.
  for (auto& in : offer.inputs) {
    if (in.hash.is_zero()) {
      VALTZ_ASSIGN(in.hash, hash_file(in.path));
    }
  }
  const Json m = members.front();
  members.erase(members.begin());
  const auto id = jget<std::string>(m, "id", "");
  const auto name = jget<std::string>(m, "name", "");
  const auto engine_desc = jget<std::string>(
      jget(m, "self", Json::object()), "engine", "");
  _jobs.update(offer.id, [&](JobRecord& r) {
    r.runner = id;
    r.runner_name = name;
    r.runner_engine = engine_desc;
  });
  post_("job.runner", offer.id, {{"runner", name}});
  // Its own weights (DESIGN §11d) pushed to the member first -- the job
  // offered once they are there; no room there, or no way: the next
  // member, or here.
  if (offer.params.contains("weights_from") &&
      jget<std::string>(offer.params["weights_from"], "pushed_to", "") !=
          id) {
    auto rest = std::make_shared<std::vector<Json>>(std::move(members));
    auto keep = std::make_shared<std::optional<engine::JobSpec>>(
        std::move(local));
    auto after = [this, m, offer, out_dir, rest, keep, sink, id,
                  name](Status st) mutable {
      if (st.ok()) {
        offer.params["weights_from"]["pushed_to"] = id;
        std::vector<Json> again = {m};
        again.insert(again.end(), rest->begin(), rest->end());
        if (Status r = run_remote_(std::move(again), offer, out_dir,
                                   std::move(*keep), sink);
            !r.ok()) {
          engine::JobEvent e;
          e.job = offer.id;
          e.kind = engine::JobEventKind::Failed;
          e.error = r.error().code;
          e.text = r.error().message;
          sink(e);
        }
        return;
      }
      engine::JobEvent e;
      e.job = offer.id;
      if (st.error().code == Code::Cancelled || withdrawn_(offer.id)) {
        e.kind = engine::JobEventKind::Cancelled;
        sink(e);
        return;
      }
      VALTZ_LOG_INFO("fleet", "{}: its weights not sent to {}: {}",
                     offer.title, name, st.error().message);
      if (!rest->empty() || keep->has_value()) {
        if (run_remote_(std::move(*rest), offer, out_dir, std::move(*keep),
                        sink)
                .ok()) {
          return;
        }
      }
      const Message& said = st.error().code == Code::Busy
                                ? msg::kFleetNoRoom
                                : msg::kFleetDeclined;
      const MessageArgs args = {{"member", name}};
      e.kind = engine::JobEventKind::Failed;
      e.error = st.error().code;
      e.text = render_message(said.english, args);
      e.data = message_fields(said, args);
      sink(e);
    };
    if (Status st = push_weights_(m, offer, after, sink); !st.ok()) {
      after(st);
    }
    return ok_status();
  }
  VALTZ_LOG_INFO("fleet", "{}: sent to {}", offer.title, name);
  auto started = std::make_shared<std::atomic<bool>>(false);
  auto rest = std::make_shared<std::vector<Json>>(std::move(members));
  auto keep = std::make_shared<std::optional<engine::JobSpec>>(
      std::move(local));
  const fleet::Offer again = offer;
  return _fleet->submit(
      id, offer, out_dir,
      [this, started, rest, keep, again, out_dir, sink,
       name](const engine::JobEvent& ev) {
        if (ev.kind == engine::JobEventKind::Started) {
          started->store(true);
        }
        const auto why = jget<std::string>(ev.data, "fleet", "");
        // REFUSED FOR MEMORY there (its plan does not fit that Mac: vpipe
        // refuses before anything is made, or at its first frame): the
        // member would not take it either -- it began, and wrote nothing.
        const bool no_room = ev.kind == engine::JobEventKind::Failed &&
                             ev.error == Code::OutOfMemory;
        if (ev.kind != engine::JobEventKind::Failed ||
            (why.empty() && !no_room)) {
          sink(ev);
          return;
        }
        // Declined, gone before it began, or no room there: the next
        // member, or back in this Mac's queue -- the person told.
        if ((!started->load() || no_room) && !withdrawn_(ev.job) &&
            (!rest->empty() || keep->has_value())) {
          VALTZ_LOG_INFO("fleet", "{}: {} ({})", again.title, ev.text,
                         no_room ? std::string("no memory there") : why);
          if (no_room) {
            const MessageArgs args = {{"member", name}};
            post_("job.runner", ev.job,
                  {{"returned", message_fields(msg::kFleetNoMemory, args)}});
          }
          if (run_remote_(std::move(*rest), again, out_dir,
                          std::move(*keep), sink)
                  .ok()) {
            return;
          }
        }
        if (no_room) {
          sink(ev);    // its own words: what did not fit there
          return;
        }
        // Worded for the person: who, and why.
        engine::JobEvent e = ev;
        const Message& said = refusal(why);
        const MessageArgs args = {{"member", name}};
        e.text = render_message(said.english, args);
        e.data.update(message_fields(said, args));
        sink(e);
      });
}

Json
Controller::fleet_self_() const
{
  const bool up = _engine && _engine->available();
  // What this Mac shares: a task or a model withheld is not said to be
  // here, so a member never offers it (and one that does is declined).
  const fleet::Config fc = _fleet ? _fleet->config() : fleet::Config{};
  Json ops = Json::array();
  for (std::string_view op : kFleetTasks) {
    if (up && _engine->supports(op) && fc.shares(op, "")) {
      ops.push_back(std::string(op));
    }
  }
  Json installed = Json::array();
  Json runs = Json::array();
  Json shares = Json::array();
  Json shares_compressed = Json::object();
  Json compressed_in_use = Json::array();
  for (const auto& m : _catalog.models()) {
    const auto info = _store->info(m);
    // (A frame -- configs alone -- is no model to offer.)
    if (info.state != models::InstallState::Installed || info.frame ||
        fc.withheld_models.contains(m.id)) {
      continue;
    }
    installed.push_back(m.id);
    if (info.compressed_bits > 0) { compressed_in_use.push_back(m.id); }
    // Its own files to hand over: its original where it is here, and
    // its compressed copy (DESIGN §8b) -- in use or set aside -- apart;
    // not a quantized variant (made here from its source).
    // (Nor a frame whose parts are files elsewhere: no copy of it whole.)
    if (m.quantize_from.empty() && !info.frame_laid &&
        (info.compressed_bits == 0 ||
         (!info.other_dir.empty() && info.other_bits == 0))) {
      shares.push_back(m.id);
    }
    if (const int bits = std::max(info.compressed_bits, info.other_bits);
        m.quantize_from.empty() && bits > 0) {
      const bool in_use = info.compressed_bits > 0;
      const fs::path copy = in_use ? info.dir : info.other_dir;
      std::ifstream in(copy / models::ModelStore::kCompressedMarker);
      const Json mark = in ? Json::parse(in, nullptr, false) : Json();
      shares_compressed[m.id] = Json::array(
          {{{"bits", bits},
            {"bytes", in_use ? info.bytes : info.other_bytes},
            {"original_bytes",
             jget<std::uint64_t>(mark, "original_bytes", 0)}}});
    }
    for (const char* modality : {"image", "video", "audio"}) {
      for (const char* op : {"generate", "edit"}) {
        if (runs_here(m, modality, op) &&
            fc.shares(task_of(m, modality, op), m.id)) {
          runs.push_back(std::format("{}/{}/{}", modality, op, m.id));
        }
      }
    }
  }
  Json features = Json::array();
  const auto caps = up ? models::resolve_capabilities(
                             _catalog, *_store, _hw,
                             [this](models::Capability c) {
                               return engine_runs_(c);
                             },
                             [this](const models::ModelEntry& m,
                                    const models::ModelEntry& need) {
                               return part_found_(m, need);
                             })
                       : std::vector<models::CapabilityStatus>{};
  // A feature is the task it is done by: withheld, it is not offered.
  auto feature_task = [](models::Capability c) -> std::string_view {
    using models::Capability;
    switch (c) {
    case Capability::TextToImage: return engine::kOpGenerateImage;
    case Capability::ImageEdit: return engine::kOpEditImage;
    case Capability::TextToVideo:
    case Capability::ImageToVideo:
    case Capability::ReferenceToVideo: return engine::kOpGenerateVideo;
    case Capability::UpscaleImage: return engine::kOpUpscaleImage;
    case Capability::UpscaleVideo: return engine::kOpUpscaleVideo;
    case Capability::InterpolateVideo: return engine::kOpInterpolateVideo;
    case Capability::EstimateDepth: return engine::kOpEstimateDepth;
    case Capability::EstimatePose: return engine::kOpEstimatePose;
    case Capability::EstimateNormals: return engine::kOpExtractClay;
    case Capability::MakeMesh: return engine::kOpMakeMesh;
    case Capability::MakeGaussians: return engine::kOpMakeGaussians;
    case Capability::PromptEnhance:
    case Capability::Intent:
    case Capability::Caption:
    case Capability::MicroAgent: return engine::kOpChat;
    case Capability::TextToAudio: return engine::kOpGenerateAudio;
    case Capability::TextToSpeech: return engine::kOpGenerateSpeech;
    case Capability::Transcribe: return engine::kOpTranscribeAudio;
    case Capability::VideoSummary: return engine::kOpSummarizeVideo;
    case Capability::MakeRefMod: return engine::kOpMakeRefMod;
    default: return {};
    }
  };
  for (const auto& c : caps) {
    const auto task = feature_task(c.capability);
    // A separation runs here alone: a job's several outputs do not come
    // back from a member yet.
    if (c.capability == models::Capability::AudioSeparate ||
        c.capability == models::Capability::AudioSeparateLead) {
      continue;
    }
    if (c.availability == models::Availability::Ready &&
        (task.empty() || fc.shares(task, ""))) {
      features.push_back(models::to_str(c.capability));
    }
  }
  const auto* a = up ? assistant_model() : nullptr;
  const bool chat = a && fc.shares(engine::kOpChat, a->id) &&
                    _store->info(*a).state ==
                        models::InstallState::Installed;
  return {{"ops", ops},
          {"installed", installed},
          {"runs", runs},
          {"features", features},
          {"assistant", chat ? a->id : std::string()},
          // Its context as this Mac's memory gives it -- and its agent
          // model's, which serves a member's agent turns: a sender's
          // agent compacts its conversations to it (DESIGN §9b).
          {"assistant_context", chat ? helper_context_(*a) : 0},
          {"agent_context", [&] {
             const auto* m = up ? agent_model() : nullptr;
             return m && _store->info(*m).state ==
                             models::InstallState::Installed
                        ? helper_context_(*m)
                        : 0;
           }()},
          {"busy", busy_here_()},
          // Its Thunderbolt network, and whether a DiT may be split here
          // (DESIGN §11c): a member pairs and probes by them.
          {"thunderbolt", fleet::to_json(tb_state_())},
          {"splits", up && _engine->splits_dit()},
          {"splits_decode", up && _engine->splits_decode()},
          // Pictures pinned and a soundtrack held (vpipe's
          // minimax-h3-pins/1): a job with either goes only there.
          {"pins", up && _engine->pins_pictures()},
          // A second pass on any adapters (minimax-h3-second-pass/1).
          {"second_pass", up && _engine->second_passes()},
          {"split_families",
           up ? Json(_engine->split_families()) : Json::array()},
          // The models it runs from a compressed copy (DESIGN §8b): a
          // family whose split takes no pack (MAGI-2) is made whole.
          {"compressed_in_use", compressed_in_use},
          // Its MODEL SHARE (DESIGN §11d): the port, where it answers
          // without a cable, and the models it hands a member.
          {"share_port", _share ? _share->port() : 0},
          {"addresses", _share ? fleet::share_addresses() : Json::array()},
          {"shares", _share ? shares : Json::array()},
          // Its compressed copies, by model: [{"bits", "bytes",
          // "original_bytes"}] -- each served as "<id>@<bits>bit".
          {"shares_compressed",
           _share ? shares_compressed : Json::object()},
          // A job's own weights taken with it (DESIGN §11d), and the
          // room for them.
          {"takes_weights", _share != nullptr},
          // Its LENT MEMORY (DESIGN §11e): the port, and what it would
          // lend now -- a member's expert cache takes it as its far tier.
          {"far_port", _lender ? _lender->port() : 0},
          {"far_bytes", _lender && _fleet
                            ? fleet::lend_bytes_for(_fleet->config().lend)
                            : std::uint64_t(0)},
          {"free_bytes", [&] {
             std::error_code ec;
             const auto sp = fs::space(_fleet_files.empty()
                                           ? _paths.support
                                           : _fleet_files.parent_path(),
                                       ec);
             return ec ? std::uint64_t(0) : std::uint64_t(sp.available);
           }()},
          {"machine", {{"chip", _hw.chip},
                       {"ram_gb", _hw.ram_gb()},
                       {"gpu_cores", _hw.gpu_cores},
                       // An M5's matrix cores: a split's share counts a
                       // GPU before them at a quarter a core.
                       {"matrix_cores", _hw.gpu_matrix_cores}}},
          {"engine", engine_description()},
          {"version", VALTZ_VERSION}};
}

Status
Controller::fleet_serve_(const fleet::Offer& o, const std::string& from,
                         const fs::path& out_dir, engine::JobSink sink,
                         bool own_ok)
{
  // A member's agent session over: what this Mac kept for it let go.
  if (o.op == "agent-close") {
    if (_agent) {
      _agent->close_served(from, jget<std::string>(o.params, "context", ""));
    }
    engine::JobEvent done;
    done.job = o.id;
    done.kind = engine::JobEventKind::Finished;
    sink(done);
    return ok_status();
  }
  // One RANK of a LoRA trained split with the member that sent it
  // (DESIGN §11c): not a task this Mac offers the fleet, a pairing's.
  if (o.op == engine::kOpTrainLora) {
    return serve_train_rank_(o, from, std::move(sink));
  }
  const Json me = fleet_self_();
  if (!_engine || !_engine->available() || !_engine->supports(o.op) ||
      !listed(jget(me, "ops", Json()), o.op) ||
      (!o.model.empty() && !listed(jget(me, "installed", Json()), o.model))) {
    return make_error(Code::Unsupported, msg::kEngineCannotRun,
                      {{"operation", o.op}});
  }
  // Files of the sender's own are never sent, so never named: a path in
  // a job from elsewhere is refused.
  auto named = own_file_keys();
  for (const char* k : {"mtp_model", "draft_model", "vision_model",
                        "output"}) {
    named.emplace_back(k);
  }
  for (const auto& k : named) {
    // Its weights copied here first (serve_weights_): their paths here.
    const bool weight = k.ends_with("_file") || k.ends_with("_weights");
    if (own_ok && weight) {
      continue;
    }
    if (o.params.contains(k)) {
      return make_error(Code::InvalidArgument,
                        std::format("a fleet job names a file ({})", k));
    }
  }
  engine::JobSpec spec;
  if (o.op == engine::kOpChat) {
    VALTZ_ASSIGN(spec, chat_spec_(o.id, jget<std::string>(o.params, "text",
                                                          ""),
                                  o.inputs,
                                  jget(o.params, "max_new_tokens", 512)));
  } else if (o.op == engine::kOpAgentTurn) {
    VALTZ_ASSIGN(spec, _agent->served_turn(o, from, out_dir));
  } else {
    engine::ModelRef ref;
    Json helpers = Json::object();
    VALTZ_TRY(resolve_build_(o.model, o.params, ref, helpers));
    spec.id = o.id;
    spec.op = o.op;
    spec.model = std::move(ref);
    spec.params = o.params;
    spec.params.update(helpers);
    spec.inputs = o.inputs;
  }
  // One RANK of a clip split with the member that sent it (DESIGN §11c):
  // connecting from this Mac's end of the cable, its key made here from
  // the fleet's (it never crosses), its clip the sender's -- not sent
  // back.
  bool split_rank = false;
  bool split_keeps = false;
  Json split_links;
  if (Json tp = jget(o.params, "tensor_parallel", Json()); tp.is_object()) {
    const Json tpp = jget(tp, "params", Json::object());
    // A clip, or a picture of a DiT that splits (catalog
    // `tensor_parallel`: H3's, FLUX.3's).
    const auto* om = _catalog.find(o.model);
    const bool h3_picture =
        (o.op == engine::kOpGenerateImage ||
         o.op == engine::kOpEditImage) && om != nullptr &&
        jget(om->engine, "vpipe", Json::object())
            .contains("tensor_parallel");
    if ((o.op != engine::kOpGenerateVideo && !h3_picture) ||
        !_engine->splits_dit() ||
        jget(tp, "rank", 0) != 1 ||
        jget<std::string>(tpp, "role", "") != "listen") {
      return make_error(Code::Unsupported, msg::kSplitCannotHere);
    }
    // It listens on its end of each cable, on a port free there -- told
    // back as it starts, for the sender to connect to.
    std::vector<std::string> addresses;
    for (const auto& l : jget(tpp, "links", Json::array())) {
      const auto a = l.is_string() ? l.get<std::string>() : std::string();
      addresses.push_back(a.substr(0, a.rfind(':')));
    }
    const int port = fleet::free_tcp_port(addresses);
    if (port <= 0) {
      return make_error(Code::Unsupported, msg::kSplitCannotHere);
    }
    split_links = Json::array();
    for (const auto& a : addresses) {
      split_links.push_back(std::format("{}:{}", a, port));
    }
    tp["params"]["links"] = split_links;
    tp["params"]["key"] =
        fleet::split_key(_fleet->config().key, o.id.str());
    spec.params["tensor_parallel"] = std::move(tp);
    // Its denoise alone: the sender decodes the clip; no preview, no
    // latents kept here. Or, asked (`split_keeps`: this Mac the faster to
    // decode), the CLIP made here -- decoded, written, sent back as any
    // fleet job's -- the sender's rank denoising alone.
    split_keeps = jget(o.params, "split_keeps", false);
    spec.params.erase("split_keeps");
    if (!split_keeps) {
      spec.params["denoise_only"] = true;
    }
    spec.params["preview"] = false;
    spec.params.erase("keep_latents");
    split_rank = true;
  }
  spec.output_dir = out_dir;
  JobRecord rec;
  rec.id = o.id;
  rec.op = o.op;
  rec.purpose = "fleet";
  rec.title = o.title;
  rec.runner_name = from;
  rec.created_ms = project::now_ms();
  _jobs.add(rec);
  const Json about = {{"from", from}, {"title", o.title}, {"op", o.op},
                      {"model", o.model}, {"split", split_rank}};
  Json queued = about;
  queued["state"] = "queued";
  post_("fleet.serving", o.id, queued);
  return _engine->submit(
      std::move(spec),
      [this, sink, about, split_rank, split_keeps,
       split_links](const engine::JobEvent& ev) {
        // A split rank's clip stays here, deleted: the sender has its own
        // -- unless this rank makes it (split_keeps), sent back as ever.
        if (split_rank && !split_keeps &&
            ev.kind == engine::JobEventKind::Output) {
          std::error_code ec;
          fs::remove(ev.output, ec);
          return;
        }
        // ...and where it listens goes back as it starts.
        if (split_rank && ev.kind == engine::JobEventKind::Started) {
          engine::JobEvent e = ev;
          if (!e.data.is_object()) {
            e.data = Json::object();
          }
          e.data["split_links"] = split_links;
          Json d = about;
          d["state"] = "running";
          _jobs.update(ev.job, [](JobRecord& r) {
            r.state = JobState::Running;
          });
          post_("fleet.serving", ev.job, d);
          sink(e);
          return;
        }
        Json d = about;
        switch (ev.kind) {
        case engine::JobEventKind::Started:
          _jobs.update(ev.job, [](JobRecord& r) {
            r.state = JobState::Running;
          });
          d["state"] = "running";
          post_("fleet.serving", ev.job, d);
          break;
        case engine::JobEventKind::Progress:
          _jobs.update(ev.job, [&](JobRecord& r) {
            r.progress = std::max(0.0f, ev.progress);
          });
          d["state"] = "running";
          d["progress"] = ev.progress;
          d["phase"] = ev.data;
          post_("fleet.progress", ev.job, d);
          break;
        case engine::JobEventKind::Finished:
        case engine::JobEventKind::Failed:
        case engine::JobEventKind::Cancelled:
          finish_job_(ev.job,
                      ev.kind == engine::JobEventKind::Finished
                          ? JobState::Finished
                      : ev.kind == engine::JobEventKind::Failed
                          ? JobState::Failed
                          : JobState::Cancelled,
                      ev.text);
          d["state"] = engine::to_str(ev.kind);
          d["message"] = ev.text;
          post_("fleet.serving", ev.job, d);
          break;
        default:
          break;
        }
        sink(ev);
      });
}

Json
Controller::fleet_status() const
{
  if (!_fleet) {
    return {{"enabled", false}};
  }
  Json s = _fleet->status();
  s["enabled"] = true;
  s["self"] = fleet_self_();
  // The tasks, each with the models a job of it names: what the offload
  // policies and the sharing are set for.
  const bool up = _engine && _engine->available();
  Json tasks = Json::array();
  for (std::string_view op : kFleetTasks) {
    Json ms = Json::array();
    for (const auto& m : _catalog.models()) {
      if (does_task(m, op)) {
        ms.push_back({{"id", m.id},
                      {"name", m.name},
                      {"family", m.family},
                      {"installed", _store->info(m).state ==
                                        models::InstallState::Installed}});
      }
    }
    tasks.push_back({{"op", std::string(op)},
                     {"runs", up && _engine->supports(op)},
                     {"models", std::move(ms)}});
  }
  s["tasks"] = std::move(tasks);
  // Thunderbolt (DESIGN §11c): this Mac's network, the cables found to
  // each member (probed again in the background when stale), the pair.
  auto* self = const_cast<Controller*>(this);
  Json links = Json::object();
  for (const auto& [id, ls] : self->tb_links_(false)) {
    Json a = Json::array();
    for (const auto& l : ls) {
      a.push_back(fleet::to_json(l));
    }
    links[id] = std::move(a);
  }
  s["thunderbolt"] = {{"self", fleet::to_json(tb_state_())},
                      {"links", std::move(links)},
                      {"splits", up && _engine->splits_dit()}};
  s["pair"] = self->pair_outlook_();
  return s;
}

Status
Controller::fleet_configure(const Json& j)
{
  if (!_fleet) {
    return make_error(Code::Unsupported, msg::kFleetOff);
  }
  fleet::Config c = _fleet->config();
  auto text = [&](const char* k) {
    std::string v = jget<std::string>(j, k, "");
    const auto a = v.find_first_not_of(" \t\r\n");
    const auto b = v.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string()
                                  : std::string(utf8_prefix(
                                        v.substr(a, b - a + 1), 63));
  };
  if (j.contains("member_name")) {
    if (auto n = text("member_name"); !n.empty()) {
      c.member_name = std::move(n);
    }
  }
  if (j.contains("discoverable")) {
    c.discoverable = jget(j, "discoverable", false);
  }
  if (j.contains("accept")) {
    const auto a = jget<std::string>(j, "accept", "");
    if (a == "always" || a == "ask" || a == "never") {
      c.accept = a;
    }
  }
  if (j.contains("schedule")) {
    c.schedule = fleet::schedule_from_json(j["schedule"]);
  }
  // Offload policies and sharing: those named change, the rest stay. A
  // task is a fleet task; a model, one of the catalog's.
  auto change = [&](const char* table, auto known,
                    std::map<std::string, std::string>& policies,
                    std::set<std::string>& withheld) -> Status {
    const Json off = jget(jget(j, "offload", Json::object()), table,
                          Json::object());
    for (const auto& [k, v] : off.items()) {
      const auto p = v.is_string() ? v.get<std::string>() : std::string();
      if (!known(k)) {
        return make_error(Code::InvalidArgument, msg::kFleetUnknownTask,
                          {{"name", k}});
      }
      if (!p.empty() && !fleet::is_offload_policy(p)) {
        return make_error(Code::InvalidArgument, msg::kFleetUnknownPolicy,
                          {{"policy", p}});
      }
      if (p.empty()) {
        policies.erase(k);
      } else {
        policies[k] = p;
      }
    }
    const Json share = jget(jget(j, "share", Json::object()), table,
                            Json::object());
    for (const auto& [k, v] : share.items()) {
      if (!known(k)) {
        return make_error(Code::InvalidArgument, msg::kFleetUnknownTask,
                          {{"name", k}});
      }
      if (v.is_boolean() && !v.get<bool>()) {
        withheld.insert(k);
      } else {
        withheld.erase(k);
      }
    }
    return ok_status();
  };
  VALTZ_TRY(change("tasks", [](const std::string& op) {
    return std::ranges::find(kFleetTasks, op) != std::end(kFleetTasks);
  }, c.offload_tasks, c.withheld_tasks));
  VALTZ_TRY(change("models", [this](const std::string& id) {
    return _catalog.find(id) != nullptr;
  }, c.offload_models, c.withheld_models));
  // PAIRED with a member over Thunderbolt (DESIGN §11c): one connected
  // now, by its id or name; "" unpaired. How the pair splits.
  if (j.contains("pair")) {
    const std::string who = jget<std::string>(j, "pair", "");
    if (who.empty()) {
      c.pair_member.clear();
      c.pair_name.clear();
    } else {
      bool found = false;
      for (const auto& m : _fleet->members()) {
        const auto id = jget<std::string>(m, "id", "");
        const auto name = jget<std::string>(m, "name", "");
        if (who == id || who == name) {
          c.pair_member = id;
          c.pair_name = name;
          found = true;
          break;
        }
      }
      if (!found && who != c.pair_member) {
        return make_error(Code::NotFound, msg::kFleetNoSuchMember,
                          {{"name", who}});
      }
    }
  }
  if (j.contains("pair_rdma")) {
    c.pair_rdma = jget(j, "pair_rdma", true);
  }
  if (j.contains("send_weights")) {
    c.send_weights = jget(j, "send_weights", false);
  }
  if (j.contains("lend")) {
    // "auto", "off", or GB: what this Mac lends a member's expert cache.
    std::string v = jget<std::string>(j, "lend", "auto");
    if (v != "auto" && v != "off" && std::atof(v.c_str()) <= 0) {
      return make_error(Code::InvalidArgument,
                        "lend is auto, off or a number of GB");
    }
    c.lend = v;
  }
  if (j.contains("pair_share")) {
    c.pair_share = std::clamp(jget(j, "pair_share", 0.0), 0.0, 0.95);
  }
  if (j.contains("pair_decode")) {
    const auto d = jget<std::string>(j, "pair_decode", "auto");
    c.pair_decode = d == "here" || d == "there" ? d : "auto";
  }
  // A fleet made or joined -- its name and secret -- or left.
  const std::string secret = jget<std::string>(j, "secret", "");
  if (!secret.empty() && secret.size() < 8) {
    return make_error(Code::InvalidArgument, msg::kFleetSecretShort);
  }
  if (j.contains("fleet")) {
    const std::string name = text("fleet");
    if (name.empty()) {
      c.fleet.clear();
      c.key.clear();
      c.pair_member.clear();
      c.pair_name.clear();
    } else if (secret.empty() && (name != c.fleet || c.key.empty())) {
      return make_error(Code::InvalidArgument, msg::kFleetNeedsSecret);
    } else {
      if (!secret.empty()) {
        c.key = fleet::derive_key(name, secret);
      }
      c.fleet = name;
    }
  } else if (!secret.empty()) {
    if (c.fleet.empty()) {
      return make_error(Code::InvalidArgument, msg::kFleetNameEmpty);
    }
    c.key = fleet::derive_key(c.fleet, secret);
  }
  VALTZ_TRY(_fleet->set_config(c));
  share_follow_();
  // What it offers told the members at once.
  if (j.contains("share") || j.contains("fleet")) {
    _fleet->self_changed();
  }
  post_("fleet.changed", JobId{});
  return ok_status();
}

void
Controller::fleet_browse(bool on)
{
  if (_fleet) {
    _fleet->browse(on);
    // The Fleet page open: the cables to the members looked for again.
    if (on) {
      tb_refresh_();
    }
  }
}

void
Controller::fleet_answer(JobId job, bool accept)
{
  if (_fleet) {
    _fleet->answer(job, accept);
  }
}

void
Controller::fleet_connect(const std::string& host, int port)
{
  if (_fleet) {
    _fleet->connect(host, port);
  }
}

}
