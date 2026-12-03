#include "valtz/serve/wire.h"

#include "valtz/base/text.h"

#include <algorithm>
#include <format>
#include <map>

namespace valtz::serve {

namespace fs = std::filesystem;

namespace {

// "data:image/png;base64,...." into its bytes and type.
Result<std::pair<std::string, std::string>>
data_url(std::string_view url)
{
  if (!url.starts_with("data:")) {
    return make_error(Code::InvalidArgument,
                      "a picture by URL is not fetched: send it as a data "
                      "URL (data:image/png;base64,...)");
  }
  const std::size_t comma = url.find(',');
  if (comma == std::string_view::npos) {
    return make_error(Code::InvalidArgument, "a data URL without data");
  }
  const std::string_view meta = url.substr(5, comma - 5);
  if (meta.find(";base64") == std::string_view::npos) {
    return make_error(Code::InvalidArgument, "a data URL not in base64");
  }
  std::string mime(meta.substr(0, meta.find(';')));
  auto bytes = unbase64(url.substr(comma + 1));
  if (!bytes) {
    return make_error(Code::InvalidArgument, "a data URL's base64 is bad");
  }
  return std::pair{std::string(bytes->begin(), bytes->end()), mime};
}

Result<fs::path>
image_of(const SaveImage& save, std::string_view bytes, std::string_view mime)
{
  if (!save) {
    return make_error(Code::Unsupported, "pictures are not read here");
  }
  return save(bytes, mime);
}

std::string
arguments_text(const Json& a)
{
  if (a.is_object() && a.size() == 1 && a.contains("_raw") &&
      a["_raw"].is_string()) {
    return a["_raw"].get<std::string>();
  }
  return to_text(a.is_null() ? Json::object() : a);
}

Json
parse_arguments(const Json& v)
{
  if (v.is_object()) {
    return v;
  }
  if (v.is_string()) {
    const std::string s = v.get<std::string>();
    if (s.empty()) {
      return Json::object();
    }
    Json j = Json::parse(s, nullptr, false);
    if (!j.is_discarded() && j.is_object()) {
      return j;
    }
    return Json{{"_raw", s}};
  }
  return Json::object();
}

// The text of an OpenAI content (string or parts); its pictures saved.
Status
openai_content(const Json& c, agent::Message& m, const SaveImage& save)
{
  if (c.is_string()) {
    m.content = c.get<std::string>();
    return ok_status();
  }
  if (!c.is_array()) {
    return ok_status();
  }
  for (const auto& part : c) {
    const std::string type = jget<std::string>(part, "type", "");
    if (type == "text" || type == "input_text") {
      if (!m.content.empty()) {
        m.content += "\n";
      }
      m.content += jget<std::string>(part, "text", "");
    } else if (type == "image_url" || type == "input_image") {
      const Json iu = jget(part, "image_url", Json());
      const std::string url = iu.is_string()
                                  ? iu.get<std::string>()
                                  : jget<std::string>(iu, "url", "");
      VALTZ_ASSIGN(auto bm, data_url(url));
      VALTZ_ASSIGN(auto p, image_of(save, bm.first, bm.second));
      m.images.push_back(std::move(p));
    }
    // Audio and files are not read by the helpers: left out.
  }
  return ok_status();
}

std::string
anthropic_text(const Json& c)
{
  if (c.is_string()) {
    return c.get<std::string>();
  }
  std::string out;
  if (c.is_array()) {
    for (const auto& b : c) {
      if (jget<std::string>(b, "type", "") == "text") {
        if (!out.empty()) {
          out += "\n";
        }
        out += jget<std::string>(b, "text", "");
      }
    }
  }
  return out;
}

Result<fs::path>
anthropic_image(const Json& block, const SaveImage& save)
{
  const Json src = jget(block, "source", Json::object());
  const std::string st = jget<std::string>(src, "type", "");
  if (st == "base64") {
    auto bytes = unbase64(jget<std::string>(src, "data", ""));
    if (!bytes) {
      return make_error(Code::InvalidArgument, "a picture's base64 is bad");
    }
    return image_of(save, std::string(bytes->begin(), bytes->end()),
                    jget<std::string>(src, "media_type", "image/png"));
  }
  if (st == "url") {
    VALTZ_ASSIGN(auto bm, data_url(jget<std::string>(src, "url", "")));
    return image_of(save, bm.first, bm.second);
  }
  return make_error(Code::InvalidArgument,
                    std::format("a picture source '{}' is not read", st));
}

void
common_sampling(const Json& b, ChatRequest& r)
{
  if (b.contains("temperature") && b["temperature"].is_number()) {
    r.temperature = b["temperature"].get<double>();
  }
  if (b.contains("top_p") && b["top_p"].is_number()) {
    r.top_p = b["top_p"].get<double>();
  }
  if (b.contains("top_k") && b["top_k"].is_number()) {
    r.top_k = b["top_k"].get<int>();
  }
  if (b.contains("seed") && b["seed"].is_number_integer()) {
    r.seed = b["seed"].get<std::int64_t>();
  }
}

std::string
finish_openai(const agent::Reply& r)
{
  if (!r.calls.empty()) {
    return "tool_calls";
  }
  return r.finish == "length" ? "length" : "stop";
}

std::string
finish_anthropic(const agent::Reply& r)
{
  if (!r.calls.empty()) {
    return "tool_use";
  }
  return r.finish == "length" ? "max_tokens" : "end_turn";
}

}  // namespace

// ---- requests ------------------------------------------------------------

Result<ChatRequest>
openai_chat_request(const Json& b, const SaveImage& save)
{
  if (!b.is_object() || !b.contains("messages") ||
      !b["messages"].is_array()) {
    return make_error(Code::InvalidArgument, "messages are missing");
  }
  ChatRequest r;
  r.api = "openai";
  r.model = jget<std::string>(b, "model", "");
  r.stream = jget(b, "stream", false);
  r.stream_usage = jget(jget(b, "stream_options", Json::object()),
                        "include_usage", false);
  r.max_tokens = jget(b, "max_completion_tokens",
                      jget(b, "max_tokens", 0));
  common_sampling(b, r);
  if (const Json st = jget(b, "stop", Json()); st.is_string()) {
    r.stop.push_back(st.get<std::string>());
  } else if (st.is_array()) {
    for (const auto& s : st) {
      if (s.is_string()) {
        r.stop.push_back(s.get<std::string>());
      }
    }
  }
  r.reasoning_effort = jget<std::string>(b, "reasoning_effort", "");
  if (!r.reasoning_effort.empty()) {
    r.thinking = r.reasoning_effort != "none" &&
                 r.reasoning_effort != "minimal";
  }
  for (const auto& t : jget(b, "tools", Json::array())) {
    if (jget<std::string>(t, "type", "function") != "function") {
      continue;
    }
    const Json f = jget(t, "function", Json::object());
    agent::ToolSpec spec;
    spec.name = jget<std::string>(f, "name", "");
    spec.description = jget<std::string>(f, "description", "");
    spec.parameters = jget(f, "parameters", Json::object());
    if (!spec.name.empty()) {
      r.tools.push_back(std::move(spec));
    }
  }
  if (const Json tc = jget(b, "tool_choice", Json()); tc.is_string()) {
    r.tool_choice = tc.get<std::string>();
  } else if (tc.is_object()) {
    r.tool_choice = jget<std::string>(jget(tc, "function", Json::object()),
                                      "name", "auto");
  }
  for (const auto& m : b["messages"]) {
    agent::Message msg;
    std::string role = jget<std::string>(m, "role", "user");
    if (role == "developer") {
      role = "system";
    }
    msg.role = role;
    if (role == "tool") {
      msg.call_id = jget<std::string>(m, "tool_call_id", "");
      msg.name = jget<std::string>(m, "name", "");
      // A tool's pictures go into a user message after it: the helper's
      // template reads pictures in a user's turn.
      agent::Message pics{.role = "user"};
      VALTZ_TRY(openai_content(jget(m, "content", Json()), pics, save));
      msg.content = pics.content;
      r.messages.push_back(std::move(msg));
      if (!pics.images.empty()) {
        pics.content = "[The pictures the tool result above returned.]";
        r.messages.push_back(std::move(pics));
      }
      continue;
    }
    VALTZ_TRY(openai_content(jget(m, "content", Json()), msg, save));
    for (const auto& c : jget(m, "tool_calls", Json::array())) {
      const Json f = jget(c, "function", Json::object());
      agent::ToolCall call;
      call.id = jget<std::string>(c, "id", "");
      call.name = jget<std::string>(f, "name", "");
      call.arguments = parse_arguments(jget(f, "arguments", Json()));
      msg.calls.push_back(std::move(call));
    }
    // Reasoning a harness sends back is not given to the model again.
    r.messages.push_back(std::move(msg));
  }
  if (r.messages.empty()) {
    return make_error(Code::InvalidArgument, "messages are empty");
  }
  return r;
}

Result<ChatRequest>
anthropic_messages_request(const Json& b, const SaveImage& save)
{
  if (!b.is_object() || !b.contains("messages") ||
      !b["messages"].is_array()) {
    return make_error(Code::InvalidArgument, "messages: field required");
  }
  ChatRequest r;
  r.api = "anthropic";
  r.model = jget<std::string>(b, "model", "");
  r.stream = jget(b, "stream", false);
  r.max_tokens = jget(b, "max_tokens", 0);
  common_sampling(b, r);
  for (const auto& s : jget(b, "stop_sequences", Json::array())) {
    if (s.is_string()) {
      r.stop.push_back(s.get<std::string>());
    }
  }
  if (const Json th = jget(b, "thinking", Json()); th.is_object()) {
    r.thinking = jget<std::string>(th, "type", "") == "enabled" ||
                 jget<std::string>(th, "type", "") == "adaptive";
  }
  for (const auto& t : jget(b, "tools", Json::array())) {
    // A server tool (web search, code execution) has no schema: left out.
    if (!t.contains("input_schema")) {
      continue;
    }
    agent::ToolSpec spec;
    spec.name = jget<std::string>(t, "name", "");
    spec.description = jget<std::string>(t, "description", "");
    spec.parameters = jget(t, "input_schema", Json::object());
    if (!spec.name.empty()) {
      r.tools.push_back(std::move(spec));
    }
  }
  if (const Json tc = jget(b, "tool_choice", Json()); tc.is_object()) {
    const std::string type = jget<std::string>(tc, "type", "auto");
    r.tool_choice = type == "any"    ? "required"
                    : type == "tool" ? jget<std::string>(tc, "name", "auto")
                                     : type;
  }
  if (const std::string sys = anthropic_text(jget(b, "system", Json()));
      !sys.empty()) {
    r.messages.push_back({.role = "system", .content = sys});
  }
  for (const auto& m : b["messages"]) {
    const std::string role = jget<std::string>(m, "role", "user");
    const Json content = jget(m, "content", Json());
    if (content.is_string()) {
      r.messages.push_back({.role = role,
                            .content = content.get<std::string>()});
      continue;
    }
    agent::Message msg{.role = role};
    // A user's tool results come first, each a tool message; its words
    // and pictures after them.
    std::vector<agent::Message> results;
    agent::Message pics{.role = "user"};
    for (const auto& block : content) {
      const std::string type = jget<std::string>(block, "type", "");
      if (type == "text") {
        if (!msg.content.empty()) {
          msg.content += "\n";
        }
        msg.content += jget<std::string>(block, "text", "");
      } else if (type == "image") {
        VALTZ_ASSIGN(auto p, anthropic_image(block, save));
        msg.images.push_back(std::move(p));
      } else if (type == "tool_use") {
        agent::ToolCall call;
        call.id = jget<std::string>(block, "id", "");
        call.name = jget<std::string>(block, "name", "");
        call.arguments = jget(block, "input", Json::object());
        msg.calls.push_back(std::move(call));
      } else if (type == "tool_result") {
        agent::Message res{.role = "tool"};
        res.call_id = jget<std::string>(block, "tool_use_id", "");
        const Json rc = jget(block, "content", Json());
        res.content = anthropic_text(rc);
        if (jget(block, "is_error", false)) {
          res.content = "Error: " + res.content;
        }
        if (rc.is_array()) {
          for (const auto& x : rc) {
            if (jget<std::string>(x, "type", "") == "image") {
              VALTZ_ASSIGN(auto p, anthropic_image(x, save));
              pics.images.push_back(std::move(p));
            }
          }
        }
        results.push_back(std::move(res));
      }
      // thinking, redacted_thinking, documents: not given to the model.
    }
    for (auto& x : results) {
      r.messages.push_back(std::move(x));
    }
    if (!pics.images.empty()) {
      pics.content = "[The pictures the tool results above returned.]";
      r.messages.push_back(std::move(pics));
    }
    if (!msg.content.empty() || !msg.images.empty() || !msg.calls.empty()) {
      r.messages.push_back(std::move(msg));
    }
  }
  if (r.messages.empty()) {
    return make_error(Code::InvalidArgument, "messages: at least one");
  }
  return r;
}

// ---- the answer filter -------------------------------------------------------

namespace {

constexpr std::string_view kThinkOpen = "<think>";
constexpr std::string_view kThinkClose = "</think>";
constexpr std::string_view kCallOpeners[] = {
    "<tool_call>", "<function=", "<｜DSML｜", "[TOOL_CALLS]",
    "<|tool_call", "<tool_calls>"};

// How much of `buf`'s end may begin one of `markers`: held back.
std::size_t
held_tail(std::string_view buf, std::initializer_list<std::string_view> ms)
{
  std::size_t keep = 0;
  for (const auto m : ms) {
    for (std::size_t n = std::min(m.size() - 1, buf.size()); n > keep; --n) {
      if (buf.substr(buf.size() - n) == m.substr(0, n)) {
        keep = n;
        break;
      }
    }
  }
  return keep;
}

}  // namespace

AnswerFilter::Out
AnswerFilter::feed(std::string_view piece)
{
  _buf.append(piece);
  return drain_(false);
}

AnswerFilter::Out
AnswerFilter::flush()
{
  return drain_(true);
}

AnswerFilter::Out
AnswerFilter::drain_(bool final)
{
  Out out;
  for (;;) {
    if (_mode == Mode::Call) {
      _buf.clear();
      return out;
    }
    if (_mode == Mode::Think) {
      const std::size_t e = _buf.find(kThinkClose);
      if (e != std::string::npos) {
        out.thinking += _buf.substr(0, e);
        _buf.erase(0, e + kThinkClose.size());
        _mode = Mode::Text;
        continue;
      }
      const std::size_t keep = final ? 0 : held_tail(_buf, {kThinkClose});
      out.thinking += _buf.substr(0, _buf.size() - keep);
      _buf.erase(0, _buf.size() - keep);
      return out;
    }
    // Text: the first marker in it.
    std::size_t at = std::string::npos;
    bool think = false;
    if (const std::size_t t = _buf.find(kThinkOpen); t != std::string::npos) {
      at = t;
      think = true;
    }
    for (const auto m : kCallOpeners) {
      if (const std::size_t c = _buf.find(m); c != std::string::npos &&
                                              c < at) {
        at = c;
        think = false;
      }
    }
    if (at != std::string::npos) {
      out.text += _buf.substr(0, at);
      if (think) {
        _buf.erase(0, at + kThinkOpen.size());
        _mode = Mode::Think;
        continue;
      }
      _mode = Mode::Call;
      continue;
    }
    std::size_t keep = 0;
    if (!final) {
      keep = held_tail(_buf, {kThinkOpen});
      for (const auto m : kCallOpeners) {
        keep = std::max(keep, held_tail(_buf, {m}));
      }
    }
    out.text += _buf.substr(0, _buf.size() - keep);
    _buf.erase(0, _buf.size() - keep);
    return out;
  }
}

// ---- replies ---------------------------------------------------------------

Spoken
split_reasoning(std::string_view c)
{
  Spoken s;
  const std::size_t a = c.find("<think>");
  if (a == std::string_view::npos) {
    // A template that opened the block itself: its close alone.
    const std::size_t e = c.find("</think>");
    if (e == std::string_view::npos) {
      s.text = std::string(c);
      return s;
    }
    s.reasoning = std::string(c.substr(0, e));
    s.text = std::string(c.substr(e + 8));
  } else {
    const std::size_t e = c.find("</think>", a);
    s.text = std::string(c.substr(0, a));
    if (e == std::string_view::npos) {
      s.reasoning = std::string(c.substr(a + 7));
    } else {
      s.reasoning = std::string(c.substr(a + 7, e - a - 7));
      s.text += std::string(c.substr(e + 8));
    }
  }
  auto strip = [](std::string& x) {
    const auto b = x.find_first_not_of(" \t\r\n");
    const auto e = x.find_last_not_of(" \t\r\n");
    x = b == std::string::npos ? std::string() : x.substr(b, e - b + 1);
  };
  strip(s.reasoning);
  strip(s.text);
  return s;
}

Usage
usage_of(const agent::Reply& r)
{
  Usage u;
  const auto pre = jget<std::int64_t>(r.usage, "prefilled", 0);
  const auto reused = jget<std::int64_t>(r.usage, "reused", 0);
  u.cached = reused;
  u.input = pre + reused;
  u.output = jget<std::int64_t>(r.usage, "decoded", 0);
  return u;
}

Json
openai_completion(const std::string& id, const std::string& model,
                  std::int64_t created, const agent::Reply& r,
                  bool with_reasoning)
{
  const Spoken sp = split_reasoning(r.content);
  Json msg = {{"role", "assistant"}};
  msg["content"] = sp.text.empty() && !r.calls.empty() ? Json(nullptr)
                                                       : Json(sp.text);
  if (with_reasoning && !sp.reasoning.empty()) {
    msg["reasoning_content"] = sp.reasoning;
  }
  if (!r.calls.empty()) {
    Json calls = Json::array();
    for (const auto& c : r.calls) {
      calls.push_back({{"id", c.id},
                       {"type", "function"},
                       {"function", {{"name", c.name},
                                     {"arguments",
                                      arguments_text(c.arguments)}}}});
    }
    msg["tool_calls"] = std::move(calls);
  }
  const Usage u = usage_of(r);
  return {{"id", id},
          {"object", "chat.completion"},
          {"created", created},
          {"model", model},
          {"choices", Json::array({{{"index", 0},
                                    {"message", std::move(msg)},
                                    {"finish_reason", finish_openai(r)}}})},
          {"usage", {{"prompt_tokens", u.input},
                     {"completion_tokens", u.output},
                     {"total_tokens", u.input + u.output},
                     {"prompt_tokens_details",
                      {{"cached_tokens", u.cached}}}}}};
}

Json
anthropic_message(const std::string& id, const std::string& model,
                  const agent::Reply& r, bool with_thinking)
{
  const Spoken sp = split_reasoning(r.content);
  Json content = Json::array();
  if (with_thinking && !sp.reasoning.empty()) {
    content.push_back({{"type", "thinking"},
                       {"thinking", sp.reasoning},
                       {"signature", ""}});
  }
  if (!sp.text.empty()) {
    content.push_back({{"type", "text"}, {"text", sp.text}});
  }
  for (const auto& c : r.calls) {
    Json input = c.arguments.is_object() ? c.arguments : Json::object();
    content.push_back({{"type", "tool_use"},
                       {"id", c.id},
                       {"name", c.name},
                       {"input", std::move(input)}});
  }
  const Usage u = usage_of(r);
  return {{"id", id},
          {"type", "message"},
          {"role", "assistant"},
          {"model", model},
          {"content", std::move(content)},
          {"stop_reason", finish_anthropic(r)},
          {"stop_sequence", nullptr},
          {"usage", {{"input_tokens", u.input - u.cached},
                     {"cache_read_input_tokens", u.cached},
                     {"cache_creation_input_tokens", 0},
                     {"output_tokens", u.output}}}};
}

Json
api_error(std::string_view api, std::string_view type,
          const std::string& message, std::string_view code)
{
  if (api == "anthropic") {
    return {{"type", "error"},
            {"error", {{"type", std::string(type)}, {"message", message}}}};
  }
  Json e = {{"message", message}, {"type", std::string(type)},
            {"param", nullptr}};
  e["code"] = code.empty() ? Json(nullptr) : Json(std::string(code));
  return {{"error", std::move(e)}};
}

Json
context_full_error(std::string_view api, std::int64_t limit)
{
  if (api == "anthropic") {
    return api_error(api, "invalid_request_error",
                     std::format("prompt is too long: more than {} tokens, "
                                 "this model's context here",
                                 limit));
  }
  return api_error(api, "invalid_request_error",
                   std::format("This model's maximum context length is {} "
                               "tokens here; the messages are longer.",
                               limit),
                   "context_length_exceeded");
}

std::string
sse(const Json& data, std::string_view event)
{
  std::string s;
  if (!event.empty()) {
    s = std::format("event: {}\n", event);
  }
  s += "data: " + to_text(data) + "\n\n";
  return s;
}

// ---- streams -----------------------------------------------------------------

namespace {

class OpenAiStream final : public ChatStream {
public:
  OpenAiStream(std::string id, std::string model, std::int64_t created,
               bool usage)
    : _id(std::move(id)), _model(std::move(model)), _created(created),
      _usage(usage) {}

