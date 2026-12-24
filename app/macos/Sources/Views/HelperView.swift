import SwiftUI

/// Settings › Agentic Helper: the model that writes prompts with the
/// person (Enhance, a song's lyrics, a voice's directions) and reads what
/// they ask for. Which one -- Auto, the tier's pick, or one by name, kept
/// by the core so valtzctl takes it too -- and how it runs: the sampler
/// its model card recommends, and the drafter it decodes ahead with; and
/// how often it looks when it watches a clip (a video summary, DESIGN
/// §4i); where the agent thinks and with what (AgentSettingsSection);
/// how long a conversation it reads -- its context -- and whether the agent compacts
/// one past it (DESIGN §9b); and, for debugging, whether the agent's
/// turns show their speed.
struct HelperView: View {
    @Bindable var model: AppModel

    var body: some View {
        Form {
            Section { SettingsHeader(page: .helper) }
            if let list = model.helpers {
                Section("Model") {
                    Picker("Helper", selection: Binding(
                        get: { list.choice },
                        set: { model.chooseHelper($0) })) {
                        Text(autoLabel(list)).tag("")
                        Divider()
                        ForEach(list.models) { h in
                            Text(label(h)).tag(h.id)
                        }
                    }
                    .settingsMark(String(localized: "Helper"),
                                  String(localized: "Enhance"))
                    inUse(list)
                }
                Section {
                    Picker("Keep Loaded", selection: Binding(
                        get: { Self.keepChoice(list.keepLoaded ?? 600) },
                        set: { model.setHelperKeepLoaded($0) })) {
                        Text("Unload after each request").tag(0.0)
                        Text("5 minutes").tag(300.0)
                        Text("10 minutes").tag(600.0)
                        Text("30 minutes").tag(1800.0)
                        Text("1 hour").tag(3600.0)
                    }
                    .settingsMark(String(localized: "Keep Loaded"))
                } header: {
                    Text("Memory")
                        .settingsMark(String(localized: "Memory"))
                } footer: {
                    Text("Kept loaded, the next request starts at once instead of reading the whole model again. A generation that needs the memory unloads it first.")
                        .foregroundStyle(.secondary)
                }
                videoSection(list)
                if let h = list.helper(list.using) {
                    Section("How It Runs") {
                        LabeledContent("Sampling") {
                            Text(sampling(h.sampling))
                                .multilineTextAlignment(.trailing)
                        }
                        .settingsMark(String(localized: "Sampling"))
                        if let d = h.dflash {
                            drafterPicker(list, h, d)
                        } else {
                            LabeledContent("Multi-token prediction") {
                                Text(mtp(h))
                                    .multilineTextAlignment(.trailing)
                            }
                            .settingsMark(String(localized: "Multi-token prediction"))
                        }
                        ThinkingPicker(model: model, helper: h)
                    }
                }
                if let m = list.micro {
                    microSection(m)
                }
                if let pw = list.planWriting {
                    planWritingSection(pw)
                }
                AgentSettingsSection(model: model)
                contextSection(list)
            } else {
                Section {
                    Text("No helper is known to this build.")
                        .foregroundStyle(.secondary)
                }
                AgentSettingsSection(model: model)
            }
            Section {
                Toggle("Show the Helper's Speed", isOn: Binding(
                    get: { model.agentShowsSpeed },
                    set: { model.setAgentShowsSpeed($0) }))
                    .settingsMark(String(localized: "Show the Helper's Speed"))
            } header: {
                Text("Debugging")
                    .settingsMark(String(localized: "Debugging"))
            } footer: {
                Text("Under each of the agent's turns and each suggested prompt, in small type: the tokens it read (prefill) and wrote (decode), how fast, how many tokens a round of its drafter bought and how many of its drafts were kept, and how much of the conversation it went on from.")
                    .foregroundStyle(.secondary)
            }
        }
        .formStyle(.grouped)
        .onAppear { model.refreshMachine() }
    }

    /// THE MICRO AGENT (DESIGN §9c): a small model of Valtz's own for
    /// the short text tasks around a generation -- which one (Automatic:
    /// the best one downloaded; Off), and which tasks it does, each of
    /// which Valtz does without it as it did: a prompt named by its words,
    /// a Ref2VA clip's 2K pass reading words made by rule, the helper
    /// enhancing.
    @ViewBuilder
    private func microSection(_ m: HelperList.Micro) -> some View {
        Section {
            Picker("Model", selection: Binding(
                get: { m.model },
                set: { model.setMicro(["model": $0]) })) {
                Text(microAuto(m)).tag("")
                Text("Off").tag("off")
                Divider()
                ForEach(m.models) { e in
                    Text(microLabel(e)).tag(e.id)
                }
            }
            .settingsMark(String(localized: "Micro Agent"))
            Toggle("Name prompts and what is made from them",
                   isOn: Binding(get: { m.names },
                                 set: { model.setMicro(["names": $0]) }))
                .disabled(m.using.isEmpty)
                .settingsMark(String(localized: "Name prompts and what is made from them"))
            Toggle("Write a clip's words for its 2K pass",
                   isOn: Binding(get: { m.refine },
                                 set: { model.setMicro(["refine": $0]) }))
                .disabled(m.using.isEmpty)
                .help("A clip from references made past 768P is refined by MiniMax H3 FL2VA, which sees no references: the micro agent is shown the reference pictures and writes what the refine reads")
                .settingsMark(String(localized: "Write a clip's words for its 2K pass"))
            Toggle("Enhance in the helper's place",
                   isOn: Binding(get: { m.enhance },
                                 set: { model.setMicro(["enhance": $0]) }))
                .disabled(m.using.isEmpty)
                .settingsMark(String(localized: "Enhance in the helper's place"))
        } header: {
            Text("Micro Agent")
                .settingsMark(String(localized: "Micro Agent"))
        } footer: {
            Text(m.using.isEmpty
                 ? "A small model for short tasks: download LFM3-VL 2B (3.9 GB) in Settings › Capabilities › Micro agents. Until then a prompt is named by its words, a Ref2VA clip's 2K pass reads words made by rule, and the helper enhances."
                 : "A small model for short tasks, kept loaded as the helper is. A new prompt is named a moment after Start, in the background, and what is made from it takes that name. A clip from references past 768P waits a few seconds for its 2K pass's words. It enhances faster than the helper, and less carefully.")
                .foregroundStyle(.secondary)
        }
    }

