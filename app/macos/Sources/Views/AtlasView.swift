import AVFoundation
import AVKit
import SwiftUI
import UniformTypeIdentifiers

/// The ATLAS (DESIGN §10a Atlas): the project as a graph, left to right --
/// each asset a card (its thumbnail, played in place, opened large), what
/// made it an OP between it and what it was made from, each layer of a
/// composition an op -- its look and its place -- between what it shows
/// and the composition, a DESTINATION (a timeline, a still, a sound).
/// The core lays it out (Controller::atlas); this draws what is in sight.
/// A layer's link cut takes it off its composition; an asset dropped on a
/// destination -- or placed on one from its menu -- goes on it as a new
/// layer; a LEAF, as the Assets list allows, may be removed.

/// The graph as the core laid it out, in points: each node's frame.
struct AtlasLayout {
    static let assetWidth: CGFloat = 184
    static let opWidth: CGFloat = 156
    static let columnGap: CGFloat = 52
    static let slot: CGFloat = 78
    static let margin: CGFloat = 40

    let graph: AtlasDTO
    let frames: [CGRect]
    let size: CGSize
    /// Each node's place in `graph.nodes`, by its id; an asset's node by
    /// the asset.
    let index: [String: Int]
    let assetNode: [String: Int]
    /// Each edge's ends, as node places.
    let ends: [(Int, Int)]

    /// `placed`: where a loose asset was put (AppModel.atlasPlaced) --
    /// its card there, not in the grid under the graph.
    init(_ g: AtlasDTO, placed: [String: CGPoint] = [:]) {
        graph = g
        var f: [CGRect] = []
        f.reserveCapacity(g.nodes.count)
        var idx: [String: Int] = [:]
        var byAsset: [String: Int] = [:]
        var maxX: CGFloat = 0
        var maxY: CGFloat = 0
        let starts = Self.starts(g)
        for (i, n) in g.nodes.enumerated() {
            let w = n.isAsset ? Self.assetWidth : Self.opWidth
            let x = Self.margin + (n.column < starts.count
                ? starts[n.column] : Self.x(column: n.column))
            var r = CGRect(x: x, y: Self.margin + n.row * Self.slot,
                           width: w, height: n.height * Self.slot)
            // Put by hand (dragged, made where it was clicked): there,
            // whatever the core's layout says.
            if let at = placed[Self.placeKey(n)] {
                r.origin = CGPoint(x: max(0, at.x), y: max(0, at.y))
            }
            f.append(r)
            maxX = max(maxX, r.maxX)
            maxY = max(maxY, r.maxY)
            idx[n.id] = i
            if n.isAsset, let a = n.asset { byAsset[a] = i }
        }
        frames = f
        index = idx
        assetNode = byAsset
        ends = g.edges.compactMap { e in
            guard let a = idx[e.from], let b = idx[e.to] else { return nil }
            return (a, b)
        }
        size = CGSize(width: maxX + Self.margin,
                      height: max(g.height * Self.slot + 2 * Self.margin,
                                  maxY + Self.margin))
    }

    /// What a node's place by hand is kept under: an asset's node its
    /// asset (as made on the Atlas), any other its own id.
    static func placeKey(_ n: AtlasNodeDTO) -> String { n.asset ?? n.id }

    /// Where each column starts, by its kind's width: a layer's chain
    /// is several op columns side by side.
    static func starts(_ g: AtlasDTO) -> [CGFloat] {
        guard let kinds = g.columnKinds, !kinds.isEmpty else { return [] }
        var x: CGFloat = 0
        return kinds.map { k in
            defer {
                x += (k == "asset" ? assetWidth : opWidth) + columnGap
            }
            return x
        }
    }

    /// Where a column starts: assets in the even ones, ops between (a
    /// graph without its columns' kinds).
    static func x(column c: Int) -> CGFloat {
        let pairs = CGFloat(c / 2)
        return pairs * (assetWidth + opWidth + 2 * columnGap)
            + (c % 2 == 1 ? assetWidth + columnGap : 0)
    }

    /// The scroll view's content at zoom `z` in a viewport of `v`: the
    /// graph zoomed, at least the viewport.
    func content(zoom z: CGFloat, in v: CGSize) -> CGSize {
        CGSize(width: max(size.width * z, v.width),
               height: max(size.height * z, v.height))
    }

    /// Where the zoomed graph lies in it: in the middle where it is
    /// smaller than the viewport, else from its top left.
    func inset(zoom z: CGFloat, in v: CGSize) -> CGSize {
        Self.inset(size, zoom: z, in: v)
    }

    /// The same for a graph of `size` -- a moving one's, on its way.
    static func inset(_ size: CGSize, zoom z: CGFloat,
                      in v: CGSize) -> CGSize {
        CGSize(width: max(0, (v.width - size.width * z) / 2),
               height: max(0, (v.height - size.height * z) / 2))
    }

    /// The nodes whose frames meet `rect`.
    func nodes(in rect: CGRect) -> [Int] {
        frames.indices.filter { frames[$0].intersects(rect) }
    }

    /// The edges in and out of node `i`, as places in `graph.edges`.
    func edges(of i: Int) -> [Int] {
        ends.indices.filter { ends[$0].0 == i || ends[$0].1 == i }
    }

    /// Where a generate node opened out lies, its card at `f`: right of
    /// it, from its top -- one that has run, right of what it made (at
    /// `made`: else it would hide it).
    static func panelOrigin(_ f: CGRect, made: CGRect?, inset: CGSize,
                            zoom z: CGFloat) -> CGPoint {
        let right = max(f.maxX, made?.maxX ?? f.maxX)
        return CGPoint(x: inset.width + right * z + 14,
                       y: inset.height + f.minY * z)
    }

    /// The same for node `i`, its frames as drawn.
    func panelOrigin(_ i: Int, _ frames: [CGRect], inset: CGSize,
                     zoom z: CGFloat) -> CGPoint {
        let made = graph.nodes[i].into.flatMap { assetNode[$0] }
        return Self.panelOrigin(frames[i], made: made.map { frames[$0] },
                                inset: inset, zoom: z)
    }

    /// An edge told apart from the others as the graph is read again.
    static func key(_ e: AtlasEdgeDTO) -> String {
        "\(e.from)>\(e.to)>\(e.kind)>\(e.role ?? "")>\(e.index ?? -1)"
    }
}

/// The graph MOVING from one layout to the next (DESIGN §10a Atlas): a
/// node from where it was drawn as the graph was read again -- midway
/// through a motion, where that one had brought it -- to where the core
/// lays it now; a new node fading in where it lands, an edge gone fading
/// out between where its ends go. Every card, edge, link's ⓧ and open
/// panel is drawn at one PHASE of the way (AtlasStage): cards slid by
/// their own offsets would leave the edges -- one Canvas -- behind.
struct AtlasMotion {
    /// Where each node was drawn, by its id.
    var from: [String: CGRect] = [:]
    /// The nodes and edges gone (an edge by its ends' ids).
    var goneNodes: [AtlasNodeDTO] = []
    var gone: [AtlasEdgeDTO] = []
    /// The new layout's edges that were not there: they fade in.
    var fresh: Set<Int> = []
    /// The graph's size as it was: what moves out of the new one's
    /// bounds is drawn on its way.
    var size: CGSize = .zero
    /// The phase it runs from and to.
    var start: Double = 0
    var end: Double = 0

    /// How far it has come at `phase`: 0 where it was, 1 there.
    func progress(_ phase: Double) -> CGFloat {
        guard end > start else { return 1 }
        return CGFloat(min(1, max(0, (phase - start) / (end - start))))
    }

    /// Node `id`'s frame, `to` in the new layout, at `t`.
    func frame(_ id: String, _ to: CGRect, _ t: CGFloat) -> CGRect {
        guard t < 1, let a = from[id] else { return to }
        return CGRect(x: a.minX + (to.minX - a.minX) * t,
                      y: a.minY + (to.minY - a.minY) * t,
                      width: a.width + (to.width - a.width) * t,
                      height: a.height + (to.height - a.height) * t)
    }

    /// The graph's size at `t`, `to` the new one's: where it is centred
    /// in a viewport larger than it glides with it.
    func drawnSize(_ to: CGSize, _ t: CGFloat) -> CGSize {
        guard t < 1, size != .zero else { return to }
        return CGSize(width: size.width + (to.width - size.width) * t,
                      height: size.height + (to.height - size.height) * t)
    }

    /// Every node's frame in `g` at `t`: its own where nothing moves.
    func frames(_ g: AtlasLayout, _ t: CGFloat) -> [CGRect] {
        guard t < 1, !from.isEmpty else { return g.frames }
        return g.frames.indices.map {
            frame(g.graph.nodes[$0].id, g.frames[$0], t)
        }
    }

    /// Whether node `id` came with the new layout (it fades in).
    func isNew(_ id: String) -> Bool { !from.isEmpty && from[id] == nil }

    /// The motion from `before` -- drawn at `t` of `was` -- to `next`;
    /// nil where nothing moves, comes or goes, or the two share no node
    /// (another project's).
    static func between(_ before: AtlasLayout, drawn was: AtlasMotion,
                        at t: CGFloat, _ next: AtlasLayout,
                        phase: Double, to end: Double) -> AtlasMotion? {
        var m = AtlasMotion(start: phase, end: end)
        for (i, n) in before.graph.nodes.enumerated() {
            m.from[n.id] = was.frame(n.id, before.frames[i], t)
        }
        var shared = false
        var moved = before.graph.nodes.count != next.graph.nodes.count
        for (i, n) in next.graph.nodes.enumerated() {
            if let f = m.from[n.id] {
                shared = true
                if f != next.frames[i] { moved = true }
            } else {
                moved = true
            }
        }
        m.goneNodes = before.graph.nodes.filter { next.index[$0.id] == nil }
        if !m.goneNodes.isEmpty { moved = true }
        let keys = Set(next.graph.edges.map(AtlasLayout.key))
        let had = Set(before.graph.edges.map(AtlasLayout.key))
        m.gone = before.graph.edges.filter {
            !keys.contains(AtlasLayout.key($0))
        }
        m.fresh = Set(next.graph.edges.indices.filter {
            !had.contains(AtlasLayout.key(next.graph.edges[$0]))
        })
        m.size = before.size
        guard shared, moved || !m.gone.isEmpty || !m.fresh.isEmpty
        else { return nil }
        return m
    }
}

// MARK: - The model's side

extension AppModel {
    /// The graph read again when the project wrote something since it
    /// was (its revision), off the main thread.
    /// `then`: run once the graph read is shown (a node just made
    /// selected in it).
    func reloadAtlas(force: Bool = false,
                     then: (@MainActor (AppModel) -> Void)? = nil) {
        guard let core, let projectId else {
            atlas = nil
            return
        }
        if !force, let read = atlasRead,
           core.assetsRevision(project: projectId) == read {
            return
        }
        Task { [weak self] in
            let got = await Task.detached(priority: .userInitiated) {
                core.atlas(project: projectId)
            }.value
            guard let self, self.projectId == projectId else { return }
            guard let g = got.graph else {
                if let m = got.message { self.flash(m, level: .error) }
                return
            }
            self.atlasRead = g.revision
            if self.atlasPlacedProject != projectId {
                self.atlasPlacedProject = projectId
                self.atlasPlaced = Self.readAtlasPlaced(
                    core.viewState(projectId)["view"] as? [String: Any]
                        ?? [:])
            }
            self.showAtlas(AtlasLayout(g, placed: self.atlasPlaced))
            // What it showed may be gone.
            if let e = self.atlasExpanded, self.asset(id: e) == nil {
                self.atlasExpanded = nil
            }
            if let p = self.atlasPlaying, self.asset(id: p) == nil {
                self.atlasStop()
            }
            if let s = self.atlasSelected, self.atlas?.index[s] == nil {
                self.atlasSelected = nil
            }
            then?(self)
        }
    }

    /// The graph read again, MOVED to (AtlasMotion): from where it is
    /// drawn -- a motion caught midway going on from there -- to where
    /// the core laid it; another project's, or nothing changed, put
    /// there at once.
    private func showAtlas(_ next: AtlasLayout) {
        guard let before = atlas,
              let m = AtlasMotion.between(
                  before, drawn: atlasMotion,
                  at: atlasMotion.progress(atlasShownPhase), next,
                  phase: atlasShownPhase, to: atlasPhase + 1) else {
            atlasMotion = AtlasMotion()
            atlas = next
            return
        }
        // At its start as the new layout is first drawn, then on its way.
        atlasMotion = m
        atlas = next
        withAnimation(Self.motion) { atlasPhase += 1 }
    }