  std::string
  begin(std::int64_t) override
  {
    return chunk({{"role", "assistant"}, {"content", ""}}, nullptr);
  }

  std::string
  text(std::string_view d) override
  {
    return d.empty() ? std::string()
                     : chunk({{"content", std::string(d)}}, nullptr);
  }

  std::string
  thinking(std::string_view d) override
  {
    return d.empty() ? std::string()
                     : chunk({{"reasoning_content", std::string(d)}},
                             nullptr);
  }

  std::string
  finish(const agent::Reply& r, std::string_view said,
         bool with_reasoning) override
  {
    std::string out;
    const Spoken sp = split_reasoning(r.content);
    if (with_reasoning && !sp.reasoning.empty() && said.empty() &&
        !_reasoned) {
      out += thinking(sp.reasoning);
    }
    // The words not streamed (a stream that held some back).
    if (sp.text.size() > said.size() && sp.text.starts_with(said)) {
      out += text(std::string_view(sp.text).substr(said.size()));
    }
    for (std::size_t i = 0; i < r.calls.size(); ++i) {
      const auto& c = r.calls[i];
      Json tc = {{"index", i},
                 {"id", c.id},
                 {"type", "function"},
                 {"function", {{"name", c.name},
                               {"arguments", arguments_text(c.arguments)}}}};
      out += chunk({{"tool_calls", Json::array({std::move(tc)})}}, nullptr);
    }
    out += chunk(Json::object(), finish_openai(r));
    if (_usage) {
      const Usage u = usage_of(r);
      Json j = base();
      j["choices"] = Json::array();
      j["usage"] = {{"prompt_tokens", u.input},
                    {"completion_tokens", u.output},
                    {"total_tokens", u.input + u.output},
                    {"prompt_tokens_details", {{"cached_tokens", u.cached}}}};
      out += sse(j);
    }
    out += "data: [DONE]\n\n";
    return out;
  }