    /// PLAN WRITING (Write Plan from Video, DESIGN §4ab): what it reads of
    /// a clip, a part a row -- each on or off by its switch, said ready or
    /// not, what it needs that is not here offered for download.
    @ViewBuilder
    private func planWritingSection(_ pw: HelperList.PlanWriting)
        -> some View {
        Section {
            Picker("Written In", selection: Binding(
                get: { pw.language ?? "en" },
                set: { model.setPlanWriting("language", $0) })) {
                Text("English").tag("en")
                Text("Simplified Chinese").tag("zh")
            }
            .help("The language of the plan's subjects and places, actions, camera and lighting. What is said in the clip -- its dialogue, subtitles, words on screen -- stays as said.")
            .settingsMark(String(localized: "Written In"),
                          String(localized: "Simplified Chinese"))
            ForEach(pw.features) { f in
                VStack(alignment: .leading, spacing: 4) {
                    if f.switchable {
                        Toggle(isOn: Binding(
                            get: { f.on },
                            set: { model.setPlanWriting(f.id, $0) })) {
                            planFeatureLabel(f)
                        }
                        .toggleStyle(.switch)
                    } else {
                        LabeledContent {
                            Text("Always on").foregroundStyle(.secondary)
                        } label: {
                            planFeatureLabel(f)
                        }
                    }
                    ForEach(f.models.filter { $0.state != "installed" }) { m in
                        HStack {
                            Text(m.need == "optional"
                                 ? String(localized: "Optional: \(m.name)")
                                 : m.need == "names"
                                     ? String(localized: "To name them: \(m.name)")
                                     : String(localized: "Needs \(m.name)"))
                                .font(.callout)
                                .foregroundStyle(m.need == "needs"
                                                 ? .orange : .secondary)
                            Spacer()
                            if model.jobs.values.contains(where: {
                                $0.purpose == "download" && $0.model == m.id
                                    && ($0.state == "queued"
                                        || $0.state == "running") }) {
                                Text("Downloading…")
                                    .font(.callout)
                                    .foregroundStyle(.secondary)
                            } else {
                                Button("Download") {
                                    model.download(model: m.id)
                                }
                                .controlSize(.small)
                            }
                        }
                        .padding(.leading, 12)
                    }
                }
                .settingsMark(planFeatureTitle(f.id))
                if f.id == "summary" {
                    planWatching(pw)
                }
            }
        } header: {
            Text("Plan Writing")
                .settingsMark(String(localized: "Plan Writing"),
                              String(localized: "Write Plan from Video"))
        } footer: {
            Text("Write Plan from Video lays a multi-shot plan on a clip's shots, then adds what each part below reads of it. A part turned off, or not ready here, is left out of the plan, and the plan says so.")
                .foregroundStyle(.secondary)
        }
    }

    /// How often and how large the shots are watched for their words --
    /// the plan's own (Write Plan reads every shot, however short), the
    /// size by default the Video Summary's.
    @ViewBuilder
    private func planWatching(_ pw: HelperList.PlanWriting) -> some View {
        Group {
            Picker("Frames", selection: Binding(
                // A frame in so many of the clip's own: tagged negative.
                get: { (pw.everyFrames ?? 0) > 0
                           ? -Double(pw.everyFrames ?? 0)
                           : Self.everyChoice(pw.every ?? 0) },
                set: { v in
                    if v < 0 {
                        model.setPlanWriting("every_frames", Int(-v))
                    } else {
                        model.setPlanWriting("every", v)
                    }
                })) {
                Text("Auto (two of the shortest shot)").tag(0.0)
                Divider()
                Text("Every 2 frames").tag(-2.0)
                Text("Every 4 frames").tag(-4.0)
                Text("Every 8 frames").tag(-8.0)
                Divider()
                Text("8 a second").tag(0.125)
                Text("4 a second").tag(0.25)
                Text("2 a second").tag(0.5)
                Text("One a second").tag(1.0)
                Text("One every 2 seconds").tag(2.0)
                Text("One every 3 seconds").tag(3.0)
                Text("One every 5 seconds").tag(5.0)
                Text("One every 10 seconds").tag(10.0)
            }
            Picker("Frame Size", selection: Binding(
                get: { pw.size ?? "" },
                set: { model.setPlanWriting("size", $0) })) {
                Text("As Video Summary (\(Self.sizeName(pw.videoSize ?? "standard")))").tag("")
                Divider()
                Text("Standard (576 × 320)").tag("standard")
                Text("High (864 × 480)").tag("high")
                Text("Highest (1152 × 640)").tag("highest")
            }
        }
        .padding(.leading, 12)
        .settingsMark(String(localized: "Frames"),
                      String(localized: "Frame Size"))
    }

    private static func sizeName(_ s: String) -> String {
        switch s {
        case "high": String(localized: "High")
        case "highest": String(localized: "Highest")
        default: String(localized: "Standard")
        }
    }

