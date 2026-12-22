import AppKit
import SwiftUI
import UniformTypeIdentifiers
import os

/// The title bar, after Preview's: ☰, then the name of what is open
/// (the window title), then -- docked right -- groups of controls, each
/// its own glass capsule (drawn here, TitleBarControls):
///
///   start over (anonymous sessions) clear the session, delete its files
///   zoom       zoom out, actual size, the zoom level, fit, zoom in --
///              divided like Preview's; 1:1 and fit press in to show
///              the state they hold
///   compare    the compare under the stage, on or off (pressed in on):
///              a result turns it on only when it changed what was there
///   ground     the light bulb: the app light or dark, for proofing
///   markup     the markup toolbar
///   document   the inspector; share (a menu: Save…, then the system's
///              Share… -- AirDrop, Messages, Mail…)
///   search     the search field (TitleBarSearchField)
struct TitleBarContent: ToolbarContent {
    @Bindable var model: AppModel
    let scheme: ColorScheme

    var body: some ToolbarContent {
        ToolbarItem(placement: .navigation) {
            Button(action: model.toggleNav) {
                Label("Navigation", systemImage: "line.3.horizontal")
            }
            .background(TitleBarHitProbe())
            .tourTarget("title.nav")
            .help(model.navOpen ? "Hide navigation" : "Show navigation")
            .shortcutHint("⌃⌘N")
            .disabled(model.windowGivenOver)
        }

        // The name, drawn here rather than by the window (whose title is
        // kept for the Window menu), so simple mode's can be renamed.
        // The trainer is no project's: its own name and controls.
        if model.screen == .trainer {
            ToolbarItem(id: "valtz.trainer.title", placement: .navigation) {
                TrainerTitleField(trainer: model.trainer)
                    .background(TitleBarHitProbe())
            }
            .sharedBackgroundVisibility(.hidden)
        } else {
            ToolbarItem(placement: .navigation) {
                WindowTitleField(model: model)
                    .disabled(model.windowGivenOver)
                    .background(TitleBarHitProbe())
            }
            .sharedBackgroundVisibility(.hidden)
        }

        // Nothing else pushes the controls right: the window's title is
        // ours (WindowTitleField), and the search field is in the item.
        ToolbarSpacer(.flexible, placement: .primaryAction)

        // The groups draw their own glass capsules, in one item: with any
        // custom view among them, the toolbar folds every item after it
        // into one shared capsule and drops the spacers between groups.
        // They act on the editor: on the log there are none (an item
        // added and removed -- a hosted item does not redraw its content
        // for a change of screen).
        if model.screen == .trainer {
            ToolbarItem(id: "valtz.trainer.controls",
                        placement: .primaryAction) {
                TrainerTitleControls(trainer: model.trainer,
                                     find: model.findRequest)
                    .background(TitleBarHitProbe())
            }
            .sharedBackgroundVisibility(.hidden)
        }
        if model.screen == .log {
            ToolbarItem(id: "valtz.log.controls",
                        placement: .primaryAction) {
                LogTitleControls(log: model.logState, core: model.core,
                                 find: model.findRequest)
                    .background(TitleBarHitProbe())
            }
            .sharedBackgroundVisibility(.hidden)
        }
        if model.screen == .editor || model.screen == .agent
            || model.screen == .atlas {
            // Keyed by how many groups fit: the toolbar folds an item too
            // wide for it into its own ">>" and never brings it back as it
            // narrows -- a new item, laid out fresh, does.
            let gen = model.genMode ? ".gen" : ""
            ToolbarItem(id: "valtz.controls.\(model.screen.rawValue)\(gen).\(model.titleFitShown.count)",
                        placement: .primaryAction) {
                TitleBarControls(model: model, scheme: scheme)
                    .disabled(model.windowGivenOver)
            }
            .sharedBackgroundVisibility(.hidden)
        }
    }
}

/// The name of what is open, after ☰. Simple mode's session name renames
/// with a click: Return (or clicking away) keeps the new name, Escape --
/// or a blank one -- keeps the old. A project's name is shown as is.
struct WindowTitleField: View {
    @Bindable var model: AppModel
    @State private var draft = ""
    @State private var hovering = false
    @State private var clickWatch: Any?
    @State private var probe = ViewBox()
    @FocusState private var focused: Bool
    @Environment(\.controlActiveState) private var active

    private let font = Font.system(size: 15, weight: .semibold)
    // An agent at work holds the project: not renamed meanwhile.
    private var renamable: Bool {
        model.isAnonymous && !model.viewOnly && !model.agentHolds
    }

    var body: some View {
        Group {
            if model.renamingTitle && renamable {
                // Sized by its text, like the name it replaces.
                ZStack(alignment: .leading) {
                    Text(verbatim: draft.isEmpty ? " " : draft + "  ")
                        .font(font).hidden()
                    TextField("Name", text: $draft)
                        .textFieldStyle(.plain)
                        .font(font)
                        .focused($focused)
                        .onSubmit { model.renameSession(draft) }
                        .onExitCommand { model.renamingTitle = false }
                }
                .frame(minWidth: 120, alignment: .leading)
                .padding(.horizontal, 6)
                .padding(.vertical, 3)
                .background(FrameProbe(box: probe))
                .background(Capsule()
                    .fill(Color(nsColor: .textBackgroundColor)))
                .overlay(Capsule()
                    .strokeBorder(Color.accentColor.opacity(0.6)))
                .onAppear {
                    draft = model.anonymousName
                    focused = true
                    clickWatch = watchClicksAway()
                }
                .onDisappear {
                    if let clickWatch { NSEvent.removeMonitor(clickWatch) }
                    clickWatch = nil
                }
                .onChange(of: focused) { _, f in
                    if !f && model.renamingTitle { model.renameSession(draft) }
                }
            } else {
                // As Preview's: hovered, a ⌄ after it; clicked, the
                // file's panel under it -- its name, tags, where it is,
                // locked (ProjectFilePanel).
                HStack(spacing: 6) {
                    Text(verbatim: model.windowTitle)
                        .foregroundStyle(active == .inactive ? .secondary
                                                             : .primary)
                    if model.document.locked {
                        Image(systemName: "lock.fill")
                            .font(.system(size: 11))
                            .foregroundStyle(.secondary)
                            .help("Locked")
                    }
                    // Saved by itself (the panel's Auto Save): shown
                    // while the panel is not.
                    if model.document.autosave != "off",
                       !model.titlePanelOpen {
                        Image(systemName: "clock.arrow.circlepath")
                            .font(.system(size: 11))
                            .foregroundStyle(.secondary)
                            .help(model.autoSaveSummary)
                            .accessibilityLabel(Text(model.autoSaveSummary))
                    }
                    // Changes not saved yet (DESIGN §5b).
                    if model.document.dirty && !model.isAnonymous {
                        Text("Edited")
                            .foregroundStyle(.secondary)
                    }
                    Image(systemName: "chevron.down")
                        .font(.system(size: 10, weight: .semibold))
                        .foregroundStyle(.secondary)
                        .opacity(hovering || model.titlePanelOpen ? 1 : 0)
                }
                    .font(font)
                    .lineLimit(1)
                    .padding(.horizontal, 6)
                    .padding(.vertical, 3)
                    .background(RoundedRectangle(cornerRadius: 6)
                        .fill(Color.primary.opacity(
                            hovering || model.titlePanelOpen ? 0.07 : 0)))
                    .contentShape(Rectangle())
                    .onHover { hovering = $0 }
                    .onTapGesture {
                        if !model.viewOnly { model.titlePanelOpen.toggle() }
                    }
                    .appKitPopover(isPresented: $model.titlePanelOpen,
                                   arrowEdge: .bottom) {
                        ProjectFilePanel(model: model)
                    }
                    .help(Text("Name, tags, where it is, locked"))
            }
        }
        .animation(.smooth(duration: 0.15), value: hovering)
        // At most what leaves the zoom group and a ">>" their room: a
        // long name shortened, not the zoom folded.
        .frame(maxWidth: max(120, model.titleBarWidth - 136 - 300),
               alignment: .leading)
        .onGeometryChange(for: CGFloat.self) { $0.size.width } action: { w in
            model.measureTitle {
                if abs(w - model.titleFieldWidth) > 0.5 {
                    model.titleFieldWidth = w
                }
            }
        }
    }

