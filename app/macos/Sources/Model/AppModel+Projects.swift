import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: Navigation and projects: opened, made, composed.

extension AppModel {
    // MARK: - Navigation

    /// ☰ in the title bar (⌃⌘N, View › Hide Navigation): the navigation
    /// bar hidden or shown again -- the window widened for it where it is
    /// narrower than the editor and the bar need.
    func toggleNav() {
        withAnimation(Self.motion) { navOpen.toggle() }
        fitWindowToNav()
    }

    /// The bar shown in a window at its least: wider by the bar, kept on
    /// the screen. Hidden, the window keeps its width.
    func fitWindowToNav() {
        guard navOpen, let win = editorWindow else { return }
        let room = win.screen?.visibleFrame ?? win.frame
        var f = win.frame
        let need = min(windowMinWidth, room.width)
        guard f.width < need - 0.5 else { return }
        f.size.width = need
        f.origin.x = min(max(f.origin.x, room.minX), room.maxX - need)
        win.setFrame(f, display: true, animate: win.isVisible)
    }

    /// A screen, from the navigation bar's tabs -- the editor to edit:
    /// view-only ends.
    func show(_ s: AppScreen) {
        guard s == screen || !refusedForColorTarget() else { return }
        let was = screen
        // The Agent's: where the person is, read before the screen goes.
        var kept: [String: Any]?
        if s == .agent && was != .agent {
            guard canEnterAgentScreen else { return }
            kept = agentStage
        }
        if s == .editor { setViewOnly(false) }
        // The Gen screen is the editor's own: left for any tab but its.
        leaveGen()
        if s != .atlas { leaveAtlas() }
        // The screen first, the box's target after: switching the target
        // lays the text views out at once -- a pass in which the views read
        // the screen; read before it changed, the navigation bar kept
        // the old tab lit beside the new page.
        withAnimation(Self.motion) { screen = s }
        if let kept { enterAgentScreen(kept: kept) }
        if was == .agent && s != .agent { leaveAgentScreen() }
        if s == .atlas { reloadAtlas(force: true) }
        if s == .trainer { trainer.reload() }
    }

    /// The navigation bar's View tab: the editor, view-only.
    func showViewOnly() {
        let was = screen
        leaveGen()
        leaveAtlas()
        withAnimation(Self.motion) { screen = .editor }
        if was == .agent { leaveAgentScreen() }
        setViewOnly(true)
    }

    func toggleViewOnly() { setViewOnly(!viewOnly) }

    /// ⌘1 ⌘2 ⌘3 ⌘4 (⇧⌘P the Agent's too): the prompt box for that target
    /// -- the editor shown, view only and the timeline left, the box's
    /// target switched, the keyboard in its words. A box that comes back
    /// for it (view only ending, the timeline going) takes the keyboard
    /// as it appears.
    func focusPrompt(_ m: Modality) {
        guard targetEnabled(m), closingTasks == nil,
              fleetServing == nil, m.isAgentic || !agentHolds
        else { return }
        if screen != .editor { show(.editor) }
        setViewOnly(false)
        viewOnlyEnded = nil
        if timelineOpen { showTimeline(false) }
        if m != modality {
            withAnimation(Self.motion) { setModality(m) }
        }
        editorWindow?.makeKeyAndOrderFront(nil)
        if let tv = promptBox, let w = tv.window, tv.isEditable {
            w.makeFirstResponder(tv)
        }
    }

    /// ⇧⌘P: the PROMPT box, the keyboard in it to type. With the timeline
    /// in its place, the prompt back as it was -- its target kept -- (the
    /// key of the timeline's switch back, shown on it under ⌘?); else the
    /// Agent's box (View › Agent Prompt). The key monitor's: a menu item
    /// takes one key.
    func promptKey(_ e: NSEvent) -> Bool {
        let mods = e.modifierFlags.intersection(.deviceIndependentFlagsMask)
            .subtracting([.numericPad, .function, .capsLock])
        guard mods == [.command, .shift],
              e.keyCode == 35
                || e.charactersIgnoringModifiers?.lowercased() == "p",
              closingTasks == nil, fleetServing == nil
        else { return false }
        if !e.isARepeat {
            focusPrompt(composerShowsTimeline ? modality : .agent)
        }
        return true
    }

