import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: The anonymous session (DESIGN §10a): its folder, Start Over.

extension AppModel {
    // MARK: - Anonymous session

    /// A session's OWNER LOCK, beside its folder: held (flock) by the Valtz
    /// that runs it, for as long as it runs. Clearing what a crash left
    /// takes only sessions whose lock it can get -- whose Valtz is gone.
    /// (Every launch and quit cleared the whole folder before 2026-10-05:
    /// a Valtz started beside another deleted the other's open session,
    /// its media going missing under it.)
    nonisolated static func lockFile(_ dir: URL) -> URL {
        dir.appendingPathExtension("lock")
    }

    /// Sessions -- and share and drop folders -- that no running Valtz
    /// holds: a crash's, a relaunch's predecessor's. Another running
    /// Valtz's are left alone.
    nonisolated static func removeOrphanSessions() {
        let fm = FileManager.default
        let items = (try? fm.contentsOfDirectory(
            at: sessionRoot, includingPropertiesForKeys: nil)) ?? []
        for url in items where url.pathExtension != "lock" {
            let lock = lockFile(url)
            let fd = open(lock.path, O_RDWR)
            guard fd >= 0 else {
                // No owner ever took it (a lock comes first): a crash's.
                try? fm.removeItem(at: url)
                continue
            }
            if flock(fd, LOCK_EX | LOCK_NB) == 0 {
                try? fm.removeItem(at: url)
                try? fm.removeItem(at: lock)
            }
            close(fd)
        }
        // Share and drop folders of processes no longer there.
        for root in [shareRoot, DroppedMedia.root] {
            for url in (try? fm.contentsOfDirectory(
                at: root.deletingLastPathComponent(),
                includingPropertiesForKeys: nil)) ?? [] {
                guard let pid = Int32(url.lastPathComponent),
                      pid != getpid() else { continue }
                if kill(pid, 0) != 0 && errno == ESRCH {
                    try? fm.removeItem(at: url)
                }
            }
        }
    }

    /// This window's own session folder and its lock -- at quit, Start
    /// Over, its window closed -- and, `shared`, the process's share and
    /// drop folders with them (another window may still be using them:
    /// left for the quit).
    func removeSession(shared: Bool) {
        let fm = FileManager.default
        if isAnonymous, !projectPath.isEmpty {
            let dir = URL(fileURLWithPath: projectPath)
            try? fm.removeItem(at: dir)
            try? fm.removeItem(at: Self.lockFile(dir))
        }
        if sessionLock >= 0 {
            close(sessionLock)
            sessionLock = -1
        }
        if shared { Self.removeSharedFolders() }
    }

    /// The process's share and drop folders: the files made to share or
    /// drag an adjusted picture, what a drop brought that was no file.
    static func removeSharedFolders() {
        let fm = FileManager.default
        try? fm.removeItem(at: shareRoot)
        try? fm.removeItem(at: DroppedMedia.root)
    }

    nonisolated static func randomAnonymousName() -> String {
        "valtz_anonymous_" + (animals.randomElement() ?? "otter")
    }

    /// A fresh anonymous project: a package in the temporary directory,
    /// ephemeral in the core (its thumbnails stay inside it too).
    func startAnonymousSession() {
        guard let core else { return }
        // A name no other window's anonymous session goes by.
        for _ in 0..<8 where EditorWindows.shared.models.contains(where: {
            $0 !== self && $0.isAnonymous && $0.projectId != nil
                && $0.anonymousName == anonymousName
        }) {
            anonymousName = Self.randomAnonymousName()
        }
        let fm = FileManager.default
        try? fm.createDirectory(at: Self.sessionRoot,
                                withIntermediateDirectories: true)
        // An untitled working copy (DESIGN §5b): nothing of it outside the
        // temporary folder until Save As names it.
        let dir = Self.sessionRoot.appendingPathComponent(UUID().uuidString)
        // Its owner lock first, held while this Valtz runs it.
        let fd = open(Self.lockFile(dir).path, O_CREAT | O_RDWR, 0o644)
        if fd >= 0 {
            if flock(fd, LOCK_EX | LOCK_NB) == 0 {
                sessionLock = fd
            } else {
                close(fd)
            }
        }
        let r = core.createUntitled(dir: dir.path, name: anonymousName)
        guard r.ok, let id = r["project"] as? String else {
            note("error", r.message)
            return
        }
        _ = core.setEphemeral(project: id, true)
        projectId = id
        projectPath = dir.path
        projectName = anonymousName
        isAnonymous = true
        loadGuides()
        reloadAssets()
        refreshDocument()
    }

    /// An anonymous session holding nothing, nothing under way in it: a
    /// project opened goes in its place, not in a window of its own
    /// (EditorWindows.open).
    var holdsNothing: Bool {
        isAnonymous && !sessionHasWork && !document.dirty && !isBusy
            && tasks.isEmpty && closingTasks == nil && fleetServing == nil
    }