    private func planFeatureLabel(_ f: HelperList.PlanWriting.Feature)
        -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(planFeatureTitle(f.id))
            Text(planFeatureStatus(f))
                .font(.caption)
                .foregroundStyle(f.ready ? Color.secondary : Color.orange)
        }
    }

    private func planFeatureTitle(_ id: String) -> String {
        switch id {
        case "shots": String(localized: "Shots and camera")
        case "people": String(localized: "Subjects and their pictures")
        case "summary": String(localized: "What each shot shows")
        case "transcript": String(localized: "Dialogue and sounds")
        case "separate": String(localized: "Take the music out first")
        case "tempo": String(localized: "Music tempo")
        case "subtitles": String(localized: "Subtitles")
        default: String(localized: "Words on screen")
        }
    }

    /// What it does, and by what; or what it lacks.
    private func planFeatureStatus(_ f: HelperList.PlanWriting.Feature)
        -> String {
        let what: String = switch f.id {
        case "shots": String(localized: "Cuts, dissolves, fades and the camera's moves, by this Mac")
        case "people": String(localized: "Each person found, followed and told apart across the clip, their clearest face their picture")
        case "summary": String(localized: "Each shot described to be filmed again, and its light")
        case "transcript": String(localized: "What is said and heard, where")
        case "separate": String(localized: "The voice taken out of the music before the speech is heard, so a line over a score is heard right; the sounds still heard in the whole")
        case "tempo": String(localized: "The music's beats, by this Mac")
        case "subtitles": String(localized: "The subtitles over the picture, where each shows, read by this Mac")
        default: String(localized: "Signs and titles in the picture, read by this Mac")
        }
        guard f.ready else {
            return what + " · " + String(localized: "not ready here")
        }
        if f.id == "people",
           let namer = f.models.first(where: { $0.need == "names" }),
           namer.state == "installed" {
            return what + " · " + String(localized: "named by \(namer.name)")
        }
        return f.by.isEmpty ? what : what + " · " + f.by
    }

    /// "Automatic (LFM3-VL 2B)" while one is at work.
    private func microAuto(_ m: HelperList.Micro) -> String {
        guard m.model.isEmpty,
              let e = m.models.first(where: { $0.id == m.using })
        else { return String(localized: "Automatic") }
        return String(localized: "Automatic (\(e.name))")
    }

    /// Its name, and what it needs where it is not here.
    private func microLabel(_ e: HelperList.Micro.Model) -> String {
        e.state == "installed"
            ? e.name
            : String(localized: "\(e.name) · not downloaded")
    }

    /// LONG CONVERSATIONS (DESIGN §9b): how much the helper reads at once
    /// -- its context: Auto, its own as far as this Mac's memory holds it,
    /// or less -- and what the agent does past it: compacts the
    /// conversation (the model's notes on the work so far, and its latest
    /// turns) and goes on, or stops. A cloud model's window too, while
    /// the agent thinks in the cloud.
    @ViewBuilder
    private func contextSection(_ list: HelperList) -> some View {
        let c = list.helper(list.using)?.context
        // The agent's own model, where it is another (DeepSeek V4.1
        // Flash): the same Context, given as far as it fits there.
        let agent = model.agentSettings?.plan.flatMap { p in
            p.model == list.using ? nil : p
        }
        let most = max(Self.fits(c), Self.fits(agent?.context))
        Section {
            Picker("Context", selection: Binding(
                get: { Self.contextChoice(list.context ?? 0, c, most) },
                set: { model.setHelperContext($0) })) {
                Text(autoContextLabel(c)).tag(0)
                Divider()
                ForEach(Self.contextSizes(c, most), id: \.self) { n in
                    Text(tokens(n)).tag(n)
                }
            }
            .settingsMark(String(localized: "Context"))
            if let c {
                LabeledContent("This Mac Gives It") {
                    Text("\(c.here) of its \(c.model) tokens")
                }
                .settingsMark(String(localized: "This Mac Gives It"))
            }
            if let agent {
                LabeledContent("The Agent’s \(agent.name)") {
                    Text("\(agent.context.here) of its \(agent.context.model) tokens")
                }
            }
            if let s = model.agentSettings {
                Toggle("Compact Long Conversations", isOn: Binding(
                    get: { s.compact ?? true },
                    set: { model.setAgentSettings(["compact": $0]) }))
                    .settingsMark(String(localized: "Compact Long Conversations"))
                if s.backend == "cloud" {
                    cloudContextPicker(s)
                }
            }
        } header: {
            Text("Long Conversations")
                .settingsMark(String(localized: "Long Conversations"))
        } footer: {
            Text("The helper reads a conversation up to its context. Auto gives it as much of the model’s own as this Mac’s memory holds, its words kept beside the model; less leaves more memory for the pictures. Past it, the agent compacts the conversation: the model writes notes on the work so far, and goes on from them and its latest turns. Switched off, a session stops there. For sessions started after a change.")
                .foregroundStyle(.secondary)
        }
    }

    /// A cloud model's window: its provider's, or as its model has it.
    @ViewBuilder
    private func cloudContextPicker(_ s: AgentSettings) -> some View {
        Picker("Cloud Context", selection: Binding(
            get: { s.cloud.contextTokens ?? 0 },
            set: { model.setAgentSettings(["cloud": ["context_tokens": $0]]) })) {
            Text(providerContextLabel(s.cloud.provider)).tag(0)
            Divider()
            ForEach([32_768, 128_000, 200_000, 400_000, 1_000_000],
                    id: \.self) { n in
                Text(tokens(n)).tag(n)
            }
            if let n = s.cloud.contextTokens, n > 0,
               ![32_768, 128_000, 200_000, 400_000, 1_000_000].contains(n) {
                Text(tokens(n)).tag(n)
            }
        }
        .settingsMark(String(localized: "Cloud Context"))
    }

    private func providerContextLabel(_ provider: String) -> String {
        switch provider {
        case "anthropic":
            return String(localized: "The provider’s (\(tokens(200_000)))")
        case "openai":
            return String(localized: "The provider’s (\(tokens(128_000)))")
        default:
            return String(localized: "Found when the server refuses")
        }
    }

    private func autoContextLabel(_ c: HelperList.Context?) -> String {
        guard let c else { return String(localized: "Auto") }
        return String(localized: "Auto (\(tokens(c.auto)))")
    }

    private func tokens(_ n: Int) -> String {
        String(localized: "\(n) tokens")
    }

    /// The most a context fits here: what the memory holds beside the
    /// model (Auto's where the core gives no more).
    private static func fits(_ c: HelperList.Context?) -> Int {
        guard let c else { return 0 }
        return c.fits ?? c.auto
    }

    /// The sizes offered beside Auto: as far as `most` -- the most either
    /// the helper or the agent's own model fits here -- less than Auto's
    /// and, where Auto is held below what fits (DeepSeek V4.1 Flash), more.
    private static func contextSizes(_ c: HelperList.Context?,
                                     _ most: Int) -> [Int] {
        let all = [32_768, 65_536, 131_072, 262_144, 524_288, 1_048_576]
        guard c != nil || most > 0 else { return Array(all.prefix(4)) }
        return all.filter { $0 <= most && $0 != c?.auto }
    }

    /// The offered size nearest to what is set; Auto for none, or for one
    /// past what anything fits here (valtzctl may set any).
    private static func contextChoice(_ set: Int, _ c: HelperList.Context?,
                                      _ most: Int) -> Int {
        guard set > 0 else { return 0 }
        if most > 0, set > most { return 0 }
        let offered = contextSizes(c, most)
        return offered.min { abs($0 - set) < abs($1 - set) } ?? 0
    }

    /// What it drafts with, where a DFlash 2 drafter is offered: its MTP
    /// head (the default), or the drafter at 8 or 4 bits -- more memory
    /// beside the model, so never chosen for the person.
    @ViewBuilder
    private func drafterPicker(_ list: HelperList, _ h: HelperList.Helper,
                               _ d: HelperList.Drafter) -> some View {
        let dflash = list.drafter == "dflash"
        let tag = dflash ? "dflash:\(list.drafterBits ?? 8)" : "mtp"
        Picker("Drafter", selection: Binding(
            get: { tag },
            set: { v in
                let p = v.split(separator: ":")
                model.setHelperDrafter(String(p[0]),
                                       bits: p.count > 1 ? Int(p[1]) ?? 8
                                                         : 8)
            })) {
            if h.mtpIsDflash == true {
                Text("DFlash 2 · as released (about \(held(d, 0)) more)")
                    .tag("mtp")
            } else {
                Text("MTP head").tag("mtp")
            }
            Text("DFlash 2 · 8-bit (about \(held(d, 8)) more)")
                .tag("dflash:8")
            Text("DFlash 2 · 4-bit (about \(held(d, 4)) more)")
                .tag("dflash:4")
        }
        .settingsMark(String(localized: "Drafter"),
                      String(localized: "Multi-token prediction"))
        if (dflash || h.mtpIsDflash == true) && d.state != "installed" {
            LabeledContent {
                Button("Open Capabilities") {
                    model.openCapabilities(family: "helpers")
                }
            } label: {
                if h.mtpIsDflash == true {
                    Text("\(d.name) is not downloaded: it decodes without a drafter until it is.")
                        .foregroundStyle(.secondary)
                } else {
                    Text("\(d.name) is not downloaded: the MTP head drafts until it is.")
                        .foregroundStyle(.secondary)
                }
            }
        } else if dflash {
            Text("It drafts a block of words at a time, which the model checks in one pass. It holds more memory beside the model; on a Mac without much to spare, the MTP head is as fast.")
                .foregroundStyle(.secondary)
        }
    }

    /// What the drafter holds beside the model at `bits`, as the catalog
    /// has it -- the 27B's 2.2 GB at 8, Flash-Next's 0.6 -- "1.3 GB".
    private func held(_ d: HelperList.Drafter, _ bits: Int) -> String {
        let gb = d.heldGb?[String(bits)]
            ?? (d.diskGb ?? 0) * (bits == 0 ? 1.0 : bits == 8 ? 0.58 : 0.34)
        return gb.formatted(.number.precision(.fractionLength(0...2)))
            + " GB"
    }

    /// How often a video summary looks at the clip -- Auto by its length,
    /// up to eight frames a second for a short one, or as chosen -- and
    /// how large each frame is read (DESIGN §4i).
    @ViewBuilder
    private func videoSection(_ list: HelperList) -> some View {
        Section {
            Picker("Frames", selection: Binding(
                get: { Self.everyChoice(list.videoEvery ?? 0) },
                set: { model.setVideoEvery($0) })) {
                Text("Auto (by the clip's length)").tag(0.0)
                Divider()
                Text("8 a second").tag(0.125)
                Text("4 a second").tag(0.25)
                Text("2 a second").tag(0.5)
                Text("One a second").tag(1.0)
                Text("One every 2 seconds").tag(2.0)
                Text("One every 3 seconds").tag(3.0)
                Text("One every 5 seconds").tag(5.0)
                Text("One every 10 seconds").tag(10.0)
            }
            .settingsMark(String(localized: "Frames"))
            Picker("Frame Size", selection: Binding(
                get: { list.videoSize ?? "standard" },
                set: { model.setVideoSize($0) })) {
                Text("Standard (576 × 320)").tag("standard")
                Text("High (864 × 480)").tag("high")
                Text("Highest (1152 × 640)").tag("highest")
            }
            .settingsMark(String(localized: "Frame Size"))
        } header: {
            Text("Video Summary")
                .settingsMark(String(localized: "Video Summary"))
        } footer: {
            VStack(alignment: .leading, spacing: 4) {
                Text("A clip is read a frame at a time, landscape or portrait, upright, cut into scenes where the picture changes, and each scene told in a few sentences, then the whole. More frames, and larger ones, see more and take longer: a frame is about 180 of the model's words to read at Standard, 400 at High, 720 at Highest.")
                Text(autoEveryNote(list))
            }
            .foregroundStyle(.secondary)
        }
    }

    /// What Auto does here, by the memory's bandwidth (the core's rule:
    /// Controller::video_every).
    private func autoEveryNote(_ list: HelperList) -> String {
        let bw = list.memoryBandwidthGbs ?? 0
        guard bw > 0 && bw < 200 else {
            return String(localized: "Auto reads about 80 frames of a short clip: 8 a second up to 10 seconds, 4 up to 20, 2 up to 40, then one a second.")
        }
        return String(localized: "This Mac's memory moves \(String(Int(bw.rounded()))) GB/s, under 200, so Auto reads about 40 frames of a short clip: 8 a second up to 5 seconds, 4 up to 10, 2 up to 20, 1 up to 40, then one every 2 seconds.")
    }

    /// The offered interval nearest to what is set (valtzctl may set any),
    /// by ratio: 0.2 s is 4 a second's.
    private static func everyChoice(_ s: Double) -> Double {
        guard s > 0 else { return 0 }
        let offered: [Double] = [0.125, 0.25, 0.5, 1, 2, 3, 5, 10]
        return offered.min { abs(log($0 / s)) < abs(log($1 / s)) } ?? 1
    }

    /// The offered time nearest to what is kept (valtzctl may set any).
    private static func keepChoice(_ s: Double) -> Double {
        let offered: [Double] = [0, 300, 600, 1800, 3600]
        return offered.min { abs($0 - s) < abs($1 - s) } ?? 600
    }

    private func autoLabel(_ list: HelperList) -> String {
        if let h = list.helper(list.auto) {
            return String(localized: "Auto (\(h.name))")
        }
        return String(localized: "Auto")
    }

    /// A helper's name, and what keeps it from running here.
    private func label(_ h: HelperList.Helper) -> String {
        if h.state != "installed" {
            return String(localized: "\(h.name) — not downloaded")
        }
        if !h.fits {
            return String(localized: "\(h.name) — needs \(String(h.minRamGb)) GB")
        }
        return h.name
    }

    /// Which one runs, when that is not plain from the picker: Auto's pick,
    /// or Auto's while the chosen one is not here.
    @ViewBuilder
    private func inUse(_ list: HelperList) -> some View {
        let using = list.helper(list.using)?.name ?? list.using
        if list.choice.isEmpty {
            if list.using.isEmpty {
                Text("No helper fits this Mac.")
                    .foregroundStyle(.secondary)
            } else {
                Text("Auto takes the best helper this Mac keeps in memory: \(using).")
                    .foregroundStyle(.secondary)
            }
        } else if let chosen = list.helper(list.choice) {
            if list.using != list.choice {
                LabeledContent {
                    Button("Open Capabilities") {
                        model.openCapabilities(family: "helpers")
                    }
                } label: {
                    Text("\(chosen.name) is not downloaded: \(using) runs until it is.")
                        .foregroundStyle(.secondary)
                }
            } else if !chosen.fits {
                Text("\(chosen.name) is offered from \(String(chosen.minRamGb)) GB of memory. On this Mac its weights may not all stay in memory, and it can write very slowly.")
                    .foregroundStyle(.orange)
            }
        }
    }

    /// The sampler, as its model card gives it.
    private func sampling(_ s: HelperList.Sampling) -> String {
        guard let t = s.temperature else {
            return String(localized: "Greedy: the likeliest word each time")
        }
        var parts = [String(localized: "Temperature \(number(t))")]
        if let p = s.topP, p < 1 {
            parts.append(String(localized: "top-p \(number(p))"))
        }
        if let k = s.topK, k > 0 {
            parts.append(String(localized: "top-k \(String(k))"))
        }
        if let m = s.minP, m > 0 {
            parts.append(String(localized: "min-p \(number(m))"))
        }
        if let pp = s.presencePenalty, pp != 0 {
            parts.append(String(localized: "presence penalty \(number(pp))"))
        }
        if let rp = s.repetitionPenalty, rp != 1 {
            parts.append(String(localized: "repetition penalty \(number(rp))"))
        }
        return parts.joined(separator: " · ")
    }

    private func mtp(_ h: HelperList.Helper) -> String {
        guard h.mtp else { return String(localized: "None") }
        guard let d = h.drafter else {
            return String(localized: "Its own head drafts ahead")
        }
        return d.state == "installed"
            ? String(localized: "\(d.name) drafts ahead")
            : String(localized: "\(d.name) is not downloaded: one word at a time")
    }

    /// 0.7, 1.5: as typed, not as the locale groups numbers.
    private func number(_ v: Double) -> String {
        var s = String(format: "%.2f", v)
        while s.hasSuffix("0") { s.removeLast() }
        if s.hasSuffix(".") { s.removeLast() }
        return s
    }
}

