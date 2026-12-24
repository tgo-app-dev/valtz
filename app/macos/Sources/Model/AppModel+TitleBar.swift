import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: The title bar's model: the window's title, undo, zoom.

extension AppModel {
    // MARK: - Title bar

    /// Rename the anonymous session (the title bar's name). Blank keeps
    /// the old name. The session is temporary, and so is its name.
    func renameSession(_ name: String) {
        let n = name.trimmingCharacters(in: .whitespacesAndNewlines)
        if !n.isEmpty { anonymousName = n }
        renamingTitle = false
    }

    /// Simple mode's anonymous session, or the open project.
    var windowTitle: String {
        if isAnonymous { return anonymousName }
        return projectName.isEmpty ? "Valtz" : projectName
    }

    /// The Edit menu's Undo: the text's typing while it has some, else the
    /// project's last command ("Undo Add Layer").
    var undoMenuTitle: String {
        if let t = textUndo, t.canUndo { return t.undoTitle }
        guard let kind = document.undo else {
            return String(localized: "Undo")
        }
        return String(localized: "Undo \(Self.commandName(kind))")
    }

    var redoMenuTitle: String {
        if let t = textUndo, t.canRedo { return t.redoTitle }
        guard let kind = document.redo else {
            return String(localized: "Redo")
        }
        return String(localized: "Redo \(Self.commandName(kind))")
    }

    // An agent at work: the text's typing still, the project's history
    // not (it holds the project).
    var canUndoAny: Bool {
        textUndo?.canUndo == true
            || (document.undo != nil && !historyBusy && !agentHolds)
    }

    var canRedoAny: Bool {
        textUndo?.canRedo == true
            || (document.redo != nil && !historyBusy && !agentHolds)
    }

    /// ⌘Z: the text's typing, else the project's history.
    func undoAny() {
        if textUndo?.canUndo == true {
            textView()?.undoManager?.undo()
        } else {
            undoProject()
        }
        refreshTextUndo()
    }

    func redoAny() {
        if textUndo?.canRedo == true {
            textView()?.undoManager?.redo()
        } else {
            redoProject()
        }
        refreshTextUndo()
    }

    /// The text view with the focus, if one has it.
    func textView() -> NSTextView? {
        let window = NSApp.keyWindow ?? NSApp.mainWindow
            ?? NSApp.windows.first { $0.isVisible }
        return window?.firstResponder as? NSTextView
    }

    /// What a command of the project's history is called, by its kind
    /// (core: Controller::command_).
    /// A command's kind as commandName reads it: an agent's step is
    /// named by its tool ("agent:add_text").
    static func commandKind(_ any: Any?) -> String? {
        guard let c = any as? [String: Any],
              let kind = c["kind"] as? String else { return nil }
        if kind == "agent",
           let tool = (c["args"] as? [String: Any])?["tool"] as? String {
            return "agent:" + tool
        }
        return kind
    }

