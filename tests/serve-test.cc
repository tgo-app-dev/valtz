// VALTZ AS A SERVER (DESIGN §9e): its HTTP listener and client, the chat
// APIs from the server's side (OpenAI's, Anthropic's -- requests read,
// replies and streams written), the MCP protocol, and both faces through
// a controller on the loopback: an MCP client's calls as an external
// agent's steps, a harness's chat on a scripted model.

#include "testing.h"

#include "valtz/agent/agent.h"
#include "valtz/base/text.h"
#include "valtz/controller/controller.h"
#include "valtz/serve/http.h"
#include "valtz/serve/mcp.h"
#include "valtz/serve/settings.h"
#include "valtz/serve/wire.h"

#include <atomic>
#include <deque>
#include <format>
#include <mutex>
#include <thread>

using namespace valtz;
namespace fs = std::filesystem;

namespace {

// The data: lines of an SSE body, each parsed.
std::vector<Json>
sse_events(const std::string& body)
{
  std::vector<Json> out;
  std::size_t at = 0;
  while ((at = body.find("data: ", at)) != std::string::npos) {
    const std::size_t e = body.find('\n', at);
    const std::string d = body.substr(at + 6, e - at - 6);
    at = e;
    if (d == "[DONE]") {
      out.push_back("[DONE]");
      continue;
    }
    out.push_back(Json::parse(d, nullptr, false));
  }
  return out;
}

const std::string kPng = "\x89PNG\r\n\x1a\n-pretend";

std::string
data_url(const std::string& bytes)
{
  return "data:image/png;base64," +
         base64(std::span<const std::uint8_t>(
             reinterpret_cast<const std::uint8_t*>(bytes.data()),
             bytes.size()));
}

}  // namespace

// The listener and the client: a JSON answer, a body sent with Expect
// (curl's), a chunked stream read a piece at a time, keep-alive, a
// client gone told.
TEST(serve, the_listener_answers_and_streams)
{
  std::atomic<int> handled{0};
  auto srv = serve::HttpServer::listen(
      "127.0.0.1", 0,
      [&](const serve::HttpRequest& r, serve::HttpResponder& w) {
        ++handled;
        if (r.path == "/stream") {
          w.begin(200, "text/event-stream");
          for (int i = 0; i < 3; ++i) {
            w.write(std::format("data: {}\n\n", i));
          }
          w.end();
          return;
        }
        w.send(200, "application/json",
               to_text({{"path", r.path},
                        {"q", r.param("q")},
                        {"body", r.body},
                        {"auth", r.header("Authorization")}}));
      });
  REQUIRE_OK(srv);
  const int port = (*srv)->port();
  CHECK(port > 0);
  auto a = serve::http_call("127.0.0.1", port, "POST", "/x%20y?q=a%26b",
                            {{"Authorization", "Bearer t"},
                             {"Expect", "100-continue"}},
                            std::string(5000, 'z'));
  REQUIRE_OK(a);
  CHECK(a->status == 200);
  const Json j = Json::parse(a->body);
  CHECK(j["path"] == "/x y");
  CHECK(j["q"] == "a&b");
  CHECK(j["auth"] == "Bearer t");
  CHECK(j["body"].get<std::string>().size() == 5000);
  std::vector<std::string> pieces;
  auto s = serve::http_call("127.0.0.1", port, "GET", "/stream", {}, "",
                            [&](std::string_view p) {
                              pieces.emplace_back(p);
                              return true;
                            });
  REQUIRE_OK(s);
  CHECK(pieces.size() == 3);
  CHECK(pieces[2] == "data: 2\n\n");
  (*srv)->stop();
  CHECK(handled.load() == 2);
  // Stopped: nothing answers.
  CHECK(!serve::http_call("127.0.0.1", port, "GET", "/", {}, "", {}, 2000)
             .ok());
}

TEST(serve, a_multipart_form_is_read)
{
  const std::string body =
      "--XyZ\r\n"
      "Content-Disposition: form-data; name=\"model\"\r\n\r\n"
      "qwen\r\n"
      "--XyZ\r\n"
      "Content-Disposition: form-data; name=\"file\"; "
      "filename=\"a b.wav\"\r\n"
      "Content-Type: audio/wav\r\n\r\n"
      "RIFF\r\n--not-it\r\n"
      "--XyZ--\r\n";
  auto parts = serve::parse_multipart("multipart/form-data; boundary=XyZ",
                                      body);
  REQUIRE_OK(parts);
  REQUIRE(parts->size() == 2);
  CHECK((*parts)[0].name == "model");
  CHECK((*parts)[0].data == "qwen");
  const auto* f = serve::form_field(*parts, "file");
  REQUIRE(f != nullptr);
  CHECK(f->filename == "a b.wav");
  CHECK(f->content_type == "audio/wav");
  CHECK(f->data == "RIFF\r\n--not-it");
}

