import SwiftUI

/// A segment's ATTENTION MAP in its settings (DESIGN §4aa, core
/// assist/attention-map.h; vpipe's minimax-h3-video-attention/1): the
/// segment made in ONE pass as CHUNKS continued one from another -- a
/// pseudo multi-segment, one prompt, one take -- each pair of neighbours
/// sharing a GUIDE both ways, the first chunk's OPENING read by every later
/// one, and pinned pictures attended by all or by their own chunk.
///
/// The preset's controls make the map (the core's `attention_preset`);
/// the STRIP shows its groups along the segment, their starts dragged; the
/// MAP's cells say which group attends which, clicked to change.
struct PlanAttentionSection: View {
    let planner: PlannerModel
    let segment: PlanSegment
    /// The engine and the model the segment runs make a map.
    let available: Bool
    let why: String

    private var a: PlanAttention? { segment.attention }
    private var frames: Int { segment.end - segment.start }

    /// The shots that begin inside it: where "At Shots" cuts.
    private var shotsInside: Int {
        (planner.doc?.shots ?? []).filter {
            $0.start > segment.start && $0.start < segment.end
        }.count
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 8) {
                Text("Attention")
                    .foregroundStyle(.secondary)
                PlanCapsules(
                    items: [("dense", String(localized: "Dense"), true),
                            ("chunks", String(localized: "Chunks"),
                             available)],
                    selection: a == nil ? "dense" : "chunks") { v in
                    if v == "dense" {
                        planner.edit(["op": "set_segment",
                                      "segment": segment.id,
                                      "attention": NSNull()])
                    } else {
                        preset(chunks: 3, by: "equal", guide: 24,
                               opening: 0, follow: false)
                    }
                }
                .help(available
                      ? String(localized: "Dense: every frame attends every frame. Chunks: the segment made in one pass as chunks continued one from another -- one prompt, one take, the attention's cost about halved for a long clip")
                      : why)
            }
            if let a {
                presetRows(a)
                AttentionStrip(attention: a, frames: frames,
                               fps: planner.doc?.fps ?? 24) { i, start in
                    var e = a
                    e.groups[i].start = start
                    e.edited = true
                    set(e)
                }
                .frame(width: PlanSegmentConfig.columnWidth - 20)
                AttentionGrid(attention: a) { r, c in
                    var e = a
                    e.map[r][c].toggle()
                    e.edited = true
                    set(e)
                }
                if a.edited {
                    HStack(spacing: 6) {
                        Text("Edited by hand")
                            .font(.callout)
                            .foregroundStyle(.secondary)
                        Button("Reset") {
                            preset(chunks: a.chunks, by: a.by,
                                   guide: a.guide, opening: a.opening,
                                   follow: a.pinsFollow)
                        }
                        .help("The map as its preset makes it")
                    }
                }
            }
        }
    }

    @ViewBuilder
    private func presetRows(_ a: PlanAttention) -> some View {
        let fps = planner.doc?.fps ?? 24
        Grid(alignment: .leading, horizontalSpacing: 10,
             verticalSpacing: 8) {
            GridRow {
                label("Chunks")
                HStack(spacing: 8) {
                    PlanCapsules(
                        items: [("equal", String(localized: "Equal"), true),
                                ("shots", String(localized: "At Shots"),
                                 shotsInside > 0)],
                        selection: a.by) { by in
                        preset(chunks: a.chunks, by: by, guide: a.guide,
                               opening: a.opening, follow: a.pinsFollow)
                    }
                    .help(shotsInside > 0
                          ? String(localized: "Equal: near-equal chunks. At Shots: a chunk wherever one of the plan's shots begins")
                          : String(localized: "No shot begins inside this segment"))
                    if a.by == "equal" {
                        Stepper(value: Binding(
                            get: { a.chunks },
                            set: { preset(chunks: $0, by: "equal",
                                          guide: a.guide, opening: a.opening,
                                          follow: a.pinsFollow) }),
                                in: 2...8) {
                            Text(verbatim: String(a.chunks))
                                .monospacedDigit()
                        }
                        .fixedSize()
                    }
                }
            }
            GridRow {
                label("Shared")
                framesStepper(a.guide, fps: fps, range: 0...96) {
                    preset(chunks: a.chunks, by: a.by, guide: $0,
                           opening: a.opening, follow: a.pinsFollow)
                }
                .help("The frames two neighbouring chunks share, both ways: the next chunk attends the last of these of the one before, and they attend it back. About a second carries the story across; none, and each chunk is a cut of its own")
            }
            GridRow {
                label("Opening")
                framesStepper(a.opening, fps: fps, range: 0...96) {
                    preset(chunks: a.chunks, by: a.by, guide: a.guide,
                           opening: $0, follow: a.pinsFollow)
                }
                .help("The first chunk's opening frames, read by every later chunk as a reference to the scene and its look -- outside the frames a guide carries. 0: none")
            }
            GridRow {
                label("Pins")
                PlanCapsules(
                    items: [("all", String(localized: "All Chunks"), true),
                            ("chunk", String(localized: "Their Chunk"),
                             true)],
                    selection: a.pinsFollow ? "chunk" : "all") { v in
                    var e = a
                    e.pinsFollow = v == "chunk"
                    set(e)
                }
                .help("A pinned picture attended by every chunk -- the clip may take its look from its first frame -- or only by the chunk its frame lies in, as a chunk made on its own would see it (a little slower)")
            }
        }
        .fixedSize()
    }

    private func framesStepper(_ v: Int, fps: Double,
                               range: ClosedRange<Int>,
                               set: @escaping (Int) -> Void) -> some View {
        Stepper(value: Binding(get: { v }, set: set), in: range, step: 4) {
            Text(verbatim: "\(v) " + String(localized: "frames")
                 + String(format: " · %.1f s", Double(v) / max(1, fps)))
                .monospacedDigit()
        }
        .fixedSize()
    }

    private func label(_ t: LocalizedStringKey) -> some View {
        Text(t).foregroundStyle(.secondary).fixedSize()
            .gridColumnAlignment(.trailing)
    }

    private func preset(chunks: Int, by: String, guide: Int, opening: Int,
                        follow: Bool) {
        planner.edit(["op": "attention_preset", "segment": segment.id,
                      "chunks": chunks, "by": by, "guide": guide,
                      "opening": opening,
                      "pins": follow ? "chunk" : "all"])
    }

    private func set(_ e: PlanAttention) {
        planner.edit(["op": "set_segment", "segment": segment.id,
                      "attention": e.json])
    }
}