    /// The screen left: nothing plays on in it.
    func leaveAtlas() {
        atlasStop()
        atlasExpanded = nil
        atlasPlayback?.close()
        atlasPlayback = nil
    }

    /// An asset that may go -- a LEAF (nothing made from it, on no layer,
    /// not the project's: the core's rule) not being made: the Assets
    /// list's rule (removalRefusal). On the stage or in the prompt it is
    /// taken off them as it goes.
    func atlasRemovable(_ node: AtlasNodeDTO) -> Bool {
        guard node.leaf == true, let id = node.asset, !agentHolds
        else { return false }
        return removalRefusal(id) == nil
    }

    func atlasRemove(_ id: String) {
        guard !refusedForAgent() else { return }
        if atlasPlaying == id { atlasStop() }
        if atlasExpanded == id { atlasExpanded = nil }
        removeAsset(id)
    }

    /// A layer's link to its composition may be cut -- the layer taken
    /// off it -- unless it is locked, or the composition's last.
    func atlasCanDisconnect(_ node: AtlasNodeDTO) -> Bool {
        guard node.type == "layer", !agentHolds, let into = node.into,
              let comp = asset(id: into) else { return false }
        // Its only layer too: a blank takes its place (core remove_layer).
        guard let l = (comp.layers ?? []).first(where: {
            $0.id == node.layer
        }) else {
            return false
        }
        return !l.locked && !l.isEmpty
    }

    /// Cut: the layer off its composition (core remove_layer), one
    /// command, undone as any.
    func atlasDisconnect(_ node: AtlasNodeDTO) {
        guard node.type == "layer", let into = node.into,
              let layer = node.layer, let core, let projectId else { return }
        guard !refusedForAgent() else { return }
        let only = asset(id: into)?.layers?.count == 1
        let r = core.layerOp(project: projectId, asset: into, "remove",
                             layer: layer)
        if !r.ok {
            flash(r.message, level: .error)
            return
        }
        if atlasSelected == node.id { atlasSelected = nil }
        if stageStack.map({ composedTarget($0.id) }) == into {
            let was = selectedLayer == layer
            if was { selectedLayer = "" }
            layersChanged()
            // The only layer gone: the blank in its place is selected.
            if was, only, let blank = asset(id: into)?.layers?.first {
                selectedLayer = blank.id
            }
        } else {
            reloadAssets()
        }
    }

    /// The compositions `id` may go on as a new layer: a picture, a clip,
    /// a markup or a composition on a timeline or a still -- a sound on a
    /// timeline or a composition of sound, a clip's sound there too --
    /// never itself; the core refuses the rest (a recursion).
    func atlasDestinations(for id: String) -> [AssetDTO] {
        guard let a = asset(id: id), a.kind != "text" else { return [] }
        return assets.filter { d in
            guard d.isComposition, d.id != id, task(of: d.id) == nil
            else { return false }
            if d.kind == "audio" {
                return a.kind == "audio" || a.kind == "video"
            }
            if d.assetClass == "still" { return a.kind != "audio" }
            return true
        }
    }

    /// Placed on `onto` as a new layer, on top (core instantiate) -- where
    /// the player is when it is the stage's, else from its start.
    func atlasPlace(_ id: String, onto: String) {
        guard let core, let projectId, id != onto else { return }
        guard !refusedForAgent() else { return }
        var extra: [String: Any] = ["asset": id, "onto": onto]
        let onStage = stageStack.map { composedTarget($0.id) } == onto
        if onStage && clipOnStage { extra["offset"] = videoFrame }
        if onStage && pagedOnStage { extra["offset"] = stagePage }
        let r = core.assetOp(project: projectId, "instantiate", extra)
        if !r.ok {
            flash(r.message, level: .error)
            return
        }
        if onStage { layersChanged() } else { reloadAssets() }
    }

    /// Opened in the editor as the Assets list opens it: a text in the
    /// Prompt Editor, a composition made active, anything else viewed.
    func atlasOpenInEditor(_ id: String) {
        guard let a = asset(id: id) else { return }
        show(.editor)
        if a.kind == "text" {
            openTextAsset(a)
            return
        }
        retreatFromEditor()
        if let t = task(of: a.id) {
            showTask(t.job)
        } else if a.isComposition {
            viewedAsset = nil
            viewReturn = nil
            setActive(a)
        } else {
            viewAsset(a)
        }
    }

    /// What plays in place: a clip, a sound -- a timeline or a composition
    /// of sound as the core renders it (made once, kept).
    func atlasPlayable(_ a: AssetDTO) -> Bool {
        if a.isComposition { return a.isTimeline }
        return (a.kind == "video" || a.kind == "audio") && a.url != nil
    }

    func atlasPlay(_ id: String) {
        atlasStop()
        guard let a = asset(id: id), atlasPlayable(a), let core,
              let projectId else { return }
        atlasPlaying = id
        if !a.isComposition, let url = a.url {
            startAtlasPlayer(url)
            return
        }
        atlasPreparing = true
        Task { [weak self] in
            let url = await Task.detached(priority: .userInitiated) {
                core.renderedPath(project: projectId, asset: id)
            }.value
            guard let self, self.atlasPlaying == id else { return }
            self.atlasPreparing = false
            guard let url else {
                self.atlasPlaying = nil
                self.flash(String(localized: "\(a.name) could not be drawn to play."), level: .error)
                return
            }
            self.startAtlasPlayer(url)
        }
    }

    private func startAtlasPlayer(_ url: URL) {
        let p = AVPlayer(url: url)
        atlasPlayer = p
        // Played to its end: the card shows its picture again.
        atlasEndWatch = NotificationCenter.default.addObserver(
            forName: AVPlayerItem.didPlayToEndTimeNotification,
            object: p.currentItem, queue: .main) { [weak self] _ in
                MainActor.assumeIsolated { self?.atlasStop() }
            }
        p.play()
    }

    func atlasStop() {
        atlasPlayer?.pause()
        atlasPlayer = nil
        atlasPlaying = nil
        atlasPreparing = false
        if let w = atlasEndWatch {
            NotificationCenter.default.removeObserver(w)
            atlasEndWatch = nil
        }
    }

    /// What the title bar covers of the scroll view: its visible rect
    /// runs under it (from -52 at the top), its container -- the
    /// viewport -- does not, nor does ScrollPosition count it.
    var atlasInsets: CGSize {
        CGSize(width: max(0, atlasVisible.width - atlasViewport.width),
               height: max(0, atlasVisible.height - atlasViewport.height))
    }

    /// A point of the scroll view's frame (a pinch's) in the viewport.
    func atlasViewportPoint(_ p: CGPoint) -> CGPoint {
        CGPoint(x: p.x - atlasInsets.width, y: p.y - atlasInsets.height)
    }

    /// The window's title bar -- its toolbar -- high: what the content
    /// view runs under (the full-size content's top).
    var titlebarHeight: CGFloat {
        guard let w = editorWindow else { return 52 }
        return max(0, w.frame.height - w.contentLayoutRect.height)
    }

    /// The graph's own point (unzoomed) under `p`, a point of the
    /// viewport.
    func atlasGraphPoint(at p: CGPoint) -> CGPoint {
        let z = atlasZoom
        let i = atlas?.inset(zoom: z, in: atlasViewport) ?? .zero
        // Where it is scrolled to, as ScrollPosition counts it.
        let x = atlasVisible.minX + atlasInsets.width
        let y = atlasVisible.minY + atlasInsets.height
        return CGPoint(x: (x + p.x - i.width) / z,
                       y: (y + p.y - i.height) / z)
    }

    /// Scrolled to `to` (a point as ScrollPosition counts it), GLIDING:
    /// set a frame at a time along an ease, as AppModel.motion runs. A
    /// ScrollPosition set inside an animation, or AppKit's clip view
    /// animated, did not move SwiftUI's scroll view at all (macOS 27); set
    /// plainly, it does -- and what it passes over is drawn as it goes.
    func atlasGlide(to: CGPoint) {
        atlasGlideTask?.cancel()
        let pad = atlasInsets
        let from = CGPoint(x: atlasVisible.minX + pad.width,
                           y: atlasVisible.minY + pad.height)
        let span = 0.45 * Self.animationScale
        let start = Date()
        atlasGlideTask = Task { @MainActor [weak self] in
            while !Task.isCancelled {
                guard let self else { return }
                let u = min(1, Date().timeIntervalSince(start) / span)
                let e = u * u * (3 - 2 * u)
                self.atlasPosition.scrollTo(point: CGPoint(
                    x: from.x + (to.x - from.x) * e,
                    y: from.y + (to.y - from.y) * e))
                if u >= 1 { return }
                try? await Task.sleep(for: .milliseconds(16))
            }
        }
    }

    /// The graph DRAGGED by its ground (AtlasBackdrop), whatever Settings
    /// › General › Pointing Device says: scrolled so the point pressed
    /// stays under the pointer. nil begins it (where the scroll view is
    /// now); then `moved`, the pointer's way from the press (points, y
    /// down), within `room`, the content's size.
    func atlasDrag(moved: CGSize?, room: CGSize) {
        guard let moved else {
            atlasGlideTask?.cancel()
            let pad = atlasInsets
            atlasDragFrom = CGPoint(x: atlasVisible.minX + pad.width,
                                    y: atlasVisible.minY + pad.height)
            return
        }
        guard let from = atlasDragFrom else { return }
        let v = atlasViewport
        atlasPosition.scrollTo(point: CGPoint(
            x: min(max(0, from.x - moved.width),
                   max(0, room.width - v.width)),
            y: min(max(0, from.y - moved.height),
                   max(0, room.height - v.height))))
    }

    /// Scrolled by a scroll's pan (StageScroll's: the graph moved by dx,
    /// dy points, y up) within `room` -- a mouse's ⌘-scroll, not left to
    /// the scroll view, whatever it makes of ⌘.
    func atlasPan(dx: CGFloat, dy: CGFloat, room: CGSize) {
        atlasGlideTask?.cancel()
        let pad = atlasInsets
        let v = atlasViewport
        let o = CGPoint(
            x: min(max(0, atlasVisible.minX + pad.width - dx),
                   max(0, room.width - v.width)),
            y: min(max(0, atlasVisible.minY + pad.height + dy),
                   max(0, room.height - v.height)))
        atlasPosition.scrollTo(point: o)
        // The next scroll goes on from here, before the scroll view says.
        atlasVisible.origin = CGPoint(x: o.x - pad.width,
                                      y: o.y - pad.height)
    }

    /// Zoomed by `f` about the viewport's middle: the zoom buttons'.
    func atlasZoom(by f: CGFloat) {
        setAtlasZoom(atlasZoom * f)
    }

    /// Zoomed to `z` (20% to 200%), the graph's `point` -- else the one
    /// under `at`, else the viewport's middle -- kept under `at`: where a
    /// pinch's fingers are, the middle for the buttons. Scrolled in the
    /// same change, so nothing slides off to the top left first.
    func setAtlasZoom(_ z: CGFloat, at: CGPoint? = nil,
                      point: CGPoint? = nil) {
        let z1 = min(2, max(0.2, z))
        atlasGlideTask?.cancel()
        guard let g = atlas else {
            atlasZoom = z1
            return
        }
        let v = atlasViewport
        let p = at ?? CGPoint(x: v.width / 2, y: v.height / 2)
        let c = point ?? atlasGraphPoint(at: p)
        atlasZoom = z1
        let i = g.inset(zoom: z1, in: v)
        let size = g.content(zoom: z1, in: v)
        let o = CGPoint(
            x: min(max(0, c.x * z1 + i.width - p.x),
                   max(0, size.width - v.width)),
            y: min(max(0, c.y * z1 + i.height - p.y),
                   max(0, size.height - v.height)))
        atlasPosition.scrollTo(point: o)
        // What comes into sight, at once: its cards drawn with it.
        let pad = atlasInsets
        atlasVisible.origin = CGPoint(x: o.x - pad.width,
                                      y: o.y - pad.height)
    }

