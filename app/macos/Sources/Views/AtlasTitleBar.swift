import AppKit
import SwiftUI
import UniformTypeIdentifiers

/// The Atlas's own title bar (DESIGN §10a Atlas): Start Over, its ZOOM
/// as the editor's (out, 1:1, the level, fit, in -- the graph's), a +
/// whose menu puts a new empty prompt, timeline, still or sound on it,
/// the light bulb, EXPORT of the selected asset, and the search through
/// its nodes (SearchTarget.atlas). Made items -- the + and the ground's
/// right-click alike -- lie where they were put while joined to nothing
/// (AppModel.atlasPlaced).

extension AppModel {
    /// What the Atlas makes from nothing.
    enum AtlasNewKind: CaseIterable {
        case prompt, timeline, still, sound

        var menuTitle: String {
            switch self {
            case .prompt: String(localized: "New Text Prompt")
            case .timeline: String(localized: "New Timeline")
            case .still: String(localized: "New Still")
            case .sound: String(localized: "New Audio")
            }
        }

        var symbol: String {
            switch self {
            case .prompt: "text.quote"
            case .timeline: "film.stack"
            case .still: "photo.on.rectangle"
            case .sound: "waveform"
            }
        }
    }

    /// The project's view state's `atlasPlaced`: {asset: [x, y]}.
    static func readAtlasPlaced(_ view: [String: Any])
        -> [String: CGPoint] {
        let raw = view["atlasPlaced"] as? [String: Any] ?? [:]
        var out: [String: CGPoint] = [:]
        for (id, v) in raw {
            if let p = v as? [Double], p.count == 2 {
                out[id] = CGPoint(x: p[0], y: p[1])
            } else if let p = v as? [NSNumber], p.count == 2 {
                out[id] = CGPoint(x: p[0].doubleValue, y: p[1].doubleValue)
            }
        }
        return out
    }

    /// An empty prompt, timeline, still or sound, made from the Atlas and
    /// put at `at` (the graph's points: where the ground was
    /// right-clicked) -- else in the middle of what is in sight, clear of
    /// the cards there. Selected once it shows; a prompt opened large to
    /// be typed in. The active composition stays as it was.
    func atlasNew(_ kind: AtlasNewKind, at: CGPoint? = nil) {
        guard let core, let projectId, !agentHolds else { return }
        let made: String?
        switch kind {
        case .prompt:
            let r = core.newPrompt(project: projectId)
            if !r.ok { flash(r.message, level: .error) }
            made = r["asset"] as? String
            reloadAssets()
        case .timeline: made = newBlankAsset(.timeline, activate: false)
        case .still: made = newBlankAsset(.still, activate: false)
        case .sound: made = newBlankAsset(.sound, activate: false)
        }
        guard let id = made else { return }
        atlasPlaced[id] = at ?? atlasFreeSpot()
        noteView(["atlasPlaced": atlasPlaced.mapValues {
            [Double($0.x), Double($0.y)]
        }])
        reloadAtlas(force: true) { m in
            if let n = m.atlas?.assetNode[id] {
                m.atlasSelected = m.atlas?.graph.nodes[n].id
            }
            if kind == .prompt { m.atlasExpanded = id }
        }
    }

    /// A card's place in the middle of what is in sight, moved down a
    /// slot at a time past the cards already there.
    private func atlasFreeSpot() -> CGPoint {
        let v = atlasViewport
        let mid = atlasGraphPoint(at: CGPoint(x: v.width / 2,
                                              y: v.height / 2))
        let w = AtlasLayout.assetWidth
        let h = 2 * AtlasLayout.slot
        var r = CGRect(x: mid.x - w / 2, y: mid.y - h / 2,
                       width: w, height: h)
        r.origin.x = max(AtlasLayout.margin, r.origin.x)
        r.origin.y = max(AtlasLayout.margin, r.origin.y)
        let taken = atlas?.frames ?? []
        for _ in 0..<40 where taken.contains(where: {
            $0.insetBy(dx: -8, dy: -8).intersects(r)
        }) {
            r.origin.y += AtlasLayout.slot
        }
        return r.origin
    }

    /// The asset the Atlas has selected, if its node is an asset's.
    var atlasSelectedAsset: AssetDTO? {
        guard let s = atlasSelected, let g = atlas, let i = g.index[s],
              let a = g.graph.nodes[i].asset else { return nil }
        return asset(id: a)
    }

