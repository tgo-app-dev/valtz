import AppKit
import SwiftUI
import UniformTypeIdentifiers

/// GENERATION IN THE ATLAS (DESIGN §10a Atlas). A (+) beside an asset's
/// right edge -- shown as the pointer comes near it from outside -- makes
/// a GENERATE NODE from it (a picture, a clip or a sound: chosen from its
/// menu), or links the asset to one not run yet. A node takes ONE text,
/// its prompt, and a REFERENCE ROW of the rest, in its order; opened out
/// it shows the prompt as the model will read it -- each tag the row's
/// medium at its place -- the row, reordered by dragging, and its
/// settings: the model first, then what that model takes. Generate runs
/// it: its result follows it in the graph, its seed written in, its
/// settings frozen -- Duplicate sets it up again. A link into a node not
/// run has an ⓧ that cuts it. The core keeps the nodes
/// (Controller::generate_nodes); this draws them and asks for changes.

// MARK: - The model's side

extension AppModel {
    /// The generate node `id`, as the graph last read has it.
    func atlasGenerateNode(_ id: String) -> GenerateNodeDTO? {
        atlas?.graph.nodes.first { $0.generate?.id == id }?.generate
    }

    /// The nodes not run yet: what an asset's (+) may link to.
    var atlasDrafts: [GenerateNodeDTO] {
        (atlas?.graph.nodes ?? []).compactMap(\.generate)
            .filter { $0.started == nil }
    }

    /// What a generation made from an asset of `kind` may make: a text is
    /// any one's prompt; a picture a picture's or a clip's; a clip or a
    /// sound a clip's reference or a sound's voice.
    static func atlasTargets(for kind: String) -> [String] {
        switch kind {
        case "text": ["image", "video", "audio"]
        case "image": ["image", "video"]
        case "video", "audio": ["video", "audio"]
        default: []
        }
    }

    static func atlasTargetTitle(_ t: String) -> String {
        switch t {
        case "image": String(localized: "Generate Picture")
        case "video": String(localized: "Generate Clip")
        case "bind": String(localized: "Bind References")
        case "enhance": String(localized: "Enhance Prompt")
        default: String(localized: "Generate Sound")
        }
    }

    /// What its run button says.
    static func atlasRunTitle(_ t: String) -> String {
        switch t {
        case "bind": String(localized: "Bind")
        case "enhance": String(localized: "Enhance")
        default: String(localized: "Generate")
        }
    }

    /// A node making a prompt (bind, enhance), not media.
    static func atlasMakesPrompt(_ t: String) -> Bool {
        t == "bind" || t == "enhance"
    }

    /// What the (+)'s menu calls a new one.
    static func atlasTargetItem(_ t: String) -> String {
        switch t {
        case "image": String(localized: "New Picture Generation")
        case "video": String(localized: "New Clip Generation")
        default: String(localized: "New Sound Generation")
        }
    }

    static func atlasTargetSymbol(_ t: String) -> String {
        switch t {
        case "image": "photo.badge.plus"
        case "video": "film"
        case "bind": "link"
        case "enhance": "wand.and.sparkles"
        default: "waveform"
        }
    }

    static func atlasModality(_ t: String) -> Modality {
        switch t {
        case "image": .image
        case "video": .video
        default: .audio
        }
    }

    /// A node as a menu names it: what it makes, and from what.
    func atlasNodeName(_ n: GenerateNodeDTO) -> String {
        let from = n.prompt.flatMap { asset(id: $0)?.name }
            ?? n.refs.first.flatMap { asset(id: $0)?.name }
        let title = Self.atlasTargetTitle(n.target)
        guard let from, !from.isEmpty else { return title }
        return "\(title) — \(from)"
    }

    /// Can `a` go into node `n`? A text as its prompt while it has none;
    /// a medium its target reads, not in its row yet; never one run.
    func atlasCanLink(_ a: AssetDTO, to n: GenerateNodeDTO) -> Bool {
        guard n.started == nil else { return false }
        if a.kind == "text" { return n.prompt == nil && a.isPrompt }
        // A bound prompt's row is its own; an enhancement takes words.
        if n.bound == true || n.target == "enhance" { return false }
        if n.target == "bind" {
            return ["image", "video", "audio", "refmod"].contains(a.kind)
                && !n.refs.contains(a.id)
        }
        guard Self.atlasTargets(for: a.kind).contains(n.target) else {
            return false
        }
        return !n.refs.contains(a.id)
    }

    /// The model a node runs: its own, else Auto's for what it holds --
    /// an edit's with pictures, a clip's from references with media, a
    /// voice's with a sound -- as the core picks it.
    func atlasNodeModel(_ n: GenerateNodeDTO) -> String {
        if !n.model.isEmpty { return n.model }
        if n.target == "bind" { return "" }
        if n.target == "enhance" {
            return baseModel(autoPick("generate",
                                      Self.atlasModality(n.for ?? "image")))
        }
        let m = Self.atlasModality(n.target)
        if n.target == "audio" {
            let voiced = n.refs.contains {
                ["audio", "video"].contains(asset(id: $0)?.kind ?? "")
            }
            let speech = baseModel(autoPick("edit", m))
            if voiced, !speech.isEmpty { return speech }
            return baseModel(autoPick("generate", m))
        }
        return baseModel(autoPick(n.refs.isEmpty ? "generate" : "edit", m))
    }

    /// The model speaks words (its row's sound the voice) rather than
    /// singing: its Length is about how long, not at most.
    func atlasNodeSpeaks(_ n: GenerateNodeDTO) -> Bool {
        let id = atlasNodeModel(n)
        return catalog.first { $0.id == id }?.capabilities
            .contains("text-to-speech") == true
    }

    /// The prompt's tags that name nothing in its row: to fill in first.
    func atlasUnbound(_ n: GenerateNodeDTO) -> [String] {
        guard let words = n.prompt.flatMap({ asset(id: $0)?.text }) else {
            return []
        }
        var count: [String: Int] = [:]
        for id in n.refs {
            if let k = asset(id: id).flatMap({ Self.refKind($0.namedAs) }) {
                count[k, default: 0] += 1
            }
        }
        return Self.refTags(in: words)
            .filter { (count[$0.kind] ?? 0) <= $0.index }
            .map(\.text)
    }

    /// Where a node's generation is.
    enum AtlasRun {
        case draft
        /// Queued or running: its task.
        case working(TaskDTO)
        case made
        case failed
        /// Made, and the result removed since.
        case gone
        /// An enhancement being written.
        case enhancing
    }

    func atlasRun(_ n: GenerateNodeDTO) -> AtlasRun {
        guard let s = n.started else { return .draft }
        if Self.atlasMakesPrompt(n.target) {
            guard let id = s.asset else {
                return jobs[s.job]?.state == "failed" ? .failed : .enhancing
            }
            return asset(id: id) == nil ? .gone : .made
        }
        if let t = tasks.first(where: { $0.job == s.job }) {
            return .working(t)
        }
        if jobs[s.job]?.state == "failed" { return .failed }
        guard let id = s.asset, let a = asset(id: id) else { return .gone }
        return a.head > 0 ? .made : .failed
    }

    /// One change to a node, the graph read again; the node as it is
    /// after (nil: refused, said).
    @discardableResult
    private func atlasNodeOp(_ action: String,
                             _ extra: [String: Any]) -> [String: Any]? {
        guard let core, let projectId, !refusedForAgent() else { return nil }
        let r = core.generateNode(project: projectId, action, extra)
        if !r.ok {
            flash(r.message, level: .error)
            return nil
        }
        reloadAtlas(force: true)
        return r.payload["node"] as? [String: Any]
    }

    /// A new node made from `asset`, opened out: its model and settings
    /// to choose.
    func atlasNewGeneration(_ target: String, from asset: String) {
        guard let n = atlasNodeOp("add", ["target": target,
                                          "assets": [asset]]),
              let id = n["id"] as? String else { return }
        atlasSelected = "g:" + id
        atlasNodeTuneOpen = false
        atlasNodeOpen = id
    }

    /// An ENHANCE node for a prompt -- written for `target`'s `model`
    /// ("" Auto's) -- opened, to run.
    func atlasNewEnhance(from asset: String, for target: String,
                         model id: String) {
        guard let n = atlasNodeOp("add", ["target": "enhance",
                                          "assets": [asset]]),
              let node = n["id"] as? String else { return }
        atlasNodeOp("set", ["node": node,
                            "settings": ["for": target, "model": id]])
        atlasSelected = "g:" + node
        atlasNodeTuneOpen = false
        atlasNodeOpen = node
    }

    func atlasLink(_ asset: String, to node: String) {
        atlasNodeOp("link", ["node": node, "asset": asset])
    }

    func atlasUnlink(_ asset: String, from node: String) {
        atlasNodeOp("unlink", ["node": node, "asset": asset])
    }

    /// Its row in a new order.
    func atlasOrder(_ node: String, _ refs: [String]) {
        atlasNodeOp("order", ["node": node, "refs": refs])
    }