    static func commandName(_ kind: String) -> String {
        if kind.hasPrefix("agent:") {
            return agentToolTitle(String(kind.dropFirst(6)))
        }
        return switch kind {
        case "import": String(localized: "Import")
        case "generate.image": String(localized: "Generate Picture")
        case "edit.image": String(localized: "Edit Picture")
        case "generate.video": String(localized: "Generate Clip")
        case "generate.audio": String(localized: "Make Song")
        case "build": String(localized: "Build")
        case "adjust": String(localized: "Adjust")
        case "crop": String(localized: "Crop")
        case "trim": String(localized: "Trim")
        case "keys": String(localized: "Keyframes")
        case "remove-adjustment": String(localized: "Remove Adjustment")
        case "keys.move": String(localized: "Move Key")
        case "canvas": String(localized: "Canvas Size")
        case "timeline": String(localized: "Length")
        case "composition.rate": String(localized: "Frame Rate")
        case "page.add": String(localized: "Add Page")
        case "page.remove": String(localized: "Remove Page")
        case "layer.add": String(localized: "Add Layer")
        case "layer.duplicate": String(localized: "Duplicate Layer")
        case "inpaint.mask": String(localized: "Make Inpaint Mask")
        case "layer.remove": String(localized: "Remove Layer")
        case "layer.move": String(localized: "Move Layer")
        case "layer.show": String(localized: "Show Layer")
        case "layer.hide": String(localized: "Hide Layer")
        case "layer.lock": String(localized: "Lock Layer")
        case "layer.unlock": String(localized: "Unlock Layer")
        case "layer.separator": String(localized: "Track Separator")
        case "layer.rename": String(localized: "Rename Layer")
        case "layer.source": String(localized: "Layer Content")
        case "layer.merge": String(localized: "Merge Layers")
        case "layer.mask": String(localized: "Use as Mask")
        case "layer.unmask": String(localized: "Release Mask")
        case "layer.split": String(localized: "Cut Clip")
        case "layer.slide": String(localized: "Move Clip")
        case "layer.stretch": String(localized: "Stretch")
        case "transition": String(localized: "Transition")
        case "transcribe": String(localized: "Transcribe")
        case "summarize": String(localized: "Summarize Video")
        case "separate": String(localized: "Separate Vocals and Accompaniment")
        case "separate-lead": String(localized: "Separate Lead and Backing Vocals")
        case "beats": String(localized: "Detect Beats")
        case "shots": String(localized: "Detect Shots")
        case "plan.from-video": String(localized: "Write Plan from Video")
        case "beats.attach": String(localized: "Attach Beats")
        case "bookmarks.attach": String(localized: "Attach Bookmarks")
        case "upscale": String(localized: "Render Upscaled")
        case "interpolate": String(localized: "Render Interpolated")
        case "depth": String(localized: "Extract Depth")
        case "pose": String(localized: "Extract Pose")
        case "edges": String(localized: "Extract Edges")
        case "clay": String(localized: "Extract Clay")
        case "mesh": String(localized: "Make a Textured Mesh")
        case "gaussians": String(localized: "Make 3-D Gaussians")
        case "scene.new": String(localized: "New 3D Scene")
        case "scene.add": String(localized: "Insert Object")
        case "scene.remove": String(localized: "Delete Object")
        case "scene.duplicate": String(localized: "Duplicate Object")
        case "scene.place": String(localized: "Move Object")
        case "scene.set": String(localized: "Change Object")
        case "scene.key": String(localized: "Add Key")
        case "scene.unkey": String(localized: "Remove Key")
        case "scene.camera": String(localized: "Set Active Camera")
        case "scene.length": String(localized: "Scene Length")
        case "scene.frame": String(localized: "Scene Frame")
        case "scene.background": String(localized: "Scene Background")
        case "layer.group": String(localized: "Group Layers")
        case "layer.ungroup": String(localized: "Ungroup Layers")
        case "layer.folder-rename": String(localized: "Rename Layer Folder")
        case "layer.place": String(localized: "Move Layer")
        case "markup.layer": String(localized: "Markup Layer")
        case "markup.paint": String(localized: "Paint")
        case "markup.objects": String(localized: "Markup")
        case "markup.arrange": String(localized: "Arrange")
        case "markup.align": String(localized: "Align")
        case "markup.distribute": String(localized: "Distribute")
        case "markup.connectors": String(localized: "Add Connectors")
        case "markup.unconnect": String(localized: "Remove Connectors")
        case "markup.pixels": String(localized: "Make Pixels")
        case "markup.paste": String(localized: "Paste Drawing")
        case "markup.place": String(localized: "Place Drawing")
        case "markup.clear": String(localized: "Delete Drawing")
        case "folder.add": String(localized: "New Folder")
        case "folder.rename": String(localized: "Rename Folder")
        case "folder.remove": String(localized: "Delete Folder")
        case "asset.move": String(localized: "Move to Folder")
        case "capture.camera": String(localized: "Camera")
        case "mark.insert": String(localized: "Insert Valtz Mark")
        case "asset.rename": String(localized: "Rename Asset")
        case "asset.remove": String(localized: "Remove Asset")
        case "scratch.accept": String(localized: "Accept to Asset Library")
        case "scratch.clear": String(localized: "Clear Scratch Tray")
        case "scratch.drop": String(localized: "Remove from Scratch Tray")
        case "asset.modify": String(localized: "Modified Copy")
        case "asset.capture": String(localized: "Capture")
        case "asset.place": String(localized: "Place")
        case "asset.instantiate": String(localized: "Place on Stage")
        case "prompt.text", "prompt.capture": String(localized: "Prompt")
        case "prompt.new": String(localized: "New Prompt")
        case "prompt.duplicate": String(localized: "Duplicate Prompt")
        case "prompt.enhance": String(localized: "Apply Suggestion")
        case "tune.save": String(localized: "Save Tune")
        case "composition.new": String(localized: "New Composition")
        case "capture.record": String(localized: "Recording")
        case "generate.speech": String(localized: "Make Speech")
        default: String(localized: "Change")
        }
    }

