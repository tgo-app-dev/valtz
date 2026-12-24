import AppKit
import Observation
import simd

/// The 3-D viewport's state (DESIGN §6c): the scene on the stage, its
/// plan, where the player is, how it is looked at, what is selected and
/// the tool in hand. One for the window's stage; edits go to the core as
/// scene ops (one command each) and come back as a plan.
@MainActor @Observable
final class SceneViewState {
    enum Tool: String, CaseIterable, Identifiable {
        case select, move, rotate, scale
        var id: String { rawValue }
        var symbol: String {
            switch self {
            case .select: "cursorarrow"
            case .move: "arrow.up.and.down.and.arrow.left.and.right"
            case .rotate: "arrow.trianglehead.2.clockwise.rotate.90"
            case .scale: "arrow.up.left.and.arrow.down.right"
            }
        }
        var title: String {
            switch self {
            case .select: String(localized: "Select")
            case .move: String(localized: "Move")
            case .rotate: String(localized: "Rotate")
            case .scale: String(localized: "Scale")
            }
        }
        var key: String {
            switch self {
            case .select: "V"
            case .move: "G"
            case .rotate: "R"
            case .scale: "S"
            }
        }
    }

    /// The scene on the stage (a 3-D composition, or a mesh or a cloud
    /// viewed alone, made a scene of one by the plan).
    var asset: String?
    /// Gen's viewports showing it now (one going as another comes).
    @ObservationIgnored var holders = 0
    var plan = ScenePlan()
    var frame = 0.0
    var playing = false
    var camera = SceneViewCamera.start
    /// Looking through the scene's camera.
    var throughCamera = false
    var shading = SceneRenderer.Shading.clay
    /// The viewport's OVERLAYS: the grid and axes, cameras, lights and the
    /// selection's outline -- what is not in the scene's picture.
    var overlays = true
    var selection: Set<String> = []
    /// The timeline's objects folded shut (their children out of sight).
    var folded: Set<String> = []
    var tool = Tool.select
    /// A place being dragged, by object: drawn, not yet the core's.
    var overrides: [String: ScenePlan.Transform] = [:]
    /// What the core said last (an edit refused).
    var problem: String?
    /// The plan read again: the viewport draws.
    var revision = 0
    /// The renderer's picture asked for (Grab View), with its size.
    @ObservationIgnored var grab: ((CGSize) -> CGImage?)?
    /// The viewport's drawable, in pixels: what Grab View draws at.
    @ObservationIgnored var drawableSize = CGSize.zero
    @ObservationIgnored var playStart: (time: CFTimeInterval, frame: Double)?

    var active: Bool { asset != nil }

    /// What a frame is drawn from: the Metal view draws again when it
    /// changes (checked each display tick -- SwiftUI's update of a
    /// representable came late, or not at all, for some changes).
    struct Signature: Equatable {
        var revision: Int
        var camera: SceneViewCamera
        var frame: Double
        var shading: SceneRenderer.Shading
        var selection: Set<String>
        var through: Bool
        var overlays: Bool
        var tool: Tool
        var overrides: [String: ScenePlan.Transform]
    }

    var signature: Signature {
        Signature(revision: revision, camera: camera, frame: frame,
                  shading: shading, selection: selection,
                  through: throughCamera, overlays: overlays, tool: tool,
                  overrides: overrides)
    }

    /// The scene's camera to look through (the plan's), if any.
    var sceneCamera: ScenePlan.Object? {
        plan.object(plan.camera).flatMap { $0.kind == "camera" ? $0 : nil }
    }