// OpenAI's Chat Completions read: a system turn, a picture as a data URL
// (kept), a call and its result, its tools and sampling.
TEST(serve, an_openai_chat_request_is_read)
{
  std::vector<std::string> saved;
  serve::SaveImage save = [&](std::string_view b,
                              std::string_view mime) -> Result<fs::path> {
    saved.emplace_back(b);
    CHECK(mime == "image/png");
    return fs::path("/tmp/p.png");
  };
  const Json body = {
      {"model", "qwen3.5-9b"},
      {"stream", true},
      {"stream_options", {{"include_usage", true}}},
      {"max_completion_tokens", 300},
      {"temperature", 0.2},
      {"reasoning_effort", "high"},
      {"tools", Json::array({{{"type", "function"},
                              {"function", {{"name", "read"},
                                            {"description", "Reads."},
                                            {"parameters",
                                             {{"type", "object"}}}}}}})},
      {"messages",
       Json::array(
           {{{"role", "developer"}, {"content", "Be brief."}},
            {{"role", "user"},
             {"content",
              Json::array({{{"type", "text"}, {"text", "What is it?"}},
                           {{"type", "image_url"},
                            {"image_url", {{"url", data_url(kPng)}}}}})}},
            {{"role", "assistant"},
             {"content", nullptr},
             {"tool_calls",
              Json::array({{{"id", "call_1"},
                            {"type", "function"},
                            {"function", {{"name", "read"},
                                          {"arguments",
                                           "{\"path\":\"a\"}"}}}}})}},
            {{"role", "tool"}, {"tool_call_id", "call_1"},
             {"content", "A cat."}}})}};
  auto r = serve::openai_chat_request(body, save);
  REQUIRE_OK(r);
  CHECK(r->api == "openai");
  CHECK(r->stream && r->stream_usage);
  CHECK(r->max_tokens == 300);
  CHECK(r->temperature && *r->temperature == 0.2);
  CHECK(r->thinking && *r->thinking);
  REQUIRE(r->tools.size() == 1);
  CHECK(r->tools[0].name == "read");
  REQUIRE(r->messages.size() == 4);
  CHECK(r->messages[0].role == "system");
  CHECK(r->messages[1].content == "What is it?");
  REQUIRE(r->messages[1].images.size() == 1);
  CHECK(saved.front() == kPng);
  REQUIRE(r->messages[2].calls.size() == 1);
  CHECK(r->messages[2].calls[0].arguments["path"] == "a");
  CHECK(r->messages[3].role == "tool");
  CHECK(r->messages[3].call_id == "call_1");
  // A picture by URL is refused, not fetched.
  Json bad = body;
  bad["messages"][1]["content"][1]["image_url"]["url"] =
      "https://example.com/x.png";
  CHECK(!serve::openai_chat_request(bad, save).ok());
}

// Anthropic's Messages read: a system of blocks, a picture, a tool_use
// and its tool_result (its picture after it), thinking asked.
TEST(serve, an_anthropic_messages_request_is_read)
{
  int pictures = 0;
  serve::SaveImage save = [&](std::string_view,
                              std::string_view) -> Result<fs::path> {
    ++pictures;
    return fs::path(std::format("/tmp/p{}.png", pictures));
  };
  const std::string b64 = data_url(kPng).substr(22);
  const Json body = {
      {"model", "claude-sonnet-5-5"},
      {"max_tokens", 1024},
      {"stream", true},
      {"thinking", {{"type", "enabled"}, {"budget_tokens", 2000}}},
      {"system", Json::array({{{"type", "text"}, {"text", "You code."}}})},
      {"tools", Json::array({{{"name", "Read"},
                              {"description", "Reads a file."},
                              {"input_schema", {{"type", "object"}}}},
                             {{"type", "web_search_20250305"},
                              {"name", "web_search"}}})},
      {"tool_choice", {{"type", "any"}}},
      {"messages",
       Json::array(
           {{{"role", "user"},
             {"content",
              Json::array({{{"type", "image"},
                            {"source", {{"type", "base64"},
                                        {"media_type", "image/png"},
                                        {"data", b64}}}},
                           {{"type", "text"}, {"text", "Look."}}})}},
            {{"role", "assistant"},
             {"content",
              Json::array({{{"type", "thinking"}, {"thinking", "hmm"}},
                           {{"type", "text"}, {"text", "Reading."}},
                           {{"type", "tool_use"},
                            {"id", "toolu_1"},
                            {"name", "Read"},
                            {"input", {{"file", "a.c"}}}}})}},
            {{"role", "user"},
             {"content",
              Json::array(
                  {{{"type", "tool_result"},
                    {"tool_use_id", "toolu_1"},
                    {"content",
                     Json::array({{{"type", "text"}, {"text", "int x;"}},
                                  {{"type", "image"},
                                   {"source", {{"type", "base64"},
                                               {"media_type", "image/png"},
                                               {"data", b64}}}}})}},
                   {{"type", "text"}, {"text", "And?"}}})}}})}};
  auto r = serve::anthropic_messages_request(body, save);
  REQUIRE_OK(r);
  CHECK(r->thinking && *r->thinking);
  CHECK(r->tool_choice == "required");
  // The server tool is left out.
  REQUIRE(r->tools.size() == 1);
  // system, user (picture), assistant (call), tool, user (its picture),
  // user (And?).
  REQUIRE(r->messages.size() == 6);
  CHECK(r->messages[0].content == "You code.");
  CHECK(r->messages[1].images.size() == 1);
  CHECK(r->messages[2].content == "Reading.");
  REQUIRE(r->messages[2].calls.size() == 1);
  CHECK(r->messages[2].calls[0].arguments["file"] == "a.c");
  CHECK(r->messages[3].role == "tool");
  CHECK(r->messages[3].content == "int x;");
  CHECK(r->messages[4].images.size() == 1);
  CHECK(r->messages[5].content == "And?");
  CHECK(pictures == 2);
}

