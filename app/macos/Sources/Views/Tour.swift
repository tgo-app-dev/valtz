import AppKit
import SwiftUI

/// THE INTRO's TOUR (DESIGN §10e): a finger and a short bubble at a real
/// control, which the person clicks to do what is shown -- the step then
/// done once it has worked and the next control is in sight. Meanwhile
/// only that control and the bubble's Skip Step (and its ×) take a click:
/// every other click, key, shortcut and menu of the app is held back
/// (one event monitor, before SwiftUI and AppKit see them), Escape ends
/// the tour.
///
/// A control is a target by `.tourTarget("id")`: an empty AppKit view
/// behind it (TourProbeView), as the ⌘? labels find their buttons, that
/// knows where it lies in its window -- an editor's, Settings', a
/// popover's. Steps name their targets by those ids (Onboarding's
/// script).

/// An empty view behind a control the tour may point at.
final class TourProbeView: NSView {
    var id = ""
    /// Laid out but not seen (a shut drawer): not a target.
    var active = true

    override func hitTest(_ point: NSPoint) -> NSView? { nil }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        if window != nil { TourTargets.shared.register(self) }
    }
}

/// An AppKit view whose own parts the tour may point at -- the
/// timeline's selected clip -- where no SwiftUI view stands to hold a
/// probe: where `id` lies in it (its own coordinates), or nil.
@MainActor
protocol TourRegions: NSView {
    func tourRect(_ id: String) -> CGRect?
}

@MainActor
final class TourTargets {
    static let shared = TourTargets()
    private let probes = NSHashTable<TourProbeView>.weakObjects()
    private let regions = NSHashTable<NSView>.weakObjects()

    func register(region v: some TourRegions) { regions.add(v) }

    func register(_ p: TourProbeView) { probes.add(p) }