    /// A NEW project -- File › New…, New Anonymous Project, Start Over --
    /// is made to be worked on: shown in the editor, the Log screen left
    /// and view only ended. What view only put away was the project
    /// before's: it stays away. The prompt box takes the keyboard as it
    /// comes, as at any start.
    func showEditorForNewProject() {
        viewOnlyPutAway = nil
        show(.editor)
        viewOnlyEnded = nil
    }

    /// VIEW ONLY on or off (`viewOnly`). On: the Prompt Editor left, the
    /// markup's selection let go and its toolbar put away, the keyboard
    /// taken from the text it was in (the box goes); off: those back as
    /// they were.
    func setViewOnly(_ on: Bool) {
        guard on != viewOnly else { return }
        if on {
            viewOnlyPutAway = (markupOpen, promptImmersive)
            if markupOpen { commitSelection() }
            editorWindow?.makeFirstResponder(nil)
            withAnimation(Self.motion) {
                if promptImmersive { exitImmersivePrompt() }
                markupOpen = false
                viewOnly = true
            }
        } else {
            let back = viewOnlyPutAway
            viewOnlyPutAway = nil
            viewOnlyEnded = Date()
            withAnimation(Self.motion) {
                viewOnly = false
                if back?.markup == true { markupOpen = true }
            }
            if back?.immersive == true, !promptImmersive {
                withAnimation(Self.motion) { enterImmersivePrompt() }
            }
        }
    }

    /// TAB toggles VIEW ONLY where nothing in the editor's window takes
    /// keys: no text, list, control or focused Assets list has the
    /// keyboard -- where Tab would move the focus, it still does. Plain
    /// Tab; ⇧Tab is left to the window.
    func viewOnlyKey(_ e: NSEvent) -> Bool {
        guard e.keyCode == 48, screen == .editor, fleetServing == nil,
              let w = e.window, !(w is NSPanel),
              editorWindow == nil || w === editorWindow else { return false }
        let mods = e.modifierFlags.intersection(.deviceIndependentFlagsMask)
            .subtracting([.numericPad, .function, .capsLock])
        guard mods.isEmpty, !assetListFocused else { return false }
        let fr = w.firstResponder
        if fr is NSText || fr is NSTableView || fr is NSOutlineView
            || fr is NSCollectionView || fr is NSControl
            // The planner's timeline plays the plan (its own keys).
            || fr is PlannerTimelineView { return false }
        if !e.isARepeat { toggleViewOnly() }
        return true
    }

    // MARK: - Projects

    func openProject(path: String, createIfMissing: Bool = false) {
        guard let core else { return }
        // Open in another window: that one, in front -- a project is
        // shown in one window at a time.
        if let other = EditorWindows.shared.model(showing: path,
                                                  except: self) {
            other.bringToFront()
            return
        }
        var r = core.openProject(path: path)
        if !r.ok && createIfMissing {
            let name = URL(fileURLWithPath: path)
                .deletingPathExtension().lastPathComponent
            r = core.createProject(path: path, name: name)
        }
        guard r.ok, let id = r["project"] as? String else {
            note("error", String(localized: "Could not open \(path): \(r.message)"))
            flash(String(localized: "Could not open \(path): \(r.message)"), level: .error)
            return
        }
        // The project before goes (its changes were saved, or let go, by
        // confirmClose).
        if let before = projectId, before != id {
            retireProject(before, path: projectPath, anonymous: isAnonymous)
            withAnimation(Self.motion) { resetSession() }
        }
        projectId = id
        projectPath = path
        isAnonymous = false
        refreshDocument()
        loadGuides()
        // What the open found.
        if r["recovered"] as? Bool == true {
            flash(String(localized: "Your unsaved changes were restored. Revert to Saved goes back to the saved version."))
        }
        if let missing = r["missing_extensions"] as? [[String: Any]],
           !missing.isEmpty {
            let names = missing.map {
                ($0["name"] as? String) ?? ($0["id"] as? String) ?? ""
            }.joined(separator: ", ")
            flash(String(localized: "This project uses extensions that aren't installed (\(names)): their parts are skipped, and kept for the next save."), level: .warning)
        }
        projectName = r["name"] as? String
            ?? URL(fileURLWithPath: path).deletingPathExtension()
                .lastPathComponent
        restoreWindowSize()
        reloadAssets()
        // Its work, as it was left: the project's composition -- still,
        // its player where the last Save left it, a timeline in the
        // timeline (not the prompt).
        if let view = projectViews.first {
            putOnStage(view)
            restorePlayhead(on: view)
            showTimeline(view.isTimeline)
        }
        // In the mode it was left in (Gen, Edit, View, Atlas).
        restoreProjectMode()
    }

