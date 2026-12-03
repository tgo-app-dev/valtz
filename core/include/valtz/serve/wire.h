// VALTZ AS AN INFERENCE PROVIDER (DESIGN §9e): the chat APIs a harness
// speaks, from the SERVER's side -- OpenAI's Chat Completions (opencode,
// most harnesses, any OpenAI SDK) and Anthropic's Messages (Claude Code,
// with ANTHROPIC_BASE_URL) -- read into the agent's own shapes
// (agent::Message, agent::ToolSpec: what this Mac's helper is handed) and
// its Reply written back, whole or as a STREAM of server-sent events.
// The client side of the same formats is agent/agent.h's (the agent's
// cloud backend); these are their mirror, pure, for the tests.
//
// Pictures come as base64 (data URLs, Anthropic's base64 sources): each
// written to a file by the caller's `save`, the message's `images`. A
// URL to fetch is refused: the server fetches nothing.

#ifndef VALTZ_SERVE_WIRE_H
#define VALTZ_SERVE_WIRE_H

#include "valtz/agent/agent.h"
#include "valtz/base/json.h"
#include "valtz/base/result.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace valtz::serve {

// A picture's bytes and MIME type into a file the helper reads.
using SaveImage = std::function<Result<std::filesystem::path>(
    std::string_view bytes, std::string_view mime)>;

// A chat request, whichever API it came in.
struct ChatRequest {
  // "openai" | "anthropic" | "responses" (OpenAI's Responses API).
  std::string                  api;
  std::string                  model;   // as asked
  std::vector<agent::Message>  messages;
  std::vector<agent::ToolSpec> tools;
  // "auto" | "none" | "required" | a tool's name.
  std::string                  tool_choice = "auto";
  bool                         stream = false;
  // OpenAI's stream_options.include_usage: a last chunk of usage.
  bool                         stream_usage = false;
  int                          max_tokens = 0;   // 0: the server's
  std::optional<double>        temperature;
  std::optional<double>        top_p;
  std::optional<int>           top_k;
  std::optional<std::int64_t>  seed;
  std::vector<std::string>     stop;
  // Thinking asked for (Anthropic's `thinking`, OpenAI's
  // reasoning_effort): unset -- the server's setting.
  std::optional<bool>          thinking;
  std::string                  reasoning_effort;  // low | medium | high
  // ---- the Responses API's own
  // The response it carries on from (`previous_response_id`): its
  // conversation put before these messages by the server.
  std::string                  previous_id;
  // Its CUSTOM tools (Codex's apply_patch): freeform text, not JSON --
  // each offered the model as a tool of one string, "input", and its
  // calls written back as custom_tool_call items.
  std::vector<std::string>     custom_tools;
  // Kept for GET /v1/responses/{id} and previous_response_id (`store`).
  bool                         store = true;
  // Echoed in the response object as given.
  Json                         echo = Json::object();
};

Result<ChatRequest> openai_chat_request(const Json& body,
                                        const SaveImage& save);
Result<ChatRequest> anthropic_messages_request(const Json& body,
                                               const SaveImage& save);
// OpenAI's Responses API (Codex's wire, `wire_api = "responses"`): its
// `instructions` the system message; `input` a string or items --
// messages (input_text, input_image, output_text), function_call and
// function_call_output, custom_tool_call and its output; reasoning
// items left out. Its tools flat ({type: function, name, parameters};
// {type: custom, name, format}); others (web_search, local_shell) left
// out. `reasoning.effort`, `max_output_tokens`, `text.format` (a JSON
// schema said to the model).
Result<ChatRequest> responses_request(const Json& body,
                                      const SaveImage& save);

// A reply's words split from its reasoning: the <think> ... </think> a
// reasoning model writes first (a block cut off: all reasoning).
struct Spoken {
  std::string reasoning;
  std::string text;
};
Spoken split_reasoning(std::string_view content);

