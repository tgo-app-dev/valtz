import AppKit
import SwiftUI
import UniformTypeIdentifiers

/// The window: the current mode full-bleed under a Preview-style title
/// bar (TitleBarContent), the inspector column on the right when asked
/// for, and the navigation bar's card tabs along the left unless ☰ hid
/// it (NavBar).
struct RootView: View {
    @Bindable var model: AppModel
    @Environment(\.colorScheme) private var scheme
    /// A drag over the window, and whether it holds a Valtz project
    /// (ProjectDropDelegate).
    @State private var projectDrag = ProjectDrag()

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 0) {
                if model.navOpen {
                    NavBar(model: model)
                        .transition(.move(edge: .leading)
                            .combined(with: .opacity))
                }
                HStack(spacing: 0) {
                    main
                    // A plain column rather than SwiftUI's .inspector,
                    // which over-sizes the stage.
                    if model.showsInspectorColumn {
                        InspectorColumn(model: model)
                    }
                    // Gen (DESIGN §10a Gen): the scratch tray and the
                    // asset library in the inspector's place.
                    if model.genMode && model.screen == .editor {
                        GenShelfColumn(model: model)
                    }
                }
                // The room the inspector's width is held to (the editor
                // keeps its least): the bar's is not the editor's.
                .onGeometryChange(for: CGFloat.self) {
                    $0.size.width
                } action: {
                    model.rootWidth = $0
                }
            }
            // The editor keeps its width beside it: the window widened
            // for it, and narrowed back after (AppModel.fitWindowToInspector).
            .onChange(of: model.showsInspectorColumn) { _, _ in
                model.fitWindowToInspector()
            }
            .animation(AppModel.motion, value: model.genMode)
            // The machine's load and thermal state, the window's width
            // (View › Show Status Bar).
            if model.showsStatusBar {
                StatusBar(model: model)
                    .transition(.move(edge: .bottom).combined(with: .opacity))
            }
        }
        // A project dropped anywhere no panel takes a drop of its own:
        // opened, the one open asked about first; other media -- files,
        // a browser's picture, an app's bytes, a link: into Assets.
        .onDrop(of: DroppedMedia.dropTypes,
                delegate: ProjectDropDelegate(model: model,
                                              drag: $projectDrag))
        .overlay {
            if projectDrag.showsProject {
                ProjectDropMark()
                    .transition(.opacity)
                    .allowsHitTesting(false)
            }
        }
        .animation(.easeInOut(duration: 0.15),
                   value: projectDrag.showsProject)
        // Render Again (Assets' menu, DESIGN §4t): a program's size,
        // length and seed.
        .sheet(item: $model.renderAgain) { f in
            RenderAgainSheet(model: model, form: f)
        }
        // A fleet job running here (DESIGN §11): the window given over to
        // it -- its controls out of reach, the mark in blue, the job's
        // progress.
        .disabled(model.windowGivenOver)
        .overlay {
            if let s = model.fleetServing {
                FleetServingOverlay(serving: s)
                    .transition(.opacity)
            }
        }
        // A closed project's tasks being stopped -- a quit, another project
        // -- the window given over to the wait, saying what it waits for.
        .overlay {
            if let c = model.closingTasks {
                ClosingTasksOverlay(closing: c)
                    .transition(.opacity)
            }
        }
        // A movie of several audio tracks being imported: which to keep.
        .overlay {
            if let a = model.audioTrackAsk {
                AudioTrackChooser(model: model, ask: a)
                    .id(a.id)
                    .transition(.opacity.combined(with: .scale(scale: 0.96)))
            }
        }
        .fleetAskAlert(model)
        // The intro's downloads as a chip, in the tour's window while it
        // runs (DESIGN §10e).
        .overlay(alignment: .bottomTrailing) {
            let intro = Onboarding.shared
            if intro.chip, intro.demo == nil || intro.demo === model {
                OnboardingChip(intro: intro)
            }
        }
        // The title bar's bottom edge: while the pointer is over the title
        // bar, and always while the inspector or the markup toolbar sits
        // under it.
        .overlay(alignment: .top) {
            let editor = model.screen == .editor
            let shown = model.titlebarHover || model.screen != .editor
                || (editor && (model.inspectorOpen || model.markupOpen
                               || model.promptImmersive))
            Rectangle()
                .fill(Color(nsColor: .separatorColor))
                .frame(height: 1)
                .opacity(shown ? 1 : 0)
                .animation(.easeInOut(duration: 0.2), value: shown)
                .allowsHitTesting(false)
        }
        .background {
            TitlebarHoverDetector { model.titlebarHover = $0 }
                .frame(width: 0, height: 0)
        }
        .onChange(of: model.searchText) { model.searchChanged() }
        // What it looks through changed: found again, the current kept.
        .onChange(of: model.searchSourceKey) { model.refreshSearch() }
        // The Agent no longer offered (switched off, its model gone):
        // its screen gives way to the editor.
        .onChange(of: model.agentTabOffered) { _, offered in
            if !offered && model.screen == .agent { model.show(.editor) }
        }
        // Unsaved changes: the dot in the window's close button.
        .onChange(of: model.document.dirty, initial: true) { _, dirty in
            model.editorWindow?.isDocumentEdited =
                dirty && !model.isAnonymous
        }
        // The markup toolbar put away, or another picture on the stage:
        // what it had selected is let go -- not when the stage now shows
        // the picture it is on (the edited copy the first mark on a flat
        // picture makes: its new text lost the selection, and the focus).
        .onChange(of: model.markupOpen) { _, open in
            if !open { model.commitSelection() }
        }
        .onChange(of: model.stagePicture?.id) { _, id in
            if model.markup.selectionAsset != id { model.commitSelection() }
        }
        // Several tasks under way: Assets shows them (AppModel.revealTasks)
        // -- as their number reaches two, not again while it stays there;
        // unless Settings › General › Generations says not to.
        .onChange(of: model.tasks.count) { was, now in
            if was < 2 && now >= 2 && model.revealsTasks {
                model.revealTasks()
            }
        }
        // The window, for a project's size (AppModel.editorWindow).
        .background(WindowReader { model.editorWindow = $0 })
        .navigationTitle(model.windowTitle)
        .toolbar { TitleBarContent(model: model, scheme: scheme) }
        .toolbarBackgroundVisibility(.hidden, for: .windowToolbar)
        .background(Color(nsColor: .windowBackgroundColor))
    }

    /// The current mode -- under the markup toolbar, a row of its own
    /// below the title bar, as Preview's. Immersive prompt editing takes
    /// the editor's place, under its own toolbar.
    private var main: some View {
        ZStack(alignment: .topLeading) {
            switch model.screen {
            case .editor:
                VStack(spacing: 0) {
                    // The Prompt Editor's toolbar, or the markup toolbar:
                    // the editor grows the prompt card itself (SimpleView).
                    if model.promptImmersive {
                        PromptBar(model: model)
                            // Its foot: the small stage keeps clear of it.
                            .onGeometryChange(for: CGFloat.self) {
                                $0.frame(in: .global).maxY
                            } action: { model.editorToolbarBottom = $0 }
                            .transition(.move(edge: .top)
                                .combined(with: .opacity))
                    } else if model.markupOpen && !model.viewOnly
                                && model.sceneOnStage {
                        // A 3-D composition alone on the stage: the
                        // markup toolbar edits it in 3-D (DESIGN §6c).
                        Scene3DToolbar(model: model)
                            .transition(.move(edge: .top)
                                .combined(with: .opacity))
                    } else if model.markupOpen && !model.viewOnly {
                        MarkupBar(model: model)
                            .tourTarget("markup.bar")
                            .transition(.move(edge: .top)
                                .combined(with: .opacity))
                    }
                    SimpleView(model: model)
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                }
            case .atlas:
                AtlasView(model: model)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            case .agent:
                AgentScreen(model: model)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            case .trainer:
                TrainerView(model: model, trainer: model.trainer)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            case .log:
                LogView(model: model)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            }

        }
    }
}