// A reply written whole and streamed, in each API's shape: its reasoning
// apart, its words, its call -- the stream's events in the order the
// SDKs read them.
TEST(serve, a_reply_is_written_whole_and_streamed)
{
  agent::Reply r;
  r.content = "<think>Two steps.</think>\n\nHere it is.";
  r.calls.push_back({"call_9", "read", Json{{"path", "b"}}});
  r.finish = "tool_calls";
  r.usage = {{"prefilled", 30}, {"reused", 70}, {"decoded", 12}};
  const auto sp = serve::split_reasoning(r.content);
  CHECK(sp.reasoning == "Two steps.");
  CHECK(sp.text == "Here it is.");
  CHECK(serve::split_reasoning("cut off <think>still").reasoning ==
        "still");

  const Json o = serve::openai_completion("chatcmpl-1", "m", 5, r, true);
  CHECK(o["choices"][0]["finish_reason"] == "tool_calls");
  CHECK(o["choices"][0]["message"]["content"] == "Here it is.");
  CHECK(o["choices"][0]["message"]["reasoning_content"] == "Two steps.");
  CHECK(o["choices"][0]["message"]["tool_calls"][0]["function"]
         ["arguments"] == "{\"path\":\"b\"}");
  CHECK(o["usage"]["prompt_tokens"] == 100);
  CHECK(o["usage"]["prompt_tokens_details"]["cached_tokens"] == 70);

  const Json a = serve::anthropic_message("msg_1", "m", r, false);
  CHECK(a["stop_reason"] == "tool_use");
  REQUIRE(a["content"].size() == 2);
  CHECK(a["content"][0]["text"] == "Here it is.");
  CHECK(a["content"][1]["input"]["path"] == "b");
  CHECK(a["usage"]["input_tokens"] == 30);
  CHECK(a["usage"]["cache_read_input_tokens"] == 70);

  // OpenAI's stream: the role, the words, the rest of them, the call,
  // the finish, the usage, [DONE].
  auto os = serve::openai_chat_stream("chatcmpl-1", "m", 5, true);
  std::string body = os->begin(100) + os->text("Here ") +
                     os->finish(r, "Here ", true);
  auto ev = sse_events(body);
  REQUIRE(ev.size() == 7);
  CHECK(ev[0]["choices"][0]["delta"]["role"] == "assistant");
  CHECK(ev[1]["choices"][0]["delta"]["content"] == "Here ");
  CHECK(ev[2]["choices"][0]["delta"]["content"] == "it is.");
  CHECK(ev[3]["choices"][0]["delta"]["tool_calls"][0]["id"] == "call_9");
  CHECK(ev[4]["choices"][0]["finish_reason"] == "tool_calls");
  CHECK(ev[5]["usage"]["completion_tokens"] == 12);
  CHECK(ev[6] == "[DONE]");

  // Anthropic's: message_start, a text block opened, its deltas, closed,
  // the tool_use block, message_delta, message_stop.
  auto as = serve::anthropic_chat_stream("msg_1", "m");
  body = as->begin(100) + as->text("Here ") +
         as->finish(r, "Here ", false);
  ev = sse_events(body);
  std::vector<std::string> types;
  for (const auto& e : ev) {
    types.push_back(jget<std::string>(e, "type", ""));
  }
  const std::vector<std::string> want = {
      "message_start",       "content_block_start", "content_block_delta",
      "content_block_delta", "content_block_stop",  "content_block_start",
      "content_block_delta", "content_block_stop",  "message_delta",
      "message_stop"};
  CHECK(types == want);
  CHECK(ev[5]["content_block"]["type"] == "tool_use");
  CHECK(ev[5]["index"] == 1);
  CHECK(ev[6]["delta"]["partial_json"] == "{\"path\":\"b\"}");
  CHECK(ev[8]["delta"]["stop_reason"] == "tool_use");
  // A context too long, in each API's words a harness compacts on.
  CHECK(serve::context_full_error("openai", 100)["error"]["code"] ==
        "context_length_exceeded");
  CHECK(jget<std::string>(serve::context_full_error("anthropic", 100)
                              ["error"],
                          "message", "")
            .starts_with("prompt is too long"));
}