    /// The whole graph in sight, in the middle -- at most actual size.
    func atlasFit() {
        guard let g = atlas, g.size.width > 0, g.size.height > 0
        else { return }
        atlasGlideTask?.cancel()
        let v = atlasViewport
        atlasZoom = min(2, max(0.2, min(1, v.width / g.size.width,
                                        v.height / g.size.height)))
        atlasPosition.scrollTo(point: .zero)
        let pad = atlasInsets
        atlasVisible.origin = CGPoint(x: -pad.width, y: -pad.height)
    }

    /// An op's name, as the menus say what made an asset.
    static func atlasOpTitle(_ op: String) -> String {
        switch op {
        case "generate-image": String(localized: "Generate Picture")
        case "edit-image": String(localized: "Edit Picture")
        case "generate-video": String(localized: "Generate Clip")
        case "generate-audio": String(localized: "Generate Song")
        case "generate-speech": String(localized: "Speak")
        case "enhance-prompt": String(localized: "Enhance Prompt")
        case "bind-prompt": String(localized: "Bind References")
        case "transcribe-audio": String(localized: "Transcribe")
        case "summarize-video": String(localized: "Summarize Video")
        case "separate-audio": String(localized: "Separate")
        case "track-beats": String(localized: "Detect Beats")
        case "upscale-video", "upscale-image":
            String(localized: "Render Upscaled")
        case "flatten": String(localized: "Flatten")
        case "assemble-plan": String(localized: "Put Together")
        default: op
        }
    }

    static func atlasOpSymbol(_ op: String) -> String {
        switch op {
        case "generate-image": "photo.badge.plus"
        case "edit-image": "wand.and.stars"
        case "generate-video": "film"
        case "generate-audio": "music.note"
        case "generate-speech": "waveform"
        case "enhance-prompt": "wand.and.sparkles"
        case "bind-prompt": "link"
        case "transcribe-audio": "text.bubble"
        case "summarize-video": "text.below.photo"
        case "separate-audio": "slider.vertical.3"
        case "track-beats": "metronome"
        case "upscale-video", "upscale-image":
            "arrow.up.left.and.arrow.down.right"
        case "flatten": "square.stack.3d.down.forward"
        case "assemble-plan": "rectangle.split.3x1"
        default: "gearshape"
        }
    }

    /// An input's part in what it went into.
    static func atlasRole(_ role: String) -> String {
        switch role {
        case "prompt": String(localized: "Prompt")
        case "base": String(localized: "Base")
        case "reference": String(localized: "Reference")
        case "first": String(localized: "First frame")
        case "last": String(localized: "Last frame")
        case "continue": String(localized: "Continued")
        case "voice": String(localized: "Voice")
        case "segment": String(localized: "Segment")
        default: role
        }
    }
}

// MARK: - The screen

struct AtlasView: View {
    @Bindable var model: AppModel
    /// A pinch under way: the zoom it began at, where the fingers were
    /// (in the viewport), the graph's point there -- kept under them.
    private struct Pinch {
        let zoom: CGFloat
        let at: CGPoint
        let point: CGPoint
    }
    @State private var pinch: Pinch?

    var body: some View {
        ZStack {
            if let g = model.atlas, !g.graph.nodes.isEmpty {
                graph(g)
            } else if model.atlas != nil {
                empty
            } else {
                ProgressView().controlSize(.small)
            }
            // Opened large and shut, faded: its card's button, a
            // double-click, its menu, the hooks.
            ZStack {
                if let id = model.atlasExpanded, let a = model.asset(id: id) {
                    AtlasExpanded(model: model, asset: a)
                        .transition(.opacity)
                }
            }
            .animation(AppModel.motion, value: model.atlasExpanded)
        }
        // The title bar's ground: the graph scrolled up goes UNDER the
        // bar, as the editor's stage stays below it -- the window's
        // toolbar has no background of its own (RootView), and a scroll
        // view draws its content into the safe area above it.
        // The bar's own height, from the window (a safe-area inset read
        // inside an overlay is none); drawn from the window's top.
        .overlay(alignment: .top) {
            GeometryReader { g in
                Color(nsColor: .windowBackgroundColor)
                    .frame(width: g.size.width,
                           height: model.titlebarHeight)
                    .offset(y: -g.frame(in: .global).minY)
            }
            .allowsHitTesting(false)
        }
        .background(Color(nsColor: .windowBackgroundColor))
        .onAppear { model.reloadAtlas(force: true) }
        .onDisappear { model.atlasStop() }
    }

    private var empty: some View {
        VStack(spacing: 8) {
            Image(systemName: "point.3.connected.trianglepath.dotted")
                .font(.system(size: 34))
                .foregroundStyle(.tertiary)
            Text("Nothing in the project yet")
                .font(.headline)
            Text("What you import, make and put together shows here, each thing beside what it was made from.")
                .font(.callout)
                .foregroundStyle(.secondary)
                .multilineTextAlignment(.center)
                .frame(maxWidth: 380)
        }
    }

    private func graph(_ g: AtlasLayout) -> some View {
        let z = model.atlasZoom
        let inset = g.inset(zoom: z, in: model.atlasViewport)
        let content = g.content(zoom: z, in: model.atlasViewport)
        let target = room(g, content, inset, z)
        // Never less than what is in sight: a panel shut, or the graph
        // grown smaller, while scrolled clamped the scroll at once -- the
        // graph jumping -- so it glides back (settleScroll), the content
        // following it in.
        let v = model.atlasVisible
        let room = CGSize(width: max(target.width, v.maxX),
                          height: max(target.height, v.maxY))
        return ScrollView([.horizontal, .vertical]) {
            AtlasStage(model: model, layout: g, motion: model.atlasMotion,
                       phase: model.atlasPhase, zoom: z,
                       visible: model.atlasVisible,
                       viewport: model.atlasViewport, content: content,
                       room: room)
                .frame(width: room.width, height: room.height,
                       alignment: .topLeading)
        }
        .scrollPosition($model.atlasPosition)
        .onScrollGeometryChange(for: CGRect.self) { $0.visibleRect }
            action: { _, r in model.atlasVisible = r }
        // A node opened out -- or come into the graph opened, as one made
        // from a (+) does once the graph is read again -- scrolled to, as
        // far as it is out of sight.
        .onChange(of: openShown(g)) { _, open in
            guard open != nil else { return }
            Task { @MainActor in
                try? await Task.sleep(for: .milliseconds(80))
                revealPanel()
            }
        }
        .onChange(of: target) { _, t in settleScroll(t) }
        // Wider and taller with Custom's options: scrolled to again.
        .onChange(of: model.atlasNodeTuneOpen) { _, _ in
            Task { @MainActor in
                try? await Task.sleep(for: .milliseconds(80))
                revealPanel()
            }
        }
        .onScrollGeometryChange(for: CGSize.self) { $0.containerSize }
            action: { _, s in model.atlasViewport = s }
        // About the fingers: the graph's point under them stays there.
        .gesture(MagnifyGesture()
            .onChanged { m in
                let at = model.atlasViewportPoint(m.startLocation)
                let p = pinch ?? Pinch(
                    zoom: model.atlasZoom, at: at,
                    point: model.atlasGraphPoint(at: at))
                pinch = p
                model.setAtlasZoom(p.zoom * m.magnification, at: p.at,
                                   point: p.point)
            }
            .onEnded { _ in pinch = nil })
    }

    /// The node opened out, once it is in the graph.
    private func openShown(_ g: AtlasLayout) -> String? {
        guard let open = model.atlasNodeOpen,
              g.graph.nodes.contains(where: { $0.opens(open) })
        else { return nil }
        return open
    }

    /// About how tall it is (its Custom panel: taller).
    private var panelHeight: CGFloat {
        model.atlasNodeTuneOpen ? 1100 : 720
    }

    /// The content with room for a generate node opened out beside its
    /// card, which may reach past the graph's edge.
    private func room(_ g: AtlasLayout, _ content: CGSize, _ inset: CGSize,
                      _ z: CGFloat) -> CGSize {
        guard let open = model.atlasNodeOpen,
              let i = g.graph.nodes.firstIndex(where: { $0.opens(open) })
        else { return content }
        let at = g.panelOrigin(i, g.frames, inset: inset, zoom: z)
        return CGSize(
            width: max(content.width, at.x + AtlasGenerateExpanded.wide + 40),
            height: max(content.height, at.y + panelHeight + 40))
    }

    /// The node opened out scrolled into sight: its right edge, then its
    /// left, then as much of its height as the view holds, from its top
    /// -- gliding there, as the panel unfolds.
    private func revealPanel() {
        guard let g = model.atlas, let open = model.atlasNodeOpen,
              let i = g.graph.nodes.firstIndex(where: { $0.opens(open) })
        else { return }
        let z = model.atlasZoom
        let v = model.atlasViewport
        let inset = g.inset(zoom: z, in: v)
        let at = g.panelOrigin(i, g.frames, inset: inset, zoom: z)
        let w = g.graph.nodes[i].generate == nil ? AtlasPlacementPanel.wide
            : model.atlasNodeTuneOpen ? AtlasGenerateExpanded.wide
            : AtlasGenerateExpanded.narrow
        let pad = model.atlasInsets
        let x0 = model.atlasVisible.minX + pad.width
        let y0 = model.atlasVisible.minY + pad.height
        var x = x0
        var y = y0
        if at.x + w + 24 > x0 + v.width { x = at.x + w + 24 - v.width }
        if at.x - 24 < x { x = max(0, at.x - 24) }
        let h = min(panelHeight, v.height - 48)
        if at.y + h > y0 + v.height { y = at.y + h - v.height + 24 }
        if at.y - 24 < y { y = max(0, at.y - 24) }
        guard x != x0 || y != y0 else { return }
        model.atlasGlide(to: CGPoint(x: x, y: y))
    }

    /// Scrolled past what the graph now holds: back within it, gliding.
    private func settleScroll(_ room: CGSize) {
        let pad = model.atlasInsets
        let v = model.atlasViewport
        let x0 = model.atlasVisible.minX + pad.width
        let y0 = model.atlasVisible.minY + pad.height
        let x = min(x0, max(0, room.width - v.width))
        let y = min(y0, max(0, room.height - v.height))
        guard x < x0 || y < y0 else { return }
        model.atlasGlide(to: CGPoint(x: x, y: y))
    }

}

/// The graph in its scroll view, drawn at the motion's PHASE
/// (AtlasMotion): its cards, edges, links' ⓧ and the node opened out at
/// one point of the way from the layout before to this one. Animatable:
/// the phase is animated a layout a step, and the body drawn again at
/// each frame of it -- what does not move, as it was.
/// (SwiftUI reads the phase on the main actor: @preconcurrency.)
private struct AtlasStage: View, @preconcurrency Animatable {
    @Bindable var model: AppModel
    let layout: AtlasLayout
    let motion: AtlasMotion
    var phase: Double
    let zoom: CGFloat
    /// What is in sight (the scroll view's, zoomed points), of the
    /// viewport.
    let visible: CGRect
    let viewport: CGSize
    let content: CGSize
    /// What the scroll view holds: the content, or more (a node opened
    /// out past it) -- how far a drag on the ground may scroll.
    let room: CGSize
    @State private var panel = PanelPlace()

    var animatableData: Double {
        get { phase }
        set { phase = newValue }
    }

    private struct Shown: Identifiable {
        let i: Int
        let id: String
    }

    /// A node being dragged: where the pointer has it.
    private func dragged(_ f: [CGRect], _ g: AtlasLayout,
                         _ z: CGFloat) -> [CGRect] {
        guard let d = model.atlasNodeDrag, let i = g.index[d.id] else {
            return f
        }
        var out = f
        out[i] = f[i].offsetBy(dx: d.offset.width / z,
                               dy: d.offset.height / z)
        return out
    }

    /// Where the node opened out was last drawn: it folds away there.
    private final class PanelPlace {
        var at: CGPoint = .zero
    }