/// The inspector at the window's right, with its edge.
struct InspectorColumn: View {
    @Bindable var model: AppModel

    /// Its LEAST width, the edge included: what the window widens by for
    /// it at the least (AppModel.windowMinWidth). Its left edge is dragged
    /// wider (AppModel.inspectorWidth), the editor beside it -- the stage,
    /// the timeline, the prompt box -- taking what is left.
    static let width: CGFloat = 301

    var body: some View {
        HStack(spacing: 0) {
            Divider()
            InspectorView(model: model)
                .frame(width: model.inspectorShownWidth - 1)
                .tourTarget("inspector")
        }
        // The edge's grip: a few points either side of the divider, over
        // it -- AppKit's, so its cursor and drag are the window's own.
        .overlay(alignment: .leading) {
            InspectorEdgeGrip(model: model)
                .frame(width: 8)
                .offset(x: -4)
        }
        .transition(.move(edge: .trailing).combined(with: .opacity))
    }
}

/// The inspector's left edge, dragged: the column wider or narrower (its
/// first width the least), the resize cursor over it. An AppKit view: a
/// SwiftUI drag gesture takes no event the snapshot hooks post.
struct InspectorEdgeGrip: View {
    let model: AppModel

    var body: some View {
        // Leftward is wider: the column grows into the editor.
        EdgeGrip(start: { model.inspectorShownWidth },
                 drag: { start, dx in model.dragInspector(to: start - dx) },
                 reset: { model.dragInspector(to: InspectorColumn.width) },
                 role: .inspector)
    }
}