    /// Settings laid over its own. Another model: Custom's values are
    /// that model's, from its preset again.
    func atlasSetNode(_ node: String, _ settings: [String: Any]) {
        var s = settings
        if let m = settings["model"] as? String,
           m != atlasGenerateNode(node)?.model, settings["tuning"] == nil {
            s["tuning"] = [String: Any]()
        }
        atlasNodeOp("set", ["node": node, "settings": s])
        if s["model"] != nil || s["preference"] != nil
            || s["custom"] != nil {
            atlasNodeTuning = nil
        }
    }

    /// What its settings do not say, set (core generate_node_op's
    /// "extra"): a clip's latents kept, its high-res pass, the clip it
    /// continues and how. NSNull, false, "" or 0: not asked.
    func atlasSetNodeExtra(_ node: String, _ extra: [String: Any],
                           model: String? = nil) {
        var s: [String: Any] = ["extra": extra]
        if let model { s["model"] = model }
        atlasSetNode(node, s)
    }

    /// How a generate node's row clip may be CONTINUED (DESIGN §4e), as
    /// Continue's menu offers it: through its end from its kept latents
    /// (the model that is guided so -- the node's own where it is one),
    /// cleaned; its last seconds from its kept latents; or read again as
    /// a reference.
    struct NodeContinuation {
        var through: (model: String, name: String, frames: Int,
                      asked: Bool, cleans: Bool)?
        var latentGuides: [GuideLength] = []
        var guides: [GuideLength] = []
        var isEmpty: Bool {
            through == nil && latentGuides.isEmpty && guides.isEmpty
        }
    }

    enum NodeCarry {
        case through(cleaned: Bool), latents(Int), reference(Int)
    }

    /// The node's clip `clip` continued as `how` -- nil: none continued.
    /// Through its end runs the model that is guided so; read as a
    /// reference (or its latents carried beside it), a model of
    /// references -- Auto's where the node's reads none.
    func atlasContinueNode(_ node: String, clip: AssetDTO?,
                           how: NodeCarry?,
                           options: NodeContinuation? = nil) {
        guard let n = atlasGenerateNode(node) else { return }
        guard let clip, let how else {
            atlasSetNodeExtra(node, [
                "continue_from": "", "continue_latents": false,
                "continue_through": false, "clean_guide": false,
                "tail_seconds": 0])
            return
        }
        let current = n.started?.model ?? atlasNodeModel(n)
        let o = options ?? atlasContinuation(of: clip, nodeModel: n.model)
        let entry = catalog.first { $0.id == current }
        var x: [String: Any] = ["continue_from": clip.id]
        var m: String?
        switch how {
        case .through(let cleaned):
            guard let t = o.through else {
                flash(String(localized: "“\(clip.name)” kept no latents its end can be continued through."),
                      level: .warning)
                return
            }
            x["continue_latents"] = true
            x["continue_through"] = t.asked
            x["clean_guide"] = cleaned && t.cleans
            x["tail_seconds"] = 0
            if t.model != current { m = t.model }
        case .latents(let s), .reference(let s):
            if case .latents = how {
                x["continue_latents"] = true
            } else {
                x["continue_latents"] = false
            }
            x["continue_through"] = false
            x["clean_guide"] = false
            x["tail_seconds"] = s
            if entry?.capabilities.contains("reference-to-video") != true {
                m = ""
            }
        }
        atlasSetNodeExtra(node, x, model: m)
    }

    func atlasContinuation(of clip: AssetDTO,
                           nodeModel: String) -> NodeContinuation {
        var o = NodeContinuation()
        let lengths = guideLengths(of: clip)
        let refs = !autoPick("edit", .video).isEmpty
        if refs { o.guides = lengths }
        // Through its end: the node's model CHOSEN where it is guided
        // so, else as the editor's Continue picks it (the model that made
        // the clip first).
        let runs = [autoPick("generate", .video), autoPick("edit", .video)]
            .filter { !$0.isEmpty }
        let shown = clip.isComposition ? tailClip(of: clip) : clip
        let made = shown?.recipe?.model ?? ""
        let t = [nodeModel, made, autoPick("generate", .video)]
            .filter { !$0.isEmpty && runs.contains($0) }
            .lazy.compactMap { id in
                self.catalog.first {
                    $0.id == id && $0.continuesThrough != nil
                }
            }.first
        let tails = (t?.continuesThrough.map { [$0] } ?? [])
            + lengths.map(\.frames)
        let kept = latents(of: clip, tails: tails)
        guard kept.kept else { return o }
        var fits = kept.fits[...]
        if let t, let n = t.continuesThrough, fits.popFirst() == true {
            o.through = (t.id, t.name, n, t.continuesThroughAsked == true,
                         t.cleansGuide == true)
        }
        if refs {
            o.latentGuides = zip(lengths, fits).filter(\.1).map(\.0)
        }
        return o
    }

    /// Run: the editor's request, made from the node; its result in the
    /// graph after it, its task in Assets.
    func atlasStartNode(_ node: String) {
        guard let core, let projectId, !refusedForAgent() else { return }
        let leftOut = atlasLeftOut(node)
        let r = core.generateNode(project: projectId, "start",
                                  ["node": node])
        if !r.ok {
            flash(r.message, level: .error)
            return
        }
        if !leftOut.isEmpty { warnLeftOut(leftOut) }
        atlasNodeTuning = nil
        atlasNodeTuneOpen = false
        reloadTasks()
        reloadAssets(force: true)
        reloadAtlas(force: true)
    }

    /// The weights a node's Custom has on whose files are gone, as the
    /// card's Start finds them: the core runs it without them.
    private func atlasLeftOut(_ node: String) -> [String] {
        guard let core, let projectId, let n = atlasGenerateNode(node),
              n.custom else { return [] }
        let r = core.generateNode(project: projectId, "get", ["node": node])
        let raw = (r.payload["node"] as? [String: Any])?["tuning"]
            as? [String: Any] ?? [:]
        let base = Preference(rawValue: n.preference) ?? .balanced
        return leftOutWeights(core.tuning(
            model: atlasNodeModel(n), preference: base.rawValue,
            edit: n.target == "image" && !n.refs.isEmpty, overrides: raw))
    }

    /// Set up again from one: its settings and links, a draft, opened.
    func atlasDuplicateNode(_ node: String) {
        guard let n = atlasNodeOp("duplicate", ["node": node]),
              let id = n["id"] as? String else { return }
        atlasSelected = "g:" + id
        atlasNodeTuneOpen = false
        atlasNodeOpen = id
    }

    func atlasRemoveNode(_ node: String) {
        guard atlasNodeOp("remove", ["node": node]) != nil else { return }
        if atlasNodeOpen == node { atlasNodeOpen = nil }
    }
}

// MARK: - Custom, for a node

/// A node's Custom values as the Custom panel edits them (TuningHost):
/// read from the node, settled by the core for the model it runs, written
/// back into the node.
@MainActor @Observable
final class AtlasNodeTuning: TuningHost {
    let node: String
    let modelId: String
    private(set) var base: Preference
    let edit: Bool
    var tuningInfo: TuningInfo?
    @ObservationIgnored private weak var app: AppModel?

    init(app: AppModel, node: GenerateNodeDTO) {
        self.app = app
        self.node = node.id
        modelId = app.atlasNodeModel(node)
        base = Preference(rawValue: node.preference) ?? .balanced
        edit = node.target == "image" && !node.refs.isEmpty
        load()
    }

    /// Its values as the node keeps them, settled; the first time, the
    /// preset's -- kept as its own.
    private func load() {
        guard let app, let core = app.core, let project = app.projectId,
              !modelId.isEmpty else { return }
        let r = core.generateNode(project: project, "get", ["node": node])
        let raw = (r.payload["node"] as? [String: Any])?["tuning"]
            as? [String: Any] ?? [:]
        tuningInfo = core.tuning(model: modelId, preference: base.rawValue,
                                 edit: edit, size: tuningSize,
                                     regenerate: regenerates,
                                     overrides: raw)
        if raw.isEmpty, let info = tuningInfo { keep(info) }
    }

    private func keep(_ info: TuningInfo, preference: Preference? = nil) {
        var s: [String: Any] = ["custom": true,
                                "tuning": info.tuning.json]
        if let preference { s["preference"] = preference.rawValue }
        app?.atlasSetNodeTuning(node, s)
    }

    var tuningTitle: String { app?.modelName(modelId) ?? modelId }
    var tuningSize: PixelSize? {
        guard let n = app?.atlasGenerateNode(node), n.target == "video",
              n.width > 0, n.height > 0 else { return nil }
        return PixelSize(width: n.width, height: n.height)
    }
    private var regenerates: Bool {
        app?.atlasGenerateNode(node)?.extra?.regenerate != false
    }
    var tuningCore: CoreService? { app?.core }
    func tuningWarn(_ text: String) { app?.flash(text, level: .warning) }
    func tuningNote(_ text: String) { app?.flash(text, level: .info) }
    var tuningApp: AppModel? { app }
    var tuningModel: String { modelId }
    var tuningProject: String? { app?.projectId }
    var tuningBase: Preference { base }

    func loadTuning(_ t: Tuning, base b: Preference?) {
        guard let core = tuningCore else { return }
        if let b, b != .custom { base = b }
        guard let next = core.tuning(model: modelId,
                                     preference: base.rawValue,
                                     edit: edit, size: tuningSize,
                                     regenerate: regenerates,
                                     overrides: t.json)
        else { return }
        tuningInfo = next
        keep(next, preference: b == nil ? nil : base)
    }