/// Settings › Agentic Helper › Agent (DESIGN §9b): where the agent's
/// model
/// thinks -- the helper (this Mac's, or a fleet member's, as Offload
/// Policies send agent turns) or a cloud API -- which model it is here
/// (the Agentic Helper's, or one of its own: DeepSeek V4.1 Flash) and the
/// most that model may hold, whether each step it takes waits for the
/// person, and a cloud's provider, model and key (into the Keychain,
/// never kept here).
/// How a helper THINKS, for Enhance and the agent's turns on it (Settings
/// › Agentic Helper; Controller::set_helper_thinking): Off -- it answers
/// straight away, the default -- or On, or a level where its chat
/// template takes one. A model that always reasons (Inkling 2) is at its
/// least at Off. Kept per model.
struct ThinkingPicker: View {
    @Bindable var model: AppModel
    let helper: HelperList.Helper

    var body: some View {
        if let t = helper.thinking {
            Picker("Thinking", selection: Binding(
                get: { t.level },
                set: { model.setHelperThinking(helper.id, level: $0) })) {
                ForEach(t.levels, id: \.self) { l in
                    Text(Self.label(l, always: t.always)).tag(l)
                }
            }
            .settingsMark(String(localized: "Thinking"))
            .help(t.always
                  ? String(localized: "This model always reasons; Off asks it for the least. Its reasoning is never shown as its answer.")
                  : String(localized: "Thinking, the model reasons before it answers: better on hard requests, slower. Its reasoning is never shown as its answer."))
        } else {
            LabeledContent("Thinking") {
                Text("Off: it answers straight away")
            }
            .settingsMark(String(localized: "Thinking"))
        }
    }

