import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

@main
struct ValtzApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate

    /// The editor's windows, a project each (EditorWindows): the first
    /// one's model made at launch.
    @State private var windows: EditorWindows = {
        // Before anything of Valtz's is written: a fresh install?
        Onboarding.noteLaunch()
        EditorWindows.shared.launch()
        return EditorWindows.shared
    }()

    /// What the menus and Settings act on: the window in front's.
    private var model: AppModel { windows.menuModel }

    init() {
        // AppKit shows a tooltip -- every `.help`, a control's toolTip,
        // the timeline's -- once the pointer has stood still 1.5 s; a
        // quarter of a second here. AppKit reads it as the first one is
        // set up, so before any window. Registered, not set: one's own
        // `defaults write -g NSInitialToolTipDelay` still wins.
        UserDefaults.standard.register(
            defaults: ["NSInitialToolTipDelay": 250])
    }

    var body: some Scene {
        // A window a project: several open at once (EditorWindows).
        WindowGroup(id: "editor") {
            EditorWindow()
                .capsuleControls()
        }
        .windowToolbarStyle(.unified(showsTitle: false))
        // The first launch's; after it, the first window as it was left
        // (its frame kept by AppKit), a later one cascaded from the one in
        // front -- and a project opened at the size it was last looked at.
        // 1126 wide: every title-bar group shown in the editor, the search
        // too, the navigation bar beside them (1024 folded the search into
        // its ">>"), in English and Chinese.
        .defaultSize(width: 1126, height: 768)
        // A window's project is its own: none is brought back by itself
        // at the next launch, which starts with one window.
        .restorationBehavior(.disabled)
        .commands {
            CommandGroup(after: .appInfo) {
                if model.updater.canCheck {
                    Button("Check for Updates…") {
                        model.updater.checkForUpdates()
                    }
                }
            }
            // While a closed project's tasks are being stopped, what would
            // change or close a document waits (AppModel.closingTasks).
            // New Project… and Open… go in a window of their own -- in
            // place of an anonymous session holding nothing
            // (EditorWindows.open); New Anonymous Project in this one.
            CommandGroup(replacing: .newItem) {
                Button("New Project…") { newProject() }
                    .keyboardShortcut("n")
                    .disabled(model.closingTasks != nil)
                // Another window, an anonymous session in it.
                Button("New Window") { windows.newWindow(.anonymous) }
                    .keyboardShortcut("n", modifiers: [.command, .option])
                // Private and untitled, as a browser's private window (⇧⌘N).
                Button("New Anonymous Project") {
                    model.newAnonymousProject()
                }
                    .keyboardShortcut("n", modifiers: [.command, .shift])
                    .disabled(model.closingTasks != nil)
                Button("Open Project…") { openProject() }
                    .keyboardShortcut("o")
                    .disabled(model.closingTasks != nil)
            }
            // The project as a document (DESIGN §5b): Save writes its
            // working copy to its file; Revert to Saved goes back to it.
            CommandGroup(replacing: .saveItem) {
                // ⌘W: with another editor window open, this window closed
                // (its project asked about first); the last one's project
                // closed, a new anonymous one in its place -- New
                // Anonymous Project's -- the window staying. Another
                // window in front (Settings) closes as ⌘W closes any.
                Button(windows.several ? "Close Window" : "Close Project") {
                    closeProjectOrWindow()
                }
                    .keyboardShortcut("w")
                    .disabled(model.closingTasks != nil)
                Button("Save") { model.saveDocument() }
                    .keyboardShortcut("s")
                    .disabled(model.projectId == nil
                              || model.closingTasks != nil)
                Button("Save As…") { model.saveDocumentAs() }
                    .keyboardShortcut("s", modifiers: [.command, .shift])
                    .disabled(model.projectId == nil
                              || model.closingTasks != nil)
                Button("Revert to Saved") { model.revertDocument() }
                    .disabled(!model.document.dirty || model.document.untitled
                              || model.isAnonymous || model.agentHolds
                              || model.closingTasks != nil)
            }
            // ⌘Z: the text being typed while it has typing to undo, else
            // the project's history of commands.
            CommandGroup(replacing: .undoRedo) {
                Button(model.undoMenuTitle) { model.undoAny() }
                    .keyboardShortcut("z")
                    .disabled(!model.canUndoAny || model.closingTasks != nil)
                Button(model.redoMenuTitle) { model.redoAny() }
                    .keyboardShortcut("z", modifiers: [.command, .shift])
                    .disabled(!model.canRedoAny || model.closingTasks != nil)
            }
            CommandGroup(after: .importExport) {
                Button("Attach Media…") { attachMedia() }
                    .keyboardShortcut("i", modifiers: [.command, .shift])
                    .disabled(model.closingTasks != nil || model.agentHolds)
                // The mark and its sonic logo, on what the stage works on
                // (a hidden asset: AppModel.insertValtzMark).
                Button("Insert Valtz Mark") { model.insertValtzMark() }
                    .disabled(model.projectId == nil
                              || model.closingTasks != nil
                              || model.agentHolds || model.insertingMark
                              || model.missingHolds)
            }
            // The image, video or sound on screen, as the share menu's Save…
            // writes it: a format, its quality.
            CommandGroup(after: .saveItem) {
                Divider()
                Button(model.saveItemTitle) {
                    ShareButton.save(model)
                }
                    .keyboardShortcut("e")
                    .disabled(!model.canExportStage
                              || model.closingTasks != nil)
            }
            // The markup's selection let go, as Photoshop's ⌘D (the
            // markup toolbar's button beside Select) -- else the
            // timeline's layer.
            CommandGroup(after: .pasteboard) {
                Button("Deselect") { model.deselect() }
                    .keyboardShortcut("d")
                    .disabled(!model.canDeselect
                              || model.closingTasks != nil)
            }
            CommandGroup(after: .textEditing) {
                Button("Find") { model.findRequest += 1 }
                    .keyboardShortcut("f")
            }
            CommandGroup(after: .toolbar) {
                Divider()
                Button("Zoom In") { model.zoom(.zoomIn) }
                    .keyboardShortcut("+")
                    .disabled(!model.canZoom)
                Button("Zoom Out") { model.zoom(.zoomOut) }
                    .keyboardShortcut("-")
                    .disabled(!model.canZoom)
                Button("Actual Size") { model.zoom(.actualSize) }
                    .keyboardShortcut("0")
                    .disabled(!model.canZoom)
                Button("Zoom to Fit") { model.zoom(.fit) }
                    .keyboardShortcut("9")
                    .disabled(!model.canZoom)
                // Rounded by default; square to see a picture's own
                // corners.
                Toggle("Round Stage Corners", isOn: Binding(
                    get: { model.roundStageCorners },
                    set: { on in
                        withAnimation(.smooth(duration: 0.2)) {
                            model.roundStageCorners = on
                        }
                    }))
                // The guides over what the stage shows -- the thirds
                // until set by hand -- ⌘' as the grid is in Photoshop.
                Toggle("Show Guides", isOn: Binding(
                    get: { model.showsGuides },
                    set: { model.showsGuides = $0 }))
                    .keyboardShortcut("'")
                Button("Reset Guides") { model.resetGuides() }
                    .disabled(!model.guidesSetByHand)
                Divider()
                Button(model.inspectorOpen ? "Hide Inspector" : "Show Inspector") {
                    withAnimation(AppModel.motion) { model.inspectorOpen.toggle() }
                }
                .keyboardShortcut("i", modifiers: [.command, .option])
                // The editor as a viewer (Tab, where nothing takes keys;
                // the ☰ column's eye): no key here -- a menu's Tab would
                // be every text field's.
                Toggle("View Only", isOn: Binding(
                    get: { model.viewOnly },
                    set: { model.setViewOnly($0) }))
                .disabled(model.screen != .editor)
                Button(model.markupOpen ? "Hide Markup Toolbar"
                                        : "Show Markup Toolbar") {
                    withAnimation(AppModel.motion) { model.markupOpen.toggle() }
                }
                .keyboardShortcut("a", modifiers: [.command, .shift])
                .disabled(model.promptImmersive || model.viewOnly
                          || model.agentHolds)
                // The prompt the window's height, several open as tabs
                // (PromptStudio).
                Toggle("Prompt Editor", isOn: Binding(
                    get: { model.promptImmersive },
                    set: { on in
                        guard on != model.promptImmersive else { return }
                        withAnimation(AppModel.motion) {
                            model.toggleImmersivePrompt()
                        }
                    }))
                .keyboardShortcut("e", modifiers: [.command, .shift])
                .disabled(model.viewOnly)
                // The prompt box for a target, the keyboard in it -- the
                // tabs over it in their order; the Agent's ⇧⌘P too (the
                // key monitor's).
                Divider()
                ForEach(model.modalities) { m in
                    Button(promptItemTitle(m)) { model.focusPrompt(m) }
                        .keyboardShortcut(m.key)
                        .disabled(model.closingTasks != nil
                                  || model.fleetServing != nil
                                  || (model.agentHolds && !m.isAgentic))
                }
                Divider()
                // The timeline in the prompt's place, while the stage
                // works on a timeline or a still with pages.
                // ⇧⌘T: in and out again (⇧⌘P back to the prompt with the
                // keyboard in it).
                Toggle("Timeline", isOn: Binding(
                    get: { model.timelineOpen },
                    set: { model.showTimeline($0) }))
                .keyboardShortcut("t", modifiers: [.command, .shift])
                .disabled(!model.timelineAvailable)
                Toggle("Markdown as It Reads", isOn: Binding(
                    get: { model.promptMarkdown },
                    set: { model.promptMarkdown = $0 }))
                // The machine's load and thermal state along the bottom:
                // ⌘/, as Finder's status bar.
                Button(model.showsStatusBar ? "Hide Status Bar"
                                            : "Show Status Bar") {
                    withAnimation(AppModel.motion) {
                        model.showsStatusBar.toggle()
                    }
                }
                .keyboardShortcut("/")
            }
            // The selected markup objects' order, by Photoshop's keys (the
            // toolbar's Arrange panel has the rest).
            CommandMenu("Arrange") {
                ForEach(MarkupArrange.order) { how in
                    if let key = how.shortcut {
                        Button(how.label) { model.arrangeSelection(how) }
                            .keyboardShortcut(key)
                            .disabled(!model.markupCanArrange(how)
                                      || model.closingTasks != nil)
                    }
                }
            }
            // Help: the buttons' keys, as holding ⌘? shows them -- from
            // here until the next key or click. ⌘? itself is the window's
            // key monitor's (ShortcutHints): held, never this item's.
            CommandGroup(replacing: .help) {
                Button("Keyboard Shortcuts") {
                    ShortcutHints.shared.showLatched()
                }
                .keyboardShortcut("?", modifiers: .command)
                // The welcome and the tour again (DESIGN §10e).
                Button("Replay Intro") {
                    Onboarding.shared.replayAsked()
                }
            }
            CommandGroup(before: .sidebar) {
                Button(model.navOpen ? "Hide Navigation" : "Show Navigation") {
                    model.toggleNav()
                }
                .keyboardShortcut("n", modifiers: [.command, .control])
                Divider()
            }
        }
        Settings {
            SettingsView(model: model)
                .capsuleControls()
        }
    }

    private func promptItemTitle(_ m: Modality) -> LocalizedStringKey {
        switch m {
        case .video: "Video Prompt"
        case .image: "Image Prompt"
        case .audio: "Audio Prompt"
        case .procedural: "Procedural Prompt"
        case .agent: "Agent Prompt"
        }
    }

    /// File › Close Project (⌘W): a window in front of the editor's --
    /// Settings -- closed; else, with another editor window open, this
    /// one, as its close button closes it (its project asked about, its
    /// tasks stopped); else the project, as New Anonymous Project closes
    /// it.
    private func closeProjectOrWindow() {
        windows.closeWindowOrProject()
    }

    /// The new project chosen first, then made in a window of its own --
    /// in this one's place while it holds an empty anonymous session
    /// (EditorWindows.create): nothing is closed for a panel that is then
    /// cancelled.
    private func newProject() {
        let panel = NSSavePanel()
        panel.title = String(localized: "New Valtz Project")
        panel.nameFieldStringValue = "Untitled.valtz"
        panel.allowedContentTypes = [.valtzProject]
        panel.directoryURL = model.panelFolder(.project)
        guard panel.runModal() == .OK, let url = panel.url else { return }
        model.rememberPanel(.project, chose: url)
        windows.create(url)
    }

    private func openProject() {
        let panel = NSOpenPanel()
        panel.title = String(localized: "Open Valtz Project")
        panel.canChooseDirectories = true
        panel.treatsFilePackagesAsDirectories = false
        panel.allowedContentTypes = [.valtzProject]
        panel.directoryURL = model.panelFolder(.project)
        guard panel.runModal() == .OK, let url = panel.url else { return }
        model.rememberPanel(.project, chose: url)
        windows.open(url)
    }

    /// Pictures and clips into the prompt, as its paperclip puts them.
    private func attachMedia() {
        let panel = NSOpenPanel()
        panel.title = String(localized: "Attach Media")
        panel.allowsMultipleSelection = true
        panel.allowedContentTypes = [.image, .movie]
        panel.directoryURL = model.panelFolder(.attach)
        if panel.runModal() == .OK {
            model.rememberPanel(.attach, chose: panel.urls.first)
            model.addReferences(panel.urls)
        }
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    /// The window in front's model: the snapshot hooks' (a scripted run
    /// has one window).
    @MainActor var model: AppModel? {
        EditorWindows.shared.models.isEmpty ? nil
            : EditorWindows.shared.menuModel
    }

    /// Projects the Finder asks Valtz to open -- a double-click, a drop on
    /// its Dock icon: each in a window (EditorWindows.open) -- held until
    /// the first window is there, which is then shown (a launch that
    /// opens them leaves it ordered out).
    func application(_ application: NSApplication, open urls: [URL]) {
        for u in urls where u.pathExtension.lowercased() == "valtz" {
            EditorWindows.shared.open(u)
        }
    }

    /// The Dock icon clicked with every window miniaturized: the one in
    /// front back, not a new window (SwiftUI's WindowGroup would make one).
    func applicationShouldHandleReopen(_ sender: NSApplication,
                                       hasVisibleWindows flag: Bool) -> Bool {
        guard !flag, let m = model, m.editorWindow != nil else { return true }
        m.bringToFront()
        return false
    }

    func applicationWillFinishLaunching(_ notification: Notification) {
        // Settings › General › Appearance: before any window is made.
        AppModel.applyLaunchAppearance()
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        // A bare executable (not launched through LaunchServices) starts
        // as a background process; make it a regular foreground app.
        NSApp.setActivationPolicy(.regular)
        NSApp.activate()
        ColorPanelPlacer.install()
        scheduleSnapshotIfRequested()
    }

    /// Dev aid: VALTZ_SNAPSHOT=<file.png> captures the main window after
    /// VALTZ_SNAPSHOT_DELAY seconds (default 4), prints a one-line summary
    /// of the UI state to stderr, then quits -- for UI checks from a
    /// terminal or CI. ScreenCaptureKit (current-process content) gives a
    /// true composite but needs a properly signed build; ad-hoc dev builds
    /// fall back to cacheDisplay, which renders the Core Animation viewer
    /// faithfully but omits vibrancy-backed controls.
    @MainActor
    func scheduleSnapshotIfRequested() {
        let env = ProcessInfo.processInfo.environment
        guard let path = env["VALTZ_SNAPSHOT"] else { return }
        let delay = Double(env["VALTZ_SNAPSHOT_DELAY"] ?? "") ?? 4
        // The script is a method of its own, not this Task's closure: a
        // closure is type-checked with the expression it sits in, and this
        // one -- thousands of lines -- held every build of this file ~10
        // minutes on one core (565 s of its 571 s type-check).
        Task { @MainActor in
            await self.runSnapshotScript(env: env, path: path, delay: delay)
        }
    }

    /// The snapshot run itself (scheduleSnapshotIfRequested): the hooks in
    /// turn, the capture, the summary line, the quit.
    @MainActor
    private func runSnapshotScript(env: [String: String], path: String,
                                   delay: Double) async {
        // Optional scripting for UI checks: a prompt, the drawer or
        // the navigation open, and Start pressed.
        try? await Task.sleep(for: .seconds(1))
        if let m = model {
            await snapshotSetup(m, env: env, path: path, delay: delay)
            await snapshotPrompt(m, env: env, path: path, delay: delay)
            await snapshotAssets(m, env: env, path: path, delay: delay)
            await snapshotLayers(m, env: env, path: path, delay: delay)
            await snapshotLooks(m, env: env, path: path, delay: delay)
            await snapshotTimeline(m, env: env, path: path, delay: delay)
            await snapshotAtlas(m, env: env, path: path, delay: delay)
            await snapshotScene3D(m, env: env, path: path, delay: delay)
            await snapshotTasks(m, env: env, path: path, delay: delay)
            await snapshotAgent(m, env: env, path: path, delay: delay)
        }
        await snapshotWindows(env: env, path: path, delay: delay)
        await snapshotSettings(env: env, path: path, delay: delay)
        try? await Task.sleep(for: .seconds(max(0, delay - 1)))
        await snapshotSettingsScroll(env: env, path: path, delay: delay)
        let settings = env["VALTZ_SNAPSHOT_SETTINGS"] != nil
        @MainActor func target() -> NSWindow? {
            if settings,
               let w = NSApp.windows.first(where: {
                   $0.isVisible && $0.identifier?.rawValue
                       .contains("Settings") == true
               }) ?? NSApp.keyWindow {
                return w
            }
            return NSApp.windows.first(where: { $0.isVisible })
        }
        await snapshotPlanner(env: env, path: path, delay: delay)
        do {
            // VALTZ_SNAPSHOT_APPKIT=1: skip ScreenCaptureKit, draw the
            // whole window frame (title bar included) with AppKit.
            if env["VALTZ_SNAPSHOT_APPKIT"] != nil {
                throw CocoaError(.featureUnsupported)
            }
            let content = try await SCShareableContent.currentProcess
            let number = target().map { CGWindowID($0.windowNumber) }
            guard let win = content.windows.first(where: {
                $0.isOnScreen && $0.windowLayer == 0
                    && (number == nil || $0.windowID == number)
            }) else { throw CocoaError(.fileNoSuchFile) }
            let filter = SCContentFilter(desktopIndependentWindow: win)
            let cfg = SCStreamConfiguration()
            let scale = CGFloat(filter.pointPixelScale)
            cfg.width = Int(filter.contentRect.width * scale)
            cfg.height = Int(filter.contentRect.height * scale)
            cfg.showsCursor = false
            let img = try await SCScreenshotManager.captureImage(
                contentFilter: filter, configuration: cfg)
            let url = URL(fileURLWithPath: path) as CFURL
            if let dst = CGImageDestinationCreateWithURL(
                url, UTType.png.identifier as CFString, 1, nil) {
                CGImageDestinationAddImage(dst, img, nil)
                CGImageDestinationFinalize(dst)
            }
        } catch {
            FileHandle.standardError.write(Data(
                "snapshot: ScreenCaptureKit unavailable (\(error.localizedDescription)); using cacheDisplay\n".utf8))
            if let content = target()?.contentView,
                let view = content.superview ?? Optional(content),
                let rep = view.bitmapImageRepForCachingDisplay(
                    in: view.bounds) {
                view.cacheDisplay(in: view.bounds, to: rep)
                try? rep.representation(using: .png, properties: [:])?
                    .write(to: URL(fileURLWithPath: path))
            }
        }
        await snapshotSummary(env: env, path: path, delay: delay)
        NSApp.terminate(nil)
    }

    /// The main thread's stalls during a sweep (Self.sweep).
    @MainActor
    final class StallWatch {
        var longest = 0.0
        var over20 = 0
        func note(_ late: Double) {
            longest = max(longest, late)
            if late > 0.02 { over20 += 1 }
        }
    }

    /// When the last click was posted (a snapshot run): how long a
    /// click takes to act is measured from it.
    @MainActor static var postedClickAt: CFTimeInterval = 0

    /// Its window closed, Valtz quits -- the EDITOR's: a window closed
    /// before that one has been there never quits it. Sparkle's update
    /// permission prompt can come up first (its short delay elapses while
    /// launch is busy), and answering it closed the only window: Valtz
    /// quit at once, without a word.
    func applicationShouldTerminateAfterLastWindowClosed(
        _ sender: NSApplication
    ) -> Bool {
        MainActor.assumeIsolated {
            EditorWindows.shared.models.contains { $0.editorWasShown }
        }
    }

    /// Unsaved changes: saved, let go, or the quit cancelled. Tasks under
    /// way: asked about, and -- agreed -- stopped before Valtz quits, the
    /// window veiled meanwhile (AppModel.prepareClose): the quit waits.
    /// Every window's, in turn (EditorWindows.quitReply): one asked
    /// already, as its window closed, is not asked again.
    @MainActor
    func applicationShouldTerminate(
        _ sender: NSApplication
    ) -> NSApplication.TerminateReply {
        EditorWindows.shared.quitReply()
    }

    /// Back in front: a linked original may have moved or changed while
    /// Valtz was not -- which the project's records do not say.
    @MainActor
    func applicationDidBecomeActive(_ notification: Notification) {
        for m in EditorWindows.shared.models { m.recheckLinks() }
    }

    @MainActor
    func applicationWillTerminate(_ notification: Notification) {
        // Stop the engine (finishing or cancelling the running job) and
        // close the project databases before the process exits.
        EditorWindows.shared.shutdown()
    }
}