    var body: some View {
        let g = layout
        let z = zoom
        let t = drawn()
        let frames = dragged(motion.frames(g, t), g, z)
        let moving = t < 1
        // Centred where it is smaller than the viewport: as its size goes.
        let inset = AtlasLayout.inset(motion.drawnSize(g.size, t), zoom: z,
                                      in: viewport)
        // In the graph's own points, with room to scroll into -- moving,
        // the graph as it was too: what leaves its bounds is drawn on its
        // way.
        let bounds = CGRect(origin: .zero, size: g.size).union(
            CGRect(origin: .zero, size: moving ? motion.size : .zero))
        let seen = CGRect(x: (visible.minX - inset.width) / z,
                          y: (visible.minY - inset.height) / z,
                          width: visible.width / z,
                          height: visible.height / z)
            .insetBy(dx: -240, dy: -240)
            .intersection(bounds)
        let shown = seen.isNull ? []
            : frames.indices.filter { frames[$0].intersects(seen) }
        let lit = model.atlasSelected.flatMap { g.index[$0] }
        let opened = openNode(g)
        let at = panelAt(g, frames, opened, inset)
        // Each card LAID OUT at the zoom, not scaled after: its type, its
        // lines and its picture drawn at the size they are seen (a scale
        // effect zoomed their bitmaps).
        ZStack(alignment: .topLeading) {
            // The ground, all the scroll view holds: a click lets go, a
            // drag moves the graph; a scroll over the graph as Settings
            // say.
            AtlasBackdrop(
                onClick: {
                    model.atlasSelected = nil
                    model.atlasNodeOpen = nil
                },
                onDrag: { [room] in model.atlasDrag(moved: $0, room: room) },
                onPan: { [room] dx, dy in
                    model.atlasPan(dx: dx, dy: dy, room: room)
                },
                onZoom: { f, p in
                    model.setAtlasZoom(model.atlasZoom * f,
                                       at: model.atlasViewportPoint(p))
                },
                menu: { [inset, z] p in
                    let at = CGPoint(x: (p.x - inset.width) / z,
                                     y: (p.y - inset.height) / z)
                    return AppModel.AtlasNewKind.allCases.map { k in
                        (k.menuTitle, k.symbol, {
                            model.atlasNew(k, at: at)
                        })
                    }
                })
                .frame(minWidth: content.width, maxWidth: .infinity,
                       minHeight: content.height, maxHeight: .infinity)
            if !seen.isNull {
                AtlasEdges(layout: g, frames: frames, rect: seen, zoom: z,
                           lit: lit, labels: z >= 0.6, places: places(g),
                           fade: moving ? fade(g, frames, t) : nil)
                    .frame(width: seen.width * z,
                           height: seen.height * z)
                    .offset(x: inset.width + seen.minX * z,
                            y: inset.height + seen.minY * z)
                    .allowsHitTesting(false)
            }
            // What the graph lost, fading where it was: a layer cut, a
            // node removed (an asset gone has nothing left to draw).
            if moving {
                ForEach(motion.goneNodes.filter {
                    motion.from[$0.id]?.intersects(seen) == true
                }, id: \.id) { n in
                    let f = motion.from[n.id] ?? .zero
                    node(n, zoom: z)
                        .frame(width: f.width * z, height: f.height * z)
                        .opacity(Double(1 - t))
                        .offset(x: inset.width + f.minX * z,
                                y: inset.height + f.minY * z)
                        .allowsHitTesting(false)
                }
            }
            // By the node's id: a graph read again keeps each card its own
            // (its picture, its hover) -- and moves it.
            ForEach(shown.map { Shown(i: $0, id: g.graph.nodes[$0].id) })
            { s in
                let f = frames[s.i]
                let fresh = moving && motion.isNew(s.id)
                node(g.graph.nodes[s.i], zoom: z)
                    .frame(width: f.width * z, height: f.height * z)
                    .scaleEffect(fresh ? 0.9 + 0.1 * t : 1)
                    .opacity(fresh ? Double(t) : 1)
                    .shadow(color: .black.opacity(
                                model.atlasNodeDrag?.id == s.id ? 0.25 : 0),
                            radius: 10, y: 4)
                    .offset(x: inset.width + f.minX * z,
                            y: inset.height + f.minY * z)
                    .zIndex(model.atlasNodeDrag?.id == s.id ? 5 : 0)
                    // DRAGGED, it moves: kept where it is let go -- or,
                    // an asset let go on a destination, placed on it.
                    .gesture(DragGesture(minimumDistance: 4,
                                         coordinateSpace: .named("atlas"))
                        .onChanged { v in
                            model.atlasNodeDrag = AtlasNodeDrag(
                                id: s.id, offset: v.translation)
                        }
                        .onEnded { [inset, z] v in
                            let p = CGPoint(
                                x: (v.location.x - inset.width) / z,
                                y: (v.location.y - inset.height) / z)
                            model.atlasNodeMoved(s.id, by: v.translation,
                                                 pointer: p)
                        })
            }
            // A link into a generate node not run: its ⓧ cuts it.
            ForEach(cuts(g, frames, seen: seen), id: \.id) { c in
                AtlasLinkCut(model: model, asset: c.asset, node: c.node,
                             scale: z)
                    .opacity(moving && motion.fresh.contains(c.edge)
                             ? Double(t) : 1)
                    .position(x: inset.width + c.at.x * z,
                              y: inset.height + c.at.y * z)
            }
            // A generate node opened out, at actual size beside its card,
            // over what lies there: unfolding from its top left as it
            // opens, folding back there as it shuts, moving with its card.
            ZStack(alignment: .topLeading) {
                if let o = opened {
                    Group {
                        if let gen = o.gen {
                            AtlasGenerateExpanded(model: model, gen: gen)
                        } else {
                            AtlasPlacementPanel(model: model,
                                                node: g.graph.nodes[o.i])
                        }
                    }
                    .transition(.scale(scale: 0.92, anchor: .topLeading)
                        .combined(with: .opacity))
                }
            }
            .animation(AppModel.motion, value: opened.map {
                g.graph.nodes[$0.i].id
            })
            .offset(x: at.x, y: at.y)
            .zIndex(10)
        }
        .coordinateSpace(.named("atlas"))
    }

    /// The motion's progress as drawn now, noted for the next one: a
    /// graph read again midway goes on from here (AppModel.showAtlas).
    private func drawn() -> CGFloat {
        model.atlasShownPhase = phase
        return motion.progress(phase)
    }

    @ViewBuilder
    private func node(_ n: AtlasNodeDTO, zoom z: CGFloat) -> some View {
        if n.isAsset {
            if let id = n.asset, let a = model.asset(id: id) {
                AtlasAssetNode(model: model, node: n, asset: a, scale: z)
            }
        } else if let gen = n.generate {
            AtlasGenerateNode(model: model, node: n, gen: gen, scale: z)
        } else {
            AtlasOpNode(model: model, node: n, scale: z)
        }
    }

    /// The generate node opened out, in this graph.
    /// The node opened out, in this graph: a generate node, or a
    /// placement node (its gen nil).
    private func openNode(_ g: AtlasLayout)
        -> (i: Int, gen: GenerateNodeDTO?)? {
        guard let open = model.atlasNodeOpen,
              let i = g.graph.nodes.firstIndex(where: { $0.opens(open) })
        else { return nil }
        return (i, g.graph.nodes[i].generate)
    }

    /// Where it is drawn: beside its card as drawn now -- and, shut,
    /// where it last was, folding away there.
    private func panelAt(_ g: AtlasLayout, _ frames: [CGRect],
                         _ o: (i: Int, gen: GenerateNodeDTO?)?,
                         _ inset: CGSize) -> CGPoint {
        guard let o else { return panel.at }
        let at = g.panelOrigin(o.i, frames, inset: inset, zoom: zoom)
        panel.at = at
        return at
    }

    /// The edges coming and going as it moves: those new fading in, those
    /// gone fading out between their ends as drawn now -- or as they were,
    /// for an end gone too.
    private func fade(_ g: AtlasLayout, _ frames: [CGRect],
                      _ t: CGFloat) -> AtlasEdges.Fade {
        func at(_ id: String) -> CGRect? {
            g.index[id].map { frames[$0] } ?? motion.from[id]
        }
        let ghosts = motion.gone.compactMap { e -> AtlasEdges.Ghost? in
            guard let a = at(e.from), let b = at(e.to) else { return nil }
            return AtlasEdges.Ghost(from: a, to: b, edge: e)
        }
        return AtlasEdges.Fade(t: t, fresh: motion.fresh, ghosts: ghosts)
    }

    /// A link into a generate node, named as its row's place: "Image 2"
    /// -- as the prompt's tags name what is there.
    private func places(_ g: AtlasLayout) -> [Int: String] {
        var out: [Int: String] = [:]
        for (k, e) in g.graph.edges.enumerated() {
            guard let i = e.index, k < g.ends.count,
                  let gen = g.graph.nodes[g.ends[k].1].generate,
                  let a = g.graph.nodes[g.ends[k].0].asset
                      .flatMap(model.asset(id:)),
                  let kind = AppModel.refKind(a.namedAs) else { continue }
            let n = gen.refs.prefix(i).filter {
                model.asset(id: $0).flatMap { AppModel.refKind($0.namedAs) }
                    == kind
            }.count + 1
            out[k] = "\(RefTagAttachment.kindName(kind)) \(n)"
        }
        return out
    }

    private struct Cut {
        let id: String
        let asset: String
        let node: String
        /// Its place in the graph's edges.
        let edge: Int
        let at: CGPoint
    }

    /// The links into generate nodes not run, in sight: each one's ⓧ, a
    /// third of the way along its curve (its role's words are further on).
    private func cuts(_ g: AtlasLayout, _ frames: [CGRect],
                      seen: CGRect) -> [Cut] {
        guard !seen.isNull else { return [] }
        var out: [Cut] = []
        for (k, e) in g.ends.enumerated() {
            let to = g.graph.nodes[e.1]
            guard to.type == "generate", let gen = to.generate,
                  gen.started == nil,
                  let asset = g.graph.nodes[e.0].asset else { continue }
            let a = frames[e.0]
            let b = frames[e.1]
            let p0 = CGPoint(x: a.maxX, y: a.midY)
            let p1 = CGPoint(x: b.minX, y: b.midY)
            let dx = max(36, (p1.x - p0.x) / 2)
            let at = AtlasEdges.point(0.35, p0,
                                      CGPoint(x: p0.x + dx, y: p0.y),
                                      CGPoint(x: p1.x - dx, y: p1.y), p1)
            guard seen.contains(at) else { continue }
            out.append(Cut(id: "\(k)-\(g.graph.edges[k].from)", asset: asset,
                           node: gen.id, edge: k, at: at))
        }
        return out
    }
}

/// The edges in sight: a curve from an output's right edge to an input's
/// left, lit with the node selected; a note dashed; an input's part
/// written by its end. Between the nodes as they are drawn -- moving,
/// on their way (AtlasMotion) -- the new ones fading in, those gone out.
struct AtlasEdges: View {
    let layout: AtlasLayout
    /// Each node's frame as drawn, by its place in the layout.
    let frames: [CGRect]
    /// In the graph's own points; drawn at `zoom`, as the cards are.
    let rect: CGRect
    let zoom: CGFloat
    let lit: Int?
    let labels: Bool
    /// Links into a generate node: their row's place ("Image 2").
    var places: [Int: String] = [:]
    /// While the graph moves: how far, the edges come with it, those gone.
    var fade: Fade?

    struct Fade {
        let t: CGFloat
        let fresh: Set<Int>
        let ghosts: [Ghost]
    }

    /// An edge gone, between its ends' frames as drawn.
    struct Ghost {
        let from: CGRect
        let to: CGRect
        let edge: AtlasEdgeDTO
    }

    var body: some View {
        Canvas { ctx, _ in
            ctx.translateBy(x: -rect.minX * zoom, y: -rect.minY * zoom)
            for (k, e) in layout.ends.enumerated() {
                let on = lit == e.0 || lit == e.1
                let alpha = fade.map { $0.fresh.contains(k) ? $0.t : 1 } ?? 1
                draw(&ctx, frames[e.0], frames[e.1], layout.graph.edges[k],
                     on: on, alpha: alpha,
                     label: places[k] ?? layout.graph.edges[k].role.map {
                         AppModel.atlasRole($0)
                     })
            }
            for g in fade?.ghosts ?? [] {
                draw(&ctx, g.from, g.to, g.edge, on: false,
                     alpha: 1 - (fade?.t ?? 1),
                     label: g.edge.role.map { AppModel.atlasRole($0) })
            }
        }
    }

