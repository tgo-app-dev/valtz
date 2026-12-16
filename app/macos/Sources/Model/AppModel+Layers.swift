import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: Layers, layer folders, finding a layer, a still's pages.

extension AppModel {
    // MARK: Layers

    /// The picture on the stage when it is one of the project's -- a
    /// result, or one put there -- rather than a picture to edit or a
    /// clip: what the Layers section works on.
    var stagePicture: AssetDTO? {
        guard !adjustsBase, stage.video == nil,
              stage.clip == nil, stageOriginal != nil,
              let id = stageAssetId else { return nil }
        return asset(id: id).flatMap { $0.kind == "image" ? $0 : nil }
    }

    /// The picture on the stage has a layer stack.
    var stageLayered: Bool { !(stagePicture?.layers ?? []).isEmpty }

    /// The picture on the stage is drawn by the core: it has a stack, or
    /// is shown on a canvas of its own size (Canvas Size).
    var stageComposed: Bool { stageLayered || stagePicture?.canvas != nil }

    /// What the Layers section works on: the picture on the stage, or
    /// the finished clip -- whose layers are pictures, clips and markup
    /// over it, each with its own keyed tracks.
    var stageStack: AssetDTO? {
        if let pic = stagePicture { return pic }
        guard clipOnStage, let c = currentClip,
              c.kind == "video" || c.isTimeline else {
            return nil
        }
        return c
    }

    /// The clip on the stage is drawn by the core: it has layers, a canvas
    /// of its own size or a timeline of its own length.
    var clipComposed: Bool {
        guard clipOnStage, let c = currentClip else { return false }
        return !(c.layers ?? []).isEmpty || c.canvas != nil
            || c.timeline != nil
    }

    /// The selected layer, if the stack has it; else the bottom one.
    var activeLayer: String {
        guard let s = stageStack else { return "" }
        let ids = stageLayerIds(s)
        if ids.contains(selectedLayer) {
            return selectedLayer
        }
        // Layer 0, or -- gone from the project's -- the bottom one.
        return ids.contains("") ? "" : s.layerStack.first?.id ?? ""
    }

    /// The ids of `s`'s layers, kept while the asset list is unchanged:
    /// asked of the stack itself, a timeline of 16 000 layers -- each row
    /// asking for the active layer -- went through it 16 000 times
    /// (2026-10-23).
    func stageLayerIds(_ s: AssetDTO) -> Set<String> {
        if let m = stageLayerIdsMemo, m.asset == s.id,
           m.revision == assetsRevision {
            return m.ids
        }
        let ids = Set(s.layerStack.map(\.id))
        stageLayerIdsMemo = (s.id, assetsRevision, ids)
        return ids
    }

    /// The stack on the stage keeps a frame of its own (the project's
    /// composition, core StackCanvas::framed): layer 0 lies on it as every
    /// layer does.
    var stageFramed: Bool { stageStack?.canvas?.framed == true }

    /// The layer is PLACED on the stack's frame by its crop -- every layer
    /// of the project's, any but the bottom one of a picture's own stack
    /// (whose crop is the frame).
    func isPlacedLayer(_ id: String) -> Bool { !id.isEmpty || stageFramed }

    /// The layer at the bottom of the stage's stack: nothing beneath it to
    /// mask.
    func isBottomLayer(_ id: String) -> Bool {
        stageStack?.layerStack.first?.id == id
    }

    var stageHasHiddenLayer: Bool {
        stagePicture?.layerStack.contains { !$0.visible } == true
    }

    /// No layer of the composition on the stage selected (deselectLayer).
    var layerNoneSelected: Bool {
        guard let d = layerDeselectedOn else { return false }
        return d == stageStack?.id
    }

    /// `id` is the layer selected -- not while none is.
    func isSelectedLayer(_ id: String) -> Bool {
        !layerNoneSelected && activeLayer == id
    }

    /// A layer of a timeline -- or of a still's pages -- can be let go.
    var canDeselectLayer: Bool {
        !layerNoneSelected && stageStack != nil
            && (clipOnStage || (pagedOnStage && timelineOpen))
    }