    /// Where `id` lies: its window and its frame there (AppKit's, from
    /// the bottom left) -- seen, in its window, not scrolled out of
    /// sight; in `editor` alone of the editor windows (the tour's own).
    /// Scrolled into sight first where it is out of it.
    func find(_ id: String, editor: NSWindow?) -> (NSWindow, CGRect)? {
        // Settings' close button: AppKit's, in its title bar.
        if id == "settings.close" {
            guard let w = TourScript.settingsWindow,
                  let b = w.standardWindowButton(.closeButton) else {
                return nil
            }
            return (w, b.convert(b.bounds, to: nil))
        }
        let editors = Set(EditorWindows.shared.models
            .compactMap { $0.editorWindow }.map(ObjectIdentifier.init))
        // The probes of `pid` that may be the tour's, in their windows.
        func shown(_ pid: (String) -> Bool) -> [TourProbeView] {
            probes.allObjects.filter { p in
                guard pid(p.id), p.active, let w = p.window, w.isVisible,
                      !p.isHiddenOrHasHiddenAncestor else { return false }
                if let editor, editors.contains(ObjectIdentifier(w)),
                   w !== editor { return false }
                let r = p.convert(p.bounds, to: nil)
                return r.width > 1 && r.height > 1
            }
        }
        for p in shown({ $0 == id }) {
            guard let w = p.window else { continue }
            let mine = shown({ $0 == id }).filter { $0.window === w }
            // Where it is: every probe of the id in the window joined,
            // and -- a row of the generation card, a group of Tune's --
            // the whole row or group.
            func rect() -> CGRect {
                var r = mine.map { $0.convert($0.bounds, to: nil) }
                    .reduce(CGRect.null) { $0.union($1) }
                if let span = Self.span(of: id),
                   let c = shown({ $0 == span }).first(where: {
                       $0.window === w }) {
                    let box = c.convert(c.bounds, to: nil)
                    var bottom = r.minY - 3
                    if id.hasPrefix("tune.group.") {
                        // To the next group's header, else the grid's end.
                        let below = shown({ $0.hasPrefix("tune.group.") })
                            .filter { $0.window === w && $0.id != id }
                            .map { $0.convert($0.bounds, to: nil) }
                            .filter { $0.maxY <= r.minY + 1 }
                            .map(\.maxY).max()
                        bottom = (below ?? box.minY) + 1
                    }
                    r = CGRect(x: box.minX - 4, y: bottom,
                               width: box.width + 8,
                               height: r.maxY + 3 - bottom)
                }
                return r
            }
            var r = rect()
            // Scrolled out of sight -- or under the window's title bar or
            // toolbar, which a scroll view runs beneath -- brought into the
            // middle of what is seen (its top, if taller).
            if let sv = p.enclosingScrollView {
                let seen = sv.convert(sv.bounds, to: nil)
                    .intersection(w.contentLayoutRect)
                let whole = r.height <= seen.height
                    ? seen.contains(r)
                    : r.maxY <= seen.maxY && r.maxY > seen.minY + 40
                if !whole, !seen.isEmpty {
                    let clip = sv.contentView
                    let dy = r.height <= seen.height
                        ? r.midY - seen.midY : r.maxY - (seen.maxY - 8)
                    var o = clip.bounds.origin
                    o.y += clip.isFlipped ? -dy : dy
                    let b = clip.constrainBoundsRect(
                        CGRect(origin: o, size: clip.bounds.size))
                    clip.scroll(to: b.origin)
                    sv.reflectScrolledClipView(clip)
                    r = rect()
                    if !seen.contains(CGPoint(x: r.midX, y: r.midY)) {
                        continue
                    }
                }
            }
            let frame = CGRect(origin: .zero, size: w.frame.size)
            guard frame.intersects(r) else { continue }
            return (w, r.intersection(frame))
        }
        // A part of an AppKit view, as it says where it is.
        for v in regions.allObjects {
            guard let rv = v as? any TourRegions, let w = v.window,
                  w.isVisible, !v.isHiddenOrHasHiddenAncestor,
                  let own = rv.tourRect(id) else { continue }
            if let editor, editors.contains(ObjectIdentifier(w)),
               w !== editor { continue }
            var seen = v.bounds
            if let sv = v.enclosingScrollView {
                seen = seen.intersection(
                    v.convert(sv.contentView.bounds, from: sv.contentView))
            }
            let r = v.convert(own.intersection(seen), to: nil)
            guard r.width > 1, r.height > 1 else { continue }
            return (w, r)
        }
        return nil
    }

    /// The probe whose width a target's mark spans: a row of the
    /// generation card the card's rows, a group of Tune's its grid.
    private static func span(of id: String) -> String? {
        if id.hasPrefix("gen.row.") { return "gen.rows" }
        if id.hasPrefix("tune.group.") { return "tune.rows" }
        return nil
    }

    /// The ids seen now, for the snapshot hooks.
    var seen: [String] {
        probes.allObjects.filter {
            $0.active && $0.window?.isVisible == true
                && !$0.isHiddenOrHasHiddenAncestor
        }.map(\.id).sorted()
    }
}

private struct TourProbe: NSViewRepresentable {
    let id: String
    let active: Bool

    func makeNSView(context: Context) -> TourProbeView { TourProbeView() }

    func updateNSView(_ v: TourProbeView, context: Context) {
        v.id = id
        v.active = active
    }
}

extension View {
    /// A control the intro's tour may point at, by a stable id.
    func tourTarget(_ id: String) -> some View {
        modifier(TourTargetModifier(id: id))
    }
}

private struct TourTargetModifier: ViewModifier {
    let id: String
    @Environment(\.shortcutHintsHidden) private var hidden

    func body(content: Content) -> some View {
        content.background(TourProbe(id: id, active: !hidden))
    }
}

/// A step of the tour: what it points at, what it says, and what makes
/// it done.
struct TourStep {
    enum Action {
        /// The control does what it does; done as the click lets go.
        case click
        /// Shown, not done: the click is taken by the tour -- Start,
        /// Enhance, a download -- and the step done.
        case demonstrate
        /// The control does what it does; done once `until` holds.
        case until(@MainActor () -> Bool)
    }

