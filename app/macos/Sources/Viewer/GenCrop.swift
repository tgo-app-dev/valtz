import AppKit
import SwiftUI

/// The Gen stage's CROP (DESIGN §10a Gen): the one picture or clip on the
/// stage, a rectangle dragged on it -- drawn anew from outside it, moved
/// from inside, resized by its corners and edges -- held to a shape
/// (Freeform, the original's, 4:3, 3:2, 16:9) turned either way. The tick
/// makes what it holds a new picture or clip: its edited copy's canvas
/// cut to the rectangle (Canvas Size, anchored where the rectangle lies),
/// flattened -- into the Scratch Tray and onto the stage.

/// The shapes a crop is held to: none, the original's, or a long side
/// over a short one.
enum GenCropRatio: String, CaseIterable, Identifiable, Sendable {
    case free, original, fourThree, threeTwo, wide
    var id: String { rawValue }

    /// Long side over short, for a source of `size`; nil: free.
    func long(_ size: CGSize) -> Double? {
        switch self {
        case .free: nil
        case .original:
            max(size.width, size.height) / max(1, min(size.width,
                                                      size.height))
        case .fourThree: 4.0 / 3
        case .threeTwo: 3.0 / 2
        case .wide: 16.0 / 9
        }
    }

    /// Its label, turned as the crop is: "4:3", portrait "3:4".
    func label(_ o: Orientation) -> String {
        switch self {
        case .free: String(localized: "Freeform")
        case .original: String(localized: "Original")
        case .fourThree: AspectRatio.fourThree.label(o)
        case .threeTwo: AspectRatio.threeTwo.label(o)
        case .wide: AspectRatio.wide.label(o)
        }
    }

    /// As a hook names it (no colon: the task list splits on it).
    init?(hook: String) {
        switch hook {
        case "free": self = .free
        case "original": self = .original
        case "43": self = .fourThree
        case "32": self = .threeTwo
        case "169": self = .wide
        default: return nil
        }
    }
}

/// A crop being set: its rectangle in the source's own pixels (y down),
/// its shape and which way that is turned.
struct GenCrop: Equatable, Sendable {
    let asset: String
    /// The source's size in its own pixels.
    let pixels: CGSize
    /// A clip's: its sides even (its encoders halve the colour).
    let even: Bool
    var rect: CGRect
    var ratio: GenCropRatio = .free
    /// Landscape or portrait (a fixed shape's way; Freeform's, the
    /// rectangle's own).
    var orientation: Orientation

    /// Where a press lands: on a corner (which of them), an edge, inside
    /// (moved) or outside (drawn anew).
    enum Grip: Equatable, Sendable {
        case draw, move
        case corner(right: Bool, bottom: Bool)
        case edge(Edge)
    }

    init(asset: String, pixels: CGSize, even: Bool) {
        self.asset = asset
        self.pixels = pixels
        self.even = even
        rect = CGRect(origin: .zero, size: pixels)
        orientation = pixels.width >= pixels.height ? .landscape : .portrait
    }

    private var bounds: CGRect { CGRect(origin: .zero, size: pixels) }

    /// The least side, in pixels: a crop never collapses.
    var least: CGFloat { max(8, min(pixels.width, pixels.height) / 50) }

    /// Width over height while held to a shape; nil free.
    var aspect: Double? {
        guard let l = ratio.long(pixels) else { return nil }
        return orientation == .portrait ? 1 / l : l
    }

    /// A square source's Original: no way to turn it.
    var turnable: Bool {
        ratio != .original || abs(pixels.width - pixels.height) > 0.5
    }

    /// The way it is shown turned: a fixed shape's, else the
    /// rectangle's own.
    var shownOrientation: Orientation {
        aspect != nil ? orientation
            : rect.width >= rect.height ? .landscape : .portrait
    }

