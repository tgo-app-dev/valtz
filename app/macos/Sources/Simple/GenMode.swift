import AVFoundation
import AppKit
import os
import SwiftUI

/// What the Gen screen does, in the system log (category "gen").
let genLog = Logger(subsystem: "com.tgous.valtz", category: "gen")

/// A BATCH's live preview (vpipe's generate-image batch): ONE mosaic of
/// every picture, row-major, `gap` pixels between `cell` tiles.
/// A SERIAL batch's previews come a picture at a time, each its own.
struct BatchPreview {
    var image: CGImage?
    var columns = 1
    var gap = 0
    var cellWidth = 0
    var cellHeight = 0
    var stopped: [Bool] = []
    /// A serial batch's: each picture's latest preview, by its place.
    var pictures: [Int: CGImage] = [:]

    init() {}

    mutating func take(mosaic image: CGImage, _ m: [String: Any]) {
        self.image = image
        columns = max(1, m["columns"] as? Int ?? 1)
        gap = m["gap"] as? Int ?? 0
        cellWidth = m["cell_width"] as? Int ?? 0
        cellHeight = m["cell_height"] as? Int ?? 0
        stopped = m["stopped"] as? [Bool] ?? []
    }

    /// Picture `i`'s tile; none while vpipe has drawn none, or stopped.
    func cell(_ i: Int) -> CGImage? {
        if let own = pictures[i] { return own }
        guard let image, cellWidth > 0, cellHeight > 0,
              !(i < stopped.count && stopped[i]) else { return nil }
        let x = (i % columns) * (cellWidth + gap)
        let y = (i / columns) * (cellHeight + gap)
        // A pixel or two in from its edges: no seam of the gap shows
        // round a tile of its own.
        let inset = min(2, cellWidth / 8, cellHeight / 8)
        return image.cropping(to: CGRect(x: x + inset, y: y + inset,
                                         width: cellWidth - 2 * inset,
                                         height: cellHeight - 2 * inset))
    }
}

/// Which of the Gen screen's two stacked panels lies in front.
enum GenShelf: String, Sendable {
    case tray, library
}

/// How a Gen panel's tiles are ordered (its sort menu).
struct GenSort: Equatable, Sendable {
    enum Key: String, CaseIterable, Identifiable, Sendable {
        case made, name, kind
        var id: String { rawValue }
        var label: String {
            switch self {
            case .made: String(localized: "Date Made")
            case .name: String(localized: "Name")
            case .kind: String(localized: "Kind")
            }
        }
    }
    var key: Key = .made
    /// Newest first, by default.
    var ascending = false

    func sorted(_ list: [AssetDTO]) -> [AssetDTO] {
        list.sorted { a, b in
            let before: Bool
            switch key {
            case .made:
                if a.created == b.created { return a.id < b.id }
                before = a.created < b.created
            case .name:
                let c = a.name.localizedStandardCompare(b.name)
                if c == .orderedSame { return a.created > b.created }
                before = c == .orderedAscending
            case .kind:
                if a.kind == b.kind { return a.created > b.created }
                before = a.kind < b.kind
            }
            return ascending ? before : !before
        }
    }
}

/// THE GEN SCREEN (DESIGN §10a Gen): the editor for making. The prompt box
/// and the generation card are the editor's own -- the same words, row,
/// card, memory and Custom -- with no other card and only what a
/// generation makes for a target. What it makes goes to the SCRATCH TRAY,
/// no part of the project until ACCEPTED (core accept_scratch: with its
/// prompt and its references); the ASSET LIBRARY behind the tray is the
/// project's media, read only. The stage takes several pictures, clips
/// and sounds at once, played in step; one picture may be marked up (a
/// copy), two compared.
extension AppModel {
    /// The navigation bar's Gen tab: the editor, made for making.
    func showGen() {
        guard !genMode || screen != .editor else { return }
        guard !refusedForColorTarget() else { return }
        let was = screen
        if was == .atlas { leaveAtlas() }
        if promptImmersive { exitImmersivePrompt() }
        setViewOnly(false)
        withAnimation(Self.motion) {
            screen = .editor
            genMode = true
            markupOpen = false
            // The generation card alone.
            if let p = openPanel, p != .generate { openPanel = nil }
            if !modalities.contains(modality) { setModality(.image) }
        }
        if was == .agent { leaveAgentScreen() }
        if timelineWanted { showTimeline(false) }
        // Room for the tray beside the editor's least.
        if let win = editorWindow, win.frame.width < windowMinWidth - 0.5 {
            var f = win.frame
            let room = win.screen?.visibleFrame ?? f
            f.size.width = min(windowMinWidth, room.width)
            f.origin.x = min(max(f.origin.x, room.minX),
                             room.maxX - f.size.width)
            win.setFrame(f, display: true, animate: win.isVisible)
        }
        genStage = genStage.filter { asset(id: $0) != nil }
        genSelection = []
        syncGenPlayback()
        reloadAssets()
    }

    /// Back to the editor (or another screen): a picture being marked up
    /// is kept as its copy first; the stage's players stop.
    func leaveGen() {
        guard genMode else { return }
        if genMarkupCopy != nil { endGenMarkup() }
        genPlayback.pause()
        withAnimation(Self.motion) {
            genMode = false
            genCompare = false
        }
    }

    // MARK: The panels

    /// The tray's tiles: each generation the Gen screen made -- being
    /// made, made, accepted -- and its multi-shot plans (DESIGN §4aa),
    /// until the tray is cleared.
    var trayItems: [AssetDTO] {
        traySort.sorted(assets.filter {
            $0.inTray && (["image", "video", "audio"].contains($0.kind)
                          || isSceneAsset($0) || isPlanAsset($0))
        })
    }

    /// The tray's PROMPTS: each its results were made with, newest first
    /// as the tray is sorted, and how many; an enhanced one with the
    /// words it was made from (DESIGN §10a Gen). Prompts Gen made that no
    /// result in the tray uses (scratch) after them; the words an
    /// enhanced prompt was made from not listed on their own.
    struct TrayPrompt: Identifiable {
        let prompt: AssetDTO
        let original: AssetDTO?
        let made: Int
        var id: String { prompt.id }
    }

    var trayPrompts: [TrayPrompt] {
        var order: [String] = []
        var made: [String: Int] = [:]
        for a in trayItems {
            guard let p = a.promptInput else { continue }
            if made[p] == nil { order.append(p) }
            made[p, default: 0] += 1
        }
        for a in assets.reversed() where a.isPrompt && a.isScratch
            && made[a.id] == nil {
            order.append(a.id)
            made[a.id] = 0
        }
        let list = order.compactMap { asset(id: $0) }.filter(\.isPrompt)
        let originals = Set(list.compactMap { promptUpstream(of: $0)?.id })
        return list.filter { !originals.contains($0.id) || made[$0.id]! > 0 }
            .map { TrayPrompt(prompt: $0, original: promptUpstream(of: $0),
                              made: made[$0.id] ?? 0) }
    }

    /// The library's: the project's own pictures, clips and sounds as
    /// Edit's Assets lists them -- timelines, stills and the project's
    /// composition (pinned first) among them, a task's asset while it is
    /// made -- what was accepted from the tray too, multi-shot plans to
    /// open again; no prompt or markup.
    /// (It left out every composition and what had no version yet: a
    /// project worked in Edit showed fewer here, the timelines its clips
    /// were continued on missing.)
    var libraryItems: [AssetDTO] {
        let media = assets.filter {
            !$0.isHidden && (["image", "video", "audio"].contains($0.kind)
                             || isSceneAsset($0) || isPlanAsset($0))
                && ($0.head > 0 || $0.isComposition
                    || task(of: $0.id) != nil)
        }
        let pinned = media.filter { $0.op == "project" || $0.isProject }
        let rest = media.filter { $0.op != "project" && !$0.isProject }
        return pinned + librarySort.sorted(rest)
    }

