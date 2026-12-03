#include "valtz/serve/settings.h"

#include <algorithm>
#include <cstdlib>
#include <format>

namespace valtz::serve {

Json
to_json(const ServeSettings& s)
{
  return {{"mcp", s.mcp},
          {"provider", s.provider},
          {"port", s.port},
          {"lan", s.lan},
          {"token", s.token},
          {"mcp_review", s.mcp_review},
          {"mcp_tools", s.mcp_tools},
          {"mcp_enhance", s.mcp_enhance},
          {"mcp_procedural", s.mcp_procedural},
          {"default_model", s.default_model},
          {"any_model", s.any_model},
          {"thinking", s.thinking},
          {"models", s.models.is_object() ? s.models : Json::object()},
          {"media", s.media},
          {"results", s.results}};
}

ServeSettings
serve_settings_from_json(const Json& j)
{
  ServeSettings s;
  s.mcp = jget(j, "mcp", false);
  s.provider = jget(j, "provider", false);
  s.port = std::clamp(jget(j, "port", kDefaultPort), 0, 65535);
  s.lan = jget(j, "lan", false);
  s.token = jget<std::string>(j, "token", "");
  s.mcp_review = jget(j, "mcp_review", false);
  s.mcp_tools = jget<std::string>(j, "mcp_tools", "full");
  if (s.mcp_tools != "full" && s.mcp_tools != "chat") {
    s.mcp_tools = "full";
  }
  s.mcp_enhance = jget<std::string>(j, "mcp_enhance", "client");
  if (s.mcp_enhance != "client" && s.mcp_enhance != "helper") {
    s.mcp_enhance = "client";
  }
  s.mcp_procedural = jget<std::string>(j, "mcp_procedural", "client");
  if (s.mcp_procedural != "client" && s.mcp_procedural != "helper") {
    s.mcp_procedural = "client";
  }
  s.default_model = jget<std::string>(j, "default_model", "");
  s.any_model = jget(j, "any_model", true);
  s.thinking = jget<std::string>(j, "thinking", "off");
  if (s.thinking != "off" && s.thinking != "on") {
    s.thinking = "off";
  }
  s.models = jget(j, "models", Json::object());
  if (!s.models.is_object()) {
    s.models = Json::object();
  }
  s.media = jget(j, "media", true);
  s.results = jget<std::string>(j, "results", "server");
  if (s.results != "server" && s.results != "front") {
    s.results = "server";
  }
  return s;
}

std::string
make_token()
{
  unsigned char b[20];
  // The system's cryptographic source (arc4random: never fails).
  arc4random_buf(b, sizeof b);
  std::string s = "vz-";
  for (unsigned char c : b) {
    s += std::format("{:02x}", c);
  }
  return s;
}

}  // namespace valtz::serve
