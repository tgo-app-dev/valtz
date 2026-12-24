import AppKit
import MetalKit
import SwiftUI
import simd

/// The 3-D VIEWPORT (DESIGN §6c): a 3-D composition on the stage, the
/// stage's whole room (a scene has no frame of its own). Blender's view
/// controls down its right edge, top aligned -- the axis gizmo (dragged
/// to turn the view, an axis clicked to look along it), zoom and move
/// (dragged), the scene's camera, perspective / orthographic -- and the
/// shading (wireframe, clay, rendered); under it, a scene that moves its
/// transport and scrubber, and Grab View.
struct SceneStage: View {
    @Bindable var model: AppModel
    /// Room kept clear at the top (Gen's buttons over its stage).
    var topClear: CGFloat = 0
    /// Its transport and Grab View under it -- Gen lays them in its own
    /// row under the stage, as a clip's, so the item's edge band (a drag
    /// into the prompt) rims the viewport alone.
    var transport = true

    private var s: SceneViewState { model.scene3D }

    var body: some View {
        VStack(spacing: 10) {
            ZStack(alignment: .topTrailing) {
                SceneMetalView(model: model)
                    .clipShape(RoundedRectangle(
                        cornerRadius: model.stageCornerRadius,
                        style: .continuous))
                    .overlay {
                        SceneHandles(state: s)
                            .allowsHitTesting(false)
                    }
                    .overlay {
                        if s.throughCamera {
                            CameraPassepartout(state: s)
                                .allowsHitTesting(false)
                        }
                    }
                SceneViewControls(state: s)
                    .padding(.top, 10 + topClear)
                    .padding(.trailing, 10)
                if let p = s.problem {
                    Text(verbatim: p)
                        .font(.caption)
                        .padding(8)
                        .background(.regularMaterial, in: Capsule())
                        .frame(maxWidth: .infinity, maxHeight: .infinity,
                               alignment: .bottomLeading)
                        .padding(12)
                }
                if s.plan.objects.isEmpty {
                    Text("An empty scene: insert objects from the 3-D toolbar, or drag meshes and Gaussians in.")
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .padding(14)
                        .background(.regularMaterial,
                                    in: RoundedRectangle(cornerRadius: 10))
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                }
            }
            .shadow(color: .black.opacity(0.22), radius: 24, y: 12)
            if transport {
                SceneTransport(model: model)
            }
        }
    }
}

/// The view controls (Blender's column): the gizmo, then zoom, move,
/// camera and projection in one capsule, then the shading.
struct SceneViewControls: View {
    @Bindable var state: SceneViewState
    @State private var dragFrom: SceneViewCamera?

    var body: some View {
        VStack(spacing: 10) {
            AxisGizmo(state: state)
                .frame(width: 86, height: 86)
            VStack(spacing: 2) {
                dragButton("plus.magnifyingglass",
                           help: String(localized: "Zoom: drag up or down")) {
                    t in
                    guard let f = dragFrom else { return }
                    state.throughCamera = false
                    state.camera.distance = max(
                        0.05, f.distance * exp(Double(t.height) / 150))
                }
                dragButton("hand.raised",
                           help: String(localized: "Move the view: drag")) {
                    t in
                    guard let f = dragFrom else { return }
                    state.throughCamera = false
                    let r = f.rotation
                    let k = f.distance / 400
                    state.camera.target = f.target
                        - r.transpose[0] * Double(t.width) * k
                        + r.transpose[1] * Double(t.height) * k
                }
                toggleButton("video", on: state.throughCamera,
                             help: state.sceneCamera == nil
                                 ? String(localized: "No camera in the scene")
                                 : String(localized: "View through the scene's camera"))
                {
                    state.throughCamera.toggle()
                }
                .disabled(state.sceneCamera == nil)
                toggleButton("square.2.layers.3d", on: state.overlays,
                             help: state.overlays
                                 ? String(localized: "Overlays shown -- the grid and axes, cameras, lights, the selection's outline: click to hide them")
                                 : String(localized: "Overlays hidden: the scene alone, as it is drawn. Click to show the grid and axes, cameras, lights and the selection's outline"))
                {
                    state.overlays.toggle()
                }
                toggleButton(state.camera.ortho ? "square.grid.3x3"
                                 : "perspective",
                             on: state.camera.ortho,
                             help: state.camera.ortho
                                 ? String(localized: "Orthographic: click for perspective")
                                 : String(localized: "Perspective: click for orthographic"))
                {
                    state.throughCamera = false
                    state.camera.ortho.toggle()
                }
            }
            .padding(.vertical, 6)
            .padding(.horizontal, 4)
            .background(.ultraThinMaterial, in: Capsule())
            VStack(spacing: 2) {
                ForEach(SceneRenderer.Shading.allCases, id: \.self) { m in
                    toggleButton(shadingSymbol(m), on: state.shading == m,
                                 help: shadingName(m)) {
                        state.shading = m
                    }
                }
            }
            .padding(.vertical, 6)
            .padding(.horizontal, 4)
            .background(.ultraThinMaterial, in: Capsule())
        }
    }

