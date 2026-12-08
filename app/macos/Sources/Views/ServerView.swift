import SwiftUI

/// Settings › Valtz Server (DESIGN §9e): Valtz for agents and harnesses
/// elsewhere on this Mac -- or the local network. Its two faces, each
/// switched on here: the MCP SERVER, an external agent (Claude Code,
/// Codex) operating Valtz with the tools Valtz's own agent has, each step
/// seen in the Agent chat; the INFERENCE PROVIDER, a harness (opencode,
/// Claude Code) thinking on this Mac's helpers through OpenAI's and
/// Anthropic's APIs, and making pictures, clips, songs and speech on
/// Valtz's models. Below each, what to paste into the harness.
struct ServerView: View {
    @Bindable var model: AppModel
    @State private var port = ""
    @State private var showToken = false
    /// The provider's snippets name Valtz's MCP server too.
    @AppStorage("server.snippetWithMCP") private var withMCP = true

    var body: some View {
        Form {
            Section { SettingsHeader(page: .server) }
            if let s = model.server {
                switches(s)
                connection(s)
                if s.mcp { mcpSection(s) }
                if s.provider {
                    providerSection(s)
                    ProviderDetails(model: model, s: s, url: url,
                                    shown: shown, withMCP: $withMCP)
                }
            } else {
                Section {
                    Text("The server is not available in this build.")
                        .foregroundStyle(.secondary)
                }
            }
        }
        .formStyle(.grouped)
        .onAppear {
            model.reloadServer()
            port = model.server.map { String($0.port) } ?? ""
        }
        // Clients come and go: what it says of them read again.
        .task {
            while !Task.isCancelled {
                try? await Task.sleep(for: .seconds(2))
                model.reloadServer()
            }
        }
    }

    private var url: String {
        let p = model.serverState?.port ?? model.server?.port ?? 0
        return "http://\(ServerSnippets.host(lan: model.server?.lan ?? false)):\(p)"
    }

    private var token: String { model.server?.token ?? "" }

    /// The token as shown: hidden unless asked.
    private func shown(_ text: String) -> String {
        guard !showToken, !token.isEmpty else { return text }
        return text.replacingOccurrences(of: token, with: "vz-••••••••")
    }

    // MARK: Its two faces

    private func switches(_ s: ServerSettings) -> some View {
        Section {
            Toggle(isOn: Binding(get: { s.mcp },
                                 set: { model.setServer(["mcp": $0]) })) {
                Label("MCP Server", systemImage: "hammer.fill")
            }
            .settingsMark(String(localized: "MCP Server"))
            Text("An agent elsewhere — Claude Code, Codex, any MCP client — works on the project in front with Valtz's own tools: compositions and pages, layers, text and shapes, assets, and pictures, clips, music and speech generated here. Each step shows in the Agent chat.")
                .font(.callout).foregroundStyle(.secondary)
            Toggle(isOn: Binding(get: { s.provider },
                                 set: { model.setServer(["provider": $0]) })) {
                Label("Inference Provider", systemImage: "cpu.fill")
            }
            .settingsMark(String(localized: "Inference Provider"))
            Text("A harness — opencode, Claude Code, any OpenAI or Anthropic client — thinks on this Mac's helpers, pictures in its messages, and makes pictures, clips, songs and speech on Valtz's models: in the place of a server like Ollama.")
                .font(.callout).foregroundStyle(.secondary)
        }
    }

    // MARK: Where it listens