    /// ⌘D on a timeline: no layer selected, its panels' values kept --
    /// the stage no longer marked "before the clip" or "after" where the
    /// playhead is off it (DESIGN §10a Timeline).
    func deselectLayer() {
        guard canDeselectLayer, let s = stageStack else { return }
        if clipOnStage {
            persistClipTracks()
            persistTrim()
        } else {
            persistClipTracks()
        }
        layerDeselectedOn = s.id
        selectedLayers = []
    }

    /// ⌘D, Edit › Deselect: the markup's selection first, else the
    /// timeline's layer.
    var canDeselect: Bool { markupCanDeselect || canDeselectLayer }

    func deselect() {
        if markupCanDeselect {
            deselectMarkup()
        } else {
            deselectLayer()
        }
    }

    /// A layer chosen: the panels show and change its values -- on a
    /// clip, its tracks.
    func selectLayer(_ id: String) {
        layerDeselectedOn = nil
        // A snapshot run: how long a posted click took to get here.
        if AppDelegate.postedClickAt > 0 {
            print("snapshot: select-layer \(id.isEmpty ? "0" : id) after-click="
                  + "\(Int((CACurrentMediaTime() - AppDelegate.postedClickAt) * 1000))ms")
            AppDelegate.postedClickAt = 0
        }
        if pagedOnStage, let pic = stagePicture {
            // A still with pages: its tracks, keyed by page.
            persistClipTracks()
            selectedLayer = id
            selectedLayers = [id]
            loadClipTracks(pic, layer: activeLayer)
            bypassed = []
            mixBypassed = false
            gradeBypassed = false
            recomposite()
            return
        }
        if clipOnStage, let clip = stageStack {
            persistClipTracks()
            persistTrim()
            selectedLayer = id
            selectedLayers = [id]
            loadClipTracks(clip, layer: activeLayer)
            loadTrim(clip)
            bypassed = []
            mixBypassed = false
            gradeBypassed = false
            refreshStackPlan()
            return
        }
        guard let pic = stagePicture else { return }
        persistAdjustments()
        persistCrop()
        selectedLayer = id
        selectedLayers = [id]
        adjustments = pic.adjustments(layer: id)
        crop = pic.crop(layer: id)
        bypassed = []
        mixBypassed = false
        gradeBypassed = false
    }

    /// A clip layer's tracks into the panels: as recorded, or one key at
    /// the first frame.
    func loadClipTracks(_ clip: AssetDTO, layer: String) {
        clipTracksLayer = layer
        let a = clip.adjustKeys(layer: layer)
        clipAdjustKeys = a.isEmpty ? Keyframes(start: ImageAdjustments()) : a
        var cc = clip.cropKeys(layer: layer)
        if cc.place.isEmpty { cc.place = Keyframes(start: CropSpec()) }
        if cc.turn.isEmpty { cc.turn = Keyframes(start: Turn()) }
        if cc.edge.isEmpty { cc.edge = Keyframes(start: EdgeClip()) }
        clipCropKeys = cc
        refreshClipValues()
    }

    /// A new, empty layer, selected -- the next generation is made on
    /// it, the next mark drawn on it: ON TOP of the stack (the Layers
    /// section's and the timeline's +), or right above `above` (a row's
    /// Add Layer Above). The + put it above the selected layer -- layer 0
    /// unless another was chosen -- and on a timeline of clips and
    /// pictures a mark drawn on it lay under them all, out of sight.
    func addLayer(above: String? = nil) {
        guard let core, let projectId, let pic = stageStack else { return }
        persistAdjustments()
        persistCrop()
        if keyedStage { persistClipTracks() }
        let target = composedTarget(pic.id)
        let under = above ?? pic.layerStack.last?.id ?? activeLayer
        var extra: [String: Any] = ["above": under]
        // A still with pages: on the page shown, alone.
        if pagedOnStage { extra["page"] = stagePage }
        let r = core.layerOp(project: projectId, asset: target, "add",
                             extra: extra)
        guard r.ok, let id = r["layer"] as? String else {
            note("error", r.message)
            return
        }
        layersChanged()
        selectLayer(id)
    }