    private func shadingSymbol(_ m: SceneRenderer.Shading) -> String {
        switch m {
        case .wireframe: "cube.transparent"
        case .clay: "circle.fill"
        case .rendered: "sun.max.fill"
        }
    }

    private func shadingName(_ m: SceneRenderer.Shading) -> String {
        switch m {
        case .wireframe: String(localized: "Wireframe")
        case .clay: String(localized: "Clay")
        case .rendered: String(localized: "Rendered")
        }
    }

    private func dragButton(_ symbol: String, help: String,
                            _ changed: @escaping (CGSize) -> Void)
        -> some View {
        Image(systemName: symbol)
            .font(.system(size: 15, weight: .medium))
            .frame(width: 32, height: 32)
            .contentShape(Rectangle())
            .help(help)
            .gesture(DragGesture(minimumDistance: 0)
                .onChanged { g in
                    if dragFrom == nil { dragFrom = state.camera }
                    changed(g.translation)
                }
                .onEnded { _ in dragFrom = nil })
    }

    private func toggleButton(_ symbol: String, on: Bool, help: String,
                              _ action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: symbol)
                .font(.system(size: 14, weight: .medium))
                .frame(width: 32, height: 30)
                .foregroundStyle(on ? Color.accentColor : .primary)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(help)
    }
}

/// Blender's navigation gizmo: the three axes as the view turns them --
/// X red, Y green, Z blue, the positive ends labelled -- dragged to turn
/// the view, an end clicked to look along that axis.
struct AxisGizmo: View {
    @Bindable var state: SceneViewState
    @State private var from: SceneViewCamera?
    @State private var hover = false

    private struct End {
        let axis: String
        let point: CGPoint
        let depth: Double
        let color: Color
        let positive: Bool
    }

    private func ends(_ size: CGSize) -> [End] {
        let r = state.camera.rotation
        let c = CGPoint(x: size.width / 2, y: size.height / 2)
        let len = Double(size.width) / 2 - 12
        let axes: [(String, SIMD3<Double>, Color)] = [
            ("x", SIMD3(1, 0, 0), Color(red: 0.93, green: 0.28, blue: 0.32)),
            ("y", SIMD3(0, 1, 0), Color(red: 0.55, green: 0.78, blue: 0.22)),
            ("z", SIMD3(0, 0, 1), Color(red: 0.24, green: 0.52, blue: 0.93))]
        var out: [End] = []
        for (n, a, col) in axes {
            for sgn in [1.0, -1.0] {
                // The axis in the view's frame: x right, y up, z out.
                let v = r * (a * sgn)
                out.append(End(axis: sgn > 0 ? n : "-" + n,
                               point: CGPoint(x: c.x + v.x * len,
                                              y: c.y - v.y * len),
                               depth: v.z, color: col, positive: sgn > 0))
            }
        }
        return out.sorted { $0.depth < $1.depth }
    }