    /// The viewer on screen: the stage.
    var currentViewer: ViewerState {
        genCompareShown ? genViewer : stage
    }

    /// The fit button: pressed in, it fits now and keeps fitting as the
    /// window, the panels or the image change; released, the zoom stays.
    func toggleFit() {
        if genCompareShown {
            if genViewer.fitting && genViewer.zoom != nil {
                genViewer.unfitRequest += 1
            } else {
                genViewer.fitRequest += 1
            }
            return
        }
        if genZoomRoutes {
            genToggleFit()
            return
        }
        if screen == .atlas {
            atlasFit()
            return
        }
        if screen == .trainer {
            trainer.zoom(trainer.stageZoom == nil ? .actualSize : .fit)
            return
        }
        if currentViewer.fitting && currentViewer.zoom != nil {
            stage.unfitRequest += 1
        } else {
            zoom(.fit)
        }
    }

    /// There is an image on screen to zoom: a picture, or a finished
    /// clip's frames (not a sound's, nor a preview's).
    var canZoom: Bool {
        if genCompareShown { return genViewer.a != nil }
        if genZoomRoutes { return genZoomable }
        if screen == .trainer { return trainer.stagePath != nil }
        if screen == .atlas {
            return atlas.map { !$0.graph.nodes.isEmpty } ?? false
        }
        // The Prompt Editor's stage is a small view, fitted.
        guard screen == .editor && stageVisible && !promptImmersive else {
            return false
        }
        if stage.video != nil {
            return stage.clip == nil && !stageIsAudio && stage.zoom != nil
        }
        return stage.a != nil && !stage.showsMotion
    }

    /// Zoom the stage.
    func zoom(_ step: ZoomStep) {
        func apply(_ v: inout ViewerState) {
            switch step {
            case .zoomOut: v.zoomOutRequest += 1
            case .actualSize: v.actualSizeRequest += 1
            case .fit: v.fitRequest += 1
            case .zoomIn: v.zoomInRequest += 1
            }
        }
        // The trainer's stage has a zoom of its own; the Atlas's graph;
        // the Gen stage's; two pictures compared there, its canvas's.
        if genCompareShown {
            apply(&genViewer)
            return
        }
        if genZoomRoutes {
            genZoomStep(step)
            return
        }
        if screen == .trainer {
            trainer.zoom(step)
            return
        }
        if screen == .atlas {
            switch step {
            case .zoomOut: atlasZoom(by: 1 / 1.25)
            case .actualSize: setAtlasZoom(1)
            case .fit: atlasFit()
            case .zoomIn: atlasZoom(by: 1.25)
            }
            return
        }
        apply(&stage)
    }

    /// The light bulb: the whole app light or dark, whatever the
    /// system's setting -- to proof an image against a light or a dark
    /// ground. `animated` (the bulb itself): the windows fade from one to
    /// the other over two seconds, the ground darkening or lightening
    /// gradually -- a crossfade Core Animation draws of everything they
    /// show (the window's frame view's layer: title bar, glass and stage
    /// too), the new look live under it.
    func setAppearance(dark: Bool, animated: Bool = false) {
        if animated {
            for w in NSApp.windows where w.isVisible {
                guard let layer = w.contentView?.superview?.layer
                    ?? w.contentView?.layer else { continue }
                let fade = CATransition()
                fade.type = .fade
                fade.duration = 2 * Self.animationScale
                fade.timingFunction = CAMediaTimingFunction(
                    name: .easeInEaseOut)
                layer.add(fade, forKey: kCATransition)
            }
        }
        NSApp.appearance = NSAppearance(named: dark ? .darkAqua : .aqua)
        // What Last Used opens in (launchAppearance).
        Self.keep(dark ? "dark" : "light", as: "appearance.last")
    }