    func settleTuning(_ t: Tuning, stepsFollow: Bool) {
        guard let core = tuningCore else { return }
        var json = t.json
        if stepsFollow { json["steps"] = nil }
        guard let next = core.tuning(model: modelId,
                                     preference: base.rawValue,
                                     edit: edit, size: tuningSize,
                                     regenerate: regenerates,
                                     overrides: json)
        else { return }
        tuningInfo = next
        keep(next)
    }

    func resetTuning(to p: Preference) {
        guard let core = tuningCore else { return }
        let before = tuningInfo?.tuning
        guard let preset = core.tuning(model: modelId,
                                       preference: p.rawValue, edit: edit,
                                       size: tuningSize,
                                       regenerate: regenerates,
                                       overrides: [:]) else { return }
        var t = preset.tuning
        for var l in before?.loras ?? []
            where !t.loras.contains(where: { $0.path == l.path }) {
            l.on = false
            t.loras.append(l)
        }
        base = p
        let info = core.tuning(model: modelId, preference: p.rawValue,
                               edit: edit, size: tuningSize,
                               regenerate: regenerates,
                               overrides: t.json) ?? preset
        tuningInfo = info
        keep(info, preference: p)
    }
}

extension AppModel {
    /// Custom's values written into the node, the panel's host kept (it
    /// has them already).
    func atlasSetNodeTuning(_ node: String, _ settings: [String: Any]) {
        guard let core, let projectId, !refusedForAgent() else { return }
        let r = core.generateNode(project: projectId, "set",
                                  ["node": node, "settings": settings])
        if !r.ok { flash(r.message, level: .error) }
        reloadAtlas(force: true)
    }
}

// MARK: - The (+) beside a card

/// Beside an asset's card, past its right edge: a (+) as the pointer comes
/// near -- its menu a new generation from it, or a link into a node not
/// run that takes it.
struct AtlasPlus: View {
    @Bindable var model: AppModel
    let asset: AssetDTO
    let scale: CGFloat
    @State private var near = false
    /// How far past the edge it is near, at actual size.
    static let band: CGFloat = 44

    private func u(_ v: CGFloat) -> CGFloat { v * scale }

    var body: some View {
        // Words generate only as a PROMPT: a transcript, a program, a
        // summary offer no (+).
        let targets = (asset.kind == "text" && !asset.isPrompt ? []
                       : AppModel.atlasTargets(for: asset.kind))
            + (["image", "video", "audio", "refmod"].contains(asset.kind)
               && targetsBind ? ["bind"] : [])
        ZStack {
            // The band the pointer comes into, from outside the card.
            Color.clear
                .frame(width: u(Self.band))
                .frame(maxHeight: .infinity)
                .contentShape(Rectangle())
                .onHover { near = $0 }
            if near && !targets.isEmpty && !model.agentHolds {
                Menu {
                    menu(targets)
                } label: {
                    Image(systemName: "plus.circle.fill")
                        .font(.system(size: u(18)))
                        .symbolRenderingMode(.palette)
                        .foregroundStyle(.white, Color.accentColor)
                }
                .menuStyle(.borderlessButton)
                .menuIndicator(.hidden)
                .fixedSize()
                .help("Generate from it, or link it to a generation")
                .onHover { if $0 { near = true } }
                .transition(.opacity)
            }
        }
        .animation(.easeOut(duration: 0.12), value: near)
    }

    /// A bind node not run is there to link it to.
    private var targetsBind: Bool {
        model.atlasDrafts.contains { $0.target == "bind" }
    }

    private func target(_ m: Modality) -> String {
        switch m {
        case .video: "video"
        case .audio: "audio"
        default: "image"
        }
    }

    @ViewBuilder
    private func menu(_ targets: [String]) -> some View {
        // A prompt: enhanced for a model, or bound with references.
        if asset.isPrompt {
            Section("Prompt") {
                Menu {
                    ForEach([Modality.video, .image, .audio], id: \.self) {
                        m in
                        Menu(m.label) {
                            Button("Auto") {
                                model.atlasNewEnhance(
                                    from: asset.id, for: target(m),
                                    model: "")
                            }
                            Divider()
                            ForEach(model.modelOptions(for: m),
                                    id: \.model) { o in
                                Button(o.name) {
                                    model.atlasNewEnhance(
                                        from: asset.id, for: target(m),
                                        model: o.model)
                                }
                            }
                        }
                    }
                } label: {
                    Label("Enhance Prompt", systemImage:
                            AppModel.atlasTargetSymbol("enhance"))
                }
                Button {
                    model.atlasNewGeneration("bind", from: asset.id)
                } label: {
                    Label("Bind with References…", systemImage:
                            AppModel.atlasTargetSymbol("bind"))
                }
            }
        }
        Section("New Generation") {
            ForEach(targets.filter { $0 != "bind" }, id: \.self) { t in
                Button {
                    model.atlasNewGeneration(t, from: asset.id)
                } label: {
                    Label(AppModel.atlasTargetItem(t),
                          systemImage: AppModel.atlasTargetSymbol(t))
                }
            }
        }
        let into = model.atlasDrafts.filter {
            model.atlasCanLink(asset, to: $0)
        }
        if !into.isEmpty {
            Section("Link To") {
                ForEach(into, id: \.id) { n in
                    Button {
                        model.atlasLink(asset.id, to: n.id)
                    } label: {
                        Label(model.atlasNodeName(n),
                              systemImage: AppModel.atlasTargetSymbol(
                                  n.target))
                    }
                }
            }
        }
    }
}

// MARK: - A node's card

/// A generate node in the graph, at its zoom: what it makes, its model
/// and Favor, what it holds -- and Generate, or, run, how it went and
/// Duplicate. Opened out, AtlasGenerateExpanded.
struct AtlasGenerateNode: View {
    @Bindable var model: AppModel
    let node: AtlasNodeDTO
    let gen: GenerateNodeDTO
    let scale: CGFloat
    @State private var hovering = false
    @State private var lastClick = Date.distantPast

    private func u(_ v: CGFloat) -> CGFloat { v * scale }
    private var selected: Bool { model.atlasSelected == node.id }
    private var open: Bool { model.atlasNodeOpen == gen.id }

    var body: some View {
        VStack(alignment: .leading, spacing: u(3)) {
            HStack(spacing: u(5)) {
                Image(systemName: AppModel.atlasTargetSymbol(gen.target))
                    .font(.system(size: u(11)))
                    .foregroundStyle(Color.accentColor)
                Text(verbatim: AppModel.atlasTargetTitle(gen.target))
                    .font(.system(size: u(11.5), weight: .semibold))
                    .lineLimit(1)
                Spacer(minLength: 0)
                Button {
                    model.atlasNodeOpen = open ? nil : gen.id
                } label: {
                    Image(systemName: open ? "chevron.left.circle"
                                           : "chevron.right.circle")
                        .font(.system(size: u(11.5)))
                }
                .buttonStyle(.borderless)
                .help(open ? "Close" : "Open: the prompt, the row and the settings")
            }
            Text(verbatim: settingsLine)
                .font(.system(size: u(10.5)))
                .foregroundStyle(.secondary)
                .lineLimit(1)
            Text(verbatim: holdsLine)
                .font(.system(size: u(10.5)))
                .foregroundStyle(lacks ? Color.orange : .secondary)
                .lineLimit(1)
            Spacer(minLength: 0)
            HStack(spacing: u(6)) {
                AtlasRunBadge(model: model, gen: gen, scale: scale)
                Spacer(minLength: 0)
                action
            }
        }
        .padding(.horizontal, u(8))
        .padding(.vertical, u(7))
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        .background(Color.valtzPanel,
                    in: RoundedRectangle(cornerRadius: u(8),
                                         style: .continuous))
        .overlay {
            RoundedRectangle(cornerRadius: u(8), style: .continuous)
                .strokeBorder(selected || open ? Color.accentColor
                              : Color.accentColor.opacity(0.5),
                              style: StrokeStyle(
                                  lineWidth: max(0.5, u(selected ? 2 : 1.25)),
                                  dash: gen.started == nil ? [u(4), u(3)]
                                      : []))
        }
        .padding(.vertical, u(4))
        .contentShape(Rectangle())
        .onHover { hovering = $0 }
        .onTapGesture { click() }
        .contextMenu { menu }
        .help(Text(verbatim: model.atlasNodeName(gen)))
    }

    // A click selects; two open it out.
    private func click() {
        let now = Date()
        if now.timeIntervalSince(lastClick) < NSEvent.doubleClickInterval {
            model.atlasNodeOpen = gen.id
            lastClick = .distantPast
        } else {
            model.atlasSelected = node.id
            lastClick = now
        }
    }

    /// "Krea 2 Turbo · Med", "Auto: Krea 2 Turbo · Tune"; an
    /// enhancement's "For Clip · Auto: MiniMax H3"; a binding's count.
    private var settingsLine: String {
        if gen.target == "bind" {
            return String(localized: "Binds the prompt and its row")
        }
        let id = gen.started?.model ?? model.atlasNodeModel(gen)
        if gen.target == "enhance" {
            var name = id.isEmpty ? String(localized: "No model here")
                : model.modelName(id)
            if gen.model.isEmpty && !id.isEmpty {
                name = String(localized: "Auto: \(name)")
            }
            let m = AppModel.atlasModality(gen.for ?? "image")
            return String(localized: "For \(m.label) · \(name)")
        }
        var name = id.isEmpty ? String(localized: "No model here")
            : model.modelName(id)
        if gen.model.isEmpty && gen.started == nil && !id.isEmpty {
            name = String(localized: "Auto: \(name)")
        }
        let favor = gen.custom ? Preference.custom.label
            : (Preference(rawValue: gen.preference) ?? .balanced).label
        return "\(name) · \(favor)"
    }