    /// What the Atlas's Export writes: a picture, a clip, a sound or a
    /// composition (drawn by the core), a text's words, a RefMod as it
    /// is.
    func atlasExportable(_ a: AssetDTO) -> Bool {
        if a.missing != nil { return false }
        if a.kind == "text" { return true }
        return a.url != nil || a.isComposition
    }

    var canExportAtlasSelection: Bool {
        atlasSelectedAsset.map(atlasExportable) ?? false
    }

    /// The Atlas's Export: the selected asset to a file, through Save…'s
    /// panel and formats -- its own file, or an export as the core makes
    /// it (a composition drawn, a look applied); a text's words as a
    /// .txt.
    func exportAtlasSelection() {
        guard let a = atlasSelectedAsset, atlasExportable(a) else { return }
        exportAsset(a)
    }

    /// An asset to a file, through Save…'s panel and formats: the
    /// Atlas's Export, Gen's of the one item on its stage.
    func exportAsset(_ a: AssetDTO) {
        guard atlasExportable(a) else { return }
        let panel = NSSavePanel()
        panel.canCreateDirectories = true
        panel.directoryURL = panelFolder(.export)
        var base = a.name
            .components(separatedBy: CharacterSet(charactersIn: "/:\\"))
            .joined(separator: "-")
            .trimmingCharacters(in: .whitespacesAndNewlines)
        if base.count > 80 { base = String(base.prefix(80)) }
        if base.isEmpty { base = "Valtz" }
        if a.kind == "text" {
            panel.title = String(localized: "Save Text")
            panel.nameFieldStringValue = base + ".txt"
            panel.allowedContentTypes = [.plainText]
            present(panel) { [weak self] url in
                guard let self else { return }
                self.rememberPanel(.export, chose: url)
                do {
                    try (a.text ?? "").write(to: url, atomically: true,
                                             encoding: .utf8)
                } catch {
                    self.flash(String(localized: "Could not save \(url.lastPathComponent)"),
                               level: .error)
                }
            }
            return
        }
        let ext = a.isComposition ? (a.kind == "video" ? "mov"
                                     : a.kind == "audio" ? "wav" : "png")
            : (a.url?.pathExtension.isEmpty == false
               ? a.url!.pathExtension : "png")
        panel.title = a.kind == "audio" ? String(localized: "Save Audio")
            : a.kind == "video" ? String(localized: "Save Video")
            : String(localized: "Save Image")
        panel.nameFieldStringValue = base + "." + ext
        let media = ["image", "video", "audio"].contains(a.kind)
        // Its own file where it is all of it; the exports of its kind.
        let own = a.url != nil && !a.isComposition && !atlasLooked(a)
        let choices = !media ? [] : (own ? [ExportChoice.original] : [])
            + ExportChoice.allCases.filter {
                $0 != .original && $0.kind == a.kind
            }
        if let type = UTType(filenameExtension: ext), own || !media {
            panel.allowedContentTypes = [type]
        }
        var frame: (width: Int, height: Int)?
        if a.kind == "video" {
            let s = canvasSize(of: a)
            if s.width > 0, s.height > 0 { frame = s }
        }
        let seconds: Double? = a.isTimeline
            ? a.compositionRate.flatMap { r in
                (a.timeline ?? a.length).map { Double($0) / r.fps } }
            : a.info?.seconds
        let made = ["image", "video"].contains(a.kind) && projectId != nil
            ? core?.madeFrom(project: projectId!, asset: a.id) : nil
        let options = choices.isEmpty ? nil
            : SaveOptions(choices: choices, originalExt: ext, kind: a.kind,
                          panel: panel, picture: nil, seconds: seconds,
                          frame: frame, madeFrom: made)
        panel.accessoryView = options?.view
        options?.apply()
        present(panel) { [weak self] url in
            guard let self else { return }
            self.rememberPanel(.export, chose: url)
            let choice = options?.choice ?? .original
            if choice == .original {
                self.copyOriginal(a, to: url,
                                  promptAndSeed: options?
                                    .writesPromptAndSeed ?? false)
            } else {
                self.export(a, to: url, as: choice,
                            quality: options?.jpegQuality,
                            video: options?.videoEncoding,
                            promptAndSeed: options?.writesPromptAndSeed
                                ?? false)
            }
            options?.remember()
        }
    }