    var body: some View {
        GeometryReader { geo in
            let es = ends(geo.size)
            Canvas { ctx, size in
                let c = CGPoint(x: size.width / 2, y: size.height / 2)
                if hover || from != nil {
                    ctx.fill(Path(ellipseIn: CGRect(origin: .zero,
                                                    size: size)),
                             with: .color(.white.opacity(0.08)))
                }
                for e in es {
                    if e.positive {
                        var p = Path()
                        p.move(to: c)
                        p.addLine(to: e.point)
                        ctx.stroke(p, with: .color(e.color), lineWidth: 2.5)
                    }
                    let r: CGFloat = e.positive ? 11 : 9
                    let circle = Path(ellipseIn: CGRect(
                        x: e.point.x - r, y: e.point.y - r, width: 2 * r,
                        height: 2 * r))
                    if e.positive {
                        ctx.fill(circle, with: .color(e.color))
                        ctx.draw(Text(verbatim: e.axis.uppercased())
                                    .font(.system(size: 12, weight: .bold))
                                    .foregroundStyle(.black.opacity(0.75)),
                                 at: e.point)
                    } else {
                        ctx.fill(circle, with: .color(e.color.opacity(0.25)))
                        ctx.stroke(circle, with: .color(e.color),
                                   lineWidth: 1.5)
                    }
                }
            }
            .contentShape(Circle())
            .onHover { hover = $0 }
            .gesture(DragGesture(minimumDistance: 0)
                .onChanged { g in
                    if from == nil { from = state.camera }
                    guard let f = from else { return }
                    state.throughCamera = false
                    state.camera.yaw = f.yaw - Double(g.translation.width) * 0.5
                    state.camera.pitch = max(-90, min(90,
                        f.pitch + Double(g.translation.height) * 0.5))
                }
                .onEnded { g in
                    defer { from = nil }
                    // A click: the end under it.
                    guard hypot(g.translation.width,
                                g.translation.height) < 3 else { return }
                    let hit = es.reversed().first {
                        hypot($0.point.x - g.location.x,
                              $0.point.y - g.location.y) < 12
                    }
                    if let hit {
                        state.throughCamera = false
                        state.camera.look(from: hit.axis)
                    }
                })
            .help(String(localized: "Drag to turn the view; click an axis to look along it"))
        }
    }
}

/// The selected object's handles for the tool in hand, drawn over the
/// view (their drags are the Metal view's: SceneMetalView).
struct SceneHandles: View {
    @Bindable var state: SceneViewState

    var body: some View {
        Canvas { ctx, size in
            for h in SceneHandleGeometry.handles(state, size: size) {
                ctx.stroke(h.path, with: .color(h.color),
                           lineWidth: h.hot ? 4 : 2.5)
                if let tip = h.tip {
                    ctx.fill(tip, with: .color(h.color))
                }
            }
        }
        .id(state.revision)
    }
}

/// Where a handle is on the screen: shared by the drawing and the
/// Metal view's hit test.
@MainActor
enum SceneHandleGeometry {
    struct Handle {
        var axis: Int            // 0 x 1 y 2 z, 3 free (the middle)
        var path: Path
        var tip: Path?
        var color: Color
        var hot = false
        var origin: CGPoint
        var end: CGPoint
    }

    static let colors = [Color(red: 0.93, green: 0.28, blue: 0.32),
                         Color(red: 0.55, green: 0.78, blue: 0.22),
                         Color(red: 0.24, green: 0.52, blue: 0.93),
                         Color.white]