    /// The task making a tray tile, while it is made -- a batch's any of
    /// its pictures.
    func genTask(of id: String) -> TaskDTO? {
        tasks.first { $0.asset == id || ($0.assets ?? []).contains(id) }
    }

    // MARK: Batches

    /// Start's menu offers a BATCH: on the Gen screen, for a picture.
    var offersBatch: Bool { genMode && activeModality == .image }

    func setBatchCount(_ n: Int) {
        batchCount = min(9, max(1, n))
    }

    /// The batch's seeds: each at the next ("increment"), or each drawn
    /// anew ("random"); its mode: together ("parallel") or one after
    /// another ("serial").
    func setBatchSeeds(_ s: String) {
        batchSeeds = s == "random" ? "random" : "increment"
    }

    func setBatchMode(_ s: String) {
        batchMode = s == "serial" ? "serial" : "parallel"
    }

    /// Start's menu's Start On: the batch's pictures there (one, as any
    /// Start, where the count is 1).
    func startBatch(on d: StartDestination) {
        startBatch = batchCount
        defer { startBatch = 1 }
        start(on: d)
    }

    /// Where a picture of a running batch is: its job and its place.
    func batchPlace(of id: String) -> (job: String, index: Int)? {
        guard let t = tasks.first(where: {
            ($0.assets ?? []).count > 1 && ($0.assets ?? []).contains(id)
        }), let i = t.assets?.firstIndex(of: id) else { return nil }
        return (t.job, i)
    }

    /// Its tile of the batch's live mosaic, as vpipe laid it out.
    func batchCell(of id: String) -> CGImage? {
        guard let at = batchPlace(of: id),
              let p = batchPreviews[at.job] else { return nil }
        return p.cell(at.index)
    }

    /// A picture of a running batch stopped: made no further, its asset
    /// gone as the batch ends; the rest go on.
    func stopBatchPicture(_ id: String) {
        guard let core, let projectId, let at = batchPlace(of: id) else {
            return
        }
        let r = core.assetOp(project: projectId, "stop-batch",
                             ["job": at.job, "images": [at.index]])
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        if ((r["stopped"] as? [Int]) ?? []).contains(at.index) {
            withAnimation(Self.motion) {
                batchStopped.insert(id)
                genStage.removeAll { $0 == id }
            }
        } else {
            flash(String(localized: "That picture is already made"),
                  level: .info)
        }
    }

    func setGenShelf(_ s: GenShelf) {
        guard s != genShelf else { return }
        genSelection = []
        withAnimation(.spring(response: 0.42, dampingFraction: 0.86)) {
            genShelf = s
        }
    }

    // MARK: Picking tiles

    /// A click on a tile of `list` (the panel in front, in its order):
    /// alone it picks that one; ⌘ adds it or takes it out; ⇧ picks from
    /// the last one picked to it. A double-click sends it to the stage.
    func clickGenTile(_ id: String, in list: [AssetDTO],
                      flags given: NSEvent.ModifierFlags? = nil,
                      clicks: Int? = nil) {
        let e = NSApp.currentEvent
        let flags = given ?? e?.modifierFlags ?? []
        if (clicks ?? e?.clickCount ?? 1) >= 2 && !flags.contains(.command)
            && !flags.contains(.shift) {
            genSelection = [id]
            // A plan in the tray: its planner (DESIGN §4aa).
            if let a = asset(id: id), isPlanAsset(a) {
                openPlan(id)
                return
            }
            sendToGenStage(id)
            return
        }
        if flags.contains(.command) {
            if genSelection.contains(id) {
                genSelection.remove(id)
            } else {
                genSelection.insert(id)
            }
            genSelectionAnchor = id
        } else if flags.contains(.shift), let from = genSelectionAnchor,
                  let a = list.firstIndex(where: { $0.id == from }),
                  let b = list.firstIndex(where: { $0.id == id }) {
            genSelection.formUnion(list[min(a, b)...max(a, b)].map(\.id))
        } else {
            genSelection = [id]
            genSelectionAnchor = id
        }
    }

    /// What a drag from a tile carries: the tiles picked, in the panel's
    /// order, when it is one of them; else it alone.
    func genDragIds(from id: String, in list: [AssetDTO]) -> [String] {
        guard genSelection.contains(id), genSelection.count > 1 else {
            return [id]
        }
        return list.map(\.id).filter { genSelection.contains($0) }
    }

    // MARK: The mode a project opens in

    /// The window's mode, as a project keeps it (its view state's
    /// "mode"): Gen, Edit, View, Atlas -- none on another screen.
    var projectMode: String? {
        switch screen {
        case .atlas: return "atlas"
        case .editor: return genMode ? "gen" : viewOnly ? "view" : "edit"
        default: return nil
        }
    }

    /// Kept with the project as its window's size is (a Save; a clean
    /// project as it goes).
    func noteProjectMode() {
        guard let m = projectMode else { return }
        noteView(["mode": m])
    }

    /// A project opened: in the mode it was left in -- Edit where it
    /// says none.
    func restoreProjectMode() {
        guard let core, let projectId else { return }
        let mode = (core.viewState(projectId)["view"] as? [String: Any])?[
            "mode"] as? String
        switch mode {
        case "gen": showGen()
        case "view": showViewOnly()
        case "atlas": show(.atlas)
        default: show(.editor)
        }
    }

    /// Accepted into the library: it, its prompt and what it was made
    /// from, the project's from now on. It stays in the tray, checked.
    func acceptScratch(_ id: String) {
        guard let core, let projectId else { return }
        let r = core.assetOp(project: projectId, "accept-scratch",
                             ["asset": id])
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        reloadAssets()
        // The plan open, or the one a timeline just accepted was made by.
        planner.reload()
        if let a = asset(id: id) {
            flash(String(localized: "“\(a.name)” is in the Asset Library"))
        }
    }

    /// One tray item dropped (its tile's trash): a scratch result
    /// removed -- refused, said, while something is made from it -- an
    /// accepted one only taken out of the tray.
    func dropScratch(_ id: String) {
        guard let core, let projectId else { return }
        let r = core.assetOp(project: projectId, "drop-scratch",
                             ["asset": id])
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        if genSelection.contains(id) { genSelection.remove(id) }
        afterTrayDrop { $0 == id }
    }

    /// The tray emptied: what was not accepted is removed, the accepted
    /// leave it -- they stay in the library.
    func clearScratchTray() {
        guard let core, let projectId else { return }
        let gone = Set(trayItems.filter(\.isScratch).map(\.id))
        let r = core.assetOp(project: projectId, "clear-scratch")
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        afterTrayDrop { gone.contains($0) }
    }

    /// What a tray item removed leaves: the list read first, plainly --
    /// then what went off the stage, animated. The other way round, under
    /// the stage's animation while a clip or a sound played there, the
    /// tray kept the tiles and its count until the playback stopped
    /// (2026-12-11).
    private func afterTrayDrop(_ gone: (String) -> Bool) {
        reloadAssets()
        planner.forgetIfGone()
        if genStage.contains(where: gone) {
            withAnimation(Self.motion) { genStage.removeAll(where: gone) }
        }
        syncGenPlayback()
    }

    // MARK: The stage

    /// The editor's stage slot holds the Gen stage while it has something
    /// to show; empty, the editor's mark stands in its place -- the
    /// composer under it, as in the editor (DESIGN §10a Gen) -- and takes
    /// the tiles dragged there.
    var genStageShown: Bool {
        genPlanPreviewing || !genStage.isEmpty
            || !runningBatchAssets.isEmpty
    }

    /// The planner's take on Gen's stage, in place of its items: Gen, the
    /// Prompt Editor open on the planner, a take previewed.
    var genPlanPreviewing: Bool {
        genMode && promptImmersive && isPlanner
            && genPlanTake.flatMap { asset(id: $0) } != nil
    }

    /// A take previewed on Gen's stage (nil: none), its players made.
    func showGenPlanTake(_ id: String?) {
        guard genPlanTake != id else { return }
        genPlanTake = id
        syncGenPlayback()
    }