    /// A Valtz project (its package), as a drop names it.
    nonisolated static func isProjectFile(_ u: URL) -> Bool {
        u.isFileURL && u.pathExtension.lowercased() == "valtz"
    }

    /// A project dropped on the window: opened once the drop is over (an
    /// alert inside the drag would hold the Finder), the one open saved
    /// or let go first -- as the Finder's double-click opens one. The
    /// project already open stays as it is.
    func openDropped(_ url: URL) {
        Task { @MainActor [weak self] in
            guard let self else { return }
            if !isAnonymous, projectId != nil,
               url.standardizedFileURL.path
                   == URL(fileURLWithPath: projectPath).standardizedFileURL
                       .path {
                return
            }
            // Open in another window: that one comes to the front.
            if let other = EditorWindows.shared.model(showing: url.path,
                                                      except: self) {
                other.bringToFront()
                return
            }
            closeProject(.open) { [weak self] in
                self?.rememberPanel(.project, chose: url)
                self?.openProject(path: url.path)
            }
        }
    }

    /// The PROJECT's composition (DESIGN §6a; core project_composition) --
    /// what the stage shows of the work: one, or none until the first
    /// result or a setup.
    var projectViews: [AssetDTO] {
        assets.filter(\.isProject)
    }

    func isProjectView(_ id: String) -> Bool {
        assets.contains { $0.id == id && $0.isProject }
    }

    /// The project set up from the inspector (Information › Project): a
    /// still or a timeline, `width` x `height` (0 x 0: sound alone) --
    /// the project's composition from now on; the old one stays an asset.
    func newProjectComposition(still: Bool, width: Int, height: Int) {
        guard let core, let projectId else { return }
        let r = core.assetOp(project: projectId, "new-composition", [
            "still": still, "width": width, "height": height,
            "as_project": true, "name": projectName,
        ])
        guard r.ok, let id = r["asset"] as? String else {
            flash(r.message, level: .error)
            return
        }
        reloadAssets()
        if let a = asset(id: id) { putOnStage(a) }
    }

    /// That composition the project's.
    func useAsProject(_ a: AssetDTO) {
        guard let core, let projectId, a.isComposition else { return }
        // Resized before (its canvas then made its frame): its layers'
        // places may move, the panels' values written first.
        flushPanels()
        let r = core.assetOp(project: projectId, "project", ["asset": a.id])
        if !r.ok { flash(r.message, level: .error) }
        reloadAssets()
        if let doc = asset(id: a.id) {
            putOnStage(doc)
        }
    }

    /// A FLAT asset of `a` as it is drawn (a picture, a movie, a sound):
    /// made off the main thread -- a long timeline is encoded.
    func flattenAsset(_ a: AssetDTO) {
        guard let core, let projectId else { return }
        let name = String(localized: "\(a.name), flattened")
        flash(String(localized: "Flattening \(a.name)…"))
        Task { @MainActor [weak self] in
            let r = await Task.detached {
                core.assetOp(project: projectId, "flatten",
                             ["asset": a.id, "name": name])
            }.value
            guard let self else { return }
            if !r.ok { self.flash(r.message, level: .error) }
            self.reloadAssets()
        }
    }