    /// The selected object's world origin and the length (world units)
    /// its handles are drawn at: about 90 points on the screen.
    static func frame(_ s: SceneViewState, size: CGSize)
        -> (origin: SIMD3<Double>, length: Double)? {
        guard s.tool != .select, s.selection.count == 1,
              let id = s.selection.first, s.plan.object(id) != nil
        else { return nil }
        let m = s.plan.world(id, at: s.frame, override: s.overrides)
        let o = SIMD3(m[3].x, m[3].y, m[3].z)
        let l = s.lens(aspect: Double(size.width / max(1, size.height)))
        let perUnit: Double
        if l.ortho {
            perUnit = Double(size.height) / l.orthoHeight
        } else {
            let d = max(0.01, simd_length(o - l.eye))
            perUnit = Double(size.height) / (2 * d * tan(l.fov * .pi / 360))
        }
        return (o, 90 / max(perUnit, 1e-9))
    }

    static func handles(_ s: SceneViewState, size: CGSize) -> [Handle] {
        guard let f = frame(s, size: size),
              let o = s.project(f.origin, size: size) else { return [] }
        var out: [Handle] = []
        let axes = [SIMD3<Double>(1, 0, 0), SIMD3(0, 1, 0), SIMD3(0, 0, 1)]
        for (i, a) in axes.enumerated() {
            if s.tool == .rotate {
                // A ring about the axis.
                var p = Path()
                var first = true
                let u = a.x != 0 ? SIMD3<Double>(0, 1, 0) : SIMD3(1, 0, 0)
                let v = simd_cross(a, u)
                for k in 0...48 {
                    let t = Double(k) / 48 * 2 * .pi
                    let w = f.origin + (u * cos(t) + v * sin(t)) * f.length
                    guard let q = s.project(w, size: size) else { continue }
                    if first { p.move(to: q); first = false }
                    else { p.addLine(to: q) }
                }
                out.append(Handle(axis: i, path: p, color: colors[i],
                                  origin: o, end: o))
                continue
            }
            guard let e = s.project(f.origin + a * f.length, size: size)
            else { continue }
            var p = Path()
            p.move(to: o)
            p.addLine(to: e)
            let tip: Path
            if s.tool == .scale {
                tip = Path(CGRect(x: e.x - 5, y: e.y - 5, width: 10,
                                  height: 10))
            } else {
                // An arrowhead along the line.
                let dx = e.x - o.x, dy = e.y - o.y
                let l = max(1, hypot(dx, dy))
                let ux = dx / l, uy = dy / l
                var t = Path()
                t.move(to: CGPoint(x: e.x + ux * 12, y: e.y + uy * 12))
                t.addLine(to: CGPoint(x: e.x - uy * 6, y: e.y + ux * 6))
                t.addLine(to: CGPoint(x: e.x + uy * 6, y: e.y - ux * 6))
                t.closeSubpath()
                tip = t
            }
            out.append(Handle(axis: i, path: p, tip: tip, color: colors[i],
                              origin: o, end: e))
        }
        // The middle: moved in the view's plane, scaled evenly.
        out.append(Handle(axis: 3,
                          path: Path(ellipseIn: CGRect(x: o.x - 7,
                                                       y: o.y - 7,
                                                       width: 14,
                                                       height: 14)),
                          color: .white, origin: o, end: o))
        return out
    }

    /// The handle under a point (its line or ring within 8 points), nil
    /// none.
    static func hit(_ s: SceneViewState, at p: CGPoint,
                    size: CGSize) -> Handle? {
        let hs = handles(s, size: size)
        func distance(to seg: (CGPoint, CGPoint)) -> CGFloat {
            let (a, b) = seg
            let dx = b.x - a.x, dy = b.y - a.y
            let l2 = dx * dx + dy * dy
            let t = l2 == 0 ? 0 : max(0, min(1, ((p.x - a.x) * dx
                                                + (p.y - a.y) * dy) / l2))
            return hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy))
        }
        var best: (Handle, CGFloat)?
        for h in hs {
            var d: CGFloat
            if h.axis == 3 {
                d = hypot(p.x - h.origin.x, p.y - h.origin.y) - 4
            } else if s.tool == .rotate {
                d = .infinity
                let pts = h.path.points
                for i in 1..<max(1, pts.count) {
                    d = min(d, distance(to: (pts[i - 1], pts[i])))
                }
            } else {
                d = min(distance(to: (h.origin, h.end)),
                        hypot(p.x - h.end.x, p.y - h.end.y) - 4)
            }
            if d < 8, best == nil || d < best!.1 { best = (h, d) }
        }
        return best?.0
    }
}