/// A column's EDGE dragged sideways -- the inspector's left edge, the
/// Prompt Editor's card's -- the resize cursor over it: `start` the
/// width as the drag begins, `drag` handed it and how far the pointer
/// went (rightward positive), `reset` a double-click's.
struct EdgeGrip: NSViewRepresentable {
    enum Role { case inspector, editor }
    let start: () -> CGFloat
    let drag: (CGFloat, CGFloat) -> Void
    let reset: () -> Void
    var role: Role = .inspector

    func makeNSView(context: Context) -> GripView {
        let v = GripView()
        update(v)
        return v
    }

    func updateNSView(_ v: GripView, context: Context) { update(v) }

    private func update(_ v: GripView) {
        v.start = start
        v.drag = drag
        v.reset = reset
        v.role = role
    }

    final class GripView: NSView {
        var start: () -> CGFloat = { 0 }
        var drag: (CGFloat, CGFloat) -> Void = { _, _ in }
        var reset: () -> Void = {}
        var role: Role = .inspector
        private var startX: CGFloat = 0
        private var startWidth: CGFloat = 0

        private var dragging = false

        // The resize cursor while the pointer is over the edge or drags
        // from it, as the timeline's top edge has it (Timeline's
        // HandleView): a cursor rect here was SwiftUI's hosting view's to
        // override, and the cursor stayed the arrow (2026-12-01). An area
        // on its BOUNDS -- hosted by SwiftUI its visibleRect is the whole
        // window -- each setting asking where the pointer is now, and a
        // watch on the window's moves while the cursor is the edge's.
        override func updateTrackingAreas() {
            super.updateTrackingAreas()
            trackingAreas.forEach(removeTrackingArea)
            addTrackingArea(NSTrackingArea(
                rect: bounds,
                options: [.mouseEnteredAndExited, .cursorUpdate,
                          .activeInKeyWindow],
                owner: self))
        }

        override func setFrameSize(_ s: NSSize) {
            super.setFrameSize(s)
            updateTrackingAreas()
        }

        override func cursorUpdate(with e: NSEvent) { settle() }
        override func mouseEntered(with e: NSEvent) { settle() }
        override func mouseExited(with e: NSEvent) {
            settle()
            DispatchQueue.main.async { [weak self] in self?.settle() }
        }

        override func viewWillMove(toWindow w: NSWindow?) {
            if w == nil { disarm() }
            super.viewWillMove(toWindow: w)
        }

        /// The edges on screen (the hooks: INSPECTOR_EDGE, the planner's
        /// `editoredge`).
        nonisolated(unsafe) static weak var shown: GripView?
        nonisolated(unsafe) static weak var editorShown: GripView?

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            guard window != nil else { return }
            switch role {
            case .inspector: Self.shown = self
            case .editor: Self.editorShown = self
            }
        }

        /// The pointer over the edge NOW, by its bounds.
        var pointerOver: Bool {
            guard let window, !isHiddenOrHasHiddenAncestor else {
                return false
            }
            let p = convert(window.convertPoint(fromScreen:
                                NSEvent.mouseLocation), from: nil)
            return bounds.contains(p)
        }

        func settle() {
            if dragging || pointerOver {
                NSCursor.columnResize.set()
                arm()
            } else {
                if NSCursor.current == NSCursor.columnResize {
                    NSCursor.arrow.set()
                }
                disarm()
            }
        }

        private var monitor: Any?
        private var reportedMoves: Bool?

        private func arm() {
            guard monitor == nil, let window else { return }
            reportedMoves = window.acceptsMouseMovedEvents
            window.acceptsMouseMovedEvents = true
            monitor = NSEvent.addLocalMonitorForEvents(
                matching: [.mouseMoved, .mouseExited]) { [weak self] e in
                if let self, e.window === self.window {
                    // After the event's own handling: what it sets first.
                    DispatchQueue.main.async { self.settle() }
                }
                return e
            }
        }

        private func disarm() {
            if let monitor { NSEvent.removeMonitor(monitor) }
            monitor = nil
            if let reportedMoves, let window {
                window.acceptsMouseMovedEvents = reportedMoves
            }
            reportedMoves = nil
        }

        // Dragged at once, the window in front or not.
        override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

        override func mouseDown(with event: NSEvent) {
            startX = event.locationInWindow.x
            startWidth = start()
            dragging = true
            settle()
        }

