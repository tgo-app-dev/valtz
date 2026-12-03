// VALTZ AS A SERVER's settings (DESIGN §9e; Settings › Valtz Server,
// valtzctl serve): which of its two faces are on -- the MCP SERVER an
// external agent operates Valtz through, the INFERENCE PROVIDER a
// harness thinks on -- where it listens, its token, and how each runs.
// Kept in <support>/serve.json, readable by its owner alone (the token).

#ifndef VALTZ_SERVE_SETTINGS_H
#define VALTZ_SERVE_SETTINGS_H

#include "valtz/base/json.h"

#include <string>

namespace valtz::serve {

// The port asked for where none is set: free of Ollama's 11434, LM
// Studio's 1234, Valtz's own split (47300) and far memory (47400).
inline constexpr int kDefaultPort = 47600;

struct ServeSettings {
  bool        mcp = false;        // the MCP server on
  bool        provider = false;   // the inference provider on
  int         port = kDefaultPort;
  // Every interface -- the local network -- not this Mac's loopback
  // alone. The token is asked of every request either way.
  bool        lan = false;
  // The bearer token every request carries ("Authorization: Bearer ...",
  // or Anthropic's "x-api-key"). Made when first saved; made again on
  // request (the old one refused from then on).
  std::string token;

  // ---- the MCP server
  // Each step that changes the project waits for the person's word in
  // Valtz's Agent chat (the internal agent's review); off, it runs.
  bool        mcp_review = false;
  // Its tools: "full" (the editor's, holding the project while each
  // acts) or "chat" (those that look and add to Assets alone).
  std::string mcp_tools = "full";
  // Who writes the prompts its enhance_prompt is asked for: "client" (the
  // external agent itself, handed the model's prompt-writing skill and
  // the task -- its model, not this Mac's) or "helper" (this Mac's).
  std::string mcp_enhance = "client";
  // Who writes the programs its make_program is asked for: "client" (the
  // external agent, handed Valtz's procedural guide and the task, then
  // drawing its code with render_program) or "helper" (Valtz's own
  // procedural agent, on this Mac's model).
  std::string mcp_procedural = "client";

  // ---- the inference provider
  // The chat model a request naming none -- or one not here, with
  // `any_model` -- runs on: a helper's catalog id; "" the Agent's model
  // (Settings › Agentic Helper).
  std::string default_model;
  // A request naming a model Valtz does not have (a harness's own
  // "claude-sonnet-..."): answered by the default model, not refused.
  bool        any_model = true;
  // Thinking where the request does not say: "off", "on".
  std::string thinking = "off";
  // Per model, its own knobs as the Agent has them -- {"<id>":
  // {"memory_gb", "expert_cache_gb", "i8_prefill", "ngram_resident"}};
  // a model with none set runs as the Agent's settings say for it.
  Json        models = Json::object();
  // The media endpoints -- pictures, clips, songs and speech made,
  // sounds transcribed -- beside chat.
  bool        media = true;
  // Where what they make is kept: "server" (a project of the server's
  // own, <support>/serve/Server.valtz) or "front" (the project of the
  // window in front, its Assets).
  std::string results = "server";
};

Json to_json(const ServeSettings&);
ServeSettings serve_settings_from_json(const Json&);
// A new token: "vz-" and 40 hex digits from the system's random source.
std::string make_token();

}  // namespace valtz::serve

#endif