  std::string
  error(const Json& body) override
  {
    return sse(body) + "data: [DONE]\n\n";
  }

  std::string ping() override { return ": ping\n\n"; }

private:
  Json
  base() const
  {
    return {{"id", _id},
            {"object", "chat.completion.chunk"},
            {"created", _created},
            {"model", _model}};
  }

  std::string
  chunk(Json delta, Json finish)
  {
    if (delta.contains("reasoning_content")) {
      _reasoned = true;
    }
    Json j = base();
    j["choices"] = Json::array({{{"index", 0},
                                 {"delta", std::move(delta)},
                                 {"finish_reason", std::move(finish)}}});
    return sse(j);
  }

  std::string  _id;
  std::string  _model;
  std::int64_t _created;
  bool         _usage;
  bool         _reasoned = false;
};

class AnthropicStream final : public ChatStream {
public:
  AnthropicStream(std::string id, std::string model)
    : _id(std::move(id)), _model(std::move(model)) {}

  std::string
  begin(std::int64_t input) override
  {
    return sse({{"type", "message_start"},
                {"message", {{"id", _id},
                             {"type", "message"},
                             {"role", "assistant"},
                             {"model", _model},
                             {"content", Json::array()},
                             {"stop_reason", nullptr},
                             {"stop_sequence", nullptr},
                             {"usage", {{"input_tokens", input},
                                        {"output_tokens", 1}}}}}},
               "message_start");
  }