    /// One edge from `a`'s right edge to `b`'s left, at `alpha`.
    private func draw(_ ctx: inout GraphicsContext, _ a: CGRect,
                      _ b: CGRect, _ edge: AtlasEdgeDTO, on: Bool,
                      alpha: CGFloat, label: String?) {
        let box = CGRect(x: min(a.maxX, b.minX), y: min(a.midY, b.midY),
                         width: abs(b.minX - a.maxX),
                         height: abs(b.midY - a.midY))
            .insetBy(dx: -40, dy: -40)
        guard alpha > 0, box.intersects(rect) else { return }
        let z = zoom
        var c = ctx
        c.opacity = Double(alpha)
        let p0 = CGPoint(x: a.maxX * z, y: a.midY * z)
        let p1 = CGPoint(x: b.minX * z, y: b.midY * z)
        let dx = max(36 * z, (p1.x - p0.x) / 2)
        let c1 = CGPoint(x: p0.x + dx, y: p0.y)
        let c2 = CGPoint(x: p1.x - dx, y: p1.y)
        var path = Path()
        path.move(to: p0)
        path.addCurve(to: p1, control1: c1, control2: c2)
        let placing = edge.kind == "layer" || edge.kind == "chain"
            || edge.kind == "into"
        let colour: Color = on ? .accentColor
            : placing ? Color.accentColor.opacity(0.45)
            : Color.secondary.opacity(0.55)
        let style = StrokeStyle(
            lineWidth: max(0.75, (on ? 2.5 : 1.5) * z),
            lineCap: .round,
            dash: edge.kind == "note" ? [4 * z, 4 * z] : [])
        c.stroke(path, with: .color(colour), style: style)
        // The ends: a dot where it leaves, where it arrives.
        let r = max(1.5, 3 * z)
        for p in [p0, p1] {
            c.fill(Path(ellipseIn: CGRect(x: p.x - r, y: p.y - r,
                                          width: 2 * r, height: 2 * r)),
                   with: .color(colour))
        }
        if labels, let label, !label.isEmpty {
            let t = Text(verbatim: label)
                .font(.system(size: 9.5 * z, weight: .medium))
                .foregroundStyle(on ? Color.accentColor : .secondary)
            // Along its own curve, before the end: inputs meeting at one
            // dot drew their words on one another.
            let at = Self.point(0.62, p0, c1, c2, p1)
            c.draw(t, at: CGPoint(x: at.x, y: at.y - 3 * z),
                   anchor: .bottom)
        }
    }

    /// The cubic's point at `t`.
    static func point(_ t: CGFloat, _ a: CGPoint, _ b: CGPoint,
                              _ c: CGPoint, _ d: CGPoint) -> CGPoint {
        let u = 1 - t
        let w = (u * u * u, 3 * u * u * t, 3 * u * t * t, t * t * t)
        return CGPoint(x: w.0 * a.x + w.1 * b.x + w.2 * c.x + w.3 * d.x,
                       y: w.0 * a.y + w.1 * b.y + w.2 * c.y + w.3 * d.y)
    }
}

// MARK: - An asset's card

struct AtlasAssetNode: View {
    @Bindable var model: AppModel
    let node: AtlasNodeDTO
    let asset: AssetDTO
    /// The atlas's zoom: every measure of the card times it -- laid out
    /// at the size seen, never a bitmap scaled.
    let scale: CGFloat
    @State private var hovering = false
    @State private var image: CGImage?
    @State private var targeted = false
    @State private var lastClick = Date.distantPast

    private var selected: Bool { model.atlasSelected == node.id }
    private var playing: Bool { model.atlasPlaying == asset.id }
    private var destination: String? { node.destination }
    private func u(_ v: CGFloat) -> CGFloat { v * scale }
    /// Its picture's pixels: twice as many past actual size.
    private var pixels: Int { scale > 1 ? 736 : 368 }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            preview
                .frame(height: u(104))
                .frame(maxWidth: .infinity)
                .clipped()
            caption
                .padding(.horizontal, u(8))
                .padding(.vertical, u(6))
        }
        .background(Color.valtzPanel)
        .clipShape(RoundedRectangle(cornerRadius: u(10), style: .continuous))
        // Found by the title bar's search: lit, the current one brighter.
        .background { model.atlasFound(node.id, corner: u(10)) }
        .overlay {
            RoundedRectangle(cornerRadius: u(10), style: .continuous)
                .strokeBorder(border, lineWidth: max(0.5, u(
                    selected || targeted ? 2.5
                        : destination != nil ? 1.5 : 1)))
        }
        .overlay(alignment: .topLeading) { badges.padding(u(6)) }
        .overlay(alignment: .topTrailing) {
            if hovering && !playing {
                Button { model.atlasExpanded = asset.id } label: {
                    Image(systemName: "arrow.up.left.and.arrow.down.right")
                        .font(.system(size: u(10), weight: .semibold))
                        .padding(u(5))
                        .background(.ultraThinMaterial, in: Circle())
                }
                .buttonStyle(.plain)
                .help("Open Large")
                .padding(u(6))
            }
        }
        .shadow(color: .black.opacity(selected ? 0.25 : 0.12),
                radius: u(selected ? 8 : 4), y: u(2))
        .contentShape(Rectangle())
        .onHover { hovering = $0 }
        .onTapGesture { click() }
        .contextMenu { menu }
        // (A drag MOVES it: AtlasStage; let go on a destination, it is
        // placed there.) A destination takes an asset dropped on it.
        .onDrop(of: destination != nil ? [UTType.text] : [],
                isTargeted: $targeted) { providers in
            drop(providers)
        }
        .help(Text(verbatim: asset.name))
        .task(id: "\(asset.id)-\(asset.modified)-\(asset.head)-\(pixels)") {
            await loadPicture()
        }
        // Past its right edge, where its links leave: the (+) of a
        // generation made from it, or linked to (AtlasGenerate).
        .overlay(alignment: .trailing) {
            AtlasPlus(model: model, asset: asset, scale: scale)
                .offset(x: u(AtlasPlus.band))
        }
    }

    private var border: Color {
        if selected || targeted { return .accentColor }
        if destination != nil { return Color.accentColor.opacity(0.6) }
        return Color(nsColor: .separatorColor)
    }

    // A click selects -- its edges lit -- two within the double-click
    // interval open it large (told by time: a double-click gesture beside
    // the single one holds every click back).
    private func click() {
        let now = Date()
        if now.timeIntervalSince(lastClick) < NSEvent.doubleClickInterval {
            model.atlasExpanded = asset.id
            lastClick = .distantPast
        } else {
            model.atlasSelected = node.id
            lastClick = now
        }
    }

    @ViewBuilder
    private var preview: some View {
        ZStack {
            if asset.kind == "text" {
                Color(nsColor: .textBackgroundColor)
                Text(verbatim: String(AppModel.tagsNamed(
                    asset.text ?? asset.name).prefix(240)))
                    .font(.custom("Georgia", size: u(11)))
                    .foregroundStyle(.primary)
                    .lineLimit(6)
                    .padding(u(8))
                    .frame(maxWidth: .infinity, maxHeight: .infinity,
                           alignment: .topLeading)
            } else {
                Color.black.opacity(asset.kind == "audio" ? 0.75 : 0.9)
                if playing, let p = model.atlasPlayer, asset.kind != "audio" {
                    AtlasPlayerView(player: p, controls: false)
                } else if let image {
                    Image(decorative: image, scale: 2)
                        .resizable()
                        .interpolation(.high)
                        .aspectRatio(contentMode: .fit)
                } else {
                    Image(systemName: Self.symbol(asset))
                        .font(.system(size: u(26)))
                        .foregroundStyle(.white.opacity(0.35))
                }
            }
            if playing && model.atlasPreparing {
                ProgressView().controlSize(.small)
            }
            if model.atlasPlayable(asset) && (hovering || playing)
                && !(playing && model.atlasPreparing) {
                Button {
                    if playing { model.atlasStop() }
                    else { model.atlasPlay(asset.id) }
                } label: {
                    Image(systemName: playing ? "stop.fill" : "play.fill")
                        .font(.system(size: u(13), weight: .semibold))
                        .foregroundStyle(.white)
                        .frame(width: u(32), height: u(32))
                        .background(.black.opacity(0.45), in: Circle())
                }
                .buttonStyle(.plain)
                .help(playing ? Text("Stop") : Text("Play Here"))
            }
        }
        .overlay(alignment: .bottom) {
            if playing, let p = model.atlasPlayer {
                AtlasProgress(player: p, height: max(1, u(2)))
            }
        }
    }

    private var caption: some View {
        VStack(alignment: .leading, spacing: u(2)) {
            HStack(spacing: u(5)) {
                Image(systemName: Self.symbol(asset))
                    .font(.system(size: u(10.5)))
                    .foregroundStyle(destination != nil ? Color.accentColor
                                     : .secondary)
                Text(verbatim: asset.name)
                    .font(.system(size: u(12), weight: .medium))
                    .lineLimit(1)
                    .truncationMode(.middle)
                Spacer(minLength: 0)
                if hovering && model.atlasRemovable(node) {
                    Button { model.atlasRemove(asset.id) } label: {
                        Image(systemName: "trash")
                            .font(.system(size: u(10.5)))
                    }
                    .buttonStyle(.borderless)
                    .help("Remove from Project: nothing is made from it, and nothing shows it")
                }
            }
            Text(verbatim: Self.subtitle(asset))
                .font(.system(size: u(10.5)))
                .foregroundStyle(.secondary)
                .lineLimit(1)
        }
    }

    @ViewBuilder
    private var badges: some View {
        HStack(spacing: u(4)) {
            if let d = destination {
                Text(Self.destinationName(d))
                    .badgeCapsule(Color.accentColor, scale: scale)
            }
            if node.project == true {
                Text("Project").badgeCapsule(.secondary, scale: scale)
            }
            if let t = model.task(of: asset.id) {
                Text(verbatim: t.badge).badgeCapsule(.orange, scale: scale)
            }
        }
    }

    @ViewBuilder
    private var menu: some View {
        Button("Open in Editor") { model.atlasOpenInEditor(asset.id) }
        Button("Open Large") { model.atlasExpanded = asset.id }
        if model.atlasPlayable(asset) {
            Button(playing ? "Stop" : "Play Here") {
                if playing { model.atlasStop() }
                else { model.atlasPlay(asset.id) }
            }
        }
        let onto = model.atlasDestinations(for: asset.id)
        if !onto.isEmpty {
            Menu("Place On") {
                ForEach(onto) { d in
                    Button(d.name) { model.atlasPlace(asset.id, onto: d.id) }
                }
            }
            .disabled(model.agentHolds)
        }
        Divider()
        Button("Remove from Project") { model.atlasRemove(asset.id) }
            .disabled(!model.atlasRemovable(node))
    }

    /// An asset dropped on a destination: on it, a new layer.
    private func drop(_ providers: [NSItemProvider]) -> Bool {
        guard destination != nil, let p = providers.first else {
            return false
        }
        let onto = asset.id
        _ = p.loadObject(ofClass: NSString.self) { s, _ in
            guard let s = s as? String else { return }
            Task { @MainActor in
                guard let id = AppModel.draggedAsset(s) else { return }
                model.atlasPlace(id, onto: onto)
            }
        }
        return true
    }

    private func loadPicture() async {
        guard let core = model.core, let project = model.projectId,
              asset.kind != "text" else { return }
        let px = pixels
        let key = "\(asset.id)-\(asset.modified)-\(asset.head)-\(px)"
        if let kept = model.atlasPictures[key] {
            image = kept
            return
        }
        // The one shown meanwhile stays until this one comes.
        let got: CGImage?
        if asset.kind == "audio", let url = asset.url {
            got = await AudioWaveform.image(url, width: px,
                                            height: px * 208 / 368)
        } else {
            let id = asset.id
            got = await Task.detached(priority: .utility) {
                core.thumbnail(project: project, asset: id, maxPixels: px)
                    .flatMap { AppModel.loadImage($0) }
            }.value
        }
        guard !Task.isCancelled, let got else { return }
        image = got
        model.keepAtlasPicture(key, got)
    }

    static func symbol(_ a: AssetDTO) -> String {
        if a.isComposition {
            return a.kind == "audio" ? "waveform.path"
                : a.isTimeline ? "film.stack" : "square.on.square"
        }
        if a.isMarkupAsset { return "pencil.and.scribble" }
        switch a.kind {
        case "video": return "film"
        case "audio": return "waveform"
        case "image": return "photo"
        case "text":
            return a.bound != nil ? "link"
                : a.isPrompt ? "text.quote"
                : a.isAgentTranscript ? "bubble.left.and.text.bubble.right"
                : (a.tags ?? []).contains("program") ? "curlybraces"
                : "doc.text"
        default: return "doc"
        }
    }

    static func destinationName(_ d: String) -> String {
        switch d {
        case "timeline": String(localized: "Timeline")
        case "still": String(localized: "Still")
        case "sound": String(localized: "Sound")
        default: d
        }
    }

    /// "Picture · 1024 × 768", "Clip · 5.2 s", "Timeline · 3 layers".
    /// What a text that is no prompt is.
    static func textKind(_ a: AssetDTO) -> String {
        let tags = a.tags ?? []
        if a.isAgentTranscript { return String(localized: "Agent Session") }
        if tags.contains("program") { return String(localized: "Program") }
        if tags.contains("tune") { return String(localized: "Tune") }
        switch a.op {
        case "transcribe-audio": return String(localized: "Transcript")
        case "summarize-video": return String(localized: "Video Summary")
        case "track-beats": return String(localized: "Beats")
        default: return String(localized: "Text")
        }
    }

    static func subtitle(_ a: AssetDTO) -> String {
        if a.isComposition {
            let count = (a.layers ?? []).filter { !$0.isEmpty }.count
            let n = String(count)
            let layers = count == 1 ? String(localized: "1 layer")
                : String(localized: "\(n) layers")
            if a.isPaged {
                let p = String(a.pageCount)
                return String(localized: "\(p) pages · \(layers)")
            }
            if a.isTimeline, let len = a.length, let r = a.compositionRate {
                let s = InspectorView.duration(Double(len) / r.fps)
                return "\(s) · \(layers)"
            }
            return layers
        }
        if a.isPrompt, let b = a.bound, !b.isEmpty {
            return b.count == 1
                ? String(localized: "Prompt · bound with 1 reference")
                : String(localized: "Prompt · bound with \(String(b.count)) references")
        }
        if a.isPrompt { return String(localized: "Prompt") }
        if a.isMarkupAsset { return String(localized: "Markup") }
        // Words that are no prompt: what they are, never a picture's
        // size (a transcript's info is no picture's).
        if a.kind == "text" { return textKind(a) }
        if a.kind == "refmod" { return String(localized: "RefMod") }
        guard let info = a.info else { return "" }
        switch a.kind {
        case "video":
            let s = InspectorView.duration(info.pictureSeconds ?? 0)
            let size = "\(info.frame.w) × \(info.frame.h)"
            return String(localized: "Clip · \(s) · \(size)")
        case "audio":
            let s = InspectorView.duration(info.seconds ?? 0)
            return String(localized: "Sound · \(s)")
        default:
            let size = "\(info.frame.w) × \(info.frame.h)"
            return String(localized: "Picture · \(size)")
        }
    }
}