// A streamed reply's pieces as the APIs stream them: its words, its
// reasoning apart (<think> ... </think>), and nothing of a tool call --
// the call goes out whole at the end. A piece that may begin a marker
// (a "<" at its end) is held until the next shows what it is. The
// markers: the helpers' templates' -- Hermes / Qwen's <tool_call>, Qwen
// 3.5's <function=, DeepSeek's DSML, Mistral's [TOOL_CALLS].
class AnswerFilter {
public:
  struct Out {
    std::string text;
    std::string thinking;
  };
  Out feed(std::string_view piece);
  // The stream ended: what was held, as it is.
  Out flush();
  bool in_call() const { return _mode == Mode::Call; }

private:
  enum class Mode { Text, Think, Call };
  Out drain_(bool final);
  std::string _buf;
  Mode        _mode = Mode::Text;
};

// What a turn cost, as the APIs count it: the conversation read (reused
// from the kept context or not) and the reply written.
struct Usage {
  std::int64_t input = 0;
  std::int64_t cached = 0;
  std::int64_t output = 0;
};
Usage usage_of(const agent::Reply&);

// ---- answers whole -----------------------------------------------------

// `id`: the answer's ("chatcmpl-...", "msg_..."); `created`: seconds.
Json openai_completion(const std::string& id, const std::string& model,
                       std::int64_t created, const agent::Reply&,
                       bool with_reasoning);
Json anthropic_message(const std::string& id, const std::string& model,
                       const agent::Reply&, bool with_thinking);
// The Responses API's response object: its output items -- reasoning (where
// shown), the message, each call (a custom tool's as custom_tool_call) --
// "completed", or "incomplete" at max_output_tokens.
Json responses_object(const std::string& id, const std::string& model,
                      std::int64_t created, const agent::Reply&,
                      bool with_reasoning, const ChatRequest&);

// The API's error body: OpenAI's {"error": {message, type, code}},
// Anthropic's {"type": "error", "error": {type, message}}. `type`:
// "invalid_request_error", "authentication_error", "not_found_error",
// "overloaded_error", "api_error"; `code` OpenAI's (e.g.
// "context_length_exceeded"), "" none.
Json api_error(std::string_view api, std::string_view type,
               const std::string& message, std::string_view code = {});
// "prompt is too long" in each API's words: what a harness reads as its
// conversation to compact (Claude Code's, opencode's).
Json context_full_error(std::string_view api, std::int64_t limit);

// ---- answers streamed ----------------------------------------------------
//
// The events of a streamed reply, as SSE text to write: begun, the words
// as they come (and the reasoning, where shown), then finished with the
// reply whole -- its tool calls and finish reason, its usage.

class ChatStream {
public:
  virtual ~ChatStream() = default;
  virtual std::string begin(std::int64_t input_tokens) = 0;
  virtual std::string text(std::string_view delta) = 0;
  virtual std::string thinking(std::string_view delta) = 0;
  // The reply ended: what was not streamed yet of its words (`said`:
  // the words streamed so far), its calls, its end.
  virtual std::string finish(const agent::Reply&, std::string_view said,
                             bool with_reasoning) = 0;
  // An error mid-stream, in the API's own event.
  virtual std::string error(const Json& body) = 0;
  // A keep-alive (a comment or Anthropic's ping) while a model loads.
  virtual std::string ping() = 0;
};
std::unique_ptr<ChatStream> openai_chat_stream(std::string id,
                                               std::string model,
                                               std::int64_t created,
                                               bool usage);
std::unique_ptr<ChatStream> anthropic_chat_stream(std::string id,
                                                  std::string model);
// The Responses API's events: response.created, in_progress, each output
// item added, its deltas and done, response.completed (or .incomplete,
// .failed) with the response whole; sequence_number on each.
std::unique_ptr<ChatStream> responses_stream(std::string id,
                                             std::string model,
                                             std::int64_t created,
                                             ChatRequest request);

// A model in each API's /v1/models list: {id, name, created, context,
// kind ("chat" | "image" | "video" | "audio" | ...), extra}.
struct ListedModel {
  std::string  id;
  std::string  name;
  std::string  kind;
  std::int64_t context = 0;
  bool         sees = false;
  Json         extra = Json::object();
};
Json openai_models(const std::vector<ListedModel>&, std::int64_t created);
Json anthropic_models(const std::vector<ListedModel>&);

// A one-line SSE event ("data: {...}\n\n", with "event: <type>" where
// given).
std::string sse(const Json& data, std::string_view event = {});

}  // namespace valtz::serve

#endif