  std::string
  text(std::string_view d) override
  {
    if (d.empty()) {
      return {};
    }
    std::string out = open("text");
    out += sse({{"type", "content_block_delta"},
                {"index", _index},
                {"delta", {{"type", "text_delta"},
                           {"text", std::string(d)}}}},
               "content_block_delta");
    return out;
  }

  std::string
  thinking(std::string_view d) override
  {
    if (d.empty()) {
      return {};
    }
    std::string out = open("thinking");
    out += sse({{"type", "content_block_delta"},
                {"index", _index},
                {"delta", {{"type", "thinking_delta"},
                           {"thinking", std::string(d)}}}},
               "content_block_delta");
    return out;
  }

  std::string
  finish(const agent::Reply& r, std::string_view said,
         bool with_reasoning) override
  {
    std::string out;
    const Spoken sp = split_reasoning(r.content);
    if (with_reasoning && !sp.reasoning.empty() && said.empty() &&
        !_thought) {
      out += thinking(sp.reasoning);
    }
    if (sp.text.size() > said.size() && sp.text.starts_with(said)) {
      out += text(std::string_view(sp.text).substr(said.size()));
    }
    out += close();
    for (const auto& c : r.calls) {
      ++_index;
      out += sse({{"type", "content_block_start"},
                  {"index", _index},
                  {"content_block", {{"type", "tool_use"},
                                     {"id", c.id},
                                     {"name", c.name},
                                     {"input", Json::object()}}}},
                 "content_block_start");
      const Json input = c.arguments.is_object() ? c.arguments
                                                 : Json::object();
      out += sse({{"type", "content_block_delta"},
                  {"index", _index},
                  {"delta", {{"type", "input_json_delta"},
                             {"partial_json", to_text(input)}}}},
                 "content_block_delta");
      out += sse({{"type", "content_block_stop"}, {"index", _index}},
                 "content_block_stop");
    }
    const Usage u = usage_of(r);
    out += sse({{"type", "message_delta"},
                {"delta", {{"stop_reason", finish_anthropic(r)},
                           {"stop_sequence", nullptr}}},
                {"usage", {{"output_tokens", u.output}}}},
               "message_delta");
    out += sse({{"type", "message_stop"}}, "message_stop");
    return out;
  }

