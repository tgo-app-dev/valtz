// VALTZ AS AN INFERENCE PROVIDER (DESIGN §9e): a harness's chat on this
// Mac's helpers -- OpenAI's Chat Completions, Anthropic's Messages,
// whole or streamed, the conversation's context kept between requests --
// and its media made on Valtz's models: pictures (and their edits),
// clips, songs, speech, a sound's words. Every endpoint is the provider's
// (ServeSettings::provider); the media ones also ServeSettings::media.

#include "controller/agent-host.h"
#include "controller/serve-host.h"
#include "controller/serve-util.h"

#include "valtz/base/hash.h"
#include "valtz/base/log.h"
#include "valtz/base/message.h"
#include "valtz/project/project.h"

#include <format>
#include <mutex>
#include <thread>

namespace valtz {

namespace fs = std::filesystem;
using namespace serve_detail;

namespace {

// What the harness sends back of a reply -- its words, its calls -- as
// the key its raw text is kept by.
std::string
reply_digest(std::string_view words, const std::vector<agent::ToolCall>& cs)
{
  std::string k(serve::split_reasoning(words).text);
  for (const auto& c : cs) {
    k += "\x1f" + c.name + "\x1e" + to_text(c.arguments);
  }
  return ContentHash::of(k).hex();
}

bool
has(const models::ModelEntry& m, models::Capability c)
{
  return m.has(c);
}

// The model a media request names, of those that do it here: its id, or
// "" for Auto's (a name Valtz has nothing of -- "gpt-image-1",
// "sora-2" -- Auto's too).
std::string
media_model(const models::Catalog& cat,
            const std::function<bool(const models::ModelEntry&)>& ready,
            const std::string& asked,
            std::initializer_list<models::Capability> caps)
{
  if (asked.empty() || asked == "auto" || asked == "default") {
    return {};
  }
  for (const auto& m : cat.models()) {
    bool does = false;
    for (auto c : caps) {
      does = does || m.has(c);
    }
    if (does && ready(m) &&
        (m.id == asked || squash(m.name) == squash(asked))) {
      return m.id;
    }
  }
  return {};
}

}  // namespace

// ---- models ------------------------------------------------------------------

std::vector<serve::ListedModel>
Controller::ServeHost::listed_() const
{
  std::vector<serve::ListedModel> out;
  for (const auto& m : _c._catalog.models()) {
    if (!_c.ready_(m)) {
      continue;
    }
    if (m.role == "assistant") {
      out.push_back({.id = m.id,
                     .name = m.name,
                     .kind = "chat",
                     .context = _c.helper_context_(m),
                     .sees = _c.sees_(m)});
      continue;
    }
    using C = models::Capability;
    std::string kind;
    if (has(m, C::TextToImage) || has(m, C::ImageEdit)) {
      kind = "image";
    } else if (has(m, C::TextToVideo) || has(m, C::ReferenceToVideo) ||
               has(m, C::ImageToVideo)) {
      kind = "video";
    } else if (has(m, C::TextToSpeech)) {
      kind = "speech";
    } else if (has(m, C::TextToAudio)) {
      kind = "music";
    } else if (has(m, C::Transcribe)) {
      kind = "transcription";
    }
    if (kind.empty()) {
      continue;
    }
    Json extra = Json::object();
    if (kind == "image") {
      extra["edits"] = has(m, C::ImageEdit);
    }
    out.push_back({.id = m.id, .name = m.name, .kind = kind,
                   .extra = std::move(extra)});
  }
  return out;
}

void
Controller::ServeHost::models_(const serve::HttpRequest& req,
                               serve::HttpResponder& resp)
{
  const bool anthropic = !req.header("anthropic-version").empty();
  const auto ms = listed_();
  if (req.path.starts_with("/v1/models/")) {
    const std::string id = req.path.substr(11);
    for (const auto& m : ms) {
      if (m.id == id) {
        Json all = anthropic ? serve::anthropic_models({m})
                             : serve::openai_models({m}, unix_now());
        send_json(resp, 200, all["data"].empty() ? Json::object()
                                                 : all["data"][0]);
        return;
      }
    }
    send_error(resp, anthropic ? "anthropic" : "openai", 404,
               "not_found_error", std::format("no model '{}'", id),
               "model_not_found");
    return;
  }
  send_json(resp, 200, anthropic ? serve::anthropic_models(ms)
                                 : serve::openai_models(ms, unix_now()));
}

Result<const models::ModelEntry*>
Controller::ServeHost::chat_model_(const std::string& asked)
{
  serve::ServeSettings s;
  {
    std::lock_guard lk(_mu);
    s = effective_();
  }
  const models::ModelEntry* fallback = nullptr;
  if (!s.default_model.empty()) {
    const auto* m = _c._catalog.find(s.default_model);
    if (m && m->role == "assistant" && _c.ready_(*m)) {
      fallback = m;
    }
  }
  // Else the Agent's -- where it is here (Auto's pick for this Mac may
  // not be downloaded) -- else the first helper that is.
  if (fallback == nullptr) {
    const auto* a = _c.agent_model();
    if (a != nullptr && _c.ready_(*a)) {
      fallback = a;
    }
  }
  if (fallback == nullptr) {
    for (const auto& m : _c._catalog.models()) {
      if (m.role == "assistant" && _c.ready_(m)) {
        fallback = &m;
        break;
      }
    }
  }
  if (!asked.empty() && asked != "default" && asked != "auto" &&
      asked != "valtz") {
    for (const auto& m : _c._catalog.models()) {
      if (m.role == "assistant" && _c.ready_(m) &&
          (m.id == asked || squash(m.name) == squash(asked))) {
        return &m;
      }
    }
    if (!s.any_model) {
      return make_error(Code::NotFound,
                        std::format("no chat model '{}' here: GET "
                                    "/v1/models lists them",
                                    asked));
    }
  }
  // A test's scripted model answers for whatever is named.
  if (fallback == nullptr && _c._cfg.agent_backend) {
    fallback = _c.agent_model();
  }
  if (fallback == nullptr) {
    return make_error(Code::NotFound,
                      "no chat model is downloaded: Settings > "
                      "Capabilities > Agentic Helpers");
  }
  return fallback;
}

serve::SaveImage
Controller::ServeHost::saver_()
{
  const fs::path in = dir_() / "in";
  return [in](std::string_view bytes,
              std::string_view mime) -> Result<fs::path> {
    std::error_code ec;
    fs::create_directories(in, ec);
    // An hour's pictures kept: a conversation sends them again each
    // request.
    const auto old = fs::file_time_type::clock::now() -
                     std::chrono::hours(1);
    for (const auto& e : fs::directory_iterator(in, ec)) {
      if (e.is_regular_file(ec) && e.last_write_time(ec) < old) {
        fs::remove(e.path(), ec);
      }
    }
    // Named by its bytes: the same picture the same file, so a
    // conversation's kept context still matches it.
    const fs::path p = in / (ContentHash::of(bytes).short_hex() + "." +
                             mime_ext(mime));
    if (!fs::exists(p, ec)) {
      std::ofstream out(p, std::ios::binary);
      out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
      if (!out) {
        return make_error(Code::Io, "the picture could not be kept");
      }
    }
    return p;
  };
}

void
Controller::ServeHost::count_tokens_(const serve::HttpRequest& req,
                                     serve::HttpResponder& resp)
{
  const Json body = Json::parse(req.body, nullptr, false);
  auto r = serve::anthropic_messages_request(
      body, [](std::string_view, std::string_view) -> Result<fs::path> {
        return fs::path("picture");
      });
  if (!r.ok()) {
    send_failure(resp, "anthropic", r.error());
    return;
  }
  send_json(resp, 200,
            {{"input_tokens", agent::estimate_tokens(r->messages) +
                                  agent::estimate_tokens(r->tools)}});
}

// ---- chat ----------------------------------------------------------------------

void
Controller::ServeHost::chat_(const serve::HttpRequest& req,
                             serve::HttpResponder& resp,
                             std::string_view api)
{
  const Json body = Json::parse(req.body, nullptr, false);
  if (body.is_discarded()) {
    send_error(resp, api, 400, "invalid_request_error",
               "the body is not JSON");
    return;
  }
  auto parsed = api == "anthropic"
                    ? serve::anthropic_messages_request(body, saver_())
                : api == "responses"
                    ? serve::responses_request(body, saver_())
                    : serve::openai_chat_request(body, saver_());
  if (!parsed.ok()) {
    send_failure(resp, api, parsed.error());
    return;
  }
  serve::ChatRequest r = std::move(*parsed);
  // The response it carries on from: its conversation before this one's
  // -- after this request's system messages (its `instructions` are its
  // own), before the rest.
  if (!r.previous_id.empty()) {
    std::vector<agent::Message> before;
    {
      std::lock_guard lk(_raw_mu);
      const auto it = _responses.find(r.previous_id);
      if (it == _responses.end()) {
        send_error(resp, api, 404, "invalid_request_error",
                   std::format("no stored response '{}'", r.previous_id),
                   "previous_response_not_found");
        return;
      }
      before = it->second.messages;
    }
    std::vector<agent::Message> all, rest;
    for (auto& m : r.messages) {
      (m.role == "system" ? all : rest).push_back(std::move(m));
    }
    for (auto& m : before) {
      all.push_back(std::move(m));
    }
    for (auto& m : rest) {
      all.push_back(std::move(m));
    }
    r.messages = std::move(all);
    // A result's tool named by its call, now that the calls are here.
    std::map<std::string, std::string> called;
    for (auto& m : r.messages) {
      for (const auto& c : m.calls) {
        called[c.id] = c.name;
      }
      if (m.role == "tool" && m.name.empty()) {
        if (const auto it = called.find(m.call_id); it != called.end()) {
          m.name = it->second;
        }
      }
    }
  }
  auto model = chat_model_(r.model);
  if (!model.ok()) {
    send_error(resp, api, 404, "not_found_error", model.error().message,
               "model_not_found");
    return;
  }
  const models::ModelEntry* m = *model;
  serve::ServeSettings s;
  {
    std::lock_guard lk(_mu);
    s = effective_();
  }
  const bool think = r.thinking.value_or(s.thinking == "on");
  // The tool the request insists on: said to the model, which no
  // grammar holds to it.
  if (r.tool_choice == "none") {
    r.tools.clear();
  } else if (r.tool_choice != "auto" && !r.tools.empty()) {
    r.messages.push_back(
        {.role = "system",
         .content = r.tool_choice == "required"
                        ? std::string("Answer by calling one of the tools.")
                        : std::format("Answer by calling the tool '{}'.",
                                      r.tool_choice)});
  }
  // Each earlier reply of ours handed back to the helper as it wrote it:
  // the context it kept matched, nothing read again.
  {
    std::lock_guard lk(_raw_mu);
    for (auto& msg : r.messages) {
      if (msg.role != "assistant" || !msg.raw.empty()) {
        continue;
      }
      const auto it = _raw.find(reply_digest(msg.content, msg.calls));
      if (it != _raw.end()) {
        msg.raw = it->second;
      }
    }
  }
  // The conversation's context, by its head: the model, the system
  // message, the first words.
  std::string head = m->id;
  for (std::size_t i = 0; i < r.messages.size() && i < 2; ++i) {
    head += "\x1f";
    head += utf8_prefix(r.messages[i].content, 4096);
  }
  const std::string key = "valtz-serve-" +
                          ContentHash::of(head).short_hex();
  {
    std::vector<std::string> gone;
    {
      std::lock_guard lk(_raw_mu);
      std::erase(_keys, key);
      _keys.push_back(key);
      while (_keys.size() > kKeptKeys) {
        gone.push_back(_keys.front());
        _keys.pop_front();
      }
    }
    for (const auto& k : gone) {
      _c._agent->provider_forget(k);
    }
  }
  Json params = {{"disable_thinking", !think}};
  Json sampling = Json::object();
  if (r.temperature) {
    sampling["temperature"] = *r.temperature;
  }
  if (r.top_p) {
    sampling["top_p"] = *r.top_p;
  }
  if (r.top_k) {
    sampling["top_k"] = *r.top_k;
  }
  if (r.seed) {
    sampling["seed"] = *r.seed;
  }
  if (!sampling.empty()) {
    params["sampling"] = std::move(sampling);
  }
  if (r.stream) {
    // Its reasoning and tool calls folded out of what streams: the
    // words alone, as the APIs stream them.
    params["stream_answer_only"] = true;
  }
  // How hard it thinks, in vpipe's words: "low", or "xhigh" for
  // high (and past it); "medium", the templates' own, said by nothing.
  if (think && (r.reasoning_effort == "low" ||
                r.reasoning_effort == "high" ||
                r.reasoning_effort == "xhigh" ||
                r.reasoning_effort == "max")) {
    params["reasoning_effort"] = r.reasoning_effort == "low"
                                     ? std::string("low")
                                     : std::string("xhigh");
  }
  // The provider's own knobs for this model, as the Agent's are set.
  if (const Json k = jget(s.models, m->id.c_str(), Json::object());
      k.is_object()) {
    if (const int gb = jget(k, "memory_gb", 0); gb > 0) {
      params["memory_limit_mb"] = static_cast<std::int64_t>(gb) * 1024;
    }
    if (const int gb = jget(k, "expert_cache_gb", 0); gb > 0) {
      params["expert_cache_mb"] =
          static_cast<std::int64_t>(gb) * 1'000'000'000 >> 20;
    }
    const std::string i8 = jget<std::string>(k, "i8_prefill", "auto");
    if (i8 == "on" || i8 == "off") {
      params["i8_prefill"] = i8 == "on";
    }
    if (k.contains("ngram_resident")) {
      params["ngram_resident"] = jget(k, "ngram_resident", false);
    }
  }
  AgentHost::ProviderTurn pt;
  pt.model = m;
  pt.params = std::move(params);
  pt.key = key;
  pt.reply_tokens = r.max_tokens > 0 ? std::min(r.max_tokens, kReplyTokens)
                                     : kReplyTokens;
  const std::string id = api == "anthropic"   ? "msg_" + random_hex(12)
                         : api == "responses" ? "resp_" + random_hex(12)
                                              : "chatcmpl-" + random_hex(12);
  const std::string shown_model = r.model.empty() ? m->id : r.model;
  const std::int64_t created = unix_now();
  const std::int64_t limit = _c.helper_context_(*m);

  // The reply's calls given the API's ids, and its raw text kept.
  auto finish_reply = [&](agent::Reply& reply) {
    for (auto& c : reply.calls) {
      c.id = (api == "anthropic" ? "toolu_" : "call_") + random_hex(12);
    }
    std::lock_guard lk(_raw_mu);
    const std::string k = reply_digest(reply.content, reply.calls);
    if (!_raw.contains(k)) {
      _raw_order.push_back(k);
    }
    _raw[k] = reply.raw;
    while (_raw_order.size() > kKeptRaw) {
      _raw.erase(_raw_order.front());
      _raw_order.pop_front();
    }
  };
  // A Responses API reply kept (`store`): its conversation, for a later
  // previous_response_id, and its object, for GET.
  auto keep = [&](const agent::Reply& reply, bool shown) {
    if (api != "responses" || !r.store) {
      return;
    }
    Stored st;
    for (const auto& m : r.messages) {
      if (m.role != "system") {
        st.messages.push_back(m);
      }
    }
    st.messages.push_back({.role = "assistant",
                           .content = serve::split_reasoning(reply.content)
                                          .text,
                           .raw = reply.raw,
                           .calls = reply.calls});
    st.object = serve::responses_object(id, shown_model, created, reply,
                                        shown, r);
    std::lock_guard lk(_raw_mu);
    if (!_responses.contains(id)) {
      _responses_order.push_back(id);
    }
    _responses[id] = std::move(st);
    while (_responses_order.size() > 256) {
      _responses.erase(_responses_order.front());
      _responses_order.pop_front();
    }
  };
  auto failure = [&](const Error& e) -> std::pair<int, Json> {
    if (e.key == msg::kAgentContextFull.key) {
      return {400, serve::context_full_error(api, limit)};
    }
    return {status_of(e.code),
            serve::api_error(api, type_of(e.code), e.message)};
  };

  std::atomic<bool> cancel{false};
  if (!r.stream) {
    std::atomic<bool> over{false};
    std::thread watch([&] {
      while (!over.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        if (resp.gone()) {
          cancel.store(true);
          return;
        }
      }
    });
    auto reply = _c._agent->provider_turn(pt, r.messages, r.tools, {}, {},
                                          cancel);
    over.store(true);
    watch.join();
    if (!reply.ok()) {
      const auto [st, j] = failure(reply.error());
      send_json(resp, st, j);
      return;
    }
    finish_reply(*reply);
    keep(*reply, think);
    send_json(resp, 200,
              api == "anthropic"
                  ? serve::anthropic_message(id, shown_model, *reply, think)
              : api == "responses"
                  ? serve::responses_object(id, shown_model, created, *reply,
                                            think, r)
                  : serve::openai_completion(id, shown_model, created,
                                             *reply, think));
    return;
  }
  // Streamed.
  auto stream = api == "anthropic"
                    ? serve::anthropic_chat_stream(id, shown_model)
                : api == "responses"
                    ? serve::responses_stream(id, shown_model, created, r)
                    : serve::openai_chat_stream(id, shown_model, created,
                                                r.stream_usage);
  std::mutex wmu;
  auto last = std::chrono::steady_clock::now();
  resp.begin(200, "text/event-stream",
             {{"Access-Control-Allow-Origin", "*"}});
  auto put = [&](const std::string& t) {
    std::lock_guard lk(wmu);
    if (!t.empty() && !resp.write(t)) {
      cancel.store(true);
    }
    last = std::chrono::steady_clock::now();
  };
  put(stream->begin(agent::estimate_tokens(r.messages) +
                    agent::estimate_tokens(r.tools)));
  std::string said;
  bool started = false;
  bool thought = false;
  // The words alone stream: its reasoning apart (shown where asked), a
  // tool call held for the end -- whatever the template writes.
  serve::AnswerFilter filter;
  std::mutex fmu;
  auto emit = [&](const serve::AnswerFilter::Out& o) {
    if (!o.thinking.empty() && think) {
      thought = true;
      put(stream->thinking(o.thinking));
    }
    std::string piece = o.text;
    // Its words as the reply will hold them: no leading blank lines.
    if (!started) {
      const auto b = piece.find_first_not_of(" \t\r\n");
      if (b == std::string::npos) {
        return;
      }
      piece = piece.substr(b);
      started = true;
    }
    said += piece;
    put(stream->text(piece));
  };
  auto on_text = [&](std::string_view t) {
    std::lock_guard lk(fmu);
    emit(filter.feed(t));
  };
  // A model loading says nothing for long: a ping now and then, and the
  // client gone watched.
  std::atomic<bool> over{false};
  std::thread tick([&] {
    while (!over.load()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
      bool quiet = false;
      {
        std::lock_guard lk(wmu);
        if (resp.gone()) {
          cancel.store(true);
          return;
        }
        quiet = std::chrono::steady_clock::now() - last >
                std::chrono::seconds(10);
      }
      if (quiet) {
        put(stream->ping());
      }
    }
  });
  auto reply = _c._agent->provider_turn(pt, r.messages, r.tools, on_text, {},
                                        cancel);
  over.store(true);
  tick.join();
  {
    std::lock_guard lk(fmu);
    emit(filter.flush());
  }
  if (!reply.ok()) {
    put(stream->error(failure(reply.error()).second));
  } else {
    finish_reply(*reply);
    keep(*reply, think);
    // Its words as the reply holds them, ends trimmed: what streamed is
    // their start (the rest, if any, written by finish).
    const auto b = said.find_last_not_of(" \t\r\n");
    said = b == std::string::npos ? std::string() : said.substr(0, b + 1);
    put(stream->finish(*reply, said, think && !thought));
  }
  std::lock_guard lk(wmu);
  resp.end();
}

void
Controller::ServeHost::response_(const serve::HttpRequest& req,
                                 serve::HttpResponder& resp)
{
  std::string id = req.path.substr(14);
  // input_items: the conversation it was made from, as items.
  const bool items = id.ends_with("/input_items");
  if (items) {
    id.resize(id.size() - 12);
  }
  std::lock_guard lk(_raw_mu);
  const auto it = _responses.find(id);
  if (it == _responses.end()) {
    send_error(resp, "openai", 404, "invalid_request_error",
               std::format("no stored response '{}'", id));
    return;
  }
  if (req.method == "DELETE") {
    _responses.erase(it);
    std::erase(_responses_order, id);
    send_json(resp, 200, {{"id", id}, {"object", "response.deleted"},
                          {"deleted", true}});
    return;
  }
  if (items) {
    Json data = Json::array();
    for (const auto& m : it->second.messages) {
      if (m.role == "tool") {
        data.push_back({{"type", "function_call_output"},
                        {"call_id", m.call_id},
                        {"output", m.content}});
      } else if (!m.content.empty()) {
        data.push_back({{"type", "message"},
                        {"role", m.role},
                        {"content", Json::array({{{"type",
                                                   m.role == "assistant"
                                                       ? "output_text"
                                                       : "input_text"},
                                                  {"text", m.content}}})}});
      }
    }
    send_json(resp, 200, {{"object", "list"}, {"data", std::move(data)},
                          {"has_more", false}});
    return;
  }
  send_json(resp, 200, it->second.object);
}

// ---- where media goes -------------------------------------------------------------

Result<ProjectId>
Controller::ServeHost::server_project_()
{
  {
    std::lock_guard lk(_mu);
    if (_server_project && _c.project(*_server_project) != nullptr) {
      return *_server_project;
    }
  }
  const fs::path pkg = dir_() / "Server.valtz";
  std::error_code ec;
  // Open already (another window's), else opened, else made.
  for (const auto pid : _c.open_projects()) {
    const auto* p = _c.project(pid);
    if (p != nullptr && fs::equivalent(p->package(), pkg, ec)) {
      std::lock_guard lk(_mu);
      _server_project = pid;
      return pid;
    }
  }
  auto pid = fs::exists(pkg, ec) ? _c.open_project(pkg)
                                 : _c.create_project(pkg, "Valtz Server");
  if (!pid.ok()) {
    return pid.error();
  }
  std::lock_guard lk(_mu);
  _server_project = *pid;
  return *pid;
}

Result<ProjectId>
Controller::ServeHost::results_project_()
{
  std::string where;
  ProjectId front;
  {
    std::lock_guard lk(_mu);
    where = effective_().results;
    front = _front;
  }
  if (where == "front" && !front.is_nil() && _c.project(front) != nullptr) {
    return front;
  }
  return server_project_();
}

Result<AssetId>
Controller::ServeHost::import_(ProjectId pid, std::string_view bytes,
                               const std::string& ext)
{
  project::Project* p = _c.project(pid);
  if (p == nullptr) {
    return make_error(Code::NotFound, msg::kProjectNotOpen);
  }
  const fs::path in = dir_() / "in";
  std::error_code ec;
  fs::create_directories(in, ec);
  const fs::path f = in / (random_hex(8) + "." + ext);
  {
    std::ofstream out(f, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!out) {
      return make_error(Code::Io, "the upload could not be kept");
    }
  }
  CoreWrites adds;
  auto undo = _c.command_(pid, "import", {}, "", {{"count", 1}});
  project::ImportOptions opts;
  opts.placement = project::Placement::Copy;
  auto a = p->import_file(f, opts);
  fs::remove(f, ec);
  if (!a.ok()) {
    return a.error();
  }
  _c.post_("assets.changed", JobId{}, {{"project", pid}, {"asset", a->id},
                                       {"reason", "imported"}});
  return a->id;
}

Result<fs::path>
Controller::ServeHost::exported_(ProjectId pid, AssetId asset,
                                 const std::string& format,
                                 serve::HttpResponder* resp)
{
  const auto* f = engine::export_format(format);
  if (f == nullptr) {
    return make_error(Code::InvalidArgument,
                      std::format("no format '{}'", format));
  }
  const fs::path out = dir_() / "out";
  std::error_code ec;
  fs::create_directories(out, ec);
  ExportRequest er;
  er.project = pid;
  er.asset = asset;
  er.format = format;
  er.destination = out / (random_hex(10) + "." + std::string(f->extension));
  VALTZ_ASSIGN(const JobId job, _c.export_asset(er));
  VALTZ_TRY(ended_(job, resp));
  if (!fs::exists(er.destination, ec)) {
    return make_error(Code::Engine, "the file was not written");
  }
  return er.destination;
}

std::string
Controller::ServeHost::capability_(const fs::path& p)
{
  const std::string k = random_hex(16) + p.extension().string();
  std::lock_guard lk(_mu);
  _files[k] = p;
  return std::format("http://127.0.0.1:{}/v1/files/{}", _port, k);
}

void
Controller::ServeHost::file_(const serve::HttpRequest& req,
                             serve::HttpResponder& resp)
{
  fs::path p;
  {
    std::lock_guard lk(_mu);
    const auto it = _files.find(req.path.substr(10));
    if (it != _files.end()) {
      p = it->second;
    }
  }
  auto bytes = p.empty() ? Result<std::string>(make_error(Code::NotFound,
                                                          "gone"))
                         : read_file(p);
  if (!bytes.ok()) {
    resp.send(404, "text/plain", "no such file\n");
    return;
  }
  resp.send(200, ext_mime(p), std::move(*bytes));
}

// ---- pictures ------------------------------------------------------------------------

void
Controller::ServeHost::images_(const serve::HttpRequest& req,
                               serve::HttpResponder& resp, bool edit)
{
  auto b = body_of(req);
  if (!b.ok()) {
    send_failure(resp, "openai", b.error());
    return;
  }
  auto pid = results_project_();
  if (!pid.ok()) {
    send_failure(resp, "openai", pid.error());
    return;
  }
  const std::string prompt = field(*b, "prompt");
  if (one_line(prompt).empty()) {
    send_error(resp, "openai", 400, "invalid_request_error",
               "a prompt is required");
    return;
  }
  GenerateImageRequest g;
  g.project = *pid;
  g.prompt = prompt;
  g.negative = field(*b, "negative_prompt");
  g.model = media_model(
      _c._catalog, [&](const models::ModelEntry& m) { return _c.ready_(m); },
      field(*b, "model"),
      {edit ? models::Capability::ImageEdit : models::Capability::TextToImage});
  const auto [w, h] = size_of(field(*b, "size"));
  g.width = w;
  g.height = h;
  const std::string q = field(*b, "quality");
  g.preference = q == "low"                    ? "speed"
                 : q == "high" || q == "hd"    ? "quality"
                                               : "balanced";
  g.seed = static_cast<std::int64_t>(number(*b, "seed", -1));
  g.steps = static_cast<int>(number(*b, "steps", 0));
  g.preview = false;
  if (edit) {
    std::vector<AssetId> pics;
    auto add = [&](std::string_view bytes, const std::string& ext) {
      auto a = import_(*pid, bytes, ext);
      if (a.ok()) {
        pics.push_back(*a);
      }
      return a.ok();
    };
    for (const auto& part : b->parts) {
      if (!part.filename.empty() &&
          (part.name == "image" || part.name == "image[]")) {
        add(part.data, mime_ext(part.content_type.empty()
                                    ? fs::path(part.filename)
                                          .extension()
                                          .string()
                                    : part.content_type));
      }
    }
    // JSON: "images": [{"image_url": "data:..."}] or "image": "data:...".
    auto from_url = [&](const std::string& url) {
      if (!url.starts_with("data:")) {
        return;
      }
      const std::size_t comma = url.find(',');
      auto bytes = unbase64(std::string_view(url).substr(comma + 1));
      if (bytes) {
        add(std::string_view(reinterpret_cast<const char*>(bytes->data()),
                             bytes->size()),
            mime_ext(url.substr(5, comma)));
      }
    };
    if (b->json.contains("images") && b->json["images"].is_array()) {
      for (const auto& i : b->json["images"]) {
        from_url(i.is_string() ? i.get<std::string>()
                               : jget<std::string>(i, "image_url", ""));
      }
    }
    if (b->json.contains("image") && b->json["image"].is_string()) {
      from_url(b->json["image"].get<std::string>());
    }
    if (pics.empty()) {
      send_error(resp, "openai", 400, "invalid_request_error",
                 "an edit needs a picture (image)");
      return;
    }
    g.base = pics.front();
    g.references.assign(pics.begin() + 1, pics.end());
    g.mode = "edit";
  }
  const int n = std::clamp(static_cast<int>(number(*b, "n", 1)), 1, 8);
  const std::string fmt = field(*b, "output_format", "png") == "jpeg"
                              ? "jpeg"
                              : "png";
  const bool url = field(*b, "response_format", "b64_json") == "url";
  Json data = Json::array();
  for (int i = 0; i < n; ++i) {
    GenerateImageRequest gi = g;
    if (gi.seed >= 0) {
      gi.seed += i;
    }
    auto job = _c.generate_image(gi);
    if (!job.ok()) {
      send_failure(resp, "openai", job.error());
      return;
    }
    auto asset = made_(*job, &resp);
    if (!asset.ok()) {
      send_failure(resp, "openai", asset.error());
      return;
    }
    auto file = exported_(*pid, *asset, fmt, &resp);
    if (!file.ok()) {
      send_failure(resp, "openai", file.error());
      return;
    }
    Json item = {{"revised_prompt", prompt}};
    if (url) {
      item["url"] = capability_(*file);
    } else {
      auto bytes = read_file(*file);
      if (!bytes.ok()) {
        send_failure(resp, "openai", bytes.error());
        return;
      }
      item["b64_json"] = b64(*bytes);
    }
    item["valtz_asset"] = asset->str();
    data.push_back(std::move(item));
  }
  if (*pid == _server_project.value_or(ProjectId{})) {
    (void)_c.save_project(*pid);
  }
  send_json(resp, 200, {{"created", unix_now()},
                        {"data", std::move(data)},
                        {"output_format", fmt}});
}

// ---- sound -------------------------------------------------------------------------

namespace {

// A sound's answer in the format asked: WAV as made, AAC by export.
std::string
sound_format(const std::string& asked)
{
  return asked == "aac" || asked == "m4a" ? "m4a" : "wav";
}

}  // namespace

void
Controller::ServeHost::speech_(const serve::HttpRequest& req,
                               serve::HttpResponder& resp)
{
  auto b = body_of(req);
  if (!b.ok()) {
    send_failure(resp, "openai", b.error());
    return;
  }
  auto pid = results_project_();
  if (!pid.ok()) {
    send_failure(resp, "openai", pid.error());
    return;
  }
  const std::string input = field(*b, "input");
  if (one_line(input).empty()) {
    send_error(resp, "openai", 400, "invalid_request_error",
               "the words to speak (input) are required");
    return;
  }
  GenerateAudioRequest g;
  g.project = *pid;
  const std::string ins = field(*b, "instructions");
  g.prompt = ins.empty() ? input
                         : "Instruction: " + one_line(ins) + "\n\n" + input;
  // The speech model asked, else the first that speaks here.
  g.model = media_model(
      _c._catalog, [&](const models::ModelEntry& m) { return _c.ready_(m); },
      field(*b, "model"), {models::Capability::TextToSpeech});
  if (g.model.empty()) {
    for (const auto& m : _c._catalog.models()) {
      if (m.has(models::Capability::TextToSpeech) && _c.ready_(m)) {
        g.model = m.id;
        break;
      }
    }
  }
  if (g.model.empty()) {
    send_error(resp, "openai", 404, "not_found_error",
               "no speech model is downloaded (MOSS-TTS, Drama 3)",
               "model_not_found");
    return;
  }
  // A voice to clone: a sound as a data URL (Valtz's own field).
  const std::string voice = field(*b, "voice");
  if (voice.starts_with("data:")) {
    const std::size_t comma = voice.find(',');
    if (auto bytes = unbase64(std::string_view(voice).substr(comma + 1))) {
      auto a = import_(*pid,
                       std::string_view(
                           reinterpret_cast<const char*>(bytes->data()),
                           bytes->size()),
                       mime_ext(voice.substr(5, comma)));
      if (a.ok()) {
        g.voice = *a;
      }
    }
  }
  g.seed = static_cast<std::int64_t>(number(*b, "seed", -1));
  auto job = _c.generate_audio(g);
  if (!job.ok()) {
    send_failure(resp, "openai", job.error());
    return;
  }
  auto asset = made_(*job, &resp);
  if (!asset.ok()) {
    send_failure(resp, "openai", asset.error());
    return;
  }
  auto file = exported_(*pid, *asset,
                        sound_format(field(*b, "response_format", "wav")),
                        &resp);
  if (!file.ok()) {
    send_failure(resp, "openai", file.error());
    return;
  }
  auto bytes = read_file(*file);
  if (!bytes.ok()) {
    send_failure(resp, "openai", bytes.error());
    return;
  }
  resp.send(200, ext_mime(*file), std::move(*bytes),
            {{"X-Valtz-Asset", asset->str()}});
}

void
Controller::ServeHost::music_(const serve::HttpRequest& req,
                              serve::HttpResponder& resp)
{
  auto b = body_of(req);
  if (!b.ok()) {
    send_failure(resp, "openai", b.error());
    return;
  }
  auto pid = results_project_();
  if (!pid.ok()) {
    send_failure(resp, "openai", pid.error());
    return;
  }
  GenerateAudioRequest g;
  g.project = *pid;
  g.prompt = field(*b, "prompt");
  g.lyrics = field(*b, "lyrics");
  if (one_line(g.prompt).empty() && one_line(g.lyrics).empty()) {
    send_error(resp, "openai", 400, "invalid_request_error",
               "a prompt (the style) or lyrics are required");
    return;
  }
  g.model = media_model(
      _c._catalog, [&](const models::ModelEntry& m) { return _c.ready_(m); },
      field(*b, "model"), {models::Capability::TextToAudio});
  g.max_seconds = number(*b, "duration", 0);
  g.seed = static_cast<std::int64_t>(number(*b, "seed", -1));
  auto job = _c.generate_audio(g);
  if (!job.ok()) {
    send_failure(resp, "openai", job.error());
    return;
  }
  auto asset = made_(*job, &resp);
  if (!asset.ok()) {
    send_failure(resp, "openai", asset.error());
    return;
  }
  auto file = exported_(*pid, *asset,
                        sound_format(field(*b, "response_format", "wav")),
                        &resp);
  if (!file.ok()) {
    send_failure(resp, "openai", file.error());
    return;
  }
  auto bytes = read_file(*file);
  if (!bytes.ok()) {
    send_failure(resp, "openai", bytes.error());
    return;
  }
  resp.send(200, ext_mime(*file), std::move(*bytes),
            {{"X-Valtz-Asset", asset->str()}});
}

void
Controller::ServeHost::transcribe_(const serve::HttpRequest& req,
                                   serve::HttpResponder& resp)
{
  auto b = body_of(req);
  if (!b.ok()) {
    send_failure(resp, "openai", b.error());
    return;
  }
  const auto* file = serve::form_field(b->parts, "file");
  if (file == nullptr || file->data.empty()) {
    send_error(resp, "openai", 400, "invalid_request_error",
               "a sound (file) is required");
    return;
  }
  auto pid = results_project_();
  if (!pid.ok()) {
    send_failure(resp, "openai", pid.error());
    return;
  }
  std::string ext = fs::path(file->filename).extension().string();
  ext = ext.empty() ? mime_ext(file->content_type) : ext.substr(1);
  auto sound = import_(*pid, file->data, ext);
  if (!sound.ok()) {
    send_failure(resp, "openai", sound.error());
    return;
  }
  AssetOpRequest op;
  op.project = *pid;
  op.asset = *sound;
  op.operation = "transcribe";
  op.model = media_model(
      _c._catalog, [&](const models::ModelEntry& m) { return _c.ready_(m); },
      field(*b, "model"), {models::Capability::Transcribe});
  if (op.model.empty()) {
    op.model = "auto";
  }
  if (const std::string lang = field(*b, "language"); !lang.empty()) {
    op.options["language"] = lang;
  }
  auto r = _c.run_asset_operation(op);
  if (!r.ok() || r->made.empty()) {
    send_failure(resp, "openai",
                 r.ok() ? make_error(Code::Engine, "nothing was made")
                        : r.error());
    return;
  }
  if (auto d = ended_(r->job, &resp); !d.ok()) {
    send_failure(resp, "openai", d.error());
    return;
  }
  const project::Project* p = _c.project(*pid);
  auto v = p ? p->version(r->made.front())
             : Result<project::AssetVersion>(
                   make_error(Code::NotFound, "gone"));
  if (!v.ok()) {
    send_failure(resp, "openai", v.error());
    return;
  }
  const Json t = jget(v->outputs, "transcript", Json::object());
  std::string text;
  Json segments = Json::array();
  std::string language;
  int n = 0;
  for (const auto& l : jget(t, "lines", Json::array())) {
    const std::string words = jget<std::string>(l, "text", "");
    if (!text.empty()) {
      text += " ";
    }
    text += words;
    if (language.empty()) {
      language = jget<std::string>(l, "language", "");
    }
    segments.push_back({{"id", n++},
                        {"start", jget(l, "start", 0.0)},
                        {"end", jget(l, "end", 0.0)},
                        {"text", words}});
  }
  const std::string format = field(*b, "response_format", "json");
  if (format == "text") {
    resp.send(200, "text/plain; charset=utf-8", text + "\n");
    return;
  }
  auto stamp = [](double s, char sep) {
    const int ms = static_cast<int>(s * 1000 + 0.5);
    return std::format("{:02}:{:02}:{:02}{}{:03}", ms / 3600000,
                       ms / 60000 % 60, ms / 1000 % 60, sep, ms % 1000);
  };
  if (format == "srt" || format == "vtt") {
    std::string out = format == "vtt" ? "WEBVTT\n\n" : "";
    int i = 0;
    for (const auto& sg : segments) {
      const char sep = format == "vtt" ? '.' : ',';
      if (format == "srt") {
        out += std::format("{}\n", ++i);
      }
      out += stamp(jget(sg, "start", 0.0), sep) + " --> " +
             stamp(jget(sg, "end", 0.0), sep) + "\n" +
             jget<std::string>(sg, "text", "") + "\n\n";
    }
    resp.send(200, "text/plain; charset=utf-8", out);
    return;
  }
  Json out = {{"text", text}};
  if (format == "verbose_json") {
    out["language"] = language;
    out["duration"] = jget(t, "seconds", 0.0);
    out["segments"] = std::move(segments);
  }
  out["valtz_asset"] = r->made.front().str();
  send_json(resp, 200, out);
}

// ---- clips ------------------------------------------------------------------------

namespace {

Json
video_json(const std::string& id, const std::string& model,
           const std::string& status, double progress, std::int64_t created,
           const std::string& size, double seconds, const std::string& error)
{
  Json j = {{"id", id},
            {"object", "video"},
            {"model", model},
            {"status", status},
            {"progress", static_cast<int>(progress)},
            {"created_at", created},
            {"size", size},
            {"seconds", std::format("{:g}", seconds)},
            {"quality", "standard"},
            {"remixed_from_video_id", nullptr}};
  j["error"] = error.empty() ? Json(nullptr)
                             : Json{{"code", "generation_failed"},
                                    {"message", error}};
  return j;
}

}  // namespace

void
Controller::ServeHost::videos_(const serve::HttpRequest& req,
                               serve::HttpResponder& resp)
{
  const std::string rest = req.path.size() > 10 ? req.path.substr(11) : "";
  auto as_json = [&](const Video& v) {
    return video_json(v.id, v.model, v.status, v.progress, v.created, v.size,
                      v.seconds, v.error);
  };
  if (req.method == "GET" && rest.empty()) {
    Json data = Json::array();
    std::lock_guard lk(_mu);
    for (const auto& [id, v] : _videos) {
      data.push_back(as_json(*v));
    }
    send_json(resp, 200, {{"object", "list"}, {"data", std::move(data)}});
    return;
  }
  if (!rest.empty()) {
    const std::size_t slash = rest.find('/');
    const std::string id = rest.substr(0, slash);
    const std::string what = slash == std::string::npos
                                 ? std::string()
                                 : rest.substr(slash + 1);
    std::shared_ptr<Video> v;
    {
      std::lock_guard lk(_mu);
      const auto it = _videos.find(id);
      if (it != _videos.end()) {
        v = it->second;
      }
    }
    if (!v) {
      send_error(resp, "openai", 404, "not_found_error",
                 std::format("no video '{}'", id));
      return;
    }
    if (req.method == "DELETE") {
      (void)_c.cancel(v->job, "the server's client (DELETE)");
      {
        std::lock_guard lk(_mu);
        _videos.erase(id);
      }
      send_json(resp, 200, {{"id", id}, {"object", "video.deleted"},
                            {"deleted", true}});
      return;
    }
    if (what == "content") {
      Video snap;
      {
        std::lock_guard lk(_mu);
        snap = *v;
      }
      if (snap.status != "completed") {
        send_error(resp, "openai", 409, "invalid_request_error",
                   std::format("the video is {}", snap.status));
        return;
      }
      fs::path p = snap.mp4;
      if (req.param("variant") == "thumbnail" && snap.asset) {
        auto t = _c.thumbnail(snap.project, *snap.asset, 1024);
        if (t.ok()) {
          p = *t;
        }
      }
      auto bytes = read_file(p);
      if (!bytes.ok()) {
        send_failure(resp, "openai", bytes.error());
        return;
      }
      resp.send(200, ext_mime(p), std::move(*bytes));
      return;
    }
    std::lock_guard lk(_mu);
    send_json(resp, 200, as_json(*v));
    return;
  }
  if (req.method != "POST") {
    send_error(resp, "openai", 405, "invalid_request_error", "POST");
    return;
  }
  auto b = body_of(req);
  if (!b.ok()) {
    send_failure(resp, "openai", b.error());
    return;
  }
  auto pid = results_project_();
  if (!pid.ok()) {
    send_failure(resp, "openai", pid.error());
    return;
  }
  GenerateVideoRequest g;
  g.project = *pid;
  g.prompt = field(*b, "prompt");
  if (one_line(g.prompt).empty()) {
    send_error(resp, "openai", 400, "invalid_request_error",
               "a prompt is required");
    return;
  }
  g.model = media_model(
      _c._catalog, [&](const models::ModelEntry& m) { return _c.ready_(m); },
      field(*b, "model"),
      {models::Capability::TextToVideo, models::Capability::ReferenceToVideo});
  const std::string size = field(*b, "size");
  const auto [w, h] = size_of(size);
  g.width = w;
  g.height = h;
  const double seconds = number(*b, "seconds", 0);
  if (seconds > 0) {
    g.frames = static_cast<int>(seconds * 24 + 0.5);
  }
  g.seed = static_cast<std::int64_t>(number(*b, "seed", -1));
  const std::string q = field(*b, "quality");
  g.preference = q == "low" || q == "fast"   ? "speed"
                 : q == "high" || q == "hd"  ? "quality"
                                             : "balanced";
  g.preview = false;
  // A picture it opens on: input_reference -- a file, or a data URL.
  auto picture = [&](const char* name) -> std::optional<AssetId> {
    if (const auto* f = serve::form_field(b->parts, name);
        f != nullptr && !f->filename.empty()) {
      std::string ext = fs::path(f->filename).extension().string();
      ext = ext.empty() ? mime_ext(f->content_type) : ext.substr(1);
      if (auto a = import_(*pid, f->data, ext); a.ok()) {
        return *a;
      }
    }
    const std::string url = field(*b, name);
    if (url.starts_with("data:")) {
      const std::size_t comma = url.find(',');
      if (auto bytes = unbase64(std::string_view(url).substr(comma + 1))) {
        auto a = import_(*pid,
                         std::string_view(
                             reinterpret_cast<const char*>(bytes->data()),
                             bytes->size()),
                         mime_ext(url.substr(5, comma)));
        if (a.ok()) {
          return *a;
        }
      }
    }
    return std::nullopt;
  };
  g.first = picture("input_reference");
  g.last = picture("last_frame");
  auto job = _c.generate_video(g);
  if (!job.ok()) {
    send_failure(resp, "openai", job.error());
    return;
  }
  auto v = std::make_shared<Video>();
  v->id = "video_" + random_hex(12);
  v->model = g.model.empty() ? "auto" : g.model;
  v->prompt = g.prompt;
  v->size = size;
  v->seconds = seconds;
  v->created = unix_now();
  v->project = *pid;
  v->job = *job;
  {
    std::lock_guard lk(_mu);
    _videos[v->id] = v;
  }
  // Followed to its end, then written as MP4, on a thread of its own.
  {
    std::lock_guard lk(_bg_mu);
    _bg.emplace_back([this, v] {
      auto asset = made_(v->job, nullptr);
      if (!asset.ok()) {
        std::lock_guard lk(_mu);
        v->status = "failed";
        v->error = asset.error().message;
        return;
      }
      auto mp4 = exported_(v->project, *asset, "h264", nullptr);
      std::lock_guard lk(_mu);
      v->asset = *asset;
      if (!mp4.ok()) {
        v->status = "failed";
        v->error = mp4.error().message;
        return;
      }
      v->mp4 = *mp4;
      v->status = "completed";
      v->progress = 100;
    });
  }
  std::lock_guard lk(_mu);
  send_json(resp, 200, as_json(*v));
}

}  // namespace valtz