    /// Its prompt or none, and its row.
    private var holdsLine: String {
        let refs = gen.refs.count
        let row = refs == 0 ? "" : refs == 1
            ? String(localized: "1 reference")
            : String(localized: "\(String(refs)) references")
        guard gen.prompt != nil else {
            return row.isEmpty ? String(localized: "No prompt yet")
                : String(localized: "No prompt · \(row)")
        }
        return row.isEmpty ? String(localized: "Prompt")
            : String(localized: "Prompt · \(row)")
    }

    private var lacks: Bool {
        gen.started == nil
            && (gen.prompt == nil
                || (gen.target != "enhance"
                    && !model.atlasUnbound(gen).isEmpty))
    }

    @ViewBuilder
    private var action: some View {
        if gen.started == nil {
            Button {
                model.atlasStartNode(gen.id)
            } label: {
                pill("play.fill", on: !lacks && !model.agentHolds)
            }
            .buttonStyle(.plain)
            .disabled(lacks || model.agentHolds)
            .help(lacks
                  ? String(localized: "Link a text to be its prompt, and fill in what its tags name")
                  : AppModel.atlasMakesPrompt(gen.target)
                  ? String(localized: "Run it: the prompt it makes follows it here")
                  : String(localized: "Run it: its result follows it here"))
        } else {
            Button {
                model.atlasDuplicateNode(gen.id)
            } label: {
                pill("plus.square.on.square", on: !model.agentHolds)
            }
            .buttonStyle(.plain)
            .disabled(model.agentHolds)
            .help("Set it up again -- its settings and links -- to run once more")
        }
    }

    /// Its action as a small capsule: Generate's ▶, Duplicate's copies.
    private func pill(_ symbol: String, on: Bool) -> some View {
        Image(systemName: symbol)
            .font(.system(size: u(10), weight: .semibold))
            .foregroundStyle(on ? Color.white : Color.secondary)
            .padding(.horizontal, u(9))
            .padding(.vertical, u(3))
            .background(on ? Color.accentColor : Color.secondary.opacity(0.2),
                        in: Capsule())
    }

    @ViewBuilder
    private var menu: some View {
        Button(open ? "Close" : "Open") {
            model.atlasNodeOpen = open ? nil : gen.id
        }
        if gen.started == nil {
            Button(AppModel.atlasRunTitle(gen.target)) {
                model.atlasStartNode(gen.id)
            }
            .disabled(lacks || model.agentHolds)
        } else {
            Button("Duplicate") { model.atlasDuplicateNode(gen.id) }
                .disabled(model.agentHolds)
            if let made = gen.started?.asset, model.asset(id: made) != nil {
                Button("Open Large") { model.atlasExpanded = made }
            }
        }
        Divider()
        Button("Remove Generation Node") { model.atlasRemoveNode(gen.id) }
            .disabled(model.agentHolds)
    }
}

/// How a node's generation is: set up, queued or running (its task's
/// badge), made, failed.
struct AtlasRunBadge: View {
    @Bindable var model: AppModel
    let gen: GenerateNodeDTO
    var scale: CGFloat = 1

    var body: some View {
        let (text, tint): (String, Color) = switch model.atlasRun(gen) {
        case .draft: (String(localized: "Set Up"), .secondary)
        case .working(let t): (t.running
                                ? String(localized: "\(t.badge) Running")
                                : String(localized: "\(t.badge) Queued"),
                               .orange)
        case .made: (String(localized: "Made"), .green)
        case .enhancing: (String(localized: "Writing"), .orange)
        case .failed: (String(localized: "Failed"), .red)
        case .gone: (String(localized: "Removed"), .secondary)
        }
        Text(verbatim: text)
            .font(.system(size: 9.5 * scale, weight: .semibold))
            .foregroundStyle(.white)
            .padding(.horizontal, 6 * scale)
            .padding(.vertical, 2 * scale)
            .background(tint.opacity(0.85), in: Capsule())
    }
}

// MARK: - A node opened out

/// A generate node opened out, at actual size beside its card: the
/// prompt as the model will read it, the reference row -- dragged to
/// reorder, ⓧ to take one out -- and the settings: the model first, then
/// its size, length, Favor (Custom's panel below), seed. Run, it is as it
/// ran: the seed written in, nothing to change -- Duplicate.
struct AtlasGenerateExpanded: View {
    @Bindable var model: AppModel
    let gen: GenerateNodeDTO
    @State private var thumbs: [String: CGImage] = [:]
    @State private var dragging: String?
    @FocusState private var focus: Field?

    /// Its typed fields: what is typed is the model's (atlasNodeFields)
    /// until it is taken -- on Return, as the keyboard leaves the field,
    /// as the panel shuts -- so shutting it and opening it again keeps it.
    private enum Field: String, Hashable {
        case width, height, seconds, seed, size
    }
    /// The settings rows' shared width (FilledSegments).
    @State private var selW: CGFloat = 0

