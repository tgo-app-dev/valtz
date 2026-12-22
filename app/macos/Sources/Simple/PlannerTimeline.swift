import AppKit
import SwiftUI

// The Multi-shot Planner's TIMELINE (DESIGN §4aa): its tracks drawn as
// the Edit timeline draws a composition's -- an AppKit view, its blocks
// Core Graphics rects on 22-point rows, the names frozen on the left, the
// time on top -- the subjects (a track each), the actions, the shots read
// from them, the camera, the segment plan, the guides (a track each).
// A block's edges drag (a shared edge between two blocks moves for both;
// other tracks snap to the actions, the actions to the segments), its
// body moves along its row, the scissors cut it, a "+" past its end adds
// the next, a right-click is its menu. Each change is ONE core op, sent
// as the drag ends.

struct PlannerTimeline: NSViewRepresentable {
    @Bindable var planner: PlannerModel
    /// The page's margin it spans: its content inside, its grounds and
    /// lines running out to its edges (faded there by the band).
    var inset: CGFloat = 0
    /// To look at alone (the shrunk prompt box): the whole plan fitted to
    /// its width, no selection, no playhead, no click taken.
    var viewOnly = false

    func makeNSView(context: Context) -> PlannerTimelineView {
        let v = PlannerTimelineView()
        v.planner = planner
        if !viewOnly { v.registerForDraggedTypes([.string]) }
        return v
    }

    func updateNSView(_ v: PlannerTimelineView, context: Context) {
        v.planner = planner
        v.inset = inset
        v.viewOnly = viewOnly
        // What it draws, read here so SwiftUI redraws it as they change.
        v.snapshot = PlannerTimelineView.Snapshot(
            doc: planner.doc, selection: planner.selection,
            zoom: planner.zoom, scissors: planner.scissors,
            scrollX: planner.scrollX, nameWidth: planner.nameWidth,
            folded: planner.folded, playhead: planner.playhead)
        if viewOnly { v.fitPreview() }
        v.needsDisplay = true
    }
}

final class PlannerTimelineView: NSView {
    struct Snapshot {
        var doc: PlanDoc?
        var selection: PlanSelection?
        var zoom: CGFloat
        var scissors: Bool
        var scrollX: CGFloat
        var nameWidth: CGFloat
        var folded: Set<String>
        var playhead = 0
    }

    weak var planner: PlannerModel?
    var viewOnly = false
    /// The names' column in the box: the person's is for the page.
    static let previewNames: CGFloat = 112

    /// View only: all of the plan in the width there is.
    func fitPreview() {
        snapshot.selection = nil
        snapshot.scissors = false
        snapshot.scrollX = 0
        snapshot.nameWidth = Self.previewNames
        snapshot.zoom = planner?.fittedZoom(
            width: contentWidth, names: Self.previewNames) ?? 3
    }

    override func setFrameSize(_ s: NSSize) {
        super.setFrameSize(s)
        if viewOnly {
            fitPreview()
            needsDisplay = true
        }
    }

    override func hitTest(_ p: NSPoint) -> NSView? {
        viewOnly ? nil : super.hitTest(p)
    }
    /// The margin either side: what it draws and is clicked on lies
    /// inside it (its own x from there), the names' and the ruler's
    /// grounds and the rows' lines run on to the edges.
    var inset: CGFloat = 0
    /// Its content's width, inside the margins.
    var contentWidth: CGFloat { max(0, bounds.width - 2 * inset) }

    /// An event's point in the content's x.
    private func local(_ e: NSEvent) -> CGPoint {
        let p = convert(e.locationInWindow, from: nil)
        return CGPoint(x: p.x - inset, y: p.y)
    }
    var snapshot = Snapshot(doc: nil, selection: nil, zoom: 3,
                            scissors: false, scrollX: 0, nameWidth: 190,
                            folded: [])

    /// The headers' column: the person's, dragged at its edge.
    var nameWidth: CGFloat { snapshot.nameWidth }
    static let nameWidthRange: ClosedRange<CGFloat> = 120...420
    static let rulerHeight: CGFloat = 26
    /// Every row one height, the Edit timeline's.
    static let rowHeight: CGFloat = 22
    static let groupHeight: CGFloat = 22
    static let segmentHeight: CGFloat = 22
    /// A group's items set in under it.
    static let indent: CGFloat = 16

    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { !viewOnly }
    /// A click on it in a window behind counts, as the Edit timeline's.
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    /// The playback's keys while the timeline has the keyboard: Space
    /// plays or pauses, ← → a frame (⇧ ten), ⌘← ⌘→ the event before or
    /// after.
    override func keyDown(with e: NSEvent) {
        guard let pl = planner else { return super.keyDown(with: e) }
        let cmd = e.modifierFlags.contains(.command)
        let n = e.modifierFlags.contains(.shift) ? 10 : 1
        switch e.keyCode {
        case 49: pl.play(pl.playRate == 0 ? 1 : 0)
        case 123: cmd ? pl.event(next: false) : pl.step(-n)
        case 124: cmd ? pl.event(next: true) : pl.step(n)
        case 115: pl.pause(); pl.seek(0)
        case 119: pl.pause(); pl.seek(pl.doc?.length ?? 0)
        default: super.keyDown(with: e)
        }
    }

    // MARK: rows

    enum RowKind: Equatable {
        case subjectsHeader
        case subject(String)
        case actions, shots, camera, lighting, subtitles, pins, segments
        case sound(PlanSoundTrack)
        case guidesHeader
        case guide(String)

        /// A track that is one alone, its blocks in sequence, but the
        /// actions: the camera's, the lighting's, the sound's -- by the
        /// name the core gives it.
        var sequence: String? {
            switch self {
            case .camera: "camera"
            case .lighting: "lighting"
            case .subtitles: "subtitles"
            case .sound(let t): t.rawValue
            default: nil
            }
        }
    }
    struct Row {
        var kind: RowKind
        var y: CGFloat
        var height: CGFloat
        var title: String
    }

    var rows: [Row] {
        var out: [Row] = []
        var y = Self.rulerHeight
        func add(_ k: RowKind, _ h: CGFloat, _ t: String) {
            out.append(Row(kind: k, y: y, height: h, title: t))
            y += h
        }
        add(.subjectsHeader, Self.groupHeight,
            String(localized: "Subjects"))
        if !snapshot.folded.contains("subjects") {
            for t in snapshot.doc?.subjects ?? [] {
                add(.subject(t.id), Self.rowHeight,
                    planner?.subjectName(t) ?? t.name)
            }
        }
        add(.actions, Self.rowHeight, String(localized: "Actions"))
        add(.shots, Self.rowHeight, String(localized: "Shots"))
        add(.camera, Self.rowHeight, String(localized: "Camera"))
        add(.lighting, Self.rowHeight, String(localized: "Lighting"))
        for t in PlanSoundTrack.allCases {
            add(.sound(t), Self.rowHeight, t.title)
        }
        add(.subtitles, Self.rowHeight, String(localized: "Subtitles"))
        add(.pins, Self.rowHeight, String(localized: "Pinned Frames"))
        add(.segments, Self.segmentHeight, String(localized: "Segments"))
        add(.guidesHeader, Self.groupHeight, String(localized: "Guides"))
        for g in snapshot.folded.contains("guides") ? []
                 : snapshot.doc?.guides ?? [] {
            add(.guide(g.id), Self.rowHeight,
                g.name.isEmpty ? Self.guideKindLabel(g.kind) : g.name)
        }
        return out
    }

