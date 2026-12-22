import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: The project as a document (DESIGN §5b): undo, closing
// with tasks under way, the window kept per project.

extension AppModel {
    // MARK: - The project as a document (DESIGN §5b)

    /// What the core says of the project as a document: unsaved changes,
    /// whether it has a file yet, what Undo and Redo would do (a command's
    /// kind).
    struct DocumentState: Equatable {
        var dirty = false
        var untitled = false
        var undo: String?
        var redo: String?
        /// An agent at work on it holds it: read-only to the person.
        var agent = false
        /// The files it uses that are not there -- an original moved or
        /// on a drive not connected, a blob gone from the package
        /// (Project::missing_media): read-only too, to be looked at.
        var missing: [MissingMedia] = []
        /// Its file locked (the Finder's Locked): every change refused --
        /// the alert asks to unlock it or duplicate it (ProjectFile.swift).
        var locked = false
        /// Saved by itself: "off", "generation", "5m", "1m".
        var autosave = "off"
    }

    /// A file the project uses that is missing (the core's
    /// "missing_media").
    struct MissingMedia: Equatable, Hashable {
        var asset: String
        var name: String
        var path: String
        var how: String   // "original" | "blob"
    }

    /// THE AGENT AT WORK on the project (DESIGN §9b): a session of its --
    /// thinking, acting, waiting for its pictures or the person's word,
    /// paused -- holds it, and the core refuses the person's changes
    /// until it is done or stopped (kAgentAtWork). The editor is
    /// READ-ONLY meanwhile: what would change the project is put away or
    /// greyed -- markup, the panels, the other prompts, undo, drops,
    /// edits in Layers, Assets, the timeline and Information -- while
    /// what only looks goes on: the stage, its pages and transport, zoom,
    /// the compare, Assets and Layers to look through, the agent's own
    /// box and card.
    ///
    /// A project whose FILES ARE MISSING -- copied from another Mac
    /// without them, an original's drive not connected -- is held alike:
    /// open to be looked at (drawn without them), not changed, until they
    /// are back and it is opened again (the core's kProjectMissingMedia).
    var agentHolds: Bool { document.agent || missingHolds }

    /// Files it uses are missing: read-only (above), the agent aside.
    var missingHolds: Bool { !document.missing.isEmpty }

    /// Something would change the project: refused before the core is
    /// asked while an agent holds it, said once in a notice.
    func refusedForAgent() -> Bool {
        guard agentHolds else { return false }
        if document.agent {
            flash(String(localized: "The agent is working on this project: look around freely; changes wait until it is done, or stopped."), level: .warning)
        } else {
            flash(missingNotice, level: .warning)
        }
        return true
    }

    /// What a project with missing files says: how many, the first, and
    /// that it is looked at, not changed.
    var missingNotice: String {
        let n = document.missing.count
        let first = document.missing.first.map {
            URL(fileURLWithPath: $0.path).lastPathComponent
        } ?? ""
        return n == 1
            ? String(localized: "A file this project uses is missing (\(first)): it can be looked at, not changed. Reconnect it and open the project again.")
            : String(localized: "\(n) files this project uses are missing (\(first), …): it can be looked at, not changed. Reconnect them and open the project again.")
    }

    /// The agent took the project: what was open to change it goes -- the
    /// markup toolbar, the panels, the timeline's scissors -- and the box
    /// is the agent's.
    func agentTookProject() {
        withAnimation(Self.motion) {
            if markupOpen { markupOpen = false }
            openPanel = nil
            timelineCutting = false
            if modality != .agent { setModality(.agent) }
        }
    }

    /// project.changed: the state the core keeps.
    func documentChanged(_ p: [String: Any]) {
        guard let id = p["project"] as? String, id == projectId else { return }
        let next = DocumentState(
            dirty: p["dirty"] as? Bool ?? false,
            untitled: p["untitled"] as? Bool ?? false,
            undo: Self.commandKind(p["undo"]),
            redo: Self.commandKind(p["redo"]),
            agent: p["agent"] as? Bool ?? false,
            missing: (p["missing_media"] as? [[String: Any]] ?? []).map {
                MissingMedia(asset: $0["asset"] as? String ?? "",
                             name: $0["name"] as? String ?? "",
                             path: $0["path"] as? String ?? "",
                             how: $0["how"] as? String ?? "")
            },
            locked: p["locked"] as? Bool ?? false,
            autosave: p["autosave"] as? String ?? "off")
        let took = next.agent && !document.agent
        // Its files missing from the first: what would change it put away,
        // and said once (the open's notice).
        let lacking = !next.missing.isEmpty && document.missing.isEmpty
        if next != document { document = next }
        if took { agentTookProject() }
        if lacking { missingTookProject() }
    }