    /// What the tick makes, in whole pixels inside the source -- a clip's
    /// sides even.
    var output: CGRect {
        var x = (rect.minX).rounded(), y = (rect.minY).rounded()
        var w = (rect.width).rounded(), h = (rect.height).rounded()
        x = min(max(0, x), pixels.width - 1)
        y = min(max(0, y), pixels.height - 1)
        w = min(max(1, w), pixels.width - x)
        h = min(max(1, h), pixels.height - y)
        if even {
            w = max(2, w - w.truncatingRemainder(dividingBy: 2))
            h = max(2, h - h.truncatingRemainder(dividingBy: 2))
        }
        return CGRect(x: x, y: y, width: w, height: h)
    }

    /// The whole source: nothing to cut.
    var isWhole: Bool {
        let o = output
        return o.minX == 0 && o.minY == 0 && o.width >= pixels.width - 1
            && o.height >= pixels.height - 1
    }

    // MARK: Shapes chosen

    mutating func choose(_ r: GenCropRatio) {
        ratio = r
        if r == .original {
            orientation = pixels.width >= pixels.height
                ? .landscape : .portrait
        } else if r != .free {
            orientation = rect.width >= rect.height ? .landscape : .portrait
        }
        if let a = aspect { rect = fitted(a, about: mid(rect)) }
    }

    /// Turned: a fixed shape the other way, fitted about where it was;
    /// Freeform's rectangle its sides swapped about its middle.
    mutating func turn(_ o: Orientation) {
        guard o != .square, turnable else { return }
        if aspect != nil {
            orientation = o
            if let a = aspect { rect = fitted(a, about: mid(rect)) }
            return
        }
        guard o != shownOrientation else { return }
        var w = rect.height, h = rect.width
        let k = min(1, pixels.width / w, pixels.height / h)
        w *= k
        h *= k
        rect = placed(CGRect(x: rect.midX - w / 2, y: rect.midY - h / 2,
                             width: w, height: h))
    }

    /// Fit: the largest rectangle of the shape, as it is turned, centred
    /// on the source -- Freeform's the whole of it.
    mutating func fit() {
        let c = CGPoint(x: pixels.width / 2, y: pixels.height / 2)
        rect = aspect.map { fitted($0, about: c) } ?? bounds
    }

    /// The largest rectangle of `a` (width over height) in the source,
    /// about `c` as far as it lies inside.
    func fitted(_ a: Double, about c: CGPoint) -> CGRect {
        let w = min(pixels.width, pixels.height * a)
        let h = w / a
        return placed(CGRect(x: c.x - w / 2, y: c.y - h / 2,
                             width: w, height: h))
    }

    /// Moved -- never resized -- to lie inside the source.
    private func placed(_ r: CGRect) -> CGRect {
        var r = r
        r.origin.x = min(max(0, r.minX), pixels.width - r.width)
        r.origin.y = min(max(0, r.minY), pixels.height - r.height)
        return r
    }

    private func mid(_ r: CGRect) -> CGPoint { CGPoint(x: r.midX, y: r.midY) }

    private func inside(_ p: CGPoint) -> CGPoint {
        CGPoint(x: min(max(0, p.x), pixels.width),
                y: min(max(0, p.y), pixels.height))
    }

    // MARK: Drags

    /// What a press at `p` takes, `tol` pixels round an edge.
    func grip(at p: CGPoint, tolerance tol: CGFloat) -> Grip {
        let r = rect
        let nearL = abs(p.x - r.minX) <= tol, nearR = abs(p.x - r.maxX) <= tol
        let nearT = abs(p.y - r.minY) <= tol, nearB = abs(p.y - r.maxY) <= tol
        let alongX = p.x >= r.minX - tol && p.x <= r.maxX + tol
        let alongY = p.y >= r.minY - tol && p.y <= r.maxY + tol
        if (nearL || nearR), (nearT || nearB) {
            // Closest corner when the rectangle is small.
            let right = abs(p.x - r.maxX) < abs(p.x - r.minX)
            let bottom = abs(p.y - r.maxY) < abs(p.y - r.minY)
            return .corner(right: right, bottom: bottom)
        }
        if nearL, alongY { return .edge(.leading) }
        if nearR, alongY { return .edge(.trailing) }
        if nearT, alongX { return .edge(.top) }
        if nearB, alongX { return .edge(.bottom) }
        if r.contains(p) { return .move }
        return .draw
    }