// OpenAI's Responses API read: its instructions, items -- a message with
// a picture, a call and its output (named by the call), a custom tool's
// call (Codex's apply_patch) -- its flat tools, the custom one offered as
// a tool of one string, a JSON format said, reasoning asked.
TEST(serve, a_responses_request_is_read)
{
  int pictures = 0;
  serve::SaveImage save = [&](std::string_view,
                              std::string_view) -> Result<fs::path> {
    ++pictures;
    return fs::path("/tmp/p.png");
  };
  const Json body = {
      {"model", "ternary-bonsai-2-27b"},
      {"instructions", "You are Codex."},
      {"stream", true},
      {"store", false},
      {"max_output_tokens", 500},
      {"reasoning", {{"effort", "low"}, {"summary", "auto"}}},
      {"text", {{"format", {{"type", "json_schema"},
                            {"schema", {{"type", "object"}}}}}}},
      {"tools",
       Json::array({{{"type", "function"},
                     {"name", "shell"},
                     {"description", "Runs a command."},
                     {"parameters", {{"type", "object"}}}},
                    {{"type", "custom"},
                     {"name", "apply_patch"},
                     {"description", "Edits files."},
                     {"format", {{"type", "grammar"},
                                 {"syntax", "lark"},
                                 {"definition", "start: patch"}}}},
                    {{"type", "web_search"}}})},
      {"input",
       Json::array(
           {{{"role", "developer"}, {"content", "Use the tools."}},
            {{"type", "message"},
             {"role", "user"},
             {"content",
              Json::array({{{"type", "input_text"}, {"text", "Fix it."}},
                           {{"type", "input_image"},
                            {"image_url", data_url(kPng)}}})}},
            {{"type", "reasoning"}, {"summary", Json::array()}},
            {{"type", "message"},
             {"role", "assistant"},
             {"content", Json::array({{{"type", "output_text"},
                                       {"text", "Looking."}}})}},
            {{"type", "function_call"},
             {"call_id", "call_1"},
             {"name", "shell"},
             {"arguments", "{\"cmd\":\"ls\"}"}},
            {{"type", "function_call_output"},
             {"call_id", "call_1"},
             {"output", "a.c"}},
            {{"type", "custom_tool_call"},
             {"call_id", "call_2"},
             {"name", "apply_patch"},
             {"input", "*** Begin Patch"}},
            {{"type", "custom_tool_call_output"},
             {"call_id", "call_2"},
             {"output", "Done!"}}})}};
  auto r = serve::responses_request(body, save);
  REQUIRE_OK(r);
  CHECK(r->api == "responses");
  CHECK(!r->store);
  CHECK(r->max_tokens == 500);
  CHECK(r->thinking && *r->thinking);
  REQUIRE(r->tools.size() == 2);
  CHECK(r->tools[1].name == "apply_patch");
  CHECK(r->tools[1].parameters["required"][0] == "input");
  REQUIRE(r->custom_tools.size() == 1);
  // instructions, the JSON format, developer, user, assistant (its
  // first call joined to it), tool, assistant (the custom call), tool.
  REQUIRE(r->messages.size() == 8);
  CHECK(r->messages[0].content == "You are Codex.");
  CHECK(r->messages[1].content.starts_with("Answer with JSON alone"));
  CHECK(r->messages[2].role == "system");
  CHECK(r->messages[3].images.size() == 1);
  CHECK(r->messages[4].content == "Looking.");
  REQUIRE(r->messages[4].calls.size() == 1);
  CHECK(r->messages[4].calls[0].arguments["cmd"] == "ls");
  CHECK(r->messages[5].role == "tool");
  CHECK(r->messages[5].name == "shell");
  CHECK(r->messages[6].calls[0].arguments["input"] == "*** Begin Patch");
  CHECK(r->messages[7].name == "apply_patch");
  CHECK(r->messages[7].content == "Done!");
  CHECK(r->echo["max_output_tokens"] == 500);
  CHECK(pictures == 1);
  CHECK(serve::responses_request({{"input", "Hi"}}, save)->messages.size() ==
        1);
  CHECK(!serve::responses_request({{"model", "x"}}, save).ok());
}

// A Responses reply whole and streamed: its reasoning, message and calls
// as items (the custom tool's a custom_tool_call), the events in the order
// the SDKs and Codex read them, sequence numbers counting up, the stream
// ending with the response whole and its items as streamed.
TEST(serve, a_responses_reply_is_written_whole_and_streamed)
{
  serve::ChatRequest req;
  req.api = "responses";
  req.custom_tools = {"apply_patch"};
  req.echo = {{"instructions", "Hi"}};
  agent::Reply r;
  r.content = "<think>Plan.</think>Patching.";
  r.calls.push_back({"call_a", "shell", Json{{"cmd", "ls"}}});
  r.calls.push_back({"call_b", "apply_patch", Json{{"input", "*** P"}}});
  r.finish = "tool_calls";
  r.usage = {{"prefilled", 5}, {"reused", 15}, {"decoded", 7}};
  const Json o = serve::responses_object("resp_abc", "m", 9, r, true, req);
  CHECK(o["object"] == "response");
  CHECK(o["status"] == "completed");
  CHECK(o["instructions"] == "Hi");
  REQUIRE(o["output"].size() == 4);
  CHECK(o["output"][0]["type"] == "reasoning");
  CHECK(o["output"][0]["summary"][0]["text"] == "Plan.");
  CHECK(o["output"][1]["content"][0]["text"] == "Patching.");
  CHECK(o["output"][2]["type"] == "function_call");
  CHECK(o["output"][2]["arguments"] == "{\"cmd\":\"ls\"}");
  CHECK(o["output"][3]["type"] == "custom_tool_call");
  CHECK(o["output"][3]["input"] == "*** P");
  CHECK(o["usage"]["input_tokens"] == 20);
  CHECK(o["usage"]["input_tokens_details"]["cached_tokens"] == 15);
  CHECK(o["output_text"] == "Patching.");
  agent::Reply cut;
  cut.content = "Half";
  cut.finish = "length";
  CHECK(serve::responses_object("resp_x", "m", 9, cut, false,
                                req)["status"] == "incomplete");

  auto st = serve::responses_stream("resp_abc", "m", 9, req);
  const std::string body = st->begin(20) + st->thinking("Plan.") +
                           st->text("Patch") + st->finish(r, "Patch", true);
  const auto ev = sse_events(body);
  std::vector<std::string> types;
  int seq = -1;
  bool counted = true;
  for (const auto& e : ev) {
    types.push_back(jget<std::string>(e, "type", ""));
    counted = counted && jget(e, "sequence_number", -1) == seq + 1;
    seq = jget(e, "sequence_number", -1);
  }
  CHECK(counted);
  const std::vector<std::string> want = {
      "response.created", "response.in_progress",
      "response.output_item.added", "response.reasoning_summary_part.added",
      "response.reasoning_summary_text.delta",
      "response.reasoning_summary_text.done",
      "response.reasoning_summary_part.done", "response.output_item.done",
      "response.output_item.added", "response.content_part.added",
      "response.output_text.delta", "response.output_text.delta",
      "response.output_text.done", "response.content_part.done",
      "response.output_item.done",
      "response.output_item.added", "response.function_call_arguments.delta",
      "response.function_call_arguments.done", "response.output_item.done",
      "response.output_item.added", "response.custom_tool_call_input.delta",
      "response.custom_tool_call_input.done", "response.output_item.done",
      "response.completed"};
  CHECK(types == want);
  CHECK(ev[12]["text"] == "Patching.");
  CHECK(ev[15]["output_index"] == 2);
  CHECK(ev[15]["item"]["arguments"] == "");
  const Json done = ev.back()["response"];
  CHECK(done["status"] == "completed");
  REQUIRE(done["output"].size() == 4);
  // Its items' ids as streamed.
  CHECK(done["output"][1]["id"] == ev[8]["item"]["id"]);
  CHECK(done["output"][3]["id"] == ev[19]["item"]["id"]);
  // A failure: the error event, then response.failed.
  const auto fe = sse_events(st->error(serve::api_error(
      "openai", "invalid_request_error", "too long",
      "context_length_exceeded")));
  REQUIRE(fe.size() == 2);
  CHECK(fe[1]["type"] == "response.failed");
  CHECK(fe[1]["response"]["error"]["code"] == "context_length_exceeded");
}