    /// A click anywhere but the field -- the title bar around it, the
    /// stage, the prompt -- ends the renaming, keeping the name typed (as
    /// Return does); the click goes on to what it hit. Most of the window
    /// takes no focus of its own, so without this the field stayed open
    /// wherever one clicked -- and it could be open without the focus at
    /// all (the prompt takes it as the window appears).
    private func watchClicksAway() -> Any? {
        let box = probe
        return NSEvent.addLocalMonitorForEvents(
            matching: [.leftMouseDown, .rightMouseDown, .otherMouseDown]
        ) { event in
            guard let window = event.window, let field = box.view,
                  field.window === window else { return event }
            let inField = field.convert(field.bounds, to: nil)
                .insetBy(dx: -2, dy: -2)
                .contains(event.locationInWindow)
            guard !inField else { return event }
            MainActor.assumeIsolated {
                // The field's own focus, given up: its change keeps the
                // name (onChange below); without it, kept here.
                if let editor = window.firstResponder as? NSTextView,
                   editor.isFieldEditor,
                   let f = editor.delegate as? NSView,
                   f.isDescendant(of: field.superview ?? field) {
                    window.makeFirstResponder(nil)
                }
                if model.renamingTitle { model.renameSession(draft) }
            }
            return event
        }
    }
}

/// Where a SwiftUI view is in its window, for AppKit's events: a plain
/// view behind it, kept in a box.
final class ViewBox {
    weak var view: NSView?
}

struct FrameProbe: NSViewRepresentable {
    let box: ViewBox

    func makeNSView(context: Context) -> NSView {
        let v = NSView()
        box.view = v
        return v
    }

    func updateNSView(_ v: NSView, context: Context) { box.view = v }
}

/// Start Over (anonymous sessions only): the session -- prompt, result,
/// settings, adjustments -- is cleared and its files deleted from disk,
/// and a new one begins. Asks first when there is something to lose;
/// waits while something is running.
struct StartOverButton: View {
    @Bindable var model: AppModel
    @State private var confirming = false

    var body: some View {
        TitleBarButton(symbol: "arrow.counterclockwise", title: "Start Over",
                       help: "Start over — clear this session and delete its images") {
            if model.sessionHasWork {
                confirming = true
            } else {
                model.startOver()
            }
        }
        .titleBarCapsule()
        .disabled(model.isBusy)
        .confirmationDialog("Start over?", isPresented: $confirming) {
            Button("Start Over", role: .destructive) { model.startOver() }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("The prompt, the result and the settings are cleared, and this session's images are deleted from disk. Save anything you want to keep first.")
        }
    }
}

/// The groups right of the title, each its own glass capsule -- as many
/// as the window has room for. The toolbar folded the whole item into its
/// ">>" when it did not fit, and its menu held only Start Over; now the
/// groups fold themselves, right to left (search, inspector and share,
/// markup, light or dark, compare, start over), into a ">>" of ours whose
/// panel holds each -- the ZOOM group always shown.
struct TitleBarControls: View {
    @Bindable var model: AppModel
    let scheme: ColorScheme
    @State private var shareAnchor = MenuAnchor()

    typealias Fold = TitleBarFold

    var body: some View {
        controls(Set(model.titleBarShown))
            // (where a double-click is the controls', not the title bar's)
            .background(TitleBarHitProbe())
    }

    private func controls(_ on: Set<Fold>) -> some View {
        let folded = model.titleBarGroups.filter { !on.contains($0) }
        return GlassEffectContainer(spacing: 10) {
            HStack(spacing: 10) {
                ForEach(model.titleBarGroups.filter { on.contains($0) },
                        id: \.self) { f in
                    group(f)
                        .onGeometryChange(for: CGFloat.self) {
                            $0.size.width
                        } action: { w in
                            model.measureTitle {
                                if abs((model.titleGroupWidths[f] ?? 0) - w)
                                    > 0.5 {
                                    model.titleGroupWidths[f] = w
                                }
                            }
                        }
                }
                if !folded.isEmpty {
                    TitleBarButton(symbol: "chevron.right.2", title: "More",
                                   help: "More controls",
                                   on: model.titleMoreOpen) {
                        model.titleMoreOpen.toggle()
                    }
                    .background(MenuAnchorView(anchor: shareAnchor))
                    .titleBarCapsule()
                    .appKitPopover(isPresented: $model.titleMoreOpen,
                                   arrowEdge: .bottom) {
                        TitleBarOverflow(model: model, scheme: scheme,
                                         folded: folded,
                                         anchor: shareAnchor,
                                         close: { model.titleMoreOpen = false })
                    }
                }
            }
        }
        .fixedSize()
    }

    @ViewBuilder
    private func group(_ f: Fold) -> some View {
        switch f {
        case .startOver: StartOverButton(model: model)
        case .zoom:
            if model.screen == .atlas {
                AtlasZoomGroup(model: model)
                    .disabled(model.windowGivenOver)
            } else {
                ZoomGroup(model: model)
                    // Gen's stage zooms one picture or clip, two
                    // compared, or a picture marked up (canZoom).
                    .disabled(model.windowGivenOver)
            }
        case .clearStage:
            TitleBarButton(
                symbol: "rectangle.dashed", title: "Clear Stage",
                help: "Clear the stage: everything sent to it taken off",
                glyph: AnyView(ClearStageGlyph())) {
                model.clearGenStage()
            }
            .disabled(model.genStage.isEmpty || model.windowGivenOver)
            .titleBarCapsule()
            .tourTarget("gen.title.clear")
        case .arrange:
            TitleBarButton(
                symbol: "square.grid.3x3.square", title: "Arrange",
                help: "Arrange: every node back on the graph's grid, none over another") {
                model.atlasArrange()
            }
            .disabled(model.windowGivenOver || model.atlasPlaced.isEmpty)
            .titleBarCapsule()
        case .add:
            AtlasAddButton(model: model)
                .disabled(model.windowGivenOver)
        case .export where model.genMode:
            TitleBarButton(
                symbol: "square.and.arrow.up", title: "Export",
                help: model.canExportGenStage
                    ? "Export what is on the stage to files"
                    : "Put something on the stage to export it") {
                model.exportGenStage()
            }
            .disabled(!model.canExportGenStage || model.windowGivenOver)
            .titleBarCapsule()
            .tourTarget("gen.title.export")
        case .export:
            TitleBarButton(
                symbol: "square.and.arrow.up", title: "Export",
                help: model.canExportAtlasSelection
                    ? "Export the selected asset to a file"
                    : "Select an asset to export it") {
                model.exportAtlasSelection()
            }
            .disabled(!model.canExportAtlasSelection
                      || model.windowGivenOver)
            .titleBarCapsule()
        case .compare where model.genMode:
            TitleBarButton(
                symbol: "square.split.2x1", title: "Compare",
                help: model.canGenCompare
                    ? "Compare the two pictures on the stage"
                    : "Compare: put two pictures alone on the stage",
                on: model.genCompare) {
                model.toggleGenCompare()
            }
            .disabled(!model.canGenCompare)
            .titleBarCapsule()
            .tourTarget("gen.title.compare")
        case .compare:
            TitleBarButton(
                symbol: "square.split.2x1", title: "Compare",
                help: model.compareOn
                    ? "Hide the compare: A alone"
                    : "Compare: the picture before beside this one, or one dropped on A or B",
                on: model.compareOn) {
                model.toggleCompare()
            }
            .disabled(!model.canToggleCompare)
            .titleBarCapsule()
        case .light:
            TitleBarButton(
                symbol: scheme == .light ? "lightbulb.max.fill" : "lightbulb",
                title: "Light or Dark",
                help: scheme == .light ? "Proof on a dark background"
                                       : "Proof on a light background") {
                model.setAppearance(dark: scheme == .light, animated: true)
            }
            .titleBarCapsule()
        case .markup where model.genMode:
            TitleBarButton(
                symbol: "pencil.tip.crop.circle", title: "Markup",
                help: model.genMarkupCopy != nil
                    ? "Done: the marked-up copy goes to the Scratch Tray"
                    : model.genMarkupOnClip
                    ? "A clip is marked up in Edit, on a timeline"
                    : model.sceneOnStage
                    ? "Edit the 3-D scene: select, insert, move, rotate, scale"
                    : "Mark up a copy of the picture on the stage",
                on: model.genMarkupCopy != nil
                    || (model.sceneOnStage && model.markupOpen)) {
                model.toggleGenMarkup()
            }
            .disabled(!model.genMarkupOffered)
            .titleBarCapsule()
            .tourTarget("gen.title.markup")
        case .markup:
            TitleBarButton(
                symbol: "pencil.tip.crop.circle", title: "Markup",
                help: model.markupOpen ? "Hide the markup toolbar"
                                       : "Show the markup toolbar",
                on: model.markupOpen) {
                withAnimation(AppModel.motion) { model.markupOpen.toggle() }
            }
            .shortcutHint("⇧⌘A")
            // An agent at work: nothing drawn on the project.
            .disabled(model.agentHolds)
            .titleBarCapsule()
        case .inspector:
            HStack(spacing: 2) {
                TitleBarButton(
                    symbol: "info.circle", title: "Inspector",
                    help: model.inspectorOpen ? "Hide the inspector (⌥⌘I)"
                                              : "Show the inspector (⌥⌘I)",
                    on: model.inspectorOpen) {
                    withAnimation(AppModel.motion) {
                        model.inspectorOpen.toggle()
                    }
                }
                .shortcutHint("⌥⌘I")
                .tourTarget("title.inspector")
                // Its Save… (Export…): ⌘E -- the stage's, which the
                // Agent's screen does not show.
                if model.screen != .agent {
                    ShareButton(model: model)
                        .shortcutHint("⌘E")
                }
            }
            .disabled(model.windowGivenOver)
            .titleBarCapsule()
        case .search:
            TitleBarSearchField(model: model)
                .shortcutHint("⌘F")
                .disabled(model.windowGivenOver)
        }
    }
}