/// A group's colour: the chunks in turn, a guide between its two, the
/// opening grey.
private func groupColor(_ a: PlanAttention, _ i: Int) -> Color {
    let palette: [Color] = [.blue, .orange, .green, .purple, .pink, .teal,
                            .indigo, .brown]
    let g = a.groups[i]
    switch g.kind {
    case "reference": return .gray
    case "guide":
        return palette[(g.chunk - 1) % palette.count].opacity(0.55)
    default: return palette[max(0, g.chunk - 1) % palette.count]
    }
}

/// The groups along the segment, as wide as the column: each its colour
/// and name, the guides hatched by their lighter colour; a group's start
/// dragged moves the edge between it and the one before.
struct AttentionStrip: View {
    let attention: PlanAttention
    let frames: Int
    let fps: Double
    let move: (Int, Int) -> Void
    @State private var drag: (index: Int, start: Int)?

    var body: some View {
        GeometryReader { geo in
            let w = geo.size.width
            let per = w / CGFloat(max(1, frames))
            ZStack(alignment: .topLeading) {
                ForEach(Array(attention.groups.indices), id: \.self) { i in
                    let s = start(i)
                    let e = i + 1 < attention.groups.count ? start(i + 1)
                                                           : frames
                    Rectangle()
                        .fill(groupColor(attention, i))
                        .overlay {
                            Text(verbatim: attention.label(i))
                                .font(.system(size: 9, weight: .semibold))
                                .foregroundStyle(.white)
                                .lineLimit(1)
                                .opacity(CGFloat(e - s) * per > 22 ? 1 : 0)
                        }
                        .frame(width: max(1, CGFloat(e - s) * per),
                               height: 18)
                        .offset(x: CGFloat(s) * per)
                        .help(Text(verbatim: help(i, s, e)))
                }
                // The edges: a grip each, dragged.
                ForEach(Array(attention.groups.indices.dropFirst()),
                        id: \.self) { i in
                    Rectangle()
                        .fill(Color.primary.opacity(0.001))
                        .frame(width: 9, height: 24)
                        .overlay(Rectangle().fill(Color.primary)
                                    .frame(width: 2, height: 24))
                        .offset(x: CGFloat(start(i)) * per - 4.5, y: -3)
                        .gesture(DragGesture(minimumDistance: 1)
                            .onChanged { g in
                                let f = Int((g.location.x / per).rounded())
                                drag = (i, clamp(i, f))
                            }
                            .onEnded { _ in
                                if let d = drag { move(d.index, d.start) }
                                drag = nil
                            })
                        .onHover { inside in
                            if inside {
                                NSCursor.resizeLeftRight.push()
                            } else {
                                NSCursor.pop()
                            }
                        }
                }
            }
            // Its size the strip's: offsets lay nothing out, so the stack
            // was its first group's width, and the clip cut the rest.
            .frame(width: w, height: 18, alignment: .topLeading)
            .clipShape(RoundedRectangle(cornerRadius: 4))
        }
        .frame(height: 18)
        .accessibilityLabel(Text("The segment's chunks"))
    }