    /// The app shows dark now.
    var appearsDark: Bool {
        NSApp.effectiveAppearance.bestMatch(from: [.darkAqua, .aqua])
            == .darkAqua
    }

    /// What share and the inspector act on: the result on the stage.
    var currentAsset: AssetDTO? {
        stageAssetId.flatMap { id in asset(id: id) }
    }

    /// Simple mode's result as shown, when it is adjusted: sharing and
    /// saving take the adjustments with them.
    var adjustedResult: CGImage? {
        guard !adjustments.isIdentity || !crop.isIdentity,
              stageOriginal != nil,
              let shown = currentImage else { return nil }
        return cropped(shown, crop)
    }

    /// A file name for the image on screen: the asset's name (a prompt,
    /// for a result), made safe, with the extension it will be saved as.
    var exportFileName: String {
        guard let asset = currentAsset else { return "Valtz.png" }
        let ext = currentAdjusted && asset.kind == "image" ? "png"
            : (asset.url?.pathExtension.isEmpty == false
               ? asset.url!.pathExtension : "png")
        var base = asset.name
            .components(separatedBy: CharacterSet(charactersIn: "/:\\"))
            .joined(separator: "-")
            .trimmingCharacters(in: .whitespacesAndNewlines)
        if base.count > 80 { base = String(base.prefix(80)) }
        return (base.isEmpty ? "Valtz" : base) + "." + ext
    }

    /// The file a drag from the stage carries: the asset's own, or --
    /// adjusted -- a PNG of what is shown, in the temporary directory.
    /// Its own file is the asset's, so a drag into the prompt finds it.
    func shownFile() -> URL? {
        guard let url = currentAsset?.url else { return nil }
        guard let img = adjustedResult else { return url }
        let dir = Self.shareRoot
        try? FileManager.default.createDirectory(
            at: dir, withIntermediateDirectories: true)
        let out = dir.appendingPathComponent(exportFileName)
        guard Self.writePNG(img, to: out) else { return nil }
        core?.stampFile(out.path, project: projectId,
                        asset: currentAsset?.id)
        return out
    }

    /// What is on the stage can be saved, shared and dragged out: an
    /// asset with a file, or a COMPOSITION, which the core draws. A
    /// composition is handed a stand-in file -- its bottom-most picture
    /// or clip -- and one of markups alone has none: its export was greyed
    /// (2026-10-15), though the core draws it as any other.
    var canExportStage: Bool {
        // A 3-D composition: GLB or PLY (DESIGN §6c).
        if sceneOnStage { return true }
        guard let a = currentAsset else { return false }
        return a.url != nil || a.isComposition
    }

    /// A file to hand the share sheet: what is shown -- a stack
    /// flattened, an adjusted picture as a PNG -- named as Save… names
    /// it. Not the blob itself: its name is its hash. A linked original
    /// has its own name, and may be large: it goes as it is.
    func shareableFile() -> URL? {
        guard let a = currentAsset else { return nil }
        if stageComposed { return flattenedFile() }
        guard let url = a.url else { return nil }
        if adjustedResult != nil || a.linked { return shownFile() }
        let dir = Self.shareRoot
        try? FileManager.default.createDirectory(
            at: dir, withIntermediateDirectories: true)
        let out = dir.appendingPathComponent(exportFileName)
        try? FileManager.default.removeItem(at: out)
        // A clone on APFS: no bytes copied.
        guard (try? FileManager.default.copyItem(at: url, to: out)) != nil
        else { return url }
        // A picture names its writer, its chunks rewritten beside the
        // blob. A clip or a sound goes as made: stamping it would rewrite
        // the whole file here, on the main thread, as the sheet opens.
        if a.kind == "image" {
            core?.stampFile(out.path, project: projectId, asset: a.id)
        }
        return out
    }