    /// The layer showing a composition, decomposed: that composition's
    /// layers in its place, its placement and time carried over.
    func decomposeLayer(_ id: String) {
        layerOp("decompose", id)
        if let stack = stageStack, !stack.layerStack.contains(where: {
            $0.id == selectedLayer
        }) {
            selectedLayer = ""
            selectedLayers = []
        }
    }

    /// The layer shows a composition (a still, a timeline): it can be
    /// decomposed.
    func showsComposition(_ layer: LayerDTO) -> Bool {
        guard let s = layer.source else { return false }
        return asset(id: s)?.isComposition == true
    }

    /// What a layer shows, as the asset it is.
    func source(of layer: LayerDTO) -> AssetDTO? {
        layer.source.flatMap { s in asset(id: s) }
    }

    /// A change to what the stage shows goes to a COMPOSITION (DESIGN
    /// §6a): a flat or generated asset there is first wrapped in its
    /// edited copy -- the same picture, clip or sound -- which the stage
    /// shows from then on; the original never changes.
    func composedTarget(_ id: String) -> String {
        guard let a = asset(id: id), !a.isDrawn,
              a.kind == "image" || a.kind == "video" || a.kind == "audio",
              let core, let projectId else { return id }
        let r = core.assetOp(project: projectId, "modify", [
            "asset": id,
            "name": String(localized: "\(a.name), edited"),
        ])
        guard r.ok, let made = r["asset"] as? String else {
            note("error", r.message)
            return id
        }
        reloadAssets()
        if stageAssetId == id { stageAssetId = made }
        return made
    }

    func createProject(at url: URL) {
        guard let core else { return }
        let r = core.createProject(
            path: url.path,
            name: url.deletingPathExtension().lastPathComponent)
        if r.ok {
            openProject(path: url.path)
            showEditorForNewProject()
        } else {
            note("error", r.message)
        }
    }

    /// The list read again where it holds linked originals: their states
    /// on disk are read with it.
    func recheckLinks() {
        if assets.contains(where: \.linked) { reloadAssets(force: true) }
    }

    /// `force`: read whatever the project's revision -- a linked
    /// original's state on disk is no record of it.
    func reloadAssets(force: Bool = false) {
        guard let core, let projectId else { return }
        if !force, let read = assetsRead,
           core.assetsRevision(project: projectId) == read {
            return
        }
        let (got, r) = core.assets(project: projectId)
        // Never quietly: a list that cannot be read leaves every new
        // result unfindable, and each one looks failed.
        guard r.ok else {
            note("error", String(localized: "Could not read the project's assets: \(r.message)"))
            return
        }
        guard let got else {
            note("error", String(localized: "Could not read the project's assets: \(String(localized: "unexpected data"))"))
            return
        }
        var list = got.assets
        assetsRead = got.revision
        // A layer showing a MARKUP carries its content, as the markup
        // toolbar and the layer rows read it -- its objects as the list
        // brought them (a few hundred), else the app's own copy of them,
        // fetched only when its stamp is new (markupCopies).
        var markups: [String: MarkupDTO] = [:]
        for i in list.indices where list[i].isMarkupAsset {
            guard var m = list[i].markup else { continue }
            m.objects = copiedObjects(list[i].id, m)
            list[i].markup = m
            markups[list[i].id] = m
        }
        if !markups.isEmpty {
            for i in list.indices where list[i].isComposition {
                guard var ls = list[i].layers else { continue }
                for j in ls.indices {
                    if let s = ls[j].source, let m = markups[s] {
                        ls[j].markup = m
                    }
                }
                list[i].layers = ls
            }
        }
        assets = list
        assetFolders = got.folders
        healPromptRow()
        reloadHistory()
        reloadOutput()
        if screen == .atlas { reloadAtlas() }
        // A picture to edit adjusted before its import finished: record
        // it now that it is an asset.
        if adjustsBase, let url = stageBaseURL,
           let a = asset(forFile: url), a.adjustments != adjustments {
            persistAdjustments()
        }
        if adjustsBase, let url = stageBaseURL,
           let a = asset(forFile: url), a.crop != crop {
            persistCrop()
        }
    }