    /// A BATCH being made for the tray: its pictures, while the stage
    /// holds nothing (each in its own tile, not vpipe's one mosaic).
    var runningBatchAssets: [AssetDTO] {
        guard let t = tasks.first(where: {
            $0.state == "running" && ($0.assets ?? []).count > 1
                && asset(id: $0.asset)?.inTray == true
        }) else { return [] }
        return (t.assets ?? []).compactMap { asset(id: $0) }
            .filter { !batchStopped.contains($0.id) }
    }

    /// The stage slot shows a stage: the Gen stage's, or the editor's --
    /// on Gen too while its full editor previews a reference.
    var editorStageShown: Bool {
        genMode ? genStageShown || genReferencePreview : stageVisible
    }

    /// Gen's full editor previewing a reference (a click on the row): its
    /// column shows the editor's stage, which holds it, in Gen's stage's
    /// place until the reference is let go -- Gen's items untouched.
    var genReferencePreview: Bool {
        genMode && promptImmersive && focusedReference != nil
            && stageVisible
    }

    /// What the Gen stage shows, as the assets they are.
    var genStageAssets: [AssetDTO] {
        if genPlanPreviewing, let t = genPlanTake.flatMap({ asset(id: $0) }) {
            return [t]
        }
        return genStage.compactMap { asset(id: $0) }
    }

    /// Tiles sent to the stage together -- a drag of several, a drop.
    func sendToGenStage(_ ids: [String]) {
        for id in ids where asset(id: id).map({
            ["image", "video", "audio", "scene", "mesh", "gaussians"]
                .contains($0.kind)
        }) == true {
            sendToGenStage(id)
        }
    }

    /// A tile sent to the stage, after what is there -- already there,
    /// said so.
    func sendToGenStage(_ id: String) {
        genLog.info("send to stage \(id, privacy: .public) on=\(self.genStage.contains(id))")
        guard !genStage.contains(id) else {
            flash(String(localized: "Already on the stage"), level: .info)
            return
        }
        if genMarkupCopy != nil { endGenMarkup() }
        withAnimation(Self.motion) {
            genStage.append(id)
            if !canGenCompare { genCompare = false }
        }
        syncGenPlayback()
    }

    func removeFromGenStage(_ id: String) {
        // The planner's take previewed there: put away, the stage's own
        // items back.
        if id == genPlanTake, genPlanPreviewing {
            showGenPlanTake(nil)
            return
        }
        if genMarkupSource == id { endGenMarkup() }
        withAnimation(Self.motion) {
            genStage.removeAll { $0 == id }
            if !canGenCompare { genCompare = false }
        }
        syncGenPlayback()
    }

    /// The title bar's Clear: the stage empty.
    func clearGenStage() {
        if genMarkupCopy != nil { endGenMarkup() }
        withAnimation(Self.motion) {
            genStage = []
            genCompare = false
        }
        syncGenPlayback()
    }

    /// A tile sent to the prompt's row: a reference -- a scratch one's
    /// chain accepted with what is made from it in the project.
    func sendToGenRow(_ id: String) {
        if addAssetReferences([id]).isEmpty {
            flash(String(localized: "Already in the prompt's row"),
                  level: .info)
        }
    }

    // MARK: The stage's picture into the prompt

    /// The one finished picture alone on the stage: what Edit Image, Use
    /// as Reference -- and, for a clip, Use as the Beginning / the End --
    /// put into the prompt's row (the row under the stage).
    var genStagePicture: AssetDTO? {
        guard let a = genToolAsset, a.kind == "image" else { return nil }
        return a
    }

    /// The model `id` chosen in the field, where it is here; else said,
    /// the choice left as it was.
    @discardableResult
    private func chooseGenModel(_ id: String) -> Bool {
        guard modelOptions(for: activeModality)
            .contains(where: { $0.model == id }) else {
            flash(String(localized: "\(modelName(id)) is not downloaded: get it in Settings › Capabilities"),
                  level: .warning)
            return false
        }
        if modelChoice != id { modelChoice = id }
        return true
    }

    private func catalogCaps(_ id: String) -> [String] {
        catalog.first { $0.id == id }?.capabilities ?? []
    }

    /// Edit Image (an image prompt): the picture on the stage the one
    /// EDITED -- the row's base, in place of the one there was. A model
    /// chosen that makes pictures only gives way to Auto's editor.
    func genEditImage() {
        guard let a = genStagePicture, activeModality == .image else {
            return
        }
        if !modelChoice.isEmpty,
           !catalogCaps(modelChoice).contains("image-edit") {
            let editor = autoPick("edit", .image)
            if editor.isEmpty {
                flash(String(localized: "No model here edits pictures: get one in Settings › Capabilities"),
                      level: .warning)
            } else {
                chooseGenModel(editor)
            }
        }
        guard let id = addAssetReferences([a.id]).first else { return }
        // The one edited before: replaced.
        for old in promptAttachments where old.isBase && old.id != id {
            removeReference(old.id)
        }
        if promptAttachments.first(where: { $0.id == id })?.isBase != true {
            toggleBase(id)
        }
        promptChanged()
    }

    /// Character Reference: offered while the box makes pictures and the
    /// stage holds only pictures, two or more, each made.
    var genOffersCharacterSheet: Bool {
        let a = genStageAssets
        return genZoomRoutes && activeModality == .image && !genCompare
            && a.count >= 2
            && a.allSatisfy { $0.kind == "image" && $0.head > 0 }
    }

    /// Character Reference: the box emptied, every picture on the stage
    /// put in the row as a reference, and words asking for a character
    /// reference sheet of the one they show -- re-rendered heads and
    /// full figures from the front, at 45 and at 90 degrees. The size,
    /// model and settings are left as they are: the person looks it over
    /// and presses Start.
    func genCharacterSheet() {
        guard genOffersCharacterSheet else { return }
        let pictures = genStageAssets.map(\.id)
        clearPrompt()
        let added = addAssetReferences(pictures)
        guard !added.isEmpty else { return }
        setPrompt(Self.characterSheetPrompt(pictures: added.count))
    }

    /// The words of a character reference sheet drawn from `pictures`
    /// references, named by their places in the row. In English: what
    /// the models read best.
    static func characterSheetPrompt(pictures n: Int) -> String {
        let tags = (0..<n).map { "<valtz_ref_img_\($0)>" }
        let named = tags.count == 1 ? tags[0]
            : tags.dropLast().joined(separator: ", ") + " and "
                + tags.last!
        return """
        Create a character reference sheet of the character shown in \
        \(named). Keep the same person throughout: face, hair, build, \
        skin, clothing, accessories and colours exactly as in the \
        references, combining what each of them shows.

        Re-render the character in new, clean views, not copies of the \
        references, laid out in two rows on a plain light grey background \
        with even, neutral studio lighting:

        Top row, head and shoulders:
        1. Straight-on frontal view, facing the camera.
        2. Three-quarter view, the head turned 45 degrees.
        3. Side profile, the head turned 90 degrees.

        Bottom row, full body, standing in a relaxed neutral pose, head to \
        feet in frame:
        4. Straight-on frontal view.
        5. Three-quarter view, the body turned 45 degrees.
        6. Side profile, the body turned 90 degrees.

        Every view at the same scale within its row, aligned, evenly \
        spaced and not overlapping; consistent proportions and design \
        between views; sharp detail, no text, no labels, no props.
        """
    }

    /// Use as Reference: the picture at the END of the row, a reference
    /// drawn on -- not edited, not a clip's keyframe. On a clip, a model
    /// chosen that reads references beside its keyframes (FL2VA, Ref2VA-
    /// like) keeps them; any other gives way to one of references
    /// (Ref2VA).
    func genUseAsReference() {
        guard let a = genStagePicture else { return }
        let beside = activeModality == .video
            && catalog.first { $0.id == modelChoice }?.referencesBeside == true
        if activeModality == .video, !beside,
           !catalogCaps(modelChoice).contains("reference-to-video") {
            chooseGenModel("minimax-h3-ref2va")
        }
        guard let id = addAssetReferences([a.id]).first else { return }
        var list = promptAttachments
        guard let i = list.firstIndex(where: { $0.id == id }) else { return }
        var item = list.remove(at: i)
        item.isBase = false
        // Beside keyframes, said to be none: a reference.
        item.keyframe = beside ? .neither : nil
        list.append(item)
        if list != promptAttachments {
            withAnimation(Self.motion) { promptAttachments = list }
        }
        promptChanged()
        warnFirstFrameBesideReferences()
    }