    /// Files the project uses are missing: what was open to change it
    /// goes -- the markup toolbar, the panels, the scissors -- and the
    /// notice says what is missing.
    func missingTookProject() {
        withAnimation(Self.motion) {
            if markupOpen { markupOpen = false }
            openPanel = nil
            timelineCutting = false
        }
        note("warning", missingNotice)
        flash(missingNotice, level: .warning)
    }

    /// The state asked for (after an open, a save).
    func refreshDocument() {
        guard let core, let projectId else {
            document = DocumentState()
            return
        }
        let r = core.projectState(projectId)
        if r.ok, let st = r["state"] as? [String: Any] {
            documentChanged(st)
        }
    }

    /// What a panel has still to write: written, so it is part of what is
    /// saved -- or undone.
    func flushPanels() {
        persistAdjustments()
        persistCrop()
        if clipOnStage {
            persistClipTracks()
            persistTrim()
        } else if pagedOnStage {
            persistClipTracks()
        }
    }

    /// The project's history, a step back (or forward).
    func undoProject() { stepHistory(forward: false) }

    func redoProject() { stepHistory(forward: true) }

    func stepHistory(forward: Bool) {
        guard let core, let projectId else { return }
        guard !refusedForAgent() else { return }
        guard !historyBusy else {
            flash(String(localized: "Wait for the work in progress to finish."), level: .warning)
            return
        }
        flushPanels()
        let r = forward ? core.redo(project: projectId)
                        : core.undo(project: projectId)
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        syncAfterHistory()
    }

    /// The stage and the panels as the project now is -- after an undo, a
    /// redo, a revert, or a job that changed it (an upscale's swap).
    /// Nothing the panels held before is written back, now or by a save
    /// still waiting.
    func syncAfterHistory() {
        persistTask?.cancel()
        persistTask = nil
        cropPersistTask?.cancel()
        cropPersistTask = nil
        clipKeysPersistTask?.cancel()
        clipKeysPersistTask = nil
        trimPersistTask?.cancel()
        trimPersistTask = nil
        let before = stageAssetId.flatMap { id in
            asset(id: id)
        }
        reloadAssets()
        refreshDocument()
        deselectHiddenLayer()
        // The markup selection as the project now has it (a drawing's
        // move or placing undone).
        syncMarkupSelection()
        // Reverted: the guides as saved.
        loadGuides()
        // The plan open, as it now is.
        planner.reload()
        guard let id = stageAssetId,
              let a = asset(id: id) else {
            // What was on the stage is gone: the project's work, or
            // nothing.
            if let view = projectViews.first {
                putOnStage(view)
            } else {
                clearStage()
            }
            return
        }
        // Its file is another (a new take undone): shown again whole.
        if a.url != before?.url || a.kind != before?.kind {
            putOnStage(a)
            return
        }
        // A clip's -- or a composition of sound's -- layers, tracks and
        // times as they now are: the panels hold them again (a mark or a
        // start held from before would be written back over the undo),
        // the player its new plan.
        if clipOnStage, a.kind == "video" || a.isTimeline {
            loadClipTracks(a, layer: activeLayer)
            if a.isComposition { loadTrim(a) }
            refreshStackPlan()
            return
        }
        if a.isPaged || before?.isPaged == true {
            // Its pages as they now are: the page shown kept if it is
            // still there, the tracks (or, back to one page, the values).
            stagePage = min(stagePage, a.pageCount - 1)
            if a.isPaged {
                loadClipTracks(a, layer: activeLayer)
            } else {
                adjustments = a.adjustments(layer: activeLayer)
                crop = a.crop(layer: activeLayer)
            }
            recomposite()
            return
        }
        withAnimation(Self.motion) {
            adjustments = a.adjustments(layer: activeLayer)
            crop = a.crop(layer: activeLayer)
        }
        if stageComposed {
            recomposite()
        } else {
            redrawAdjusted()
        }
    }

    /// Save (⌘S): to the project's file -- an untitled one is named first.
    func saveDocument() {
        guard let core, let projectId else { return }
        if document.untitled || isAnonymous {
            saveDocumentAs()
            return
        }
        flushPanels()
        noteWindowSize()
        noteProjectMode()
        notePlayhead()
        let r = core.saveProject(projectId)
        if !r.ok { flash(r.message, level: .error) }
        refreshDocument()
    }