    let id: String
    let target: String
    let text: String
    var action: Action = .click
    /// Steps it relies on: one of them skipped, it is passed over.
    var requires: [String] = []
    /// Where the action leads, by target: arrows drawn from the target to
    /// each -- a drag shown, not done.
    var arrowsTo: [String] = []
    /// Its CHAPTER (Capabilities, the prompt, a use's own): Skip Chapter
    /// passes over what is left of it. Set by the script.
    var chapter = ""
    var chapterTitle = ""
    /// What a chapter passed over by Skip Chapter puts back as it would
    /// have -- Settings closed, the Prompt Editor or the timeline left --
    /// where this step would have done it.
    var wrapUp: (@MainActor () -> Void)?
    /// Run as the step is shown, before it is looked for: what it needs
    /// set up (the Tune panel's model).
    var enter: (@MainActor () -> Void)?
}

/// The tour under way: its steps, where it is, the bubble, the gate.
@MainActor
final class TourEngine {
    private let steps: [TourStep]
    private(set) var index = 0
    private(set) var skipped: Set<String> = []
    private(set) var done: Set<String> = []
    /// The tour's own editor window: the others' controls are not its.
    let editor: NSWindow?
    private let finished: (_ completed: Bool) -> Void

    private var monitor: Any?
    private var menuWatch: Any?
    private var timer: Timer?
    private let overlay = TourOverlay()
    /// Where the current step's target is, as last found.
    private var place: (NSWindow, CGRect)?
    /// Since when the current target has not been found.
    private var missingSince: Date?
    /// A click let through on the target: done once it lands.
    private var clicked = false
    /// The current step's demonstration taken (its mouse-down).
    private var held = false

    init(steps: [TourStep], editor: NSWindow?,
         finished: @escaping (_ completed: Bool) -> Void) {
        self.steps = steps
        self.editor = editor
        self.finished = finished
    }

    var current: TourStep? { steps.indices.contains(index) ? steps[index] : nil }
    var count: Int { steps.count }

    func start() {
        monitor = NSEvent.addLocalMonitorForEvents(matching: [
            .leftMouseDown, .leftMouseUp, .leftMouseDragged,
            .rightMouseDown, .rightMouseUp, .otherMouseDown, .otherMouseUp,
            .keyDown, .keyUp
        ]) { e in
            // Handed over on the main thread, as AppKit calls it.
            nonisolated(unsafe) let ev = e
            let pass = MainActor.assumeIsolated {
                TourEngine.active?.gate(ev) ?? true
            }
            return pass ? e : nil
        }
        // A menu of the menu bar: not the tour's (its commands are held
        // back too). A control's own menu -- the model field's -- is.
        menuWatch = NotificationCenter.default.addObserver(
            forName: NSMenu.didBeginTrackingNotification, object: nil,
            queue: .main
        ) { note in
            // Posted on the main thread, as AppKit tracks menus there.
            nonisolated(unsafe) let menu = note.object as? NSMenu
            MainActor.assumeIsolated {
                if let menu, menu === NSApp.mainMenu,
                   TourEngine.active != nil {
                    menu.cancelTracking()
                }
            }
        }
        TourEngine.active = self
        timer = Timer.scheduledTimer(withTimeInterval: 0.1,
                                     repeats: true) { _ in
            MainActor.assumeIsolated { TourEngine.active?.tick() }
        }
        show(0)
    }

    /// The tour that holds the app: one at a time.
    static weak var active: TourEngine?

    /// Ended: the app's input as it was.
    func stop(completed: Bool) {
        guard TourEngine.active === self else { return }
        TourEngine.active = nil
        timer?.invalidate()
        timer = nil
        if let monitor { NSEvent.removeMonitor(monitor) }
        if let menuWatch {
            NotificationCenter.default.removeObserver(menuWatch)
        }
        monitor = nil
        menuWatch = nil
        overlay.hide()
        finished(completed)
    }

    // MARK: steps