/// A group of the title bar's controls.
enum TitleBarFold: Hashable, CaseIterable, Sendable {
    case zoom, startOver, compare, light, markup, inspector, search
    /// The Atlas's: its + (a new prompt, timeline, still, audio) and
    /// the selected asset's Export.
    case add, export, arrange
    /// The Gen screen's: its stage emptied.
    case clearStage
}

extension AppModel {
    /// The title bar's groups this window holds now, left to right.
    var titleBarGroups: [TitleBarFold] {
        var g: [TitleBarFold] = []
        // The Atlas: its graph's zoom, its +, light or dark, Export and
        // the search through its nodes.
        if screen == .atlas {
            if isAnonymous { g.append(.startOver) }
            return g + [.zoom, .arrange, .add, .light, .export, .search]
        }
        // The Agent's screen: no stage to zoom, compare or mark up.
        if screen == .agent {
            if isAnonymous { g.append(.startOver) }
            return g + [.light, .inspector, .search]
        }
        // Gen (DESIGN §10a Gen): its stage cleared, two pictures compared,
        // one marked up; no inspector -- the tray is in its place.
        if genMode {
            if isAnonymous { g.append(.startOver) }
            return g + [.zoom, .clearStage, .compare, .light, .markup,
                        .export, .search]
        }
        if isAnonymous && !viewOnly { g.append(.startOver) }
        g += [.zoom, .compare, .light]
        if !viewOnly { g.append(.markup) }
        g += [.inspector, .search]
        return g
    }

    /// Those shown, in order: the zoom always; the rest while the room
    /// right of the name holds them, folding from the right (search,
    /// inspector and share, markup, light, compare, start over) -- a ">>"
    /// then holding them. The room: the window, less the ☰ and its
    /// buttons (136), the name, the spacer item (8), the bar's margin (4)
    /// and a little to spare.
    var titleBarFit: [TitleBarFold] { titleBarFit(over: []) }

    /// What the title bar shows: as settled, else -- its groups changed
    /// since (another screen, view only) -- worked out now, and settled
    /// after this pass.
    var titleBarShown: [TitleBarFold] {
        let groups = titleBarGroups
        if titleFitFor == groups { return titleFitShown }
        DispatchQueue.main.async { [weak self] in self?.settleTitleBar() }
        return titleBarFit
    }

    /// A measurement from the title bar's layout, taken after it: written
    /// in the pass, it asked for another (AppKit's layout-loop guard).
    func measureTitle(_ write: @escaping () -> Void) {
        titleMeasures.append(write)
        guard !titleSettleAsked else { return }
        titleSettleAsked = true
        DispatchQueue.main.async { [weak self] in self?.settleTitleBar() }
    }

    /// The measurements taken, then the fold worked out again. A fold
    /// that has changed four times in a second and a half is HELD two
    /// seconds -- whatever feeds it, it cannot spin the layout -- and the
    /// hold logged (category "title-bar").
    func settleTitleBar() {
        titleSettleAsked = false
        let writes = titleMeasures
        titleMeasures = []
        for w in writes { w() }
        let groups = titleBarGroups
        let now = Date()
        if titleFitFor == groups && now < titleFitHeldUntil {
            DispatchQueue.main.asyncAfter(
                deadline: .now() + titleFitHeldUntil.timeIntervalSince(now)
            ) { [weak self] in self?.settleTitleBar() }
            return
        }
        let fit = titleBarFit(over: titleFitFor == groups ? titleFitShown
                                                           : [])
        titleFitFor = groups
        guard fit != titleFitShown else { return }
        titleFitShown = fit
        titleFitChanges = titleFitChanges.filter {
            now.timeIntervalSince($0) < 1.5
        } + [now]
        if titleFitChanges.count >= 4 {
            titleFitHeldUntil = now.addingTimeInterval(2)
            titleFitChanges = []
            Logger(subsystem: "com.tgous.valtz", category: "title-bar")
                .notice("fold held: it changed 4 times in 1.5 s (width \(Int(self.titleBarWidth)), name \(Int(self.titleFieldWidth)))")
        }
    }

    /// The fold for the room there is. `shown`, the fold on screen: a
    /// group it left out comes back only with 8 points to spare, so a
    /// width at the edge does not bring it in and out.
    func titleBarFit(over shown: [TitleBarFold]) -> [TitleBarFold] {
        let all = titleBarGroups
        let spacing: CGFloat = 10
        let more: CGFloat = 36
        let base = titleBarWidth - 136 - titleFieldWidth - 26
        func room(_ gs: [TitleBarFold]) -> CGFloat {
            shown.isEmpty || gs.count <= shown.count ? base : base - 8
        }
        let est: [TitleBarFold: CGFloat] = [
            .zoom: 130, .startOver: 36, .compare: 36, .light: 36,
            .markup: 36, .inspector: 66, .search: 260, .add: 36,
            .export: 36, .arrange: 36, .clearStage: 36,
        ]
        func width(_ gs: [TitleBarFold]) -> CGFloat {
            gs.reduce(0) { $0 + (titleGroupWidths[$1] ?? est[$1] ?? 36) }
                + spacing * CGFloat(max(0, gs.count - 1))
        }
        if width(all) <= room(all) { return all }
        var keep = all
        for f in [TitleBarFold.search, .inspector, .export, .markup, .light,
                  .arrange, .add, .clearStage, .compare, .startOver]
            where keep.contains(f) {
            keep.removeAll { $0 == f }
            if width(keep) + spacing + more <= room(keep) { break }
        }
        return keep
    }
}