    static func label(_ level: String, always: Bool) -> String {
        switch level {
        case "off":
            always ? String(localized: "Least: it always reasons")
                   : String(localized: "Off: it answers straight away")
        case "on": String(localized: "On")
        case "low": String(localized: "Low")
        case "medium": String(localized: "Medium")
        // Its own key: the frame size's "High" is another word.
        case "high": String(localized: "thinking.high",
                            defaultValue: "High")
        default: level
        }
    }
}

struct AgentSettingsSection: View {
    @Bindable var model: AppModel
    /// The key typed, until it is saved: never written anywhere else.
    @State private var key = ""

    var body: some View {
        if let s = model.agentSettings {
            Section {
                Picker("Thinks On", selection: Binding(
                    get: { s.backend },
                    set: { model.setAgentSettings(["backend": $0]) })) {
                    Text("Agentic Helper").tag("helper")
                    Text("Cloud").tag("cloud")
                }
                .settingsMark(String(localized: "Thinks On"),
                              String(localized: "Cloud"))
                Toggle("Ask before each step", isOn: Binding(
                    get: { s.review },
                    set: { model.setAgentSettings(["review": $0]) }))
                    .settingsMark(String(localized: "Ask before each step"))
                if s.backend == "helper" {
                    modelRows(s)
                    Picker("A member keeps its context", selection: Binding(
                        get: { s.lease },
                        set: { model.setAgentSettings(["lease": $0]) })) {
                        Text("5 minutes").tag(300.0)
                        Text("10 minutes").tag(600.0)
                        Text("30 minutes").tag(1800.0)
                        Text("1 hour").tag(3600.0)
                    }
                    .settingsMark(String(localized: "A member keeps its context"))
                } else {
                    cloudRows(s)
                }
            } header: {
                Text("Agent")
                    .settingsMark(String(localized: "Agent"))
            } footer: {
                Text(s.backend == "cloud"
                     ? "The agent's turns go to the provider: your requests, its steps and the names and words in the project. Pictures it looks at go too."
                     : "Its turns run on this Mac's helper -- or on a fleet member's, as Offload Policies send Agent Turns: a Mac with the memory for the model, beside one with the GPU for the pictures. A member keeps the conversation in memory between turns, as long as set here.")
                    .foregroundStyle(.secondary)
            }
        }
    }