    private func show(_ i: Int) {
        index = i
        clicked = false
        held = false
        place = nil
        missingSince = nil
        guard let s = current else {
            stop(completed: true)
            return
        }
        // Relies on a step skipped: passed over, as skipped.
        if s.requires.contains(where: { skipped.contains($0) }) {
            skipped.insert(s.id)
            Onboarding.shared.log("tour step \(s.id) passed over")
            show(i + 1)
            return
        }
        Onboarding.shared.log("tour step \(s.id)")
        s.enter?()
        tick()
        NSAccessibility.post(
            element: NSApp as Any, notification: .announcementRequested,
            userInfo: [.announcement: s.text,
                       .priority: NSAccessibilityPriorityLevel.high.rawValue])
    }

    /// Skip Step: on without doing it.
    func skip() {
        guard let s = current else { return }
        skipped.insert(s.id)
        Onboarding.shared.log("tour step \(s.id) skipped")
        show(index + 1)
    }

    /// Steps of the current chapter after this one.
    var chapterLeft: Int {
        guard let s = current, !s.chapter.isEmpty else { return 0 }
        var n = 0
        var i = index + 1
        while steps.indices.contains(i), steps[i].chapter == s.chapter {
            n += 1
            i += 1
        }
        return n
    }

    /// Skip Chapter: what is left of it passed over -- what it opened put
    /// away (Settings closed) -- on to the next.
    func skipChapter() {
        guard let s = current else { return }
        guard !s.chapter.isEmpty else {
            skip()
            return
        }
        var i = index
        while steps.indices.contains(i), steps[i].chapter == s.chapter {
            let st = steps[i]
            if let w = st.wrapUp {
                w()
                done.insert(st.id)
            } else {
                skipped.insert(st.id)
            }
            i += 1
        }
        Onboarding.shared.log("tour chapter \(s.chapter) skipped")
        show(i)
    }

    private func complete() {
        guard let s = current else { return }
        done.insert(s.id)
        show(index + 1)
    }

    /// Where the target is now, the bubble there -- and a step whose
    /// condition holds done.
    private func tick() {
        guard let s = current else { return }
        if case .until(let ok) = s.action, ok() {
            complete()
            return
        }
        if clicked, case .click = s.action {
            complete()
            return
        }
        if let found = TourTargets.shared.find(s.target, editor: editor) {
            missingSince = nil
            place = found
            // The keys (→, ⇧→, Escape) reach the app through its key
            // window alone, and the gate holds back the clicks that would
            // make one key: the target's window made key where none of
            // the tour's is.
            let key = NSApp.keyWindow
            if NSApp.isActive, key !== found.0, key !== overlay.bubble,
               found.0.canBecomeKey {
                found.0.makeKey()
            }
            // Where it leads, in the same window.
            let ends = s.arrowsTo.compactMap {
                TourTargets.shared.find($0, editor: editor)
            }.filter { $0.0 === found.0 }.map(\.1)
            overlay.show(step: s, number: index + 1, of: steps.count,
                         chapterLeft: chapterLeft,
                         at: found.1, arrows: ends, in: found.0,
                         missing: false)
        } else {
            place = nil
            let since = missingSince ?? Date()
            missingSince = since
            // Not there yet (a page opening, a card sliding in): waited
            // for; past a few seconds, said -- Skip Step goes on.
            if Date().timeIntervalSince(since) > 3,
               let w = editor ?? NSApp.mainWindow {
                overlay.show(step: s, number: index + 1, of: steps.count,
                             chapterLeft: chapterLeft,
                             at: nil, arrows: [], in: w, missing: true)
            }
        }
    }

    // MARK: the gate