extension AppModel {
    /// A card's picture kept as it scrolls out of sight and back -- a few
    /// thousand at most.
    func keepAtlasPicture(_ key: String, _ image: CGImage) {
        if atlasPictures.count > 3000 { atlasPictures.removeAll() }
        atlasPictures[key] = image
    }
}

private extension Text {
    func badgeCapsule(_ tint: Color, scale k: CGFloat) -> some View {
        font(.system(size: 9.5 * k, weight: .semibold))
            .foregroundStyle(.white)
            .padding(.horizontal, 6 * k)
            .padding(.vertical, 2 * k)
            .background(tint.opacity(0.85), in: Capsule())
    }
}

// MARK: - An op's card

struct AtlasOpNode: View {
    @Bindable var model: AppModel
    let node: AtlasNodeDTO
    /// The atlas's zoom, as an asset's card takes it.
    let scale: CGFloat
    @State private var hovering = false

    private func u(_ v: CGFloat) -> CGFloat { v * scale }

    private var selected: Bool { model.atlasSelected == node.id }
    private var isLayer: Bool { node.type == "layer" }
    private var composition: AssetDTO? { node.into.flatMap(model.asset(id:)) }
    private var layer: LayerDTO? {
        composition?.layers?.first { $0.id == node.layer }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: u(3)) {
            HStack(spacing: u(5)) {
                Image(systemName: symbol)
                    .font(.system(size: u(11)))
                    .foregroundStyle(isLayer ? Color.accentColor : .secondary)
                Text(verbatim: title)
                    .font(.system(size: u(11.5), weight: .semibold))
                    .lineLimit(1)
                Spacer(minLength: 0)
                if editable && (hovering || selected || opened) {
                    Button { toggleOpen() } label: {
                        Image(systemName: "timeline.selection")
                            .font(.system(size: u(10.5), weight: .semibold))
                    }
                    .buttonStyle(.borderless)
                    .help(opened ? "Close" : "Trim, speed and start: set here")
                }
                if isLayer && (hovering || selected) {
                    if removesStep {
                        Button { model.atlasRemoveStep(node) } label: {
                            Image(systemName: "scissors")
                                .font(.system(size: u(10.5), weight: .semibold))
                        }
                        .buttonStyle(.borderless)
                        .disabled(layer?.locked == true || model.agentHolds)
                        .help(removeStepTitle)
                    } else {
                        Button { model.atlasDisconnect(node) } label: {
                            Image(systemName: "scissors")
                                .font(.system(size: u(10.5), weight: .semibold))
                        }
                        .buttonStyle(.borderless)
                        .disabled(!model.atlasCanDisconnect(node))
                        .help(disconnectHelp)
                    }
                }
            }
            Text(verbatim: detail)
                .font(.system(size: u(10.5)))
                .foregroundStyle(.secondary)
                .lineLimit(isLayer ? 1 : 2)
            if isLayer { lookIcons }
        }
        .padding(.horizontal, u(8))
        .padding(.vertical, u(7))
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        .background(Color.valtzPanel.opacity(0.85),
                    in: RoundedRectangle(cornerRadius: u(8),
                                         style: .continuous))
        .background { model.atlasFound(node.id, corner: u(8)) }
        .overlay {
            RoundedRectangle(cornerRadius: u(8), style: .continuous)
                .strokeBorder(selected ? Color.accentColor
                              : Color(nsColor: .separatorColor),
                              style: StrokeStyle(
                                  lineWidth: max(0.5, u(selected ? 2 : 1)),
                                  dash: node.note == true
                                      ? [u(3), u(3)] : []))
        }
        .padding(.vertical, u(6))
        .contentShape(Rectangle())
        .onHover { hovering = $0 }
        .onTapGesture(count: 2) {
            if editable {
                toggleOpen()
            } else if isLayer {
                model.atlasOpenStep(node)
            }
        }
        .onTapGesture { model.atlasSelected = node.id }
        .contextMenu {
            if editable {
                Button(opened ? "Close Trim and Time" : "Trim and Time…") {
                    toggleOpen()
                }
            }
            if isLayer, let card = AppModel.atlasStepCard(node.step),
               node.step != "time" {
                Button("Edit in the \(card.title) Panel") {
                    model.atlasOpenStep(node)
                }
            }
            if isLayer, !model.atlasAddable(node).isEmpty {
                Menu("Add Adjustment") {
                    ForEach(model.atlasAddable(node), id: \.self) { s in
                        Button(AppModel.atlasStepCard(s)?.title ?? s) {
                            model.atlasOpenStep(node, as: s)
                        }
                    }
                }
            }
            if removesStep {
                Button(removeStepTitle) { model.atlasRemoveStep(node) }
                    .disabled(layer?.locked == true || model.agentHolds)
            }
            if isLayer {
                Button(disconnectTitle) { model.atlasDisconnect(node) }
                    .disabled(!model.atlasCanDisconnect(node))
                if let c = composition {
                    Button("Open \(c.name) in Editor") {
                        model.atlasOpenInEditor(c.id)
                    }
                }
            } else if let into = node.into {
                Button("Open Large") { model.atlasExpanded = into }
            }
        }
        .help(Text(verbatim: isLayer ? "\(title) — \(detail)" : detail))
    }

    /// A placement on a timeline: opened out, its trim, speed and start
    /// set beside it (AtlasPlacementPanel).
    private var editable: Bool { model.atlasPlacementEditable(node) }
    private var removesStep: Bool { model.atlasStepRemovable(node) }
    private var removeStepTitle: String {
        switch node.step {
        case "adjust", "look": String(localized: "Remove the Adjustment")
        case "color": String(localized: "Remove the Color Mix")
        case "grade": String(localized: "Remove the Color Grade")
        case "place": String(localized: "Remove the Crop and Placement")
        case "sound": String(localized: "Remove the Sound Changes")
        default: String(localized: "Remove")
        }
    }
    private var opened: Bool { model.atlasNodeOpen == node.id }

    private func toggleOpen() {
        model.atlasSelected = node.id
        model.atlasNodeOpen = opened ? nil : node.id
    }

    private var symbol: String {
        if isLayer {
            switch node.step {
            case "time": return "timeline.selection"
            case "adjust", "look": return "slider.horizontal.3"
            case "color": return "paintpalette"
            case "grade": return "circle.lefthalf.striped.horizontal"
            case "place": return "crop"
            case "sound": return "speaker.wave.2"
            default:
                return composition?.kind == "audio" ? "slider.vertical.3"
                    : "square.3.layers.3d.down.right"
            }
        }
        return AppModel.atlasOpSymbol(node.op ?? "")
    }

    /// A layer's: what it does to what it shows -- a timeline's or a
    /// still's look and place, a sound's level and time; a recipe's: its
    /// op.
    private var title: String {
        guard isLayer else { return AppModel.atlasOpTitle(node.op ?? "") }
        switch node.step {
        case "time":
            return composition?.kind == "audio"
                ? String(localized: "Trim + Time")
                : String(localized: "Trim + Place")
        case "adjust", "look": return String(localized: "Adjust")
        case "color": return String(localized: "Color Mixer")
        case "grade": return String(localized: "Color Grade")
        case "place": return String(localized: "Crop + Place")
        case "sound": return String(localized: "Sound")
        default:
            return composition?.kind == "audio"
                ? String(localized: "Sound + Time")
                : String(localized: "Adjust + Place")
        }
    }

    /// The layer and where it lies; a recipe's model, or a note's word.
    private var detail: String {
        if isLayer {
            var parts = [layer?.title ?? String(localized: "Layer")]
            // (its time the time step's, or a still's placing node's)
            let says = node.step == nil || node.step == "time"
                || (node.step == "place" && composition?.isTimeline != true)
            if says, let c = composition {
                let first = node.offset ?? 0
                let run = node.duration ?? 0
                if c.isPaged {
                    let a = String(first + 1)
                    let b = String(run > 0 ? first + run : c.pageCount)
                    parts.append(a == b ? String(localized: "Page \(a)")
                                 : String(localized: "Pages \(a)–\(b)"))
                } else if c.isTimeline, first > 0 || run > 0 {
                    let a = String(first)
                    parts.append(run > 0
                        ? String(localized: "Frames \(a)–\(String(first + run))")
                        : String(localized: "From frame \(a)"))
                }
            }
            return parts.joined(separator: " · ")
        }
        if node.note == true {
            return String(localized: "A flat copy, as it was drawn: its original may go")
        }
        if let m = node.model, !m.isEmpty { return model.modelName(m) }
        return ""
    }

    /// What the layer does, small: its look's parts, keyed, its mask, its
    /// state.
    private var lookIcons: some View {
        HStack(spacing: u(5)) {
            ForEach(node.look ?? [], id: \.self) { l in
                if let s = Self.lookSymbol(l) {
                    Image(systemName: s)
                        .font(.system(size: u(9.5)))
                        .foregroundStyle(.secondary)
                        .help(Self.lookName(l))
                }
            }
            if (node.look ?? []).isEmpty {
                Text("As it is")
                    .font(.system(size: u(9.5)))
                    .foregroundStyle(.tertiary)
            }
        }
    }

    private var disconnectTitle: String {
        let name = composition?.name ?? ""
        return String(localized: "Disconnect: Remove from \(name)")
    }

    private var disconnectHelp: String {
        if layer?.locked == true {
            return String(localized: "The layer is locked: unlock it to take it off")
        }
        if (composition?.layers ?? []).count <= 1 {
            let name = composition?.name ?? ""
            return String(localized: "Disconnect: Remove from \(name), an empty layer in its place")
        }
        return disconnectTitle
    }

    static func lookSymbol(_ l: String) -> String? {
        switch l {
        case "adjust": "slider.horizontal.3"
        case "mix": "paintpalette"
        case "grade": "circle.lefthalf.striped.horizontal"
        case "place": "crop"
        case "turn": "rotate.right"
        case "keyed": "diamond"
        case "speed": "gauge.with.dots.needle.67percent"
        case "sound": "speaker.wave.2"
        case "timed": "clock"
        case "mask": "circle.lefthalf.filled"
        case "hidden": "eye.slash"
        case "locked": "lock.fill"
        case "pinned": "pin.fill"
        default: nil
        }
    }

    static func lookName(_ l: String) -> String {
        switch l {
        case "adjust": String(localized: "Adjusted")
        case "mix": String(localized: "Its colors mixed")
        case "grade": String(localized: "Graded")
        case "place": String(localized: "Placed or cropped")
        case "turn": String(localized: "Turned")
        case "keyed": String(localized: "Keyed")
        case "speed": String(localized: "Its speed changed")
        case "sound": String(localized: "Its sound changed")
        case "timed": String(localized: "Timed: its marks or its start")
        case "mask": String(localized: "A mask of the layer beneath")
        case "hidden": String(localized: "Hidden")
        case "locked": String(localized: "Locked")
        case "pinned": String(localized: "Pinned to the version captured")
        default: l
        }
    }
}

