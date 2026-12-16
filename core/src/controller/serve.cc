// VALTZ AS A SERVER (DESIGN §9e): its listener, its MCP sessions, its
// inference provider -- chat on this Mac's helpers, pictures, clips,
// songs and speech made on Valtz's models, sounds transcribed. The
// protocol and wire formats are serve/'s; here what they run on.

#include "controller/agent-host.h"
#include "controller/serve-host.h"

#include "valtz/agent/agent.h"
#include "valtz/base/hash.h"
#include "valtz/base/log.h"
#include "valtz/base/text.h"
#include "valtz/base/version.h"
#include "valtz/serve/mcp.h"
#include "controller/serve-util.h"

#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <fstream>
#include <sstream>
#include <thread>

namespace valtz {

namespace fs = std::filesystem;

namespace {
// A file's URI, its path percent-encoded (RFC 3986: all but the
// unreserved characters and the separators) -- Application Support's
// space among them.
std::string
file_uri(const fs::path& p)
{
  std::string out = "file://";
  for (const unsigned char ch : p.string()) {
    if (std::isalnum(ch) || ch == '/' || ch == '-' || ch == '.' ||
        ch == '_' || ch == '~') {
      out += static_cast<char>(ch);
    } else {
      out += std::format("%{:02X}", ch);
    }
  }
  return out;
}
}
using namespace serve_detail;


// ---- settings and the listener -----------------------------------------------

Controller::ServeHost::ServeHost(Controller& c) : _c(c)
{
  _saved = serve::serve_settings_from_json(
      read_owned(c._paths.support / "serve.json"));
  _live = c._cfg.serve;
}

Controller::ServeHost::~ServeHost()
{
  shutdown();
}

fs::path
Controller::ServeHost::dir_() const
{
  return _c._paths.support / "serve";
}

void
Controller::ServeHost::shutdown()
{
  if (_stop.exchange(true)) {
    return;
  }
  std::unique_ptr<serve::HttpServer> http;
  std::vector<std::shared_ptr<Mcp>> sessions;
  {
    std::lock_guard lk(_mu);
    http = std::move(_http);
    for (auto& [id, m] : _mcp) {
      sessions.push_back(m);
    }
    _mcp.clear();
  }
  _jobs_cv.notify_all();
  for (auto& m : sessions) {
    std::lock_guard mlk(m->mu);
    for (auto& [id, f] : m->calls) {
      f->store(true);
    }
  }
  if (http) {
    http->stop();
  }
  std::vector<std::thread> bg;
  {
    std::lock_guard lk(_bg_mu);
    bg = std::move(_bg);
  }
  for (auto& t : bg) {
    if (t.joinable()) {
      t.join();
    }
  }
}

Json
Controller::ServeHost::settings() const
{
  std::lock_guard lk(_mu);
  return serve::to_json(_saved);
}

serve::ServeSettings
Controller::ServeHost::effective_() const
{
  Json j = serve::to_json(_saved);
  for (const auto& [k, v] : _overrides.items()) {
    j[k] = v;
  }
  return serve::serve_settings_from_json(j);
}

Status
Controller::ServeHost::set_settings(const Json& j)
{
  {
    std::lock_guard lk(_mu);
    Json next = serve::to_json(_saved);
    for (const auto& [k, v] : j.items()) {
      if (k == "token") {
        continue;   // new_token's alone
      }
      next[k] = v;
    }
    if (j.contains("default_model")) {
      const std::string id = jget<std::string>(j, "default_model", "");
      const auto* m = id.empty() ? nullptr : _c._catalog.find(id);
      if (!id.empty() && (m == nullptr || m->role != "assistant")) {
        return make_error(Code::InvalidArgument,
                          std::format("no chat model '{}'", id));
      }
    }
    if (j.contains("port")) {
      const int p = jget(j, "port", -1);
      if (p != 0 && (p < 1024 || p > 65535)) {
        return make_error(Code::InvalidArgument,
                          std::format("the port is 1024 to 65535, not {}",
                                      to_text(j["port"])));
      }
    }
    auto s = serve::serve_settings_from_json(next);
    if (s.token.empty() && (s.mcp || s.provider)) {
      s.token = serve::make_token();
    }
    VALTZ_TRY(write_owned(_c._paths.support / "serve.json",
                          serve::to_json(s)));
    _saved = std::move(s);
  }
  return apply_();
}

Result<std::string>
Controller::ServeHost::new_token()
{
  std::string t = serve::make_token();
  {
    std::lock_guard lk(_mu);
    serve::ServeSettings s = _saved;
    s.token = t;
    VALTZ_TRY(write_owned(_c._paths.support / "serve.json",
                          serve::to_json(s)));
    _saved = std::move(s);
  }
  return t;
}

void
Controller::ServeHost::front_project(ProjectId pid)
{
  std::lock_guard lk(_mu);
  _front = pid;
}

Status
Controller::ServeHost::open(const Json& overrides)
{
  {
    std::lock_guard lk(_mu);
    _live = true;
    _overrides = overrides.is_object() ? overrides : Json::object();
    if (_saved.token.empty()) {
      _saved.token = serve::make_token();
      (void)write_owned(_c._paths.support / "serve.json",
                        serve::to_json(_saved));
    }
  }
  return apply_();
}

void
Controller::ServeHost::close()
{
  std::unique_ptr<serve::HttpServer> http;
  {
    std::lock_guard lk(_mu);
    http = std::move(_http);
    _overrides = Json::object();
  }
  if (http) {
    http->stop();
  }
}

void
Controller::ServeHost::start_from_settings()
{
  if (auto st = apply_(); !st.ok()) {
    VALTZ_LOG_WARN("serve", "not listening: {}", st.error().message);
  }
}

Status
Controller::ServeHost::apply_()
{
  serve::ServeSettings s;
  std::unique_ptr<serve::HttpServer> old;
  {
    std::lock_guard lk(_mu);
    if (!_live) {
      return ok_status();
    }
    s = effective_();
    const bool on = s.mcp || s.provider;
    // Running where it should: nothing to do.
    if (on && _http && (s.port == 0 || _port == s.port) && _lan == s.lan) {
      return ok_status();
    }
    old = std::move(_http);
    _port = 0;
    _error.clear();
  }
  if (old) {
    old->stop();
    old.reset();
  }
  if (!(s.mcp || s.provider)) {
    VALTZ_LOG_INFO("serve", "stopped");
    return ok_status();
  }
  auto http = serve::HttpServer::listen(
      s.lan ? "0.0.0.0" : "127.0.0.1", s.port,
      [this](const serve::HttpRequest& r, serve::HttpResponder& w) {
        handle_(r, w);
      });
  std::lock_guard lk(_mu);
  if (!http.ok()) {
    _error = http.error().message;
    return make_error(http.error().code, std::format(
        "Valtz could not listen: {}", http.error().message));
  }
  _http = std::move(*http);
  _port = _http->port();
  _lan = s.lan;
  VALTZ_LOG_INFO("serve", "listening on {}:{} (MCP {}, provider {})",
                 s.lan ? "every interface" : "127.0.0.1", _port,
                 s.mcp ? "on" : "off", s.provider ? "on" : "off");
  return ok_status();
}

Json
Controller::ServeHost::state() const
{
  std::lock_guard lk(_mu);
  const serve::ServeSettings s = effective_();
  Json clients = Json::array();
  for (const auto& [id, m] : _mcp) {
    clients.push_back({{"session", id},
                       {"client", m->client},
                       {"agent", m->agent},
                       {"project", m->project.str()}});
  }
  Json videos = Json::array();
  for (const auto& [id, v] : _videos) {
    videos.push_back({{"id", id}, {"status", v->status},
                      {"progress", v->progress}});
  }
  Json j = {{"running", _http != nullptr},
            {"port", _port},
            {"lan", _lan},
            {"mcp", s.mcp},
            {"provider", s.provider},
            {"error", _error},
            {"requests", _requests.load()},
            {"last_client", _last_client},
            {"mcp_clients", std::move(clients)},
            {"videos", std::move(videos)},
            {"overridden", !_overrides.empty()}};
  j["url"] = _http ? std::format("http://127.0.0.1:{}", _port)
                   : std::string();
  return j;
}

bool
Controller::ServeHost::authorized_(const serve::HttpRequest& r) const
{
  std::string token;
  {
    std::lock_guard lk(_mu);
    token = _saved.token;
  }
  if (token.empty()) {
    return false;
  }
  std::string given = r.header("x-api-key");
  if (given.empty()) {
    given = r.header("authorization");
    if (given.size() > 7 && (given.starts_with("Bearer ") ||
                             given.starts_with("bearer "))) {
      given = given.substr(7);
    }
  }
  // Compared in constant time.
  if (given.size() != token.size()) {
    return false;
  }
  unsigned char d = 0;
  for (std::size_t i = 0; i < token.size(); ++i) {
    d |= static_cast<unsigned char>(given[i] ^ token[i]);
  }
  return d == 0;
}

void
Controller::ServeHost::handle_(const serve::HttpRequest& req,
                               serve::HttpResponder& resp)
{
  ++_requests;
  const std::string& p = req.path;
  const std::string api = !req.header("anthropic-version").empty() ||
                                  p.starts_with("/v1/messages")
                              ? "anthropic"
                              : "openai";
  if (req.method == "OPTIONS") {
    resp.send(204, "", "",
              {{"Access-Control-Allow-Origin", "*"},
               {"Access-Control-Allow-Methods",
                "GET, POST, DELETE, OPTIONS"},
               {"Access-Control-Allow-Headers",
                "Authorization, Content-Type, x-api-key, "
                "anthropic-version, Mcp-Session-Id, "
                "MCP-Protocol-Version"}});
    return;
  }
  // A capability URL: its random name is its key.
  if (p.starts_with("/v1/files/") && req.method == "GET") {
    file_(req, resp);
    return;
  }
  if (p == "/" || p == "/health") {
    send_json(resp, 200, {{"name", "Valtz"}, {"version", _c.version()},
                          {"ok", true}});
    return;
  }
  if (!authorized_(req)) {
    send_error(resp, api, 401, "authentication_error",
               "a Valtz server token is needed: Settings > Valtz Server "
               "shows it");
    return;
  }
  {
    std::lock_guard lk(_mu);
    _last_client = req.header("user-agent");
  }
  const serve::ServeSettings s = [&] {
    std::lock_guard lk(_mu);
    return effective_();
  }();
  if (p == "/mcp" || p == "/mcp/") {
    if (!s.mcp) {
      send_error(resp, api, 404, "not_found_error",
                 "the MCP server is off (Settings > Valtz Server)");
      return;
    }
    mcp_(req, resp);
    return;
  }
  if (!p.starts_with("/v1/")) {
    send_error(resp, api, 404, "not_found_error",
               std::format("no route {}", p));
    return;
  }
  if (!s.provider) {
    send_error(resp, api, 404, "not_found_error",
               "the inference provider is off (Settings > Valtz Server)");
    return;
  }
  if (p == "/v1/models" && req.method == "GET") {
    models_(req, resp);
  } else if (p.starts_with("/v1/models/") && req.method == "GET") {
    models_(req, resp);
  } else if (p == "/v1/chat/completions" && req.method == "POST") {
    chat_(req, resp, "openai");
  } else if (p == "/v1/messages" && req.method == "POST") {
    chat_(req, resp, "anthropic");
  } else if (p == "/v1/responses" && req.method == "POST") {
    chat_(req, resp, "responses");
  } else if (p.starts_with("/v1/responses/") &&
             (req.method == "GET" || req.method == "DELETE")) {
    response_(req, resp);
  } else if (p == "/v1/messages/count_tokens" && req.method == "POST") {
    count_tokens_(req, resp);
  } else if (!s.media && (p.starts_with("/v1/images") ||
                          p.starts_with("/v1/audio") ||
                          p.starts_with("/v1/videos"))) {
    send_error(resp, api, 404, "not_found_error",
               "the media endpoints are off (Settings > Valtz Server)");
  } else if (p == "/v1/images/generations" && req.method == "POST") {
    images_(req, resp, false);
  } else if (p == "/v1/images/edits" && req.method == "POST") {
    images_(req, resp, true);
  } else if (p == "/v1/audio/speech" && req.method == "POST") {
    speech_(req, resp);
  } else if (p == "/v1/audio/music" && req.method == "POST") {
    music_(req, resp);
  } else if (p == "/v1/audio/transcriptions" && req.method == "POST") {
    transcribe_(req, resp);
  } else if (p == "/v1/videos" || p.starts_with("/v1/videos/")) {
    videos_(req, resp);
  } else {
    send_error(resp, api, 404, "not_found_error",
               std::format("no route {} {}", req.method, p));
  }
}

// ---- jobs waited for ------------------------------------------------------------

void
Controller::ServeHost::on_event(const std::string& kind, JobId job,
                                const Json& data)
{
  const bool terminal = kind == "job.finished" || kind == "job.failed" ||
                        kind == "job.cancelled";
  if (kind == "job.progress" || kind == "job.started" || terminal) {
    std::lock_guard lk(_mu);
    for (auto& [id, v] : _videos) {
      if (v->job != job) {
        continue;
      }
      if (kind == "job.started" && v->status == "queued") {
        v->status = "in_progress";
      } else if (kind == "job.progress") {
        v->status = "in_progress";
        const double e = jget(data, "estimate", jget(data, "progress",
                                                     -1.0));
        if (e >= 0) {
          v->progress = std::clamp(e * 100.0, v->progress, 99.0);
        }
      } else if (kind == "job.failed" || kind == "job.cancelled") {
        v->status = "failed";
        v->error = jget<std::string>(data, "message",
                                     kind == "job.cancelled" ? "cancelled"
                                                             : "failed");
      }
    }
  }
  if (!terminal) {
    return;
  }
  {
    std::lock_guard lk(_jobs_mu);
    _done[job] = Done{kind, data};
    _done_order.push_back(job);
    while (_done_order.size() > kKeptDone) {
      _done.erase(_done_order.front());
      _done_order.pop_front();
    }
  }
  _jobs_cv.notify_all();
}

Result<Json>
Controller::ServeHost::ended_(JobId job, serve::HttpResponder* resp)
{
  std::unique_lock lk(_jobs_mu);
  bool asked = false;
  for (;;) {
    if (const auto it = _done.find(job); it != _done.end()) {
      const Done d = it->second;
      if (d.kind == "job.finished") {
        return d.data;
      }
      if (d.kind == "job.cancelled") {
        return make_error(Code::Cancelled, "cancelled");
      }
      return make_error(Code::Engine,
                        jget<std::string>(d.data, "message", "it failed"));
    }
    if (_stop.load()) {
      return make_error(Code::Cancelled, "shutting down");
    }
    _jobs_cv.wait_for(lk, std::chrono::milliseconds(250));
    if (resp != nullptr && !asked && resp->gone()) {
      asked = true;
      lk.unlock();
      (void)_c.cancel(job, "the server's client going away");
      lk.lock();
    }
  }
}

Result<AssetId>
Controller::ServeHost::made_(JobId job, serve::HttpResponder* resp)
{
  VALTZ_ASSIGN(const Json d, ended_(job, resp));
  auto id = AssetId::parse(jget<std::string>(d, "asset", ""));
  if (!id) {
    return make_error(Code::Engine, "the job made no asset");
  }
  return *id;
}

// ---- MCP --------------------------------------------------------------------------

// One client's protocol host: Valtz's agent tools, as an external
// session of the agent host runs them.
class Controller::ServeHost::McpSession final : public serve::McpHost {
public:
  McpSession(ServeHost& h, std::shared_ptr<Mcp> m)
    : _h(h), _m(std::move(m)) {}