    static func guideKindLabel(_ k: String) -> String {
        switch k {
        case "sound": String(localized: "Sound")
        case "depth": String(localized: "Depth")
        case "pose": String(localized: "Pose")
        case "edges": String(localized: "Edges")
        default: String(localized: "Control")
        }
    }

    var contentHeight: CGFloat {
        let r = rows
        return (r.last.map { $0.y + $0.height } ?? Self.rulerHeight) + 8
    }

    // MARK: geometry

    func x(_ frame: Int) -> CGFloat {
        nameWidth + CGFloat(frame) * snapshot.zoom - snapshot.scrollX + 8
    }

    func frame(at x: CGFloat) -> Int {
        max(0, Int(((x - nameWidth - 8 + snapshot.scrollX)
                    / max(0.01, snapshot.zoom)).rounded()))
    }

    /// A row's blocks: (id, start, end, label).
    struct Item {
        var id: String
        var start: Int
        var end: Int
        var label: String
    }

    func items(_ k: RowKind) -> [Item] {
        guard let d = snapshot.doc, let p = planner else { return [] }
        switch k {
        case .subject(let id):
            return d.subjects.first { $0.id == id }?.blocks.map {
                Item(id: $0.id, start: $0.start, end: $0.end,
                     label: p.shown($0.text))
            } ?? []
        case .actions:
            return d.actions.map {
                Item(id: $0.id, start: $0.start, end: $0.end,
                     label: ($0.shot == "append" ? "+ " : "")
                         + PromptMarkdown.plain(p.shown($0.text)))
            }
        case .shots:
            return d.shots.enumerated().map { i, s in
                Item(id: "shot\(i)", start: s.start, end: s.end,
                     label: String(localized: "Shot \(i + 1)"))
            }
        case .camera, .lighting, .subtitles, .sound:
            let blocks: [PlanBlock] = switch k {
            case .camera: d.camera
            case .subtitles: d.subtitles
            case .sound(let t): d.sound[t] ?? []
            default: d.lighting
            }
            return blocks.map {
                Item(id: $0.id, start: $0.start, end: $0.end,
                     label: PromptMarkdown.plain(p.shown($0.text)))
            }
        case .segments:
            return d.segments.enumerated().map { i, s in
                Item(id: s.id, start: s.start, end: s.end,
                     label: s.title(i) + " · "
                         + p.modelName(s.runsOn))
            }
        case .pins:
            // As wide as its picture's mark, whatever the zoom.
            let w = max(1, Int((Self.pinWidth / max(0.01, snapshot.zoom))
                .rounded()))
            return d.pins.map {
                Item(id: $0.id, start: $0.start, end: $0.start + w,
                     label: "")
            }
        case .guide(let id):
            return d.guides.filter { $0.id == id }.map {
                Item(id: $0.id, start: $0.start, end: $0.end,
                     label: Self.guideKindLabel($0.kind))
            }
        default:
            return []
        }
    }

    /// The Edit timeline's palette (TimelineRow.Kind.color): muted, so
    /// the words and the marks on them stand out.
    static func color(_ k: RowKind, environment: Bool = false,
                      sound: Bool = false) -> NSColor {
        switch k {
        case .subject:
            environment ? TimelineRow.Kind.markup.color
                        : TimelineRow.Kind.picture.color
        case .actions: TimelineRow.Kind.clip.color
        case .shots: TimelineRow.Kind.still.color.withAlphaComponent(0.6)
        case .camera: TimelineRow.Kind.sound.color
        // A muted rose, as the others' weight: gold and tan are the
        // environment's and the camera's.
        case .lighting: NSColor(srgbRed: 0.70, green: 0.46, blue: 0.52,
                                alpha: 1)
        // The sound's four: muted as the rest, each apart from the rows
        // beside it.
        case .sound(let t):
            switch t {
            case .dialogue: NSColor(srgbRed: 0.30, green: 0.56, blue: 0.70,
                                    alpha: 1)
            case .foley: NSColor(srgbRed: 0.42, green: 0.61, blue: 0.47,
                                 alpha: 1)
            case .ambience: NSColor(srgbRed: 0.49, green: 0.57, blue: 0.40,
                                    alpha: 1)
            case .music: NSColor(srgbRed: 0.63, green: 0.44, blue: 0.62,
                                 alpha: 1)
            }
        // A slate grey: words, not a picture or a sound.
        case .subtitles: NSColor(srgbRed: 0.47, green: 0.50, blue: 0.56,
                                 alpha: 1)
        case .segments: TimelineRow.Kind.composition.color
        case .pins: .controlAccentColor
        case .guide:
            sound ? TimelineRow.Kind.sound.color
                  : TimelineRow.Kind.still.color
        default: TimelineRow.Kind.still.color
        }
    }

    /// The ruler's and the headers' ground: a shade off the card, as the
    /// Edit timeline's.
    static let chrome = NSColor(name: nil) { a in
        a.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
            ? NSColor.white.withAlphaComponent(0.04)
            : NSColor.black.withAlphaComponent(0.03)
    }

    // MARK: drawing

    override func draw(_ dirtyRect: NSRect) {
        let w = contentWidth
        let m = inset
        NSGraphicsContext.saveGraphicsState()
        defer { NSGraphicsContext.restoreGraphicsState() }
        NSGraphicsContext.current?.cgContext.translateBy(x: m, y: 0)
        // The ruler's ground on into the margins.
        Self.chrome.setFill()
        CGRect(x: -m, y: 0, width: m, height: Self.rulerHeight).fill()
        // Its rows and ruler on into the right margin, faded there by the
        // band (under the names on the left).
        let area = CGRect(x: nameWidth, y: Self.rulerHeight,
                          width: w + m - nameWidth,
                          height: max(0, bounds.height - Self.rulerHeight))
        NSGraphicsContext.saveGraphicsState()
        NSBezierPath(rect: area).addClip()
        for r in rows {
            drawRow(r)
        }
        drawDrag()
        drawPlus()
        NSGraphicsContext.restoreGraphicsState()
        drawRuler(CGRect(x: nameWidth, y: 0, width: w + m - nameWidth,
                         height: Self.rulerHeight))
        drawPlayhead()
        drawNames()
        // The corner (the tools sit on it), the ruler's hairline, the
        // divider between the headers and their time -- dragged.
        Self.chrome.setFill()
        CGRect(x: 0, y: 0, width: nameWidth,
               height: Self.rulerHeight).fill()
        NSColor.separatorColor.setFill()
        CGRect(x: -m, y: Self.rulerHeight - 0.5, width: w + 2 * m,
               height: 0.5).fill()
        NSColor.labelColor.withAlphaComponent(splitHot ? 0.35 : 0.16)
            .setFill()
        CGRect(x: nameWidth - 1, y: 0, width: splitHot ? 2 : 1,
               height: bounds.height).fill()
    }