    private func start(_ i: Int) -> Int {
        if let d = drag, d.index == i { return d.start }
        return attention.groups[i].start
    }

    /// Between its neighbours, a frame from each.
    private func clamp(_ i: Int, _ f: Int) -> Int {
        let lo = attention.groups[i - 1].start + 1
        let hi = i + 1 < attention.groups.count
            ? attention.groups[i + 1].start - 1 : frames - 1
        return min(max(f, lo), hi)
    }

    private func help(_ i: Int, _ s: Int, _ e: Int) -> String {
        let span = String(format: "%.2f–%.2f s", Double(s) / max(1, fps),
                          Double(e) / max(1, fps))
        let g = attention.groups[i]
        switch g.kind {
        case "reference":
            return String(localized: "The opening, read by every chunk: \(span)")
        case "guide":
            return String(localized: "Shared by chunks \(g.chunk) and \(g.chunk + 1), both ways: \(span)")
        default:
            return String(localized: "Chunk \(g.chunk): \(span)")
        }
    }
}

/// The MAP: a row a group, its cells the groups it attends -- lit where it
/// does; a click turns one on or off. A group always attends itself (the
/// diagonal, fixed).
struct AttentionGrid: View {
    let attention: PlanAttention
    let toggle: (Int, Int) -> Void

    private let cell: CGFloat = 18

    var body: some View {
        let n = attention.groups.count
        VStack(alignment: .leading, spacing: 2) {
            HStack(spacing: 2) {
                Text("Attends →")
                    .font(.system(size: 9))
                    .foregroundStyle(.secondary)
                    .frame(width: 52, alignment: .trailing)
                ForEach(0..<n, id: \.self) { c in
                    Text(verbatim: attention.label(c))
                        .font(.system(size: 9, weight: .semibold))
                        .foregroundStyle(groupColor(attention, c))
                        .frame(width: cell)
                }
            }
            ForEach(0..<n, id: \.self) { r in
                HStack(spacing: 2) {
                    Text(verbatim: attention.label(r))
                        .font(.system(size: 9, weight: .semibold))
                        .foregroundStyle(groupColor(attention, r))
                        .frame(width: 52, alignment: .trailing)
                    ForEach(0..<n, id: \.self) { c in
                        let on = r < attention.map.count
                            && c < attention.map[r].count
                            && attention.map[r][c]
                        Button { toggle(r, c) } label: {
                            RoundedRectangle(cornerRadius: 3)
                                .fill(on ? Color.valtzAccent
                                             .opacity(r == c ? 0.6 : 1)
                                         : Color.primary.opacity(0.08))
                                .overlay(RoundedRectangle(cornerRadius: 3)
                                    .strokeBorder(Color.primary
                                        .opacity(0.12)))
                                .frame(width: cell, height: cell)
                        }
                        .buttonStyle(.plain)
                        // Fixed, not greyed: a disabled button is drawn
                        // faded whole, and read as off.
                        .allowsHitTesting(r != c)
                        .help(Text(verbatim: attention.label(r)
                                   + (on ? " → " : " ↛ ")
                                   + attention.label(c)))
                    }
                }
            }
        }
        .accessibilityLabel(Text("Which chunk attends which"))
    }
}