/// The ">>" panel: what folded out of the title bar, a row each -- the
/// search a field of its own.
struct TitleBarOverflow: View {
    @Bindable var model: AppModel
    let scheme: ColorScheme
    let folded: [TitleBarFold]
    let anchor: MenuAnchor
    let close: () -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            if folded.contains(.search) {
                HStack(spacing: 6) {
                    Image(systemName: "magnifyingglass")
                        .foregroundStyle(.secondary)
                    TextField("Search", text: $model.searchText)
                        .capsuleTextField()
                }
                .padding(.bottom, 6)
            }
            if folded.contains(.startOver) {
                row("arrow.counterclockwise", "Start Over…",
                    off: model.isBusy) {
                    close()
                    askStartOver()
                }
            }
            if folded.contains(.clearStage) {
                row("rectangle.dashed", "Clear Stage",
                    glyph: AnyView(ClearStageGlyph(size: 0.85)),
                    off: model.genStage.isEmpty) {
                    close()
                    model.clearGenStage()
                }
            }
            if folded.contains(.compare), model.genMode {
                row("square.split.2x1",
                    model.genCompare ? "Hide the Compare" : "Compare",
                    off: !model.canGenCompare) {
                    model.toggleGenCompare()
                }
            } else if folded.contains(.compare) {
                row("square.split.2x1",
                    model.compareOn ? "Hide the Compare" : "Compare",
                    off: !model.canToggleCompare) {
                    model.toggleCompare()
                }
            }
            if folded.contains(.light) {
                row(scheme == .light ? "lightbulb.max.fill" : "lightbulb",
                    scheme == .light ? "Proof on Dark" : "Proof on Light") {
                    model.setAppearance(dark: scheme == .light, animated: true)
                }
            }
            if folded.contains(.add) {
                ForEach(AppModel.AtlasNewKind.allCases, id: \.self) { k in
                    row(k.symbol, LocalizedStringKey(k.menuTitle),
                        off: model.agentHolds) {
                        close()
                        model.atlasNew(k)
                    }
                }
            }
            if folded.contains(.arrange) {
                row("square.grid.3x3.square", "Arrange",
                    off: model.atlasPlaced.isEmpty) {
                    close()
                    model.atlasArrange()
                }
            }
            if folded.contains(.export) {
                row("square.and.arrow.up", "Export…",
                    off: model.genMode ? !model.canExportGenStage
                                       : !model.canExportAtlasSelection) {
                    close()
                    if model.genMode {
                        model.exportGenStage()
                    } else {
                        model.exportAtlasSelection()
                    }
                }
            }
            if folded.contains(.markup), model.genMode {
                row("pencil.tip.crop.circle",
                    model.genMarkupCopy != nil ? "Done Marking Up"
                                               : "Mark Up a Copy",
                    off: !model.genMarkupOffered) {
                    model.toggleGenMarkup()
                }
            } else if folded.contains(.markup) {
                row("pencil.tip.crop.circle",
                    model.markupOpen ? "Hide Markup" : "Show Markup",
                    off: model.agentHolds) {
                    withAnimation(AppModel.motion) { model.markupOpen.toggle() }
                }
            }
            if folded.contains(.inspector) {
                row("info.circle",
                    model.inspectorOpen ? "Hide the Inspector"
                                        : "Show the Inspector",
                    off: model.windowGivenOver) {
                    withAnimation(AppModel.motion) {
                        model.inspectorOpen.toggle()
                    }
                }
                row("square.and.arrow.down", "Save…",
                    off: !model.canExportStage || model.windowGivenOver) {
                    close()
                    ShareButton.save(model)
                }
                row("square.and.arrow.up", "Share…",
                    off: !model.canExportStage || model.windowGivenOver) {
                    close()
                    ShareButton.showPicker(model, anchor)
                }
            }
        }
        .padding(10)
        .frame(width: 240, alignment: .leading)
        .controlSize(.small)
    }

    private func row(_ symbol: String, _ title: LocalizedStringKey,
                     glyph: AnyView? = nil,
                     off: Bool = false,
                     action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Label {
                Text(title)
            } icon: {
                if let glyph { glyph } else { Image(systemName: symbol) }
            }
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.vertical, 4)
                .padding(.horizontal, 6)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .disabled(off)
    }

    /// Start Over, asked first as its button asks when there is work.
    private func askStartOver() {
        guard model.sessionHasWork else {
            model.startOver()
            return
        }
        let a = NSAlert()
        a.messageText = String(localized: "Start over?")
        a.informativeText = String(localized: "The prompt, the result and the settings are cleared, and this session's images are deleted from disk. Save anything you want to keep first.")
        a.addButton(withTitle: String(localized: "Start Over"))
        a.addButton(withTitle: String(localized: "Cancel"))
        if a.runModal() == .alertFirstButtonReturn { model.startOver() }
    }
}

/// The width of the window a view is in, told as it changes.
struct WindowWidthReader: NSViewRepresentable {
    let changed: (CGFloat) -> Void

    func makeNSView(context: Context) -> ReaderView {
        let v = ReaderView()
        v.changed = changed
        return v
    }

    func updateNSView(_ v: ReaderView, context: Context) {
        v.changed = changed
    }

    final class ReaderView: NSView {
        var changed: (CGFloat) -> Void = { _ in }
        private var watch: NSObjectProtocol?

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            if let watch { NotificationCenter.default.removeObserver(watch) }
            watch = nil
            guard let w = window else { return }
            DispatchQueue.main.async { [weak self] in self?.tell() }
            watch = NotificationCenter.default.addObserver(
                forName: NSWindow.didResizeNotification, object: w,
                queue: .main) { [weak self] _ in
                MainActor.assumeIsolated { self?.tell() }
            }
        }

        private func tell() {
            if let w = window { changed(w.frame.width) }
        }

        override func hitTest(_ point: NSPoint) -> NSView? { nil }
    }
}


/// The search field, a glass capsule like the groups beside it. It is
/// ours rather than `.searchable`'s: the system field brings its own
/// flexible gap, which left the groups stranded mid-bar. ⌘F focuses it;
/// Escape clears it. Its MAGNIFIER chooses what it looks through -- the
/// editor's settings and controls, the layers' names (the timeline), the
/// assets' names (Assets) -- and while it finds two or more, ‹ › in the
/// box before its × go through them (Return, ⇧Return too), the current
/// one lit brighter and brought into sight.
struct TitleBarSearchField: View {
    @Bindable var model: AppModel
    @FocusState private var focused: Bool

    /// What it may look through here: the layers on the editor alone.
    private var targets: [SearchTarget] {
        switch model.screen {
        case .editor: [.ui, .layers, .assets]
        case .atlas: [.atlas]
        default: [.ui, .assets]
        }
    }

    var body: some View {
        HStack(spacing: 6) {
            Menu {
                ForEach(targets) { t in
                    Toggle(t.label, isOn: Binding(
                        get: { model.searchTarget == t },
                        set: { if $0 { model.setSearchTarget(t) } }))
                }
            } label: {
                HStack(spacing: 1) {
                    Image(systemName: "magnifyingglass")
                    Image(systemName: "chevron.down")
                        .font(.system(size: 7, weight: .bold))
                }
                .foregroundStyle(.secondary)
            }
            .menuStyle(.borderlessButton)
            .menuIndicator(.hidden)
            .fixedSize()
            .help("What to search: settings and controls, layer names or asset names")
            TextField(model.searchTarget.prompt, text: $model.searchText)
                .textFieldStyle(.plain)
                .focused($focused)
                .onExitCommand { model.searchText = "" }
                .onKeyPress(.return, phases: .down) { press in
                    model.stepSearch(press.modifiers.contains(.shift)
                                     ? -1 : 1)
                    return .handled
                }
            if !model.searchText.isEmpty {
                Text(count)
                    .font(.system(size: 11).monospacedDigit())
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                    .fixedSize()
                if model.searchMatches.count > 1 {
                    Button { model.stepSearch(-1) } label: {
                        Image(systemName: "chevron.left.circle.fill")
                            .foregroundStyle(.secondary)
                    }
                    .buttonStyle(.plain)
                    .help("The previous match (⇧Return)")
                    .accessibilityLabel(Text("Previous Match"))
                    Button { model.stepSearch(1) } label: {
                        Image(systemName: "chevron.right.circle.fill")
                            .foregroundStyle(.secondary)
                    }
                    .buttonStyle(.plain)
                    .help("The next match (Return)")
                    .accessibilityLabel(Text("Next Match"))
                }
                Button {
                    model.searchText = ""
                } label: {
                    Image(systemName: "xmark.circle.fill")
                        .foregroundStyle(.secondary)
                }
                .buttonStyle(.plain)
                .help("Clear the search")
            }
        }
        .font(.system(size: 13))
        .padding(.horizontal, 12)
        .frame(width: 260, height: 36)
        .glassEffect(.regular, in: Capsule())
        .contentShape(Capsule())
        .onTapGesture { focused = true }
        .onChange(of: model.findRequest) { focused = true }
        // The layers are the editor's: elsewhere the search goes back to
        // the settings.
        .onChange(of: model.screen) { _, s in
            if s == .atlas {
                model.setSearchTarget(.atlas)
            } else if model.searchTarget == .atlas
                        || (s != .editor && model.searchTarget == .layers) {
                model.setSearchTarget(.ui)
            }
        }
        .onAppear {
            if model.screen == .atlas { model.setSearchTarget(.atlas) }
        }
    }

    private var count: String {
        let n = model.searchMatches.count
        guard n > 0 else { return String(localized: "No matches") }
        return String(localized: "\(model.searchIndex + 1) of \(n)")
    }
}