    /// The picture Save… would write, as shown -- for the save panel's
    /// estimate of a JPEG's size.
    var savedPicture: CGImage? {
        guard currentAsset?.kind == "image" else { return nil }
        if let img = adjustedResult { return img }
        // As composed (a composition of markups has no file to read).
        if stageOriginal != nil || stageComposed, let shown = currentImage {
            return shown
        }
        guard let url = currentAsset?.url,
              let src = CGImageSourceCreateWithURL(url as CFURL, nil)
        else { return nil }
        return CGImageSourceCreateImageAtIndex(src, 0, nil)
    }

    /// Save the image on screen (adjusted, if it is) to `dest`.
    /// The picture on screen carries adjustments (its modifier, or the
    /// panel's values on the stage): a file made from it applies them.
    var currentAdjusted: Bool {
        guard let a = currentAsset else { return false }
        // A trimmed sound: its own file is all of it.
        if a.kind == "audio" { return !a.trim.isIdentity }
        // A trimmed clip, or one with a look: its own file would be the
        // whole of it, as made.
        if a.kind == "video" {
            return !a.trim.isIdentity || !a.adjustKeys.isIdentity
                || !a.cropKeys.isIdentity
        }
        guard a.kind == "image" else { return false }
        // A stack's own file is only its bottom layer.
        if !(a.layers ?? []).isEmpty { return true }
        if stageOriginal != nil, a.id == stageAssetId {
            return !adjustments.isIdentity || !crop.isIdentity
        }
        return !a.adjustments.isIdentity || !a.crop.isIdentity
    }

    /// How long the clip or sound on the stage runs, as exported -- a
    /// timeline's length, else the file's (for a bitrate's file size).
    /// The movie's frame as Save… writes it: what an H.264 level must
    /// hold (VideoEncodingRows greys the levels too small for it).
    var exportFrame: (width: Int, height: Int)? {
        guard let a = currentAsset, a.kind == "video" else { return nil }
        let s = canvasSize(of: a)
        return s.width > 0 && s.height > 0 ? s : nil
    }

    var exportSeconds: Double? {
        guard let a = currentAsset else { return nil }
        if a.isTimeline, let n = a.timeline ?? a.length,
           let r = a.compositionRate {
            return Double(n) / r.fps
        }
        return a.info?.seconds
    }

    /// What Save… offers for the image or video on screen: its own file
    /// and the exports for its kind. An adjusted picture's own file would
    /// drop its adjustments, so it offers the exports only -- they apply
    /// them as the file is made.
    var exportChoices: [ExportChoice] {
        guard let a = currentAsset,
              ["image", "video", "audio"].contains(a.kind) else { return [] }
        let exports = ExportChoice.allCases.filter {
            $0 != .original && $0.kind == a.kind
        }
        return currentAdjusted ? exports : [.original] + exports
    }

    /// Save…'s name for what is on the stage: "Save Audio…", "Save
    /// Video…" or "Save Image…" -- and its panel's title.
    /// The File menu's export of what is on the stage (Save is the
    /// project's).
    var saveItemTitle: String {
        switch currentAsset?.kind {
        case "audio": String(localized: "Export Audio…")
        case "video": String(localized: "Export Video…")
        default: String(localized: "Export Image…")
        }
    }

    var savePanelTitle: String {
        switch currentAsset?.kind {
        case "audio": String(localized: "Save Audio")
        case "video": String(localized: "Save Video")
        default: String(localized: "Save Image")
        }
    }

    /// What the save panel's Prompt and Seed would write for what is on
    /// the stage: the one generation it shows (the core's made_from), nil
    /// for none or several -- a picture's or a clip's only.
    var exportMadeFrom: MadeFrom? {
        guard let core, let projectId, let a = currentAsset,
              ["image", "video"].contains(a.kind) else { return nil }
        return core.madeFrom(project: projectId, asset: a.id)
    }