    /// Save As… (⇧⌘S): a new file, the project's from now on.
    func saveDocumentAs() {
        let panel = NSSavePanel()
        panel.title = String(localized: "Save Project")
        panel.nameFieldStringValue = windowTitle + ".valtz"
        panel.allowedContentTypes = [.valtzProject]
        // Where projects were last opened or saved.
        panel.directoryURL = panelFolder(.project)
        guard panel.runModal() == .OK, let url = panel.url else { return }
        rememberPanel(.project, chose: url)
        _ = save(as: url)
    }

    /// Saved at `url` (also the snapshot hook's way).
    @discardableResult
    func save(as url: URL) -> Bool {
        guard let core, let projectId else { return false }
        flushPanels()
        noteWindowSize()
        noteProjectMode()
        notePlayhead()
        let r = core.saveProjectAs(projectId, path: url.path)
        guard r.ok else {
            flash(r.message, level: .error)
            return false
        }
        projectPath = url.path
        projectName = url.deletingPathExtension().lastPathComponent
        isAnonymous = false
        refreshDocument()
        return true
    }

    /// Revert to Saved: the project as last saved; what came since, and
    /// its history, gone.
    func revertDocument(confirm: Bool = true) {
        guard let core, let projectId, !document.untitled, !isAnonymous
        else { return }
        guard !refusedForAgent() else { return }
        if confirm {
            let alert = NSAlert()
            alert.messageText = String(localized: "Revert to the saved version of “\(projectName)”?")
            alert.informativeText = String(localized: "Your changes since it was saved will be lost, and can't be undone.")
            alert.addButton(withTitle: String(localized: "Revert"))
            alert.addButton(withTitle: String(localized: "Cancel"))
            guard alert.runModal() == .alertFirstButtonReturn else { return }
        }
        guard !isBusy else {
            flash(String(localized: "Wait for the work in progress to finish."), level: .warning)
            return
        }
        persistTask?.cancel()
        cropPersistTask?.cancel()
        let r = core.revertProject(projectId)
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        syncAfterHistory()
    }