    /// The sound on the stage, for a clip: Use as Audio -- the sound the
    /// clip is MADE TO (FL2VA's audio guide: lips follow a voice), in
    /// place of the one it was. A model chosen that is not made to a
    /// sound -- or Auto -- gives way to FL2VA.
    var genStageSound: AssetDTO? {
        guard let a = genToolAsset, a.kind == "audio" else { return nil }
        return a
    }

    func genUseAsAudio() {
        guard let a = genStageSound, activeModality == .video else { return }
        if catalog.first(where: { $0.id == modelChoice })?.audioGuide != true {
            chooseGenModel("minimax-h3-fl2va")
        }
        for old in promptAttachments where old.kind == "audio" {
            removeReference(old.id)
        }
        guard addAssetReferences([a.id]).first != nil else { return }
        promptChanged()
    }

    /// Use as the Beginning / the End (a clip): the picture the clip
    /// opens or ends on, in place of the one that did. A model chosen
    /// that reads references (Ref2VA) -- or Auto, which may -- gives way
    /// to FL2VA, which opens and ends on pictures.
    func genUseAsKeyframe(_ role: KeyframeRole) {
        guard let a = genStagePicture, activeModality == .video,
              role != .neither else { return }
        let caps = catalogCaps(modelChoice)
        let ends = catalog.first { $0.id == modelChoice }?.lastFrame == true
        if modelChoice.isEmpty || caps.contains("reference-to-video")
            || (role == .last && !ends) {
            chooseGenModel("minimax-h3-fl2va")
        }
        guard let id = addAssetReferences([a.id]).first else { return }
        // The one in that place before: replaced.
        let k = keyframes
        if let old = role == .first ? k?.first : k?.last, old.id != id {
            removeReference(old.id)
        }
        setKeyframe(id, role)
        promptChanged()
    }

    // MARK: Zoom

    /// The title bar's zoom is the Gen stage's: on Gen, the stage not
    /// marked up (marked up, it is the editor's stage's).
    var genZoomRoutes: Bool {
        genMode && screen == .editor && genMarkupCopy == nil
    }

    /// What is zoomed: two pictures compared, or the one picture or clip
    /// on the stage, made -- its id(s), so a change starts it fitted.
    var genZoomKey: String? {
        guard genZoomRoutes else { return nil }
        let a = genStageAssets
        guard a.count == 1, let one = a.first, one.head > 0,
              one.kind == "image" || one.kind == "video",
              genZoomPixels != nil else { return nil }
        return one.id
    }

    var genZoomable: Bool { genZoomKey != nil }

    /// The zoomed picture's size in its own pixels (the first of two
    /// compared).
    var genZoomPixels: CGSize? {
        guard let a = genStageAssets.first, let f = a.info?.frame,
              f.w > 0, f.h > 0 else { return nil }
        return CGSize(width: f.w, height: f.h)
    }

    /// The title bar's group and the zoom keys, on the Gen stage.
    func genZoomStep(_ step: ZoomStep) {
        guard genZoomable else { return }
        switch step {
        case .zoomOut: genZoom(by: 1 / 1.25)
        case .zoomIn: genZoom(by: 1.25)
        case .actualSize: genSetZoom(1, about: .zero)
        case .fit: genFit()
        }
    }

    /// Fit pressed: fitting now and on; pressed while fitting, the zoom
    /// held where it is.
    func genToggleFit() {
        guard genZoomable else { return }
        if genZoom == nil {
            genZoom = genFitZoom
        } else {
            genFit()
        }
    }

    func genFit() {
        withAnimation(.smooth(duration: 0.25)) {
            genZoom = nil
            genPan = .zero
        }
    }

    /// Zoomed by `factor` about a point (points from the room's middle;
    /// zero the middle).
    func genZoom(by factor: CGFloat, about p: CGSize = .zero,
                 animated: Bool = true) {
        genSetZoom((genZoom ?? genFitZoom) * factor, about: p,
                   animated: animated)
    }

    func genSetZoom(_ z: CGFloat, about p: CGSize,
                    animated: Bool = true) {
        guard genZoomable else { return }
        let old = genZoom ?? genFitZoom
        let least = min(genFitZoom, 1) * 0.25
        let new = min(64, max(least, z))
        let k = new / max(old, 0.0001)
        // The point under the pointer stays under it.
        let pan = CGSize(width: p.width - (p.width - genPan.width) * k,
                         height: p.height - (p.height - genPan.height) * k)
        let apply = {
            self.genZoom = new
            self.genPan = self.genClamped(pan, zoom: new)
        }
        if animated {
            withAnimation(.smooth(duration: 0.2)) { apply() }
        } else {
            apply()
        }
    }

    /// Moved by so many points (y down).
    func genPanBy(_ d: CGSize) {
        guard genZoomable, genZoom != nil else { return }
        genPan = genClamped(CGSize(width: genPan.width + d.width,
                                   height: genPan.height + d.height),
                            zoom: genZoom ?? genFitZoom)
    }

    /// A pan that keeps the picture over the room: none along a side it
    /// fits in.
    func genClamped(_ p: CGSize, zoom: CGFloat) -> CGSize {
        guard let px = genZoomPixels else { return .zero }
        let w = px.width * zoom / genBacking
        let h = px.height * zoom / genBacking
        let mx = max(0, (w - genRoom.width) / 2)
        let my = max(0, (h - genRoom.height) / 2)
        return CGSize(width: min(mx, max(-mx, p.width)),
                      height: min(my, max(-my, p.height)))
    }

    /// The title bar's zoom group's readout on the Gen stage: shown,
    /// actual size, its percentage, fitting.
    var genZoomReadout: (shown: Bool, actual: Bool, text: String,
                        fitting: Bool) {
        let z = genZoom ?? genFitZoom
        return (genZoomable, abs(z - 1) < 0.005,
                "\(Int((z * 100).rounded()))%", genZoom == nil)
    }

    var canGenCompare: Bool {
        let a = genStageAssets
        return a.count == 2 && a.allSatisfy { $0.kind == "image" }
    }

    func toggleGenCompare() {
        guard canGenCompare else { return }
        withAnimation(Self.motion) {
            genCompare.toggle()
            if genCompare { genViewer.mode = .wipe }
        }
        genViewer.fitRequest += 1
    }

    /// Two pictures alone on the stage, not compared yet: the row under
    /// the stage offers Compare, where one picture's tools would be.
    var genOffersCompare: Bool {
        genZoomRoutes && canGenCompare && !genCompare
            && genMarkupCopy == nil
            && genStageAssets.allSatisfy { $0.head > 0 }
    }

    /// Two pictures compared on the Gen stage, in the editor's compare's
    /// canvas and bar (DESIGN §10a Gen).
    var genCompareShown: Bool {
        genZoomRoutes && genCompare && canGenCompare
    }

    /// The pictures the compare shows, A the first on the stage: loaded
    /// as they change.
    func loadGenCompare() async {
        let pair = genStageAssets
        guard pair.count == 2 else { return }
        let (a, b) = (pair[0], pair[1])
        let ia = await Task.detached { a.url.flatMap(AppModel.loadImage) }
            .value
        let ib = await Task.detached { b.url.flatMap(AppModel.loadImage) }
            .value
        // Still the pair on the stage.
        guard genStageAssets.map(\.id) == [a.id, b.id] else { return }
        genViewer.a = ia
        genViewer.aFit = .identity
        genViewer.aLabel = a.name
        // B on A's pixel grid, as the editor's compare puts a base under
        // its edit: scaled to fill it and centred -- a picture restored
        // larger lies over its original, not at twice its size.
        if let ia, let ib, ia.width != ib.width || ia.height != ib.height {
            let placed = CanvasFit.centreCrop(
                ib, onto: CGSize(width: ia.width, height: ia.height))
            genViewer.b = placed.image
            genViewer.bFit = placed.fit
        } else {
            genViewer.b = ib
        }
        genViewer.bLabel = b.name
        genViewer.fitRequest += 1
    }