    /// Up (+1) or down (-1) the stack.
    func moveLayer(_ id: String, by: Int) {
        layerOp("move", id, ["by": by])
    }

    /// A layer DUPLICATED right above it -- a markup's drawing and
    /// objects copied (drawn on apart), anything else shown by both, its
    /// looks and time with it -- "Layer 2 Copy", selected.
    func duplicateLayer(_ id: String) {
        guard let core, let projectId, let pic = stageStack,
              let l = pic.layerStack.first(where: { $0.id == id }) else {
            return
        }
        // What the panels hold of it, recorded first: the copy takes it.
        flushPanels()
        commitSelection()
        let title = l.title
        let r = core.layerOp(project: projectId,
                             asset: composedTarget(pic.id), "duplicate",
                             layer: id,
                             extra: ["name": String(localized: "\(title) Copy")])
        guard r.ok, let made = r["layer"] as? String else {
            flash(r.message, level: .error)
            return
        }
        layersChanged()
        selectLayer(made)
    }

    func setLayerVisible(_ id: String, _ visible: Bool) {
        layerOp(visible ? "show" : "hide", id)
    }

    /// A layer LOCKED, or unlocked (DESIGN §6a): locked, nothing changes
    /// it -- its content, look, time, mask; nor is it removed -- until it
    /// is unlocked. A selection of its markup is let go.
    func setLayerLocked(_ id: String, _ locked: Bool) {
        if locked, markup.selectionLayer == id { deselectMarkup() }
        layerOp(locked ? "lock" : "unlock", id)
    }

    /// A layer made a TRACK SEPARATOR of the timeline's track view, or
    /// not (DESIGN §10a Timeline): a track of its own, never laid in the
    /// track below it. Only how the timeline shows the layers -- a locked
    /// layer takes it too.
    func setLayerSeparator(_ id: String, _ on: Bool) {
        layerOp("separator", id, ["on": on])
    }

    /// Several layers -- a track of the timeline's track view -- shown or
    /// hidden, locked or unlocked: one command.
    func setLayersVisible(_ ids: [String], _ visible: Bool) {
        layerOp(visible ? "show" : "hide", "", ["layers": ids])
    }

    func setLayersLocked(_ ids: [String], _ locked: Bool) {
        if locked, let s = markup.selectionLayer, ids.contains(s) {
            deselectMarkup()
        }
        layerOp(locked ? "lock" : "unlock", "", ["layers": ids])
    }

    func isLayerSeparator(_ id: String) -> Bool {
        stageStack?.layerStack.first { $0.id == id }?.trackSeparator
            ?? false
    }

    /// A layer of the stack on the stage, locked.
    func isLayerLocked(_ id: String) -> Bool {
        stageStack?.layerStack.first { $0.id == id }?.locked ?? false
    }

    func renameLayer(_ id: String, _ name: String) {
        layerOp("rename", id, ["name": name])
    }

    /// Any layer but the last of a picture's -- layer 0 too, with a layer
    /// above it (core Controller::remove_layer) -- and any but a clip's
    /// own. A composition's ONLY layer goes too, a blank taking its place
    /// (a timeline's last clip), unless it is blank already.
    func canRemoveLayer(_ id: String) -> Bool {
        guard let stack = stageStack,
              let layer = stack.layerStack.first(where: { $0.id == id }),
              !layer.locked else {
            return false
        }
        if stack.isComposition && stack.layerStack.count == 1 {
            return !layer.isEmpty
        }
        if stack.isComposition && (stageFramed || stack.kind == "audio") {
            return stack.layerStack.count > 1
        }
        if !id.isEmpty { return true }
        return stack.kind == "image" && stack.layerStack.count > 1
    }