    static let narrow: CGFloat = 580
    static let wide: CGFloat = 720
    private var frozen: Bool { gen.started != nil || model.agentHolds }
    private var tune: Bool { model.atlasNodeTuneOpen && gen.custom }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            header
            section(String(localized: "Prompt")) { prompt }
            if gen.target != "enhance" || !gen.refs.isEmpty {
                section(gen.refs.isEmpty ? String(localized: "References")
                        : String(localized: "References (\(String(gen.refs.count)))"))
                { row }
            }
            if bound {
                Label("Bound with its prompt: the prompt's references, as they were bound -- not to be changed here. The settings are.",
                      systemImage: "link")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            if gen.target == "enhance" {
                section(String(localized: "Written For")) { enhanceSettings }
            } else if gen.target != "bind" {
            section(String(localized: "Settings")) {
                settings
                if !also.isEmpty {
                    Text(verbatim: String(localized: "Also: \(also.joined(separator: " · "))"))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            }
            if tune, let host = model.atlasNodeTuning {
                Group {
                    Divider()
                    ScrollView {
                        TuningPanel(model: host, embedded: true)
                            .disabled(frozen)
                    }
                    .frame(maxHeight: 360)
                }
                .transition(.opacity)
            }
        }
        .padding(14)
        .frame(width: tune ? Self.wide : Self.narrow, alignment: .leading)
        .background(Color.valtzPanel,
                    in: RoundedRectangle(cornerRadius: 12, style: .continuous))
        // Its rows laid out at the width it goes to: shown as it widens.
        .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
        .overlay {
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .strokeBorder(Color.accentColor, lineWidth: 1.5)
        }
        // The shadow its ground's alone (on the whole view it fell from
        // everything in it, as the asset opened large's did).
        .background {
            RoundedRectangle(cornerRadius: 12, style: .continuous)
                .fill(Color.valtzPanel)
                .shadow(color: .black.opacity(0.28), radius: 18, y: 6)
        }
        // Custom's options shown and hidden: the panel widens and grows
        // to them, and back.
        .animation(AppModel.motion, value: tune)
        .controlSize(.small)
        .onChange(of: focus) { old, _ in
            if let old { commit(old) }
        }
        .onAppear { prune() }
        .onChange(of: gen) { prune() }
        .onDisappear { commitAll() }
        .task(id: gen.refs.joined(separator: ",")) { await loadThumbs() }
        .task(id: "\(gen.id)-\(gen.model)-\(gen.preference)-\(gen.custom)-\(tune)") {
            if tune, model.atlasNodeTuning?.node != gen.id
                || model.atlasNodeTuning?.modelId
                    != (gen.started?.model ?? model.atlasNodeModel(gen)) {
                // Read as the panel opens: its options come in with it.
                let host = AtlasNodeTuning(app: model, node: gen)
                withAnimation(AppModel.motion) {
                    model.atlasNodeTuning = host
                }
            }
        }
    }

    // As an asset opened large: what it is, then its run, Duplicate and
    // Close round at the top right.
    private var header: some View {
        HStack(spacing: 8) {
            Image(systemName: AppModel.atlasTargetSymbol(gen.target))
                .foregroundStyle(Color.accentColor)
            Text(verbatim: AppModel.atlasTargetTitle(gen.target))
                .font(.headline)
            AtlasRunBadge(model: model, gen: gen)
            Spacer()
            if gen.started == nil {
                AtlasCapsuleButton(
                    symbol: "play.fill",
                    title: AppModel.atlasRunTitle(gen.target),
                    help: cannotStart ?? String(localized: "Run it: what it makes follows it here")) {
                    model.atlasStartNode(gen.id)
                }
                .disabled(cannotStart != nil || model.agentHolds)
            }
            AtlasCircleButton(
                symbol: "plus.square.on.square",
                help: String(localized: "Duplicate: set it up again -- its settings and links -- to run once more")) {
                model.atlasDuplicateNode(gen.id)
            }
            .disabled(model.agentHolds)
            AtlasCircleButton(symbol: "xmark",
                              help: String(localized: "Close")) {
                model.atlasNodeOpen = nil
            }
            .keyboardShortcut(.cancelAction)
        }
    }

    /// A prompt bound with its references: its row is the prompt's.
    private var bound: Bool { gen.bound == true }

    /// Why Generate is off, or nil.
    private var cannotStart: String? {
        if gen.prompt == nil {
            return String(localized: "Link a text to be its prompt: its (+) › Link To")
        }
        if gen.target != "enhance",
           let tag = model.atlasUnbound(gen).first {
            return String(localized: "Fill in the row first: \(tag) names nothing yet.")
        }
        return nil
    }

    private func section<Content: View>(
        _ title: String, @ViewBuilder _ content: () -> Content
    ) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(verbatim: title)
                .font(.caption.weight(.semibold))
                .foregroundStyle(.secondary)
            content()
        }
    }

    // The prompt as the model reads it: each tag the row's medium at its
    // place (as the prompt box draws it) -- reordering the row moves them.
    @ViewBuilder
    private var prompt: some View {
        if let id = gen.prompt, let a = model.asset(id: id) {
            AtlasPromptPreview(words: a.text ?? "", chips: chips(a.text ?? ""))
                .frame(height: 120)
                .background(Color(nsColor: .textBackgroundColor),
                            in: RoundedRectangle(cornerRadius: 8))
                .clipShape(RoundedRectangle(cornerRadius: 8))
                .atlasSunken()
            // (No ⓧ on it: a slip would take the prompt off. Its link's
            // ⓧ on the graph does.)
            Text(verbatim: a.name)
                .font(.caption)
                .foregroundStyle(.secondary)
                .lineLimit(1)
        } else {
            Text("Link a text to be its prompt: the (+) beside it › Link To. A generation takes one.")
                .font(.callout)
                .foregroundStyle(.secondary)
        }
    }

    /// Each tag of the words drawn as the prompt box draws it: "Image 2"
    /// joined to the row's second picture -- red while the row has none.
    private func chips(_ words: String) -> [AtlasPromptPreview.Chip] {
        let row = gen.refs.compactMap { model.asset(id: $0) }
        return AppModel.refTags(in: words).map { t in
            let of = row.filter { AppModel.refKind($0.namedAs) == t.kind }
            let item = of.indices.contains(t.index) ? of[t.index] : nil
            return .init(range: t.range,
                         image: PromptTextView.refTagChip(
                             kind: t.kind, index: t.index,
                             bound: item != nil,
                             thumb: item.flatMap { thumbs[$0.id] }),
                         key: "\(t.kind)\(t.index)-\(item?.id ?? "")-\(item.map { thumbs[$0.id] != nil } ?? false)")
        }
    }

    // The row: its media in order, numbered by kind as tags name them.
    @ViewBuilder
    private var row: some View {
        if gen.refs.isEmpty {
            Text(rowHint)
                .font(.callout)
                .foregroundStyle(.secondary)
        } else {
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 8) {
                    ForEach(Array(gen.refs.enumerated()), id: \.element) {
                        i, id in
                        rowItem(i, id)
                    }
                }
                .padding(.vertical, 2)
            }
            if !frozen && !bound && gen.refs.count > 1 {
                Text("Drag to reorder: the prompt's tags follow.")
                    .font(.caption)
                    .foregroundStyle(.tertiary)
            }
        }
    }

    private var rowHint: String {
        switch gen.target {
        case "bind":
            String(localized: "None yet. Link pictures, clips or sounds with their (+): the prompt is bound with them, in order.")
        case "image":
            String(localized: "None: made from the words. Link pictures with their (+): the first is the one edited.")
        case "video":
            String(localized: "None: made from the words. Link pictures, clips or sounds with their (+): the clip draws on them.")
        default:
            String(localized: "None. Link a sound or a clip with its (+): a voice to speak in.")
        }
    }

    private func rowItem(_ i: Int, _ id: String) -> some View {
        let a = model.asset(id: id)
        let kind = a.flatMap { AppModel.refKind($0.namedAs) } ?? ""
        let number = gen.refs.prefix(i).filter {
            model.asset(id: $0).flatMap { AppModel.refKind($0.namedAs) } == kind
        }.count + 1
        return VStack(spacing: 3) {
            ZStack {
                Color.black.opacity(0.85)
                if let img = thumbs[id] {
                    Image(decorative: img, scale: 2)
                        .resizable()
                        .aspectRatio(contentMode: .fit)
                } else if let a {
                    Image(systemName: AtlasAssetNode.symbol(a))
                        .foregroundStyle(.white.opacity(0.5))
                }
            }
            .frame(width: 72, height: 54)
            .clipShape(RoundedRectangle(cornerRadius: 5))
            .overlay(alignment: .topLeading) {
                Text(verbatim: "\(RefTagAttachment.kindName(kind)) \(number)")
                    .font(.system(size: 9, weight: .semibold))
                    .foregroundStyle(.white)
                    .padding(.horizontal, 4)
                    .padding(.vertical, 1)
                    .background(Color.accentColor, in: Capsule())
                    .padding(3)
            }
            .overlay(alignment: .topTrailing) {
                if !frozen && !bound {
                    Button {
                        model.atlasUnlink(id, from: gen.id)
                    } label: {
                        Image(systemName: "xmark.circle.fill")
                            .symbolRenderingMode(.palette)
                            .foregroundStyle(.white, .black.opacity(0.6))
                    }
                    .buttonStyle(.plain)
                    .padding(3)
                    .help("Take it out of the row")
                }
            }
            .opacity(dragging == id ? 0.4 : 1)
            Text(verbatim: id == edited
                 ? String(localized: "Edited")
                 : a?.name ?? "")
                .font(.caption2)
                .foregroundStyle(.secondary)
                .lineLimit(1)
                .frame(width: 72)
        }
        .onDrag {
            dragging = id
            return NSItemProvider(object: (Self.dragPrefix + id) as NSString)
        }
        .onDrop(of: [UTType.text], delegate: RowDrop(
            target: id, gen: gen, model: model, dragging: $dragging,
            frozen: frozen || bound))
    }

    static let dragPrefix = "valtz-node-ref:"

    /// The picture a picture's generation edits: the one it was asked
    /// to (recorded), else its row's first; none where it composed from
    /// its pictures alone.
    private var edited: String? {
        guard gen.target == "image", !gen.refs.isEmpty,
              gen.extra?.noBase != true else { return nil }
        if let b = gen.extra?.baseAsset, gen.refs.contains(b) { return b }
        return gen.refs.first
    }

    /// What it was asked beyond its settings, said in a line.
    private var also: [String] {
        guard let x = gen.extra else { return [] }
        var out: [String] = []
        if let c = x.continueFrom, gen.target != "video" {
            let name = model.asset(id: c)?.name ?? ""
            out.append(x.continueLatents == true
                ? String(localized: "continues “\(name)” from its kept latents")
                : String(localized: "continues “\(name)”"))
        }
        if x.keyframes == "last" {
            out.append(String(localized: "ends on its picture"))
        }
        if x.noBase == true {
            out.append(String(localized: "composed from its pictures, none edited"))
        }
        if x.keepLatents == true, catalogEntry?.keepsLatents != true {
            out.append(String(localized: "keeps its latents"))
        }
        if let w = x.whole, !w.isEmpty {
            out.append(String(localized: "\(String(w.count)) kept whole"))
        }
        if x.referenceSound == true {
            out.append(String(localized: "the song as its soundtrack"))
        }
        if let r = x.regenerate, !highResOffered {
            out.append(r ? String(localized: "regenerated past 768P")
                         : String(localized: "not regenerated"))
        }
        if let n = x.steps, n > 0 {
            out.append(String(localized: "\(String(n)) steps"))
        }
        if let l = x.lyrics, !l.isEmpty {
            out.append(String(localized: "lyrics given apart"))
        }
        if let sc = x.score, !sc.isEmpty {
            out.append(String(localized: "a score to follow"))
        }
        if let v = x.voices, v.count > 1 {
            out.append(String(localized: "\(String(v.count)) voices"))
        }
        return out
    }

    /// A row item dropped on another: it takes that one's place.
    private struct RowDrop: DropDelegate {
        let target: String
        let gen: GenerateNodeDTO
        let model: AppModel
        @Binding var dragging: String?
        let frozen: Bool

        func validateDrop(info: DropInfo) -> Bool {
            !frozen && dragging != nil
        }

        func dropUpdated(info: DropInfo) -> DropProposal? {
            DropProposal(operation: .move)
        }

        func performDrop(info: DropInfo) -> Bool {
            defer { dragging = nil }
            guard let from = dragging, from != target,
                  let i = gen.refs.firstIndex(of: from),
                  let j = gen.refs.firstIndex(of: target) else {
                return false
            }
            var refs = gen.refs
            refs.remove(at: i)
            refs.insert(from, at: j)
            Task { @MainActor in model.atlasOrder(gen.id, refs) }
            return true
        }
    }

    // The settings, as the editor's generation card lays them out: the
    // model, the shape and the size, a clip's length, Favor, the seed --
    // every row the one width (`selW`), a size or a length typed in the
    // field after its presets. Custom's options open in the panel below
    // (no popover over the popover).
    private var settings: some View {
        Grid(alignment: .leading, horizontalSpacing: 10, verticalSpacing: 10) {
            GridRow {
                label("Model")
                // The editor's card's memory, for the node's target.
                HStack(spacing: 10) {
                    modelPicker
                    Spacer(minLength: 0)
                    if let t = Modality(rawValue: gen.target) {
                        GenerationMemoryButtons(model: model, target: t,
                                                node: gen, frozen: frozen)
                    }
                }
                .gridCellColumns(2)
                .gridCellAnchor(.leading)
            }
            if gen.target != "audio" {
                GridRow {
                    label("Aspect ratio")
                    aspectRow
                        .gridCellColumns(2)
                }
                GridRow {
                    label("Size")
                    FilledSegments(
                        items: sizeClasses.map {
                            ($0, $0.label(modality))
                        },
                        selection: Binding(
                            get: { sizeClass },
                            set: { c in if let c { setSize(class: c) } }),
                        width: $selW)
                        .fixedSize()
                        .disabled(frozen)
                    TextField("Auto", text: text(.size))
                        .capsuleTextField()
                        .multilineTextAlignment(.center)
                        .frame(width: AppModel.typedFieldWidth)
                        .focused($focus, equals: .size)
                        .onSubmit { commit(.size) }
                        .disabled(frozen)
                        .help("Type a size -- 1200x800, or one side and ?, 1200 x ? -- empty: the model's own (an edit: its picture's)")
                }
                // Past 768P with the refiner here (DESIGN §4q): drafted
                // and regenerated -- the default -- or one pass, as the
                // card's High-res pass row.
                if highResOffered {
                    GridRow {
                        label("High-res pass")
                        FilledSegments(
                            items: [(true, String(localized: "Draft and Regenerate")),
                                    (false, String(localized: "One Pass"))],
                            tips: [String(localized: "Drafted at 768P, then regenerated at the size by Open-H3-Regenerate-2K"),
                                   String(localized: "Made at the size directly, as the model makes it")],
                            selection: Binding(
                                get: { gen.extra?.regenerate ?? true },
                                set: { v in
                                    guard let v else { return }
                                    model.atlasSetNodeExtra(gen.id, [
                                        "regenerate": v ? NSNull()
                                                        : false as Any])
                                }),
                            width: $selW)
                            .fixedSize()
                            .disabled(frozen)
                            .gridCellColumns(2)
                            .gridCellAnchor(.leading)
                    }
                }
                if let note = sizeNote {
                    GridRow {
                        Color.clear.gridCellUnsizedAxes([.horizontal, .vertical])
                        Text(verbatim: note)
                            .font(.caption)
                            .foregroundStyle(.secondary)
                            .fixedSize(horizontal: false, vertical: true)
                            .frame(maxWidth: 400, alignment: .leading)
                            .gridCellColumns(2)
                    }
                }
            }
            if gen.target == "video" {
                GridRow {
                    label("Length")
                    FilledSegments(
                        items: AppModel.clipLengths.map {
                            ($0, String(localized: "\($0) s"))
                        },
                        selection: Binding(
                            get: { AppModel.clipLengths.first {
                                Double($0) == gen.seconds } },
                            set: { v in
                                guard let v else { return }
                                model.atlasNodeFields[gen.id]?["seconds"] = nil
                                model.atlasSetNode(gen.id,
                                                   ["seconds": Double(v)])
                            }),
                        width: $selW)
                        .fixedSize()
                        .disabled(frozen)
                    secondsField
                }
                // Its latents kept with it (DESIGN §4e), as the card's
                // Latents row: a continuation can then carry it on from
                // them.
                if catalogEntry?.keepsLatents == true {
                    GridRow {
                        label("Latents")
                        Toggle("Keep for continuing", isOn: Binding(
                            get: { gen.extra?.keepLatents == true },
                            set: { model.atlasSetNodeExtra(
                                gen.id, ["keep_latents": $0]) }))
                            .toggleStyle(.checkbox)
                            .disabled(frozen)
                            .help("Keep the clip's latents with it in the project (a few MB): a continuation can then carry it on from them -- the model's own frames and sound -- as well as from its picture and sound read again")
                            .gridCellColumns(2)
                            .gridCellAnchor(.leading)
                    }
                }
                // A clip of its row CONTINUED (DESIGN §4e), as Continue's
                // menu offers it: through its end or its last seconds from
                // its kept latents, or read again as a reference.
                if !rowClips.isEmpty || gen.extra?.continueFrom != nil {
                    GridRow {
                        label("Continues")
                        continueMenu
                            .gridCellColumns(2)
                            .gridCellAnchor(.leading)
                    }
                }
            } else if gen.target == "audio" {
                GridRow {
                    label(model.atlasNodeSpeaks(gen) ? "Length"
                          : "Length at most")
                    secondsField
                        .gridCellColumns(2)
                }
            }
            GridRow {
                label("Favor")
                FilledSegments(
                    items: Preference.allCases.map { ($0, $0.label) },
                    selection: Binding(
                        get: { gen.custom ? Preference.custom
                            : Preference(rawValue: gen.preference)
                                ?? .balanced },
                        set: { p in
                            guard let p else { return }
                            if p == .custom {
                                if gen.custom {
                                    model.atlasNodeTuneOpen.toggle()
                                } else {
                                    model.atlasSetNode(gen.id,
                                                       ["custom": true])
                                    model.atlasNodeTuneOpen = true
                                }
                            } else {
                                model.atlasSetNode(gen.id, [
                                    "custom": false,
                                    "preference": p.rawValue])
                            }
                        }),
                    width: $selW)
                    .fixedSize()
                    .disabled(frozen)
                if gen.custom {
                    Button {
                        model.atlasNodeTuneOpen.toggle()
                    } label: {
                        Label(tune ? "Hide Options" : "Options",
                              systemImage: tune ? "chevron.up"
                                                : "slider.horizontal.3")
                    }
                    .buttonStyle(.borderless)
                } else {
                    Color.clear.frame(width: 1, height: 1)
                }
            }
            GridRow {
                label("Seed")
                HStack(spacing: 6) {
                    if let st = gen.started {
                        Text(verbatim: String(st.seed))
                            .monospacedDigit()
                            .textSelection(.enabled)
                    } else {
                        TextField("Random", text: text(.seed))
                            .capsuleTextField()
                            .frame(width: 120)
                            .focused($focus, equals: .seed)
                            .onSubmit { commit(.seed) }
                            .disabled(frozen)
                        Button {
                            model.atlasNodeFields[gen.id]?["seed"] = nil
                            model.atlasSetNode(gen.id, ["seed":
                                Int64.random(in: 0..<2_147_483_647)])
                        } label: { Image(systemName: "dice") }
                            .buttonStyle(.borderless)
                            .disabled(frozen)
                            .help("Pick a seed")
                    }
                }
                .gridCellColumns(2)
            }
        }
    }

    /// The rows' one width: the widest selector's (before they report
    /// it, a model field's room).
    private var rowWidth: CGFloat { selW > 0 ? selW : 240 }

    private var secondsField: some View {
        TextField("Default", text: text(.seconds))
            .capsuleTextField()
            .multilineTextAlignment(.center)
            .frame(width: AppModel.typedFieldWidth)
            .focused($focus, equals: .seconds)
            .onSubmit { commit(.seconds) }
            .disabled(frozen)
            .help("Seconds; empty: the model's own")
    }

    /// The card's Aspect Ratio row: wide, square, tall -- then the ratio
    /// (none for a square; for a size of the model's own, none chosen).
    private var aspectRow: some View {
        let gap: CGFloat = 8, least: CGFloat = 3 * 32 + 3 * 42
        let room = rowWidth - gap - 4
        let k = room > least ? room / least : 1
        let o = shape?.0
        return HStack(spacing: gap) {
            FilledSegments(
                items: Orientation.allCases.map { ($0, $0.label) },
                images: Orientation.allCases.map(\.glyph),
                selection: Binding(get: { o },
                                   set: { v in if let v { setSize(o: v) } }),
                width: .constant(0), segmentWidth: 32 * k)
                .fixedSize()
            FilledSegments(
                items: AspectRatio.allCases.map {
                    ($0, $0.label(o ?? .landscape))
                },
                selection: Binding(get: { shape?.1 },
                                   set: { v in if let v { setSize(r: v) } }),
                width: .constant(0), segmentWidth: 42 * k)
                .fixedSize()
                // Hidden for a square alone; a size of the model's own
                // shows them, none chosen.
                .opacity(o == .square ? 0 : 1)
                .allowsHitTesting(o != .square)
        }
        .disabled(frozen)
    }

    private var modality: Modality { AppModel.atlasModality(gen.target) }

    private var catalogEntry: CatalogModel? {
        model.catalog.first { $0.id == nodeModel }
    }

    /// The presets offered: 4K for a picture model that makes it, a
    /// clip's 2K where its refiner is here.
    private var sizeClasses: [SizeClass] {
        let more = gen.target == "video"
            ? model.regenerateDraft(model: nodeModel, width: 2560,
                                    height: 1440) != nil
            : (catalogEntry?.maxEdge ?? 0) >= 4096
        return [.draft, .standard, .large] + (more ? [.ultra] : [])
    }

    private func preset(_ c: SizeClass, _ o: Orientation,
                        _ r: AspectRatio) -> (width: Int, height: Int) {
        AppModel.presetSize(
            c, o, r, modality: modality,
            grid: catalogEntry?.sizeAlign ?? 32,
            largeShort: catalogEntry?.largeShortSide
                ?? SizeClass.videoShortSide)
    }

    /// Its size's shape: orientation and nearest ratio; nil while the
    /// size is the model's own.
    private var shape: (Orientation, AspectRatio)? {
        guard gen.width > 0, gen.height > 0 else { return nil }
        let o = Orientation(width: gen.width, height: gen.height)
        let long = Double(max(gen.width, gen.height))
        let short = Double(min(gen.width, gen.height))
        let r = AspectRatio.allCases.min {
            abs($0.ratio - long / short) < abs($1.ratio - long / short)
        } ?? .threeTwo
        return (o, r)
    }

    /// The preset its size is, if it is one.
    private var sizeClass: SizeClass? {
        guard let (o, r) = shape else { return nil }
        return sizeClasses.first {
            let p = preset($0, o, r)
            return p.width == gen.width && p.height == gen.height
        }
    }

    /// A preset chosen -- or a shape: the size it makes, the rest kept
    /// (else the card's defaults: Standard, 3:2, a clip Draft at 16:9).
    private func setSize(class c: SizeClass? = nil, o: Orientation? = nil,
                         r: AspectRatio? = nil) {
        let video = gen.target == "video"
        let p = preset(c ?? sizeClass ?? (video ? .draft : .standard),
                       o ?? shape?.0 ?? .landscape,
                       r ?? shape?.1 ?? (video ? .wide : .threeTwo))
        model.atlasNodeFields[gen.id]?["size"] = nil
        model.atlasSetNode(gen.id, ["width": p.width, "height": p.height])
    }

    private func label(_ key: LocalizedStringKey) -> some View {
        Text(key)
            .foregroundStyle(.secondary)
            .gridColumnAlignment(.trailing)
    }

    /// An enhancement's: what the prompt is written for -- a clip, a
    /// picture, a sound -- and the model, by its makers' guide.
    private var enhanceSettings: some View {
        Grid(alignment: .leading, horizontalSpacing: 10, verticalSpacing: 8) {
            GridRow {
                label("For")
                Picker("For", selection: Binding(
                    get: { gen.for ?? "image" },
                    set: { model.atlasSetNode(gen.id,
                                              ["for": $0, "model": ""]) })) {
                    Text(Modality.video.label).tag("video")
                    Text(Modality.image.label).tag("image")
                    Text(Modality.audio.label).tag("audio")
                }
                .pickerStyle(.segmented)
                .labelsHidden()
                .fixedSize()
                .disabled(frozen)
            }
            GridRow {
                label("Model")
                modelPicker
            }
        }
    }

    private var modelPicker: some View {
        let options = model.modelOptions(for: AppModel.atlasModality(
            gen.target == "enhance" ? gen.for ?? "image" : gen.target))
        let auto = model.atlasNodeModel(
            GenerateNodeDTO(id: gen.id, target: gen.target,
                            prompt: gen.prompt, refs: gen.refs,
                            bound: gen.bound, for: gen.for, model: "",
                            preference: gen.preference, custom: gen.custom,
                            width: gen.width, height: gen.height,
                            seconds: gen.seconds, plan: gen.plan,
                            seed: gen.seed, started: nil))
        let autoName = auto.isEmpty ? String(localized: "none here")
            : model.modelName(auto)
        // The card's own pop-up, filling the rows' width (nil: a line).
        var items: [(tag: String?, label: String)] = []
        // Auto, while it is to be chosen -- or what ran when it ran on
        // Auto and recorded no model (an enhancement).
        if gen.started == nil || (gen.started?.model ?? "").isEmpty {
            items.append(("", String(localized: "Auto (\(autoName))")))
            items.append((nil, ""))
        }
        for o in options {
            items.append((o.model, o.downloading == true
                          ? String(localized: "\(o.name) · Downloading")
                          : o.name))
        }
        // A model it ran on that is no longer listed.
        if let ran = gen.started?.model,
           !options.contains(where: { $0.model == ran }) {
            items.append((ran, model.modelName(ran)))
        }
        return FilledPopUp(
            items: items,
            selection: Binding(
                get: { gen.started?.model ?? gen.model },
                set: { model.atlasSetNode(gen.id, ["model": $0]) }),
            width: rowWidth)
            .frame(width: rowWidth)
            .disabled(frozen)
    }

    /// The model it runs, as run or as it would.
    private var nodeModel: String {
        gen.started?.model ?? model.atlasNodeModel(gen)
    }

    /// The clips of its row (and the one it continues): what a
    /// continuation may carry on.
    private var rowClips: [AssetDTO] {
        var ids = gen.refs
        if let c = gen.extra?.continueFrom, !ids.contains(c) { ids.append(c) }
        return ids.compactMap { model.asset(id: $0) }
            .filter { $0.kind == "video" }
    }

    /// Drafted and regenerated past 768P: offered, as the card offers it.
    private var highResOffered: Bool {
        gen.target == "video" && !continuesThroughEnd && !gen.custom
            && model.regenerateDraft(model: nodeModel, width: gen.width,
                                     height: gen.height) != nil
    }

    /// Continued THROUGH its end (FL2VA's guide, Ref2VA's asked): made
    /// at the continued clip's size.
    private var continuesThroughEnd: Bool {
        guard let x = gen.extra, x.continueFrom != nil else { return false }
        if x.continueThrough == true || x.cleanGuide == true { return true }
        return x.continueLatents == true && (x.tailSeconds ?? 0) == 0
            && catalogEntry?.capabilities
                .contains("reference-to-video") != true
    }

    private func setContinue(_ clip: AssetDTO?,
                             _ how: AppModel.NodeCarry? = nil,
                             _ o: AppModel.NodeContinuation? = nil) {
        model.atlasContinueNode(gen.id, clip: clip, how: how, options: o)
    }

    private var continueLabel: String {
        guard let x = gen.extra, let c = x.continueFrom else {
            return String(localized: "Not Continued")
        }
        let name = model.asset(id: c)?.name ?? ""
        let n = x.tailSeconds.map { String(format: "%g", $0) }
        if x.cleanGuide == true {
            return String(localized: "“\(name)” through its end, cleaned")
        }
        if continuesThroughEnd {
            return String(localized: "“\(name)” through its end, from its kept latents")
        }
        if x.continueLatents == true {
            return n.map { String(localized: "“\(name)”: its last \($0) s, from its kept latents") }
                ?? String(localized: "“\(name)” from its kept latents")
        }
        return n.map { String(localized: "“\(name)”: its last \($0) s, as a reference") }
            ?? String(localized: "“\(name)”, as a reference")
    }

    private var continueMenu: some View {
        Menu {
            if gen.extra?.continueFrom != nil {
                Button("Not Continued") { setContinue(nil) }
                Divider()
            }
            ForEach(rowClips, id: \.id) { clip in
                let o = model.atlasContinuation(
                    of: clip, nodeModel: gen.started?.model ?? gen.model)
                Section(clip.name) {
                    if let t = o.through {
                        Button("Through Its End, from Its Kept Latents · \(t.name)") {
                            setContinue(clip, .through(cleaned: false), o)
                        }
                        if t.cleans {
                            Button("Through Its End, Cleaned · \(t.name)") {
                                setContinue(clip, .through(cleaned: true), o)
                            }
                        }
                    }
                    ForEach(o.latentGuides, id: \.self) { g in
                        Button("From Its Kept Latents: Last \(String(format: "%.1f", g.seconds)) s") {
                            setContinue(clip, .latents(g.asked), o)
                        }
                    }
                    ForEach(o.guides, id: \.self) { g in
                        Button("Last \(String(format: "%.1f", g.seconds)) s, as a Reference") {
                            setContinue(clip, .reference(g.asked), o)
                        }
                    }
                    if o.isEmpty {
                        Text("Nothing here continues it")
                    }
                }
            }
        } label: {
            Text(verbatim: continueLabel)
        }
        .fixedSize()
        .disabled(frozen)
        .help("Carry a clip of the row on: through its end or its last seconds from the latents it kept, or its last seconds read again as a reference")
    }

    /// Under Size, past 768P: the draft and the size it is regenerated at
    /// -- or, its refiner not here, what would regenerate it -- as the
    /// card says it.
    private var sizeNote: String? {
        // Through its end: at the continued clip's size.
        if gen.target == "video", continuesThroughEnd,
           let c = gen.extra?.continueFrom.flatMap({ model.asset(id: $0) }),
           let f = c.ownFrame ?? c.info.map({
               FrameSizeDTO(w: $0.frame.w, h: $0.frame.h)
           }) {
            let n = String(catalogEntry?.continuesThrough ?? 22)
            return String(localized: "Made at the size of the clip it continues, \(String(f.w)) × \(String(f.h)): its last \(n) frames are redone at it, then it goes on.")
        }
        // Custom: its Two Passes say it, the draft's size beside them.
        guard gen.target == "video", !gen.custom,
              gen.width > 0, gen.height > 0,
              let m = model.catalog.first(where: { $0.id == nodeModel }),
              let r = m.regenerate else { return nil }
        let b = "\(String(gen.width)) × \(String(gen.height))"
        if gen.extra?.regenerate == false, highResOffered {
            return String(localized: "Made at \(b) in one pass, past the \(String(r.above)) on its short side the model was trained at: no draft and no refine, and refused before it starts if it does not fit in memory.")
        }
        if let draft = model.regenerateDraft(model: nodeModel,
                                             width: gen.width,
                                             height: gen.height) {
            let a = "\(String(draft.width)) × \(String(draft.height))"
            return model.regenerateWords(
                a, b, references: m.capabilities.contains(
                    "reference-to-video"))
        }
        if min(gen.width, gen.height) > r.above {
            return String(localized: "Past \(String(r.above)) on its short side the clip is made at this size directly. Open-H3-Regenerate-2K drafts it at \(String(r.draft)) and regenerates it: get it in Settings › Capabilities › MiniMax H3.")
        }
        return nil
    }

    /// A field's text: as typed, else as the node has it.
    private func text(_ f: Field) -> Binding<String> {
        Binding(get: { model.atlasNodeFields[gen.id]?[f.rawValue] ?? shown(f) },
                set: { model.atlasNodeFields[gen.id, default: [:]][f.rawValue] = $0 })
    }

    private func shown(_ f: Field) -> String {
        switch f {
        case .width: gen.width > 0 ? String(gen.width) : ""
        case .height: gen.height > 0 ? String(gen.height) : ""
        case .seconds: gen.seconds > 0 ? String(format: "%g", gen.seconds) : ""
        case .seed: gen.seed >= 0 ? String(gen.seed) : ""
        case .size: gen.width > 0 && gen.height > 0
            ? "\(String(gen.width)) × \(String(gen.height))" : ""
        }
    }

    private func typed(_ f: Field) -> String {
        (model.atlasNodeFields[gen.id]?[f.rawValue] ?? shown(f))
            .trimmingCharacters(in: .whitespaces)
    }

    /// What is typed taken into the node, where it reads: a size when
    /// both sides do (or neither: Auto), a length, a seed (empty:
    /// random). One that does not read stays typed, kept.
    private func commit(_ f: Field) {
        guard !frozen, gen.started == nil else { return }
        switch f {
        case .width, .height:
            let w = typed(.width), h = typed(.height)
            if w.isEmpty && h.isEmpty {
                if gen.width != 0 || gen.height != 0 {
                    model.atlasSetNode(gen.id, ["width": 0, "height": 0])
                }
            } else if let wi = Int(w), let hi = Int(h), wi > 0, hi > 0,
                      wi != gen.width || hi != gen.height {
                model.atlasSetNode(gen.id, ["width": wi, "height": hi])
            }
        case .size:
            let t = typed(.size)
            if t.isEmpty {
                if gen.width != 0 || gen.height != 0 {
                    model.atlasSetNode(gen.id, ["width": 0, "height": 0])
                }
            } else if let p = solvedSize(t), p.width != gen.width
                        || p.height != gen.height {
                model.atlasSetNode(gen.id, ["width": p.width,
                                            "height": p.height])
            }
        case .seconds:
            let t = typed(.seconds)
            if let s = t.isEmpty ? 0 : Double(t), s >= 0, s != gen.seconds {
                model.atlasSetNode(gen.id, ["seconds": s])
            }
        case .seed:
            let t = typed(.seed)
            if let v = t.isEmpty ? -1 : Int64(t), v >= -1, v != gen.seed {
                model.atlasSetNode(gen.id, ["seed": v])
            }
        }
    }

    /// "1200x800" -- or one side and "?": the other from its shape now
    /// (else 3:2, a clip's 16:9) -- on the model's grid.
    private func solvedSize(_ t: String) -> (width: Int, height: Int)? {
        let parts = t.split(omittingEmptySubsequences: false) {
            "xX×*".contains($0)
        }.map { $0.trimmingCharacters(in: .whitespaces) }
        guard parts.count == 2 else { return nil }
        let g = Double(max(16, catalogEntry?.sizeAlign ?? 16))
        func snap(_ v: Double) -> Int {
            max(Int(g), Int((v / g).rounded()) * Int(g))
        }
        if let w = Int(parts[0]), let h = Int(parts[1]), w > 0, h > 0 {
            return (snap(Double(w)), snap(Double(h)))
        }
        let unknown: Set<String> = ["?", "？", ""]
        let ratio: Double = gen.width > 0 && gen.height > 0
            ? Double(gen.width) / Double(gen.height)
            : gen.target == "video" ? 16.0 / 9 : 1.5
        if let w = Int(parts[0]), w > 0, unknown.contains(parts[1]) {
            let sw = snap(Double(w))
            return (sw, snap(Double(sw) / ratio))
        }
        if let h = Int(parts[1]), h > 0, unknown.contains(parts[0]) {
            let sh = snap(Double(h))
            return (snap(Double(sh) * ratio), sh)
        }
        return nil
    }

    private func commitAll() {
        commit(.size)
        commit(.width)
        commit(.seconds)
        commit(.seed)
    }

    /// What is typed and now the node's own is no longer kept apart.
    private func prune() {
        guard var f = model.atlasNodeFields[gen.id] else { return }
        for k in f.keys {
            if let field = Field(rawValue: k),
               f[k]?.trimmingCharacters(in: .whitespaces) == shown(field) {
                f[k] = nil
            }
        }
        model.atlasNodeFields[gen.id] = f.isEmpty ? nil : f
    }

    private func loadThumbs() async {
        guard let core = model.core, let project = model.projectId else {
            return
        }
        for id in gen.refs where thumbs[id] == nil {
            guard let a = model.asset(id: id) else { continue }
            if a.kind == "audio", let url = a.url {
                if let img = await AudioWaveform.image(url, width: 144,
                                                       height: 108) {
                    thumbs[id] = img
                }
                continue
            }
            let img = await Task.detached(priority: .utility) {
                core.thumbnail(project: project, asset: id, maxPixels: 160)
                    .flatMap { AppModel.loadImage($0) }
            }.value
            if let img { thumbs[id] = img }
        }
    }
}