  std::string
  error(const Json& body) override
  {
    return sse(body, "error");
  }

  std::string
  ping() override
  {
    return sse({{"type", "ping"}}, "ping");
  }

private:
  // A block of `type` open -- the one before it closed.
  std::string
  open(const std::string& type)
  {
    if (_open == type) {
      return {};
    }
    std::string out = close();
    ++_index;
    _open = type;
    if (type == "thinking") {
      _thought = true;
    }
    Json block = type == "text"
                     ? Json{{"type", "text"}, {"text", ""}}
                     : Json{{"type", "thinking"}, {"thinking", ""}};
    out += sse({{"type", "content_block_start"},
                {"index", _index},
                {"content_block", std::move(block)}},
               "content_block_start");
    return out;
  }

  std::string
  close()
  {
    if (_open.empty()) {
      return {};
    }
    std::string out;
    if (_open == "thinking") {
      out += sse({{"type", "content_block_delta"},
                  {"index", _index},
                  {"delta", {{"type", "signature_delta"},
                             {"signature", ""}}}},
                 "content_block_delta");
    }
    out += sse({{"type", "content_block_stop"}, {"index", _index}},
               "content_block_stop");
    _open.clear();
    return out;
  }

  std::string _id;
  std::string _model;
  int         _index = -1;
  std::string _open;
  bool        _thought = false;
};

}  // namespace

std::unique_ptr<ChatStream>
openai_chat_stream(std::string id, std::string model, std::int64_t created,
                   bool usage)
{
  return std::make_unique<OpenAiStream>(std::move(id), std::move(model),
                                        created, usage);
}

std::unique_ptr<ChatStream>
anthropic_chat_stream(std::string id, std::string model)
{
  return std::make_unique<AnthropicStream>(std::move(id), std::move(model));
}

// ---- models --------------------------------------------------------------------

Json
openai_models(const std::vector<ListedModel>& ms, std::int64_t created)
{
  Json data = Json::array();
  for (const auto& m : ms) {
    Json j = {{"id", m.id},
              {"object", "model"},
              {"created", created},
              {"owned_by", "valtz"},
              {"name", m.name},
              {"kind", m.kind}};
    if (m.context > 0) {
      j["context_length"] = m.context;
    }
    if (m.kind == "chat") {
      j["vision"] = m.sees;
    }
    for (const auto& [k, v] : m.extra.items()) {
      j[k] = v;
    }
    data.push_back(std::move(j));
  }
  return {{"object", "list"}, {"data", std::move(data)}};
}

Json
anthropic_models(const std::vector<ListedModel>& ms)
{
  Json data = Json::array();
  for (const auto& m : ms) {
    if (m.kind != "chat") {
      continue;
    }
    data.push_back({{"type", "model"},
                    {"id", m.id},
                    {"display_name", m.name},
                    {"created_at", "2026-01-01T00:00:00Z"}});
  }
  Json j = {{"data", data}, {"has_more", false}};
  j["first_id"] = data.empty() ? Json(nullptr) : data.front()["id"];
  j["last_id"] = data.empty() ? Json(nullptr) : data.back()["id"];
  return j;
}

}  // namespace valtz::serve

// ---- OpenAI's Responses API ----------------------------------------------------