    func removeLayer(_ id: String) {
        guard canRemoveLayer(id) else { return }
        // A picture's own layer 0 goes: the layer above takes its place --
        // and keeps the name it showed ("Layer 2"). (The project's goes as
        // any layer does.)
        if id.isEmpty, !stageFramed, let stack = stageStack?.layerStack,
           stack.count > 1, stack[1].name.isEmpty {
            renameLayer(stack[1].id, stack[1].title)
        }
        let only = stageStack?.layerStack.count == 1
        if selectedLayer == id { selectedLayer = "" }
        layerOp("remove", id)
        // The only layer gone: the blank in its place is the one selected.
        if only, let blank = stageStack?.layerStack.first {
            selectedLayer = blank.id
        }
        if keyedStage, let clip = stageStack {
            loadClipTracks(clip, layer: activeLayer)
            // The Trim and Audio panels the removed layer's no more: its
            // sound and marks were left there, to be written to no layer.
            if clipOnStage, trimLayer != activeLayer { loadTrim(clip) }
            return
        }
        if let pic = stagePicture {
            adjustments = pic.adjustments(layer: activeLayer)
            crop = pic.crop(layer: activeLayer)
        }
        // Back to a single picture: it is its own image again.
        if !stageComposed, let pic = stagePicture,
           let url = pic.url, let img = Self.loadImage(url) {
            stage.a = img
        }
    }

    func layerOp(_ op: String, _ id: String,
                         _ extra: [String: Any] = [:]) {
        guard let core, let projectId, let pic = stageStack else { return }
        guard !refusedForAgent() else { return }
        let r = core.layerOp(project: projectId,
                             asset: composedTarget(pic.id), op,
                             layer: id, extra: extra)
        if !r.ok { flash(r.message, level: .error) }
        layersChanged()
    }

    func layersChanged() {
        reloadAssets()
        // A source given to a blank can move it (a clip after what is
        // there, a still a second long).
        refreshTrim()
        deselectHiddenLayer()
        if clipOnStage { refreshStackPlan() } else { recomposite() }
    }

    // MARK: Layer folders (DESIGN §6a)

    /// The stack's folders.
    var stageLayerFolders: [LayerFolderDTO] { stageStack?.layerFolders ?? [] }

    func layerFolderName(_ id: String) -> String {
        stageLayerFolders.first { $0.id == id }?.name ?? ""
    }

    /// The selected layers -- several ⌘-clicked, else the one selected --
    /// in a new folder, where the topmost of them is.
    func groupSelectedLayers() {
        guard let core, let projectId, let stack = stageStack else { return }
        let ids = selectedLayers.count > 1 ? Array(selectedLayers)
                                           : [activeLayer]
        let n = String(stageLayerFolders.count + 1)
        let r = core.layerOp(project: projectId,
                             asset: composedTarget(stack.id), "group",
                             extra: ["layers": ids,
                                     "name": String(localized: "Folder \(n)")])
        if !r.ok { flash(r.message, level: .error) }
        layersChanged()
    }

    func ungroupLayers(_ folder: String) {
        layerOp("ungroup", "", ["folder": folder])
    }

    func renameLayerFolder(_ folder: String, _ name: String) {
        layerOp("folder-rename", "", ["folder": folder, "name": name])
    }

    /// Every layer of the folder shown or hidden.
    func setFolderVisible(_ folder: String, _ visible: Bool) {
        layerOp(visible ? "folder-show" : "folder-hide", "",
                ["folder": folder])
    }

    /// Layers moved to lie right above `above` (nil: at the bottom), in
    /// `folder` ("": in none) -- a drag in the Layers section or the
    /// timeline's headers.
    func placeLayers(_ ids: [String], above: String?, folder: String) {
        var extra: [String: Any] = ["layers": ids, "folder": folder]
        if let above { extra["above"] = above }
        layerOp("place", "", extra)
    }

    // MARK: Finding a layer

    /// The layers the Layers section's find lists, top first: those whose
    /// name, what they show or their folder's name has every word typed.
    var layerFindMatches: [LayerDTO] {
        let words = Self.filterWords(layerFind)
        return (stageStack?.layerStack ?? []).reversed().filter { l in
            Self.matches(words, in: [l.title, source(of: l)?.name,
                                     l.folder.map(layerFolderName)])
        }
    }