    /// The lens it is seen through now: the scene's camera, or the
    /// viewport's own.
    func lens(aspect: Double) -> (view: simd_double4x4,
                                  projection: simd_double4x4,
                                  eye: SIMD3<Double>, ortho: Bool,
                                  orthoHeight: Double, fov: Double) {
        if throughCamera, let c = sceneCamera {
            let m = plan.world(c.id, at: frame, override: overrides)
            // Its world matrix's inverse (a turn and a move: no scale).
            var r = simd_double3x3(SIMD3(m[0].x, m[0].y, m[0].z),
                                   SIMD3(m[1].x, m[1].y, m[1].z),
                                   SIMD3(m[2].x, m[2].y, m[2].z))
            for i in 0..<3 { r[i] = simd_normalize(r[i]) }
            let t = SIMD3(m[3].x, m[3].y, m[3].z)
            let rt = r.transpose
            let it = -(rt * t)
            let view = simd_double4x4(columns: (
                SIMD4(rt[0], 0), SIMD4(rt[1], 0), SIMD4(rt[2], 0),
                SIMD4(it, 1)))
            // Its FRAME fitted in the view: where the view is narrower,
            // the frame's width fills it -- the lens seen wider in height.
            let widen = max(1, plan.frameAspect / max(1e-6, aspect))
            let fov = 2 * atan(tan(c.cameraFov * .pi / 360) * widen)
                * 180 / .pi
            let oh = c.cameraOrthoHeight * widen
            let lens = SceneLens(view: view, eye: t, fov: fov,
                                 ortho: c.cameraOrtho, orthoHeight: oh,
                                 near: c.cameraNear, far: c.cameraFar)
            return (view, lens.projection(aspect: aspect), t, c.cameraOrtho,
                    oh, fov)
        }
        return (camera.view(), camera.projection(aspect: aspect), camera.eye,
                camera.ortho, camera.orthoHeight(), camera.fov)
    }

    func frameState(aspect: Double, helpers: Bool)
        -> SceneRenderer.FrameState {
        let l = lens(aspect: aspect)
        return SceneRenderer.FrameState(
            plan: plan, frame: frame, view: l.view, projection: l.projection,
            eye: l.eye, ortho: l.ortho, orthoHeight: l.orthoHeight,
            fov: l.fov, shading: shading,
            selection: helpers ? selection : [], overrides: overrides,
            helpers: helpers,
            throughCamera: throughCamera ? plan.camera : "")
    }

    /// Where the camera's frame lies in a view of `size` (through it).
    func cameraFrame(in size: CGSize) -> CGRect {
        let a = plan.frameAspect
        let va = size.width / max(1, size.height)
        let w = va > a ? size.height * a : size.width
        let h = va > a ? size.height : size.width / a
        return CGRect(x: (size.width - w) / 2, y: (size.height - h) / 2,
                      width: w, height: h)
    }

    // MARK: The core

    func load(_ model: AppModel, asset id: String, keepView: Bool = false) {
        guard let core = model.core, let pid = model.projectId else { return }
        let r = core.assetOp(project: pid, "scene-plan", ["asset": id])
        guard r.ok else {
            problem = r.message
            return
        }
        let fresh = asset != id
        asset = id
        plan = ScenePlan.read(r.payload, asset: id)
        selection = selection.filter { plan.object($0) != nil }
        if fresh && !keepView {
            frame = 0
            playing = false
            throughCamera = false
            selection = []
            frameAll()
            // A cloud made from a photo opens as the photo was taken.
            if let v = plan.viewFrom {
                camera.look(from: v.eye, along: v.forward, yfov: v.yfov,
                            focus: v.focus)
            }
        }
        frame = min(frame, Double(max(0, plan.frames - 1)))
        revision += 1
    }

    /// An edit of the scene (Controller::scene_op), the plan read again.
    @discardableResult
    func edit(_ model: AppModel, _ op: [String: Any]) -> [String: Any]? {
        guard let core = model.core, let pid = model.projectId,
              let id = asset else { return nil }
        let r = core.assetOp(project: pid, "scene", ["asset": id,
                                                      "edit": op])
        guard r.ok else {
            problem = r.message
            model.flash(r.message, level: .error)
            return nil
        }
        problem = nil
        load(model, asset: id, keepView: true)
        model.reloadAssets()
        return r.payload
    }

    func close() {
        asset = nil
        plan = ScenePlan()
        selection = []
        overrides = [:]
        playing = false
        revision += 1
    }

    // MARK: The view

    /// The viewport framed on everything drawn (or the start's view).
    func frameAll() {
        var lo = SIMD3<Double>(repeating: .infinity), hi = -lo
        for o in plan.objects where o.visible && o.kind != "camera"
            && o.kind != "light" && !o.backdrop {
            let m = plan.world(o.id, at: frame)
            let b = o.ownBounds
            for i in 0..<8 {
                let p = SIMD4(i & 1 == 0 ? b.lo.x : b.hi.x,
                              i & 2 == 0 ? b.lo.y : b.hi.y,
                              i & 4 == 0 ? b.lo.z : b.hi.z, 1)
                let w = m * p
                lo = simd_min(lo, SIMD3(w.x, w.y, w.z))
                hi = simd_max(hi, SIMD3(w.x, w.y, w.z))
            }
        }
        let keepSide = (camera.yaw, camera.pitch, camera.ortho)
        camera = .start
        (camera.yaw, camera.pitch, camera.ortho) = keepSide
        if lo.x.isFinite {
            // As near as shows it whole: a TripoSplat object is a unit
            // across, a 4-unit floor left it small in the view.
            camera.frame(lo: lo, hi: hi)
        }
    }