    /// The rectangle `start` dragged by `grip` from `from` to `to`.
    mutating func drag(_ grip: Grip, start: CGRect, from: CGPoint,
                       to: CGPoint) {
        switch grip {
        case .move:
            rect = placed(start.offsetBy(dx: to.x - from.x,
                                         dy: to.y - from.y))
        case .draw:
            rect = spanned(from: inside(from), to: inside(to))
        case .corner(let right, let bottom):
            let anchor = CGPoint(x: right ? start.minX : start.maxX,
                                 y: bottom ? start.minY : start.maxY)
            // The pointer's offset from the corner it took kept.
            let corner = CGPoint(x: right ? start.maxX : start.minX,
                                 y: bottom ? start.maxY : start.minY)
            rect = spanned(from: anchor, to: inside(CGPoint(
                x: to.x + corner.x - from.x, y: to.y + corner.y - from.y)))
        case .edge(let e):
            rect = edged(e, start: start,
                         at: e == .leading || e == .trailing
                             ? to.x + ((e == .leading ? start.minX
                                                      : start.maxX) - from.x)
                             : to.y + ((e == .top ? start.minY
                                                  : start.maxY) - from.y))
        }
    }

    /// A drag let go: one too small for a crop goes back.
    mutating func settle(start: CGRect) {
        if rect.width < least || rect.height < least { rect = start }
    }

    /// From an anchor to a point, held to the shape and the source.
    private func spanned(from a: CGPoint, to p: CGPoint) -> CGRect {
        let dx = p.x - a.x, dy = p.y - a.y
        guard let asp = aspect else {
            return CGRect(x: min(a.x, p.x), y: min(a.y, p.y),
                          width: abs(dx), height: abs(dy))
        }
        let sx: CGFloat = dx >= 0 ? 1 : -1, sy: CGFloat = dy >= 0 ? 1 : -1
        var w = max(abs(dx), abs(dy) * asp)
        var h = w / asp
        let roomW = sx > 0 ? pixels.width - a.x : a.x
        let roomH = sy > 0 ? pixels.height - a.y : a.y
        if w > 0, h > 0 {
            let k = min(1, roomW / w, roomH / h)
            w *= k
            h *= k
        }
        return CGRect(x: sx > 0 ? a.x : a.x - w, y: sy > 0 ? a.y : a.y - h,
                      width: w, height: h)
    }

    /// An edge taken to `v` (an x for a side, a y for the top or bottom):
    /// held to the shape about the rectangle's middle the other way.
    private func edged(_ e: Edge, start s: CGRect, at v: CGFloat) -> CGRect {
        let across = e == .leading || e == .trailing
        let lo = across ? (e == .leading ? 0 : s.minX)
                        : (e == .top ? 0 : s.minY)
        let hi = across ? (e == .leading ? s.maxX : pixels.width)
                        : (e == .top ? s.maxY : pixels.height)
        let at = min(max(lo, v), hi)
        var r = s
        if across {
            if e == .leading { r = CGRect(x: at, y: s.minY,
                                          width: s.maxX - at,
                                          height: s.height) }
            else { r.size.width = at - s.minX }
        } else {
            if e == .top { r = CGRect(x: s.minX, y: at, width: s.width,
                                      height: s.maxY - at) }
            else { r.size.height = at - s.minY }
        }
        guard let asp = aspect else { return r }
        if across {
            let room = 2 * min(s.midY, pixels.height - s.midY)
            var h = r.width / asp
            if h > room {
                h = room
                let w = h * asp
                if e == .leading { r.origin.x = r.maxX - w }
                r.size.width = w
            }
            r.origin.y = s.midY - h / 2
            r.size.height = h
        } else {
            let room = 2 * min(s.midX, pixels.width - s.midX)
            var w = r.height * asp
            if w > room {
                w = room
                let h = w / asp
                if e == .top { r.origin.y = r.maxY - h }
                r.size.height = h
            }
            r.origin.x = s.midX - w / 2
            r.size.width = w
        }
        return r
    }
}