    func setGenCompareMode(_ m: CompareMode) {
        withAnimation(Self.motion) { genViewer.mode = m }
        genViewer.fitRequest += 1
    }

    func toggleGenWipeLine() {
        withAnimation(Self.motion) { genViewer.wipeLine.toggle() }
    }

    func swapGenCompare() {
        var v = genViewer
        v.swapAB()
        withAnimation(Self.motion) { genViewer = v }
    }

    /// How many pictures a batch's picture shares the batch's time with:
    /// how many it was asked for, else -- made before that was kept --
    /// those of its batch still here (made by one request: one moment).
    func batchShare(of a: AssetDTO) -> Int {
        guard let r = a.recipe, r.params?.batchMode != nil else { return 1 }
        if let n = r.params?.batchSize, n > 1 { return n }
        guard let made = r.created else { return 1 }
        return max(1, assets.filter {
            $0.recipe?.created == made && $0.recipe?.params?.batchMode != nil
        }.count)
    }

    /// One picture there, alone: the title bar's Markup draws on a copy.
    var canGenMarkup: Bool {
        genMarkupCopy != nil || (genStageAssets.count == 1
            && genStageAssets.first?.kind == "image")
    }

    /// One clip there, alone: the title bar's Markup is offered too, and
    /// says where a clip is marked up -- Edit's timeline, layered and
    /// undone -- for Gen has neither layers nor a timeline.
    var genMarkupOnClip: Bool {
        genMarkupCopy == nil && genStageAssets.count == 1
            && genStageAssets.first?.kind == "video"
    }

    /// The title bar's Markup can be pressed: a picture, or a clip.
    var genMarkupOffered: Bool {
        canGenMarkup || genMarkupOnClip || sceneOnStage
    }

    func toggleGenMarkup() {
        // A 3-D composition alone: the 3-D toolbar (DESIGN §6c).
        if sceneOnStage {
            withAnimation(Self.motion) { markupOpen.toggle() }
            return
        }
        if genMarkupOnClip {
            flash(String(localized: "To mark up a clip, use Edit: there markup goes on a layer of a timeline, without changing the clip. Gen has no layers or timeline."),
                  level: .info)
            return
        }
        if genMarkupCopy != nil {
            endGenMarkup()
        } else {
            beginGenMarkup()
        }
    }

    /// The picture's COPY marked up: its edited copy (a scratch
    /// composition) on the editor's stage, under the markup toolbar --
    /// what the Gen stage then shows.
    private func beginGenMarkup() {
        guard canGenMarkup, let src = genStageAssets.first,
              let core, let projectId else { return }
        let r = core.assetOp(project: projectId, "modify", [
            "asset": src.id,
            "name": String(localized: "\(src.name), marked up"),
        ])
        guard r.ok, let made = r["asset"] as? String else {
            flash(r.message, level: .error)
            return
        }
        _ = core.assetOp(project: projectId, "mark-scratch",
                         ["asset": made])
        reloadAssets()
        guard let doc = asset(id: made) else { return }
        genMarkupSource = src.id
        genMarkupCopy = made
        genCompare = false
        putOnStage(doc)
        withAnimation(Self.motion) { markupOpen = true }
    }

    /// The markup put away: the copy made ONE flat picture -- the marks in
    /// its pixels -- a new tile of the tray, in the original's place on
    /// the stage. Nothing drawn: no copy.
    func endGenMarkup() {
        guard let copy = genMarkupCopy, let src = genMarkupSource else {
            return
        }
        commitSelection()
        genMarkupCopy = nil
        genMarkupSource = nil
        withAnimation(Self.motion) { markupOpen = false }
        guard let core, let projectId else { return }
        reloadAssets()
        let doc = asset(id: copy)
        // Its markup layers' assets: scratch too, gone when the tray is.
        for l in doc?.layerStack ?? [] {
            if let s = l.source, s != src {
                _ = core.assetOp(project: projectId, "mark-scratch",
                                 ["asset": s])
            }
        }
        clearStage()
        guard let doc, doc.layerStack.count > 1 else { return }
        let name = asset(id: src)?.name ?? doc.name
        Task { @MainActor [weak self] in
            let r = await Task.detached {
                core.assetOp(project: projectId, "flatten", [
                    "asset": copy,
                    "name": String(localized: "\(name), marked up"),
                ])
            }.value
            guard let self else { return }
            guard r.ok, let made = r["asset"] as? String else {
                self.flash(r.message, level: .error)
                return
            }
            _ = core.assetOp(project: projectId, "mark-scratch",
                             ["asset": made, "tray": true])
            self.reloadAssets()
            withAnimation(Self.motion) {
                if let i = self.genStage.firstIndex(of: src) {
                    self.genStage[i] = made
                } else {
                    self.genStage.append(made)
                }
            }
            self.syncGenPlayback()
        }
    }

    // MARK: Imports into the tray

    /// What is dropped on the SCRATCH TRAY from outside -- files, a
    /// folder's media, a browser's picture: imported AS SCRATCH, tiles of
    /// the tray -- no part of the project until accepted, or until
    /// something accepted (or made in Edit) is made from it; cleared with
    /// the tray otherwise (a linked original is never touched). What is
    /// in the project already stays the library's. Dropped on the STAGE
    /// (`toStage`), all of it -- what was there already too -- goes on the
    /// stage as well, after what is there.
    func takeIntoTray(_ intake: DroppedMedia.Intake, toStage: Bool = false) {
        guard !refusedForAgent() else { return }
        var media: [URL] = []
        for f in intake.files {
            var dir: ObjCBool = false
            if FileManager.default.fileExists(atPath: f.path,
                                              isDirectory: &dir),
               dir.boolValue, !Self.isProjectFile(f) {
                media += DroppedMedia.media(in: f)
            } else if Self.textFile(f) == nil {
                media.append(f)
            }
        }
        let known = media.compactMap { asset(forFile: $0) }
        let fresh = media.filter {
            asset(forFile: $0) == nil
                && FileManager.default.fileExists(atPath: $0.path)
        }
        genLog.info("tray drop: \(media.count) media, \(known.count) known, makes \(intake.makes)")
        if toStage {
            sendToGenStage(known.map(\.id).filter { !genStage.contains($0) })
        } else if !known.isEmpty, fresh.isEmpty, !intake.makes {
            flash(known.allSatisfy(\.isScratch)
                  ? String(localized: "Already in the Scratch Tray")
                  : String(localized: "Already in the Asset Library"))
        }
        if !fresh.isEmpty {
            let job = importFiles(fresh)
            Task { @MainActor [weak self] in
                guard let ids = await self?.importedAssets(fresh, job: job)
                else { return }
                self?.putInTray(ids.compactMap { $0 }, toStage: toStage)
            }
        }
        if intake.makes {
            Task { @MainActor [weak self] in
                let made = await intake.made()
                guard let self else { return }
                if let e = intake.failed.first {
                    self.flash(e, level: made.isEmpty ? .error : .warning)
                }
                self.importMade(made) { [weak self] ids in
                    self?.putInTray(ids, toStage: toStage)
                }
            }
        } else if media.isEmpty {
            flash(String(localized: "No picture, clip or sound in what was dropped."),
                  level: .warning)
        }
    }

    /// Assets just imported, made scratch tiles of the tray.
    /// Files imported as scratch into the tray, their ids back in
    /// order (nil where one did not come in): the intro's samples.
    func importIntoTray(_ files: [URL]) async -> [String?] {
        let job = importFiles(files, placement: "copy")
        let ids = await importedAssets(files, job: job)
        putInTray(ids.compactMap { $0 })
        return ids
    }

