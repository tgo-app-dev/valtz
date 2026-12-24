import AppKit
import MetalKit
import SwiftUI
import simd

/// The viewport's Metal view and its pointer (DESIGN §6c), Blender's on a
/// Mac: a click selects (⇧ adds); a drag on a handle moves, turns or
/// scales the selection along its axis; elsewhere a drag turns the view
/// (⌥ moves it); a trackpad's two fingers turn it (⇧ move it), a pinch, a
/// mouse's wheel or ⌘ zoom. Keys: V G R S the tools, X / Delete removes,
/// ⌘D duplicates, A all, ⌥A none, 1 3 7 front / right / top (⌘ the
/// other side), 5 perspective / orthographic, 0 the scene's camera, Home
/// everything framed, Space plays.
struct SceneMetalView: NSViewRepresentable {
    @Bindable var model: AppModel

    func makeNSView(context: Context) -> SceneMTKView {
        let v = SceneMTKView(frame: .zero, device: nil)
        v.model = model
        v.setUp()
        return v
    }

    func updateNSView(_ v: SceneMTKView, context: Context) {
        v.model = model
        // What the frame reads: drawn again as it changes.
        _ = model.scene3D.revision
        _ = model.scene3D.camera
        _ = model.scene3D.frame
        _ = model.scene3D.shading
        _ = model.scene3D.selection
        _ = model.scene3D.throughCamera
        _ = model.scene3D.overrides
        _ = model.scene3D.tool
        v.needsDisplay = true
    }
}

@MainActor
final class SceneMTKView: MTKView, MTKViewDelegate {
    weak var model: AppModel?
    private var renderer: SceneRenderer?
    private var press: NSPoint?
    private var pressCamera: SceneViewCamera?
    private var dragging = false
    private var handle: SceneHandleGeometry.Handle?
    private var handleStart: ScenePlan.Transform?
    private var handleWorld: simd_double4x4?
    private var timer: Timer?
    private var drawn: SceneViewState.Signature?

    private var s: SceneViewState? { model?.scene3D }