  Json
  server_info() const override
  {
    return {{"name", "valtz"},
            {"title", "Valtz"},
            {"version", _h._c.version()}};
  }

  void
  initialized(const Json& client) override
  {
    std::lock_guard lk(_m->mu);
    _m->client = jget<std::string>(client, "name", "an MCP client");
  }

  std::string
  instructions() const override
  {
    const bool by_client = [&] {
      std::lock_guard lk(_h._mu);
      return _h.effective_().mcp_enhance == "client";
    }();
    return std::string(
               "Valtz is an app for making and editing pictures, clips and "
               "sound on this Mac. These tools work on the project open in "
           "Valtz's window in front (valtz_status says which; "
           "valtz_use_project picks another open one), exactly as "
           "Valtz's own agent works on it: compositions and their pages "
           "or timeline, layers, text and shapes, assets, and pictures, "
           "clips, music and speech generated on Valtz's models. Read "
           "valtz_guide once before you change anything: it tells how "
           "the tools fit together (ids, pages counted from 1, times in "
           "seconds, where generated media lands). Generations run in "
           "the background: call wait_for_generations before you look "
           "at what they made. ") +
           (by_client
                ? "Prompts are yours to write: enhance_prompt hands you the "
                  "chosen model's prompt-writing skill and the task "
                  "(apply_enhancement reads your reply); prompt_skill -- "
                  "and this server's resources -- give each model's skill. "
                : "enhance_prompt writes prompts on this Mac's helper (by: "
                  "\"you\" hands you the model's skill to write it "
                  "yourself). ") +
           "The person sees every step in Valtz's Agent chat and may be "
           "asked to approve each.";
  }