    /// Save the image or video on screen to `dest`: its own file (or what
    /// is shown, adjusted), or exported as `choice` -- a job; the banner
    /// says when it is saved. `quality`: a JPEG's, 1...100.
    /// `promptAndSeed`: the one generation it shows written in the file's
    /// description and comment (made_from) -- an export's, or a picture's
    /// own file stamped after its copy.
    func save(to dest: URL, as choice: ExportChoice, quality: Int? = nil,
              video: [String: Any]? = nil, promptAndSeed: Bool = false) {
        guard choice != .original, let asset = currentAsset else {
            saveCurrent(to: dest, promptAndSeed: promptAndSeed)
            return
        }
        // The export reads the modifiers from the project: the panels'
        // latest values first -- a clip's keyed look and marks too (a crop
        // changed just before was exported without it).
        flushPanels()
        export(asset, to: dest, as: choice, quality: quality, video: video,
               promptAndSeed: promptAndSeed, showOnStage: true)
    }

    /// `asset` exported to `dest` as `choice` -- a job of the export lane,
    /// its row in Assets -- shown on the stage as it goes where it is a
    /// clip the stage could show (`showOnStage`); the Atlas's Export too.
    func export(_ asset: AssetDTO, to dest: URL, as choice: ExportChoice,
                quality: Int? = nil, video: [String: Any]? = nil,
                promptAndSeed: Bool = false, showOnStage: Bool = false) {
        guard let core, let projectId else { return }
        var request: [String: Any] = [
            "project": projectId, "asset": asset.id,
            "format": choice.rawValue, "path": dest.path,
        ]
        if choice == .jpeg, let quality { request["quality"] = quality }
        if choice.video, let video { request["video"] = video }
        if promptAndSeed { request["prompt_and_seed"] = true }
        let r = core.exportAsset(request)
        guard r.ok, let job = r.job else {
            flash(r.message, level: .error)
            return
        }
        exportJobs[job] = dest
        reloadTasks()
        // A clip's export is long: it shows on the stage as it goes --
        // when it runs now (first among the exports: they run beside the
        // generations) and the stage watches no generation; else its row
        // in Assets shows it (a click there puts it on the stage).
        let first = tasks.first { $0.job == job }.map { $0.position == 0 }
            ?? tasks.isEmpty
        if showOnStage, asset.kind == "video", first,
           generationJob == nil {
            withAnimation(Self.motion) {
                exportShow = ExportShow(job: job,
                                        file: dest.lastPathComponent)
            }
        }
    }

    func saveCurrent(to dest: URL, promptAndSeed: Bool = false) {
        guard let a = currentAsset, let src = a.url else { return }
        let fm = FileManager.default
        try? fm.removeItem(at: dest)
        let ok = (try? fm.copyItem(at: src, to: dest)) != nil
        if !ok {
            flash(String(localized: "Could not save \(dest.lastPathComponent)"), level: .error)
            return
        }
        // A picture's own file with its prompt and seed: its metadata
        // rewritten beside the pixels' bytes (a clip's is not offered --
        // its whole file would be written again here).
        if promptAndSeed, a.kind == "image", let projectId {
            core?.stampFile(dest.path, project: projectId, asset: a.id,
                            promptAndSeed: true)
        }
    }

    nonisolated static func writePNG(_ img: CGImage, to url: URL) -> Bool {
        guard let dst = CGImageDestinationCreateWithURL(
            url as CFURL, "public.png" as CFString, 1, nil) else {
            return false
        }
        CGImageDestinationAddImage(dst, img, nil)
        return CGImageDestinationFinalize(dst)
    }