    func setUp() {
        guard let r = SceneRenderer() else { return }
        renderer = r
        device = r.device
        colorPixelFormat = SceneRenderer.colorFormat
        depthStencilPixelFormat = SceneRenderer.depthFormat
        sampleCount = SceneRenderer.samples
        isPaused = true
        enableSetNeedsDisplay = true
        delegate = self
        r.needsDisplay = { [weak self] in self?.needsDisplay = true }
        model?.scene3D.grab = { [weak self] size in
            guard let self, let s = self.s, let r = self.renderer else {
                return nil
            }
            return r.picture(s.frameState(
                aspect: Double(size.width / max(1, size.height)),
                helpers: false), size: size)
        }
        // Playback: a tick each display frame while playing.
        timer = Timer.scheduledTimer(withTimeInterval: 1.0 / 60,
                                     repeats: true) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self, let s = self.s else { return }
                if s.playing { s.tick() }
                let now = s.signature
                if now != self.drawn {
                    self.drawn = now
                    self.needsDisplay = true
                }
            }
        }
    }

    override func removeFromSuperview() {
        timer?.invalidate()
        timer = nil
        super.removeFromSuperview()
    }

    override var acceptsFirstResponder: Bool { true }
    override var isFlipped: Bool { true }

    // MARK: Drawing

    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {
        s?.drawableSize = size
        needsDisplay = true
    }

    func draw(in view: MTKView) {
        guard let s, let renderer else { return }
        let size = drawableSize
        s.drawableSize = size
        let st = s.frameState(
            aspect: Double(size.width / max(1, size.height)),
            helpers: s.overlays)
        let bg = SceneRenderer.background(st)
        clearColor = MTLClearColor(red: bg.x, green: bg.y, blue: bg.z,
                                   alpha: 1)
        renderer.present(st, in: self)
    }

    // MARK: The pointer

    private var viewSize: CGSize { bounds.size }

    override func mouseDown(with e: NSEvent) {
        window?.makeFirstResponder(self)
        guard let s else { return }
        let p = convert(e.locationInWindow, from: nil)
        press = p
        dragging = false
        pressCamera = s.camera
        handle = SceneHandleGeometry.hit(s, at: p, size: viewSize)
        if let h = handle, let id = s.selection.first,
           let o = s.plan.object(id) {
            _ = h
            handleStart = s.overrides[id] ?? o.transform(at: s.frame)
            handleWorld = s.plan.world(id, at: s.frame)
        }
    }

    override func mouseDragged(with e: NSEvent) {
        guard let s, let press else { return }
        let p = convert(e.locationInWindow, from: nil)
        let dx = p.x - press.x, dy = p.y - press.y
        if !dragging, hypot(dx, dy) < 3 { return }
        dragging = true
        if let h = handle {
            dragHandle(h, to: p, from: press)
            return
        }
        guard let f = pressCamera else { return }
        s.throughCamera = false
        if e.modifierFlags.contains(.option) || e.modifierFlags.contains(.shift) {
            let r = f.rotation
            let k = (f.ortho ? f.orthoHeight() : f.distance) / Double(viewSize.height)
            let scale = f.ortho ? k : k * 1.2
            s.camera.target = f.target - r.transpose[0] * Double(dx) * scale
                + r.transpose[1] * Double(dy) * scale
        } else {
            s.camera.yaw = f.yaw - Double(dx) * 0.4
            s.camera.pitch = max(-90, min(90, f.pitch + Double(dy) * 0.4))
        }
    }

    override func mouseUp(with e: NSEvent) {
        guard let s, let model else { return }
        defer {
            press = nil
            handle = nil
            handleStart = nil
            pressCamera = nil
        }
        if handle != nil, dragging, let id = s.selection.first,
           let t = s.overrides[id] {
            s.overrides = [:]
            s.edit(model, ["op": "place", "id": id, "frame": Int(s.frame),
                           "transform": ["t": [t.t.x, t.t.y, t.t.z],
                                         "r": [t.r.x, t.r.y, t.r.z],
                                         "s": [t.s.x, t.s.y, t.s.z]]])
            return
        }
        s.overrides = [:]
        guard !dragging, let p = press else { return }
        let hit = s.pick(CGPoint(x: p.x / viewSize.width,
                                 y: p.y / viewSize.height),
                         aspect: Double(viewSize.width
                                        / max(1, viewSize.height)))
        if e.modifierFlags.contains(.shift) {
            if let hit {
                if s.selection.contains(hit) { s.selection.remove(hit) }
                else { s.selection.insert(hit) }
            }
        } else {
            s.selection = hit.map { [$0] } ?? []
        }
    }

    /// A handle dragged: the selection's place drawn as it goes, the
    /// core's at the release.
    private func dragHandle(_ h: SceneHandleGeometry.Handle, to p: NSPoint,
                            from start: NSPoint) {
        guard let s, let id = s.selection.first,
              let t0 = handleStart, let w0 = handleWorld,
              let o = s.plan.object(id),
              let f = SceneHandleGeometry.frame(s, size: viewSize)
        else { return }
        var t = t0
        // The parent's world: a world change made the object's own.
        let parent = o.parent.isEmpty ? matrix_identity_double4x4
            : s.plan.world(o.parent, at: s.frame)
        let pinv = parent.inverse
        let axes = [SIMD3<Double>(1, 0, 0), SIMD3(0, 1, 0), SIMD3(0, 0, 1)]
        let dx = Double(p.x - start.x), dy = Double(p.y - start.y)
        switch s.tool {
        case .move:
            var delta = SIMD3<Double>(repeating: 0)
            if h.axis == 3 {
                // In the view's plane.
                let r = s.camera.rotation.transpose
                let k = f.length / 90
                delta = r[0] * dx * k - r[1] * dy * k
            } else {
                let sx = Double(h.end.x - h.origin.x),
                    sy = Double(h.end.y - h.origin.y)
                let l2 = max(1e-9, sx * sx + sy * sy)
                delta = axes[h.axis] * ((dx * sx + dy * sy) / l2 * f.length)
            }
            let world = SIMD3(w0[3].x, w0[3].y, w0[3].z) + delta
            let local = pinv * SIMD4(world, 1)
            t.t = SIMD3(local.x, local.y, local.z)
        case .rotate:
            // The angle swept about the handle's middle, about the axis.
            let o2 = h.origin
            let a0 = atan2(Double(start.y - o2.y), Double(start.x - o2.x))
            let a1 = atan2(Double(p.y - o2.y), Double(p.x - o2.x))
            var angle = a0 - a1
            // Seen from behind the axis, the turn goes the other way.
            let toward = s.camera.rotation * axes[min(h.axis, 2)]
            if toward.z < 0 { angle = -angle }
            let axis = h.axis == 3 ? simd_normalize(
                s.camera.eye - s.camera.target) : axes[h.axis]
            let rot = simd_double4x4(simd_quatd(angle: angle, axis: axis))
            // About its own origin, in the world.
            let o3 = SIMD3(w0[3].x, w0[3].y, w0[3].z)
            var w = w0
            w[3] = SIMD4(0, 0, 0, 1)
            w = rot * w
            w[3] = SIMD4(o3, 1)
            t = ScenePlan.transform(of: pinv * w)
        case .scale:
            let k: Double
            if h.axis == 3 {
                k = exp(-dy / 120)
                t.s = t0.s * k
            } else {
                let sx = Double(h.end.x - h.origin.x),
                    sy = Double(h.end.y - h.origin.y)
                let l2 = max(1e-9, sx * sx + sy * sy)
                k = max(0.01, 1 + (dx * sx + dy * sy) / l2)
                // Along the object's own axis nearest the world's.
                var s3 = t0.s
                s3[h.axis] *= k
                t.s = s3
            }
        case .select:
            return
        }
        s.overrides = [id: t]
    }

    override func scrollWheel(with e: NSEvent) {
        guard let s else { return }
        s.throughCamera = false
        let precise = e.hasPreciseScrollingDeltas
        if !precise || e.modifierFlags.contains(.command) {
            let d = precise ? e.scrollingDeltaY / 100 : e.scrollingDeltaY / 10
            s.camera.distance = max(0.05, s.camera.distance * exp(-d))
            return
        }
        if e.modifierFlags.contains(.shift) {
            let r = s.camera.rotation.transpose
            let k = s.camera.distance / Double(viewSize.height) * 1.2
            s.camera.target -= r[0] * Double(e.scrollingDeltaX) * k
                - r[1] * Double(e.scrollingDeltaY) * k
            return
        }
        s.camera.yaw -= Double(e.scrollingDeltaX) * 0.4
        s.camera.pitch = max(-90, min(90, s.camera.pitch
                                         + Double(e.scrollingDeltaY) * 0.4))
    }

    override func magnify(with e: NSEvent) {
        guard let s else { return }
        s.throughCamera = false
        s.camera.distance = max(0.05, s.camera.distance
                                    / (1 + Double(e.magnification)))
    }

    // MARK: Keys

    override func keyDown(with e: NSEvent) {
        guard let s, let model,
              let c = e.charactersIgnoringModifiers?.lowercased() else {
            super.keyDown(with: e)
            return
        }
        let cmd = e.modifierFlags.contains(.command)
        switch c {
        case "v": s.tool = .select
        case "g": s.tool = .move
        case "r": s.tool = .rotate
        case "s": s.tool = .scale
        case "x", "\u{7f}", "\u{f728}":
            model.removeSceneSelection()
        case "d" where cmd:
            model.duplicateSceneSelection()
        case "a":
            if e.modifierFlags.contains(.option) { s.selection = [] }
            else { s.selection = Set(s.plan.objects.map(\.id)) }
        case "1": s.throughCamera = false; s.camera.look(from: cmd ? "y" : "-y")
        case "3": s.throughCamera = false; s.camera.look(from: cmd ? "-x" : "x")
        case "7": s.throughCamera = false; s.camera.look(from: cmd ? "-z" : "z")
        case "5": s.throughCamera = false; s.camera.ortho.toggle()
        case "0": if s.sceneCamera != nil { s.throughCamera.toggle() }
        case " ": if s.plan.animated { s.togglePlay() }
        case "\u{f729}": s.frameAll()   // Home
        default: super.keyDown(with: e)
        }
    }
}