        override func mouseDragged(with event: NSEvent) {
            drag(startWidth, event.locationInWindow.x - startX)
            NSCursor.columnResize.set()
        }

        // A double-click puts it back as it was laid out at first.
        override func mouseUp(with event: NSEvent) {
            dragging = false
            if event.clickCount == 2 { reset() }
            settle()
        }

        /// A drag as the pointer makes it, for the hooks: from the edge,
        /// `dx` points sideways.
        func scriptedDrag(_ dx: CGFloat) {
            startWidth = start()
            drag(startWidth, dx)
        }

        /// The cursor it shows now (the hooks).
        var cursorShown: Bool { NSCursor.current == NSCursor.columnResize }
    }
}

/// A HAIRLINE at `seam` (points from its left) that fades in as the
/// pointer nears it within the view's bounds -- 0 at its edges, 1 at the
/// seam -- and out as it leaves. It takes no click or hover of anyone's:
/// its tracking area hears the pointer beside the views under it.
struct SeamHint: NSViewRepresentable {
    let seam: CGFloat

    func makeNSView(context: Context) -> HintView {
        let v = HintView()
        v.seam = seam
        return v
    }

    func updateNSView(_ v: HintView, context: Context) {
        v.seam = seam
        v.place()
    }

    final class HintView: NSView {
        var seam: CGFloat = 0
        /// Clear at its ends, strongest at its middle: it fades out before
        /// the toolbar above and the status bar below.
        private let line = CAGradientLayer()
        /// What it leaves bare at either end, points.
        static let endMargin: CGFloat = 16
        /// How near the pointer is, 0...1 (the hooks).
        private(set) var nearness: CGFloat = 0
        nonisolated(unsafe) static weak var shown: HintView?

        override init(frame: NSRect) {
            super.init(frame: frame)
            wantsLayer = true
            line.opacity = 0
            layer?.addSublayer(line)
        }

        required init?(coder: NSCoder) { fatalError() }

        override var isFlipped: Bool { true }
        // Never a click's target: the rail's tabs and the grip under it
        // keep theirs.
        override func hitTest(_ p: NSPoint) -> NSView? { nil }

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            if window != nil { Self.shown = self }
        }

        override func updateTrackingAreas() {
            super.updateTrackingAreas()
            trackingAreas.forEach(removeTrackingArea)
            addTrackingArea(NSTrackingArea(
                rect: bounds,
                options: [.mouseEnteredAndExited, .mouseMoved,
                          .activeInKeyWindow],
                owner: self))
        }

        override func setFrameSize(_ s: NSSize) {
            super.setFrameSize(s)
            updateTrackingAreas()
            place()
        }

        override func viewDidChangeEffectiveAppearance() {
            super.viewDidChangeEffectiveAppearance()
            place()
        }

        func place() {
            let scale = window?.backingScaleFactor ?? 2
            let w = 1 / scale
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            // Clear of the toolbar and the status bar by a margin, then
            // faded in over most of its length to the middle.
            let margin = min(Self.endMargin, bounds.height / 4)
            line.frame = CGRect(x: (seam * scale).rounded() / scale - w / 2,
                                y: margin, width: w,
                                height: max(0, bounds.height - 2 * margin))
            effectiveAppearance.performAsCurrentDrawingAppearance {
                let c = NSColor.labelColor.withAlphaComponent(0.45)
                line.colors = [c.withAlphaComponent(0).cgColor,
                               c.cgColor,
                               c.withAlphaComponent(0).cgColor]
            }
            line.locations = [0, 0.5, 1]
            line.startPoint = CGPoint(x: 0.5, y: 0)
            line.endPoint = CGPoint(x: 0.5, y: 1)
            CATransaction.commit()
        }

        override func mouseEntered(with e: NSEvent) { follow(e) }
        override func mouseMoved(with e: NSEvent) { follow(e) }
        override func mouseExited(with e: NSEvent) { show(0) }

        private func follow(_ e: NSEvent) {
            let p = convert(e.locationInWindow, from: nil)
            guard bounds.contains(p) else { return show(0) }
            // Linear from each edge of the area to the seam.
            let reach = p.x < seam ? max(1, seam) : max(1, bounds.width - seam)
            show(max(0, min(1, 1 - abs(p.x - seam) / reach)))
        }

        /// The hairline at `n` (eased in and out, a short fade).
        func show(_ n: CGFloat) {
            nearness = n
            CATransaction.begin()
            CATransaction.setAnimationDuration(0.18)
            line.opacity = Float(n)
            CATransaction.commit()
        }
    }
}