    /// An event the app would handle: let through where it is the
    /// target's or the bubble's, else held back (nil).
    private func gate(_ e: NSEvent) -> Bool {
        switch e.type {
        case .keyDown:
            if e.keyCode == 53 {   // Escape: the tour ends
                Onboarding.shared.log("tour exited (Escape)")
                stop(completed: false)
                return false
            }
            // → Skip Step, ⇧→ Skip Chapter (as the bubble says).
            if e.keyCode == 124 {
                if !e.isARepeat {
                    Onboarding.shared.log("tour key → in "
                        + (e.window?.className ?? "no window"))
                    let chapter = e.modifierFlags.contains(.shift)
                    DispatchQueue.main.async { [weak self] in
                        chapter ? self?.skipChapter() : self?.skip()
                    }
                }
                return false
            }
            overlay.nudge()
            return false
        case .keyUp:
            return false
        default:
            break
        }
        if e.window != nil, e.window === overlay.bubble { return true }
        guard let s = current, let (w, r) = place, e.window === w,
              r.insetBy(dx: -3, dy: -3).contains(e.locationInWindow) else {
            if e.type == .leftMouseDown || e.type == .rightMouseDown {
                overlay.nudge()
            }
            return false
        }
        switch s.action {
        case .demonstrate:
            // Taken by the tour: shown, not done.
            if e.type == .leftMouseDown { held = true }
            if e.type == .leftMouseUp, held {
                Onboarding.shared.log("tour step \(s.id) demonstrated")
                DispatchQueue.main.async { [weak self] in self?.complete() }
            }
            return false
        case .click:
            if e.type == .rightMouseDown || e.type == .otherMouseDown {
                return false
            }
            if e.type == .leftMouseUp { clicked = true }
            return true
        case .until:
            if e.type == .rightMouseDown || e.type == .otherMouseDown {
                return false
            }
            return true
        }
    }
}

/// The finger and the bubble: a click-through layer over the target's
/// window -- the window dimmed but for the target, a ring round it, the
/// finger at it -- and the bubble beside it, a panel of its own (its Skip
/// Step and × the only buttons that take a click besides the target).
@MainActor
final class TourOverlay {
    private var layer: NSWindow?
    private(set) var bubble: NSPanel?
    private let state = TourOverlayState()
    /// The bubble's view, measured (placeBubble).
    private lazy var measure = NSHostingController(
        rootView: TourBubbleView(state: state))

    func show(step: TourStep, number: Int, of total: Int,
              chapterLeft: Int, at r: CGRect?, arrows: [CGRect],
              in w: NSWindow, missing: Bool) {
        state.text = missing
            ? String(localized: "\(step.text)\n\nIt is not shown here right now: Skip Step goes on.")
            : step.text
        state.number = number
        state.total = total
        state.chapter = step.chapterTitle
        state.canSkipChapter = chapterLeft > 0
        let size = w.frame.size
        // Top-left origin, as SwiftUI lays the layer out.
        let flip = { (r: CGRect) in
            CGRect(x: r.minX, y: size.height - r.maxY,
                   width: r.width, height: r.height)
        }
        state.hole = r.map(flip)
        state.arrows = arrows.map(flip)
        state.size = size
        attach(to: w)
        layer?.setFrame(w.frame, display: true)
        placeBubble(over: w, at: r)
    }

    func hide() {
        for x in [layer, bubble as NSWindow?] {
            guard let x else { continue }
            x.parent?.removeChildWindow(x)
            x.orderOut(nil)
        }
        layer = nil
        bubble = nil
    }

    /// A click held back: the bubble says where to click.
    func nudge() { state.nudges += 1 }

    private func attach(to w: NSWindow) {
        if layer?.parent !== w {
            hide()
            let l = NSWindow(contentRect: w.frame, styleMask: [.borderless],
                             backing: .buffered, defer: false)
            l.isReleasedWhenClosed = false
            l.isOpaque = false
            l.backgroundColor = .clear
            l.hasShadow = false
            l.ignoresMouseEvents = true
            l.collectionBehavior = [.transient, .ignoresCycle]
            let host = NSHostingView(rootView: TourLayerView(state: state))
            host.sizingOptions = []
            l.contentView = host
            l.appearance = w.effectiveAppearance
            w.addChildWindow(l, ordered: .above)
            l.orderFront(nil)
            layer = l

            let b = TourBubblePanel()
            let bhost = NSHostingView(rootView: TourBubbleView(state: state)
                .capsuleControls())
            // Sized here (placeBubble), never by the view itself: it would
            // move the panel after it is placed.
            bhost.sizingOptions = []
            b.contentView = bhost
            b.appearance = w.effectiveAppearance
            w.addChildWindow(b, ordered: .above)
            b.orderFront(nil)
            bubble = b
        }
    }