extension View {
    /// A title-bar group's glass capsule, the toolbar's own height.
    func titleBarCapsule() -> some View {
        padding(.horizontal, 4)
            .frame(height: 36)
            .glassEffect(.regular, in: Capsule())
    }
}

/// The zoom group, one glass capsule divided like Preview's:
///
///   ⊖ │ 1:1 │ 154% │ fit │ ⊕
///
/// The level shows between 1:1 and fit, except at 1:1 -- then 1:1 is
/// pressed in instead. Fit is pressed in while the viewer is fitting (it
/// fits again as the window, the panels or the image change); pressing
/// it again releases it and leaves the zoom where it is.
struct ZoomGroup: View {
    @Bindable var model: AppModel

    var body: some View {
        let v = model.currentViewer
        // The Gen stage's own zoom, where it routes there.
        let gen = model.genZoomRoutes && !model.genCompareShown
            ? model.genZoomReadout : nil
        let shown = gen?.shown ?? (v.zoom != nil)
        let actual = gen?.actual ?? v.isActualSize
        let fitting = gen?.fitting ?? v.fitting
        let text = gen?.text ?? v.zoomText
        HStack(spacing: 0) {
            TitleBarButton(symbol: "minus.magnifyingglass",
                        title: "Zoom Out", help: "Zoom out (⌘−)") {
                model.zoom(.zoomOut)
            }
            .shortcutHint("⌘−")
            divider
            TitleBarButton(symbol: "1.magnifyingglass", title: "Actual Size",
                        help: "Actual pixels (⌘0)",
                        on: shown && actual) {
                model.zoom(.actualSize)
            }
            .shortcutHint("⌘0")
            if shown && !actual {
                divider
                Text(verbatim: text)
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
                        help: fitting && shown
                            ? "Fitting the window — click to hold the zoom (⌘9)"
                            : "Zoom to fit, and keep fitting (⌘9)",
                        on: shown && fitting) {
                model.toggleFit()
            }
            .shortcutHint("⌘9")
            divider
            TitleBarButton(symbol: "plus.magnifyingglass",
                        title: "Zoom In", help: "Zoom in (⌘+)") {
                model.zoom(.zoomIn)
            }
            .shortcutHint("⌘+")
        }
        .titleBarCapsule()
        .disabled(!model.canZoom)
        .animation(.smooth(duration: 0.2), value: actual)
        .animation(.smooth(duration: 0.2), value: shown)
    }

    private var divider: some View {
        Divider().frame(height: 16).padding(.horizontal, 1)
    }
}

/// A title-bar button: a symbol that highlights on hover and, `on`,
/// shows pressed in (1:1 at actual size, fit while fitting, a panel that
/// is open).
struct TitleBarButton: View {
    let symbol: String
    let title: LocalizedStringKey
    let help: LocalizedStringKey
    var on = false
    /// A short text in place of the symbol ("A", "B").
    var text: String?
    /// The text bold and underlined: the compare side showing the
    /// current state.
    var emphasized = false
    /// Its title said beside the symbol: a button whose symbol alone
    /// does not tell what it does (Grab Frame, Continue).
    var labeled = false
    /// A glyph of Valtz's own in the symbol's place (Clear Stage's).
    var glyph: AnyView?
    let action: () -> Void
    @State private var hovering = false
    @Environment(\.isEnabled) private var enabled

    var body: some View {
        Button(action: action) {
            Group {
                if labeled {
                    HStack(spacing: 5) {
                        label
                        Text(title).font(.system(size: 13))
                            .lineLimit(1)
                            .fixedSize()
                    }
                    .padding(.leading, 8)
                    .padding(.trailing, 10)
                    .frame(height: 28)
                } else {
                    label.frame(width: 28, height: 28)
                }
            }
            .background {
                Capsule().fill(Color.primary.opacity(
                    on ? 0.14 : hovering && enabled ? 0.06 : 0))
            }
            .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        .foregroundStyle(enabled ? .primary : .tertiary)
        .accessibilityLabel(Text(title))
        .accessibilityValue(emphasized ? Text("Current") : Text(verbatim: ""))
        .accessibilityAddTraits(on ? .isSelected : [])
        .help(help)
        .onHover { hovering = $0 }
        .animation(.smooth(duration: 0.15), value: hovering)
        .animation(.smooth(duration: 0.15), value: on)
    }

    @ViewBuilder
    private var label: some View {
        if let text {
            Text(verbatim: text)
                .font(.system(size: 14,
                              weight: emphasized ? .heavy : .regular))
                .underline(emphasized)
        } else if let glyph {
            glyph
        } else {
            Image(systemName: symbol).font(.system(size: 15))
        }
    }
}

/// Clear Stage's glyph: the stage a rectangle -- a screen -- and the
/// Mac's delete key ⌫ floating on it, out past its right edge, the
/// screen's line cut away under the key. No SF Symbol says "take what is
/// on the stage off" (the dashed rectangle read as a selection). Drawn in
/// the foreground style, so it greys and tints as a symbol does.
struct ClearStageGlyph: View {
    /// A share of the title bar's size (a menu row's is smaller).
    var size: CGFloat = 1

    var body: some View {
        let k = size
        ZStack(alignment: .topLeading) {
            RoundedRectangle(cornerRadius: 2.5 * k, style: .continuous)
                .strokeBorder(lineWidth: 1.4 * k)
                .frame(width: 15 * k, height: 12 * k)
                .offset(x: 0.5 * k, y: 1.5 * k)
            // The key: its shape cut out of the screen, then drawn.
            Image(systemName: "delete.left.fill")
                .font(.system(size: 11.5 * k, weight: .bold))
                .blendMode(.destinationOut)
                .offset(x: 8 * k, y: 7.5 * k)
            Image(systemName: "delete.left")
                .font(.system(size: 11.5 * k, weight: .medium))
                .offset(x: 8 * k, y: 7.5 * k)
        }
        .compositingGroup()
        .frame(width: 23 * k, height: 19 * k, alignment: .topLeading)
        .accessibilityHidden(true)
    }
}

/// Tells when the pointer is over the window's title bar, so its bottom
/// edge can show (Preview's hairline). A tracking area on the window's
/// frame view over the title-bar strip -- tracking areas see the pointer
/// under the toolbar's own views, which a SwiftUI hover in the content
/// does not -- kept to that strip as the window resizes.
struct TitlebarHoverDetector: NSViewRepresentable {
    let onChange: (Bool) -> Void

    func makeNSView(context: Context) -> TrackerView {
        let v = TrackerView()
        v.onChange = onChange
        return v
    }

    func updateNSView(_ v: TrackerView, context: Context) {
        v.onChange = onChange
    }

    final class TrackerView: NSView {
        var onChange: (Bool) -> Void = { _ in }
        private var area: NSTrackingArea?
        private weak var host: NSView?
        private var observers: [NSObjectProtocol] = []
        private var inside = false

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            for o in observers { NotificationCenter.default.removeObserver(o) }
            observers = []
            guard let window else { return }
            for name in [NSWindow.didResizeNotification,
                         NSWindow.didEnterFullScreenNotification,
                         NSWindow.didExitFullScreenNotification] {
                observers.append(NotificationCenter.default.addObserver(
                    forName: name, object: window, queue: .main) {
                        [weak self] _ in
                        MainActor.assumeIsolated { self?.track() }
                    })
            }
            DispatchQueue.main.async { [weak self] in self?.track() }
        }

        /// The tracking area over the strip above the content layout rect.
        private func track() {
            if let area, let host { host.removeTrackingArea(area) }
            area = nil
            guard let window, let frameView = window.contentView?.superview
            else { return }
            let layout = window.contentLayoutRect
            let strip = CGRect(x: 0, y: layout.maxY,
                               width: window.frame.width,
                               height: max(0, window.frame.height - layout.maxY))
            guard strip.height > 0 else { return }
            let a = NSTrackingArea(
                rect: frameView.convert(strip, from: nil),
                options: [.mouseEnteredAndExited, .activeAlways],
                owner: self, userInfo: nil)
            frameView.addTrackingArea(a)
            area = a
            host = frameView
        }

        override func mouseEntered(with event: NSEvent) { set(true) }
        override func mouseExited(with event: NSEvent) { set(false) }

        private func set(_ on: Bool) {
            guard on != inside else { return }
            inside = on
            onChange(on)
        }