// MARK: - The model's side

extension AppModel {
    /// The crop being set, while its picture or clip is still the stage's
    /// one item.
    var genCropShown: GenCrop? {
        guard let c = genCrop, genToolAsset?.id == c.asset else { return nil }
        return c
    }

    /// The one picture or clip on the stage can be cropped.
    var genCanCrop: Bool {
        guard let a = genToolAsset, !a.isComposition,
              a.kind == "image" || a.kind == "video" else { return false }
        return genZoomPixels != nil
    }

    func beginGenCrop() {
        guard genCanCrop, let a = genToolAsset, let px = genZoomPixels else {
            return
        }
        genResolveOpen = false
        genGuideOpen = false
        genTrim = nil
        withAnimation(Self.motion) {
            genCrop = GenCrop(asset: a.id, pixels: px,
                              even: a.kind == "video")
        }
    }

    func endGenCrop() {
        guard genCrop != nil else { return }
        withAnimation(Self.motion) { genCrop = nil }
    }

    func setGenCropRatio(_ r: GenCropRatio) {
        guard genCropShown != nil else { return }
        withAnimation(.smooth(duration: 0.2)) { genCrop?.choose(r) }
    }

    func fitGenCrop() {
        guard genCropShown != nil else { return }
        withAnimation(.smooth(duration: 0.2)) { genCrop?.fit() }
    }

    func turnGenCrop(_ o: Orientation) {
        guard genCropShown != nil else { return }
        withAnimation(.smooth(duration: 0.2)) { genCrop?.turn(o) }
    }

    /// The tick: what the rectangle holds made a picture or clip of its
    /// own -- the source's edited copy (a scratch composition) on a
    /// canvas the rectangle's size, anchored where it lies, flattened --
    /// into the Scratch Tray and onto the stage, after what is there.
    func genCommitCrop() {
        guard let c = genCropShown, !genCropBusy,
              let a = asset(id: c.asset), let core, let projectId else {
            return
        }
        if c.isWhole {
            flash(String(localized: "Nothing is cut off: the crop holds the whole picture."),
                  level: .info)
            return
        }
        let o = c.output
        let w = Int(o.width), h = Int(o.height)
        // Canvas Size's anchor: the old frame's left at -x on the new
        // one (core media::resize_canvas).
        let ax = c.pixels.width - o.width > 0
            ? o.minX / (c.pixels.width - o.width) : 0.5
        let ay = c.pixels.height - o.height > 0
            ? o.minY / (c.pixels.height - o.height) : 0.5
        let name = String(localized: "\(a.name), cropped")
        let source = a.id
        genCropBusy = true
        genLog.info("crop \(w)x\(h) at \(Int(o.minX)),\(Int(o.minY))")
        Task { @MainActor [weak self] in
            let r = await Task.detached { () -> CoreReply in
                let m = core.assetOp(project: projectId, "modify",
                                     ["asset": source, "name": name])
                guard m.ok, let copy = m["asset"] as? String else { return m }
                _ = core.assetOp(project: projectId, "mark-scratch",
                                 ["asset": copy])
                let s = core.setCanvas(project: projectId, asset: copy,
                                       width: w, height: h,
                                       anchorX: ax, anchorY: ay)
                guard s.ok else { return s }
                return core.assetOp(project: projectId, "flatten",
                                    ["asset": copy, "name": name])
            }.value
            guard let self else { return }
            self.genCropBusy = false
            guard r.ok, let made = r["asset"] as? String else {
                self.flash(r.message, level: .error)
                self.reloadAssets()
                return
            }
            self.endGenCrop()
            self.putInTray([made], toStage: true)
        }
    }