    private func connection(_ s: ServerSettings) -> some View {
        Section {
            LabeledContent("Status") {
                if let st = model.serverState, st.running {
                    Text("Listening at \(url)")
                        .textSelection(.enabled)
                        .foregroundStyle(.secondary)
                } else if !model.serverError.isEmpty {
                    Text(model.serverError).foregroundStyle(.red)
                } else if s.mcp || s.provider {
                    Text("Not listening").foregroundStyle(.red)
                } else {
                    Text("Off").foregroundStyle(.secondary)
                }
            }
            .settingsMark(String(localized: "Status"))
            TextField("Port", text: $port)
                .onSubmit {
                    if let p = Int(port) { model.setServer(["port": p]) }
                }
                .settingsMark(String(localized: "Port"))
            Toggle("Allow connections from the local network",
                   isOn: Binding(get: { s.lan },
                                 set: { model.setServer(["lan": $0]) }))
                .settingsMark(String(localized: "Local network"))
            LabeledContent("Token") {
                HStack {
                    Text(verbatim: showToken ? s.token : "vz-••••••••")
                        .font(.system(.body, design: .monospaced))
                        .textSelection(.enabled)
                    Button(showToken ? "Hide" : "Show") {
                        showToken.toggle()
                    }
                    Button("Copy") { ServerSnippets.copy(s.token) }
                    Button("New Token") { model.newServerToken() }
                }
            }
            .settingsMark(String(localized: "Token"))
            if let st = model.serverState, st.requests > 0 {
                LabeledContent("Requests") {
                    Text(verbatim: "\(st.requests)" +
                         (st.lastClient.isEmpty ? "" : " · \(st.lastClient)"))
                        .foregroundStyle(.secondary)
                        .lineLimit(1)
                }
            }
        } header: {
            Text("Connection")
        } footer: {
            Text("Every request carries the token: as “Authorization: Bearer” or Anthropic's “x-api-key”. A new token refuses the old one. On the local network, any Mac with the token may use this Mac's models and change the project in front: keep it to networks you trust.")
                .foregroundStyle(.secondary)
        }
    }

    // MARK: The MCP server

    private func mcpSection(_ s: ServerSettings) -> some View {
        Section {
            Toggle("Ask before each step that changes the project",
                   isOn: Binding(get: { s.mcpReview },
                                 set: { model.setServer(["mcp_review": $0]) }))
                .settingsMark(String(localized: "Ask before each step"))
            Picker("Tools", selection: Binding(
                get: { s.mcpTools },
                set: { model.setServer(["mcp_tools": $0]) })) {
                Text("Edit the project").tag("full")
                Text("Look, and add to Assets").tag("chat")
            }
            .settingsMark(String(localized: "Tools"))
            Picker("Enhance prompts with", selection: Binding(
                get: { s.mcpEnhance ?? "client" },
                set: { model.setServer(["mcp_enhance": $0]) })) {
                Text("The agent itself").tag("client")
                Text("This Mac's helper").tag("helper")
            }
            .settingsMark(String(localized: "Enhance prompts with"))
            Picker("Write programs with", selection: Binding(
                get: { s.mcpProcedural ?? "client" },
                set: { model.setServer(["mcp_procedural": $0]) })) {
                Text("The agent itself").tag("client")
                Text("Valtz's procedural agent").tag("helper")
            }
            .settingsMark(String(localized: "Write programs with"))
            let clients = model.serverState?.mcpClients ?? []
            LabeledContent("Connected") {
                if clients.isEmpty {
                    Text("No agent").foregroundStyle(.secondary)
                } else {
                    Text(clients.map(\.client).joined(separator: ", "))
                        .foregroundStyle(.secondary)
                }
            }
            SnippetRow(title: String(localized: "Claude Code"),
                       text: ServerSnippets.claudeCodeMCP(url: url,
                                                          token: token),
                       shown: shown)
            SnippetRow(title: String(localized: "Codex"),
                       text: ServerSnippets.codexMCP(
                           valtzctl: model.valtzctlPath),
                       shown: shown)
            SnippetRow(title: String(localized: "Other MCP clients"),
                       text: ServerSnippets.genericMCP(url: url,
                                                       token: token),
                       shown: shown)
        } header: {
            Text("MCP Server")
        } footer: {
            Text("It works on the project of the window in front; the agent may pick another open one. Codex — and any client that starts its servers itself — reaches it through Valtz's valtzctl, which reads the token here. Each client's steps show in the Agent chat, to approve or stop. Enhance prompts with the agent itself: it is handed the chosen model's prompt-writing skill and writes the prompt on its own model; Valtz reads it as it reads its helper's. Write programs with the agent itself: its make_program hands it Valtz's procedural guide and the task, and it draws its code with render_program; or Valtz's own procedural agent writes and draws it. Each step an agent starts is said on Valtz's screen.")
                .foregroundStyle(.secondary)
        }
    }