        isolated deinit {
            if let area, let host { host.removeTrackingArea(area) }
            for o in observers { NotificationCenter.default.removeObserver(o) }
        }
    }
}

/// Share: a menu -- Save… first, then the system's Share… (AirDrop,
/// Messages, Mail, Photos, Notes…) -- for the image or video on screen,
/// adjustments included. Save… is Valtz's own item, not a service handed
/// to the share sheet: the sheet runs out of process, and an item added
/// to it never called back.
struct ShareButton: View {
    let model: AppModel
    @State private var anchor = MenuAnchor()

    var body: some View {
        TitleBarButton(symbol: "square.and.arrow.up", title: "Share",
                       help: "Save or share the image", action: openMenu)
            // The menu opens under the button itself; the anchor is an
            // AppKit view in the button's place.
            .background(MenuAnchorView(anchor: anchor))
            .disabled(!model.canExportStage)
            .onChange(of: model.shareRequest) { openMenu() }
    }

    /// The menu open now (a scripted snapshot closes it).
    static weak var openedMenu: NSMenu?

    private func openMenu() {
        guard model.canExportStage else { return }
        let menu = NSMenu()
        let save = MenuAction.item(
            model.saveItemTitle,
            symbol: "square.and.arrow.down") { [model] in
            ShareButton.save(model)
        }
        save.keyEquivalent = "e"
        menu.addItem(save)
        menu.addItem(.separator())
        // The system's Share…: the file is made when it is chosen, not
        // for every opening of the menu -- an adjusted picture is
        // written out, a stack flattened.
        let share = MenuAction.item(String(localized: "Share…"),
                                    symbol: "square.and.arrow.up") {
            [model, anchor] in
            ShareButton.showPicker(model, anchor)
        }
        menu.addItem(share)
        ShareButton.openedMenu = menu
        if let v = anchor.view, v.window != nil {
            menu.popUp(positioning: nil,
                       at: NSPoint(x: 0, y: v.isFlipped ? v.bounds.maxY + 6
                                                        : -6),
                       in: v)
        } else if let cv = NSApp.keyWindow?.contentView {
            menu.popUp(positioning: nil,
                       at: NSPoint(x: cv.bounds.maxX - 150,
                                   y: cv.bounds.maxY - 52),
                       in: cv)
        }
    }

    /// The share sheet, from the button, for what is on screen.
    static func showPicker(_ model: AppModel, _ anchor: MenuAnchor) {
        guard let file = model.shareableFile() else { return }
        let picker = NSSharingServicePicker(items: [file])
        anchor.picker = picker
        if let v = anchor.view, v.window != nil {
            picker.show(relativeTo: v.bounds, of: v, preferredEdge: .minY)
        } else if let cv = NSApp.keyWindow?.contentView {
            // No anchor in the title bar: under its right end.
            picker.show(relativeTo: CGRect(x: cv.bounds.maxX - 150,
                                           y: cv.bounds.maxY - 52,
                                           width: 1, height: 1),
                        of: cv, preferredEdge: .minY)
        }
    }

    /// A scripted snapshot's choices, made in the open panel, and the
    /// file it saves to -- never the panel's folder, which is the one
    /// a person last saved in.
    static var script: ((NSSavePanel, SaveOptions) -> Void)?
    static var scriptedDestination: URL?

    /// Save…: the panel -- a sheet on the window -- with the format and
    /// its quality under it. A sheet, not a modal loop of its own: run
    /// from a SwiftUI action, a modal panel held the main queue -- and
    /// with it every main-actor task -- until it closed.
    static func save(_ model: AppModel) {
        // A 3-D composition: GLB or PLY (DESIGN §6c).
        if model.sceneOnStage {
            model.exportScene()
            return
        }
        guard model.canExportStage else { return }
        let panel = NSSavePanel()
        let kind = model.currentAsset?.kind ?? "image"
        panel.title = model.savePanelTitle
        panel.nameFieldStringValue = model.exportFileName
        // A still's pages: a file each, numbered after the name.
        if let a = model.currentAsset, a.isPaged {
            let n = String(a.pageCount)
            panel.message = String(localized: "Its \(n) pages are saved as a file each, numbered after the name: Name-1, Name-2, …")
        }
        let ext = (model.exportFileName as NSString).pathExtension
        if let type = UTType(filenameExtension: ext) {
            panel.allowedContentTypes = [type]
        }
        panel.canCreateDirectories = true
        // Where exports last went.
        panel.directoryURL = model.panelFolder(.export)
        // The format: the file as it is, or an export (16-bit, OpenEXR,
        // JPEG at a quality, ProRes, HEVC 10-bit, a sound's WAV or AAC
        // cut at its marks...).
        let choices = model.exportChoices
        let options = choices.isEmpty ? nil
            : SaveOptions(choices: choices, originalExt: ext, kind: kind,
                          panel: panel, picture: model.savedPicture,
                          seconds: model.exportSeconds,
                          frame: model.exportFrame,
                          madeFrom: model.exportMadeFrom)
        panel.accessoryView = options?.view
        options?.apply()
        let scripted = script != nil
        let finish = { (response: NSApplication.ModalResponse) in
            guard response == .OK,
                  let url = scripted ? scriptedDestination : panel.url
            else { return }
            model.rememberPanel(.export, chose: url)
            model.save(to: url, as: options?.choice ?? .original,
                       quality: options?.jpegQuality,
                       video: options?.videoEncoding,
                       promptAndSeed: options?.writesPromptAndSeed ?? false)
            options?.remember()
        }
        if let script, let options {
            DispatchQueue.main.asyncAfter(deadline: .now() + 1) {
                script(panel, options)
            }
        }
        // Valtz's window: the main one, else the one showing.
        let window = [NSApp.mainWindow, NSApp.keyWindow].compactMap { $0 }
            .first { $0.isVisible && !($0 is NSPanel) }
            ?? NSApp.windows.first {
                $0.isVisible && $0.canBecomeMain && !($0 is NSPanel)
            }
        if let window, window.attachedSheet == nil {
            panel.beginSheetModal(for: window, completionHandler: finish)
        } else {
            panel.begin(completionHandler: finish)
        }
    }
}

/// What the save panel's options say: the format, and its quality -- a
/// PNG's or a TIFF's depth, a JPEG's quality, with about the file size
/// it makes; a movie's encoding (VideoEncodingRows); for a picture or a
/// clip of one generation, its Prompt and Seed written in the file. The
/// last ones chosen come back the next time (not in a scripted snapshot
/// run).
///
/// Its controls are AppKit's: a pop-up, a segmented control, a slider. A
/// SwiftUI picker in a save panel's accessory view never opened its menu
/// -- a click on it did nothing -- so the format could not be changed.
@MainActor
final class SaveOptions: NSObject {
    /// The formats listed: PNG and TIFF once each, their depth apart.
    let formats: [ExportChoice]
    let originalExt: String
    /// What is saved: "image", "video" or "audio". Only a picture has
    /// options under its format (a depth, a quality).
    let kind: String
    private(set) var format: ExportChoice
    /// PNG and TIFF: 16 bits per channel, or 8.
    private(set) var deep: Bool
    /// JPEG: 1...100.
    private(set) var quality: Double
    /// About how large the JPEG will be, at `quality`.
    private(set) var estimate: Int64?
    /// The panel's accessory view.
    let view: NSView
    private weak var panel: NSSavePanel?
    private let picture: CGImage?
    private var estimating = 0
    private var estimateTimer: Timer?

    private let formatMenu = NSPopUpButton(frame: .zero, pullsDown: false)
    private let optionLabel = NSTextField(labelWithString: "")
    private let depth = NSSegmentedControl(
        labels: [String(localized: "8 bits"), String(localized: "16 bits")],
        trackingMode: .selectOne, target: nil, action: nil)
    private let slider = NSSlider(value: 90, minValue: 1, maxValue: 100,
                                  target: nil, action: nil)
    private let qualityValue = NSTextField(labelWithString: "")
    private let sizeLabel = NSTextField(labelWithString: "")
    private let note = NSTextField(labelWithString: "")
    private let qualityRow: NSStackView
    private let options: NSStackView
    /// A movie's encoding, under its format.
    let video: VideoEncodingRows?
    /// The one generation shown (AppModel.exportMadeFrom): what Prompt
    /// and Seed writes; nil -- none, or several -- greys it.
    let madeFrom: MadeFrom?
    /// Prompt and Seed, as checked (kept while it cannot be written).
    private(set) var promptAndSeed: Bool
    private let promptCheck = NSButton(
        checkboxWithTitle: String(localized: "Prompt and seed"),
        target: nil, action: nil)
    private let promptNote = NSTextField(labelWithString: "")
    private let grid: NSGridView
    private let box: NSView