namespace valtz::serve {

namespace {

bool
is_custom(const ChatRequest& r, const std::string& name)
{
  return std::ranges::find(r.custom_tools, name) != r.custom_tools.end();
}

// A custom tool's call's freeform input: the one string it was given.
std::string
custom_input(const Json& a)
{
  if (a.is_object() && a.contains("input") && a["input"].is_string()) {
    return a["input"].get<std::string>();
  }
  return arguments_text(a);
}

// The text of a Responses content (a string, or parts); its pictures
// saved into `m`.
Status
responses_content(const Json& c, agent::Message& m, const SaveImage& save)
{
  if (c.is_string()) {
    m.content += c.get<std::string>();
    return ok_status();
  }
  if (!c.is_array()) {
    return ok_status();
  }
  for (const auto& part : c) {
    const std::string type = jget<std::string>(part, "type", "");
    if (type == "input_text" || type == "output_text" || type == "text" ||
        type == "refusal") {
      if (!m.content.empty()) {
        m.content += "\n";
      }
      m.content += jget<std::string>(part, type == "refusal" ? "refusal"
                                                             : "text",
                                     "");
    } else if (type == "input_image") {
      const Json iu = jget(part, "image_url", Json());
      const std::string url = iu.is_string()
                                  ? iu.get<std::string>()
                                  : jget<std::string>(iu, "url", "");
      if (url.empty()) {
        return make_error(Code::InvalidArgument,
                          "a picture by file_id is not read: send it as a "
                          "data URL");
      }
      VALTZ_ASSIGN(auto bm, data_url(url));
      VALTZ_ASSIGN(auto p, image_of(save, bm.first, bm.second));
      m.images.push_back(std::move(p));
    }
    // input_file, input_audio: not read by the helpers.
  }
  return ok_status();
}

// The ids of a response's items: the response's own, after "resp_".
std::string
id_tail(const std::string& id)
{
  return id.starts_with("resp_") ? id.substr(5) : id;
}

Json
output_items(const std::string& id, const agent::Reply& r, bool reasoning,
             const ChatRequest& req)
{
  const std::string t = id_tail(id);
  const Spoken sp = split_reasoning(r.content);
  Json out = Json::array();
  if (reasoning && !sp.reasoning.empty()) {
    out.push_back({{"type", "reasoning"},
                   {"id", "rs_" + t},
                   {"summary", Json::array({{{"type", "summary_text"},
                                             {"text", sp.reasoning}}})}});
  }
  if (!sp.text.empty()) {
    out.push_back({{"type", "message"},
                   {"id", "msg_" + t},
                   {"status", "completed"},
                   {"role", "assistant"},
                   {"content", Json::array({{{"type", "output_text"},
                                             {"text", sp.text},
                                             {"annotations", Json::array()},
                                             {"logprobs", Json::array()}}})}});
  }
  for (std::size_t i = 0; i < r.calls.size(); ++i) {
    const auto& c = r.calls[i];
    if (is_custom(req, c.name)) {
      out.push_back({{"type", "custom_tool_call"},
                     {"id", std::format("ctc_{}_{}", t, i)},
                     {"call_id", c.id},
                     {"name", c.name},
                     {"input", custom_input(c.arguments)},
                     {"status", "completed"}});
    } else {
      out.push_back({{"type", "function_call"},
                     {"id", std::format("fc_{}_{}", t, i)},
                     {"call_id", c.id},
                     {"name", c.name},
                     {"arguments", arguments_text(c.arguments)},
                     {"status", "completed"}});
    }
  }
  return out;
}

Json
response_base(const std::string& id, const std::string& model,
              std::int64_t created, const ChatRequest& req)
{
  Json j = {{"id", id},
            {"object", "response"},
            {"created_at", created},
            {"status", "in_progress"},
            {"model", model},
            {"output", Json::array()},
            {"error", nullptr},
            {"incomplete_details", nullptr},
            {"parallel_tool_calls", true},
            {"tool_choice", "auto"},
            {"tools", Json::array()},
            {"text", {{"format", {{"type", "text"}}}}},
            {"store", req.store},
            {"metadata", Json::object()},
            {"usage", nullptr}};
  j["previous_response_id"] = req.previous_id.empty()
                                  ? Json(nullptr)
                                  : Json(req.previous_id);
  for (const auto& [k, v] : req.echo.items()) {
    j[k] = v;
  }
  return j;
}

}  // namespace

Result<ChatRequest>
responses_request(const Json& b, const SaveImage& save)
{
  if (!b.is_object() || !b.contains("input")) {
    return make_error(Code::InvalidArgument, "input is required");
  }
  ChatRequest r;
  r.api = "responses";
  r.model = jget<std::string>(b, "model", "");
  r.stream = jget(b, "stream", false);
  r.store = jget(b, "store", true);
  r.max_tokens = jget(b, "max_output_tokens", 0);
  r.previous_id = jget<std::string>(b, "previous_response_id", "");
  common_sampling(b, r);
  for (const char* k : {"instructions", "tools", "tool_choice",
                        "temperature", "top_p", "max_output_tokens",
                        "reasoning", "text", "metadata",
                        "parallel_tool_calls"}) {
    if (b.contains(k) && !b[k].is_null()) {
      r.echo[k] = b[k];
    }
  }
  if (const Json re = jget(b, "reasoning", Json()); re.is_object()) {
    r.reasoning_effort = jget<std::string>(re, "effort", "");
    if (!r.reasoning_effort.empty()) {
      r.thinking = r.reasoning_effort != "none" &&
                   r.reasoning_effort != "minimal";
    }
  }
  if (const std::string ins = jget<std::string>(b, "instructions", "");
      !ins.empty()) {
    r.messages.push_back({.role = "system", .content = ins});
  }
  // A JSON answer asked for: said to the model (no grammar holds it).
  if (const Json f = jget(jget(b, "text", Json::object()), "format",
                          Json::object());
      f.is_object()) {
    const std::string ft = jget<std::string>(f, "type", "text");
    if (ft == "json_schema") {
      r.messages.push_back(
          {.role = "system",
           .content = "Answer with JSON alone, matching this schema:\n" +
                      to_text(jget(f, "schema", Json::object()))});
    } else if (ft == "json_object") {
      r.messages.push_back({.role = "system",
                            .content = "Answer with a JSON object alone."});
    }
  }
  for (const auto& t : jget(b, "tools", Json::array())) {
    const std::string type = jget<std::string>(t, "type", "");
    agent::ToolSpec spec;
    spec.name = jget<std::string>(t, "name", "");
    spec.description = jget<std::string>(t, "description", "");
    if (spec.name.empty()) {
      continue;
    }
    if (type == "function") {
      spec.parameters = jget(t, "parameters", Json::object());
    } else if (type == "custom") {
      // Freeform: one string, its format told in words.
      std::string fmt;
      if (const Json f = jget(t, "format", Json()); f.is_object() &&
          jget<std::string>(f, "type", "") == "grammar") {
        fmt = utf8_prefix(jget<std::string>(f, "definition", ""), 6000);
      }
      spec.parameters = {
          {"type", "object"},
          {"properties",
           {{"input",
             {{"type", "string"},
              {"description",
               fmt.empty() ? std::string("The tool's input, as raw text.")
                           : "The tool's input, as raw text in this "
                             "grammar (" +
                                 jget<std::string>(jget(t, "format",
                                                        Json::object()),
                                                   "syntax", "lark") +
                                 "):\n" + fmt}}}}},
          {"required", Json::array({"input"})}};
      r.custom_tools.push_back(spec.name);
    } else {
      continue;   // web_search, local_shell, file_search, ...: not here
    }
    r.tools.push_back(std::move(spec));
  }
  if (const Json tc = jget(b, "tool_choice", Json()); tc.is_string()) {
    r.tool_choice = tc.get<std::string>();
  } else if (tc.is_object()) {
    r.tool_choice = jget<std::string>(tc, "name", "auto");
  }
  const Json input = b["input"];
  if (input.is_string()) {
    r.messages.push_back({.role = "user",
                          .content = input.get<std::string>()});
    return r;
  }
  if (!input.is_array()) {
    return make_error(Code::InvalidArgument,
                      "input is a string or a list of items");
  }
  // The calls made, by id: a tool result's name.
  std::map<std::string, std::string> called;
  // A call goes on the assistant message before it -- its words and its
  // calls one turn -- unless a result came between.
  auto add_call = [&](agent::ToolCall call) {
    called[call.id] = call.name;
    if (!r.messages.empty() && r.messages.back().role == "assistant") {
      r.messages.back().calls.push_back(std::move(call));
      return;
    }
    agent::Message a{.role = "assistant"};
    a.calls.push_back(std::move(call));
    r.messages.push_back(std::move(a));
  };
  for (const auto& item : input) {
    std::string type = jget<std::string>(item, "type", "");
    if (type.empty() && item.contains("role")) {
      type = "message";
    }
    if (type == "message") {
      std::string role = jget<std::string>(item, "role", "user");
      if (role == "developer") {
        role = "system";
      }
      agent::Message m{.role = role};
      VALTZ_TRY(responses_content(jget(item, "content", Json()), m, save));
      r.messages.push_back(std::move(m));
    } else if (type == "function_call") {
      add_call({jget<std::string>(item, "call_id", ""),
                jget<std::string>(item, "name", ""),
                parse_arguments(jget(item, "arguments", Json()))});
    } else if (type == "custom_tool_call") {
      add_call({jget<std::string>(item, "call_id", ""),
                jget<std::string>(item, "name", ""),
                Json{{"input", jget<std::string>(item, "input", "")}}});
    } else if (type == "function_call_output" ||
               type == "custom_tool_call_output") {
      agent::Message res{.role = "tool"};
      res.call_id = jget<std::string>(item, "call_id", "");
      if (const auto it = called.find(res.call_id); it != called.end()) {
        res.name = it->second;
      }
      agent::Message pics{.role = "user"};
      VALTZ_TRY(responses_content(jget(item, "output", Json()), pics, save));
      res.content = pics.content;
      r.messages.push_back(std::move(res));
      if (!pics.images.empty()) {
        pics.content = "[The pictures the tool result above returned.]";
        r.messages.push_back(std::move(pics));
      }
    }
    // reasoning, item_reference, web_search_call, ...: left out.
  }
  if (r.messages.empty()) {
    return make_error(Code::InvalidArgument, "input is empty");
  }
  return r;
}

Json
responses_object(const std::string& id, const std::string& model,
                 std::int64_t created, const agent::Reply& r,
                 bool with_reasoning, const ChatRequest& req)
{
  Json j = response_base(id, model, created, req);
  j["output"] = output_items(id, r, with_reasoning, req);
  const bool cut = r.finish == "length" && r.calls.empty();
  j["status"] = cut ? "incomplete" : "completed";
  if (cut) {
    j["incomplete_details"] = {{"reason", "max_output_tokens"}};
  }
  const Usage u = usage_of(r);
  j["usage"] = {{"input_tokens", u.input},
                {"input_tokens_details", {{"cached_tokens", u.cached}}},
                {"output_tokens", u.output},
                {"output_tokens_details", {{"reasoning_tokens", 0}}},
                {"total_tokens", u.input + u.output}};
  // The SDKs' convenience, as OpenAI's own answers carry it.
  j["output_text"] = split_reasoning(r.content).text;
  return j;
}

namespace {

class ResponsesStream final : public ChatStream {
public:
  ResponsesStream(std::string id, std::string model, std::int64_t created,
                  ChatRequest req)
    : _id(std::move(id)), _model(std::move(model)), _created(created),
      _req(std::move(req)), _tail(id_tail(_id)) {}