    /// The objects of markup `id` as `m` says they are now: those the list
    /// brought, kept as the copy; else the copy of that stamp -- the app's
    /// own edits keep it up (followPatch) -- else fetched and kept.
    func copiedObjects(_ id: String, _ m: MarkupDTO) -> [MarkupObject] {
        if m.inline {
            markupCopies[id] = (m.stamp, m.objects)
            return m.objects
        }
        if let c = markupCopies[id], c.stamp == m.stamp { return c.objects }
        guard let core, let projectId else { return [] }
        let r = core.assetOp(project: projectId, "markup-objects",
                             ["asset": id])
        guard r.ok else {
            note("error", r.message)
            return []
        }
        // One object the app cannot read dropped, not the list.
        let objects = DTO.decode(MarkupDTO.self, ["objects": r["objects"]
                                                  ?? []])?.objects ?? []
        markupCopies[id] = ((r["stamp"] as? String) ?? m.stamp, objects)
        return objects
    }

    /// A patch's reply (the core's patch-objects) laid on the copy of
    /// markup `id`: the changed objects in their places, new ones on top,
    /// the removed gone -- as the core laid them. Kept under the stamp it
    /// gives when the count agrees; else the copy dropped (fetched again).
    func followPatch(_ id: String, _ r: CoreReply) {
        guard let old = markupCopies[id], let stamp = r["stamp"] as? String,
              let count = (r["count"] as? NSNumber)?.intValue else {
            markupCopies[id] = nil
            return
        }
        let changed = DTO.decode(MarkupDTO.self, ["objects": r["objects"]
                                                  ?? []])?.objects ?? []
        let gone = Set((r["removed"] as? [String]) ?? [])
        var objects = gone.isEmpty ? old.objects
            : old.objects.filter { !gone.contains($0.id) }
        var at = Dictionary(objects.indices.map { (objects[$0].id, $0) }) {
            a, _ in a
        }
        for o in changed {
            if let i = at[o.id] {
                objects[i] = o
            } else {
                at[o.id] = objects.count
                objects.append(o)
            }
        }
        markupCopies[id] = objects.count == count ? (stamp, objects) : nil
    }

    /// `placement`: "copy" for files Valtz made (DroppedMedia), deleted
    /// after -- a clip would be linked in place. The import's job.
    @discardableResult
    func importFiles(_ urls: [URL], placement: String? = nil) -> String? {
        // A project's own file -- a result dragged from the stage into the
        // prompt -- is that asset already: nothing to import.
        let fresh = urls.filter { asset(forFile: $0) == nil }
        guard let core, let projectId, !fresh.isEmpty else { return nil }
        // An import ADDS: let through while an agent works, as the core's
        // hold lets it -- a picture attached to a chat's words beside the
        // agent with Valtz's tools (DESIGN §9b).
        // A movie that may hold several audio tracks: read first, and
        // asked which one to keep where it does (importAskingTrack).
        let asks = fresh.filter(Self.mayHoldAudioTracks)
        for u in asks { importAskingTrack(u, placement: placement) }
        let now = fresh.filter { !Self.mayHoldAudioTracks($0) }
        guard !now.isEmpty else { return nil }
        var req: [String: Any] = ["project": projectId,
                                  "paths": now.map { $0.path }]
        if let placement { req["placement"] = placement }
        let r = core.importFiles(req)
        if !r.ok {
            note("error", r.message)
            flash(r.message, level: .error)
        }
        let job = r["job"] as? String
        if let job { for u in now { importJobs[u.path] = job } }
        return job
    }