    private func placeBubble(over w: NSWindow, at r: CGRect?) {
        guard let b = bubble else { return }
        // Its words' height at its width, measured apart (a hosting
        // view's own fitting size is not yet laid out here).
        let fit = measure.sizeThatFits(in: CGSize(width: 300, height: 2000))
        let size = CGSize(width: 300, height: ceil(fit.height))
        let wf = w.frame
        var origin: CGPoint
        if let r {
            let t = w.convertToScreen(r)
            // Under the target where there is room, else over it; beside
            // the finger (at the target's lower right).
            let below = t.minY - size.height - 34
            let above = t.maxY + 14
            if below > wf.minY + 8 || above + size.height < wf.maxY - 8 {
                let y = below > wf.minY + 8 ? below : above
                let x = min(max(t.midX - size.width / 2 + 24, wf.minX + 8),
                            wf.maxX - size.width - 8)
                origin = CGPoint(x: x, y: y)
            } else {
                // A target the window's height (the inspector): beside
                // it, on the side with room, its middle at the target's.
                let left = t.minX - size.width - 24
                let x = left > wf.minX + 8
                    ? left : min(t.maxX + 24, wf.maxX - size.width - 8)
                let y = min(max(t.midY - size.height / 2, wf.minY + 8),
                            wf.maxY - size.height - 8)
                origin = CGPoint(x: x, y: y)
            }
        } else {
            origin = CGPoint(x: wf.midX - size.width / 2,
                             y: wf.midY - size.height / 2)
        }
        let f = CGRect(origin: origin, size: size)
        if b.frame != f { b.setFrame(f, display: true) }
    }
}

@MainActor @Observable
final class TourOverlayState {
    var text = ""
    var number = 0
    var total = 0
    var hole: CGRect?
    /// Where the step's action leads: arrows from the hole to each.
    var arrows: [CGRect] = []
    var size: CGSize = .zero
    var nudges = 0
    var chapter = ""
    var canSkipChapter = false
}

final class TourBubblePanel: NSPanel {
    init() {
        super.init(contentRect: CGRect(x: 0, y: 0, width: 300, height: 120),
                   styleMask: [.borderless, .nonactivatingPanel],
                   backing: .buffered, defer: false)
        isReleasedWhenClosed = false
        isOpaque = false
        backgroundColor = .clear
        hasShadow = true
        becomesKeyOnlyIfNeeded = true
        collectionBehavior = [.transient, .ignoresCycle]
    }

    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { false }

    /// Key itself (a click on its buttons): → and ⇧→ as the gate takes
    /// them, should they come here first.
    override func keyDown(with e: NSEvent) {
        guard e.keyCode == 124, !e.isARepeat else {
            super.keyDown(with: e)
            return
        }
        if e.modifierFlags.contains(.shift) {
            TourEngine.active?.skipChapter()
        } else {
            TourEngine.active?.skip()
        }
    }
}

/// The window, less the target's place: filled even-odd, the dimming.
private struct TourDim: Shape {
    let hole: CGRect?

    func path(in rect: CGRect) -> Path {
        var p = Path(rect)
        if let hole {
            p.addPath(Path(roundedRect: hole.insetBy(dx: -5, dy: -5),
                           cornerRadius: 8))
        }
        return p
    }
}

/// The window dimmed but for the target; a ring round it; the finger.
struct TourLayerView: View {
    let state: TourOverlayState
    @Environment(\.accessibilityReduceMotion) private var still
    @State private var bob = false