    /// A hook's drag, in the source's pixels: as the pointer's.
    func dragGenCrop(from p0: CGPoint, to p1: CGPoint) {
        guard let c = genCropShown else { return }
        let perPixel = max(0.0001, (genZoom ?? genFitZoom) / genBacking)
        let g = c.grip(at: p0, tolerance: GenCropOverlay.reach / perPixel)
        genCrop?.drag(g, start: c.rect, from: p0, to: p1)
        genCrop?.settle(start: c.rect)
    }
}

// MARK: - On the stage

/// The crop's rectangle over the picture or clip: outside it dimmed, its
/// thirds, its corners; the pointer's grip shown by the cursor.
struct GenCropOverlay: View {
    @Bindable var model: AppModel
    let crop: GenCrop

    /// Points round an edge or corner a press takes it from.
    static let reach: CGFloat = 10

    @State private var press: (grip: GenCrop.Grip, from: CGPoint,
                               start: CGRect)?
    @State private var hover: GenCrop.Grip = .draw

    var body: some View {
        GeometryReader { g in
            let s = g.size.width / max(1, crop.pixels.width)
            let r = CGRect(x: crop.rect.minX * s, y: crop.rect.minY * s,
                           width: crop.rect.width * s,
                           height: crop.rect.height * s)
            ZStack(alignment: .topLeading) {
                Path { p in
                    p.addRect(CGRect(origin: .zero, size: g.size))
                    p.addRect(r)
                }
                .fill(Color.black.opacity(0.55),
                      style: FillStyle(eoFill: true))
                Path { p in
                    for i in 1...2 {
                        let x = r.minX + r.width * CGFloat(i) / 3
                        let y = r.minY + r.height * CGFloat(i) / 3
                        p.move(to: CGPoint(x: x, y: r.minY))
                        p.addLine(to: CGPoint(x: x, y: r.maxY))
                        p.move(to: CGPoint(x: r.minX, y: y))
                        p.addLine(to: CGPoint(x: r.maxX, y: y))
                    }
                }
                .stroke(Color.white.opacity(press == nil ? 0.35 : 0.7),
                        lineWidth: 0.75)
                Rectangle().path(in: r)
                    .stroke(Color.white, lineWidth: 1.5)
                corners(r)
                    .stroke(Color.white, style: StrokeStyle(
                        lineWidth: 4, lineCap: .square))
                    .shadow(color: .black.opacity(0.4), radius: 2)
            }
            .frame(width: g.size.width, height: g.size.height)
            .clipShape(RoundedRectangle(
                cornerRadius: model.stageCornerRadius, style: .continuous))
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 1)
                .onChanged { v in
                    let p0 = pixel(v.startLocation, s)
                    if press == nil {
                        press = (crop.grip(at: p0, tolerance: Self.reach / s),
                                 p0, crop.rect)
                    }
                    guard let press else { return }
                    model.genCrop?.drag(press.grip, start: press.start,
                                        from: press.from,
                                        to: pixel(v.location, s))
                }
                .onEnded { _ in
                    if let press { model.genCrop?.settle(start: press.start) }
                    press = nil
                })
            .onContinuousHover { phase in
                if case .active(let p) = phase, press == nil {
                    hover = crop.grip(at: pixel(p, s),
                                      tolerance: Self.reach / s)
                }
            }
            .pointerStyle(cursor)
        }
    }

    private func pixel(_ p: CGPoint, _ s: CGFloat) -> CGPoint {
        CGPoint(x: p.x / s, y: p.y / s)
    }

    private var cursor: PointerStyle {
        switch press?.grip ?? hover {
        case .draw: .rectSelection
        case .move: press == nil ? .grabIdle : .grabActive
        case .corner(let right, let bottom):
            .frameResize(position: right
                ? (bottom ? .bottomTrailing : .topTrailing)
                : (bottom ? .bottomLeading : .topLeading))
        case .edge(let e):
            .frameResize(position: e == .leading ? .leading
                         : e == .trailing ? .trailing
                         : e == .top ? .top : .bottom)
        }
    }

    /// Its four corners' L marks, 18 points a side at most.
    private func corners(_ r: CGRect) -> Path {
        let l = min(18, r.width / 3, r.height / 3)
        return Path { p in
            for (x, y, dx, dy) in [(r.minX, r.minY, l, l),
                                   (r.maxX, r.minY, -l, l),
                                   (r.minX, r.maxY, l, -l),
                                   (r.maxX, r.maxY, -l, -l)] {
                p.move(to: CGPoint(x: x + dx, y: y))
                p.addLine(to: CGPoint(x: x, y: y))
                p.addLine(to: CGPoint(x: x, y: y + dy))
            }
        }
    }
}