    /// A layer gone to from the find: its folder opened, it selected, the
    /// list scrolled to it.
    func goToLayer(_ id: String) {
        guard let l = stageStack?.layerStack.first(where: { $0.id == id })
        else { return }
        guard id == activeLayer || !refusedForColorTarget() else { return }
        if let f = l.folder, isFolderFolded(f) { toggleFolderFolded(f) }
        selectLayer(id)
        layerFindOpen = false
        layerScrollTarget = id
        layerScrollCount += 1
    }

    /// A filter's words: each found, in any case and with any accents, in
    /// one of a row's texts.
    nonisolated static func filterWords(_ text: String) -> [String] {
        text.split(whereSeparator: \.isWhitespace).map(String.init)
    }

    nonisolated static func matches(_ words: [String],
                                    in texts: [String?]) -> Bool {
        words.allSatisfy { w in
            texts.contains { $0?.localizedStandardContains(w) == true }
        }
    }

    /// A folder folded shut (its layers out of sight), or open.
    func isFolderFolded(_ folder: String) -> Bool {
        foldedLayerFolders.contains("\(stageStack?.id ?? "")/\(folder)")
    }

    func toggleFolderFolded(_ folder: String) {
        let k = "\(stageStack?.id ?? "")/\(folder)"
        withAnimation(Self.motion) {
            if foldedLayerFolders.contains(k) {
                foldedLayerFolders.remove(k)
            } else {
                foldedLayerFolders.insert(k)
            }
        }
    }

    /// The layer a drop carries: by its marker, or its file.
    func draggedLayer(text: String? = nil, url: URL? = nil) -> String? {
        if let t = text, t.hasPrefix(Self.layerPrefix) {
            return String(t.dropFirst(Self.layerPrefix.count))
        }
        if let url, let d = layerDrag, d.url == url { return d.id }
        return nil
    }

    /// A picture or a clip dropped on a layer: what it shows from now on
    /// -- imported first if need be.
    /// An asset of the list dropped on a layer's row: what it shows.
    func setLayerSource(_ id: String, asset: String) {
        guard let core, let projectId, let stack = stageStack,
              asset != stack.id else { return }
        let r = core.layerOp(project: projectId,
                             asset: composedTarget(stack.id), "source",
                             layer: id, extra: ["source": asset])
        if !r.ok { flash(r.message, level: .error) }
        layersChanged()
    }

    func setLayerSource(_ id: String, from url: URL) {
        guard let core, let projectId, let stack = stageStack else { return }
        importFiles([url])
        let stackId = composedTarget(stack.id)
        Task { @MainActor [weak self] in
            for _ in 0..<600 {
                guard let self else { return }
                if let a = self.asset(forFile: url) {
                    guard a.id != stackId else { return }
                    let r = core.layerOp(project: projectId, asset: stackId,
                                         "source", layer: id,
                                         extra: ["source": a.id])
                    if !r.ok { self.flash(r.message, level: .error) }
                    self.layersChanged()
                    return
                }
                try? await Task.sleep(for: .milliseconds(100))
            }
        }
    }

    // MARK: Pages (a still's; DESIGN §6a)

    /// The still on the stage has PAGES: it is drawn a page at a time, and
    /// its layers' looks are keyed by page as a clip's are by frame.
    var pagedOnStage: Bool { stagePicture?.isPaged == true }

    var stagePages: Int { stagePicture?.pageCount ?? 1 }

    /// A still's pages stepped under the stage, where a clip's transport
    /// is -- its page row and ← → -- while the timeline, which steps them
    /// otherwise, is not shown (editing or view only).
    var stagePagesShown: Bool {
        stageVisible && pagedOnStage && !clipOnStage && stagePages > 1
            && !timelineOpen && !promptImmersive
    }

    /// The panels KEY what they change: a clip's tracks at its frame, a
    /// still's with pages at its page.
    var keyedStage: Bool { clipOnStage || pagedOnStage }

