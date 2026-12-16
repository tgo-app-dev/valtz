// VALTZ AS AN MCP SERVER (DESIGN §9e): an external agent -- Claude Code,
// Codex, any Model Context Protocol client -- given Valtz's editor as
// TOOLS, the very tools Valtz's own agent calls (controller/agent-host.h),
// through the protocol's JSON-RPC 2.0 over Streamable HTTP: one POST a
// message at /mcp, answered as JSON or, a call that reports progress, as
// server-sent events ending with its answer.
//
// Here the protocol alone, pure: its messages read and answered against
// a McpHost -- the controller's, which runs each call as a step of an
// agent session of the external agent's own (seen in Valtz's Agent chat,
// reviewed as the person asks, holding the project while it acts).

#ifndef VALTZ_SERVE_MCP_H
#define VALTZ_SERVE_MCP_H

#include "valtz/base/json.h"

#include <atomic>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace valtz::serve {

// The protocol versions answered, newest first: a client asking for
// another is told the newest.
inline constexpr const char* kMcpVersions[] = {"2025-06-18", "2025-03-26",
                                               "2024-11-05"};

struct McpTool {
  std::string name;
  std::string title;
  std::string description;
  Json        input_schema = Json::object();
  bool        read_only = false;
  bool        destructive = false;
};

struct McpContent {
  std::string type;   // "text" | "image" | "audio" | "resource"
  std::string text;   // a text's
  std::string data;   // an image's, a sound's or a resource's base64
  std::string mime;
  std::string uri;    // a resource's (embedded: its blob in `data`)
};

struct McpCallResult {
  std::vector<McpContent> content;
  Json                    structured;   // null: none
  bool                    error = false;
};

// A resource the host offers to read (resources/list): its text by URI.
struct McpResource {
  std::string uri;
  std::string name;
  std::string title;
  std::string description;
  std::string mime = "text/markdown";
};

// What the protocol asks of its host, for one client's session.
class McpHost {
public:
  virtual ~McpHost() = default;
  virtual Json server_info() const = 0;   // {"name", "version", "title"}
  // The client's initialize: its name ({"name", "version"}).
  virtual void initialized(const Json& client_info) = 0;
  virtual std::string instructions() const = 0;
  virtual std::vector<McpTool> tools() const = 0;
  // Its resources (none by default), and one's text ("" not one).
  virtual std::vector<McpResource> resources() const { return {}; }
  virtual std::string read_resource(const std::string& /*uri*/) const
  {
    return {};
  }
  // A call, blocking; `progress(done, total, message)` as it goes (total
  // 0: unknown); `cancel` set when the client gives it up.
  virtual McpCallResult call(const std::string& name, const Json& args,
                             const std::function<void(double, double,
                                                      const std::string&)>&
                                 progress,
                             const std::atomic<bool>& cancel) = 0;
};

// One JSON-RPC message answered: its response, or null for a
// notification (or a response from the client) -- which the HTTP side
// answers 202. `notify`: a notification for the client (progress),
// written ahead of the response where the answer is a stream.
Json mcp_answer(const Json& message, McpHost& host,
                const std::function<void(const Json&)>& notify,
                const std::atomic<bool>& cancel);

// Is `message` a request whose answer may take long (tools/call)? Such
// an answer is streamed (SSE) where the client accepts it.
bool mcp_is_call(const Json& message);
// A notifications/cancelled's request id ("" none).
std::string mcp_cancelled_id(const Json& message);
// A request's id as text (a string's or a number's), "" a notification.
std::string mcp_id_text(const Json& message);

Json mcp_error(const Json& id, int code, const std::string& message);

}  // namespace valtz::serve

#endif