    /// A movie -- a QuickTime or MPEG-4 file, a Matroska, a WebM, an
    /// AVI -- whose audio tracks are read before it is imported.
    nonisolated static func mayHoldAudioTracks(_ url: URL) -> Bool {
        if remuxKind(url) == "video" { return true }
        return ["mov", "mp4", "m4v"].contains(url.pathExtension.lowercased())
    }

    /// `url` imported once its audio tracks are read -- a Matroska's
    /// streams copied first, which takes a while for a long one: said --
    /// the person asked which to keep where there are several (Cancel:
    /// not imported, said).
    func importAskingTrack(_ url: URL, placement: String?) {
        guard let core, let projectId else { return }
        importsAsking.insert(url.path)
        let slow = Self.remuxKind(url) != nil
        if slow {
            flash(String(localized: "Reading the audio tracks of \(url.lastPathComponent)…"))
        }
        Task { @MainActor [weak self] in
            let path = url.path
            let r = await Task.detached {
                core.assetOp(project: projectId, "audio-tracks",
                             ["path": path])
            }.value
            guard let self else { return }
            let tracks = DTO.decode([AudioTrackDTO].self, r["tracks"]) ?? []
            if slow, self.notice?.text.hasSuffix(url.lastPathComponent + "…")
                == true {
                self.dismissNotice()
            }
            var choice: Int? = -1
            if tracks.count > 1 {
                choice = await self.askAudioTrack(url, tracks)
            }
            defer { self.importsAsking.remove(path) }
            guard let choice else {
                self.flash(String(localized: "Not imported: \(url.lastPathComponent)"))
                return
            }
            // Unreadable here: the import says why, as for any file.
            var req: [String: Any] = ["project": projectId, "paths": [path]]
            if let placement { req["placement"] = placement }
            if choice >= 0 { req["audio_tracks"] = [path: choice] }
            let j = core.importFiles(req)
            if !j.ok {
                self.flash(j.message, level: .error)
            } else if let job = j["job"] as? String {
                self.importJobs[path] = job
            }
        }
    }

    /// The floating card's question: which audio track (nil: Cancel).
    func askAudioTrack(_ url: URL, _ tracks: [AudioTrackDTO]) async -> Int? {
        // One question at a time: the next waits for the one before.
        while audioTrackAsk != nil {
            try? await Task.sleep(for: .milliseconds(200))
        }
        return await withCheckedContinuation { c in
            audioTrackAnswer = c
            withAnimation(Self.motion) {
                audioTrackAsk = AudioTrackAsk(file: url, tracks: tracks)
            }
        }
    }

    func answerAudioTrack(_ index: Int?) {
        let c = audioTrackAnswer
        audioTrackAnswer = nil
        withAnimation(Self.motion) { audioTrackAsk = nil }
        c?.resume(returning: index)
    }

    /// The assets files become as their import lands, in their order:
    /// polled, as a drop on the stage waits for its file, until each has
    /// one, the import failed, or a minute went by (nil for those).
    func importedAssets(_ files: [URL], job: String?) async -> [String?] {
        var quiet = 0
        while true {
            let ids = files.map { asset(forFile: $0)?.id }
            if !ids.contains(nil) { return ids }
            // Each file still to come: asked about, or its import (this
            // one's, or its own after its tracks were chosen) under way.
            // A long import is waited for whole -- a minute's cap left a
            // long clip out of Gen's tray.
            let waiting = files.indices.filter { ids[$0] == nil }.contains {
                let p = files[$0].path
                if importsAsking.contains(p) { return true }
                guard let j = importJobs[p] ?? job,
                      let s = jobs[j]?.state else { return false }
                return s != "failed" && s != "cancelled"
                    && s != "finished"
            }
            quiet = waiting ? 0 : quiet + 1
            // Nothing under way for a second and a half: what came, came
            // (a finished job's asset reaches the list a moment later).
            if quiet > 15 { return ids }
            try? await Task.sleep(for: .milliseconds(100))
        }
    }