    /// Where a key goes: the frame on screen -- or the page -- counted
    /// from the selected layer's own start, as its keys are.
    var keyFrame: Int {
        let at = clipOnStage ? videoFrame : stagePage
        guard let s = stageStack, s.isComposition else { return at }
        return at - s.time(of: activeLayer).offset
    }

    /// The stage at a page of the still (from 0): what the panels show
    /// and key there.
    func goToPage(_ n: Int) {
        guard pagedOnStage else { return }
        let to = min(max(0, n), stagePages - 1)
        guard to != stagePage else { return }
        guard !refusedForColorTarget() else { return }
        noteNavigation()
        persistClipTracks()
        stagePage = to
        refreshClipValues()
        recomposite()
    }

    /// A page after the one on the stage, which the stage then shows: what
    /// runs across it continues there (core Controller::add_page).
    func addPage() {
        guard let core, let projectId, let pic = stagePicture else { return }
        guard !refusedForColorTarget() else { return }
        flushPanels()
        let was = pic.isPaged
        let r = core.layerOp(project: projectId, asset: composedTarget(pic.id),
                             "page-add", extra: ["after": stagePage])
        guard r.ok, let made = r["page"] as? Int else {
            flash(r.message, level: .error)
            return
        }
        pagesChanged(to: made, was: was)
    }

    /// The page on the stage gone, with the layers only it had.
    func removePage() {
        guard let core, let projectId, let pic = stagePicture,
              pic.isPaged else { return }
        guard !refusedForColorTarget() else { return }
        flushPanels()
        let r = core.layerOp(project: projectId, asset: composedTarget(pic.id),
                             "page-remove", extra: ["page": stagePage])
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        pagesChanged(to: min(stagePage, stagePages - 2), was: true)
    }

    /// The stage at `page` after the pages changed: the panels' tracks
    /// read again (the core moved their keys with their pages) -- or, back
    /// to one page, its values.
    func pagesChanged(to page: Int, was: Bool) {
        reloadAssets()
        guard let pic = stagePicture else { return }
        stagePage = max(0, min(page, pic.pageCount - 1))
        if !pic.layerStack.contains(where: { $0.id == selectedLayer }) {
            selectedLayer = pic.layerStack.last?.id ?? ""
            selectedLayers = [selectedLayer]
        }
        if pic.isPaged {
            loadClipTracks(pic, layer: activeLayer)
        } else if was {
            adjustments = pic.adjustments(layer: activeLayer)
            crop = pic.crop(layer: activeLayer)
        }
        recomposite()
    }

    /// Is the layer on the page the stage shows?
    func isLayerOnPage(_ l: LayerDTO) -> Bool {
        guard let pic = stagePicture else { return true }
        return pic.isOnPage(l, stagePage)
    }

    /// The pages a layer is on, as its row says it: "Page 2", "Pages
    /// 2–4"; nil with no pages.
    func pageSpanText(_ l: LayerDTO) -> String? {
        guard let pic = stagePicture, pic.isPaged else { return nil }
        guard let span = pic.pageSpan(of: l) else {
            return String(localized: "On no page")
        }
        let a = String(span.lowerBound + 1), b = String(span.upperBound + 1)
        return span.count == 1 ? String(localized: "Page \(a)")
            : String(localized: "Pages \(a)–\(b)")
    }

    /// Which pages a layer is on, from the page on the stage.
    enum LayerPages { case thisPage, fromHere, every }

    func setLayerPages(_ id: String, _ which: LayerPages) {
        guard let core, let projectId, let pic = stagePicture,
              pic.isPaged else { return }
        persistClipTracks()
        let (first, count): (Int, Int) = switch which {
        case .thisPage: (stagePage, 1)
        case .fromHere: (stagePage, 0)
        case .every: (0, 0)
        }
        let r = core.layerOp(project: projectId, asset: composedTarget(pic.id),
                             "pages", layer: id,
                             extra: ["first": first, "count": count])
        if !r.ok { flash(r.message, level: .error) }
        layersChanged()
        if id == activeLayer, let p = stagePicture {
            loadClipTracks(p, layer: activeLayer)
        }
    }
}