// MARK: - Its tool row

/// The crop's row under the stage, in the one item's tools' place: the
/// size it makes, its orientation, its shape; the tick to make it, the
/// (x) to leave it.
struct GenCropTools: View {
    @Bindable var model: AppModel
    let crop: GenCrop

    var body: some View {
        let o = crop.output
        let way = crop.shownOrientation
        HStack(spacing: 10) {
            Text(verbatim: "\(Int(o.width)) × \(Int(o.height))")
                .font(.system(size: 13).monospacedDigit())
                .foregroundStyle(.secondary)
                .padding(.horizontal, 10)
                .frame(minWidth: 96)
                .titleBarCapsule()
                .help("The size it is cut to, in pixels")
            HStack(spacing: 2) {
                ForEach([Orientation.landscape, .portrait]) { w in
                    TitleBarButton(symbol: "", title: LocalizedStringKey(
                                       w.label),
                                   help: w == .landscape
                                       ? "Wider than tall"
                                       : "Taller than wide",
                                   on: way == w,
                                   glyph: AnyView(Image(nsImage: w.glyph))) {
                        model.turnGenCrop(w)
                    }
                    .disabled(!crop.turnable || model.genCropBusy)
                }
            }
            .titleBarCapsule()
            HStack(spacing: 2) {
                ForEach(GenCropRatio.allCases) { r in
                    CropRatioButton(title: r.label(way),
                                    on: crop.ratio == r) {
                        model.setGenCropRatio(r)
                    }
                    .disabled(model.genCropBusy)
                }
            }
            .titleBarCapsule()
            TitleBarButton(symbol: "arrow.up.left.and.arrow.down.right",
                           title: "Fit",
                           help: "The largest rectangle of the shape, as it is turned, in the middle",
                           labeled: true) {
                model.fitGenCrop()
            }
            .disabled(model.genCropBusy)
            .titleBarCapsule()
            HStack(spacing: 2) {
                if model.genCropBusy {
                    ProgressView().controlSize(.small)
                        .frame(width: 28, height: 28)
                } else {
                    TitleBarButton(symbol: "checkmark", title: "Crop",
                                   help: "Crop: what the rectangle holds, a new one into the Scratch Tray and onto the stage") {
                        model.genCommitCrop()
                    }
                }
                TitleBarButton(symbol: "xmark", title: "Cancel",
                               help: "Leave the crop, nothing cut") {
                    model.endGenCrop()
                }
                .disabled(model.genCropBusy)
            }
            .titleBarCapsule()
        }
        .fixedSize()
    }
}

/// A shape's segment of the crop's row: its words, lit while chosen.
private struct CropRatioButton: View {
    let title: String
    let on: Bool
    let action: () -> Void
    @State private var hovering = false
    @Environment(\.isEnabled) private var enabled

    var body: some View {
        Button(action: action) {
            Text(verbatim: title)
                .font(.system(size: 13))
                .lineLimit(1)
                .fixedSize()
                .padding(.horizontal, 9)
                .frame(height: 28)
                .background {
                    Capsule().fill(Color.primary.opacity(
                        on ? 0.14 : hovering && enabled ? 0.06 : 0))
                }
                .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        .foregroundStyle(enabled ? .primary : .tertiary)
        .accessibilityAddTraits(on ? .isSelected : [])
        .onHover { hovering = $0 }
        .animation(.smooth(duration: 0.15), value: on)
    }
}