  std::string
  begin(std::int64_t) override
  {
    const Json base = response_base(_id, _model, _created, _req);
    return ev("response.created", {{"response", base}}) +
           ev("response.in_progress", {{"response", base}});
  }

  std::string
  text(std::string_view d) override
  {
    if (d.empty()) {
      return {};
    }
    std::string out;
    if (_open != Open::Text) {
      out += close_();
      _text_index = _next++;
      _open = Open::Text;
      out += ev("response.output_item.added",
                {{"output_index", _text_index},
                 {"item", {{"type", "message"},
                           {"id", "msg_" + _tail},
                           {"status", "in_progress"},
                           {"role", "assistant"},
                           {"content", Json::array()}}}});
      out += ev("response.content_part.added",
                {{"item_id", "msg_" + _tail},
                 {"output_index", _text_index},
                 {"content_index", 0},
                 {"part", {{"type", "output_text"},
                           {"text", ""},
                           {"annotations", Json::array()}}}});
    }
    _text.append(d);
    out += ev("response.output_text.delta",
              {{"item_id", "msg_" + _tail},
               {"output_index", _text_index},
               {"content_index", 0},
               {"delta", std::string(d)},
               {"logprobs", Json::array()}});
    return out;
  }

  std::string
  thinking(std::string_view d) override
  {
    if (d.empty()) {
      return {};
    }
    std::string out;
    if (_open != Open::Reasoning) {
      out += close_();
      _reason_index = _next++;
      _open = Open::Reasoning;
      _thought = true;
      out += ev("response.output_item.added",
                {{"output_index", _reason_index},
                 {"item", {{"type", "reasoning"},
                           {"id", "rs_" + _tail},
                           {"summary", Json::array()}}}});
      out += ev("response.reasoning_summary_part.added",
                {{"item_id", "rs_" + _tail},
                 {"output_index", _reason_index},
                 {"summary_index", 0},
                 {"part", {{"type", "summary_text"}, {"text", ""}}}});
    }
    _reasoning.append(d);
    out += ev("response.reasoning_summary_text.delta",
              {{"item_id", "rs_" + _tail},
               {"output_index", _reason_index},
               {"summary_index", 0},
               {"delta", std::string(d)}});
    return out;
  }