  // Each model here's PROMPT-WRITING SKILL a resource: its makers'
  // guide (Valtz's own where they publish none) for the client to write
  // its prompts with, one a use -- valtz://prompt-skill/<model>/<use>.
  std::vector<serve::McpResource>
  resources() const override
  {
    std::vector<serve::McpResource> out;
    for (const auto& m : _h._c._catalog.models()) {
      if (_h._c._store->info(m).state != models::InstallState::Installed) {
        continue;
      }
      for (const auto& k : _h._c.prompt_skills(m)) {
        const auto use = jget<std::string>(k, "use", "");
        const char* what = use == "edit"    ? "editing a picture"
                           : use == "first" ? "a clip opening on a picture"
                                            : "generating";
        out.push_back(
            {.uri = std::format("valtz://prompt-skill/{}/{}", m.id, use),
             .name = std::format("{} prompt skill ({})", m.name, use),
             .title = std::format("How to write {}'s prompts: {}", m.name,
                                  what),
             .description = std::format(
                 "The prompt-writing skill \"{}\" for {}, {} -- write "
                 "its prompts by it (enhance_prompt with by: \"you\" "
                 "adds the request's facts and the reply's form).",
                 jget<std::string>(k, "skill", ""), m.name, what)});
      }
    }
    return out;
  }