    /// Its window in front, the keyboard's.
    func bringToFront() {
        if editorWindow?.isMiniaturized == true {
            editorWindow?.deminiaturize(nil)
        }
        editorWindow?.makeKeyAndOrderFront(nil)
        EditorWindows.shared.makeFront(self)
    }

    /// Settings' preferences read again -- another window's Settings may
    /// have set them (EditorWindows: the defaults changed). The window's
    /// own view state -- its status bar, its inspector -- stays its own.
    func readPreferences() {
        guard Self.keepsViewState else { return }
        func take<T: Equatable>(_ v: T,
                                _ path: ReferenceWritableKeyPath<AppModel, T>) {
            if self[keyPath: path] != v { self[keyPath: path] = v }
        }
        take(Self.storedPromptHistory(), \.promptHistory)
        take(Self.storedLanding("timeline", default: true),
             \.landingOpensTimeline)
        take(Self.storedLanding("flash", default: true),
             \.landingFlashesSwitch)
        take(Self.storedLanding("tasks", default: true), \.revealsTasks)
        take(Self.storedLanding("results", default: false),
             \.revealsResults)
        take(Self.storedLanding("autoplay", default: true),
             \.autoplaysNewClips)
        take(Self.storedLanding("muted", default: false), \.mutesNewClips)
        take(Self.storedPlacement, \.clipPlacement)
        take(Self.storedLandingFit, \.landingFit)
        take(Self.storedPointingDevice, \.pointingDevice)
        take(Self.storedLaunchAppearance, \.launchAppearance)
        if Self.storedAgentShowsSpeed != agentShowsSpeed {
            setAgentShowsSpeed(Self.storedAgentShowsSpeed)
        }
    }

    /// Something is running for the project (a generation, the
    /// assistant, an import): the session cannot be discarded under it.
    /// A download -- any work in no project -- runs on beside it.
    var isBusy: Bool {
        generationJob != nil || enhanceJob != nil
            || jobs.values.contains { $0.live && !$0.inNoProject && isOwn($0) }
    }

    /// A job of this window's: of its project -- or of none (a chat, the
    /// micro agent's), while it is the only window; with several, one of
    /// another window's could be any of them.
    func isOwn(_ j: JobInfo) -> Bool {
        j.project.isEmpty ? !EditorWindows.shared.several
                          : j.project == projectId
    }

    /// Undo and redo wait for the project's own short jobs -- an import,
    /// links refreshed. The TASKS run on through them (DESIGN §3a): a
    /// task's request undone withdraws it.
    var historyBusy: Bool {
        jobs.values.contains {
            ($0.state == "queued" || $0.state == "running") && isOwn($0)
                && ($0.purpose == "import" || $0.purpose == "refresh-links")
        }
    }

    /// The session holds something Start Over would delete.
    var sessionHasWork: Bool {
        !assets.isEmpty || !prompt.isEmpty || !promptAttachments.isEmpty
    }

    /// Start Over: the anonymous session is deleted from disk -- its
    /// package (results, imports, thumbnails) and any shared or dragged
    /// copies -- and a new one begins with a new name, an empty prompt,
    /// no result, and the generation settings and adjustments at their
    /// defaults.
    /// The new one opens where the old one was -- Gen, Edit, View, the
    /// Atlas, or the screen it was on -- not in Edit.
    func startOver() {
        guard isAnonymous, !isBusy else { return }
        anonymousAfresh(keepMode: true)
    }

    /// The anonymous session deleted and a new one begun (Start Over's,
    /// New Anonymous Project's once its work has stopped). `keepMode`:
    /// the window stays in its mode (Start Over); else the new project
    /// is shown in the editor, as any new project is.
    func anonymousAfresh(keepMode: Bool = false) {
        let mode = projectMode
        guard let core else { return }
        if let id = projectId { _ = core.discardProject(id) }
        removeSession(shared: !EditorWindows.shared.several)
        projectId = nil
        withAnimation(Self.motion) { resetSession() }
        anonymousName = Self.randomAnonymousName()
        startAnonymousSession()
        guard keepMode else {
            showEditorForNewProject()
            return
        }
        viewOnlyPutAway = nil
        // The Agent's screen: its target again (the reset put the box
        // back on pictures) and a tab to talk in.
        if screen == .agent { enterAgentScreen(kept: agentStage) }
        switch mode {
        case "gen":
            syncGenPlayback()
        case "atlas":
            reloadAtlas(force: true)
        // Edit and View as they were; the Agent's, the trainer's or the
        // Log's screen too.
        default:
            break
        }
    }