    func putInTray(_ ids: [String], toStage: Bool = false) {
        guard let core, let projectId, !ids.isEmpty else { return }
        for id in ids {
            let r = core.assetOp(project: projectId, "mark-scratch",
                                 ["asset": id, "tray": true])
            if !r.ok { flash(r.message, level: .error) }
        }
        reloadAssets()
        withAnimation(Self.motion) { genShelf = .tray }
        if toStage {
            sendToGenStage(ids.filter { !genStage.contains($0) })
        }
    }

    // MARK: The stage's one item's tools

    /// The one finished picture or clip alone on the Gen stage (not
    /// compared, not marked up): what the row under it works on -- Grab
    /// Frame and Interpolate a clip's, Super Resolution either's.
    var genToolAsset: AssetDTO? {
        guard genZoomRoutes, !genCompareShown else { return nil }
        let a = genStageAssets
        guard a.count == 1, let one = a.first, one.isMade,
              one.missing == nil, genTask(of: one.id) == nil,
              ["image", "video", "audio"].contains(one.kind) else {
            return nil
        }
        return one
    }

    /// The upscalers that restore `kind` here, ready to run.
    func genUpscalers(for kind: String) -> [UpscalerSettings] {
        upscalers.filter { $0.ready && $0.kinds.contains(kind) }
    }

    /// The one Settings › Upscaling runs for `kind`, where it is ready
    /// here; else the first that is.
    func genDefaultUpscaler(for kind: String) -> String? {
        let ready = genUpscalers(for: kind)
        let runs = upscalerKinds.first { $0.kind == kind }?.runs ?? ""
        return ready.first { $0.id == runs }?.id ?? ready.first?.id
    }

    /// RIFE is here: a clip's frames may be made in between.
    var genCanInterpolate: Bool {
        operation("interpolate")?.take("video")?.ready == true
    }

    /// A sound's separations, ready here: "separate" (its voice and its
    /// accompaniment), "separate-lead" (a voice's lead and backing).
    func genCanSeparate(_ op: String) -> Bool {
        operation(op)?.take("audio")?.ready == true
    }

    /// What a stage tool's task makes: into the Scratch Tray and onto
    /// the STAGE at once, after what is there -- each a tile showing its
    /// progress, in the shape of what it is made from, replaced by the
    /// result itself once it is made (DESIGN §10a Gen).
    private func stageToolResult(_ r: CoreReply, from source: AssetDTO,
                                 kind: Modality) {
        let ids = r["assets"] as? [String] ?? []
        if let job = r["job"] as? String, !job.isEmpty {
            noteGenToolTask(job, kind: kind)
        }
        for id in ids { genStagePlaceholderSource[id] = source.id }
        putInTray(ids, toStage: true)
    }

    /// The sound alone on the stage split, its parts into the Scratch
    /// Tray and onto the stage as they are made.
    func genSeparate(_ op: String) {
        guard let a = genToolAsset, a.kind == "audio" else { return }
        guard let r = runOperation(op, on: a.id), r.ok else { return }
        stageToolResult(r, from: a, kind: .audio)
    }

    /// Super Resolution: the picture or clip made `scale` times its size
    /// by `model`, whole -- a task whose result goes to the Scratch Tray
    /// and the stage.
    func genSuperResolution(model: String, scale: Double) {
        guard let a = genToolAsset, scale > 1 else { return }
        guard let r = runOperation("upscale", on: a.id, model: model,
                                   options: ["scale": scale]),
              r.ok else { return }
        stageToolResult(r, from: a, kind: a.kind == "video" ? .video : .image)
    }

    /// TO 3D (DESIGN §6c): the picture alone on the stage made a mesh or
    /// a cloud of Gaussians -- a task whose result goes to the Scratch
    /// Tray and the stage, the 3-D viewport showing it alone.
    func genMakeTo3D(_ op: String, model: String? = nil,
                     options: [String: Any]) {
        guard let a = genToolAsset, a.kind == "image" || a.kind == "video"
        else { return }
        guard let r = runOperation(op, on: a.id, model: model,
                                   options: options), r.ok
        else { return }
        stageToolResult(r, from: a, kind: .image)
    }

    /// The models that extract `kind`'s guide here, downloaded and fit
    /// for this Mac, best first.
    func genGuideModels(_ kind: GuideKind) -> [ModelOption] {
        guard let cap = kind.capability,
              capability(cap)?.availability == "ready" else { return [] }
        return capability(cap)?.options.filter {
            $0.state == "installed" && $0.fits
        } ?? []
    }

    /// The engine has the guide's stages (Edges: vpipe's edge-detect).
    func genGuideRuns(_ kind: GuideKind) -> Bool {
        guard let a = genToolAsset else { return false }
        guard let at = operation(kind.rawValue)?.take(a.kind)?.availability
        else { return false }
        return at != "not-wired" && at != "no-engine"
    }

    /// Guide Extraction: the picture's or clip's depth or its people's
    /// poses by `model`, as `options` set -- a task whose result goes to
    /// the Scratch Tray and the stage (DESIGN §4e Guides).
    func genExtractGuide(_ kind: GuideKind, model: String,
                         options: [String: Any]) {
        guard let a = genToolAsset, a.kind == "image" || a.kind == "video"
        else { return }
        guard let r = runOperation(kind.rawValue, on: a.id,
                                   model: model.isEmpty ? nil : model,
                                   options: options),
              r.ok else { return }
        stageToolResult(r, from: a, kind: a.kind == "video" ? .video : .image)
    }

    /// Interpolate: the clip at twice its frame rate, its frames between
    /// made by RIFE (Settings › Temporal Resampling's), its length and
    /// sound kept -- a task whose result goes to the Scratch Tray and
    /// the stage.
    func genInterpolate() {
        guard let a = genToolAsset, a.kind == "video" else { return }
        guard let r = runOperation("interpolate", on: a.id), r.ok else {
            return
        }
        stageToolResult(r, from: a, kind: .video)
    }

    /// Grab Frame: the clip's frame where the stage's clock is, as a
    /// picture in the Scratch Tray and on the stage (the still it is
    /// drawn from scratch too, out of sight). Made at once: no task.
    func genGrabFrame() {
        guard let a = genToolAsset, a.kind == "video", let core,
              let projectId else { return }
        let fps = a.info?.frameRate?.fps ?? 24
        var frame = Int((genPlayback.time * fps).rounded(.down))
        if let n = a.info?.frames, n > 0 { frame = min(frame, n - 1) }
        frame = max(0, frame)
        let name = String(localized: "\(a.name), frame \(String(frame))")
        let grabbed = core.assetOp(project: projectId, "grab", [
            "asset": a.id, "frame": frame, "name": name,
        ])
        guard grabbed.ok, let still = grabbed["asset"] as? String else {
            flash(grabbed.message, level: .error)
            return
        }
        _ = core.assetOp(project: projectId, "mark-scratch",
                         ["asset": still])
        let flat = core.assetOp(project: projectId, "flatten",
                                ["asset": still, "name": name])
        guard flat.ok, let picture = flat["asset"] as? String else {
            flash(flat.message, level: .error)
            reloadAssets()
            return
        }
        putInTray([picture], toStage: true)
    }

    /// Export, on Gen's title bar: what the stage holds -- one item
    /// through Save…'s panel and formats (as the Atlas's Export), several
    /// as their own files into a folder chosen.
    var canExportGenStage: Bool {
        if sceneOnStage { return true }
        return !genStageAssets.isEmpty && genStageAssets.allSatisfy {
            $0.head > 0 && $0.missing == nil && $0.url != nil
        }
    }