extension Color {
    /// The grey of Valtz's panels -- the composer's tray, the inspector:
    /// opaque, a shade off the window in either appearance.
    static let valtzPanel = Color(nsColor: NSColor(name: "valtz.panel") { a in
        a.bestMatch(from: [.darkAqua, .vibrantDark]) != nil
            ? NSColor(srgbRed: 0.165, green: 0.165, blue: 0.175, alpha: 1)
            : NSColor(srgbRed: 0.953, green: 0.953, blue: 0.961, alpha: 1)
    })
}

/// The NAVIGATION BAR: the screens down the window's left -- Edit, View
/// (the editor view only; Tab too), Atlas at the top; Train (Settings ›
/// Experimental's LoRA trainer) and Log, which are not the project's, a
/// group of their own above Settings (⌘,) at the foot -- each its icon
/// over its word. It lies on the window's own ground, no seam between
/// it and the screen: the icons ENGRAVED in it, the selected one -- and
/// the one under the pointer -- raised in a Liquid Glass bubble (a
/// circle for Settings). ☰ in the title bar hides it and shows it again
/// (AppModel.navOpen, remembered).
struct NavBar: View {
    @Bindable var model: AppModel
    @Environment(\.openSettings) private var openSettings
    @Environment(\.colorScheme) private var scheme
    @State private var settingsHover = false

    /// Its width: the tabs' bubbles and the room either side of them.
    static let width: CGFloat = 2 * side + NavTab.width
    static let side: CGFloat = 6
    private static let gap: CGFloat = 4
    private static let top: CGFloat = 10

    /// A tab: what it shows and whether it is the one selected.
    private struct Tab: Identifiable {
        let id: String
        let title: String
        let symbol: String
        let selected: Bool
        let hint: String?
        /// What the screen is for: its tooltip.
        var about: String = ""
        let action: () -> Void
    }

    /// The project's screens: the editor, the editor view only, the Atlas
    /// -- and the Agent's, where it is offered.
    private var projectTabs: [Tab] {
        let editing = model.screen == .editor
        return [
            // Gen (DESIGN §10a Gen): the editor made for making.
            Tab(id: "gen",
                title: String(localized: "nav.gen", defaultValue: "Gen"),
                symbol: "wand.and.stars",
                selected: editing && model.genMode, hint: nil,
                about: String(localized: "Gen: one-off generations — try prompts, models, batches and seeds; what is made waits in the Scratch Tray, temporary, and joins the project only once accepted")) {
                model.showGen()
            },
            Tab(id: "edit", title: AppScreen.editor.tabLabel,
                symbol: AppScreen.editor.symbol,
                selected: editing && !model.viewOnly && !model.genMode,
                hint: nil,
                about: String(localized: "Edit: the project itself — timelines and booklets of pages, layers and markup, clips continued, looks, crops and keyframes that never change the originals")) {
                model.show(.editor)
            },
            Tab(id: "view", title: String(localized: "View"),
                symbol: "eye", selected: editing && model.viewOnly,
                hint: String(localized: "Tab"),
                about: String(localized: "View: the stage alone, nothing to change — to look at the work or show it (Tab)")) {
                model.showViewOnly()
            },
            screenTab(.atlas),
        ] + (model.agentTabOffered ? [screenTab(.agent)] : [])
    }

    /// What is not the project's: the trainer, where it is on, the log.
    private var otherTabs: [Tab] {
        (model.trainerEnabled ? [screenTab(.trainer)] : [])
            + [screenTab(.log)]
    }

    private func screenTab(_ s: AppScreen) -> Tab {
        Tab(id: s.rawValue, title: s.tabLabel, symbol: s.symbol,
            selected: model.screen == s, hint: nil,
            about: Self.about(s)) { model.show(s) }
    }

    /// What each screen is for: its tab's tooltip.
    private static func about(_ s: AppScreen) -> String {
        switch s {
        case .editor:
            String(localized: "Edit: the project itself")
        case .atlas:
            String(localized: "Atlas: the project as a graph — what each asset is made from and goes into, generations set up as nodes")
        case .agent:
            String(localized: "Agent: ask Valtz's agent, which works on the project with its tools, step by step")
        case .trainer:
            String(localized: "Train: teach a model a subject or a style — a LoRA trained from your pictures and clips")
        case .log:
            String(localized: "Log: what Valtz and its engine report, to search and copy")
        }
    }

    var body: some View {
        GlassEffectContainer(spacing: Self.gap) {
            VStack(spacing: Self.gap) {
                ForEach(projectTabs) { tab($0) }
                Spacer(minLength: 20)
                ForEach(otherTabs) { tab($0) }
                settings
                    .padding(.top, 8)
            }
            .padding(.top, Self.top)
            .padding(.bottom, 12)
        }
        .frame(width: Self.width)
        .frame(maxHeight: .infinity, alignment: .top)
        // The window's own ground: no seam between it and the screen.
        .background(Color(nsColor: .windowBackgroundColor))
    }