// MARK: - A link's ⓧ

/// On a link into a node not run: a click cuts it -- the asset out of
/// its row, or its prompt.
struct AtlasLinkCut: View {
    @Bindable var model: AppModel
    let asset: String
    let node: String
    let scale: CGFloat
    @State private var hovering = false

    var body: some View {
        Button {
            model.atlasUnlink(asset, from: node)
        } label: {
            Image(systemName: "xmark.circle.fill")
                .font(.system(size: max(9, 13 * scale)))
                .symbolRenderingMode(.palette)
                .foregroundStyle(.white,
                                 hovering ? Color.red
                                          : Color.secondary.opacity(0.75))
        }
        .buttonStyle(.plain)
        .onHover { hovering = $0 }
        .disabled(model.agentHolds)
        .help("Disconnect it from the generation")
    }
}

// MARK: - The prompt, as read

/// A node's prompt as its model reads it, read only: its words in the
/// Prompt Editor's type, each tag the chip of what the row holds at its
/// place (PromptTextView.refTagChip).
struct AtlasPromptPreview: NSViewRepresentable {
    struct Chip {
        let range: NSRange
        let image: NSImage
        /// What it shows: drawn again only when that changes.
        let key: String
    }
    let words: String
    let chips: [Chip]

    final class Coordinator {
        var shown: String?
    }