  std::string
  read_resource(const std::string& uri) const override
  {
    constexpr std::string_view kHead = "valtz://prompt-skill/";
    if (!uri.starts_with(kHead)) {
      return {};
    }
    const std::string rest = uri.substr(kHead.size());
    const auto slash = rest.rfind('/');
    if (slash == std::string::npos) {
      return {};
    }
    const auto* m = _h._c._catalog.find(rest.substr(0, slash));
    if (m == nullptr) {
      return {};
    }
    const std::string use = rest.substr(slash + 1);
    for (const auto& k : _h._c.prompt_skills(*m)) {
      if (jget<std::string>(k, "use", "") == use) {
        return _h._c.prompt_skill_text(
            *m, jget<std::string>(k, "skill", ""));
      }
    }
    return {};
  }

  // make_program: the brief for the client to write it, or Valtz's
  // procedural agent run on it, waited for.
  serve::McpCallResult
  make_program_(const Json& args,
                const std::function<void(double, double,
                                         const std::string&)>& progress,
                const std::atomic<bool>& cancel,
                const std::function<serve::McpCallResult(std::string, bool)>&
                    text)
  {
    const std::string what = jget<std::string>(args, "description", "");
    if (what.empty()) {
      return text("say what it draws: `description`", true);
    }
    const int w = jget(args, "width", 0);
    const int h = jget(args, "height", 0);
    const double secs = jget(args, "seconds", 0.0);
    const serve::ServeSettings st = [&] {
      std::lock_guard lk(_h._mu);
      return _h.effective_();
    }();
    ProjectId pid;
    std::string client;
    {
      std::lock_guard lk(_m->mu);
      pid = _m->project;
      client = _m->client;
    }
    if (pid.is_nil() || _h._c.project(pid) == nullptr) {
      auto p = _h.mcp_project_();
      if (!p.ok()) {
        return text(p.error().message, true);
      }
      pid = *p;
    }
    if (st.mcp_procedural == "client") {
      std::string size = w > 0 && h > 0
          ? std::format("{} x {} pixels", w, h)
          : std::string("a size of your choosing (render_program's "
                        "default: the project's)");
      std::string length = secs > 0
          ? std::format("a clip of {} seconds", secs)
          : std::string("a still picture");
      return text(std::format(
          "Write this program yourself, by Valtz's procedural guide "
          "below, then call render_program with its code (and width, "
          "height, seconds as asked). Its errors come back with their "
          "lines: fix them and call it again.\n\nTHE TASK: {}\n"
          "Size: {}. Length: {}.\n\nTHE GUIDE:\n{}",
          what, size, length, _h._c.skill_text("valtz-procedural")),
          false);
    }
    // This Mac's procedural agent: a session of its own, run on its
    // own, waited for.
    _h._c.post_("mcp.call", JobId{}, {{"project", pid.str()},
                                      {"client", client},
                                      {"tool", "make_program"},
                                      {"title", "Make a program"}});
    AgentRequest req;
    req.project = pid;
    req.prompt = what;
    req.skills = "procedural";
    req.review = false;
    req.render = {{"width", w > 0 ? w : 1280}, {"height", h > 0 ? h : 720},
                  {"seconds", secs}, {"card", w > 0 || secs > 0}};
    auto id = _h._c.agent_start(std::move(req));
    if (!id.ok()) {
      return text(id.error().message, true);
    }
    Json state;
    for (int n = 0;; ++n) {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      state = _h._c.agent_state(*id);
      const std::string s = jget<std::string>(state, "state", "");
      if (s == "done" || s == "failed" || s == "stopped") {
        break;
      }
      if (cancel.load()) {
        (void)_h._c.agent_stop(*id);
        return text("the call was given up: the session stopped", true);
      }
      if (n % 40 == 39) {
        progress(n / 4.0, 0, std::format("Valtz's agent: {}", s));
      }
    }
    // What it drew: the last program drawn, and its drawing.
    Json drawn = Json::object();
    for (const auto& step : jget(state, "steps", Json::array())) {
      if (jget<std::string>(step, "tool", "") == "render_program" &&
          step.contains("result")) {
        drawn = step["result"];
      }
    }
    const bool ok = jget<std::string>(state, "state", "") == "done" &&
                    !drawn.empty();
    return text(to_text(Json{{"state", jget<std::string>(state, "state",
                                                         "")},
                             {"drawn", drawn}},
                        2),
                !ok);
  }