    /// The model it thinks with here -- the Agentic Helper's, or a
    /// helper of its own -- and the most that model may hold: its expert
    /// cache sized within it (a Mixture of Experts too large for the Mac
    /// keeps the experts it can and reads the rest from disk), the rest of
    /// the memory left to the pictures and clips.
    @ViewBuilder
    private func modelRows(_ s: AgentSettings) -> some View {
        let list = model.helpers
        Picker("Model", selection: Binding(
            get: { s.model ?? "" },
            set: { model.setAgentSettings(["model": $0]) })) {
            Text(sameLabel(list)).tag("")
            Divider()
            ForEach(list?.models ?? []) { h in
                Text(label(h)).tag(h.id)
            }
            if let id = s.model, !id.isEmpty,
               list?.helper(id) == nil {
                Text(verbatim: id).tag(id)
            }
        }
        .settingsMark(String(localized: "Model"),
                      String(localized: "DeepSeek"))
        // Its thinking, where its model is not the helper's (whose own
        // row is under How It Runs): the same setting, by model.
        if let id = s.using, !id.isEmpty, id != list?.using,
           let h = list?.helper(id) {
            ThinkingPicker(model: model, helper: h)
        }
        if let id = s.model, !id.isEmpty, let using = s.using, using != id,
           let chosen = list?.helper(id) {
            LabeledContent {
                Button("Open Capabilities") {
                    model.openCapabilities(family: "helpers")
                }
            } label: {
                Text("\(chosen.name) is not downloaded: \(name(using, list)) thinks until it is.")
                    .foregroundStyle(.secondary)
            }
        }
        Picker("Memory", selection: Binding(
            get: { s.memoryGb ?? 0 },
            set: { model.setAgentSettings(["memory_gb": $0]) })) {
            Text("No Limit").tag(0)
            Divider()
            ForEach(Self.memorySizes, id: \.self) { gb in
                Text("\(String(gb)) GB").tag(gb)
            }
            if let gb = s.memoryGb, gb > 0, !Self.memorySizes.contains(gb) {
                Text("\(String(gb)) GB").tag(gb)
            }
        }
        .settingsMark(String(localized: "Memory"),
                      String(localized: "Agent Memory"))
        Text(memoryNote(s))
            .font(.caption)
            .foregroundStyle(.secondary)
        if let p = s.plan, p.streams {
            expertCacheRows(s, p)
        }
        prefillRows(s)
        if let p = s.plan, (p.ngramGb ?? 0) > 0 {
            ngramRows(s, p)
        }
    }

