import AppKit
import SwiftUI
import simd

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: the 3-D viewport.

extension AppDelegate {
    /// THE 3-D VIEWPORT (DESIGN §6c), driven: VALTZ_SNAPSHOT_SCENE3D=
    /// "new;stage:<asset>;gen:<asset>;genadd:<asset>;genoff:<asset>;shading:wireframe|clay|rendered;select:<id,...>;
    /// none;tool:select|move|rotate|scale;insert:<cube|...|camera|light>;
    /// asset:<asset id>;place:<id>@x,y,z[@frame];key:<id>@frame;
    /// frame:<n>;play;pause;camera;ortho;look:<x|-x|y|-y|z|-z>;
    /// orbit:<dyaw>,<dpitch>;zoom:<factor>;eye:x,y,z>tx,ty,tz[@fov];frameall;remove;duplicate;
    /// markup;grab;export:<file.glb|ply>;wait:<s>;shot:<png>;draw:<png>"
    /// -- each printing `snapshot: scene3d <step> active= editable= objects=
    /// selection= tool= shading= frame=/<frames> animated= playing=
    /// camera= through= ortho= view=yaw/pitch/distance problem=`.
    @MainActor
    func snapshotScene3D(_ m: AppModel, env: [String: String],
                         path: String, delay: Double) async {
        guard let spec = env["VALTZ_SNAPSHOT_SCENE3D"] else { return }
        let s = m.scene3D
        func line(_ step: String) {
            let objs = s.plan.objects.map { o -> String in
                let t = o.transform(at: s.frame)
                return "\(o.id):\(o.kind)"
                    + "@\(String(format: "%.2f,%.2f,%.2f", t.t.x, t.t.y, t.t.z))"
                    + (o.keyed ? ":k\(o.keys.count)" : "")
            }.joined(separator: ",")
            print("snapshot: scene3d \(step) active=\(s.active) "
                  + "editable=\(m.sceneEditable) onStage=\(m.sceneOnStage) "
                  + "toolbar=\(m.markupOpen && m.sceneOnStage) "
                  + "objects=\(objs) "
                  + "selection=\(s.selection.sorted().joined(separator: ",")) "
                  + "tool=\(s.tool.rawValue) shading=\(s.shading.rawValue) "
                  + "frame=\(Int(s.frame))/\(s.plan.frames) "
                  + "animated=\(s.plan.animated) playing=\(s.playing) "
                  + "camera=\(s.plan.camera) through=\(s.throughCamera) "
                  + "ortho=\(s.camera.ortho) "
                  + "view=\(Int(s.camera.yaw))/\(Int(s.camera.pitch))/"
                  + "\(String(format: "%.1f", s.camera.distance)) "
                  + "problem=\(s.problem ?? "-")")
        }
        for step in spec.split(separator: ";").map(String.init) {
            let kv = step.split(separator: ":", maxSplits: 1).map(String.init)
            let arg = kv.count > 1 ? kv[1] : ""
            switch kv[0] {
            case "new":
                _ = m.newScene()
            case "guide":
                // "guide:depth|pose|edges": Gen's Guide Extraction open on it.
                if let k = GuideKind(rawValue: arg) { m.genGuideKind = k }
                m.genGuideOpen = true
                try? await Task.sleep(for: .seconds(1))
                print("snapshot: guide \(arg) open=\(m.genGuideOpen)")
                continue
            case "to3d":
                // "to3d:open" its panel; "to3d:make:<mesh|gaussians>[:k=v,...]"
                // made as its Make does.
                let p = arg.split(separator: ":").map(String.init)
                if p.first == "open" {
                    m.to3DOpen = true
                } else if p.first == "make", p.count >= 2 {
                    var o: [String: Any] = [:]
                    if p.count > 2 {
                        for kv in p[2].split(separator: ",") {
                            let f = kv.split(separator: "=").map(String.init)
                            guard f.count == 2 else { continue }
                            o[f[0]] = Int(f[1]) ?? (f[1] == "true" ? true
                                : (f[1] == "false" ? false : f[1]) as Any)
                        }
                    }
                    let named = o.removeValue(forKey: "model") as? String
                    m.makeTo3D(p[1], model: named, options: o)
                }
                try? await Task.sleep(for: .seconds(1))
                print("snapshot: to3d \(arg) source=\(m.to3DSource?.name ?? "-") "
                      + "mesh=\(m.to3DReady("mesh")) "
                      + "gaussians=\(m.to3DReady("gaussians")) "
                      + "cleanUp=\(m.to3DCanCleanUp) open=\(m.to3DOpen) "
                      + "tasks=\(m.tasks.count) banner=\(m.banner ?? "-")")
                continue
            case "screen":
                if let sc = AppScreen(rawValue: arg) { m.show(sc) }
                try? await Task.sleep(for: .seconds(1))
            case "edit":
                m.leaveGen()
            case "gen":
                // Gen, the asset sent to its stage alone.
                m.showGen()
                for a in m.genStageAssets { m.removeFromGenStage(a.id) }
                if let a = m.asset(id: arg)
                    ?? m.assets.first(where: { $0.name == arg }) {
                    m.sendToGenStage(a.id)
                }
                try? await Task.sleep(for: .seconds(1))
            case "genadd", "genoff":
                // "genadd:<asset>" onto Gen's stage beside what is there;
                // "genoff:<asset>" taken off it, as its (x) does.
                if let a = m.asset(id: arg)
                    ?? m.assets.first(where: { $0.name == arg }) {
                    if kv[0] == "genadd" { m.sendToGenStage(a.id) }
                    else { m.removeFromGenStage(a.id) }
                }
                try? await Task.sleep(for: .seconds(1))
            case "genhover":
                // "genhover:<asset>": its edge band lit on Gen's stage, as
                // the pointer over it lights it ("none": let go).
                m.genHoverShown = (m.asset(id: arg)
                    ?? m.assets.first(where: { $0.name == arg }))?.id
            case "stage":
                if let a = m.asset(id: arg)
                    ?? m.assets.first(where: { $0.name == arg }) {
                    m.setActive(a)
                }
            case "shading":
                if let v = SceneRenderer.Shading(rawValue: arg) {
                    s.shading = v
                }
            case "select":
                s.selection = Set(arg.split(separator: ",").map(String.init))
            case "none":
                s.selection = []
            case "tool":
                if let t = SceneViewState.Tool(rawValue: arg) { s.tool = t }
            case "insert":
                m.insertSceneObject(arg)
            case "asset":
                m.addAssetToScene(arg)
            case "place":
                let p = arg.split(separator: "@").map(String.init)
                if p.count >= 2 {
                    let v = p[1].split(separator: ",").compactMap {
                        Double($0) }
                    var op: [String: Any] = ["op": "place", "id": p[0],
                                             "transform": ["t": v]]
                    if p.count > 2, let f = Int(p[2]) { op["frame"] = f }
                    s.edit(m, op)
                }
            case "key":
                let p = arg.split(separator: "@").map(String.init)
                if p.count == 2, let f = Int(p[1]) {
                    s.edit(m, ["op": "key", "id": p[0], "frame": f])
                }
            case "frame":
                s.playing = false
                s.frame = Double(arg) ?? 0
            case "play":
                if !s.playing { s.togglePlay() }
            case "pause":
                if s.playing { s.togglePlay() }
            case "camera":
                s.throughCamera.toggle()
            case "ortho":
                s.camera.ortho.toggle()
            case "look":
                s.throughCamera = false
                s.camera.look(from: arg)
            case "orbit":
                let v = arg.split(separator: ",").compactMap { Double($0) }
                if v.count == 2 {
                    s.camera.yaw += v[0]
                    s.camera.pitch = max(-90, min(90, s.camera.pitch + v[1]))
                }
            case "eye":
                // "eye:x,y,z>tx,ty,tz[@fov]": the view's eye and target set
                // (a picture's camera: "eye:0,0,0>0,10,0@50").
                let fv = arg.split(separator: "@").map(String.init)
                let p = fv[0].split(separator: ">").map {
                    $0.split(separator: ",").compactMap { Double($0) } }
                if p.count == 2, p[0].count == 3, p[1].count == 3 {
                    let e = SIMD3(p[0][0], p[0][1], p[0][2])
                    let t = SIMD3(p[1][0], p[1][1], p[1][2])
                    let d = e - t
                    s.throughCamera = false
                    s.camera.target = t
                    s.camera.distance = simd_length(d)
                    s.camera.pitch = asin(d.z / simd_length(d)) * 180 / .pi
                    s.camera.yaw = atan2(d.y, d.x) * 180 / .pi
                    if fv.count > 1, let f = Double(fv[1]) {
                        s.camera.fov = f
                    }
                }
            case "bench":
                // "bench:<frames>": the view turned a degree a frame, each
                // drawn; the GPU's time a frame (median, worst) printed.
                let n = Int(arg) ?? 60
                _ = GPUClock.shared.take()
                for _ in 0..<n {
                    s.camera.yaw += 1
                    try? await Task.sleep(for: .milliseconds(40))
                }
                try? await Task.sleep(for: .milliseconds(300))
                let t = GPUClock.shared.take().sorted()
                let med = t.isEmpty ? 0 : t[t.count / 2]
                print("snapshot: scene3d-bench frames=\(t.count) "
                      + "gpu_median_ms=\(String(format: "%.1f", med)) "
                      + "gpu_worst_ms=\(String(format: "%.1f", t.last ?? 0))")
                continue
            case "zoom":
                s.camera.distance /= Double(arg) ?? 1
            case "frameall":
                s.frameAll()
            case "remove":
                m.removeSceneSelection()
            case "duplicate":
                m.duplicateSceneSelection()
            case "markup":
                m.markupOpen.toggle()
            case "grab":
                m.grabSceneView()
                try? await Task.sleep(for: .seconds(2))
            case "export":
                if let id = s.asset, let core = m.core, let pid = m.projectId {
                    let fmt = (arg as NSString).pathExtension.lowercased()
                    let r = core.assetOp(project: pid, "scene-export",
                                         ["asset": id, "path": arg,
                                          "format": fmt])
                    print("snapshot: scene3d-export ok=\(r.ok) "
                          + "\(r.ok ? "" : r.message) "
                          + "left=\(r["left_out"] ?? "-")")
                }
            case "wait":
                try? await Task.sleep(for: .seconds(Double(arg) ?? 1))
                continue
            case "shot":
                try? await Task.sleep(for: .milliseconds(400))
                await Self.shootWindow(to: arg)
                continue
            case "draw":
                Self.drawWindow(to: arg)
                continue
            default:
                break
            }
            try? await Task.sleep(for: .milliseconds(300))
            line(step)
        }
    }
}