    /// What a drop made a file of (DroppedMedia: a promised file, bytes,
    /// a download) into the project: imported as COPIES, the files
    /// deleted once they are assets (or failed); then `then` with the
    /// assets, in order. `folder`: put in that folder of Assets.
    func importMade(_ files: [URL], into folder: String? = nil,
                    then: @escaping @MainActor ([String]) -> Void = { _ in }) {
        guard !files.isEmpty else { return }
        let job = importFiles(files, placement: "copy")
        Task { @MainActor [weak self] in
            let ids = await self?.importedAssets(files, job: job) ?? []
            files.forEach(DroppedMedia.discard)
            let got = ids.compactMap { $0 }
            guard let self else { return }
            if let folder, !folder.isEmpty {
                for id in got { self.moveAsset(id, to: folder) }
            }
            then(got)
        }
    }

    /// Words dropped on Assets -- a passage out of a browser, a text
    /// file's -- kept as TEXT assets (prompts: Use in Prompt puts one in
    /// the box), each named by `names` where it has one.
    @discardableResult
    func addTextAssets(_ texts: [String], names: [String?] = [],
                       into folder: String? = nil) -> [String] {
        guard let core, let projectId else { return [] }
        var made: [String] = []
        for (i, t) in texts.enumerated() {
            var req: [String: Any] = ["project": projectId, "prompt": t]
            if i < names.count, let n = names[i], !n.isEmpty {
                req["prompt_name"] = n
            }
            let r = core.capturePrompt(req)
            if !r.ok {
                flash(r.message, level: .error)
                continue
            }
            if let id = r["asset"] as? String { made.append(id) }
        }
        reloadAssets()
        if let folder, !folder.isEmpty {
            for id in made { moveAsset(id, to: folder) }
        }
        return made
    }

    /// The imported asset for a dropped file, once its import finished.
    /// The prompt row's items that name an asset this project no longer
    /// has -- an undo, a redo or Revert to Saved took away the asset an
    /// item was given (a picture from Assets, the stage captured into the
    /// prompt, Continue's guide, a row picture's own edited copy) -- found
    /// again by their file: an edited copy's file is its original's, a
    /// file imported is its asset. One no asset holds leaves the row,
    /// said. Start sent the id regardless, and the core refused it
    /// ("recipe input 'reference' refers to a missing asset", reported on
    /// a Ref2VA clip). Items still importing name none and are left alone.
    func healPromptRow() {
        guard !assets.isEmpty || !promptAttachments.isEmpty else { return }
        let here = Set(assets.map(\.id))
        var list = promptAttachments
        var gone: [PromptAttachment] = []
        var changed = false
        for i in list.indices {
            guard let a = list[i].asset, !here.contains(a) else { continue }
            changed = true
            if let found = asset(forFile: list[i].url) {
                list[i].asset = found.id
                list[i].ownCopy = false
            } else {
                gone.append(list[i])
            }
        }
        guard changed else { return }
        let goneIds = Set(gone.map(\.id))
        list.removeAll { goneIds.contains($0.id) }
        withAnimation(Self.motion) { promptAttachments = list }
        for g in gone {
            if focusedReference == g.id { endActivation(restore: true) }
            referenceThumbs[g.id] = nil
        }
        promptChanged()
        if !gone.isEmpty {
            let names = gone.map(\.url.lastPathComponent)
                .joined(separator: ", ")
            flash(String(localized: "\(names) is no longer in this project, and left the prompt."), level: .warning)
        }
    }

    func asset(forFile url: URL) -> AssetDTO? {
        let path = url.standardizedFileURL.path
        func same(_ p: String?) -> Bool {
            guard let p, !p.isEmpty else { return false }
            return URL(fileURLWithPath: p).standardizedFileURL.path == path
        }
        // What was imported from there, or the asset whose media it is
        // (a result, dragged in from the stage).
        return assets.last { same($0.sourcePath) || same($0.path) }
    }
}