    /// Search, in simple mode: the matching rows of the composer's cards
    /// are marked, and the card with the most of them opens (the one
    /// that was open comes back when the search is cleared). The prompt
    /// marks its own matches (PromptEditor).
    func searchChanged() {
        let q = searchText.trimmingCharacters(in: .whitespaces)
        guard searchTarget == .ui else {
            // The editor's settings no longer lit: the card the search
            // opened shut again.
            if !searchHits.isEmpty { searchHits = [] }
            if searchOpenedPanel {
                withAnimation(Self.motion) { openPanel = panelBeforeSearch }
                searchOpenedPanel = false
            }
            setSearchMatches(q.isEmpty ? [] : searchTarget == .layers
                                 ? layerSearchMatches(q)
                                 : searchTarget == .atlas
                                 ? atlasSearchMatches(q)
                                 : assetSearchMatches(q),
                             keep: nil)
            revealSearchMatch()
            return
        }
        let hits = !q.isEmpty ? SettingsRow.matching(q, in: self) : []
        searchHits = Set(hits.map(\.id))
        setSearchMatches(hits.map(\.id), keep: nil)
        // The card with the most matches; the generation card on a tie.
        // A row always in view (the modality tab) opens none.
        let want: ComposerPanel? = !hits.contains { $0.panel != nil } ? nil
            : [ComposerPanel.generate, .adjust, .crop, .trim,
               .audio].max { a, b in
                hits.filter { $0.panel == a }.count
                    < hits.filter { $0.panel == b }.count
            }
        withAnimation(Self.motion) {
            if let want {
                if !searchOpenedPanel {
                    panelBeforeSearch = openPanel
                    searchOpenedPanel = true
                }
                openPanel = want
            } else if searchOpenedPanel {
                openPanel = panelBeforeSearch
                searchOpenedPanel = false
            }
        }
    }

    /// The search's matches, the current one `keep` where it is among
    /// them (else the first).
    func setSearchMatches(_ ids: [String], keep: String?) {
        searchMatches = ids
        searchMatchSet = Set(ids)
        searchIndex = keep.flatMap { k in ids.firstIndex(of: k) } ?? 0
    }

    /// The search looks through `t` now.
    func setSearchTarget(_ t: SearchTarget) {
        guard t != searchTarget else { return }
        searchTarget = t
        searchChanged()
    }

    /// The next match (‹ › and Return / ⇧Return), round from the last to
    /// the first.
    func stepSearch(_ by: Int) {
        guard !searchMatches.isEmpty else { return }
        let n = searchMatches.count
        searchIndex = ((searchIndex + by) % n + n) % n
        revealSearchMatch()
    }

    /// How a settings row is lit by the search: found, or the current one.
    func searchLevel(_ id: String) -> SearchLevel {
        guard searchTarget == .ui, searchHits.contains(id) else {
            return .none
        }
        return id == searchCurrentId ? .current : .hit
    }

    /// How a layer's or an asset's row is lit by the search.
    func searchLevel(_ id: String, _ t: SearchTarget) -> SearchLevel {
        guard searchTarget == t, searchMatchSet.contains(id) else {
            return .none
        }
        return id == searchCurrentId ? .current : .hit
    }

    /// Found again where what it looks through changed -- the layers, the
    /// assets -- the current one kept where it still is.
    func refreshSearch() {
        let q = searchText.trimmingCharacters(in: .whitespaces)
        guard searchTarget != .ui, !q.isEmpty else { return }
        setSearchMatches(searchTarget == .layers ? layerSearchMatches(q)
                         : searchTarget == .atlas ? atlasSearchMatches(q)
                         : assetSearchMatches(q),
                         keep: searchCurrentId)
    }

    /// What the search looks through changing: the stage's layers, by name
    /// and folder, or Assets.
    var searchSourceKey: String {
        switch searchTarget {
        case .ui: return ""
        case .layers:
            let s = stageStack
            return (s?.id ?? "") + (s?.layerStack.map {
                $0.id + "\u{1}" + $0.title + "\u{1}" + ($0.folder ?? "")
            }.joined(separator: "\u{2}") ?? "")
        case .assets:
            return listedAssets.map { $0.id + "\u{1}" + $0.name }
                .joined(separator: "\u{2}")
        case .atlas:
            return (atlas?.graph.nodes.map(\.id) ?? [])
                .joined(separator: "\u{2}")
                + listedAssets.map { $0.id + "\u{1}" + $0.name }
                    .joined(separator: "\u{2}")
        }
    }

    /// The layers whose name, what they show or their folder's name has
    /// every word: top first, as the timeline lists them.
    func layerSearchMatches(_ q: String) -> [String] {
        let words = Self.filterWords(q)
        return (stageStack?.layerStack ?? []).reversed().filter { l in
            Self.matches(words, in: [l.title, source(of: l)?.name,
                                     l.folder.map(layerFolderName)])
        }.map(\.id)
    }