// The stream filter: words streamed, a marker held across pieces, the
// reasoning apart, a tool call never streamed.
TEST(serve, a_streamed_reply_keeps_its_markup_back)
{
  serve::AnswerFilter f;
  std::string text, thinking;
  for (const char* p : {"<th", "ink>We", "igh it.</thi", "nk>Sure", ", ",
                        "I will <", "tool_call>\n<function=x>", "y</tool_call>"}) {
    const auto o = f.feed(p);
    text += o.text;
    thinking += o.thinking;
  }
  const auto o = f.flush();
  text += o.text;
  CHECK(thinking == "Weigh it.");
  CHECK(text == "Sure, I will ");
  CHECK(f.in_call());
  // A "<" of prose is let through once it is no marker.
  serve::AnswerFilter g;
  CHECK(g.feed("a <").text == "a ");
  CHECK(g.feed("b").text == "<b");
  CHECK(g.feed(" <function=").text == " ");
  CHECK(g.flush().text.empty());
}

namespace {

class FakeHost final : public serve::McpHost {
public:
  Json server_info() const override { return {{"name", "valtz"}}; }
  void initialized(const Json& c) override { client = c; }
  std::string instructions() const override { return "Read the guide."; }
  std::vector<serve::McpTool>
  tools() const override
  {
    return {{.name = "get_project", .description = "The project.",
             .read_only = true}};
  }
  serve::McpCallResult
  call(const std::string& name, const Json& args,
       const std::function<void(double, double, const std::string&)>& p,
       const std::atomic<bool>&) override
  {
    p(1, 2, "half");
    serve::McpCallResult r;
    r.content.push_back({.type = "text", .text = name + to_text(args)});
    r.content.push_back({.type = "image", .data = "AAAA",
                         .mime = "image/png"});
    return r;
  }
  Json client;
};

}  // namespace

// The protocol: initialize (a version it knows answered with it, another
// with the newest), tools listed, a call with its progress, a
// notification answered with nothing, an unknown method an error.
TEST(serve, the_mcp_protocol_is_answered)
{
  FakeHost host;
  const std::atomic<bool> never{false};
  auto ans = [&](const Json& m, std::vector<Json>* told = nullptr) {
    return serve::mcp_answer(
        m, host,
        [&](const Json& n) {
          if (told) {
            told->push_back(n);
          }
        },
        never);
  };
  Json r = ans({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"},
                {"params", {{"protocolVersion", "2025-03-26"},
                            {"clientInfo", {{"name", "claude-code"}}}}}});
  CHECK(r["result"]["protocolVersion"] == "2025-03-26");
  CHECK(r["result"]["instructions"] == "Read the guide.");
  CHECK(r["result"]["capabilities"].contains("tools"));
  CHECK(host.client["name"] == "claude-code");
  r = ans({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "initialize"},
           {"params", {{"protocolVersion", "2099-01-01"}}}});
  CHECK(r["result"]["protocolVersion"] == serve::kMcpVersions[0]);
  CHECK(ans({{"jsonrpc", "2.0"}, {"method",
                                  "notifications/initialized"}})
            .is_null());
  r = ans({{"jsonrpc", "2.0"}, {"id", "a"}, {"method", "tools/list"}});
  REQUIRE(r["result"]["tools"].size() == 1);
  CHECK(r["result"]["tools"][0]["inputSchema"]["type"] == "object");
  CHECK(r["result"]["tools"][0]["annotations"]["readOnlyHint"] == true);
  std::vector<Json> told;
  r = ans({{"jsonrpc", "2.0"}, {"id", 3}, {"method", "tools/call"},
           {"params", {{"name", "get_project"},
                       {"arguments", {{"x", 1}}},
                       {"_meta", {{"progressToken", "p1"}}}}}},
          &told);
  CHECK(r["id"] == 3);
  CHECK(r["result"]["isError"] == false);
  CHECK(r["result"]["content"][0]["text"] == "get_project{\"x\":1}");
  CHECK(r["result"]["content"][1]["mimeType"] == "image/png");
  REQUIRE(told.size() == 1);
  CHECK(told[0]["method"] == "notifications/progress");
  CHECK(told[0]["params"]["progressToken"] == "p1");
  r = ans({{"jsonrpc", "2.0"}, {"id", 4}, {"method", "tools/call"},
           {"params", {{"name", "nope"}}}});
  CHECK(r["error"]["code"] == -32602);
  r = ans({{"jsonrpc", "2.0"}, {"id", 5}, {"method", "sampling/x"}});
  CHECK(r["error"]["code"] == -32601);
  CHECK(serve::mcp_cancelled_id({{"jsonrpc", "2.0"},
                                 {"method", "notifications/cancelled"},
                                 {"params", {{"requestId", 3}}}}) == "3");
}