    func makeCoordinator() -> Coordinator { Coordinator() }

    func makeNSView(context: Context) -> NSScrollView {
        let sv = NSTextView.scrollableTextView()
        sv.drawsBackground = false
        sv.hasVerticalScroller = true
        if let tv = sv.documentView as? NSTextView {
            tv.isEditable = false
            tv.isSelectable = true
            tv.drawsBackground = false
            tv.isRichText = true
            tv.textContainerInset = NSSize(width: 8, height: 8)
        }
        return sv
    }

    func updateNSView(_ sv: NSScrollView, context: Context) {
        let key = words + "|" + chips.map(\.key).joined(separator: ",")
        guard let tv = sv.documentView as? NSTextView,
              context.coordinator.shown != key else { return }
        context.coordinator.shown = key
        let font = PromptEditor.font
        let para = NSMutableParagraphStyle()
        para.lineHeightMultiple = 1.1
        para.paragraphSpacing = 6
        let attrs: [NSAttributedString.Key: Any] = [
            .font: font, .foregroundColor: NSColor.labelColor,
            .paragraphStyle: para]
        let out = NSMutableAttributedString(string: words, attributes: attrs)
        // From the end: each tag's text made its chip.
        for c in chips.sorted(by: { $0.range.location > $1.range.location })
        where NSMaxRange(c.range) <= out.length {
            let att = NSTextAttachment()
            att.image = c.image
            att.bounds = CGRect(x: 0, y: font.descender,
                                width: c.image.size.width,
                                height: c.image.size.height)
            let chip = NSMutableAttributedString(attachment: att)
            chip.addAttributes(attrs, range: NSRange(location: 0,
                                                     length: chip.length))
            out.replaceCharacters(in: c.range, with: chip)
        }
        tv.textStorage?.setAttributedString(out)
    }
}