    /// Before the project goes (another opened, a new one, a quit): its
    /// unsaved changes saved, or thrown away -- or the person cancels
    /// (false). The ANONYMOUS session is deleted when it goes, so one
    /// holding anything -- an asset, a change -- asks too: saved (Save
    /// As: named, it is kept), deleted, or kept open. It went without a
    /// word before, and a session's work with it.
    func confirmClose() -> Bool {
        discardOnClose = false
        guard projectId != nil else { return true }
        if isAnonymous {
            return confirmCloseAnonymous(
                String(localized: "Your work in it will be lost: an anonymous project is deleted when it closes, with everything in it — its results, imports and history — unless you save it."))
        }
        guard document.dirty else { return true }
        // A scripted run keeps what it did, as before files were saved.
        if ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] != nil {
            saveDocument()
            return true
        }
        let alert = NSAlert()
        alert.messageText = String(localized: "Do you want to save the changes made to “\(projectName)”?")
        alert.informativeText = String(localized: "Your changes will be lost if you don't save them.")
        alert.addButton(withTitle: String(localized: "Save"))
        alert.addButton(withTitle: String(localized: "Don't Save"))
        alert.addButton(withTitle: String(localized: "Cancel"))
        switch alert.runModal() {
        case .alertFirstButtonReturn:
            saveDocument()
            return !document.dirty
        case .alertSecondButtonReturn:
            discardOnClose = true
            return true
        default:
            return false
        }
    }

    /// The Scratch Tray's results NOT ACCEPTED (DESIGN §10a Gen): never
    /// saved, they are removed when the project closes -- asked about
    /// first: Discard and Close (or Quit), or Cancel, nothing closing. A
    /// scripted run takes VALTZ_SNAPSHOT_TRAY_CLOSE's answer (discard |
    /// cancel; discard without one).
    func confirmDiscardTray(_ why: CloseReason) -> Bool {
        // (A plan with nothing laid out on it is no loss.)
        let left = trayItems.filter {
            $0.isScratch && $0.plan?.empty != true
        }
        guard !left.isEmpty, !isTourDemo else { return true }
        let n = left.count
        let title = String(localized: "The Scratch Tray holds \(n) results you haven't accepted")
        let info = String(localized: "They are not part of the project and are removed when it closes. Accept the ones you want to keep first, or discard them.")
        let discard = why == .quit
            ? String(localized: "Discard and Quit")
            : String(localized: "Discard and Close")
        let env = ProcessInfo.processInfo.environment
        if env["VALTZ_SNAPSHOT"] != nil {
            let answer = env["VALTZ_SNAPSHOT_TRAY_CLOSE"] ?? "discard"
            FileHandle.standardError.write(Data(
                "snapshot: tray-close left=\(n) button=\(discard) answer=\(answer)\n".utf8))
            return answer != "cancel"
        }
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = info
        let first = alert.addButton(withTitle: discard)
        first.hasDestructiveAction = true
        alert.addButton(withTitle: String(localized: "Cancel"))
        return alert.runModal() == .alertFirstButtonReturn
    }

    /// The anonymous session asked about before it goes, when it holds
    /// anything: Save… (Save As; cancelled there, nothing closes), Don't
    /// Save (deleted), Cancel. `info` says what goes. A scripted run takes
    /// VALTZ_SNAPSHOT_CLOSE's answer -- "save:<path>", "discard",
    /// "cancel" -- and without one lets it go, as before.
    func confirmCloseAnonymous(_ info: String) -> Bool {
        guard isAnonymous, !assets.isEmpty || document.dirty else {
            return true
        }
        // The intro's tour project (DESIGN §10e): its samples, never the
        // person's work -- gone without a question.
        if isTourDemo { return true }
        let title = String(localized: "Do you want to save the anonymous project “\(windowTitle)”?")
        let env = ProcessInfo.processInfo.environment
        if env["VALTZ_SNAPSHOT"] != nil {
            let answer = snapshotCloseAnswer
                ?? env["VALTZ_SNAPSHOT_CLOSE"] ?? "discard"
            FileHandle.standardError.write(Data(
                "snapshot: close-alert title=\(title) answer=\(answer) assets=\(assets.count) dirty=\(document.dirty)\n".utf8))
            if answer.hasPrefix("save:") {
                return save(as: URL(fileURLWithPath:
                    String(answer.dropFirst(5))))
            }
            return answer != "cancel"
        }
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = info
        alert.addButton(withTitle: String(localized: "Save…"))
        let dont = alert.addButton(withTitle: String(localized: "Don't Save"))
        dont.hasDestructiveAction = true
        alert.addButton(withTitle: String(localized: "Cancel"))
        switch alert.runModal() {
        case .alertFirstButtonReturn:
            saveDocumentAs()
            // Named now: it is kept. The save panel cancelled: still
            // anonymous, and nothing closes.
            return !isAnonymous
        case .alertSecondButtonReturn:
            return true
        default:
            return false
        }
    }

    // MARK: Closing a project with tasks under way

    /// What closes the project: what the veil says comes next.
    enum CloseReason: Equatable { case quit, open, newProject, newAnonymous,
                                       window }

    /// The project going with its TASKS being stopped: the window veiled
    /// until they have, saying what it waits for (ClosingTasksOverlay).
    struct ClosingTasks: Equatable {
        var project: String
        var reason: CloseReason
        var total: Int
        /// The tasks not stopped yet: their titles.
        var left: [String]
    }

    /// The window given over -- to a fleet job served here, or to a
    /// closed project's tasks being stopped: its controls out of reach.
    var windowGivenOver: Bool { fleetServing != nil || closingTasks != nil }

    enum CloseOutcome { case proceed, cancelled, waiting }

    /// An agent session at work in the project: it stops with it, and
    /// the stage follows it until the person looks elsewhere.
    var agentAtWork: Bool {
        guard let a = agent, a.project == projectId else { return false }
        return !a.ended && !a.listening
    }

    /// Before the project goes -- `why`: a quit, another project opened or
    /// made, the window closed -- its TASKS still running or queued
    /// (generations, upscales, exports, transcripts) and an agent at work
    /// are asked about: stopped, what they were making lost, or nothing
    /// goes. Agreed, they are stopped and waited for, the window veiled
    /// meanwhile; then its changes are asked about (`confirm`,
    /// confirmClose's question by default), the project as it will be
    /// left. They ran on before, unasked, after the project had gone
    /// (2026-10-15). `.proceed`: nothing was running and the person
    /// agreed -- go on now; `.cancelled`: nothing goes; `.waiting`: `then`
    /// runs once they have stopped, told whether the person agreed to the
    /// rest.
    func prepareClose(_ why: CloseReason, confirm: (() -> Bool)? = nil,
                      then: @escaping @MainActor (Bool) -> Void)
        -> CloseOutcome
    {
        // Already waiting for one close: the next is not taken.
        guard closingTasks == nil else { return .cancelled }
        // The Scratch Tray's results not accepted go with the project:
        // asked about first, then its changes.
        let ask = { [unowned self] in
            self.confirmDiscardTray(why)
                && (confirm ?? { self.confirmClose() })()
        }
        reloadTasks()
        let live = tasks
        let agent = agentsAtWork
        guard !live.isEmpty || agent else {
            return ask() ? .proceed : .cancelled
        }
        guard confirmStopTasks(live, agent: agent, why) else {
            return .cancelled
        }
        stopTasks(live, agent: agent, why) { then(ask()) }
        return .waiting
    }

    /// The project closed -- asked about, its tasks stopped -- then
    /// `proceed`, now or once they have.
    func closeProject(_ why: CloseReason, confirm: (() -> Bool)? = nil,
                      then proceed: @escaping @MainActor () -> Void) {
        switch prepareClose(why, confirm: confirm,
                            then: { if $0 { proceed() } }) {
        case .proceed: proceed()
        case .cancelled, .waiting: break
        }
    }

    /// The question: the project's tasks named, Stop Tasks and Close (or
    /// Quit) -- what they were making is lost -- or Cancel. A scripted
    /// run takes VALTZ_SNAPSHOT_STOP_TASKS's answer (stop | cancel; stop
    /// without one).
    func confirmStopTasks(_ live: [TaskDTO], agent: Bool,
                                  _ why: CloseReason) -> Bool {
        let name = projectName ?? windowTitle
        let title = String(localized: "“\(name)” has work still under way")
        var lines = live.prefix(6).map { t in
            "• " + (t.title.isEmpty ? t.op : t.title) + " — "
                + (t.running ? String(localized: "running")
                             : String(localized: "waiting"))
        }
        if live.count > 6 { lines.append("…") }
        if agent {
            lines.append("• " + String(localized: "The agent, at work on it"))
        }
        let info = String(localized: "Closing it stops this work, and what it was making is lost:")
            + "\n\n" + lines.joined(separator: "\n")
        let stop = why == .quit ? String(localized: "Stop and Quit")
                                : String(localized: "Stop and Close")
        let env = ProcessInfo.processInfo.environment
        if env["VALTZ_SNAPSHOT"] != nil {
            let answer = env["VALTZ_SNAPSHOT_STOP_TASKS"] ?? "stop"
            FileHandle.standardError.write(Data(
                "snapshot: stop-tasks title=\(title) tasks=\(live.map { "\($0.badge):\($0.state):\($0.kind)" }.joined(separator: ",")) agent=\(agent) button=\(stop) answer=\(answer)\n".utf8))
            return answer != "cancel"
        }
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = info
        let first = alert.addButton(withTitle: stop)
        first.hasDestructiveAction = true
        alert.addButton(withTitle: String(localized: "Cancel"))
        return alert.runModal() == .alertFirstButtonReturn
    }

    /// The tasks stopped and waited for: the agent first (it would ask
    /// for more), the queued ones before the running (none starts as it
    /// stops), the window veiled -- its keys swallowed, its menus' document
    /// commands greyed -- until the core lists none. Two minutes at most:
    /// one that will not stop is left to the core, which stops what is
    /// left of a project it closes. Then `done`.
    func stopTasks(_ live: [TaskDTO], agent: Bool,
                           _ why: CloseReason,
                           then done: @escaping @MainActor () -> Void) {
        withAnimation(Self.motion) {
            closingTasks = ClosingTasks(
                project: projectName ?? windowTitle, reason: why,
                total: live.count, left: live.map(\.title))
        }
        // Nothing typed meanwhile.
        editorWindow?.makeFirstResponder(nil)
        if agent { stopAgentTabs() }
        for t in live.sorted(by: { !$0.running && $1.running }) {
            cancel(job: t.job)
        }
        let began = Date.now
        // A scripted run may hold the veil this long, to draw it.
        let hold = Double(ProcessInfo.processInfo
            .environment["VALTZ_SNAPSHOT_STOP_HOLD"] ?? "") ?? 0
        // Polled by a run-loop timer, not a task: a quit asked for from
        // inside a main-actor task waits in a nested run loop that runs no
        // other main-queue work, and a task's poll never ran there.
        let poll = Timer(timeInterval: 0.15, repeats: true) { [weak self] t in
            let finished = MainActor.assumeIsolated { () -> Bool in
                guard let self else { return true }
                return self.stopped(live, since: began, hold: hold)
            }
            guard finished else { return }
            // Gone before what comes next: the question after it is modal,
            // and its run loop would fire this again.
            t.invalidate()
            MainActor.assumeIsolated { [weak self] in
                guard let self else { return }
                withAnimation(Self.motion) { self.closingTasks = nil }
                done()
            }
        }
        RunLoop.main.add(poll, forMode: .common)
    }

    /// One look at the tasks being stopped: the veil's list brought up
    /// to date, any new one stopped too (the agent's last turn may have
    /// asked for one). Done -- none left, or two minutes gone -- true.
    func stopped(_ live: [TaskDTO], since began: Date,
                         hold: Double) -> Bool {
        reloadTasks()
        for t in tasks where !live.contains(where: { $0.job == t.job }) {
            cancel(job: t.job)
        }
        let left = tasks.map(\.title)
        if closingTasks?.left != left { closingTasks?.left = left }
        let waited = Date.now.timeIntervalSince(began)
        guard (tasks.isEmpty && waited >= hold) || waited > 120 else {
            return false
        }
        if !tasks.isEmpty {
            note("warning", String(localized: "Tasks still stopping after two minutes: the project closes without waiting for them."))
        }
        if ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] != nil {
            FileHandle.standardError.write(Data(String(
                format: "snapshot: tasks-stopped took=%.1fs left=%d\n",
                waited, tasks.count).utf8))
        }
        return true
    }

    /// The project closed in the core: the anonymous session discarded
    /// and deleted; a named one closed -- its working copy kept when it
    /// has changes not saved (resumed at the next open), unless "Don't
    /// Save".
    func retireProject(_ id: String, path: String,
                               anonymous: Bool) {
        guard let core else { return }
        if !anonymous && !discardOnClose { keepWindowSize() }
        if anonymous {
            _ = core.discardProject(id)
            try? FileManager.default.removeItem(atPath: path)
        } else if discardOnClose {
            _ = core.discardProject(id)
        } else {
            _ = core.closeProject(id)
        }
        discardOnClose = false
    }

    // MARK: The window's size, per project

    /// The editor's window asked to close -- its close button: the
    /// project asked about FIRST, while the window is still there, so
    /// Cancel keeps it (before, the window went, and Cancel at the quit
    /// that followed left Valtz running with no window, asking again).
    /// Agreed, what a quit does is done; Valtz then quits as it goes.
    /// With tasks under way the window stays while they are stopped, and
    /// is closed once they have.
    ///
    /// Another editor window open, this one's project is closed with its
    /// window -- the anonymous session deleted -- and Valtz goes on in the
    /// others (EditorWindows.closed).
    func confirmWindowClose() -> Bool {
        if closeConfirmed { return true }
        switch prepareClose(.window, then: { [weak self] ok in
            guard let self, ok else { return }
            self.windowClosing()
            self.editorWindow?.close()  // asks no delegate: it goes
        }) {
        case .proceed:
            windowClosing()
            return true
        case .cancelled, .waiting:
            return false
        }
    }

    /// The window going, its project asked about: the last editor
    /// window's as a quit's -- Valtz quits as it goes, Settings open or
    /// not -- another's closed here, its model let go.
    func windowClosing() {
        closeConfirmed = true
        guard EditorWindows.shared.models.contains(where: { $0 !== self })
        else {
            closeForQuit()
            DispatchQueue.main.async { NSApp.terminate(nil) }
            return
        }
        if let id = projectId {
            retireProject(id, path: projectPath, anonymous: isAnonymous)
        }
        removeSession(shared: false)
        projectId = nil
        unwatchEvents()
        EditorWindows.shared.closed(self)
    }

    /// The project's view state with `changes` laid over it (nil takes a
    /// key away): its other keys kept -- the window's size, the playhead
    /// the last Save noted. A write that changes nothing is no change to
    /// the project.
    func noteView(_ changes: [String: Any?]) {
        guard let core, let projectId else { return }
        var view = (core.viewState(projectId)["view"] as? [String: Any])
            ?? [:]
        for (k, v) in changes { view[k] = v }
        _ = core.setViewState(projectId, view)
    }

    /// The window's size into the project -- saved with it: Save, Save
    /// As, or alone when it goes clean (keepWindowSize).
    func noteWindowSize() {
        guard let w = editorWindow else { return }
        noteView(["window": [
            "width": Int(w.frame.width.rounded()),
            "height": Int(w.frame.height.rounded()),
        ]])
    }

    /// Where the player is -- the asset on the stage and its frame (a
    /// still's page) -- into the project, at a SAVE only: moved after, it
    /// is no change to the project, and a close keeps what the Save
    /// noted. Nothing timed on the stage: none.
    func notePlayhead() {
        var at: [String: Any]?
        if let id = stageAssetId {
            if clipOnStage {
                at = ["asset": id, "frame": videoFrame]
            } else if pagedOnStage {
                at = ["asset": id, "page": stagePage]
            }
        }
        noteView(["playhead": at])
    }

    /// The player where the last Save left it, on `view` when that is
    /// what it was on.
    func restorePlayhead(on view: AssetDTO) {
        guard let core, let projectId,
              let at = (core.viewState(projectId)["view"]
                  as? [String: Any])?["playhead"] as? [String: Any],
              at["asset"] as? String == view.id else { return }
        if let page = (at["page"] as? NSNumber)?.intValue {
            goToPage(page)
        } else if let frame = (at["frame"] as? NSNumber)?.intValue {
            seekVideo(to: frame)
        }
    }

    /// A named project going -- closed, the app quitting -- with nothing
    /// to save: its window's size kept, written and saved alone when it
    /// changed. (With changes, Save wrote it; let go, it goes with them.)
    func keepWindowSize() {
        guard let core, let projectId, !isAnonymous, !document.untitled,
              !document.dirty else { return }
        noteWindowSize()
        noteProjectMode()
        refreshDocument()
        if document.dirty {
            _ = core.saveProject(projectId)
            refreshDocument()
        }
    }

    /// The window at the size the project was last looked at.
    func restoreWindowSize() {
        guard let core, let projectId else { return }
        let r = core.viewState(projectId)
        guard let win = (r["view"] as? [String: Any])?["window"]
                as? [String: Any],
              let w = (win["width"] as? NSNumber)?.doubleValue,
              let h = (win["height"] as? NSNumber)?.doubleValue,
              w > 0, h > 0 else { return }
        let size = CGSize(width: w, height: h)
        if editorWindow == nil {
            pendingWindowSize = size
        } else {
            applyWindowSize(size)
        }
    }

    /// The inspector opened or shut: the window as wide as the editor and
    /// the inspector need -- widened to the right (kept on the screen;
    /// where the screen is narrower, the editor has what is left) -- and
    /// narrowed back as it shuts, if it was widened for it and is the width
    /// it was left at. A window already wide enough is left alone.
    func fitWindowToInspector() {
        guard let win = editorWindow else { return }
        let room = win.screen?.visibleFrame ?? win.frame
        var f = win.frame
        if showsInspectorColumn {
            // Room for it as it was last dragged to, where the screen has
            // it; the least of it otherwise.
            let need = min(max(windowMinWidth,
                               Self.editorMinWidth + inspectorWidth),
                           room.width)
            guard f.width < need - 0.5 else { return }
            widenedForInspector = (need - f.width, need)
            f.size.width = need
            f.origin.x = min(max(f.origin.x, room.minX), room.maxX - need)
            win.setFrame(f, display: true, animate: win.isVisible)
            return
        }
        guard let widened = widenedForInspector else { return }
        widenedForInspector = nil
        guard abs(f.width - widened.to) < 0.5 else { return }
        f.size.width = max(Self.editorMinWidth, f.width - widened.by)
        // After this pass: its minimum, still the inspector's, comes down
        // with the layout.
        DispatchQueue.main.async {
            win.setFrame(f, display: true, animate: win.isVisible)
        }
    }

    func applyWindowSize(_ size: CGSize) {
        guard let win = editorWindow else { return }
        var f = win.frame
        let room = win.screen?.visibleFrame ?? f
        let w = min(max(size.width, win.minSize.width), room.width)
        let h = min(max(size.height, win.minSize.height), room.height)
        guard abs(w - f.width) > 0.5 || abs(h - f.height) > 0.5 else {
            return
        }
        f.origin.y += f.height - h
        f.size = CGSize(width: w, height: h)
        // Kept on the screen.
        f.origin.x = min(max(f.origin.x, room.minX), room.maxX - w)
        f.origin.y = min(max(f.origin.y, room.minY), room.maxY - h)
        win.setFrame(f, display: true, animate: win.isVisible)
    }

    /// Before the app quits: "Don't Save" carried out.
    func closeForQuit() {
        guard let projectId else { return }
        if !discardOnClose { keepWindowSize() }
        if discardOnClose && !isAnonymous {
            _ = core?.discardProject(projectId)
        }
    }

    /// The text being edited, when one has the focus: ⌘Z undoes its typing
    /// first; with none left (or no text focused), the project's history.
    struct TextUndo: Equatable {
        var canUndo = false
        var canRedo = false
        var undoTitle = ""
        var redoTitle = ""
    }

    /// The window an event is in is this one's to take: its own, one over
    /// it (a popover, a sheet) -- or, a window no editor's (Settings, a
    /// panel), this one in front. With several windows open, each event is
    /// one model's (EditorWindows.owner).
    func owns(_ event: NSEvent) -> Bool {
        EditorWindows.shared.owner(of: event.window) === self
    }

    /// Its window gone: nothing more of the app's events heard.
    func unwatchEvents() {
        if let o = textWatch { NotificationCenter.default.removeObserver(o) }
        textWatch = nil
        for m in eventMonitors { NSEvent.removeMonitor(m) }
        eventMonitors = []
        if let m = tuningPressWatch { NSEvent.removeMonitor(m) }
        tuningPressWatch = nil
    }

    /// Watches the focus for the Edit menu: the text being edited -- its
    /// undo, after every event -- and a click away from it, which ends its
    /// editing as in any Mac app (⌘Z is the project's again).
    func watchTextFocus() {
        guard textWatch == nil else { return }
        textWatch = NotificationCenter.default.addObserver(
            forName: NSWindow.didUpdateNotification, object: nil,
            queue: .main
        ) { [weak self] _ in
            MainActor.assumeIsolated { self?.refreshTextUndo() }
        }
        if let m = NSEvent.addLocalMonitorForEvents(
            matching: .leftMouseDown, handler: { [weak self] event in
                MainActor.assumeIsolated {
                    guard let self, self.owns(event) else { return }
                    _ = ShortcutHints.shared.handle(event)
                    self.notePressOnBar(event)
                    Self.endTextEditing(for: event)
                }
                return event
            }) {
            eventMonitors.append(m)
        }
        // ⌘? held, the buttons' keys shown (ShortcutHints): its key or ⌘
        // let go -- or, shown from the menu, a click -- and they go.
        if let m = NSEvent.addLocalMonitorForEvents(
            matching: [.keyUp, .flagsChanged, .rightMouseDown,
                       .otherMouseDown], handler: { [weak self] event in
                MainActor.assumeIsolated {
                    guard let self, self.owns(event) else { return }
                    _ = ShortcutHints.shared.handle(event)
                }
                return event
            }) {
            eventMonitors.append(m)
        }
        // ⌘? held: the buttons' keys shown. The brush's [ ] and ⇧[ ⇧] and
        // the markup tools' keys, wherever the keyboard is in the window
        // but text; ⌘D, the markup's selection let go; ⇧⌘P, the prompt
        // (the Agent's while it is on); the timeline's scissors (S, Escape); the Trim panel's
        // ← →; Space, play / pause.
        if let m = NSEvent.addLocalMonitorForEvents(
            matching: .keyDown, handler: { [weak self] event in
                let handled = MainActor.assumeIsolated {
                    // Another window's (EditorWindows.owner).
                    guard let self, self.owns(event) else { return false }
                    // The intro's tour holds the keys (TourEngine's gate:
                    // Escape ends it, the rest held back).
                    if TourEngine.active != nil { return false }
                    // A closed project's tasks being stopped: the window
                    // takes no key -- typing, its shortcuts, the menus'.
                    if self.closingTasks != nil,
                       event.window === self.editorWindow {
                        return true
                    }
                    if ShortcutHints.shared.handle(event) { return true }
                    // Off the editor -- the Atlas, the Log -- nothing of
                    // the stage's, out of sight, takes a key.
                    if self.screen != .editor {
                        return self.promptKey(event)
                            || self.atlasKey(event)
                    }
                    return self.deselectKey(event)
                        || self.pasteMarkupKey(event)
                        || self.brushKey(event)
                        || self.promptKey(event)
                        || self.scissorsKey(event)
                        || self.markupToolKey(event)
                        || self.viewOnlyKey(event)
                        || self.genTransportKey(event)
                        || self.trimKey(event) || self.playerKey(event)
                }
                return handled ? nil : event
            }) {
            eventMonitors.append(m)
        }
    }

    /// The click is not on text: the text being edited lets go of the
    /// focus.
    static func endTextEditing(for event: NSEvent) {
        guard let w = event.window, w.firstResponder is NSTextView,
              let root = w.contentView?.superview,
              let hit = root.hitTest(event.locationInWindow) else { return }
        var v: NSView? = hit
        while let x = v {
            if x is NSText || x is NSTextField { return }
            if let clip = x as? NSClipView, clip.documentView is NSText {
                return
            }
            if let sv = x as? NSScrollView, sv.documentView is NSText {
                return
            }
            v = x.superview
        }
        w.makeFirstResponder(nil)
    }

    func refreshTextUndo() {
        let window = NSApp.keyWindow ?? NSApp.mainWindow
            ?? NSApp.windows.first { $0.isVisible }
        let tv = window?.firstResponder as? NSTextView
        let next = tv.map { t -> TextUndo in
            let u = t.undoManager
            return TextUndo(canUndo: u?.canUndo ?? false,
                            canRedo: u?.canRedo ?? false,
                            undoTitle: u?.undoMenuItemTitle ?? "",
                            redoTitle: u?.redoMenuItemTitle ?? "")
        }
        if next != textUndo { textUndo = next }
    }
}