    // MARK: The inference provider

    private var chatModels: [HelperList.Helper] {
        (model.helpers?.models ?? []).filter { $0.state == "installed" }
    }

    private func providerSection(_ s: ServerSettings) -> some View {
        Section {
            Picker("Default model", selection: Binding(
                get: { s.defaultModel },
                set: { model.setServer(["default_model": $0]) })) {
                Text("The Agent's model").tag("")
                ForEach(chatModels) { m in
                    Text(verbatim: m.name).tag(m.id)
                }
            }
            .settingsMark(String(localized: "Default model"))
            Toggle("Answer a model Valtz does not have with the default",
                   isOn: Binding(get: { s.anyModel },
                                 set: { model.setServer(["any_model": $0]) }))
                .settingsMark(String(localized: "Any model name"))
            Picker("Thinking", selection: Binding(
                get: { s.thinking },
                set: { model.setServer(["thinking": $0]) })) {
                Text("Off unless asked").tag("off")
                Text("On unless asked").tag("on")
            }
            .settingsMark(String(localized: "Thinking"))
            Toggle("Pictures, clips, songs, speech and transcripts",
                   isOn: Binding(get: { s.media },
                                 set: { model.setServer(["media": $0]) }))
                .settingsMark(String(localized: "Media"))
            if s.media {
                Picker("Keep what is made in", selection: Binding(
                    get: { s.results },
                    set: { model.setServer(["results": $0]) })) {
                    Text("Valtz Server's own project").tag("server")
                    Text("The project in front").tag("front")
                }
                .settingsMark(String(localized: "Keep what is made in"))
            }
        } header: {
            Text("Inference Provider")
        } footer: {
            Text("OpenAI's /v1/chat/completions and /v1/responses and Anthropic's /v1/messages, streamed or whole, with tools and pictures; /v1/models lists what is here. Media: /v1/images/generations and /edits, /v1/audio/speech, /v1/audio/transcriptions, /v1/audio/music and /v1/videos.")
                .foregroundStyle(.secondary)
        }
        .settingsMark(String(localized: "Inference Provider"))
    }
}

extension ServerView {
    /// Each model's own knobs, as the Agent has them, and what to paste.
    struct ProviderDetails: View {
        @Bindable var model: AppModel
        let s: ServerSettings
        let url: String
        let shown: (String) -> String
        @Binding var withMCP: Bool

        var body: some View {
            let models = (model.helpers?.models ?? []).filter {
                $0.state == "installed"
            }
            Section {
                ForEach(models) { m in
                    ModelKnobsRow(model: model, s: s, helper: m)
                }
            } header: {
                Text("Each Model")
            } footer: {
                Text("A model's memory and speed as it runs here for a harness. Unset, it runs as Settings › Agentic Helper › Agent sets it when it is the Agent's model.")
                    .foregroundStyle(.secondary)
            }
            Section {
                Toggle("Add Valtz's MCP server to each", isOn: $withMCP)
                let ids = models.isEmpty
                    ? [(id: "qwen3.5-9b", name: "Qwen3.5 9B")]
                    : models.map { (id: $0.id, name: $0.name) }
                let first = s.defaultModel.isEmpty ? ids[0].id : s.defaultModel
                SnippetRow(title: String(localized: "Claude Code"),
                           text: ServerSnippets.claudeCodeProvider(
                               url: url, token: s.token, model: first,
                               mcp: withMCP && s.mcp),
                           shown: shown)
                SnippetRow(title: String(localized: "Codex"),
                           text: ServerSnippets.codexProvider(
                               url: url, token: s.token, model: first,
                               valtzctl: model.valtzctlPath,
                               mcp: withMCP && s.mcp),
                           shown: shown)
                SnippetRow(title: String(localized: "opencode"),
                           text: ServerSnippets.opencode(
                               url: url, token: s.token, models: ids,
                               mcp: withMCP && s.mcp),
                           shown: shown)
                SnippetRow(title: String(localized: "Any OpenAI client"),
                           text: ServerSnippets.curl(url: url, token: s.token,
                                                     model: first),
                           shown: shown)
            } header: {
                Text("Connect a Harness")
            } footer: {
                Text(s.mcp
                     ? "With Valtz's MCP server added, the harness also works on the project in front with Valtz's tools."
                     : "Switch the MCP Server on to give a harness Valtz's tools too.")
                    .foregroundStyle(.secondary)
            }
        }
    }