    /// THE N-GRAM TABLE IN MEMORY: Qwen3.8 Flash-Next reads a prompt's
    /// n-gram rows from disk -- a few hundred thousand small reads, the
    /// first part of a long prompt waiting on its own -- or, on, holds
    /// the table (38 GB) in memory, filled after the load: a long prompt
    /// read about a third faster. vpipe takes it only where the model with
    /// every expert and the table fit; the note says what it costs here.
    @ViewBuilder
    private func ngramRows(_ s: AgentSettings, _ p: AgentMemoryPlan)
        -> some View {
        Toggle("N-gram Table in Memory", isOn: Binding(
            get: { s.ngramResident ?? false },
            set: { model.setAgentSettings(["ngram_resident": $0]) }))
            .settingsMark(String(localized: "N-gram Table in Memory"))
        Text(ngramNote(p))
            .font(.caption)
            .foregroundStyle(.secondary)
    }

    private func ngramNote(_ p: AgentMemoryPlan) -> String {
        let table = Self.gb(p.ngramGb ?? 0)
        let what = String(localized: "Holds the model's \(table) n-gram table in memory, filled after it loads, instead of reading a prompt's rows from the SSD: a long prompt read about a third faster, the replies the same.")
        switch p.ngram {
        case "held":
            return what + " " + String(localized: "It fits here, beside every expert: the model then holds about \(Self.gb(p.holdsGb ?? 0)), \(table) more, which leaves less room for its conversation and for pictures and clips beside it. For the model's next load.")
        case "disk":
            if p.ngramWhy == "cache" {
                return what + " " + String(localized: "Not with the Expert Cache set below every expert: the table is held only beside all of them. Its rows are read from the SSD.")
            }
            return what + " " + String(localized: "It does not fit here beside every expert and the conversation: its rows are read from the SSD, as when it is off.")
        default:
            return what + " " + String(localized: "Taken only where the model with every expert and the table fit -- about \(table) more than it holds now. For the model's next load.")
        }
    }

    private static let memorySizes = [64, 128, 192]

    /// INT8 PREFILL: how the agent's model reads its prompts -- a long
    /// conversation's GEMMs in int8 on an M5's matrix cores, about twice
    /// their 16-bit rate, its tokens not exactly the 16-bit ones; the
    /// reply written as ever. Auto is the model's own way (Qwen3.8
    /// Flash-Next's on, the rest off); On and Off the person's.
    @ViewBuilder
    private func prefillRows(_ s: AgentSettings) -> some View {
        let cores = s.matrixCores ?? true
        Picker("Int8 Prefill", selection: Binding(
            get: { s.i8Prefill ?? "auto" },
            set: { model.setAgentSettings(["i8_prefill": $0]) })) {
            Text(s.i8PrefillModel == true
                 ? String(localized: "Auto (on for this model)")
                 : String(localized: "Auto (off for this model)"))
                .tag("auto")
            Divider()
            Text("On").tag("on")
            Text("Off").tag("off")
        }
        .disabled(!cores)
        .settingsMark(String(localized: "Int8 Prefill"))
        Text(cores
             ? String(localized: "Reads the conversation's GEMMs in int8 on the GPU's matrix cores: a long prompt read faster, about twice the 16-bit rate, its tokens not exactly the 16-bit ones; the reply is written as ever. An Enhance on the same model reads alike. From its next turn.")
             : String(localized: "This Mac's GPU has no matrix cores (M5 and later): its prompts are read in 16 bits whatever is set."))
            .font(.caption)
            .foregroundStyle(.secondary)
    }

    /// THE EXPERT CACHE: how much of its routed experts the agent's
    /// model keeps in memory, the rest read from the SSD as they are
    /// picked. One figure trades three things -- the room its
    /// conversation has, the room left beside it (for the pictures and
    /// clips, so it stays loaded through them) and how fast it decodes --
    /// so it is the person's: Auto, what the memory leaves it, or less.
    @ViewBuilder
    private func expertCacheRows(_ s: AgentSettings, _ p: AgentMemoryPlan)
        -> some View {
        let sizes = Self.cacheSizes(p)
        Picker("Expert Cache", selection: Binding(
            get: { s.expertCacheGb ?? 0 },
            set: { model.setAgentSettings(["expert_cache_gb": $0]) })) {
            Text(autoCacheLabel(p)).tag(0)
            Divider()
            ForEach(sizes, id: \.self) { gb in
                Text("\(String(gb)) GB").tag(gb)
            }
            if let gb = s.expertCacheGb, gb > 0, !sizes.contains(gb) {
                Text("\(String(gb)) GB").tag(gb)
            }
        }
        .settingsMark(String(localized: "Expert Cache"))
        Text(cacheNote(p))
            .font(.caption)
            .foregroundStyle(.secondary)
    }

    /// The sizes offered: above vpipe's least (two layers' experts:
    /// 14.4 GB of DeepSeek's) and less than all of them. 4 to 16 GB
    /// always -- a small MoE on a small Mac, where Auto may be a few GB --
    /// each said in the note if this Mac gives it less; past 16, those the
    /// GPU's working set holds beside the rest of the model.
    private static func cacheSizes(_ p: AgentMemoryPlan) -> [Int] {
        let most = p.cacheMostGb ?? p.cacheAutoGb ?? 0
        let experts = p.expertsGb ?? 0
        let floor = p.floorGb ?? 0
        return [4, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192, 256, 384]
            .filter {
                Double($0) > floor && Double($0) < experts
                    && ($0 <= 16 || Double($0) <= most)
            }
    }