    /// File › New Anonymous Project: a new ANONYMOUS session -- private,
    /// untitled, deleted when it goes unless Save As names it (DESIGN
    /// §10a). A named project closes first, its changes saved or let go
    /// (confirmClose); an anonymous one is deleted, as Start Over deletes
    /// it -- asked first when it holds work.
    /// Its tasks are asked about and stopped first (prepareClose).
    func newAnonymousProject() {
        guard core != nil else { return }
        // Work that is no task (the assistant, an import): waited for. A
        // download -- any work in no project -- runs on into the new one.
        let taskJobs = Set(tasks.map(\.job))
        guard enhanceJob == nil, !jobs.contains(where: { id, j in
            j.live && !j.inNoProject && isOwn(j)
                && !taskJobs.contains(id) && j.purpose != "build"
                && j.purpose != "export"
        }) else {
            flash(String(localized: "Wait for the work in progress to finish."), level: .warning)
            return
        }
        // An anonymous one is asked about as what goes in its place; a
        // named one as any close.
        var anonymous = isAnonymous
        closeProject(.newAnonymous, confirm: { [unowned self] in
            anonymous = self.isAnonymous
            guard anonymous else { return self.confirmClose() }
            guard self.confirmCloseAnonymous(String(localized: "A new one starts in its place, and this one is deleted with everything in it — its results, imports and history — unless you save it.")) else { return false }
            // Saved: it is a named project now, and closes as one.
            if !self.isAnonymous { anonymous = false }
            return true
        }) { [weak self] in
            guard let self else { return }
            if anonymous {
                anonymousAfresh()
                return
            }
            if let before = projectId {
                retireProject(before, path: projectPath, anonymous: false)
            }
            projectId = nil
            withAnimation(Self.motion) { resetSession() }
            anonymousName = Self.randomAnonymousName()
            startAnonymousSession()
            showEditorForNewProject()
        }
    }

    func resetSession() {
        // Another project: the target tool's work is done.
        colorTargeting = false
        // Its atlas is the last project's.
        leaveAtlas()
        atlas = nil
        atlasRead = nil
        // Gen's stage, picks and marked-up copy were its media.
        genMarkupCopy = nil
        genMarkupSource = nil
        genStage = []
        genSelection = []
        genCompare = false
        genPlayback.pause()
        // An anonymous session's attachment and export folders go with it.
        sessionPanelFolders = [:]
        // The prompt, with its inline media, and the prompt asset it was.
        prompt = ""
        promptMarked = ""
        promptAssetId = nil
        promptName = nil
        promptAttachments = []
        // The words each target kept (promptHistory) and the agent's last
        // request were the project's that went: a target switched to in
        // this one put them back, after Start Over too.
        promptWordsBy = [:]
        agentWordsSent = nil
        // Its agent's sessions were that project's (stopped with it):
        // one tab again, Valtz's tools its.
        agent = nil
        agentWriting = ""
        agentThinking = ""
        agentTabs = [AgentTab(skills: modality == .procedural ? "procedural"
                                                               : "full")]
        agentTabIndex = 0
        agentTargets = [:]
        agentFollows = true
        referenceThumbs = [:]
        promptMentions = []
        focusedReference = nil
        stageBaseURL = nil
        stageBaseOriginal = nil
        baseAdjustments = [:]
        stageBeforeBase = nil
        generationBase = nil
        promptRevision += 1
        // The window's undo steps were all of the box and the fields of
        // the project that went -- Clear's would put its words and row
        // back into this one. The box dropped them only while it was in
        // the window (dropStalePromptUndo): a project opened into its
        // timeline kept them, ⌘Z reaching them once its own history ran
        // out (2026-10-17).
        (editorWindow ?? promptTextView?.window)?.undoManager?
            .removeAllActions()
        promptUndoRevision = -1
        // The lists' filters were of the project that went.
        assetFilter = ""
        layerFind = ""
        layerFindOpen = false
        negative = ""
        intent = nil
        dropSuggestion()
        promptCompact = false
        // Immersive editing's prompts go with the session's.
        promptTabs = []
        activePromptTab = 0
        appliedEnhancement = nil
        promptUsesEnhanced = false
        boxTab = nil
        // The plan open was that project's.
        rowIsPlans = false
        wordsSide = nil
        plannerOn = false
        planner.leaveProject()
        promptImmersive = false
        // The image region.
        stage = ViewerState()
        stageVisible = false
        lastStageResult = nil
        stageOriginal = nil
        stageAssetId = nil
        currentSlot = .a
        currentAside = nil
        stageDragReady = false
        adjustTask?.cancel()
        adjustments = ImageAdjustments()
        crop = CropSpec()
        baseCrops = [:]
        trim = TrimSpec()
        videoFrame = 0
        stagePage = 0
        videoCommand = nil
        videoRate = 0
        assets = []
        assetsRead = nil
        // The generation settings, at their defaults.
        modality = .image
        modelChoice = ""
        orientation = .landscape
        aspectRatio = .threeTwo
        sizeClass = .standard
        customSize = nil
        sizeIsBase = false
        otherShapes = [:]
        clipSeconds = Self.defaultClipSeconds
        clipCustomFrames = nil
        preference = .balanced
        showsTuning = false
        seedText = ""
        openPanel = nil
        searchText = ""
        banner = nil
        refreshMachine()  // picks the default models again
    }
}