    var body: some View {
        ZStack(alignment: .topLeading) {
            TourDim(hole: state.hole)
                .fill(Color.black.opacity(0.22),
                      style: FillStyle(eoFill: true))
            if let h = state.hole {
                RoundedRectangle(cornerRadius: 8, style: .continuous)
                    .strokeBorder(Color.accentColor, lineWidth: 2.5)
                    .frame(width: h.width + 10, height: h.height + 10)
                    .offset(x: h.minX - 5, y: h.minY - 5)
                Image(systemName: "hand.point.up.left.fill")
                    .font(.system(size: 30))
                    .foregroundStyle(.white, Color.accentColor)
                    .shadow(color: .black.opacity(0.35), radius: 3, y: 1)
                    .offset(x: h.maxX - 6 + (bob ? 4 : 0),
                            y: h.maxY - 2 + (bob ? 4 : 0))
                    .accessibilityHidden(true)
                ForEach(Array(state.arrows.enumerated()), id: \.offset) {
                    TourArrow(from: h, to: $0.element, still: still)
                }
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity,
               alignment: .topLeading)
        .allowsHitTesting(false)
        .onAppear {
            guard !still else { return }
            withAnimation(.easeInOut(duration: 0.7)
                .repeatForever(autoreverses: true)) { bob = true }
        }
    }
}

/// The bubble: what to do, how far along, Skip Step, ×.
struct TourBubbleView: View {
    let state: TourOverlayState
    @State private var pulse = false

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(alignment: .top) {
                Text(verbatim: state.text)
                    .font(.system(size: 13))
                    .fixedSize(horizontal: false, vertical: true)
                    .frame(maxWidth: .infinity, alignment: .leading)
                Button {
                    Onboarding.shared.log("tour exited")
                    TourEngine.active?.stop(completed: false)
                } label: {
                    Image(systemName: "xmark")
                        .font(.system(size: 10, weight: .bold))
                        .frame(width: 18, height: 18)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .foregroundStyle(.secondary)
                .help("End the tour (Escape)")
                .accessibilityLabel(Text("End the Tour"))
            }
            HStack(spacing: 6) {
                Group {
                    if state.chapter.isEmpty {
                        Text("\(state.number) of \(state.total)")
                    } else {
                        Text("\(state.chapter) · \(state.number) of \(state.total)")
                    }
                }
                .font(.caption.monospacedDigit())
                .foregroundStyle(.secondary)
                .lineLimit(1)
                .truncationMode(.middle)
                Spacer(minLength: 0)
            }
            HStack(spacing: 6) {
                Spacer(minLength: 0)
                if state.canSkipChapter {
                    Button {
                        TourEngine.active?.skipChapter()
                    } label: {
                        HStack(spacing: 4) {
                            Text("Skip Chapter")
                            TourKeyCap(keys: "⇧→")
                        }
                    }
                    .controlSize(.small)
                    .help("Pass over the rest of this chapter (Shift–Right Arrow)")
                }
                Button {
                    TourEngine.active?.skip()
                } label: {
                    HStack(spacing: 4) {
                        Text("Skip Step")
                        TourKeyCap(keys: "→")
                    }
                }
                .controlSize(.small)
                .help("Go on without doing this step (Right Arrow)")
            }
        }
        .padding(14)
        .frame(width: 300)
        .background(.regularMaterial,
                    in: RoundedRectangle(cornerRadius: 12,
                                         style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 12, style: .continuous)
            .strokeBorder(Color.accentColor.opacity(pulse ? 0.9 : 0.25),
                          lineWidth: pulse ? 2 : 1))
        .scaleEffect(pulse ? 1.03 : 1)
        .onChange(of: state.nudges) { _, _ in
            withAnimation(.easeOut(duration: 0.12)) { pulse = true }
            Task { @MainActor in
                try? await Task.sleep(for: .milliseconds(260))
                withAnimation(.easeIn(duration: 0.2)) { pulse = false }
            }
        }
    }
}

/// A key, as the bubble names its shortcuts.
private struct TourKeyCap: View {
    let keys: String