  std::vector<serve::McpTool>
  tools() const override
  {
    std::vector<serve::McpTool> out;
    out.push_back({.name = "valtz_guide",
                   .title = "Read Valtz's guide",
                   .description = "The guide to Valtz's tools -- how a "
                                  "project, its compositions, pages, "
                                  "timelines, layers and assets are "
                                  "worked on. Read it once, first.",
                   .read_only = true});
    out.push_back({.name = "valtz_status",
                   .title = "Valtz's status",
                   .description = "Which project the tools work on, the "
                                  "projects open in Valtz, and what is "
                                  "still being made.",
                   .read_only = true});
    out.push_back(
        {.name = "valtz_use_project",
         .title = "Work on another project",
         .description = "Work on another project open in Valtz, by its "
                        "id or name (valtz_status lists them).",
         .input_schema = {{"type", "object"},
                          {"properties",
                           {{"project", {{"type", "string"},
                                         {"description",
                                          "its id or name"}}}}},
                          {"required", Json::array({"project"})}}});
    // A PROGRAM asked for in words (DESIGN §4t): written by the client
    // itself, handed Valtz's procedural guide -- or by Valtz's own
    // procedural agent -- as Settings › Valtz Server says, as
    // enhance_prompt's prompts are.
    out.push_back(
        {.name = "make_program",
         .title = "Make a program",
         .description =
             "A PROGRAM -- JavaScript Valtz draws in a sandboxed page: a "
             "picture, or a clip with its sound -- from a description. "
             "As Valtz's settings say, you write it (you are handed the "
             "procedural guide and the task: write the code, then call "
             "render_program with it) or Valtz's own procedural agent "
             "writes and draws it (the program and its drawing come "
             "back). Either way they are kept as assets of the project.",
         .input_schema =
             {{"type", "object"},
              {"properties",
               {{"description", {{"type", "string"},
                                 {"description", "what it draws"}}},
                {"width", {{"type", "integer"}}},
                {"height", {{"type", "integer"}}},
                {"seconds", {{"type", "number"},
                             {"description", "a clip this long; 0 a "
                                             "still"}}}}},
              {"required", Json::array({"description"})}}});
    const std::string skills = [&] {
      std::lock_guard lk(_h._mu);
      return _h.effective_().mcp_tools;
    }();
    for (const auto& t : AgentHost::tools_for(skills)) {
      // The person is not the client's: its own user answers it.
      if (t.name == "ask_user") {
        continue;
      }
      out.push_back({.name = t.name,
                     .title = t.title,
                     .description = t.description,
                     .input_schema = t.parameters,
                     .read_only = t.kind == "read",
                     .destructive = t.name.starts_with("remove_")
                                    || t.name == "cancel_task"});
    }
    return out;
  }