    /// A picture, clip or sound whose own file is not all of it: a look,
    /// a crop, a trim, layers.
    private func atlasLooked(_ a: AssetDTO) -> Bool {
        if !(a.layers ?? []).isEmpty { return true }
        switch a.kind {
        case "audio": return !a.trim.isIdentity
        case "video":
            return !a.trim.isIdentity || !a.adjustKeys.isIdentity
                || !a.cropKeys.isIdentity
        case "image": return !a.adjustments.isIdentity || !a.crop.isIdentity
        default: return false
        }
    }

    /// An asset's own file copied to `dest` (a picture's stamped).
    private func copyOriginal(_ a: AssetDTO, to dest: URL,
                              promptAndSeed: Bool) {
        guard let src = a.url else { return }
        let fm = FileManager.default
        try? fm.removeItem(at: dest)
        guard (try? fm.copyItem(at: src, to: dest)) != nil else {
            flash(String(localized: "Could not save \(dest.lastPathComponent)"),
                  level: .error)
            return
        }
        if a.kind == "image", let projectId {
            core?.stampFile(dest.path, project: projectId, asset: a.id,
                            promptAndSeed: promptAndSeed)
        }
    }

    /// A save panel as a sheet on the window (a modal loop run from a
    /// SwiftUI action holds the main queue: ShareButton.save).
    private func present(_ panel: NSSavePanel,
                         _ done: @escaping (URL) -> Void) {
        let finish = { (r: NSApplication.ModalResponse) in
            if r == .OK, let url = panel.url { done(url) }
        }
        if let w = editorWindow, w.attachedSheet == nil {
            panel.beginSheetModal(for: w, completionHandler: finish)
        } else {
            panel.begin(completionHandler: finish)
        }
    }

    /// The Atlas's nodes the search finds: an asset's by its name, an
    /// op's by what it is -- in the graph's order, column by column.
    func atlasSearchMatches(_ q: String) -> [String] {
        guard let g = atlas else { return [] }
        let words = Self.filterWords(q)
        var found: [(Int, Double, String)] = []
        for n in g.graph.nodes {
            var names: [String?] = []
            if let a = n.asset {
                names.append(asset(id: a)?.name)
            } else if let op = n.op {
                names.append(Self.atlasOpTitle(op))
                names.append(n.model)
            }
            if Self.matches(words, in: names) {
                found.append((n.column, n.row, n.id))
            }
        }
        return found.sorted { ($0.0, $0.1) < ($1.0, $1.1) }.map(\.2)
    }

    /// A node the search went to: selected, glided into the middle.
    func atlasReveal(_ id: String) {
        guard let g = atlas, let i = g.index[id] else { return }
        atlasSelected = id
        let z = atlasZoom
        let v = atlasViewport
        let f = g.frames[i]
        let inset = g.inset(zoom: z, in: v)
        let size = g.content(zoom: z, in: v)
        let o = CGPoint(
            x: min(max(0, f.midX * z + inset.width - v.width / 2),
                   max(0, size.width - v.width)),
            y: min(max(0, f.midY * z + inset.height - v.height / 2),
                   max(0, size.height - v.height)))
        atlasGlide(to: o)
    }
}

/// The Atlas's zoom, as the editor's ZoomGroup draws its own:
///
///   ⊖ │ 1:1 │ 54% │ fit │ ⊕
///
/// the level between 1:1 and fit, except at 100% -- then 1:1 pressed in.
struct AtlasZoomGroup: View {
    @Bindable var model: AppModel

    var body: some View {
        let z = model.atlasZoom
        let actual = abs(z - 1) < 0.005
        HStack(spacing: 0) {
            TitleBarButton(symbol: "minus.magnifyingglass",
                           title: "Zoom Out", help: "Zoom out (⌘−)") {
                model.atlasZoom(by: 1 / 1.25)
            }
            .shortcutHint("⌘−")
            divider
            TitleBarButton(symbol: "1.magnifyingglass", title: "Actual Size",
                           help: "Actual size (⌘0)", on: actual) {
                model.setAtlasZoom(1)
            }
            .shortcutHint("⌘0")
            if !actual {
                divider
                Text(verbatim: "\(Int((z * 100).rounded()))%")
                    .font(.callout.monospacedDigit())
                    .foregroundStyle(.secondary)
                    .contentTransition(.numericText())
                    .frame(minWidth: 44)
                    .padding(.horizontal, 2)
                    .help("Zoom level")
                    .transition(.opacity)
            }
            divider
            TitleBarButton(symbol: "arrow.up.left.and.down.right.magnifyingglass",
                           title: "Zoom to Fit",
                           help: "The whole graph in sight (⌘9)") {
                model.atlasFit()
            }
            .shortcutHint("⌘9")
            divider
            TitleBarButton(symbol: "plus.magnifyingglass",
                           title: "Zoom In", help: "Zoom in (⌘+)") {
                model.atlasZoom(by: 1.25)
            }
            .shortcutHint("⌘+")
        }
        .titleBarCapsule()
        .disabled(!model.canZoom)
        .animation(.smooth(duration: 0.2), value: actual)
    }