    private func drawRuler(_ r: CGRect) {
        Self.chrome.setFill()
        r.fill()
        let fps = snapshot.doc?.fps ?? 24
        // A tick a second -- or every few, zoomed out -- labelled.
        let pps = snapshot.zoom * fps
        let every = [1, 2, 5, 10, 15, 30, 60].first {
            CGFloat($0) * pps >= 60
        } ?? 120
        let attrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.monospacedDigitSystemFont(ofSize: 9.5,
                                                    weight: .regular),
            .foregroundColor: NSColor.secondaryLabelColor,
        ]
        NSGraphicsContext.saveGraphicsState()
        NSBezierPath(rect: r).addClip()
        var sec = 0
        while true {
            let px = x(Int((Double(sec) * fps).rounded()))
            if px > r.maxX { break }
            if px >= r.minX - 40 {
                NSColor.tertiaryLabelColor.setFill()
                CGRect(x: px, y: r.maxY - 7, width: 1, height: 7).fill()
                NSAttributedString(
                    string: String(format: "%d:%02d", sec / 60, sec % 60),
                    attributes: attrs)
                    .draw(at: CGPoint(x: px + 3, y: r.minY + 6))
            }
            sec += every
        }
        NSGraphicsContext.restoreGraphicsState()
    }

    /// The player's line through the ruler and every row -- through the
    /// middle of its frame -- a knob on the ruler, as Edit's timeline.
    private func drawPlayhead() {
        guard snapshot.doc != nil, !viewOnly else { return }
        let f = snapshot.playhead
        let px = x(f) + max(0, snapshot.zoom) / 2
        guard px >= nameWidth, px <= contentWidth + inset else { return }
        NSGraphicsContext.saveGraphicsState()
        NSBezierPath(rect: CGRect(x: nameWidth, y: 0,
                                  width: contentWidth + inset - nameWidth,
                                  height: bounds.height)).addClip()
        // Its frame's cell, tinted, once a frame is wide enough to see.
        if snapshot.zoom >= 4 {
            NSColor.systemRed.withAlphaComponent(0.10).setFill()
            CGRect(x: x(f), y: Self.rulerHeight, width: snapshot.zoom,
                   height: bounds.height - Self.rulerHeight).fill()
        }
        NSColor.systemRed.setFill()
        CGRect(x: px - 0.5, y: Self.rulerHeight - 8, width: 1,
               height: bounds.height).fill()
        let knob = NSBezierPath()
        let top = Self.rulerHeight - 12
        knob.move(to: CGPoint(x: px - 5, y: top))
        knob.line(to: CGPoint(x: px + 5, y: top))
        knob.line(to: CGPoint(x: px + 5, y: top + 5))
        knob.line(to: CGPoint(x: px, y: top + 10))
        knob.line(to: CGPoint(x: px - 5, y: top + 5))
        knob.close()
        knob.fill()
        NSGraphicsContext.restoreGraphicsState()
    }

    private func isGroup(_ k: RowKind) -> Bool {
        k == .subjectsHeader || k == .guidesHeader
    }

    private func drawNames() {
        for r in rows {
            let rect = CGRect(x: 0, y: r.y, width: nameWidth,
                              height: r.height)
            // Its ground from the margin's edge.
            let ground = CGRect(x: -inset, y: r.y, width: nameWidth + inset,
                                height: r.height)
            NSColor.textBackgroundColor.setFill()
            ground.fill()
            Self.chrome.setFill()
            ground.fill()
            if case .track(let id) = snapshot.selection,
               r.kind == .subject(id) {
                NSColor.controlAccentColor.withAlphaComponent(0.18)
                    .setFill()
                rect.fill()
            }
            let group = isGroup(r.kind)
            let inGroup: Bool = {
                switch r.kind {
                case .subject, .guide: return true
                default: return false
                }
            }()
            var left: CGFloat = 8
            if group {
                // Its fold: a disclosure triangle.
                let open = !snapshot.folded.contains(
                    r.kind == .subjectsHeader ? "subjects" : "guides")
                drawSymbol(open ? "chevron.down" : "chevron.right",
                           in: CGRect(x: 7, y: r.y + 6, width: 10,
                                      height: 10),
                           tint: .secondaryLabelColor)
                left = 22
            } else if inGroup {
                left = 8 + Self.indent
                // Its kind, before its name.
                var symbol = "waveform"
                if case .subject(let id) = r.kind {
                    symbol = snapshot.doc?.subjects.first(where: {
                        $0.id == id })?.kind == "environment"
                        ? "mountain.2" : "person"
                } else if case .guide(let id) = r.kind,
                          snapshot.doc?.guides.first(where: {
                              $0.id == id })?.kind != "sound" {
                    symbol = "figure.walk"
                }
                drawSymbol(symbol, in: CGRect(x: left, y: r.y + 6,
                                              width: 10, height: 10),
                           tint: .secondaryLabelColor)
                left += 15
            }
            let s = NSAttributedString(string: r.title, attributes: [
                .font: group
                    ? NSFont.systemFont(ofSize: 11, weight: .semibold)
                    : NSFont.systemFont(ofSize: 11),
                .foregroundColor: NSColor.labelColor,
            ])
            s.draw(with: CGRect(x: left, y: r.y + 4,
                                width: nameWidth - left - 28, height: 14),
                   options: [.usesLineFragmentOrigin,
                             .truncatesLastVisibleLine])
            // A group's add -- and the pinned frames'.
            if (group || r.kind == .pins) && !viewOnly {
                drawSymbol("plus", in: CGRect(
                    x: nameWidth - 22, y: r.y + 6, width: 10,
                    height: 10), tint: .secondaryLabelColor)
            }
            NSColor.separatorColor.withAlphaComponent(0.4).setFill()
            CGRect(x: -inset, y: rect.maxY - 0.5,
                   width: contentWidth + 2 * inset, height: 0.5).fill()
        }
    }

    private func drawRow(_ r: Row) {
        if isGroup(r.kind) {
            // Folded: its items' spans merged, faint, as the Edit
            // timeline draws a folded folder.
            let key = r.kind == .subjectsHeader ? "subjects" : "guides"
            guard snapshot.folded.contains(key), let d = snapshot.doc
            else { return }
            let spans: [(Int, Int)] = key == "subjects"
                ? d.subjects.flatMap { $0.blocks.map { ($0.start, $0.end) } }
                : d.guides.map { ($0.start, $0.end) }
            let c = key == "subjects" ? Self.color(.subject(""))
                                      : Self.color(.guide(""), sound: true)
            c.withAlphaComponent(0.35).setFill()
            for (a, b) in spans {
                CGRect(x: x(a), y: r.y + 4,
                       width: CGFloat(b - a) * snapshot.zoom,
                       height: r.height - 8).fill()
            }
            return
        }
        if r.kind == .segments {
            drawSegments(r)
            return
        }
        if r.kind == .pins {
            for n in snapshot.doc?.pins ?? [] {
                drawPin(n, at: dragging?.id == n.id
                            ? dragging?.start ?? n.start : n.start, r)
            }
            if let f = dropFrame {
                NSColor.controlAccentColor.setFill()
                CGRect(x: x(f) - 1, y: r.y, width: 2, height: r.height)
                    .fill()
            }
            return
        }
        var env = false
        var sound = false
        if case .subject(let id) = r.kind {
            env = snapshot.doc?.subjects.first { $0.id == id }?.kind
                == "environment"
        }
        // A guide's medium beyond its marks, faint.
        if case .guide(let id) = r.kind,
           let g = snapshot.doc?.guides.first(where: { $0.id == id }) {
            sound = g.kind == "sound"
            let full = CGRect(x: x(g.start - g.inFrame), y: r.y + 2,
                              width: CGFloat(g.length) * snapshot.zoom,
                              height: r.height - 4)
            Self.color(r.kind, sound: sound).withAlphaComponent(0.18)
                .setFill()
            NSBezierPath(rect: full).fill()
        }
        for it in items(r.kind) where dragging?.id != it.id {
            drawBlock(it, r, color: Self.color(r.kind, environment: env,
                                               sound: sound))
        }
    }

    /// A pin's mark: a stem on its frame, its picture to the right of it.
    static let pinWidth: CGFloat = 34

    private func drawPin(_ n: PlanPin, at frame: Int, _ r: Row) {
        let px = x(frame)
        let box = CGRect(x: px, y: r.y + 2, width: Self.pinWidth,
                         height: r.height - 4)
        NSColor.controlAccentColor.withAlphaComponent(0.3).setFill()
        box.fill()
        if let img = planner?.thumb(n.asset),
           let g = NSGraphicsContext.current {
            g.saveGraphicsState()
            NSBezierPath(rect: box).addClip()
            let s = max(box.width / CGFloat(max(1, img.width)),
                        box.height / CGFloat(max(1, img.height)))
            let fit = CGRect(x: box.midX - CGFloat(img.width) * s / 2,
                             y: box.midY - CGFloat(img.height) * s / 2,
                             width: CGFloat(img.width) * s,
                             height: CGFloat(img.height) * s)
            NSImage(cgImage: img, size: fit.size)
                .draw(in: fit, from: .zero, operation: .sourceOver,
                      fraction: 1, respectFlipped: true, hints: nil)
            g.restoreGraphicsState()
        }
        let sel = snapshot.selection == .pin(n.id)
        (sel ? NSColor.labelColor : NSColor.controlAccentColor).setStroke()
        let e = NSBezierPath(rect: box.insetBy(dx: 0.5, dy: 0.5))
        e.lineWidth = sel ? 2 : 1
        e.stroke()
        // Its frame: the mark's left edge, the row's height.
        NSColor.controlAccentColor.setFill()
        CGRect(x: px - 1, y: r.y, width: 2, height: r.height).fill()
    }

    private func isSelected(_ id: String, _ k: RowKind) -> Bool {
        switch snapshot.selection {
        case .block(let b): return b == id
        case .segment(let s): return s == id
        case .guide(let g): return g == id
        case .shot(let i): return k == .shots && id == "shot\(i)"
        default: return false
        }
    }

    /// A block as the Edit timeline draws one: its colour, a darker edge
    /// (the label's when selected), grips at its ends, its words -- after
    /// `icons` (a segment's states) on the same line.
    private func drawBlock(_ it: Item, _ r: Row, color: NSColor,
                           icons: [(String, NSColor)] = []) {
        let b = CGRect(x: x(it.start), y: r.y + 1,
                       width: max(2, CGFloat(it.end - it.start)
                                  * snapshot.zoom),
                       height: r.height - 2)
        let readOnly = r.kind == .shots
        color.withAlphaComponent(readOnly ? 0.5 : 0.85).setFill()
        NSBezierPath(rect: b).fill()
        let sel = isSelected(it.id, r.kind)
        (sel ? NSColor.labelColor
             : (color.shadow(withLevel: 0.25) ?? color))
            .withAlphaComponent(sel ? 0.85 : 0.9).setStroke()
        let e = NSBezierPath(rect: b.insetBy(dx: sel ? 1 : 0.5,
                                             dy: sel ? 1 : 0.5))
        e.lineWidth = sel ? 2 : 1
        e.stroke()
        if !readOnly, b.width > 24 {
            let grip = NSBezierPath()
            for gx in [b.minX + 4.5, b.maxX - 4.5] {
                grip.move(to: CGPoint(x: gx, y: b.minY + 5))
                grip.line(to: CGPoint(x: gx, y: b.maxY - 5))
            }
            grip.lineWidth = 1
            NSColor.white.withAlphaComponent(0.45).setStroke()
            grip.stroke()
        }
        var left = max(b.minX, nameWidth) + 8
        for (name, tint) in icons where b.maxX - left > 20 {
            drawSymbol(name, in: CGRect(x: left, y: b.midY - 5,
                                        width: 10, height: 10), tint: tint)
            left += 13
        }
        let room = b.maxX - left - 8
        if room > 20 {
            NSAttributedString(string: it.label, attributes: [
                .font: NSFont.systemFont(ofSize: 9.5, weight: .medium),
                .foregroundColor: NSColor.white.withAlphaComponent(0.95),
            ]).draw(with: CGRect(x: left, y: b.minY + 4, width: room,
                                 height: 12),
                    options: [.usesLineFragmentOrigin,
                              .truncatesLastVisibleLine])
        }
    }

    /// A segment's states as icons, in the order its work goes: its
    /// prompt, its take, its continuation -- a ⚠ where one is out of
    /// date.
    private func icons(_ s: PlanSegment) -> [(String, NSColor)] {
        let stale = NSColor.systemYellow
        var out: [(String, NSColor)] = []
        switch s.promptState {
        case "built":
            out.append((s.enhanced ? "wand.and.sparkles" : "text.quote",
                        .white))
        case "stale": out.append(("exclamationmark.triangle.fill", stale))
        default: break
        }
        switch s.takes.first(where: { $0.asset == s.take })?.state {
        case "made":
            out.append(s.generationState == "stale"
                       ? ("exclamationmark.triangle.fill", stale)
                       : ("film", .white))
        case "making": out.append(("hourglass", .white))
        case "failed": out.append(("xmark.octagon.fill", .systemRed))
        default: if s.held { out.append(("hourglass", .white)) }
        }
        if s.continuationState == "stale" {
            out.append(("exclamationmark.triangle.fill", stale))
        } else if !s.method.isEmpty {
            out.append(("arrow.turn.down.right", .white))
        }
        return out
    }

    private func drawSegments(_ r: Row) {
        guard let d = snapshot.doc else { return }
        let its = items(.segments)
        for (i, s) in d.segments.enumerated()
            where dragging?.id != s.id && dragging?.seamNext != s.id {
            drawBlock(its[i], r, color: Self.color(.segments),
                      icons: icons(s))
            if let a = s.attention { drawChunks(a, of: s, r) }
            // Its continuation's overlap over the segment before: hatched
            // and dashed, beneath it.
            if i > 0, !s.method.isEmpty {
                let over = s.guide > 0 ? s.guide
                    : Int(((s.seconds > 0 ? s.seconds : 3.75) * d.fps)
                        .rounded())
                let o = CGRect(x: x(s.start - over), y: r.y + 1,
                               width: CGFloat(over) * snapshot.zoom,
                               height: r.height - 2)
                NSGraphicsContext.saveGraphicsState()
                NSBezierPath(rect: o).addClip()
                NSColor.white.withAlphaComponent(0.45).setStroke()
                let h = NSBezierPath()
                var hx = o.minX - o.height
                while hx < o.maxX {
                    h.move(to: CGPoint(x: hx, y: o.maxY))
                    h.line(to: CGPoint(x: hx + o.height, y: o.minY))
                    hx += 5
                }
                h.lineWidth = 1
                h.stroke()
                NSGraphicsContext.restoreGraphicsState()
                NSColor.white.withAlphaComponent(0.9).setStroke()
                let ob = NSBezierPath(rect: o.insetBy(dx: 0.5, dy: 0.5))
                ob.setLineDash([3, 2], count: 2, phase: 0)
                ob.stroke()
            }
        }
    }

    /// A pseudo multi-segment's chunks on its block: one segment still, a
    /// line where each chunk begins, the frames two chunks share shaded.
    private func drawChunks(_ a: PlanAttention, of s: PlanSegment, _ r: Row) {
        let frames = s.end - s.start
        let band = CGRect(x: x(s.start), y: r.y + 2,
                          width: CGFloat(frames) * snapshot.zoom,
                          height: r.height - 4)
        NSGraphicsContext.saveGraphicsState()
        NSBezierPath(rect: band).addClip()
        for (i, g) in a.groups.enumerated() {
            let x0 = x(s.start + g.start)
            let w = CGFloat(a.end(i, frames: frames) - g.start)
                * snapshot.zoom
            switch g.kind {
            case "guide", "reference":
                // Shared both ways (a guide), or read by every chunk (the
                // opening): shaded, the opening less.
                NSColor.white.withAlphaComponent(
                    g.kind == "guide" ? 0.28 : 0.16).setFill()
                CGRect(x: x0, y: band.minY, width: w,
                       height: band.height).fill()
            default:
                if i > 0 {
                    NSColor.white.withAlphaComponent(0.85).setFill()
                    CGRect(x: x0 - 0.5, y: band.minY, width: 1,
                           height: band.height).fill()
                }
            }
        }
        NSGraphicsContext.restoreGraphicsState()
    }

    private func drawSymbol(_ name: String, in r: CGRect, tint: NSColor) {
        guard let img = NSImage(systemSymbolName: name,
                                accessibilityDescription: nil)?
            .withSymbolConfiguration(.init(pointSize: r.height,
                                           weight: .semibold)) else { return }
        let size = img.size
        let scale = min(r.width / max(1, size.width),
                        r.height / max(1, size.height))
        let fit = CGRect(x: r.midX - size.width * scale / 2,
                         y: r.midY - size.height * scale / 2,
                         width: size.width * scale,
                         height: size.height * scale)
        let tinted = NSImage(size: size, flipped: false) { rect in
            img.draw(in: rect)
            tint.set()
            rect.fill(using: .sourceAtop)
            return true
        }
        tinted.draw(in: fit, from: .zero, operation: .sourceOver,
                    fraction: 1, respectFlipped: true, hints: nil)
    }

    // MARK: hover: the "+" past a block's end

    struct Plus: Equatable {
        var kind: RowKind
        var after: String?     // the block (segment) it follows
        var rect: CGRect
        var frame: Int
    }
    var plus: Plus?

    private func drawPlus() {
        guard let p = plus else { return }
        NSColor.controlAccentColor.setFill()
        NSBezierPath(ovalIn: p.rect).fill()
        drawSymbol("plus", in: p.rect.insetBy(dx: 3, dy: 3), tint: .white)
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        for t in trackingAreas { removeTrackingArea(t) }
        if viewOnly { return }
        addTrackingArea(NSTrackingArea(
            rect: bounds,
            options: [.mouseMoved, .mouseEnteredAndExited,
                      .activeInKeyWindow, .inVisibleRect],
            owner: self))
    }

    func row(at y: CGFloat) -> Row? {
        rows.first { y >= $0.y && y < $0.y + $0.height }
    }

    func hit(_ p: CGPoint) -> (Row, Item)? {
        guard let r = row(at: p.y) else { return nil }
        let its = r.kind == .segments ? items(.segments) : items(r.kind)
        for it in its.reversed() {
            if p.x >= x(it.start) - 3 && p.x <= x(it.end) + 3 {
                return (r, it)
            }
        }
        return nil
    }

    /// The pointer on the split between the headers and the time.
    var splitHot = false
    private var splitDrag: CGFloat?
    /// The ruler pressed: the playhead dragged with the pointer.
    private var scrubbing = false

    private func onSplit(_ p: CGPoint) -> Bool {
        abs(p.x - nameWidth) < 4
    }

    override func mouseMoved(with e: NSEvent) {
        let p = local(e)
        let hot = onSplit(p)
        if hot != splitHot {
            splitHot = hot
            needsDisplay = true
        }
        if hot {
            NSCursor.resizeLeftRight.set()
            if plus != nil {
                plus = nil
                needsDisplay = true
            }
            return
        }
        var next: Plus?
        if let r = row(at: p.y), p.x > nameWidth {
            let addable: Bool = {
                switch r.kind {
                case .subject, .actions, .camera, .lighting, .subtitles,
                     .sound, .segments:
                    return true
                default: return false
                }
            }()
            if addable {
                let its = items(r.kind)
                let mid = r.y + r.height / 2
                if its.isEmpty {
                    next = Plus(kind: r.kind, after: nil,
                                rect: CGRect(x: x(0) + 2, y: mid - 7,
                                             width: 14, height: 14),
                                frame: 0)
                } else {
                    for (i, it) in its.enumerated() {
                        let ex = x(it.end)
                        let nextStart = i + 1 < its.count
                            ? x(its[i + 1].start) : .infinity
                        // Past its end, outside any block -- room for a
                        // subject's; actions, camera, segments insert.
                        if p.x > ex + 1, p.x < ex + 24,
                           r.kind == .actions || r.kind.sequence != nil
                               || r.kind == .segments || nextStart - ex > 4,
                           p.x < nextStart || r.kind != .subject("") {
                            if p.x < nextStart || ex + 20 < nextStart {
                                next = Plus(kind: r.kind, after: it.id,
                                            rect: CGRect(x: ex + 3,
                                                         y: mid - 7,
                                                         width: 14,
                                                         height: 14),
                                            frame: it.end)
                            }
                        }
                    }
                }
            }
        }
        if next != plus {
            plus = next
            needsDisplay = true
        }
        // The cursor: an edge resizes.
        if let (r, it) = hit(p), r.kind != .shots {
            let near = r.kind != .pins
                && (abs(p.x - x(it.start)) < 5 || abs(p.x - x(it.end)) < 5)
            (near ? NSCursor.resizeLeftRight
                  : snapshot.scissors && r.kind != .segments
                      && r.kind != .pins && r.kind != .guide("") ? NSCursor.crosshair
                                              : NSCursor.arrow).set()
        } else {
            NSCursor.arrow.set()
        }
    }

    override func mouseExited(with e: NSEvent) {
        if plus != nil {
            plus = nil
            needsDisplay = true
        }
    }

    override func scrollWheel(with e: NSEvent) {
        guard let pl = planner else { return }
        let dx = e.hasPreciseScrollingDeltas ? e.scrollingDeltaX
                                             : e.scrollingDeltaX * 8
        let dy = e.hasPreciseScrollingDeltas ? e.scrollingDeltaY
                                             : e.scrollingDeltaY * 8
        if e.modifierFlags.contains(.command) {
            let before = frame(at: local(e).x)
            pl.zoom = min(40, max(PlannerModel.leastZoom,
                                  pl.zoom * (1 + dy / 200)))
            let at = local(e).x
            pl.scrollX = max(0, CGFloat(before) * pl.zoom
                             - (at - nameWidth - 8))
            return
        }
        let d = abs(dx) > abs(dy) ? dx : (e.modifierFlags.contains(.shift)
                                          ? dy : 0)
        if d != 0 {
            pl.scrollX = max(0, pl.scrollX - d)
        } else {
            // Up and down: the page's.
            super.scrollWheel(with: e)
        }
    }

    // MARK: drags

    struct Drag {
        var kind: RowKind
        var id: String
        var edge: Int          // -1 its start, 1 its end, 0 the body
        var start: Int
        var end: Int
        var grab: Int          // the frame pressed, for the body
        var origStart: Int
        var origEnd: Int
        var moved = false
        /// A segment's end at the SEAM with the next: that one's id and
        /// its end, kept -- its start following the edge.
        var seamNext: String?
        var seamEnd = 0
    }
    var dragging: Drag?

    private func drawDrag() {
        if let d = dragging, d.moved { drawAlignment(d) }
        guard let d = dragging, let r = rows.first(where: {
            $0.kind == d.kind || (d.kind == .segments && $0.kind == .segments)
        }) else { return }
        if d.kind == .pins {
            // (Drawn in its row; where it is, in time.)
            NSAttributedString(
                string: "\(planner?.timecode(d.start) ?? "") · \(d.start)",
                attributes: [.font: NSFont.monospacedDigitSystemFont(
                                 ofSize: 9.5, weight: .medium),
                             .foregroundColor: NSColor.labelColor])
                .draw(at: CGPoint(x: x(d.start), y: r.y - 13))
            return
        }
        let it = Item(id: d.id, start: d.start, end: d.end,
                      label: items(r.kind).first { $0.id == d.id }?.label
                          ?? "")
        drawBlock(it, r, color: Self.color(r.kind))
        // The segment after the seam: from the edge to its own end.
        if let next = d.seamNext {
            drawBlock(Item(id: next, start: d.end, end: d.seamEnd,
                           label: items(.segments).first { $0.id == next }?
                               .label ?? ""),
                      r, color: Self.color(.segments))
        }
        // Where it is, in time.
        let label = NSAttributedString(
            string: "\(planner?.timecode(d.start) ?? "")  –  "
                + "\(planner?.timecode(d.end) ?? "")",
            attributes: [.font: NSFont.monospacedDigitSystemFont(
                             ofSize: 9.5, weight: .medium),
                         .foregroundColor: NSColor.labelColor])
        label.draw(at: CGPoint(x: x(d.start), y: r.y - 13))
    }

    /// Where an edge or a block snaps: the actions' edges for the other
    /// tracks, the segments' for the actions; within 6 points.
    private func snapped(_ f: Int, for k: RowKind) -> Int {
        let points = snapPoints(for: k)
        let tol = Int((6 / max(0.01, snapshot.zoom)).rounded(.up))
        var best = f
        var dist = tol + 1
        for p in points where abs(p - f) <= tol && abs(p - f) < dist {
            best = p
            dist = abs(p - f)
        }
        return best
    }

    /// The frames an edge or a block of kind `k` snaps to.
    private func snapPoints(for k: RowKind) -> [Int] {
        guard let d = snapshot.doc else { return [0] }
        var points: [Int] = [0]
        switch k {
        case .pins:
            points += d.segments.map(\.start) + [snapshot.playhead]
                + d.actions.map(\.start)
        case .actions:
            points += d.segments.flatMap { [$0.start, $0.end] }
        case .segments:
            points += d.actions.flatMap { [$0.start, $0.end] }
        default:
            points += d.actions.flatMap { [$0.start, $0.end] }
        }
        return points
    }

    /// While a block's edge -- or a block, its two -- is dragged: a dotted
    /// line down every track where it lies, the accent where it has
    /// snapped onto another's edge (or the playhead), so what it lines up
    /// with shows.
    private func drawAlignment(_ d: Drag) {
        let frames = d.kind == .pins ? [d.start]
            : d.edge == -1 ? [d.start] : d.edge == 1 ? [d.end]
            : [d.start, d.end]
        let points = Set(snapPoints(for: d.kind))
        let top = Self.rulerHeight
        let bottom = max(top, rows.last.map { $0.y + $0.height }
                                  ?? bounds.height)
        for f in frames {
            let px = x(f).rounded() + 0.5
            let line = NSBezierPath()
            line.move(to: CGPoint(x: px, y: top))
            line.line(to: CGPoint(x: px, y: bottom))
            line.lineWidth = 1
            line.setLineDash([2, 3], count: 2, phase: 0)
            (points.contains(f)
                ? (NSColor(named: "AccentColor") ?? .labelColor)
                : NSColor.labelColor.withAlphaComponent(0.45)).setStroke()
            line.stroke()
        }
    }

    override func mouseDown(with e: NSEvent) {
        window?.makeFirstResponder(self)
        let p = local(e)
        guard let pl = planner else { return }
        // The split: dragged.
        if onSplit(p) {
            splitDrag = p.x - nameWidth
            return
        }
        // The ruler: the playhead put there, and dragged.
        if p.y < Self.rulerHeight, p.x > nameWidth {
            scrubbing = true
            pl.pause()
            pl.seek(frame(at: p.x - snapshot.zoom / 2))
            return
        }
        // A header: a group's add, or its fold; a track's selection.
        if p.x < nameWidth, let r = row(at: p.y) {
            switch r.kind {
            case .subjectsHeader where p.x > nameWidth - 30:
                menuForAdd(subjects: true, at: p)
            case .guidesHeader where p.x > nameWidth - 30:
                menuForAdd(subjects: false, at: p)
            case .pins where p.x > nameWidth - 30:
                menuForPin(at: p, frame: snapshot.playhead)
            case .subjectsHeader, .guidesHeader:
                let key = r.kind == .subjectsHeader ? "subjects" : "guides"
                if pl.folded.contains(key) {
                    pl.folded.remove(key)
                } else {
                    pl.folded.insert(key)
                }
            case .subject(let id):
                pl.selection = .track(id)
            default:
                break
            }
            return
        }
        if let pp = plus, pp.rect.insetBy(dx: -2, dy: -2).contains(p) {
            add(pp, at: p)
            return
        }
        guard let (r, it) = hit(p) else {
            pl.selection = nil
            return
        }
        // Selected first.
        switch r.kind {
        case .segments: pl.selection = .segment(it.id)
        case .guide: pl.selection = .guide(it.id)
        case .pins: pl.selection = .pin(it.id)
        case .shots:
            pl.selection = .shot(Int(it.id.dropFirst(4)) ?? 0)
            return
        default: pl.selection = .block(it.id)
        }
        // The scissors: cut there.
        if snapshot.scissors, r.kind != .segments, r.kind != .shots,
           r.kind != .pins {
            if case .guide = r.kind { return }
            let at = frame(at: p.x)
            if at > it.start, at < it.end {
                let made = pl.edit(["op": "split_block", "block": it.id,
                                    "at": at])
                if !made.isEmpty { pl.selection = .block(made) }
            }
            return
        }
        let edge = r.kind == .pins ? 0 : abs(p.x - x(it.end)) < 5 ? 1
            : abs(p.x - x(it.start)) < 5 && r.kind != .segments ? -1 : 0
        if r.kind == .segments {
            // A segment's end, or the start of one after another -- the
            // seam between them, as two blocks back to back share their
            // edge (a press there hits the later one: its start was no
            // edge, and the seam took no drag).
            let segs = items(.segments)
            guard let k = segs.firstIndex(where: { $0.id == it.id })
            else { return }
            var a = k
            if edge != 1 {
                guard k > 0, abs(p.x - x(it.start)) < 5,
                      segs[k - 1].end == it.start else { return }
                a = k - 1
            }
            let s0 = segs[a]
            var d = Drag(kind: .segments, id: s0.id, edge: 1,
                         start: s0.start, end: s0.end,
                         grab: frame(at: p.x), origStart: s0.start,
                         origEnd: s0.end)
            if a + 1 < segs.count, segs[a + 1].start == s0.end {
                d.seamNext = segs[a + 1].id
                d.seamEnd = segs[a + 1].end
            }
            pl.selection = .segment(s0.id)
            dragging = d
            return
        }
        dragging = Drag(kind: r.kind, id: it.id, edge: edge,
                        start: it.start, end: it.end, grab: frame(at: p.x),
                        origStart: it.start, origEnd: it.end)
    }

    override func mouseDragged(with e: NSEvent) {
        if scrubbing {
            let p = local(e)
            planner?.seek(frame(at: p.x - snapshot.zoom / 2))
            return
        }
        if let off = splitDrag {
            let p = local(e)
            planner?.nameWidth = min(Self.nameWidthRange.upperBound,
                                     max(Self.nameWidthRange.lowerBound,
                                         p.x - off))
            return
        }
        guard var d = dragging else { return }
        let p = local(e)
        let f = frame(at: p.x)
        switch d.edge {
        case 1:
            d.end = max(d.start + 1, snapped(f, for: d.kind))
            if d.seamNext != nil {
                d.end = min(d.end, d.seamEnd - 1)
            }
        case -1:
            d.start = min(d.end - 1, max(0, snapped(f, for: d.kind)))
        default:
            let len = d.origEnd - d.origStart
            var s = max(0, d.origStart + f - d.grab)
            let snapS = snapped(s, for: d.kind)
            let snapE = d.kind == .pins ? s + len
                                        : snapped(s + len, for: d.kind)
            if snapS != s { s = snapS } else if snapE != s + len {
                s = snapE - len
            }
            d.start = max(0, s)
            d.end = d.start + len
        }
        d.moved = d.moved || d.start != d.origStart || d.end != d.origEnd
        dragging = d
        needsDisplay = true
    }

    override func mouseUp(with e: NSEvent) {
        if scrubbing {
            scrubbing = false
            return
        }
        if splitDrag != nil {
            splitDrag = nil
            return
        }
        guard let d = dragging else { return }
        dragging = nil
        needsDisplay = true
        guard d.moved, let pl = planner else { return }
        switch d.kind {
        case .segments:
            var op: [String: Any] = ["op": "set_segment", "segment": d.id,
                                     "end": d.end]
            if d.seamNext != nil { op["seam"] = true }
            pl.edit(op)
        case .pins:
            pl.edit(["op": "set_pin", "pin": d.id, "start": d.start])
        case .guide:
            guard let g = pl.doc?.guides.first(where: { $0.id == d.id })
            else { return }
            if d.edge == 0 {
                pl.edit(["op": "set_track", "track": d.id,
                         "start": d.start])
            } else if d.edge == 1 {
                pl.edit(["op": "set_track", "track": d.id,
                         "out": min(g.length, g.inFrame + d.end - d.start)])
            } else {
                let delta = d.start - d.origStart
                pl.edit(["op": "set_track", "track": d.id,
                         "start": d.start,
                         "in": max(0, g.inFrame + delta)])
            }
        default:
            if d.edge == 0 {
                pl.edit(["op": "move_block", "block": d.id,
                         "start": d.start])
            } else if d.edge == 1 {
                pl.edit(["op": "set_block", "block": d.id, "end": d.end])
            } else {
                pl.edit(["op": "set_block", "block": d.id,
                         "start": d.start])
            }
        }
    }

    // MARK: adds and menus

    private func add(_ pp: Plus, at p: CGPoint) {
        guard let pl = planner else { return }
        switch pp.kind {
        case .actions:
            // A new shot, or the same one going on: asked.
            let m = NSMenu()
            for (title, shot) in [(String(localized: "Start a New Shot"),
                                   "new"),
                                  (String(localized: "Append to Last Shot"),
                                   "append")] {
                m.addItem(PlanMenuItem(title) {
                    var op: [String: Any] = ["op": "add_block",
                                             "track": "actions",
                                             "shot": shot]
                    if let a = pp.after { op["after"] = a }
                    let made = pl.edit(op)
                    if !made.isEmpty { pl.selection = .block(made) }
                }.item)
            }
            m.popUp(positioning: nil, at: CGPoint(x: p.x + inset, y: p.y),
                  in: self)
        case .camera, .lighting, .subtitles, .sound, .subject:
            var op: [String: Any] = ["op": "add_block"]
            if let a = pp.after {
                op["after"] = a
            } else if case .subject(let id) = pp.kind {
                op["track"] = id
            } else {
                op["track"] = pp.kind.sequence ?? "camera"
            }
            let made = pl.edit(op)
            if !made.isEmpty { pl.selection = .block(made) }
        case .segments:
            var op: [String: Any] = ["op": "add_segment"]
            if let a = pp.after { op["after"] = a }
            let made = pl.edit(op)
            if !made.isEmpty { pl.selection = .segment(made) }
        default:
            break
        }
        plus = nil
    }

    /// The row's pictures, one to pin at `frame`.
    private func pinMenu(frame: Int) -> NSMenu {
        let m = NSMenu()
        let refs = planner?.doc?.refs ?? []
        for (i, r) in refs.enumerated() where r.kind == "image" {
            let item = PlanMenuItem(planner?.doc?.refLabel(i) ?? r.asset) {
                [weak self] in
                self?.planner?.pin(r.asset, at: frame)
            }.item
            if let t = planner?.thumb(r.asset) {
                let h: CGFloat = 22
                item.image = NSImage(cgImage: t, size: NSSize(
                    width: h * CGFloat(t.width) / CGFloat(max(1, t.height)),
                    height: h))
            }
            m.addItem(item)
        }
        if m.items.isEmpty {
            m.addItem(withTitle: String(localized: "Put a picture in the reference row, or drop one here"), action: nil, keyEquivalent: "")
        }
        return m
    }

    private func menuForPin(at p: CGPoint, frame: Int) {
        pinMenu(frame: frame).popUp(
            positioning: nil, at: CGPoint(x: p.x + inset, y: p.y), in: self)
    }

    // MARK: a picture dropped on: pinned at the frame under the pointer

    private var dropFrame: Int? {
        didSet { if dropFrame != oldValue { needsDisplay = true } }
    }

    private func dropped(_ s: NSDraggingInfo) -> String? {
        guard let text = s.draggingPasteboard.string(forType: .string),
              let app = planner?.app else { return nil }
        let asset = AppModel.draggedAsset(text)
            ?? PromptTextView.draggedReference(s.draggingPasteboard).flatMap { id in
                app.promptAttachments.first { $0.id == id }
                    .flatMap { app.assetId(of: $0) }
            }
        guard let asset, app.asset(id: asset)?.kind == "image"
        else { return nil }
        return asset
    }

    override func draggingEntered(_ s: NSDraggingInfo) -> NSDragOperation {
        draggingUpdated(s)
    }

    override func draggingUpdated(_ s: NSDraggingInfo) -> NSDragOperation {
        guard dropped(s) != nil else {
            dropFrame = nil
            return []
        }
        let p = convert(s.draggingLocation, from: nil)
        dropFrame = snapped(frame(at: p.x - inset), for: .pins)
        return s.draggingSourceOperationMask.contains(.copy) ? .copy
                                                             : .generic
    }

    override func draggingExited(_ s: NSDraggingInfo?) { dropFrame = nil }

    override func performDragOperation(_ s: NSDraggingInfo) -> Bool {
        guard let asset = dropped(s), let f = dropFrame else { return false }
        dropFrame = nil
        planner?.pin(asset, at: f)
        return true
    }

    private func menuForAdd(subjects: Bool, at p: CGPoint) {
        guard let pl = planner else { return }
        let m = NSMenu()
        if subjects {
            m.addItem(PlanMenuItem(String(localized: "Add Subject")) {
                let made = pl.edit(["op": "add_track", "group": "subjects",
                                    "kind": "subject",
                                    "name": String(localized: "Subject")])
                if !made.isEmpty { pl.selection = .track(made) }
            }.item)
            m.addItem(PlanMenuItem(String(localized: "Add Environment")) {
                let made = pl.edit(["op": "add_track", "group": "subjects",
                                    "kind": "environment",
                                    "name": String(localized: "Environment")])
                if !made.isEmpty { pl.selection = .track(made) }
            }.item)
        } else {
            // A guide: a medium of the plan's row (a sound the clips are
            // made to, or a control clip of a kind).
            let refs = pl.doc?.refs ?? []
            for kind in ["sound", "depth", "pose", "edges", "control"] {
                let sub = NSMenu()
                for (i, r) in refs.enumerated()
                where kind == "sound" ? (r.kind == "audio"
                                         || r.kind == "video")
                                      : r.kind == "video" {
                    let label = pl.doc?.refLabel(i) ?? r.asset
                    sub.addItem(PlanMenuItem(label) {
                        let made = pl.edit(["op": "add_track",
                                            "group": "guides",
                                            "kind": kind,
                                            "asset": r.asset])
                        if !made.isEmpty { pl.selection = .guide(made) }
                    }.item)
                }
                let item = NSMenuItem(
                    title: Self.guideKindLabel(kind), action: nil,
                    keyEquivalent: "")
                if sub.items.isEmpty {
                    sub.addItem(withTitle: String(localized: "Put one in the reference row first"), action: nil, keyEquivalent: "")
                }
                item.submenu = sub
                m.addItem(item)
            }
        }
        m.popUp(positioning: nil, at: CGPoint(x: p.x + inset, y: p.y),
                  in: self)
    }

    override func menu(for e: NSEvent) -> NSMenu? {
        let p = local(e)
        guard let pl = planner else { return nil }
        if p.x < nameWidth, let r = row(at: p.y),
           case .subject(let id) = r.kind,
           let t = pl.doc?.subjects.first(where: { $0.id == id }) {
            let m = NSMenu()
            m.addItem(PlanMenuItem(String(localized: "Rename…")) { [weak self] in
                guard let name = self?.ask(String(localized: "Rename"),
                                           t.name) else { return }
                pl.edit(["op": "set_track", "track": id, "name": name])
            }.item)
            let env = PlanMenuItem(String(localized: "Environment")) {
                pl.edit(["op": "set_track", "track": id,
                         "kind": t.kind == "environment" ? "subject"
                                                         : "environment"])
            }.item
            env.state = t.kind == "environment" ? .on : .off
            m.addItem(env)
            m.addItem(.separator())
            m.addItem(PlanMenuItem(String(localized: "Remove Track")) {
                pl.edit(["op": "remove_track", "track": id])
            }.item)
            return m
        }
        if hit(p) == nil, p.x > nameWidth, row(at: p.y)?.kind == .pins {
            return pinMenu(frame: frame(at: p.x))
        }
        guard let (r, it) = hit(p) else { return nil }
        let m = NSMenu()
        let at = frame(at: p.x)
        switch r.kind {
        case .actions, .camera, .lighting, .subtitles, .sound:
            if r.kind == .actions,
               let b = pl.doc?.actions.first(where: { $0.id == it.id }) {
                for (title, shot) in [
                    (String(localized: "Start a New Shot"), "new"),
                    (String(localized: "Append to Last Shot"), "append"),
                ] {
                    let item = PlanMenuItem(title) {
                        pl.edit(["op": "set_block", "block": it.id,
                                 "shot": shot])
                    }.item
                    item.state = b.shot == shot ? .on : .off
                    m.addItem(item)
                }
                m.addItem(.separator())
            }
            m.addItem(PlanMenuItem(String(localized: "+ Time…")) {
                [weak self] in
                guard let f = self?.askFrames(String(localized: "Add time"))
                else { return }
                pl.edit(["op": "shift", "block": it.id, "frames": f])
            }.item)
            m.addItem(PlanMenuItem(String(localized: "− Time…")) {
                [weak self] in
                guard let f = self?.askFrames(String(localized: "Take time off"))
                else { return }
                pl.edit(["op": "shift", "block": it.id, "frames": -f])
            }.item)
            m.addItem(PlanMenuItem(r.kind == .actions
                                     ? String(localized: "Insert Action Before…")
                                     : String(localized: "Insert Before…")) {
                [weak self] in
                guard let f = self?.askFrames(String(localized: "Its length"))
                else { return }
                let made = pl.edit(["op": "insert_before", "block": it.id,
                                    "frames": f])
                if !made.isEmpty { pl.selection = .block(made) }
            }.item)
            m.addItem(.separator())
            m.addItem(PlanMenuItem(String(localized: "Split Here")) {
                _ = pl.edit(["op": "split_block", "block": it.id, "at": at])
            }.item)
            m.addItem(PlanMenuItem(String(localized: "Delete")) {
                pl.edit(["op": "remove_block", "block": it.id])
                pl.selection = nil
            }.item)
        case .subject:
            m.addItem(PlanMenuItem(String(localized: "Split Here")) {
                _ = pl.edit(["op": "split_block", "block": it.id, "at": at])
            }.item)
            m.addItem(PlanMenuItem(String(localized: "Delete")) {
                pl.edit(["op": "remove_block", "block": it.id])
                pl.selection = nil
            }.item)
        case .segments:
            guard let s = pl.doc?.segment(it.id),
                  let i = pl.doc?.segments.firstIndex(where: {
                      $0.id == it.id }) else { return nil }
            if i > 0 {
                let sub = NSMenu()
                let allowed = pl.methods(of: s)
                for method in ["", "reference", "latents", "through",
                               "cleaned"] {
                    let item = PlanMenuItem(PlannerModel.methodLabel(method)) {
                        pl.edit(["op": "set_segment", "segment": it.id,
                                 "continue": ["method": method,
                                              "seconds": s.seconds]])
                    }.item
                    item.state = s.method == method ? .on : .off
                    if !method.isEmpty && !allowed.contains(method) {
                        item.isEnabled = false
                        item.target = nil
                        item.action = nil
                    }
                    sub.addItem(item)
                }
                let c = NSMenuItem(
                    title: String(localized: "Continue the Segment Before"),
                    action: nil, keyEquivalent: "")
                c.submenu = sub
                m.addItem(c)
                m.addItem(.separator())
            }
            m.addItem(PlanMenuItem(String(localized: "Build Prompt")) {
                pl.buildPrompt(it.id)
            }.item)
            m.addItem(PlanMenuItem(String(localized: "Make")) {
                pl.generate(it.id)
            }.item)
            m.addItem(.separator())
            m.addItem(PlanMenuItem(String(localized: "Delete Segment")) {
                pl.edit(["op": "remove_segment", "segment": it.id])
                pl.selection = nil
            }.item)
        case .pins:
            m.addItem(PlanMenuItem(String(localized: "Unpin")) {
                pl.edit(["op": "remove_pin", "pin": it.id])
                pl.selection = nil
            }.item)
        case .guide:
            m.addItem(PlanMenuItem(String(localized: "Remove Guide")) {
                pl.edit(["op": "remove_track", "track": it.id])
                pl.selection = nil
            }.item)
        default:
            return nil
        }
        return m
    }

    /// A length asked for: frames, or seconds ("2 s", "48 frames").
    private func askFrames(_ title: String) -> Int? {
        guard let text = ask(title, "1 s",
                             note: String(localized: "Seconds (“2 s”) or frames (“48 frames”)"))
        else { return nil }
        guard let f = planner?.frames(text), f > 0 else {
            NSSound.beep()
            return nil
        }
        return f
    }

    private func ask(_ title: String, _ value: String,
                     note: String = "") -> String? {
        let a = NSAlert()
        a.messageText = title
        a.informativeText = note
        let f = NSTextField(frame: CGRect(x: 0, y: 0, width: 220, height: 24))
        f.stringValue = value
        a.accessoryView = f
        a.addButton(withTitle: String(localized: "OK"))
        a.addButton(withTitle: String(localized: "Cancel"))
        a.window.initialFirstResponder = f
        return a.runModal() == .alertFirstButtonReturn ? f.stringValue : nil
    }
}

/// A menu item running a closure (NSMenu's target / action).
final class PlanMenuItem: NSObject {
    let run: () -> Void
    let item: NSMenuItem
    init(_ title: String, _ run: @escaping () -> Void) {
        self.run = run
        item = NSMenuItem(title: title, action: nil, keyEquivalent: "")
        super.init()
        item.target = self
        item.action = #selector(go)
        item.representedObject = self
    }
    @objc func go() { run() }
}
