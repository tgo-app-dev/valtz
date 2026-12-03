import AppKit
import Foundation

/// VALTZ AS A SERVER (DESIGN §9e; Settings › Valtz Server): the MCP
/// server an external agent -- Claude Code, Codex -- operates Valtz
/// through, and the inference provider a harness -- opencode, Claude Code
/// -- thinks on. Its settings are the core's (<support>/serve.json); here
/// what the page reads of them, and how the harnesses are told to reach
/// it.
struct ServerSettings: Decodable, Sendable, Equatable {
    var mcp: Bool
    var provider: Bool
    var port: Int
    var lan: Bool
    var token: String
    /// Each change an MCP client makes waits for the person's word in
    /// the Agent chat.
    var mcpReview: Bool
    /// "full" (the editor's tools) or "chat" (looking, adding to Assets).
    var mcpTools: String
    /// Who writes the prompts enhance_prompt is asked for: "client" (the
    /// agent itself, from the model's prompt-writing skill) or "helper".
    var mcpEnhance: String?
    /// Who writes make_program's programs: "client" | "helper".
    var mcpProcedural: String?
    /// A helper's id; "" the Agent's model.
    var defaultModel: String
    var anyModel: Bool
    var thinking: String
    var models: [String: ModelKnobs]?
    var media: Bool
    /// "server" (its own project) or "front" (the window in front's).
    var results: String

    struct ModelKnobs: Codable, Sendable, Equatable {
        var memoryGb: Int?
        var expertCacheGb: Int?
        var i8Prefill: String?
        var ngramResident: Bool?
    }
}

struct ServerState: Decodable, Sendable, Equatable {
    var running: Bool
    var port: Int
    var url: String
    var lan: Bool
    var error: String
    var requests: Int
    var lastClient: String
    var mcpClients: [Client]

    struct Client: Decodable, Sendable, Equatable, Identifiable {
        var session: String
        var client: String
        var agent: String
        var project: String
        var id: String { session }
    }
}

extension AppModel {
    func reloadServer() {
        guard let core else { return }
        let raw = (try? JSONSerialization.jsonObject(with: core.serverJSON())
                   as? [String: Any]) ?? [:]
        server = DTO.decode(ServerSettings.self, raw["settings"])
        serverState = DTO.decode(ServerState.self, raw["state"])
    }

    /// Settings › Valtz Server changed: saved, and listening as they say.
    func setServer(_ changes: [String: Any]) {
        guard let core else { return }
        let r = core.setServer(changes)
        if let s = DTO.decode(ServerSettings.self, r["settings"]) {
            server = s
        }
        serverState = DTO.decode(ServerState.self, r["state"]) ?? serverState
        serverError = r.ok ? "" : r.message
    }

    func newServerToken() {
        guard let core else { return }
        _ = core.newServerToken()
        reloadServer()
    }

    /// The core told which project an MCP client works on.
    func tellServerFront() {
        core?.serveFrontProject(projectId ?? "")
    }

    /// The bundled valtzctl: the stdio bridge a client without HTTP
    /// starts (`valtzctl mcp`).
    var valtzctlPath: String {
        let bundled = Bundle.main.bundleURL
            .appendingPathComponent("Contents/Helpers/valtzctl")
        return bundled.path
    }
}

/// What a harness or an agent is told to reach this Mac's server with --
/// each a text to copy into its configuration.
enum ServerSnippets {
    /// This Mac's address on the local network, where the server listens
    /// on it; else the loopback.
    static func host(lan: Bool) -> String {
        guard lan else { return "127.0.0.1" }
        return ProcessInfo.processInfo.hostName
    }

    static func claudeCodeMCP(url: String, token: String) -> String {
        "claude mcp add --transport http valtz \(url)/mcp \\\n  --header \"Authorization: Bearer \(token)\""
    }

    static func codexMCP(valtzctl: String) -> String {
        """
        # ~/.codex/config.toml
        [mcp_servers.valtz]
        command = "\(valtzctl)"
        args = ["mcp"]
        """
    }

    static func genericMCP(url: String, token: String) -> String {
        """
        {
          "mcpServers": {
            "valtz": {
              "type": "http",
              "url": "\(url)/mcp",
              "headers": { "Authorization": "Bearer \(token)" }
            }
          }
        }
        """
    }

    static func claudeCodeProvider(url: String, token: String,
                                   model: String, mcp: Bool) -> String {
        var s = """
        export ANTHROPIC_BASE_URL=\(url)
        export ANTHROPIC_AUTH_TOKEN=\(token)
        export ANTHROPIC_MODEL=\(model)
        export ANTHROPIC_SMALL_FAST_MODEL=\(model)
        claude
        """
        if mcp {
            s += "\n\n# Valtz's tools too:\n" + claudeCodeMCP(url: url,
                                                         token: token)
        }
        return s
    }

    static func opencode(url: String, token: String,
                         models: [(id: String, name: String)],
                         mcp: Bool) -> String {
        let listed = models.map { "        \"\($0.id)\": { \"name\": \"\($0.name)\" }" }
            .joined(separator: ",\n")
        var s = """
        {
          "$schema": "https://opencode.ai/config.json",
          "provider": {
            "valtz": {
              "npm": "@ai-sdk/openai-compatible",
              "name": "Valtz",
              "options": {
                "baseURL": "\(url)/v1",
                "apiKey": "\(token)"
              },
              "models": {
        \(listed)
              }
            }
          }
        """
        if mcp {
            s += """
            ,
              "mcp": {
                "valtz": {
                  "type": "remote",
                  "url": "\(url)/mcp",
                  "headers": { "Authorization": "Bearer \(token)" }
                }
              }
            """
        }
        s += "\n}"
        return s
    }

    /// Codex on OpenAI's Responses API (its `wire_api`), Valtz's MCP
    /// server beside it through the stdio bridge.
    static func codexProvider(url: String, token: String, model: String,
                              valtzctl: String, mcp: Bool) -> String {
        var s = """
        # ~/.codex/config.toml
        model = "\(model)"
        model_provider = "valtz"

        [model_providers.valtz]
        name = "Valtz"
        base_url = "\(url)/v1"
        env_key = "VALTZ_API_KEY"
        wire_api = "responses"
        """
        if mcp {
            s += "\n\n" + codexMCP(valtzctl: valtzctl)
                .replacingOccurrences(of: "# ~/.codex/config.toml\n",
                                      with: "")
        }
        s += "\n\n# then, in the shell:\nexport VALTZ_API_KEY=\(token)\ncodex"
        return s
    }

    static func curl(url: String, token: String, model: String) -> String {
        """
        curl \(url)/v1/chat/completions \\
          -H "Authorization: Bearer \(token)" \\
          -H "Content-Type: application/json" \\
          -d '{"model": "\(model)", "messages": [{"role": "user", "content": "Hello"}]}'
        """
    }

    static func copy(_ text: String) {
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
    }
}