TEST(serve, its_settings_are_read_and_a_token_made)
{
  const auto s = serve::serve_settings_from_json(
      {{"mcp", true}, {"port", 1234}, {"thinking", "maybe"},
       {"mcp_tools", "everything"}, {"results", "front"}});
  CHECK(s.mcp && !s.provider);
  CHECK(s.port == 1234);
  CHECK(s.thinking == "off");
  CHECK(s.mcp_tools == "full");
  CHECK(s.results == "front");
  // Programs the client's to write unless the person says Valtz's.
  CHECK(s.mcp_procedural == "client");
  CHECK(serve::serve_settings_from_json({{"mcp_procedural", "helper"}})
            .mcp_procedural == "helper");
  CHECK(serve::serve_settings_from_json({{"mcp_procedural", "x"}})
            .mcp_procedural == "client");
  const std::string t = serve::make_token();
  CHECK(t.starts_with("vz-"));
  CHECK(t.size() == 43);
  CHECK(t != serve::make_token());
}

namespace {

// A model that answers each turn with its words, and a call where asked;
// what it was handed kept.
class ChatBackend final : public agent::Backend {
public:
  struct Shared {
    std::mutex                               mu;
    std::vector<std::vector<agent::Message>> seen;
    std::vector<std::size_t>                 tools;
    bool                                     call = false;
  };
  explicit ChatBackend(std::shared_ptr<Shared> s) : _s(std::move(s)) {}
  Json describe() const override { return {{"kind", "test"}}; }
  Result<agent::Reply>
  turn(const std::vector<agent::Message>& m,
       const std::vector<agent::ToolSpec>& tools,
       const std::function<void(std::string_view)>& on_text,
       const std::atomic<bool>&) override
  {
    bool call = false;
    {
      std::lock_guard lk(_s->mu);
      _s->seen.push_back(m);
      _s->tools.push_back(tools.size());
      call = _s->call;
    }
    agent::Reply r;
    r.content = "Hello from Valtz.";
    r.raw = "RAW:" + r.content;
    if (call) {
      r.calls.push_back({"t1-0", "read", Json{{"path", "x"}}});
      r.finish = "tool_calls";
    }
    if (on_text) {
      on_text("\nHello ");
      on_text("from Valtz.");
    }
    r.usage = {{"prefilled", 10}, {"decoded", 4}};
    return r;
  }

private:
  std::shared_ptr<Shared> _s;
};

}  // namespace