    private func tab(_ t: Tab) -> some View {
        NavTab(title: t.title, about: t.about, symbol: t.symbol,
               selected: t.selected,
               probed: model.navHoverProbe == t.id, scheme: scheme,
               action: t.action)
            .modifier(HintIf(hint: t.hint))
            // The intro's tour points at a screen's tab: "nav.gen", ...
            .tourTarget("nav.\(t.id)")
    }

    /// Settings (⌘,): its gear engraved, a glass circle under the
    /// pointer.
    private var settings: some View {
        Button { openSettings() } label: {
            Image(systemName: "gearshape")
                .font(.system(size: 15.5))
                .modifier(Engraved(scheme: scheme, on: true))
                .frame(width: 34, height: 34)
                .glassEffect(settingsHover
                             || model.navHoverProbe == "settings"
                             ? .regular : .identity,
                             in: Circle())
                .contentShape(Circle())
        }
        .buttonStyle(.plain)
        .help(String(localized: "Settings: models and their downloads, storage, the helper, the fleet and how Valtz runs (⌘,)"))
        .accessibilityLabel(Text("Settings"))
        .shortcutHint("⌘,")
        .tourTarget("nav.settings")
        .onHover { settingsHover = $0 }
        .animation(.smooth(duration: 0.18), value: settingsHover)
    }
}

/// A key's label (⌘? held) on a tab, where it has one.
private struct HintIf: ViewModifier {
    let hint: String?
    func body(content: Content) -> some View {
        if let hint { content.shortcutHint(hint) } else { content }
    }
}

/// Engraved in the window: the mark's own colour darkened inside along
/// its upper edge, a hairline of light under its lower one -- as a
/// letterpress cut catches the light. Off, the mark in `plain`. (It
/// sets the colour itself: a style set inside it would win.)
private struct Engraved: ViewModifier {
    let scheme: ColorScheme
    let on: Bool
    var plain: Color = .primary
    func body(content: Content) -> some View {
        if on {
            let dark = scheme == .dark
            content
                .foregroundStyle(Color.primary.opacity(dark ? 0.42 : 0.40)
                    .shadow(.inner(color: .black.opacity(dark ? 0.85
                                                              : 0.55),
                                   radius: 0.5, y: 1)))
                .shadow(color: .white.opacity(dark ? 0.13 : 0.95),
                        radius: 0, y: 1)
        } else {
            content.foregroundStyle(plain)
        }
    }
}

/// One tab: its icon over its word -- engraved, or, selected or under
/// the pointer, raised in a glass bubble.
private struct NavTab: View {
    let title: String   // already localized
    let about: String   // its tooltip, already localized
    let symbol: String
    let selected: Bool
    /// Drawn as under the pointer (a snapshot run's).
    let probed: Bool
    let scheme: ColorScheme
    let action: () -> Void
    @State private var hovering = false

    /// Its icon's box, and the room round it -- the same above it, left
    /// and right of it; its word under it, no wider than it.
    static let icon: CGFloat = 26.5
    static let pad: CGFloat = 7
    /// Its bubble's width: the icon and its padding.
    static let width: CGFloat = icon + 2 * pad
    static let radius: CGFloat = 12

    var body: some View {
        let raised = selected || hovering || probed
        Button(action: action) {
            VStack(spacing: 2) {
                Image(systemName: symbol)
                    .font(.system(size: 18.7))
                    .frame(width: Self.icon, height: Self.icon)
                    .modifier(Engraved(scheme: scheme, on: !selected,
                                       plain: .accentColor))
                Text(verbatim: title)
                    .font(.system(size: 9.35,
                                  weight: selected ? .semibold : .medium))
                    .modifier(Engraved(scheme: scheme, on: !selected))
                    .lineLimit(1)
                    // Never wider than the bubble: a longer word shrinks.
                    .minimumScaleFactor(0.6)
                    .frame(width: Self.width - 4)
            }
            .padding(.top, Self.pad)
            .padding(.bottom, Self.pad - 1)
            .frame(width: Self.width)
            .glassEffect(raised ? .regular : .identity,
                         in: RoundedRectangle(cornerRadius: Self.radius,
                                              style: .continuous))
            .contentShape(RoundedRectangle(cornerRadius: Self.radius,
                                           style: .continuous))
        }
        .buttonStyle(.plain)
        .help(about.isEmpty ? title : about)
        .accessibilityLabel(Text(verbatim: title))
        .accessibilityAddTraits(selected ? [.isSelected, .isButton]
                                         : .isButton)
        .onHover { hovering = $0 }
        .animation(.smooth(duration: 0.18), value: hovering)
        .animation(.smooth(duration: 0.18), value: selected)
    }
}