    /// The object under a point of the view (`p` 0...1 from the top
    /// left): its world box the ray meets nearest.
    func pick(_ p: CGPoint, aspect: Double) -> String? {
        let l = lens(aspect: aspect)
        let inv = (l.projection * l.view).inverse
        let x = Double(p.x) * 2 - 1, y = 1 - Double(p.y) * 2
        let a = inv * SIMD4(x, y, 0, 1), b = inv * SIMD4(x, y, 1, 1)
        let o = SIMD3(a.x, a.y, a.z) / a.w
        let e = SIMD3(b.x, b.y, b.z) / b.w
        var best: (String, Double)?
        for obj in plan.objects where obj.visible && !obj.backdrop {
            if throughCamera && obj.id == plan.camera { continue }
            let m = plan.world(obj.id, at: frame, override: overrides)
            let mi = m.inverse
            let ro4 = mi * SIMD4(o, 1), re4 = mi * SIMD4(e, 1)
            let ro = SIMD3(ro4.x, ro4.y, ro4.z) / ro4.w
            let re = SIMD3(re4.x, re4.y, re4.z) / re4.w
            let d = re - ro
            let bb = obj.ownBounds
            var t0 = -Double.infinity, t1 = Double.infinity
            var hit = true
            for k in 0..<3 {
                if abs(d[k]) < 1e-12 {
                    if ro[k] < bb.lo[k] || ro[k] > bb.hi[k] { hit = false }
                } else {
                    var ta = (bb.lo[k] - ro[k]) / d[k]
                    var tb = (bb.hi[k] - ro[k]) / d[k]
                    if ta > tb { swap(&ta, &tb) }
                    t0 = max(t0, ta)
                    t1 = min(t1, tb)
                }
            }
            if hit, t1 >= max(t0, 0) {
                let t = max(t0, 0)
                if best == nil || t < best!.1 { best = (obj.id, t) }
            }
        }
        return best?.0
    }

    /// A world point on the screen (pixels from the top left), nil
    /// behind.
    func project(_ w: SIMD3<Double>, size: CGSize) -> CGPoint? {
        let l = lens(aspect: Double(size.width / max(1, size.height)))
        let c = l.projection * l.view * SIMD4(w, 1)
        guard c.w > 1e-9 || l.ortho else { return nil }
        let n = SIMD2(c.x, c.y) / (l.ortho ? 1 : c.w)
        return CGPoint(x: (n.x + 1) / 2 * Double(size.width),
                       y: (1 - n.y) / 2 * Double(size.height))
    }

    // MARK: Playback

    func togglePlay() {
        play(at: playing ? 0 : 1)
    }

    /// How fast it plays, as a clip's player: 1 played, 2 / 4 / 8 fast
    /// forward, negative rewound; 0 paused.
    var speed: Double { playing ? playRate : 0 }
    private var playRate = 1.0
    /// Played again and again (a clip's Loop), else stopped at an end.
    var loops = true

    func play(at rate: Double) {
        playing = rate != 0
        if rate != 0 { playRate = rate }
        playStart = playing ? (CACurrentMediaTime(), frame) : nil
    }

    /// Fast forward / rewind: 2x, then 4x, 8x, as a clip's.
    func wind(forward: Bool) {
        let r = speed
        if forward {
            play(at: r > 1 ? min(8, r * 2) : 2)
        } else {
            play(at: r < -1 ? max(-8, r * 2) : -2)
        }
    }

    func step(_ n: Int) {
        playing = false
        frame = min(Double(max(0, plan.frames - 1)), max(0, frame + Double(n)))
    }

    /// Where the player is now, playing (a loop over the frames).
    func tick() {
        guard playing, let s = playStart else { return }
        let n = Double(max(1, plan.frames))
        let f = s.frame + (CACurrentMediaTime() - s.time) * plan.rate
            * playRate
        if loops {
            let w = f.truncatingRemainder(dividingBy: n)
            frame = (w < 0 ? w + n : w).rounded(.down)
        } else if f >= n - 1 || f <= 0 {
            frame = f <= 0 ? 0 : n - 1
            playing = false
        } else {
            frame = f.rounded(.down)
        }
    }
}