// MARK: - Opened large

/// An asset opened large over the atlas: its picture; its clip or sound
/// played with the editor's controls (AtlasTransport: the scrubber, Loop,
/// the transport; a timeline as the core renders it); its words set as
/// the Prompt Editor sets them, Markdown drawn as it reads or as typed --
/// and what it was made from and what it goes into, each a click away.
struct AtlasExpanded: View {
    @Bindable var model: AppModel
    let asset: AssetDTO
    @State private var image: CGImage?
    @State private var drawing = false
    @State private var renaming = false
    @State private var newName = ""
    @FocusState private var naming: Bool
    @State private var control = AtlasTextControl()

    var body: some View {
        ZStack {
            Color.black.opacity(0.35)
                .ignoresSafeArea()
                .onTapGesture { close() }
            VStack(alignment: .leading, spacing: 12) {
                header
                if asset.kind == "text" {
                    AtlasPromptToolbar(model: model, control: control,
                                       text: asset.text ?? "",
                                       row: asset.bound ?? [],
                                       editable: editable)
                }
                content
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .background(asset.kind == "text"
                                ? Color(nsColor: .textBackgroundColor)
                                : Color.black,
                                in: RoundedRectangle(cornerRadius: 8))
                    .clipShape(RoundedRectangle(cornerRadius: 8))
                    // Set a little into the panel.
                    .atlasSunken()
                if let pb = model.atlasPlayback {
                    AtlasTransport(playback: pb)
                        .frame(maxWidth: .infinity)
                }
                links
            }
            .padding(16)
            .frame(maxWidth: 980, maxHeight: 760)
            // The panel's shadow its ground's alone: on the whole view it
            // fell from everything in it -- round the text, a glow.
            .background {
                RoundedRectangle(cornerRadius: 14, style: .continuous)
                    .fill(Color.valtzPanel)
                    .shadow(color: .black.opacity(0.3), radius: 24, y: 8)
            }
            .padding(36)
        }
        .task(id: "\(asset.id)-\(asset.modified)") { await load() }
        .onDisappear {
            model.atlasPlayback?.close()
            model.atlasPlayback = nil
        }
    }

    private var header: some View {
        HStack(spacing: 8) {
            Image(systemName: AtlasAssetNode.symbol(asset))
                .foregroundStyle(.secondary)
            VStack(alignment: .leading, spacing: 1) {
                // Its name, and a pencil right after it: renamed here.
                HStack(spacing: 6) {
                    if renaming {
                        TextField("Name", text: $newName)
                            .capsuleTextField()
                            .font(.title3.weight(.semibold))
                            .focused($naming)
                            .onSubmit { rename() }
                            .onExitCommand { renaming = false }
                            .onChange(of: naming) { _, now in
                                if !now && renaming { rename() }
                            }
                            .frame(maxWidth: 420)
                    } else {
                        Text(verbatim: asset.name)
                            .font(.title3.weight(.semibold))
                            .lineLimit(1)
                        InfoEditButton(help: "Rename") {
                            newName = asset.name
                            renaming = true
                            naming = true
                        }
                        .disabled(model.agentHolds)
                    }
                }
                Text(verbatim: AtlasAssetNode.subtitle(asset))
                    .font(.callout)
                    .foregroundStyle(.secondary)
            }
            Spacer()
            if asset.kind != "text" {
                Button("Open in Editor") { model.atlasOpenInEditor(asset.id) }
            }
            // A prompt is edited here; one that cannot be -- something
            // made from it, or made itself -- stays as it is, its copy
            // what is edited.
            if asset.isPrompt {
                AtlasCircleButton(
                    symbol: fixed ? "square.and.pencil"
                                  : "plus.square.on.square",
                    help: fixed
                        ? String(localized: "Duplicate to Edit: something was made from this prompt, or it was made, so it stays as it is -- a copy of it, its words to change")
                        : String(localized: "Duplicate: a copy of this prompt, its words and all")) {
                    duplicate()
                }
                .disabled(model.agentHolds)
            }
            AtlasCircleButton(symbol: "xmark",
                              help: String(localized: "Close")) { close() }
                .keyboardShortcut(.cancelAction)
        }
    }

    /// Its words typed in here: a prompt nothing was made from.
    private var editable: Bool { model.atlasPromptEditable(asset) }
    private var fixed: Bool { model.atlasPromptFixed(asset) }

    private func rename() {
        renaming = false
        let n = newName.trimmingCharacters(in: .whitespacesAndNewlines)
        if !n.isEmpty && n != asset.name {
            model.renameAsset(asset.id, n)
        }
    }

    @ViewBuilder
    private var content: some View {
        if asset.kind == "text" {
            AtlasTextView(asset: asset.id, text: asset.text ?? "",
                          markdown: model.promptMarkdown,
                          editable: editable, control: control) { words in
                model.atlasSetPromptText(asset.id, words)
            }
        } else if let pb = model.atlasPlayback, !pb.sound {
            AtlasPlayerView(player: pb.player, controls: false)
        } else if let image {
            Image(decorative: image, scale: 1)
                .resizable()
                .aspectRatio(contentMode: .fit)
        } else if drawing {
            ProgressView().controlSize(.small)
        } else {
            Image(systemName: AtlasAssetNode.symbol(asset))
                .font(.system(size: 40))
                .foregroundStyle(.white.opacity(0.3))
        }
    }

    /// What made it -- its op and inputs -- and what it goes into, each
    /// opened large in turn by a click.
    @ViewBuilder
    private var links: some View {
        let (from, op) = madeFrom
        let into = goesInto
        VStack(alignment: .leading, spacing: 6) {
            // A bound prompt: the references it carries, in order.
            if let b = asset.bound, !b.isEmpty, op != "bind-prompt" {
                HStack(spacing: 6) {
                    Text("Bound with")
                        .font(.callout.weight(.medium))
                        .foregroundStyle(.secondary)
                    chips(b)
                }
            }
            if !from.isEmpty || op != nil {
                HStack(spacing: 6) {
                    Text(op.map { AppModel.atlasOpTitle($0) }
                         ?? String(localized: "Made from"))
                        .font(.callout.weight(.medium))
                        .foregroundStyle(.secondary)
                    chips(from)
                }
            }
            if !into.isEmpty {
                HStack(spacing: 6) {
                    Text("Goes into")
                        .font(.callout.weight(.medium))
                        .foregroundStyle(.secondary)
                    chips(into)
                }
            }
        }
    }

    private func chips(_ ids: [String]) -> some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 6) {
                ForEach(ids, id: \.self) { id in
                    if let a = model.asset(id: id) {
                        Button {
                            model.atlasExpanded = id
                            if let n = model.atlas?.assetNode[id] {
                                model.atlasSelected =
                                    model.atlas?.graph.nodes[n].id
                            }
                        } label: {
                            Label(a.name, systemImage: AtlasAssetNode.symbol(a))
                                .lineLimit(1)
                        }
                        .buttonStyle(.bordered)
                        .controlSize(.small)
                    }
                }
            }
        }
    }

    /// The assets its op took, and the op (none: its layers').
    private var madeFrom: ([String], String?) {
        guard let g = model.atlas, let me = g.assetNode[asset.id] else {
            return ([], nil)
        }
        var op: String?
        var ids: [String] = []
        for e in g.ends where e.1 == me {
            let o = g.graph.nodes[e.0]
            if o.type == "op" { op = o.op }
            for f in g.ends where f.1 == e.0 {
                if let a = g.graph.nodes[f.0].asset, !ids.contains(a) {
                    ids.append(a)
                }
            }
        }
        return (ids, op)
    }

    /// What it is made into, or shown in.
    private var goesInto: [String] {
        guard let g = model.atlas, let me = g.assetNode[asset.id] else {
            return []
        }
        var ids: [String] = []
        for e in g.ends where e.0 == me {
            if let into = g.graph.nodes[e.1].into, !ids.contains(into) {
                ids.append(into)
            }
        }
        return ids
    }

    private func close() {
        model.atlasPlayback?.close()
        model.atlasPlayback = nil
        model.atlasExpanded = nil
    }

    /// A copy of the prompt, opened in its place.
    private func duplicate() {
        guard let core = model.core, let project = model.projectId else {
            return
        }
        let r = core.duplicatePrompt(project: project, asset: asset.id)
        guard r.ok, let id = r["asset"] as? String else {
            model.flash(r.message, level: .error)
            return
        }
        // Beside the one it copies, where that one was put.
        if let at = model.atlasPlaced[asset.id] {
            model.atlasPlaced[id] = CGPoint(x: at.x,
                                            y: at.y + 2 * AtlasLayout.slot)
            model.noteView(["atlasPlaced": model.atlasPlaced.mapValues {
                [Double($0.x), Double($0.y)]
            }])
        }
        model.reloadAssets()
        model.reloadAtlas(force: true) { m in
            m.atlasExpanded = id
            if let n = m.atlas?.assetNode[id] {
                m.atlasSelected = m.atlas?.graph.nodes[n].id
            }
        }
    }

    private func load() async {
        model.atlasPlayback?.close()
        model.atlasPlayback = nil
        image = nil
        guard let core = model.core, let project = model.projectId,
              asset.kind != "text" else { return }
        let id = asset.id
        model.atlasStop()
        if model.atlasPlayable(asset) {
            drawing = true
            let url: URL?
            if asset.isComposition {
                url = await Task.detached(priority: .userInitiated) {
                    core.renderedPath(project: project, asset: id)
                }.value
            } else {
                url = asset.url
            }
            drawing = false
            guard let url, !Task.isCancelled else { return }
            // In the editor's units: a clip's frames at its rate (a
            // timeline's own), a sound's milliseconds.
            let sound = asset.kind == "audio"
            let units: FrameRate = sound ? .milliseconds
                : asset.compositionRate ?? asset.info?.frameRate
                    ?? .fallback
            model.atlasPlayback = AtlasPlayback(url: url, units: units,
                                                sound: sound)
            // A sound shows its waveform where a clip shows its picture.
            if sound {
                image = await AudioWaveform.image(url, width: 1600,
                                                  height: 520)
            }
            return
        }
        drawing = true
        image = await Task.detached(priority: .userInitiated) {
            core.thumbnail(project: project, asset: id, maxPixels: 1600)
                .flatMap { AppModel.loadImage($0) }
        }.value
        drawing = false
    }
}