    /// A model's Memory, Expert Cache, Int8 Prefill and N-gram Table for
    /// the provider.
    struct ModelKnobsRow: View {
        @Bindable var model: AppModel
        let s: ServerSettings
        let helper: HelperList.Helper

        private var knobs: ServerSettings.ModelKnobs {
            s.models?[helper.id] ?? .init()
        }

        private func set(_ key: String, _ value: Any?) {
            var all: [String: Any] = [:]
            for (id, k) in s.models ?? [:] {
                var o: [String: Any] = [:]
                if let v = k.memoryGb { o["memory_gb"] = v }
                if let v = k.expertCacheGb { o["expert_cache_gb"] = v }
                if let v = k.i8Prefill { o["i8_prefill"] = v }
                if let v = k.ngramResident { o["ngram_resident"] = v }
                all[id] = o
            }
            var mine = all[helper.id] as? [String: Any] ?? [:]
            mine[key] = value
            all[helper.id] = mine.compactMapValues { $0 }
            model.setServer(["models": all])
        }

        /// A Mixture of Experts whose experts stream from disk.
        private var streamsExperts: Bool {
            helper.id.contains("deepseek") || helper.id.contains("flash-next")
                || helper.id.contains("inkling")
                || helper.id.contains("qwen4-35b-a3b")
        }

        var body: some View {
            DisclosureGroup {
                Picker("Memory", selection: Binding(
                    get: { knobs.memoryGb ?? 0 },
                    set: { set("memory_gb", $0) })) {
                    Text("As the Agent's").tag(0)
                    ForEach([32, 64, 128, 192], id: \.self) { g in
                        Text("\(g) GB").tag(g)
                    }
                }
                if streamsExperts {
                    Picker("Expert Cache", selection: Binding(
                        get: { knobs.expertCacheGb ?? 0 },
                        set: { set("expert_cache_gb", $0) })) {
                        Text("Auto").tag(0)
                        ForEach([4, 8, 12, 16, 32, 64, 128],
                                id: \.self) { g in
                            Text("\(g) GB").tag(g)
                        }
                    }
                }
                Picker("Int8 Prefill", selection: Binding(
                    get: { knobs.i8Prefill ?? "auto" },
                    set: { set("i8_prefill", $0) })) {
                    Text("Auto").tag("auto")
                    Text("On").tag("on")
                    Text("Off").tag("off")
                }
                if helper.id.contains("flash-next") {
                    Toggle("N-gram Table in Memory", isOn: Binding(
                        get: { knobs.ngramResident ?? false },
                        set: { set("ngram_resident", $0) }))
                }
            } label: {
                HStack {
                    Text(verbatim: helper.name)
                    Spacer()
                    Text(verbatim: helper.id)
                        .font(.system(.caption, design: .monospaced))
                        .foregroundStyle(.secondary)
                        .textSelection(.enabled)
                    if let c = helper.context?.here, c > 0 {
                        Text("\(c / 1024)k context")
                            .font(.caption).foregroundStyle(.secondary)
                    }
                }
            }
        }
    }
}

/// A text to paste into a harness: shown in a box, copied whole.
struct SnippetRow: View {
    let title: String
    let text: String
    let shown: (String) -> String

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Text(verbatim: title).font(.headline)
                Spacer()
                Button("Copy") { ServerSnippets.copy(text) }
            }
            ScrollView(.horizontal, showsIndicators: false) {
                Text(verbatim: shown(text))
                    .font(.system(size: 11, design: .monospaced))
                    .textSelection(.enabled)
                    .fixedSize(horizontal: true, vertical: true)
                    .padding(8)
            }
            .background(.quaternary.opacity(0.5),
                        in: RoundedRectangle(cornerRadius: 6))
        }
        .padding(.vertical, 2)
    }
}