    /// The assets whose name has every word, in Assets' order: each
    /// folder's, then those in none.
    func assetSearchMatches(_ q: String) -> [String] {
        let words = Self.filterWords(q)
        let found = listedAssets.filter { Self.matches(words, in: [$0.name]) }
        var out: [String] = []
        for f in assetFolders {
            out += found.filter { $0.folder == f.id }.map(\.id)
        }
        out += found.filter { ($0.folder ?? "").isEmpty }.map(\.id)
        return out
    }

    /// The current match shown: a settings row's card opened; a layer's
    /// timeline in the prompt's place, its folder opened, the row in
    /// sight; an asset's Assets shown, its folder opened, in sight.
    func revealSearchMatch() {
        guard let id = searchCurrentId else { return }
        switch searchTarget {
        case .ui:
            let row = SettingsRow.matching(
                searchText.trimmingCharacters(in: .whitespaces), in: self)
                .first { $0.id == id }
            guard let p = row?.panel, p != openPanel else { return }
            withAnimation(Self.motion) {
                if !searchOpenedPanel {
                    panelBeforeSearch = openPanel
                    searchOpenedPanel = true
                }
                openPanel = p
            }
        case .layers:
            if !timelineOpen && timelineAvailable { showTimeline(true) }
            if let l = stageStack?.layerStack.first(where: { $0.id == id }),
               let f = l.folder, isFolderFolded(f) {
                toggleFolderFolded(f)
            }
        case .assets:
            if let f = asset(id: id)?.folder, closedFolders.contains(f) {
                closedFolders.remove(f)
            }
            if !inspectorOpen || inspectorTab != .assets {
                withAnimation(Self.motion) {
                    inspectorOpen = true
                    inspectorTab = .assets
                }
            }
            assetScrollTarget = id
            assetScrollCount += 1
        case .atlas:
            atlasReveal(id)
        }
    }

    /// Decode with ImageIO, keeping the file's color space (so wide-gamut
    /// and HDR stills display correctly) rather than forcing sRGB.
    /// A still as it DISPLAYS: turned by its EXIF orientation, as the core
    /// turns a picture it feeds a model (media/model-input.mm) -- or a
    /// turned photo would not line up with what was made from it.
    /// A small copy of a picture file, its long edge `maxPixels`.
    nonisolated static func thumbnailImage(_ url: URL,
                                           maxPixels: Int) -> CGImage? {
        guard let src = CGImageSourceCreateWithURL(url as CFURL, nil) else {
            return nil
        }
        return CGImageSourceCreateThumbnailAtIndex(src, 0, [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceThumbnailMaxPixelSize: maxPixels,
        ] as CFDictionary)
    }

    nonisolated static func loadImage(_ url: URL) -> CGImage? {
        guard let src = CGImageSourceCreateWithURL(url as CFURL, nil) else {
            return nil
        }
        let props = CGImageSourceCopyPropertiesAtIndex(src, 0, nil)
            as? [CFString: Any]
        let orientation = (props?[kCGImagePropertyOrientation] as? NSNumber)?
            .intValue ?? 1
        if orientation != 1,
           let w = props?[kCGImagePropertyPixelWidth] as? Int,
           let h = props?[kCGImagePropertyPixelHeight] as? Int {
            // The thumbnail path turns it; at the full size it is the
            // whole picture.
            let opts: [CFString: Any] = [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceCreateThumbnailWithTransform: true,
                kCGImageSourceThumbnailMaxPixelSize: max(w, h),
                kCGImageSourceShouldCacheImmediately: true,
                kCGImageSourceShouldAllowFloat: true,
            ]
            if let img = CGImageSourceCreateThumbnailAtIndex(
                src, 0, opts as CFDictionary) {
                return img
            }
        }
        let opts: [CFString: Any] = [
            kCGImageSourceShouldCacheImmediately: true,
            // OpenEXR and other float stills stay float -- values above
            // 1 included -- for the canvas's extended dynamic range,
            // instead of being tone-mapped into 8 or 16 bits.
            kCGImageSourceShouldAllowFloat: true,
        ]
        return CGImageSourceCreateImageAtIndex(src, 0, opts as CFDictionary)
    }
}