/// A text opened large: its words as the Prompt Editor sets them --
/// its type, its paragraphs' spacing -- and its Markdown drawn as it
/// reads, its markers hidden (PromptEditor.paintMarkdown), or as typed:
/// the editor's switch, MarkdownToggle. Read only; selectable.
struct AtlasTextView: NSViewRepresentable {
    /// Whose words: another asset's are put in whatever is typed.
    var asset: String = ""
    let text: String
    let markdown: Bool
    /// A prompt nothing was made from: typed in, its words kept as the
    /// typing pauses (`changed`) and as it is left.
    var editable = false
    /// What a toolbar acts on: this view, once made.
    var control: AtlasTextControl? = nil
    var changed: (String) -> Void = { _ in }

    @MainActor
    final class Coordinator: NSObject, NSTextViewDelegate {
        var asset: String?
        var text: String?
        var markdown: Bool?
        var changed: (String) -> Void = { _ in }
        var pending: Task<Void, Never>?
        /// What was typed and not yet kept.
        var typed: String?

        /// Its own tags being made badges: the change that makes them
        /// is not typing.
        var badging = false

        func textDidChange(_ n: Notification) {
            guard let tv = n.object as? NSTextView, !badging else { return }
            // Tags typed, pasted, put in by the toolbar or a template:
            // made badges, one undoable change.
            if !tv.hasMarkedText(),
               !AppModel.refTags(in: tv.string).isEmpty {
                badging = true
                AtlasTextView.badgeTags(tv, undoable: true)
                badging = false
            }
            typed = AtlasTextView.plain(tv.attributedString())
            restyle(tv)
            pending?.cancel()
            pending = Task { [weak self] in
                try? await Task.sleep(for: .milliseconds(600))
                if !Task.isCancelled { self?.keep() }
            }
        }

        func textDidEndEditing(_ n: Notification) { keep() }

        func textViewDidChangeSelection(_ n: Notification) {
            guard let tv = n.object as? NSTextView,
                  tv.window?.firstResponder === tv else { return }
            restyle(tv)
        }

        /// Its Markdown drawn as it reads, the markers shown where the
        /// caret is -- the Prompt Editor's way; not while an input method
        /// composes.
        func restyle(_ tv: NSTextView) {
            guard !tv.hasMarkedText() else { return }
            PromptEditor.styleParagraphs(tv)
            PromptEditor.paintMarkdown(tv, on: markdown ?? true,
                                       caret: tv.selectedRange())
        }

        func keep() {
            pending?.cancel()
            pending = nil
            guard let t = typed else { return }
            typed = nil
            text = t
            changed(t)
        }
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
            tv.isRichText = false
            tv.allowsUndo = true
            tv.textContainerInset = NSSize(width: 14, height: 14)
            tv.font = PromptEditor.font
            tv.delegate = context.coordinator
            control?.view = tv
            AtlasTextControl.shown = control
        }
        return sv
    }

    func updateNSView(_ sv: NSScrollView, context: Context) {
        let c = context.coordinator
        c.changed = changed
        guard let tv = sv.documentView as? NSTextView else { return }
        if let control, control.view !== tv { control.view = tv }
        if tv.isEditable != editable { tv.isEditable = editable }
        // Another asset: what was typed for the last one kept first.
        if c.asset != asset {
            c.keep()
            c.asset = asset
            c.text = nil
        }
        // Being typed in: the words come back as they were kept.
        if c.typed != nil, c.markdown == markdown { return }
        guard c.text != text || c.markdown != markdown else { return }
        c.text = text
        c.markdown = markdown
        if Self.plain(tv.attributedString()) != text {
            tv.string = text
            Self.badgeTags(tv, undoable: false)
        }
        PromptEditor.styleParagraphs(tv)
        // No caret: every marker hidden.
        let typing = editable && tv.window?.firstResponder === tv
        PromptEditor.paintMarkdown(
            tv, on: markdown,
            caret: typing ? tv.selectedRange()
                          : NSRange(location: NSNotFound, length: 0))
    }

    static func dismantleNSView(_ sv: NSScrollView,
                                coordinator: Coordinator) {
        coordinator.keep()
    }

    /// Its REFERENCE PLACEHOLDERS ("<valtz_ref_img_0>": the row's first
    /// picture) drawn as badges -- "Image 1", counted from 1 as a person
    /// counts, in grey: linked to no row here -- each an attachment
    /// standing for its tag (`plain` gives the tag back).
    static func badgeTags(_ tv: NSTextView, undoable: Bool) {
        guard let storage = tv.textStorage else { return }
        let found = AppModel.refTags(in: storage.string)
        guard !found.isEmpty else { return }
        var sel = tv.selectedRange()
        if !undoable { storage.beginEditing() }
        for t in found.reversed() {
            let attrs = t.range.location < storage.length
                ? storage.attributes(at: t.range.location, effectiveRange: nil)
                : [:]
            let piece = NSMutableAttributedString(attachment: RefTagAttachment(
                kind: t.kind, index: t.index,
                image: PromptTextView.refTagChip(
                    kind: t.kind, index: t.index, bound: false, thumb: nil,
                    tint: .systemGray)))
            piece.addAttributes(attrs.filter { $0.key != .attachment },
                                range: NSRange(location: 0, length: 1))
            if undoable {
                guard tv.shouldChangeText(in: t.range,
                                          replacementString: piece.string)
                else { continue }
            }
            storage.replaceCharacters(in: t.range, with: piece)
            if sel.location >= t.range.upperBound {
                sel.location -= t.range.length - 1
            }
        }
        if undoable {
            tv.didChangeText()
        } else {
            storage.endEditing()
        }
        tv.setSelectedRange(NSRange(
            location: min(sel.location, storage.length), length: 0))
    }

    /// The words as kept: each badge its tag again.
    static func plain(_ s: NSAttributedString) -> String {
        var out = ""
        let ns = s.string as NSString
        s.enumerateAttribute(.attachment,
                             in: NSRange(location: 0, length: s.length)) {
            value, range, _ in
            if let a = value as? RefTagAttachment {
                out += a.tag
            } else {
                out += ns.substring(with: range)
            }
        }
        return out
    }
}

/// The graph's GROUND (DESIGN §10a Atlas): behind the cards, as large as
/// what the scroll view holds. A click on it lets the selection and an
/// opened node go; a DRAG on it moves the graph -- the point pressed kept
/// under the pointer, the closed hand meanwhile -- whatever Settings ›
/// General › Pointing Device says. And a SCROLL anywhere over the graph
/// -- a card too, not a scroll view inside one -- goes as that setting
/// says (StageScroll): a zoom about the pointer here (`onZoom`, a point of
/// the scroll view from its top left); a pan the scroll view's own under
/// Trackpad, as it always was, and a mouse's ⌘-scroll here (`onPan`).
/// AppKit's: posted events reach it, and the scroll is seen before the
/// scroll view has it.
struct AtlasBackdrop: NSViewRepresentable {
    var onClick: () -> Void
    /// nil: a drag begins; then the pointer's way from the press.
    var onDrag: (CGSize?) -> Void
    /// StageScroll's pan: the graph moved by dx, dy points, y up.
    var onPan: (CGFloat, CGFloat) -> Void
    var onZoom: (CGFloat, CGPoint) -> Void
    /// A right-click's menu, at a point of what the scroll view holds
    /// from its top left: the items it offers (titles and actions).
    var menu: (CGPoint) -> [(String, String, () -> Void)] = { _ in [] }

    func makeNSView(context: Context) -> Ground { Ground() }

    func updateNSView(_ v: Ground, context: Context) {
        v.onClick = onClick
        v.onDrag = onDrag
        v.onPan = onPan
        v.onZoom = onZoom
        v.items = menu
    }

    final class Ground: NSView {
        var onClick: () -> Void = {}
        var onDrag: (CGSize?) -> Void = { _ in }
        var onPan: (CGFloat, CGFloat) -> Void = { _, _ in }
        var onZoom: (CGFloat, CGPoint) -> Void = { _, _ in }
        var items: (CGPoint) -> [(String, String, () -> Void)] = { _ in [] }
        private var monitor: Any?

        /// A right-click on the ground: what may be made there, where it
        /// was clicked.
        override func menu(for e: NSEvent) -> NSMenu? {
            let p = convert(e.locationInWindow, from: nil)
            let at = CGPoint(x: p.x, y: isFlipped ? p.y : bounds.height - p.y)
            let list = items(at)
            guard !list.isEmpty else { return nil }
            let m = NSMenu()
            for (title, symbol, act) in list {
                m.addItem(MenuAction.item(title, symbol: symbol, run: act))
            }
            return m
        }
        private var pressedAt: NSPoint?
        private var dragging = false

        /// The window need not be in front: the first press drags too.
        override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

        override func mouseDown(with e: NSEvent) {
            pressedAt = e.locationInWindow
            dragging = false
        }

        override func mouseDragged(with e: NSEvent) {
            guard let a = pressedAt else { return }
            let p = e.locationInWindow
            let moved = CGSize(width: p.x - a.x, height: a.y - p.y)
            if !dragging {
                // A hand's click wavers: a drag from 3 points.
                guard hypot(moved.width, moved.height) >= 3 else { return }
                dragging = true
                onDrag(nil)
            }
            NSCursor.closedHand.set()
            onDrag(moved)
        }

        override func mouseUp(with e: NSEvent) {
            defer {
                pressedAt = nil
                dragging = false
            }
            if dragging {
                NSCursor.arrow.set()
            } else if pressedAt != nil {
                onClick()
            }
        }

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            if window != nil {
                watchScrolls()
            } else if let monitor {
                NSEvent.removeMonitor(monitor)
                self.monitor = nil
            }
        }

        private func watchScrolls() {
            guard monitor == nil else { return }
            monitor = NSEvent.addLocalMonitorForEvents(
                matching: .scrollWheel, handler: { [weak self] e in
                    let taken = MainActor.assumeIsolated {
                        self?.take(e) ?? false
                    }
                    return taken ? nil : e
                })
        }

        /// A scroll over the graph -- the scroll view nearest what is
        /// under the pointer the graph's -- that zooms, or a mouse's that
        /// pans: done here, taken. A trackpad's pan is the scroll view's.
        private func take(_ e: NSEvent) -> Bool {
            guard let w = window, e.window === w,
                  !isHiddenOrHasHiddenAncestor,
                  let sv = enclosingScrollView,
                  let hit = w.contentView?.superview?
                      .hitTest(e.locationInWindow),
                  Self.scrollView(of: hit) === sv
            else { return false }
            let device = StageScroll.device
            switch StageScroll.of(e, device: device) {
            case .zoom(let f):
                let p = sv.convert(e.locationInWindow, from: nil)
                onZoom(f, CGPoint(
                    x: p.x, y: sv.isFlipped ? p.y : sv.bounds.height - p.y))
                return true
            case .pan(let dx, let dy) where device == .mouse:
                onPan(dx, dy)
                return true
            default:
                return false
            }
        }

        private static func scrollView(of v: NSView) -> NSScrollView? {
            var v: NSView? = v
            while let x = v {
                if let s = x as? NSScrollView { return s }
                v = x.superview
            }
            return nil
        }
    }
}

// MARK: - Players

/// A player's picture: AVKit's view, its controls inline (opened large)
/// or none (a card).
struct AtlasPlayerView: NSViewRepresentable {
    let player: AVPlayer
    let controls: Bool

    func makeNSView(context: Context) -> AVPlayerView {
        let v = AVPlayerView()
        v.controlsStyle = controls ? .inline : .none
        v.videoGravity = .resizeAspect
        v.player = player
        return v
    }

    func updateNSView(_ v: AVPlayerView, context: Context) {
        if v.player !== player { v.player = player }
    }
}

/// How far a card's player is, a line along its foot.
private struct AtlasProgress: View {
    let player: AVPlayer
    var height: CGFloat = 2

    var body: some View {
        TimelineView(.periodic(from: .now, by: 0.1)) { _ in
            GeometryReader { g in
                let d = player.currentItem?.duration.seconds ?? 0
                let t = player.currentTime().seconds
                let f = d.isFinite && d > 0 ? min(1, max(0, t / d)) : 0
                Rectangle()
                    .fill(Color.accentColor)
                    .frame(width: g.size.width * f, height: height)
                    .frame(maxHeight: .infinity, alignment: .bottom)
            }
        }
        .frame(height: height)
        .allowsHitTesting(false)
    }
}