    init(choices: [ExportChoice], originalExt: String, kind: String,
         panel: NSSavePanel, picture: CGImage?, seconds: Double? = nil,
         frame: (width: Int, height: Int)? = nil,
         madeFrom: MadeFrom? = nil) {
        var seen: Set<ExportChoice> = []
        let formats = choices.map(\.format).filter {
            seen.insert($0).inserted
        }
        self.formats = formats
        self.originalExt = originalExt
        self.kind = kind
        self.panel = panel
        self.picture = picture
        let d = Self.keeps ? UserDefaults.standard : nil
        let last = d?.string(forKey: Self.key(kind))
            .flatMap(ExportChoice.init(rawValue:))
        format = last.flatMap { formats.contains($0) ? $0 : nil }
            ?? formats[0]
        deep = d?.object(forKey: Self.deepKey) as? Bool ?? true
        let q = d?.double(forKey: Self.qualityKey) ?? 0
        quality = q >= 1 ? min(100, q) : 90
        self.madeFrom = madeFrom
        promptAndSeed = d?.bool(forKey: Self.promptKey) ?? false

        let small = NSFont.systemFont(ofSize: NSFont.smallSystemFontSize)
        let least = NSTextField(labelWithString: String(localized: "Least"))
        let best = NSTextField(labelWithString: String(localized: "Best"))
        for l in [least, best, sizeLabel] {
            l.font = small
            l.textColor = .secondaryLabelColor
        }
        qualityValue.font = .monospacedDigitSystemFont(
            ofSize: NSFont.systemFontSize, weight: .regular)
        qualityValue.alignment = .right
        qualityValue.widthAnchor.constraint(equalToConstant: 28).isActive = true
        sizeLabel.font = .monospacedDigitSystemFont(
            ofSize: NSFont.smallSystemFontSize, weight: .regular)
        slider.widthAnchor.constraint(equalToConstant: 170).isActive = true
        qualityRow = NSStackView(views: [least, slider, best, qualityValue,
                                         sizeLabel])
        qualityRow.spacing = 8
        note.textColor = .secondaryLabelColor
        depth.toolTip = String(localized: "Bits per channel: 16 keeps every shade the picture has; 8 makes a smaller file")
        options = NSStackView(views: [depth, qualityRow, note])
        options.orientation = .horizontal
        options.alignment = .centerY

        let formatLabel = NSTextField(labelWithString: String(localized: "Format:"))
        var rows: [[NSView]] = [[formatLabel, formatMenu]]
        if kind == "image" {
            rows.append([optionLabel, options])
        }
        video = kind == "video"
            ? VideoEncodingRows(seconds: seconds, frame: frame) : nil
        if let video { rows += video.rows }
        if kind == "image" || kind == "video" {
            promptNote.font = small
            promptNote.textColor = .secondaryLabelColor
            promptCheck.toolTip = String(localized: "The words and the seed it was generated with, written in the file's description and comment. Preview shows them in Tools › Show Inspector › More Info.")
            let row = NSStackView(views: [promptCheck, promptNote])
            row.spacing = 8
            row.alignment = .firstBaseline
            rows.append([NSTextField(labelWithString:
                             String(localized: "Metadata:")), row])
        }
        let grid = NSGridView(views: rows)
        grid.column(at: 0).xPlacement = .trailing
        grid.rowAlignment = .firstBaseline
        grid.rowSpacing = 10
        grid.columnSpacing = 8
        for r in 0..<grid.numberOfRows {
            grid.row(at: r).height = 24
            grid.row(at: r).yPlacement = .center
        }
        let box = NSView()
        self.grid = grid
        self.box = box
        grid.translatesAutoresizingMaskIntoConstraints = false
        box.addSubview(grid)
        // At least the panel's usual width; wider when a movie's rows
        // need it (they were cut at the left).
        NSLayoutConstraint.activate([
            grid.topAnchor.constraint(equalTo: box.topAnchor, constant: 12),
            grid.bottomAnchor.constraint(equalTo: box.bottomAnchor,
                                         constant: -12),
            grid.centerXAnchor.constraint(equalTo: box.centerXAnchor),
            grid.leadingAnchor.constraint(greaterThanOrEqualTo:
                                              box.leadingAnchor,
                                          constant: 20),
            box.widthAnchor.constraint(greaterThanOrEqualToConstant: 520),
        ])
        view = box
        super.init()
        capsuleShaped(formatMenu)
        capsuleShaped(depth)

        for f in formats {
            formatMenu.addItem(withTitle: f.label(originalExt: originalExt))
        }
        formatMenu.selectItem(at: formats.firstIndex(of: format) ?? 0)
        formatMenu.target = self
        formatMenu.action = #selector(formatChanged)
        depth.selectedSegment = deep ? 1 : 0
        depth.target = self
        depth.action = #selector(depthChanged)
        slider.doubleValue = quality
        slider.isContinuous = true
        slider.target = self
        slider.action = #selector(qualityChanged)
        promptCheck.target = self
        promptCheck.action = #selector(promptChanged)
        video?.onChange = { [weak self] in self?.fit() }
        box.frame.size = box.fittingSize
    }

    /// The accessory as tall as its rows shown.
    private func fit() {
        video?.hideRows(in: grid)
        box.layoutSubtreeIfNeeded()
        box.setFrameSize(box.fittingSize)
    }

    /// The request's "video": a movie's encoding, nil for the encoder's
    /// own (or a picture's, a sound's).
    var videoEncoding: [String: Any]? { format.video ? video?.request : nil }

    /// What is written: the format at its depth.
    var choice: ExportChoice { format.deep(deep) }

    /// Prompt and Seed can be written: one generation shown, and not a
    /// clip's own file (saved as it is -- its whole file would be written
    /// again).
    var offersPromptAndSeed: Bool {
        madeFrom != nil && !(kind == "video" && format == .original)
    }

    /// The request's "prompt_and_seed".
    var writesPromptAndSeed: Bool { promptAndSeed && offersPromptAndSeed }

    /// What the row says beside its box.
    var promptNoteText: String {
        if let madeFrom, offersPromptAndSeed {
            return madeFrom.seed.map {
                String(localized: "Seed \(String($0)), in the description and comment")
            } ?? String(localized: "The prompt, in the description")
        }
        if madeFrom != nil {
            return String(localized: "Not in a clip's own file: choose a format")
        }
        return kind == "video"
            ? String(localized: "Only for a clip of one generation")
            : String(localized: "Only for a picture of one generation")
    }
    var jpegQuality: Int? {
        choice == .jpeg ? Int(quality.rounded()) : nil
    }

    // As the controls set them -- for a scripted snapshot run too.
    func setFormat(_ f: ExportChoice) {
        guard let i = formats.firstIndex(of: f.format) else { return }
        formatMenu.selectItem(at: i)
        formatChanged()
    }

    func setDeep(_ on: Bool) {
        depth.selectedSegment = on ? 1 : 0
        depthChanged()
    }

    func setQuality(_ q: Double) {
        slider.doubleValue = q
        qualityChanged()
    }

    func setPromptAndSeed(_ on: Bool) {
        promptCheck.state = on ? .on : .off
        promptChanged()
    }

    @objc private func promptChanged() {
        promptAndSeed = promptCheck.state == .on
    }

    @objc private func formatChanged() {
        let i = formatMenu.indexOfSelectedItem
        guard formats.indices.contains(i) else { return }
        format = formats[i]
        apply()
    }

    @objc private func depthChanged() {
        deep = depth.selectedSegment == 1
        apply()
    }

    @objc private func qualityChanged() {
        quality = slider.doubleValue.rounded()
        qualityValue.stringValue = "\(Int(quality))"
        estimateSoon()
    }