    func exportGenStage() {
        if sceneOnStage {
            exportScene()
            return
        }
        let items = genStageAssets
        guard canExportGenStage else { return }
        if items.count == 1, let one = items.first {
            exportAsset(one)
            return
        }
        let panel = NSOpenPanel()
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.canCreateDirectories = true
        panel.prompt = String(localized: "Export Here")
        panel.message = String(localized: "The stage's \(String(items.count)) items are saved here, each as its own file.")
        panel.directoryURL = panelFolder(.export)
        let done: (NSApplication.ModalResponse) -> Void = { [weak self] r in
            guard let self, r == .OK, let dir = panel.url else { return }
            self.rememberPanel(.export, chose: dir)
            self.exportFiles(items, into: dir)
        }
        if let w = editorWindow {
            panel.beginSheetModal(for: w, completionHandler: done)
        } else {
            panel.begin(completionHandler: done)
        }
    }

    /// Each item's own file into `dir`, named after it -- never over a
    /// file there (" 2", " 3").
    private func exportFiles(_ items: [AssetDTO], into dir: URL) {
        let fm = FileManager.default
        var failed = 0
        for a in items {
            guard let src = a.url else { continue }
            var base = a.name
                .components(separatedBy: CharacterSet(charactersIn: "/:\\"))
                .joined(separator: "-")
                .trimmingCharacters(in: .whitespacesAndNewlines)
            if base.isEmpty { base = "Valtz" }
            let ext = src.pathExtension
            var dest = dir.appendingPathComponent(base)
                .appendingPathExtension(ext)
            var n = 2
            while fm.fileExists(atPath: dest.path) {
                dest = dir.appendingPathComponent("\(base) \(n)")
                    .appendingPathExtension(ext)
                n += 1
            }
            if (try? fm.copyItem(at: src, to: dest)) == nil {
                failed += 1
            } else if a.kind == "image", let projectId {
                core?.stampFile(dest.path, project: projectId, asset: a.id,
                                promptAndSeed: false)
            }
        }
        if failed > 0 {
            flash(String(localized: "\(String(failed)) could not be saved"),
                  level: .error)
        } else {
            flash(String(localized: "Exported \(String(items.count)) items"))
        }
    }

    /// What the Gen stage's clock counts in, as the editor's transport
    /// and scrubber do: its first clip's frames, else -- sounds alone --
    /// milliseconds.
    var genFrameRate: FrameRate {
        let clips = genStageAssets.filter { $0.kind == "video" }
        guard let c = clips.first else { return .milliseconds }
        return c.info?.frameRate ?? .fallback
    }

    /// The clock's frames, the longest item's.
    var genFrameCount: Int {
        max(0, Int((genPlayback.duration * genFrameRate.fps).rounded()))
    }

    /// The scrubber pressed or dragged: paused there.
    func genSeekFrame(_ n: Int) {
        if genPlayback.playing { genPlayback.pause() }
        genPlayback.seek(Double(n) / genFrameRate.fps)
    }

    /// ...let go: there, playing on at the rate it had when pressed.
    func genScrubbed(_ n: Int, resume: Float) {
        genPlayback.seek(Double(n) / genFrameRate.fps)
        if resume != 0 { genPlayback.play(rate: resume) }
    }

    /// ◁| and |▷: a frame (a sound's 10 ms), paused.
    func genStep(_ frames: Int) {
        if genPlayback.playing { genPlayback.pause() }
        let r = genFrameRate
        // A sound trimmed: a frame of the rate chosen for it.
        let one = genTrimStepSeconds ?? (r.isMilliseconds ? 0.010 : 1 / r.fps)
        genPlayback.seek(genPlayback.time + Double(frames) * one)
    }

    /// The editor's transport keys on Gen's clips and sounds: Space, ←
    /// → (⇧ ten), ⌘← ⌘→ and Home / End the start and the end.
    func genTransportKey(_ e: NSEvent) -> Bool {
        // The planner's page shown: its movie's keys (planKey), never the
        // clip left on Gen's stage beneath it -- whose sound played under
        // the plan's still picture.
        guard genMode, screen == .editor, !genPlayback.isEmpty,
              !planOwnsPlayback,
              let w = e.window, !(w is NSPanel),
              editorWindow == nil || w === editorWindow else { return false }
        let fr = w.firstResponder
        if fr is NSText || fr is NSTableView || fr is NSOutlineView
            || fr is NSCollectionView || fr is NSControl { return false }
        let mods = e.modifierFlags.intersection(.deviceIndependentFlagsMask)
            .subtracting([.numericPad, .function, .capsLock])
        switch (e.keyCode, mods) {
        case (49, []):
            if !e.isARepeat { genPlayback.toggle() }
        case (115, []), (123, .command): genPrevious()
        case (119, []), (124, .command): genNext()
        // I and O: a trim's marks.
        case (34, []), (31, []):
            guard genTrimShown != nil else { return false }
            markGenTrim(in: e.keyCode == 34)
        case (123, []), (124, []): genStep(e.keyCode == 123 ? -1 : 1)
        case (123, .shift), (124, .shift):
            genStep(e.keyCode == 123 ? -10 : 10)
        default: return false
        }
        return true
    }

    /// The players follow what the stage holds: one a clip or sound.
    func syncGenPlayback() {
        genPlayback.sync(genStageAssets.compactMap { a in
            (a.kind == "video" || a.kind == "audio")
                ? genMediaURL(a).map { (a.id, $0, a.kind == "video") } : nil
        })
    }
}

/// The Gen stage's clips and sounds played IN STEP: one clock -- play,
/// pause, a seek -- for all, each held on its last frame past its end;
/// the whole looped at the longest's end. One item alone is heard as the
/// mute button says; two or more -- clips, sounds -- would talk over each
/// other, so ONE of them is heard, the one the person picks from the mute
/// button's popover (`heard`), or none (all muted, as they start).
@MainActor @Observable
final class GenPlayback {
    private(set) var players: [String: AVPlayer] = [:]
    /// What each plays.
    @ObservationIgnored private var urls: [String: URL] = [:]
    private(set) var playing = false
    /// How fast the clock goes while playing: 1, or fast forward (2, 4,
    /// 8) and rewind (-2, -4, -8) as the editor's transport; 0 paused.
    private(set) var rate: Float = 0
    /// Where the clock is, and how long the longest runs, in seconds.
    private(set) var time: Double = 0
    private(set) var duration: Double = 0
    var loop = true
    var muted = false {
        didSet { applyMute() }
    }
    /// The clips among the players (the rest sounds).
    private(set) var clips: Set<String> = []
    /// Two items or more: one of them heard -- `heard` -- the rest muted.
    var choosing: Bool { players.count >= 2 }
    /// The mute button's popover open (several items: the one heard).
    var soundMenuOpen = false
    /// The stage's room, as its grid lays the items in it: the popover's
    /// little stage laid alike.
    var stageRoom: CGSize = .zero
    /// The one heard among several (an asset's id); nil none: all muted.
    var heard: String? {
        didSet { applyMute() }
    }
    /// Nothing heard: one item muted by the button, or several with none
    /// picked.
    var silent: Bool { choosing ? heard == nil : muted }
    /// Two clips or more and none of them heard (the snapshot's line).
    var clipsMuted: Bool {
        clips.count >= 2 && !(heard.map(clips.contains) ?? false)
    }
    /// The mute button: one item, its sound off or on; several, nothing
    /// heard (none picked to hear, the popover's Mute All).
    func muteAll() {
        if choosing { heard = nil } else { muted = true }
    }
    @ObservationIgnored private var ticker: Timer?
    @ObservationIgnored private var started: (host: Double, at: Double)?
    /// Rewinding: the players held past their ends, started as the clock
    /// comes back within them.
    @ObservationIgnored private var waiting: Set<String> = []
    /// Each player's status watched: one just made takes a seek -- and
    /// says it landed -- before it can be started (see `start`).
    @ObservationIgnored private var readiness:
        [String: NSKeyValueObservation] = [:]

    var isEmpty: Bool { players.isEmpty }