extension Path {
    /// Its points, in order (lines alone).
    var points: [CGPoint] {
        var out: [CGPoint] = []
        forEach { e in
            switch e {
            case .move(let p), .line(let p): out.append(p)
            default: break
            }
        }
        return out
    }
}

/// Under the viewport: a scene that moves its transport and scrubber
/// (the frame shown, looped), and Grab View.
struct SceneTransport: View {
    @Bindable var model: AppModel
    private var s: SceneViewState { model.scene3D }

    /// As a clip's row under the stage: the scrubber on a row of its
    /// own, then Loop, the transport and the tools side by side.
    var body: some View {
        VStack(spacing: 6) {
            if s.plan.animated {
                ScrubberRow(frame: Int(s.frame), length: s.plan.frames,
                            units: s.plan.frameRate,
                            seek: { f in
                                s.playing = false
                                s.frame = Double(f)
                            },
                            letGo: { f, resume in
                                s.frame = Double(f)
                                if resume != 0 {
                                    s.play(at: Double(resume))
                                }
                            },
                            rate: { Float(s.speed) },
                            step: { s.step($0) })
                    .frame(maxWidth: .infinity)
                    .transition(.opacity)
            }
            HStack(spacing: 10) {
                if s.plan.animated {
                    TitleBarButton(symbol: "repeat", title: "Loop",
                                   help: s.loops ? "Play the scene once"
                                                 : "Play the scene again and again",
                                   on: s.loops) { s.loops.toggle() }
                        .titleBarCapsule()
                        .transition(.opacity)
                    TransportButtons(
                        rate: Float(s.speed), muted: false, sound: false,
                        events: false, mutes: false,
                        act: .init(
                            mute: {},
                            previous: {
                                s.playing = false
                                s.frame = 0
                            },
                            rewind: { s.wind(forward: false) },
                            stepBack: { s.step(-1) },
                            playPause: { s.togglePlay() },
                            stepForward: { s.step(1) },
                            forward: { s.wind(forward: true) },
                            next: {
                                s.playing = false
                                s.frame = Double(max(0, s.plan.frames - 1))
                            }))
                        .transition(.opacity)
                }
                TitleBarButton(symbol: "camera.viewfinder", title: "Grab View",
                               help: "Grab the view as a picture, without the view's controls",
                               labeled: true) {
                    model.grabSceneView()
                }
                .titleBarCapsule()
            }
        }
        .transition(.opacity.combined(with: .scale(scale: 0.95)))
    }
}

/// Through the scene's camera: its FRAME (DESIGN §6c) -- the view
/// outside it dimmed, as a camera's passepartout, its edge a line.
private struct CameraPassepartout: View {
    let state: SceneViewState

    var body: some View {
        GeometryReader { g in
            let r = state.cameraFrame(in: g.size)
            ZStack {
                Path { p in
                    p.addRect(CGRect(origin: .zero, size: g.size))
                    p.addRect(r)
                }
                .fill(Color.black.opacity(0.55), style: FillStyle(eoFill: true))
                Rectangle()
                    .strokeBorder(Color.white.opacity(0.6), lineWidth: 1)
                    .frame(width: r.width, height: r.height)
                    .position(x: r.midX, y: r.midY)
            }
        }
    }
}
