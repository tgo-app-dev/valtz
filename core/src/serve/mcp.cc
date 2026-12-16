#include "valtz/serve/mcp.h"

#include <algorithm>
#include <format>

namespace valtz::serve {

namespace {

constexpr int kParseError = -32700;
constexpr int kInvalidRequest = -32600;
constexpr int kMethodNotFound = -32601;
constexpr int kInvalidParams = -32602;

Json
ok(const Json& id, Json result)
{
  return {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
}

Json
tool_json(const McpTool& t)
{
  Json schema = t.input_schema.is_object() && !t.input_schema.empty()
                    ? t.input_schema
                    : Json{{"type", "object"}, {"properties",
                                                Json::object()}};
  if (!schema.contains("type")) {
    schema["type"] = "object";
  }
  Json j = {{"name", t.name},
            {"description", t.description},
            {"inputSchema", std::move(schema)},
            {"annotations", {{"readOnlyHint", t.read_only},
                             {"destructiveHint", t.destructive},
                             {"openWorldHint", false}}}};
  if (!t.title.empty()) {
    j["title"] = t.title;
    j["annotations"]["title"] = t.title;
  }
  return j;
}

Json
content_json(const McpContent& c)
{
  if (c.type == "image" || c.type == "audio") {
    return {{"type", c.type}, {"data", c.data}, {"mimeType", c.mime}};
  }
  // An embedded resource: a file's bytes -- a running task's preview
  // clip -- for a client that is not on this Mac to read.
  if (c.type == "resource") {
    return {{"type", "resource"},
            {"resource", {{"uri", c.uri}, {"mimeType", c.mime},
                          {"blob", c.data}}}};
  }
  return {{"type", "text"}, {"text", c.text}};
}

}  // namespace

Json
mcp_error(const Json& id, int code, const std::string& message)
{
  return {{"jsonrpc", "2.0"},
          {"id", id},
          {"error", {{"code", code}, {"message", message}}}};
}

std::string
mcp_id_text(const Json& m)
{
  if (!m.is_object() || !m.contains("id")) {
    return {};
  }
  const Json& id = m["id"];
  return id.is_string() ? id.get<std::string>() : to_text(id);
}

bool
mcp_is_call(const Json& m)
{
  return m.is_object() && m.contains("id") &&
         jget<std::string>(m, "method", "") == "tools/call";
}

std::string
mcp_cancelled_id(const Json& m)
{
  if (jget<std::string>(m, "method", "") != "notifications/cancelled") {
    return {};
  }
  const Json p = jget(m, "params", Json::object());
  if (!p.contains("requestId")) {
    return {};
  }
  const Json& id = p["requestId"];
  return id.is_string() ? id.get<std::string>() : to_text(id);
}

Json
mcp_answer(const Json& m, McpHost& host,
           const std::function<void(const Json&)>& notify,
           const std::atomic<bool>& cancel)
{
  if (!m.is_object()) {
    return mcp_error(nullptr, kParseError, "not a JSON-RPC message");
  }
  // A response or a notification from the client: nothing to answer.
  if (!m.contains("method")) {
    return nullptr;
  }
  const std::string method = jget<std::string>(m, "method", "");
  const bool notification = !m.contains("id");
  const Json id = notification ? Json(nullptr) : m["id"];
  const Json params = jget(m, "params", Json::object());
  if (notification) {
    // notifications/initialized, notifications/cancelled (the HTTP side
    // reads those), roots changed: nothing said back.
    return nullptr;
  }
  if (jget<std::string>(m, "jsonrpc", "") != "2.0") {
    return mcp_error(id, kInvalidRequest, "jsonrpc must be \"2.0\"");
  }
  if (method == "initialize") {
    const std::string asked = jget<std::string>(params, "protocolVersion",
                                                "");
    std::string version = kMcpVersions[0];
    for (const char* v : kMcpVersions) {
      if (asked == v) {
        version = v;
      }
    }
    host.initialized(jget(params, "clientInfo", Json::object()));
    Json r = {{"protocolVersion", version},
              {"capabilities", {{"tools", {{"listChanged", false}}},
                                {"resources", Json::object()},
                                {"prompts", Json::object()},
                                {"logging", Json::object()}}},
              {"serverInfo", host.server_info()}};
    if (const std::string ins = host.instructions(); !ins.empty()) {
      r["instructions"] = ins;
    }
    return ok(id, std::move(r));
  }
  if (method == "ping" || method == "logging/setLevel") {
    return ok(id, Json::object());
  }
  if (method == "tools/list") {
    Json tools = Json::array();
    for (const auto& t : host.tools()) {
      tools.push_back(tool_json(t));
    }
    return ok(id, {{"tools", std::move(tools)}});
  }
  if (method == "resources/list") {
    Json list = Json::array();
    for (const auto& r : host.resources()) {
      Json e = {{"uri", r.uri}, {"name", r.name}, {"mimeType", r.mime}};
      if (!r.title.empty()) {
        e["title"] = r.title;
      }
      if (!r.description.empty()) {
        e["description"] = r.description;
      }
      list.push_back(std::move(e));
    }
    return ok(id, {{"resources", std::move(list)}});
  }
  if (method == "resources/read") {
    const std::string uri = jget<std::string>(params, "uri", "");
    std::string mime = "text/markdown";
    for (const auto& r : host.resources()) {
      if (r.uri == uri) {
        mime = r.mime;
      }
    }
    const std::string text = uri.empty() ? std::string()
                                         : host.read_resource(uri);
    if (text.empty()) {
      // The protocol's "resource not found".
      return mcp_error(id, -32002, std::format("no resource '{}'", uri));
    }
    return ok(id, {{"contents", Json::array({{{"uri", uri},
                                              {"mimeType", mime},
                                              {"text", text}}})}});
  }
  if (method == "resources/templates/list") {
    return ok(id, {{"resourceTemplates", Json::array()}});
  }
  if (method == "prompts/list") {
    return ok(id, {{"prompts", Json::array()}});
  }
  if (method == "tools/call") {
    const std::string name = jget<std::string>(params, "name", "");
    if (name.empty()) {
      return mcp_error(id, kInvalidParams, "a tool's name is required");
    }
    const auto all = host.tools();
    if (std::ranges::none_of(all, [&](const McpTool& t) {
          return t.name == name;
        })) {
      return mcp_error(id, kInvalidParams,
                       std::format("no tool '{}'", name));
    }
    Json args = jget(params, "arguments", Json::object());
    if (!args.is_object()) {
      args = Json::object();
    }
    const Json meta = jget(params, "_meta", Json::object());
    const Json token = meta.contains("progressToken")
                           ? meta["progressToken"]
                           : Json(nullptr);
    auto progress = [&](double done, double total, const std::string& msg) {
      if (token.is_null() || !notify) {
        return;
      }
      Json p = {{"progressToken", token}, {"progress", done}};
      if (total > 0) {
        p["total"] = total;
      }
      if (!msg.empty()) {
        p["message"] = msg;
      }
      notify({{"jsonrpc", "2.0"},
              {"method", "notifications/progress"},
              {"params", std::move(p)}});
    };
    McpCallResult r = host.call(name, args, progress, cancel);
    Json content = Json::array();
    for (const auto& c : r.content) {
      content.push_back(content_json(c));
    }
    if (content.empty()) {
      content.push_back({{"type", "text"}, {"text", ""}});
    }
    Json res = {{"content", std::move(content)}, {"isError", r.error}};
    if (r.structured.is_object()) {
      res["structuredContent"] = r.structured;
    }
    return ok(id, std::move(res));
  }
  return mcp_error(id, kMethodNotFound,
                   std::format("no method '{}'", method));
}

}  // namespace valtz::serve