    func sync(_ items: [(String, URL, Bool)]) {
        let ids = Set(items.map(\.0))
        clips = Set(items.filter(\.2).map(\.0))
        // Gone -- or drawn anew (a timeline continued: its movie made
        // again, another file): played afresh.
        let now = Dictionary(items.map { ($0.0, $0.1) },
                             uniquingKeysWith: { a, _ in a })
        for (id, p) in players where now[id] != urls[id] {
            p.pause()
            players[id] = nil
            urls[id] = nil
            readiness[id] = nil
        }
        for (id, url, _) in items where players[id] == nil {
            urls[id] = url
            let p = AVPlayer(url: url)
            p.automaticallyWaitsToMinimizeStalling = false
            p.actionAtItemEnd = .pause
            players[id] = p
            let asset = AVURLAsset(url: url)
            Task { @MainActor [weak self] in
                let d = (try? await asset.load(.duration))?.seconds ?? 0
                self?.measure(d)
            }
            p.seek(to: Self.held(time, p),
                   toleranceBefore: .zero, toleranceAfter: .zero)
            // Playing, the others go on until it can play: then all are
            // started again, in step.
            readiness[id] = p.observe(\.status, options: [.initial, .new]) {
                [weak self] p, _ in
                guard p.status == .readyToPlay else { return }
                Task { @MainActor [weak self] in self?.joined(id, p) }
            }
        }
        // The one heard gone from the stage: none heard.
        if let h = heard, players[h] == nil { heard = nil }
        applyMute()
        if players.isEmpty {
            pause()
            time = 0
            duration = 0
        } else {
            Task { @MainActor [weak self] in await self?.remeasure() }
        }
    }

    /// A player can play: it joins the others where the clock is.
    private func joined(_ id: String, _ p: AVPlayer) {
        guard players[id] === p, readiness[id] != nil else { return }
        readiness[id] = nil
        if playing { seekAll(time) { [weak self] in self?.restart() } }
    }

    /// `p` started on the host's clock -- false, and nothing done, while
    /// it is not ready: AVFoundation RAISES there (Objective-C's: it ends
    /// the app). `joined` starts it once it is.
    @discardableResult
    private func start(_ p: AVPlayer, at t: Double, host: CMTime) -> Bool {
        guard p.status == .readyToPlay else { return false }
        p.setRate(rate, time: CMTime(seconds: t, preferredTimescale: 600),
                  atHostTime: host)
        return true
    }

    private func applyMute() {
        let several = choosing
        for (id, p) in players {
            p.isMuted = several ? id != heard : muted
        }
    }

    /// Where a player goes for the clock at `t`: there, or -- past its
    /// end -- a hair before it, so its last frame shows (a seek to the
    /// end itself may show none).
    private static func held(_ t: Double, _ p: AVPlayer) -> CMTime {
        let d = p.currentItem?.duration.seconds ?? .nan
        let at = d.isFinite && d > 0 && t >= d ? max(0, d - 0.002) : t
        return CMTime(seconds: at, preferredTimescale: 600_000)
    }

    private func measure(_ d: Double) {
        if d.isFinite, d > duration { duration = d }
    }

    private func remeasure() async {
        var most: Double = 0
        for p in players.values {
            if let a = p.currentItem?.asset,
               let d = try? await a.load(.duration), d.seconds.isFinite {
                most = max(most, d.seconds)
            }
        }
        duration = most
    }

    func toggle() { playing ? pause() : play() }

    func play(rate r: Float = 1) {
        guard !players.isEmpty, r != 0 else { return pause() }
        if r > 0, duration > 0, time >= duration - 0.05 { time = 0 }
        if r < 0, time <= 0.05 { time = duration }
        playing = true
        rate = r
        seekAll(time) { [weak self] in self?.restart() }
    }

    /// The transport's >> and <<: faster each press, as the editor's.
    func fastForward() { play(rate: rate >= 2 ? min(rate * 2, 8) : 2) }
    func fastRewind() { play(rate: rate <= -2 ? max(rate * 2, -8) : -2) }

    func pause() {
        guard playing || ticker != nil else { return }
        playing = false
        rate = 0
        waiting = []
        ticker?.invalidate()
        ticker = nil
        players.values.forEach { $0.pause() }
        started = nil
    }

    /// Every player there, at once.
    func seek(_ t: Double) {
        let to = max(0, min(t, duration))
        time = to
        if playing {
            seekAll(to) { [weak self] in self?.restart() }
        } else {
            seekAll(to) {}
        }
    }

    func step(_ seconds: Double) { seek(time + seconds) }

    private func seekAll(_ t: Double, then: @escaping @MainActor () -> Void) {
        guard !players.isEmpty else { return then() }
        let count = Countdown(players.count, then)
        for p in players.values {
            p.pause()
            p.seek(to: Self.held(t, p), toleranceBefore: .zero,
                   toleranceAfter: .zero) {
                _ in
                Task { @MainActor in count.tick() }
            }
        }
    }

    /// Every seek landed: then.
    @MainActor private final class Countdown {
        var left: Int
        let then: @MainActor () -> Void
        init(_ n: Int, _ then: @escaping @MainActor () -> Void) {
            left = n
            self.then = then
        }
        func tick() {
            left -= 1
            if left == 0 { then() }
        }
    }

    /// All started on one host time, a little ahead: in step.
    private func restart() {
        guard playing else { return }
        // None can play yet: the clock waits for the first that can.
        guard players.values.contains(where: { $0.status == .readyToPlay })
        else { return started = nil }
        let host = CMClockGetTime(CMClockGetHostTimeClock())
        let at = CMTimeAdd(host, CMTime(seconds: 0.08,
                                        preferredTimescale: 1_000_000_000))
        let from = time
        waiting = []
        for (id, p) in players {
            let d = p.currentItem?.duration.seconds ?? 0
            // Past its end: held on its last frame, not started --
            // rewinding, started as the clock comes back within it.
            if d.isFinite, d > 0, from >= d {
                if rate < 0 { waiting.insert(id) }
                continue
            }
            start(p, at: from, host: at)
        }
        started = (at.seconds, from)
        ticker?.invalidate()
        ticker = Timer.scheduledTimer(withTimeInterval: 1.0 / 30,
                                      repeats: true) { _ in
            Task { @MainActor [weak self] in self?.tick() }
        }
    }

    private func tick() {
        guard playing, let s = started else { return }
        let now = CMClockGetTime(CMClockGetHostTimeClock()).seconds
        time = max(0, s.at + max(0, now - s.host) * Double(rate))
        if rate < 0 {
            for id in waiting {
                guard let p = players[id] else { continue }
                let d = p.currentItem?.duration.seconds ?? 0
                if !(d.isFinite && d > 0) || time < d {
                    waiting.remove(id)
                    start(p, at: time,
                          host: CMClockGetTime(CMClockGetHostTimeClock()))
                }
            }
            // Back at the start: there it rests, as a player rewound.
            if time <= 0 {
                time = 0
                pause()
                seekAll(0) {}
            }
            return
        }
        if duration > 0, time >= duration {
            if loop {
                time = 0
                seekAll(0) { [weak self] in self?.restart() }
                started = nil
            } else {
                time = duration
                pause()
            }
        }
    }
}

/// What a GUIDE is of (DESIGN §4e Guides): the depth of a picture or a
/// clip, its people's poses, its edges (Canny: no model), or a 2-D clay
/// model of it. Each the asset operation of its name.
enum GuideKind: String, CaseIterable, Identifiable {
    case depth, pose, edges, clay
    var id: String { rawValue }

    /// The capability its models have (Edges: none -- no model).
    var capability: String? {
        switch self {
        case .depth: "depth-estimate"
        case .pose: "pose-estimate"
        case .edges: nil
        // Its people's: the normal models (the scene's are depth's).
        case .clay: "normal-estimate"
        }
    }

    /// (Keyed: "Depth" alone is a picture's bit depth in the catalog.)
    var title: String {
        switch self {
        case .depth: String(localized: "guide.depth", defaultValue: "Depth")
        case .pose: String(localized: "guide.pose", defaultValue: "Pose")
        case .edges: String(localized: "guide.edges", defaultValue: "Edges")
        case .clay: String(localized: "guide.clay", defaultValue: "Clay")
        }
    }
}