/// The window a view is in, told when it has one.
/// Asks before the editor's window closes (its close button; ⌘W closes
/// the project, File › Close Project): standing in as the window's
/// delegate, `windowShouldClose` asks; everything else goes on to the
/// delegate SwiftUI gave the window, as it was. SwiftUI has no way to
/// refuse a window's close.
@MainActor
/// A closed project's TASKS being stopped (AppModel.closingTasks): the
/// window veiled and out of reach, saying what it waits for -- the work
/// still stopping -- and what comes once it has.
struct ClosingTasksOverlay: View {
    let closing: AppModel.ClosingTasks

    var body: some View {
        ZStack {
            // A veil: the window still seen, out of reach.
            Rectangle()
                .fill(Color(nsColor: .windowBackgroundColor).opacity(0.85))
                .ignoresSafeArea()
            VStack(spacing: 14) {
                ProgressView()
                    .controlSize(.large)
                Text("Stopping the work of “\(closing.project)”")
                    .font(.title3.weight(.semibold))
                    .multilineTextAlignment(.center)
                Text(next)
                    .foregroundStyle(.secondary)
                if closing.total > 0 {
                    ProgressView(value: Double(closing.total
                                               - closing.left.count),
                                 total: Double(closing.total))
                        .frame(width: 280)
                    VStack(alignment: .leading, spacing: 4) {
                        ForEach(Array(closing.left.prefix(5).enumerated()),
                                id: \.offset) { _, title in
                            Label {
                                Text(verbatim: title)
                            } icon: {
                                Image(systemName: "stop.circle")
                            }
                            .lineLimit(1)
                        }
                    }
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .frame(maxWidth: 380, alignment: .leading)
                }
            }
            .padding(40)
        }
        // Every click is the veil's.
        .contentShape(Rectangle())
        .onTapGesture {}
        .accessibilityElement(children: .combine)
    }

    /// What comes once it has stopped.
    private var next: String {
        switch closing.reason {
        case .quit:
            String(localized: "Valtz quits once it has stopped.")
        case .open, .newProject:
            String(localized: "The next project opens once it has stopped.")
        case .newAnonymous:
            String(localized: "A new anonymous project starts once it has stopped.")
        case .window:
            String(localized: "The window closes once it has stopped.")
        }
    }
}

@MainActor
final class WindowCloseGuard: NSObject, NSWindowDelegate,
                              NSMenuItemValidation {
    weak var window: NSWindow?
    nonisolated(unsafe) private weak var inner: NSWindowDelegate?
    private let ask: @MainActor () -> Bool

    init(window: NSWindow, ask: @escaping @MainActor () -> Bool) {
        self.window = window
        self.ask = ask
        super.init()
        inner = window.delegate
        window.delegate = self
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        if let i = inner, i.windowShouldClose?(sender) == false {
            return false
        }
        return ask()
    }

    /// Edit › Paste reaching the window -- no view on its way took it (an
    /// empty stage, a list with the keyboard): markup objects pasted on the
    /// stage (AppModel.pasteMarkupAnywhere).
    var onPaste: (@MainActor () -> Void)?
    var canPaste: (@MainActor () -> Bool)?

    @MainActor @objc func paste(_ sender: Any?) { onPaste?() }

    @MainActor func validateMenuItem(_ item: NSMenuItem) -> Bool {
        if item.action == #selector(paste(_:)) { return canPaste?() ?? false }
        return true
    }

    nonisolated override func responds(to aSelector: Selector!) -> Bool {
        super.responds(to: aSelector)
            || (inner?.responds(to: aSelector) ?? false)
    }

    nonisolated override func forwardingTarget(for aSelector: Selector!)
        -> Any? {
        if let inner, inner.responds(to: aSelector) { return inner }
        return super.forwardingTarget(for: aSelector)
    }
}

private struct WindowReader: NSViewRepresentable {
    let found: (NSWindow) -> Void

    func makeNSView(context: Context) -> Probe {
        let v = Probe()
        v.found = found
        return v
    }

    func updateNSView(_ v: Probe, context: Context) {}

    /// Behind the whole editor: it takes no click or hover -- AppKit
    /// handed it every point SwiftUI left unclaimed (the gaps in the
    /// stage's bar among them).
    final class Probe: NSView {
        var found: ((NSWindow) -> Void)?

        override func hitTest(_ point: NSPoint) -> NSView? { nil }

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            if let window { found?(window) }
        }
    }
}