    /// "Auto (about 44 GB here)" -- what vpipe would size it at, alone on
    /// this Mac; "Auto (every expert)" where they all fit.
    private func autoCacheLabel(_ p: AgentMemoryPlan) -> String {
        let gb = p.cacheAutoGb ?? 0
        if gb >= (p.expertsGb ?? .infinity) {
            return String(localized: "Auto (every expert)")
        }
        // At vpipe's floor (two layers' experts): this Mac leaves it
        // little.
        if gb <= (p.floorGb ?? 0) + 0.5 {
            return String(localized: "Auto (the least it runs with)")
        }
        return String(localized: "Auto (about \(Self.gb(gb)) here)")
    }

    /// What it holds with the cache set as it is, and what the choice
    /// trades.
    private func cacheNote(_ p: AgentMemoryPlan) -> String {
        let held = String(localized: "It holds about \(Self.gb(p.holdsGb ?? 0)): \(Self.gb(p.restGb ?? p.residentGb)) always in memory, a \(Self.gb(p.cacheGb ?? 0)) cache of its \(Self.gb(p.expertsGb ?? 0)) of experts -- the rest read from the SSD as they are picked -- and its conversation, up to \(p.context.here) tokens, about \(Self.gb(p.contextGb)).")
        // Its n-gram table held beside every expert: in what it holds.
        let table = p.ngram == "held"
            ? " " + String(localized: "With them, its \(Self.gb(p.ngramGb ?? 0)) n-gram table, held in memory (N-gram Table in Memory, below).")
            : ""
        // A size past what this Mac gives: said, with what it gets.
        let short: String
        if let asked = p.cacheAskedGb, let got = p.cacheGb,
           asked > got + 0.5 {
            short = " " + String(localized: "\(Self.gb(asked)) is asked for; this Mac gives it about \(Self.gb(got)), the most its GPU keeps in memory beside the rest of the model.")
        } else {
            short = ""
        }
        let trade = String(localized: "Auto gives the cache what the conversation leaves. A size holds the cache to it: smaller leaves room for a longer conversation (Agentic Helper › Context: up to \(p.context.fits ?? p.context.auto) tokens with this cache) and for pictures and clips beside it, so it stays loaded through them; larger reads fewer experts from the SSD, so it reads prompts and writes replies faster. For the model's next load.")
        return held + table + short + " " + trade
    }

    /// "44 GB", "3.9 GB": a size as the person reads it (decimal).
    private static func gb(_ v: Double) -> String {
        let r = v >= 10 ? (v.rounded()) : (v * 10).rounded() / 10
        return r >= 10 || r == r.rounded()
            ? "\(String(Int(r))) GB" : "\(String(r)) GB"
    }

    private func sameLabel(_ list: HelperList?) -> String {
        guard let list, let h = list.helper(list.using) else {
            return String(localized: "Agentic Helper")
        }
        return String(localized: "Agentic Helper (\(h.name))")
    }

    private func name(_ id: String, _ list: HelperList?) -> String {
        list?.helper(id)?.name ?? id
    }

    /// A helper's name, and what keeps it from running here.
    private func label(_ h: HelperList.Helper) -> String {
        if h.state != "installed" {
            return String(localized: "\(h.name) — not downloaded")
        }
        if !h.fits {
            return String(localized: "\(h.name) — needs \(String(h.minRamGb)) GB")
        }
        return h.name
    }

    /// What the limit does on this Mac.
    private func memoryNote(_ s: AgentSettings) -> String {
        let ram = model.hardware?.ramGb ?? 0
        if let gb = s.memoryGb, gb > 0, ram > 0, gb >= ram {
            return String(localized: "This Mac has \(String(ram)) GB, so the limit changes nothing here: the model sizes itself to the Mac.")
        }
        return String(localized: "The most the agent's model holds: its weights, its expert cache and its conversation. A model whose experts run from a cache -- DeepSeek V4.1 Flash, Qwen3.8 Flash-Next -- keeps what fits and reads the rest from disk, more slowly; a smaller model loads whole. The rest of the memory is left to pictures, clips and sounds. For the model's next load: one kept loaded keeps its size until it unloads.")
    }

    @ViewBuilder
    private func cloudRows(_ s: AgentSettings) -> some View {
        Picker("Provider", selection: Binding(
            get: { s.cloud.provider },
            set: { model.setAgentSettings(["cloud": ["provider": $0,
                                                     "model": ""]]) })) {
            Text("Anthropic").tag("anthropic")
            Text("OpenAI").tag("openai")
            Text("OpenAI-compatible server").tag("openai-compatible")
        }
        .settingsMark(String(localized: "Provider"))
        TextField("Model", text: Binding(
            get: { s.cloud.model },
            set: { model.setAgentSettings(["cloud": ["model": $0]]) }))
            .settingsMark(String(localized: "Model"))
        if s.cloud.provider == "openai-compatible" {
            TextField("Server", text: Binding(
                get: { s.cloud.baseUrl },
                set: { model.setAgentSettings(["cloud": ["base_url": $0]]) }),
                prompt: Text(verbatim: "http://localhost:1234/v1"))
                .settingsMark(String(localized: "Server"))
        }
        LabeledContent("API Key") {
            HStack {
                SecureField("API Key", text: $key)
                    .labelsHidden()
                    .frame(maxWidth: 220)
                Button("Save") {
                    model.setAgentKey(s.cloud.provider, key)
                    key = ""
                }
                .disabled(key.isEmpty)
                if s.keys[s.cloud.provider] == true {
                    Button("Remove") {
                        model.setAgentKey(s.cloud.provider, "")
                    }
                }
            }
        }
        .settingsMark(String(localized: "API Key"))
        Text(s.keys[s.cloud.provider] == true
             ? "A key is kept in your Keychain."
             : "No key is kept yet.")
            .font(.caption)
            .foregroundStyle(.secondary)
    }
}