// Through a controller: the listener as settings say, the token asked
// of every request, the provider's chat in both APIs -- whole and
// streamed, its calls given the API's ids, the raw text of an earlier
// reply handed back to the model -- and an MCP client's calls, each a
// step of an external agent session of the project's.
TEST(serve, a_controller_serves_mcp_and_chat)
{
  auto root = test::temp_dir("serve-ctl");
  auto chat = std::make_shared<ChatBackend::Shared>();
  ControllerConfig cfg;
  cfg.support_root = root / "support";
  cfg.model_roots = {root / "models"};
  cfg.with_engine = false;
  cfg.extensions = false;
  cfg.agent_backend = [chat] {
    return std::unique_ptr<agent::Backend>(
        std::make_unique<ChatBackend>(chat));
  };
  auto made = Controller::create(cfg);
  REQUIRE_OK(made);
  Controller& ctl = **made;
  auto pid = ctl.create_project(root / "P.valtz", "Poster");
  REQUIRE_OK(pid);
  ctl.serve_front_project(*pid);
  REQUIRE_OK(ctl.serve_open({{"mcp", true}, {"provider", true},
                             {"port", 0}}));
  const Json st = ctl.serve_state();
  REQUIRE(jget(st, "running", false));
  const int port = jget(st, "port", 0);
  const std::string token = jget<std::string>(ctl.serve_settings(),
                                              "token", "");
  REQUIRE(!token.empty());
  const serve::Headers auth = {{"Authorization", "Bearer " + token},
                               {"Content-Type", "application/json"}};
  auto post = [&](const std::string& path, const Json& body,
                  serve::Headers h = {}) {
    serve::Headers all = auth;
    for (const auto& [k, v] : h) {
      all[k] = v;
    }
    return serve::http_call("127.0.0.1", port, "POST", path, all,
                            to_text(body));
  };
  // No token, refused (in the API's shape).
  auto no = serve::http_call("127.0.0.1", port, "POST",
                             "/v1/chat/completions", {}, "{}");
  REQUIRE_OK(no);
  CHECK(no->status == 401);
  CHECK(Json::parse(no->body)["error"]["type"] == "authentication_error");

  // OpenAI, whole: the scripted model's words; a name Valtz does not
  // have answered by the default model (any_model).
  chat->call = true;
  auto a = post("/v1/chat/completions",
                {{"model", "gpt-9"},
                 {"messages", Json::array({{{"role", "user"},
                                            {"content", "Hi"}}})},
                 {"tools", Json::array({{{"type", "function"},
                                         {"function",
                                          {{"name", "read"},
                                           {"parameters",
                                            {{"type", "object"}}}}}}})}});
  REQUIRE_OK(a);
  REQUIRE(a->status == 200);
  const Json oa = Json::parse(a->body);
  CHECK(oa["model"] == "gpt-9");
  CHECK(oa["choices"][0]["message"]["content"] == "Hello from Valtz.");
  const Json call = oa["choices"][0]["message"]["tool_calls"][0];
  CHECK(call["id"].get<std::string>().starts_with("call_"));
  CHECK(call["function"]["name"] == "read");
  CHECK(chat->tools.back() == 1);
  // Its reply handed back: the model given its raw text.
  chat->call = false;
  auto b = post(
      "/v1/chat/completions",
      {{"messages",
        Json::array({{{"role", "user"}, {"content", "Hi"}},
                     {{"role", "assistant"},
                      {"content", "Hello from Valtz."},
                      {"tool_calls", Json::array({call})}},
                     {{"role", "tool"}, {"tool_call_id", call["id"]},
                      {"content", "x is 1"}}})}});
  REQUIRE_OK(b);
  CHECK(b->status == 200);
  {
    std::lock_guard lk(chat->mu);
    const auto& seen = chat->seen.back();
    REQUIRE(seen.size() == 3);
    CHECK(seen[1].raw == "RAW:Hello from Valtz.");
  }
  // Anthropic, streamed: the SDK's events, the words as they came (no
  // leading blank line).
  std::string body;
  auto c = serve::http_call(
      "127.0.0.1", port, "POST", "/v1/messages",
      {{"x-api-key", token}, {"anthropic-version", "2023-06-01"},
       {"Content-Type", "application/json"}},
      to_text({{"model", "claude-haiku-5-5"},
               {"max_tokens", 100},
               {"stream", true},
               {"messages", Json::array({{{"role", "user"},
                                          {"content", "Hi"}}})}}),
      [&](std::string_view p) {
        body += p;
        return true;
      });
  REQUIRE_OK(c);
  CHECK(c->status == 200);
  const auto ev = sse_events(body);
  REQUIRE(ev.size() >= 6);
  CHECK(ev.front()["type"] == "message_start");
  CHECK(ev[2]["delta"]["text"] == "Hello ");
  CHECK(ev.back()["type"] == "message_stop");
  // The Responses API: a reply stored, then carried on from by
  // previous_response_id -- the model handed the stored conversation, its
  // call's raw text with it -- and the response read back by GET.
  chat->call = true;
  auto ra = post("/v1/responses",
                 {{"model", "x"},
                  {"instructions", "Code."},
                  {"input", "List the files."},
                  {"tools", Json::array({{{"type", "function"},
                                          {"name", "read"},
                                          {"parameters",
                                           {{"type", "object"}}}}})}});
  REQUIRE_OK(ra);
  REQUIRE(ra->status == 200);
  const Json resp1 = Json::parse(ra->body);
  CHECK(resp1["object"] == "response");
  const std::string rid = resp1["id"].get<std::string>();
  CHECK(rid.starts_with("resp_"));
  Json fc;
  for (const auto& it : resp1["output"]) {
    if (it["type"] == "function_call") {
      fc = it;
    }
  }
  REQUIRE(fc.is_object());
  chat->call = false;
  auto rb = post("/v1/responses",
                 {{"previous_response_id", rid},
                  {"instructions", "Code."},
                  {"input", Json::array({{{"type", "function_call_output"},
                                          {"call_id", fc["call_id"]},
                                          {"output", "a.c b.c"}}})}});
  REQUIRE_OK(rb);
  CHECK(rb->status == 200);
  {
    std::lock_guard lk(chat->mu);
    const auto& seen = chat->seen.back();
    // system, the first words, its reply (raw), the result -- named.
    REQUIRE(seen.size() == 4);
    CHECK(seen[0].content == "Code.");
    CHECK(seen[1].content == "List the files.");
    CHECK(seen[2].raw == "RAW:Hello from Valtz.");
    CHECK(seen[3].role == "tool");
    CHECK(seen[3].name == "read");
  }
  auto got = serve::http_call("127.0.0.1", port, "GET",
                              "/v1/responses/" + rid, auth, "");
  REQUIRE_OK(got);
  CHECK(Json::parse(got->body)["id"] == rid);
  auto unknown = post("/v1/responses", {{"previous_response_id", "resp_no"},
                                        {"input", "Hi"}});
  REQUIRE_OK(unknown);
  CHECK(unknown->status == 404);
  CHECK(Json::parse(unknown->body)["error"]["code"] ==
        "previous_response_not_found");
  // Streamed: ends with response.completed.
  std::string rbody;
  auto rs = serve::http_call(
      "127.0.0.1", port, "POST", "/v1/responses", auth,
      to_text({{"input", "Hi"}, {"stream", true}}),
      [&](std::string_view p) {
        rbody += p;
        return true;
      });
  REQUIRE_OK(rs);
  const auto rev = sse_events(rbody);
  REQUIRE(!rev.empty());
  CHECK(rev.front()["type"] == "response.created");
  CHECK(rev.back()["type"] == "response.completed");
  CHECK(rev.back()["response"]["output_text"] == "Hello from Valtz.");

  // The models: a GET (none downloaded in this scratch root).
  auto ms = serve::http_call("127.0.0.1", port, "GET", "/v1/models", auth,
                             "");
  REQUIRE_OK(ms);
  CHECK(Json::parse(ms->body)["object"] == "list");

  // MCP: initialize, a session id; tools listed; a call made a step of an
  // external session of the project's, seen in its agents.
  auto init = post("/mcp",
                   {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"},
                    {"params", {{"protocolVersion", "2025-06-18"},
                                {"clientInfo", {{"name", "codex"}}}}}});
  REQUIRE_OK(init);
  REQUIRE(init->status == 200);
  const std::string sid = init->headers["mcp-session-id"];
  REQUIRE(!sid.empty());
  serve::Headers sh = {{"Mcp-Session-Id", sid},
                       {"Accept", "application/json, text/event-stream"}};
  auto ack = post("/mcp", {{"jsonrpc", "2.0"},
                           {"method", "notifications/initialized"}},
                  sh);
  REQUIRE_OK(ack);
  CHECK(ack->status == 202);
  auto list = post("/mcp", {{"jsonrpc", "2.0"}, {"id", 2},
                            {"method", "tools/list"}},
                   sh);
  REQUIRE_OK(list);
  const Json tools = Json::parse(list->body)["result"]["tools"];
  bool guide = false, project = false, ask = false, download = false;
  for (const auto& t : tools) {
    guide = guide || t["name"] == "valtz_guide";
    project = project || t["name"] == "get_project";
    ask = ask || t["name"] == "ask_user";
    // A client downloads a model at the person's word, as the agent does.
    download = download || t["name"] == "download_model" ||
               t["name"] == "download_plan";
  }
  CHECK(guide && project && !ask && download);
  CHECK(std::ranges::any_of(tools, [](const Json& t) {
    return t["name"] == "make_program";
  }));
  // A program asked for in words, the client's to write (the default):
  // the task and Valtz's procedural guide handed back, nothing run.
  auto prog = post("/mcp",
                   {{"jsonrpc", "2.0"}, {"id", 5}, {"method", "tools/call"},
                    {"params", {{"name", "make_program"},
                                {"arguments",
                                 {{"description", "a red circle"},
                                  {"width", 640}, {"height", 360}}}}}},
                   sh);
  REQUIRE_OK(prog);
  const auto pev = sse_events(prog->body);
  const Json pres = pev.empty() ? Json::parse(prog->body) : pev.back();
  CHECK(pres["result"]["isError"] == false);
  const std::string brief =
      pres["result"]["content"][0]["text"].get<std::string>();
  CHECK(brief.find("THE TASK: a red circle") != std::string::npos);
  CHECK(brief.find("640 x 360") != std::string::npos);
  CHECK(brief.find("render_program") != std::string::npos);
  auto called = post("/mcp",
                     {{"jsonrpc", "2.0"}, {"id", 3}, {"method", "tools/call"},
                      {"params", {{"name", "get_project"},
                                  {"arguments", Json::object()},
                                  {"_meta", {{"progressToken", 7}}}}}},
                     sh);
  REQUIRE_OK(called);
  CHECK(called->status == 200);
  // Streamed (the client accepts it): the answer the stream's last event.
  const auto cev = sse_events(called->body);
  REQUIRE(!cev.empty());
  const Json res = cev.back();
  CHECK(res["id"] == 3);
  CHECK(res["result"]["isError"] == false);
  CHECK(res["result"]["content"][0]["text"].get<std::string>().find(
            "Poster") != std::string::npos);
  const Json agents = ctl.agents(*pid);
  REQUIRE(agents.is_array() && agents.size() == 1);
  CHECK(agents[0]["external"] == true);
  CHECK(agents[0]["client"] == "codex");
  CHECK(agents[0]["state"] == "connected");
  CHECK(jget(agents[0], "steps", Json::array()).size() == 1);
  // The client says goodbye: the session stopped.
  auto bye = serve::http_call("127.0.0.1", port, "DELETE", "/mcp",
                              {{"Authorization", "Bearer " + token},
                               {"Mcp-Session-Id", sid}},
                              "");
  REQUIRE_OK(bye);
  CHECK(ctl.agents(*pid)[0]["state"] == "stopped");
  // An unknown session: 404, the client to initialize again.
  auto gone = post("/mcp", {{"jsonrpc", "2.0"}, {"id", 4},
                            {"method", "tools/list"}},
                   sh);
  REQUIRE_OK(gone);
  CHECK(gone->status == 404);
  ctl.serve_close();
  CHECK(!jget(ctl.serve_state(), "running", true));
}