/// A Valtz PROJECT dragged over the window -- anywhere no panel takes the
/// drop for itself (the prompt, Assets, Layers, the timeline, the compare
/// bar keep theirs; the stage opens a project too) -- OPENS, the project
/// open asked about first, as the Finder's double-click opens one. Other
/// MEDIA let go there go into Assets, as on the list -- files (a
/// folder's pictures, clips and sounds), a browser's or Photos' picture,
/// an app's bytes, a link to media (DroppedMedia): with nothing on the
/// stage this is all of the editor, and it refused every file but a
/// project -- a Finder drag to an empty window's Assets came back (no
/// scripted drag reproduced it; let go here, it is taken all the same).
/// What the drag holds is told by its types as it comes in.
struct ProjectDropDelegate: DropDelegate {
    let model: AppModel
    @Binding var drag: ProjectDrag

    /// Read off the drag's pasteboard, not its providers (DroppedMedia):
    /// asked while the drag moves, a promise's providers would receive
    /// its files -- which AppKit refuses outside a perform, aborting.
    /// The drag's own pasteboard (DragBoard: a Dock stack's is not the
    /// named drag pasteboard).
    private var pasteboard: NSPasteboard { DragBoard.pasteboard }

    func validateDrop(info: DropInfo) -> Bool {
        holds(pasteboard) != .nothing
    }

    func dropEntered(info: DropInfo) {
        drag.inside = true
        drag.holds = holds(pasteboard)
    }

    func dropUpdated(info: DropInfo) -> DropProposal? {
        DropProposal(operation: drag.holds == .nothing ? .forbidden : .copy)
    }

    func dropExited(info: DropInfo) {
        drag.inside = false
    }

    func performDrop(info: DropInfo) -> Bool {
        drag.inside = false
        let pb = pasteboard
        let intake = DroppedMedia.take(pb)
        if let url = intake.files.first(where: AppModel.isProjectFile) {
            model.openDropped(url)
            return true
        }
        // View only, or an agent at work holding the project: nothing
        // goes into it.
        if model.viewOnly || model.agentHolds { return false }
        // Not the stage's own drag (its picture flattened, let go beside
        // it: nothing), nor a row of Assets.
        intake.files.removeAll { model.isStageDrag($0) }
        if DroppedMedia.isStage(pb) || !DroppedMedia.rows(pb).isEmpty {
            intake.files = []
        }
        // On Gen, the window is its stage: what is let go beside the
        // stage's own drop places -- the room around the empty stage's
        // mark, the margins between items -- goes where a drop on the
        // stage does, the Scratch Tray and the stage (reported: it went
        // to the Asset Library, the stage left empty).
        if model.genMode && model.screen == .editor {
            AppModel.dropLog.notice("taken on the window, for the Gen stage: \(intake.files.count) file(s), makes \(intake.makes)")
            model.takeIntoTray(intake, toStage: true)
            return true
        }
        AppModel.dropLog.notice("taken on the window: \(intake.files.count) file(s), makes \(intake.makes)")
        model.takeIntoAssets(intake, added: true)
        return true
    }

    /// What the drag holds: a Valtz project among its files, else media
    /// to take -- files (not the stage's own, nor a row of Assets),
    /// promised files, bytes, links.
    private func holds(_ pb: NSPasteboard) -> ProjectDrag.Holds {
        let p = DroppedMedia.peek(pb)
        if p.files.contains(where: AppModel.isProjectFile) { return .project }
        // View only, or an agent at work: nothing goes into the project.
        if model.viewOnly || model.agentHolds || DroppedMedia.isStage(pb)
            || !DroppedMedia.rows(pb).isEmpty {
            return .nothing
        }
        let files = p.files.filter { !model.isStageDrag($0) }
        return files.isEmpty && p.made == 0 ? .nothing : .files
    }
}

/// A drag over the window: whether it is still over it, and what it
/// holds -- refused only when it holds nothing to take.
struct ProjectDrag: Equatable {
    enum Holds { case project, files, nothing }
    var inside = false
    var holds: Holds?
    var showsProject: Bool { inside && holds == .project }
}

/// The window ringed in the accent while a project is over it, and what
/// letting go does.
private struct ProjectDropMark: View {
    var body: some View {
        ZStack {
            Color.accentColor.opacity(0.08)
            RoundedRectangle(cornerRadius: 10, style: .continuous)
                .strokeBorder(Color.accentColor, lineWidth: 3)
                .padding(4)
            Label("Open Project", systemImage: "folder")
                .font(.title3.weight(.semibold))
                .padding(.horizontal, 16)
                .padding(.vertical, 10)
                .background(.regularMaterial, in: Capsule())
        }
    }
}