  std::string
  finish(const agent::Reply& r, std::string_view said,
         bool with_reasoning) override
  {
    std::string out;
    const Spoken sp = split_reasoning(r.content);
    if (with_reasoning && !_thought && !sp.reasoning.empty() &&
        _text.empty()) {
      out += thinking(sp.reasoning);
    }
    if (sp.text.size() > said.size() && sp.text.starts_with(said)) {
      out += text(std::string_view(sp.text).substr(said.size()));
    }
    out += close_();
    const Json items = output_items(_id, r, _thought || with_reasoning,
                                    _req);
    // The calls: each item added, its input whole, done.
    for (const auto& item : items) {
      const std::string type = jget<std::string>(item, "type", "");
      if (type != "function_call" && type != "custom_tool_call") {
        continue;
      }
      const int at = _next++;
      Json open = item;
      open["status"] = "in_progress";
      const bool custom = type == "custom_tool_call";
      const std::string whole = jget<std::string>(item,
                                                  custom ? "input"
                                                         : "arguments",
                                                  "");
      open[custom ? "input" : "arguments"] = "";
      out += ev("response.output_item.added",
                {{"output_index", at}, {"item", open}});
      const std::string id = jget<std::string>(item, "id", "");
      const std::string kind = custom ? "response.custom_tool_call_input"
                                      : "response.function_call_arguments";
      out += ev(kind + ".delta", {{"item_id", id},
                                  {"output_index", at},
                                  {"delta", whole}});
      out += ev(kind + ".done", {{"item_id", id},
                                 {"output_index", at},
                                 {custom ? "input" : "arguments", whole}});
      out += ev("response.output_item.done",
                {{"output_index", at}, {"item", item}});
    }
    Json whole = responses_object(_id, _model, _created, r,
                                  _thought || with_reasoning, _req);
    out += ev(jget<std::string>(whole, "status", "") == "incomplete"
                  ? "response.incomplete"
                  : "response.completed",
              {{"response", std::move(whole)}});
    return out;
  }

  std::string
  error(const Json& body) override
  {
    const Json e = jget(body, "error", Json::object());
    Json failed = response_base(_id, _model, _created, _req);
    failed["status"] = "failed";
    failed["error"] = {{"code", jget(e, "code", Json("server_error"))},
                       {"message", jget<std::string>(e, "message", "")}};
    return ev("error", {{"code", jget(e, "code", Json(nullptr))},
                        {"message", jget<std::string>(e, "message", "")},
                        {"param", nullptr}}) +
           ev("response.failed", {{"response", std::move(failed)}});
  }

  std::string ping() override { return ": ping\n\n"; }

private:
  enum class Open { None, Text, Reasoning };

  std::string
  ev(const std::string& type, Json data)
  {
    data["type"] = type;
    data["sequence_number"] = _seq++;
    return sse(data, type);
  }

  // The item streaming closed: its text done, its part done, it done.
  std::string
  close_()
  {
    std::string out;
    if (_open == Open::Text) {
      const Json part = {{"type", "output_text"},
                         {"text", _text},
                         {"annotations", Json::array()},
                         {"logprobs", Json::array()}};
      out += ev("response.output_text.done",
                {{"item_id", "msg_" + _tail},
                 {"output_index", _text_index},
                 {"content_index", 0},
                 {"text", _text},
                 {"logprobs", Json::array()}});
      out += ev("response.content_part.done",
                {{"item_id", "msg_" + _tail},
                 {"output_index", _text_index},
                 {"content_index", 0},
                 {"part", part}});
      out += ev("response.output_item.done",
                {{"output_index", _text_index},
                 {"item", {{"type", "message"},
                           {"id", "msg_" + _tail},
                           {"status", "completed"},
                           {"role", "assistant"},
                           {"content", Json::array({part})}}}});
    } else if (_open == Open::Reasoning) {
      const Json part = {{"type", "summary_text"}, {"text", _reasoning}};
      out += ev("response.reasoning_summary_text.done",
                {{"item_id", "rs_" + _tail},
                 {"output_index", _reason_index},
                 {"summary_index", 0},
                 {"text", _reasoning}});
      out += ev("response.reasoning_summary_part.done",
                {{"item_id", "rs_" + _tail},
                 {"output_index", _reason_index},
                 {"summary_index", 0},
                 {"part", part}});
      out += ev("response.output_item.done",
                {{"output_index", _reason_index},
                 {"item", {{"type", "reasoning"},
                           {"id", "rs_" + _tail},
                           {"summary", Json::array({part})}}}});
    }
    _open = Open::None;
    return out;
  }

  std::string  _id;
  std::string  _model;
  std::int64_t _created;
  ChatRequest  _req;
  std::string  _tail;
  int          _seq = 0;
  int          _next = 0;
  int          _text_index = -1;
  int          _reason_index = -1;
  Open         _open = Open::None;
  bool         _thought = false;
  std::string  _text;
  std::string  _reasoning;
};

}  // namespace

std::unique_ptr<ChatStream>
responses_stream(std::string id, std::string model, std::int64_t created,
                 ChatRequest request)
{
  return std::make_unique<ResponsesStream>(std::move(id), std::move(model),
                                           created, std::move(request));
}

}  // namespace valtz::serve