    private var divider: some View {
        Divider().frame(height: 16).padding(.horizontal, 1)
    }
}

/// The Atlas's +: a menu of what it makes from nothing, put in the middle
/// of what is in sight.
struct AtlasAddButton: View {
    let model: AppModel
    @State private var anchor = MenuAnchor()

    var body: some View {
        TitleBarButton(symbol: "plus", title: "Add",
                       help: "Add an empty text prompt, timeline, still or audio",
                       action: openMenu)
            .background(MenuAnchorView(anchor: anchor))
            .disabled(model.agentHolds || model.projectId == nil)
            .titleBarCapsule()
    }

    private func openMenu() {
        let menu = NSMenu()
        for k in AppModel.AtlasNewKind.allCases {
            menu.addItem(MenuAction.item(k.menuTitle, symbol: k.symbol) {
                [model] in model.atlasNew(k)
            })
        }
        if let v = anchor.view, v.window != nil {
            menu.popUp(positioning: nil,
                       at: NSPoint(x: 0, y: v.isFlipped ? v.bounds.maxY + 6
                                                        : -6),
                       in: v)
        }
    }
}

extension AppModel {
    /// A prompt's words typed in the Atlas, kept (refused once something
    /// was made from it: its copy is what is edited).
    func atlasSetPromptText(_ id: String, _ text: String) {
        guard let core, let projectId, asset(id: id)?.text != text else {
            return
        }
        let r = core.setPromptText(project: projectId, asset: id,
                                   text: text)
        if !r.ok { flash(r.message, level: .error) }
        reloadAssets()
    }
}

extension AppModel {
    /// A node's glow behind its card where the search found it: the
    /// system's find highlight, the current match brighter.
    @ViewBuilder
    func atlasFound(_ id: String, corner r: CGFloat) -> some View {
        let level = searchLevel(id, .atlas)
        if level != .none {
            RoundedRectangle(cornerRadius: r, style: .continuous)
                .fill(Color(nsColor: .findHighlightColor)
                    .opacity(level == .current ? 0.95 : 0.45))
                .padding(-5)
        }
    }
}

extension AppModel {
    /// ARRANGE: every node where the core lays it -- the graph's columns
    /// and rows, none over another -- those put by hand let go of their
    /// places (the graph moving there).
    func atlasArrange() {
        guard !atlasPlaced.isEmpty else { return }
        atlasPlaced = [:]
        noteView(["atlasPlaced": [String: Any]()])
        reloadAtlas(force: true)
    }
}

/// A node on the Atlas being dragged (AppModel.atlasNodeDrag).
struct AtlasNodeDrag: Equatable {
    let id: String
    let offset: CGSize
}

extension AppModel {
    /// A node let go after a drag by `by` (screen points at the zoom),
    /// the pointer at `pointer` (the graph's points): an asset let go on
    /// a destination that takes it placed there, where it was; anything
    /// else kept where it is now -- its place by hand, saved with the
    /// project, until Arrange.
    func atlasNodeMoved(_ id: String, by: CGSize, pointer: CGPoint) {
        defer { atlasNodeDrag = nil }
        guard let g = atlas, let i = g.index[id] else { return }
        let n = g.graph.nodes[i]
        if let a = n.asset {
            let takes = Set(atlasDestinations(for: a).map(\.id))
            if let j = g.frames.indices.first(where: { j in
                j != i && g.frames[j].contains(pointer)
                    && g.graph.nodes[j].asset.map(takes.contains) == true
            }), let onto = g.graph.nodes[j].asset {
                atlasPlace(a, onto: onto)
                return
            }
        }
        let z = atlasZoom
        let f = g.frames[i]
        let to = CGPoint(x: max(0, f.minX + by.width / z),
                         y: max(0, f.minY + by.height / z))
        atlasPlaced[AtlasLayout.placeKey(n)] = to
        noteView(["atlasPlaced": atlasPlaced.mapValues {
            [Double($0.x), Double($0.y)]
        }])
        atlas = AtlasLayout(g.graph, placed: atlasPlaced)
        atlasSelected = id
    }
}