    var body: some View {
        Text(verbatim: keys)
            .font(.system(size: 10, weight: .semibold))
            .foregroundStyle(.secondary)
            .padding(.horizontal, 4)
            .padding(.vertical, 1)
            .background(RoundedRectangle(cornerRadius: 4, style: .continuous)
                .fill(Color.primary.opacity(0.08)))
            .overlay(RoundedRectangle(cornerRadius: 4, style: .continuous)
                .strokeBorder(Color.primary.opacity(0.18), lineWidth: 0.5))
            .accessibilityHidden(true)
    }
}

/// A drag SHOWN, not done: a dashed arc from the target to where it
/// leads, its dashes running toward the end, an arrowhead there, and a
/// small card gliding along it over and over -- still where the person
/// asked for less motion.
private struct TourArrow: View {
    let from: CGRect
    let to: CGRect
    let still: Bool

    /// The arc: from the target's edge nearest the end to the end's
    /// middle, bowed to one side.
    private var ends: (CGPoint, CGPoint, CGPoint) {
        let b = CGPoint(x: to.midX, y: to.midY)
        let a = CGPoint(x: min(max(b.x, from.minX + 12), from.maxX - 12),
                        y: min(max(b.y, from.minY + 12), from.maxY - 12))
        let mid = CGPoint(x: (a.x + b.x) / 2, y: (a.y + b.y) / 2)
        let dx = b.x - a.x, dy = b.y - a.y
        let len = max(1, hypot(dx, dy))
        let bow = min(120, len * 0.25)
        let c = CGPoint(x: mid.x - dy / len * bow, y: mid.y + dx / len * bow)
        return (a, c, b)
    }

    private func point(_ t: CGFloat) -> CGPoint {
        let (a, c, b) = ends
        let u = 1 - t
        return CGPoint(x: u * u * a.x + 2 * u * t * c.x + t * t * b.x,
                       y: u * u * a.y + 2 * u * t * c.y + t * t * b.y)
    }

    var body: some View {
        TimelineView(.animation(paused: still)) { tl in
            let time = tl.date.timeIntervalSinceReferenceDate
            let phase = CGFloat(time.truncatingRemainder(dividingBy: 1)) * 18
            let glide = still ? 0.6
                : CGFloat(time.truncatingRemainder(dividingBy: 1.8) / 1.8)
            let (a, c, b) = ends
            // The head: along the arc's last stretch.
            let near = point(0.94)
            let ang = atan2(b.y - near.y, b.x - near.x)
            ZStack(alignment: .topLeading) {
                Path { p in
                    p.move(to: a)
                    p.addQuadCurve(to: b, control: c)
                }
                .stroke(Color.accentColor,
                        style: StrokeStyle(lineWidth: 3, lineCap: .round,
                                           dash: [10, 8],
                                           dashPhase: -phase))
                .shadow(color: .black.opacity(0.3), radius: 2, y: 1)
                Path { p in
                    let l: CGFloat = 16
                    p.move(to: b)
                    p.addLine(to: CGPoint(x: b.x - l * cos(ang - 0.45),
                                          y: b.y - l * sin(ang - 0.45)))
                    p.move(to: b)
                    p.addLine(to: CGPoint(x: b.x - l * cos(ang + 0.45),
                                          y: b.y - l * sin(ang + 0.45)))
                }
                .stroke(Color.accentColor,
                        style: StrokeStyle(lineWidth: 3.5, lineCap: .round))
                // What is dragged: a small card on its way.
                let at = point(glide)
                RoundedRectangle(cornerRadius: 4, style: .continuous)
                    .fill(Color.white.opacity(0.92))
                    .overlay(RoundedRectangle(cornerRadius: 4,
                                              style: .continuous)
                        .strokeBorder(Color.accentColor, lineWidth: 1.5))
                    .frame(width: 26, height: 20)
                    .shadow(color: .black.opacity(0.3), radius: 3, y: 1)
                    .opacity(still ? 0.9 : Double(min(1, (1 - glide) * 6)))
                    .position(at)
            }
        }
        .accessibilityHidden(true)
    }
}