  serve::McpCallResult
  call(const std::string& name, const Json& args,
       const std::function<void(double, double, const std::string&)>&
           progress,
       const std::atomic<bool>& cancel) override
  {
    serve::McpCallResult out;
    auto text = [&](std::string t, bool error = false) {
      out.content.push_back({.type = "text", .text = std::move(t)});
      out.error = error;
      return out;
    };
    if (name == "valtz_guide") {
      return text(_h._c.skill_text("valtz-agent"));
    }
    if (name == "valtz_status" || name == "valtz_use_project") {
      if (name == "valtz_use_project") {
        const std::string want = jget<std::string>(args, "project", "");
        std::optional<ProjectId> found;
        for (const auto pid : _h._c.open_projects()) {
          const auto* p = _h._c.project(pid);
          if (pid.str() == want ||
              (p && squash(p->name()) == squash(want))) {
            found = pid;
          }
        }
        if (!found) {
          return text(std::format("no open project '{}'", want), true);
        }
        std::string old;
        {
          std::lock_guard lk(_m->mu);
          old = _m->agent;
          _m->agent.clear();
          _m->project = *found;
        }
        if (!old.empty()) {
          _h._c._agent->end_external(old);
        }
      }
      Json st = Json::object();
      Json open = Json::array();
      ProjectId mine;
      std::string agent;
      {
        std::lock_guard lk(_m->mu);
        mine = _m->project;
        agent = _m->agent;
      }
      if (mine.is_nil()) {
        if (auto p = _h.mcp_project_(); p.ok()) {
          mine = *p;
        }
      }
      for (const auto pid : _h._c.open_projects()) {
        const auto* p = _h._c.project(pid);
        open.push_back({{"id", pid.str()},
                        {"name", p ? p->name() : std::string()},
                        {"working_on", pid == mine}});
      }
      st["projects"] = std::move(open);
      if (!agent.empty()) {
        st["session"] = _h._c._agent->external_state(agent);
      }
      return text(to_text(st, 2));
    }
    if (name == "make_program") {
      return make_program_(args, progress, cancel, text);
    }
    // Valtz's tools: a step of this client's external session.
    std::string agent;
    {
      std::lock_guard lk(_m->mu);
      agent = _m->agent;
    }
    if (agent.empty() ||
        _h._c._agent->external_state(agent).empty()) {
      ProjectId pid;
      {
        std::lock_guard lk(_m->mu);
        pid = _m->project;
      }
      if (pid.is_nil() || _h._c.project(pid) == nullptr) {
        auto p = _h.mcp_project_();
        if (!p.ok()) {
          return text(p.error().message, true);
        }
        pid = *p;
      }
      std::string client;
      {
        std::lock_guard lk(_m->mu);
        client = _m->client;
      }
      const serve::ServeSettings s = [&] {
        std::lock_guard lk(_h._mu);
        return _h.effective_();
      }();
      auto id = _h._c._agent->start_external(pid, client, s.mcp_tools,
                                             s.mcp_review, s.mcp_enhance);
      if (!id.ok()) {
        return text(id.error().message, true);
      }
      agent = *id;
      std::lock_guard lk(_m->mu);
      _m->agent = agent;
      _m->project = pid;
    }
    // Its progress told while it runs: some clients give up a call that
    // says nothing for long (a wait for a clip).
    std::atomic<bool> over{false};
    std::thread tick([&] {
      int n = 0;
      while (!over.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        if (++n % 40 == 0 && !over.load()) {
          const Json st = _h._c._agent->external_state(agent);
          progress(n / 4.0, 0,
                   std::format("{} -- {} being made",
                               jget<std::string>(st, "state", ""),
                               jget(st, "pending", 0)));
        }
      }
    });
    auto r = _h._c._agent->external_call(agent, name, args, cancel);
    over.store(true);
    tick.join();
    if (!r.ok()) {
      return text(r.error().message, true);
    }
    out.error = r->failed;
    out.content.push_back({.type = "text", .text = to_text(r->result, 2)});
    for (const auto& p : r->shown) {
      auto bytes = read_file(p);
      if (bytes.ok()) {
        out.content.push_back({.type = "image",
                               .data = b64(*bytes),
                               .mime = ext_mime(p)});
      }
    }
    // A task's preview clip (get_task_preview): the movie itself, embedded
    // -- the client may be on another Mac (lan=on), where its path is
    // nothing. Small (a TAE's frames, half the clip's size or less); a
    // larger one is named by its path alone.
    if (name == "get_task_preview") {
      const fs::path f = jget<std::string>(r->result, "file", "");
      std::error_code ec;
      if ((f.extension() == ".mp4" || f.extension() == ".mov") &&
          fs::file_size(f, ec) <= (64u << 20) && !ec) {
        if (auto bytes = read_file(f); bytes.ok()) {
          out.content.push_back(
              {.type = "resource", .data = b64(*bytes),
               .mime = f.extension() == ".mov" ? "video/quicktime"
                                               : "video/mp4",
               .uri = file_uri(f)});
        }
      }
    }
    return out;
  }

private:
  ServeHost&           _h;
  std::shared_ptr<Mcp> _m;
};

Result<ProjectId>
Controller::ServeHost::mcp_project_()
{
  ProjectId front;
  {
    std::lock_guard lk(_mu);
    front = _front;
  }
  if (!front.is_nil() && _c.project(front) != nullptr) {
    return front;
  }
  const auto open = _c.open_projects();
  // The one open, where there is one -- valtzctl serve's.
  if (open.size() == 1) {
    return open.front();
  }
  return server_project_();
}

std::shared_ptr<Controller::ServeHost::Mcp>
Controller::ServeHost::mcp_find_(const std::string& id)
{
  std::lock_guard lk(_mu);
  const auto it = _mcp.find(id);
  if (it == _mcp.end()) {
    return nullptr;
  }
  it->second->last = std::chrono::steady_clock::now();
  return it->second;
}

void
Controller::ServeHost::mcp_end_(const std::shared_ptr<Mcp>& m)
{
  std::string agent;
  {
    std::lock_guard lk(m->mu);
    for (auto& [id, f] : m->calls) {
      f->store(true);
    }
    agent = m->agent;
  }
  {
    std::lock_guard lk(_mu);
    _mcp.erase(m->id);
  }
  if (!agent.empty()) {
    _c._agent->end_external(agent);
  }
}

void
Controller::ServeHost::mcp_(const serve::HttpRequest& req,
                            serve::HttpResponder& resp)
{
  const std::string sid = req.header("mcp-session-id");
  if (req.method == "GET") {
    // No stream of the server's own: its answers ride on each POST.
    resp.send(405, "text/plain", "no server stream\n",
              {{"Allow", "POST, DELETE"}});
    return;
  }
  if (req.method == "DELETE") {
    if (auto m = mcp_find_(sid)) {
      mcp_end_(m);
    }
    resp.send(200, "", "");
    return;
  }
  if (req.method != "POST") {
    resp.send(405, "text/plain", "POST\n", {{"Allow", "POST, DELETE"}});
    return;
  }
  const Json msg = Json::parse(req.body, nullptr, false);
  if (msg.is_discarded()) {
    send_json(resp, 400, serve::mcp_error(nullptr, -32700, "parse error"));
    return;
  }
  // A batch (2025-03-26): each answered, the answers together.
  const bool batch = msg.is_array();
  const std::vector<Json> all = batch ? msg.get<std::vector<Json>>()
                                      : std::vector<Json>{msg};
  const bool init = std::ranges::any_of(all, [](const Json& m) {
    return jget<std::string>(m, "method", "") == "initialize";
  });
  std::shared_ptr<Mcp> m;
  serve::Headers extra;
  if (init) {
    m = std::make_shared<Mcp>();
    m->id = random_hex(16);
    m->last = std::chrono::steady_clock::now();
    {
      std::lock_guard lk(_mu);
      _mcp[m->id] = m;
      // The oldest idle sessions let go past 64 (clients that never said
      // goodbye).
      while (_mcp.size() > 64) {
        auto oldest = std::ranges::min_element(_mcp, [](const auto& a,
                                                        const auto& b) {
          return a.second->last < b.second->last;
        });
        auto gone = oldest->second;
        _mcp.erase(oldest);
        std::thread([this, gone] { mcp_end_(gone); }).detach();
      }
    }
    extra["Mcp-Session-Id"] = m->id;
  } else {
    m = mcp_find_(sid);
    if (!m) {
      // Unknown (or none): the client starts again with initialize.
      send_json(resp, sid.empty() ? 400 : 404,
                serve::mcp_error(nullptr, -32000,
                                 sid.empty() ? "no Mcp-Session-Id: "
                                               "initialize first"
                                             : "no such session"));
      return;
    }
  }
  // A call given up: its flag set.
  for (const auto& x : all) {
    if (const std::string c = serve::mcp_cancelled_id(x); !c.empty()) {
      std::lock_guard lk(m->mu);
      if (const auto it = m->calls.find(c); it != m->calls.end()) {
        it->second->store(true);
      }
    }
  }
  const bool any_request = std::ranges::any_of(all, [](const Json& x) {
    return x.is_object() && x.contains("method") && x.contains("id");
  });
  if (!any_request) {
    resp.send(202, "", "", extra);
    return;
  }
  McpSession host(*this, m);
  const bool streamable =
      req.header("accept").find("text/event-stream") != std::string::npos &&
      std::ranges::any_of(all, serve::mcp_is_call);
  extra["Access-Control-Expose-Headers"] = "Mcp-Session-Id";
  if (!streamable) {
    Json answers = Json::array();
    for (const auto& x : all) {
      auto flag = std::make_shared<std::atomic<bool>>(false);
      Json a = serve::mcp_answer(x, host, {}, *flag);
      if (!a.is_null()) {
        answers.push_back(std::move(a));
      }
    }
    send_json(resp, 200, batch ? answers : answers.front(), extra);
    return;
  }
  // Streamed: its progress notifications, then its answer -- the stream
  // ending with it.
  resp.begin(200, "text/event-stream", extra);
  std::mutex wmu;
  auto notify = [&](const Json& n) {
    std::lock_guard lk(wmu);
    resp.write(serve::sse(n));
  };
  Json answers = Json::array();
  for (const auto& x : all) {
    const std::string id = serve::mcp_id_text(x);
    auto flag = std::make_shared<std::atomic<bool>>(false);
    {
      std::lock_guard lk(m->mu);
      m->calls[id] = flag;
    }
    // The client gone: its call given up.
    std::atomic<bool> over{false};
    std::thread watch([&] {
      while (!over.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        bool gone = false;
        {
          std::lock_guard lk(wmu);
          gone = resp.gone();
        }
        if (gone) {
          flag->store(true);
          return;
        }
      }
    });
    Json a = serve::mcp_answer(x, host, notify, *flag);
    over.store(true);
    watch.join();
    {
      std::lock_guard lk(m->mu);
      m->calls.erase(id);
    }
    if (!a.is_null()) {
      answers.push_back(std::move(a));
    }
  }
  {
    std::lock_guard lk(wmu);
    resp.write(serve::sse(batch ? answers : answers.front()));
  }
  resp.end();
}

}  // namespace valtz


namespace valtz {

// ---- the controller's face ----------------------------------------------------

Json
Controller::serve_settings() const
{
  return _serve->settings();
}

Status
Controller::set_serve_settings(const Json& j)
{
  return _serve->set_settings(j);
}

Json
Controller::serve_state() const
{
  return _serve->state();
}

Result<std::string>
Controller::serve_new_token()
{
  return _serve->new_token();
}

void
Controller::serve_front_project(ProjectId pid)
{
  _serve->front_project(pid);
}

Status
Controller::serve_open(const Json& overrides)
{
  return _serve->open(overrides);
}

void
Controller::serve_close()
{
  _serve->close();
}

}  // namespace valtz