    /// The panel follows the format -- its type and the name's extension
    /// -- and the row under the format shows what it can be set to.
    func apply() {
        let ext = choice.ext ?? originalExt
        if let panel {
            if let type = UTType(filenameExtension: ext) {
                panel.allowedContentTypes = [type]
            }
            let base = (panel.nameFieldStringValue as NSString)
                .deletingPathExtension
            panel.nameFieldStringValue = base + "." + ext
        }
        let jpeg = format == .jpeg
        depth.isHidden = !format.hasDepth
        qualityRow.isHidden = !jpeg
        note.isHidden = format.hasDepth || jpeg
        optionLabel.stringValue = format.hasDepth
            ? String(localized: "Depth:")
            : jpeg ? String(localized: "Quality:") : ""
        note.stringValue = switch format {
        case .original:
            String(localized: "The file as it is, nothing re-encoded")
        case .pdf:
            String(localized: "Shapes and words stay sharp at any size; every page in one file")
        default:
            String(localized: "Every value the picture holds, highlights included")
        }
        qualityValue.stringValue = "\(Int(quality))"
        promptCheck.state = promptAndSeed ? .on : .off
        promptCheck.isEnabled = offersPromptAndSeed
        promptNote.stringValue = promptNoteText
        video?.show(format)
        fit()
        estimateSoon()
    }

    /// A JPEG of the picture, at the quality, made in memory and measured
    /// -- ImageIO, as vpipe writes it -- a moment after the slider stops.
    /// Off the main thread, and answered through the run loop, which
    /// turns while the panel is up.
    private func estimateSoon() {
        estimateTimer?.invalidate()
        estimating += 1
        guard choice == .jpeg, let picture else {
            estimate = nil
            sizeLabel.stringValue = ""
            return
        }
        let ticket = estimating
        let q = quality / 100
        let t = Timer(timeInterval: 0.12, repeats: false) { [weak self] _ in
            DispatchQueue.global(qos: .userInitiated).async {
                let bytes = Self.jpegBytes(picture, quality: q)
                CFRunLoopPerformBlock(CFRunLoopGetMain(),
                                      CFRunLoopMode.commonModes.rawValue) {
                    MainActor.assumeIsolated {
                        guard let self, ticket == self.estimating else {
                            return
                        }
                        self.estimate = bytes
                        self.sizeLabel.stringValue = bytes.map {
                            String(localized: "about \($0.formatted(ByteCountFormatStyle(style: .file)))")
                        } ?? ""
                    }
                }
                CFRunLoopWakeUp(CFRunLoopGetMain())
            }
        }
        RunLoop.main.add(t, forMode: .common)
        estimateTimer = t
    }

    nonisolated private static func jpegBytes(_ img: CGImage,
                                              quality: Double) -> Int64? {
        let data = NSMutableData()
        guard let dst = CGImageDestinationCreateWithData(
            data as CFMutableData, UTType.jpeg.identifier as CFString, 1,
            nil) else { return nil }
        CGImageDestinationAddImage(dst, img, [
            kCGImageDestinationLossyCompressionQuality: quality,
        ] as CFDictionary)
        return CGImageDestinationFinalize(dst) ? Int64(data.length) : nil
    }

    func remember() {
        guard Self.keeps else { return }
        let d = UserDefaults.standard
        d.set(format.rawValue, forKey: Self.key(kind))
        d.set(deep, forKey: Self.deepKey)
        d.set(quality.rounded(), forKey: Self.qualityKey)
        d.set(promptAndSeed, forKey: Self.promptKey)
        video?.remember()
    }

    private static let imageKey = "save.imageFormat"
    private static let videoKey = "save.videoFormat"
    private static let soundKey = "save.soundFormat"

    /// The last format saved, kept per kind.
    private static func key(_ kind: String) -> String {
        kind == "audio" ? soundKey : kind == "video" ? videoKey : imageKey
    }
    private static let deepKey = "save.deep"
    private static let qualityKey = "save.jpegQuality"
    private static let promptKey = "save.promptAndSeed"
    private static var keeps: Bool {
        ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] == nil
    }
}

/// A menu item that runs a closure.
@MainActor
final class MenuAction: NSObject {
    private let run: () -> Void

    private init(_ run: @escaping () -> Void) { self.run = run }

    @objc private func fire() { run() }

    static func item(_ title: String, symbol: String,
                     run: @escaping () -> Void) -> NSMenuItem {
        let action = MenuAction(run)
        let item = NSMenuItem(title: title, action: #selector(fire),
                              keyEquivalent: "")
        item.target = action
        item.representedObject = action  // the item keeps it
        item.image = NSImage(systemSymbolName: symbol,
                             accessibilityDescription: nil)
        return item
    }
}

@MainActor
final class MenuAnchor {
    weak var view: NSView?
    /// The share sheet shown: kept while it is open.
    var picker: NSSharingServicePicker?
}

struct MenuAnchorView: NSViewRepresentable {
    let anchor: MenuAnchor

    func makeNSView(context: Context) -> NSView {
        let v = NSView()
        anchor.view = v
        return v
    }

    func updateNSView(_ v: NSView, context: Context) { anchor.view = v }
}

/// The Log's controls on the title bar, a glass capsule each as the
/// editor's groups: its text smaller and larger, Clear, its search --
/// what is looked for, how many matches and which is current, ‹ › among
/// them inside it.
struct LogTitleControls: View {
    @Bindable var log: LogState
    let core: CoreService?
    /// Edit › Find (⌘F): the search field takes the keyboard.
    var find = 0

    var body: some View {
        HStack(spacing: 8) {
            HStack(spacing: 0) {
                TitleBarButton(symbol: "textformat.size.smaller",
                               title: "Smaller Text", help: "Smaller text") {
                    log.zoom(by: -1)
                }
                .disabled(log.fontSize <= LogState.fontRange.lowerBound)
                TitleBarButton(symbol: "textformat.size.larger",
                               title: "Larger Text", help: "Larger text") {
                    log.zoom(by: 1)
                }
                .disabled(log.fontSize >= LogState.fontRange.upperBound)
            }
            .titleBarCapsule()
            HStack(spacing: 0) {
                TitleBarButton(symbol: "trash", title: "Clear",
                               help: "Clear the log") {
                    log.clear(core)
                }
            }
            .titleBarCapsule()
            LogSearchField(log: log, find: find)
        }
    }
}

/// The Log searched, at the title bar's right as the editor's search is:
/// its count -- "3 of 12" -- as it finds them and, with two or more, ‹ ›
/// in the box before its × (Return the next match, ⇧Return the one
/// before); Escape clears.
private struct LogSearchField: View {
    @Bindable var log: LogState
    let find: Int
    @FocusState private var focused: Bool

    var body: some View {
        HStack(spacing: 6) {
            Image(systemName: "magnifyingglass")
                .foregroundStyle(.secondary)
            TextField("Search the Log", text: $log.query)
                .textFieldStyle(.plain)
                .focused($focused)
                .onExitCommand { log.query = "" }
                .onKeyPress(.return, phases: .down) { press in
                    if press.modifiers.contains(.shift) {
                        log.previousMatch()
                    } else {
                        log.nextMatch()
                    }
                    return .handled
                }
            if !log.query.isEmpty {
                Text(count)
                    .font(.system(size: 11).monospacedDigit())
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                    .fixedSize()
                if log.matches > 1 {
                    Button { log.previousMatch() } label: {
                        Image(systemName: "chevron.left.circle.fill")
                            .foregroundStyle(.secondary)
                    }
                    .buttonStyle(.plain)
                    .help("The previous match (⇧Return)")
                    .accessibilityLabel(Text("Previous Match"))
                    Button { log.nextMatch() } label: {
                        Image(systemName: "chevron.right.circle.fill")
                            .foregroundStyle(.secondary)
                    }
                    .buttonStyle(.plain)
                    .help("The next match (Return)")
                    .accessibilityLabel(Text("Next Match"))
                }
                Button {
                    log.query = ""
                } label: {
                    Image(systemName: "xmark.circle.fill")
                        .foregroundStyle(.secondary)
                }
                .buttonStyle(.plain)
                .help("Clear the search")
            }
        }
        .font(.system(size: 13))
        .padding(.horizontal, 12)
        .frame(width: 260, height: 36)
        .glassEffect(.regular, in: Capsule())
        .contentShape(Capsule())
        .onTapGesture { focused = true }
        .onChange(of: find) { focused = true }
        .help("Search the log's lines")
        .animation(.smooth(duration: 0.15), value: log.matches > 1)
    }

    private var count: String {
        guard log.matches > 0 else { return String(localized: "No matches") }
        let at = (log.current ?? 0) + 1
        return String(localized: "\(at) of \(log.matches)")
    }
}
