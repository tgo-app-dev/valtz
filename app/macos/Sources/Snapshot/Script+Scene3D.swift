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
    /// markup;grab;export:<file.glb|ply>;wait:<s>;shot:<png>;draw:<png>;
    /// ifield:<box>;itype:<text>;ienter;ltype:<type>;parent:<id>;info"
    /// (Information on the selected object: below)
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
            case "ifield", "itype", "ienter", "info", "ltype", "parent",
                 "sframe", "overlays":
                // Information's boxes for the selected object, as a hand
                // works them: "ifield:scene-loc-x" (scene-rot-*, -scale-*,
                // -focal, -sensor, -fstop, -power, -radius, -angle, -spot,
                // -blend, -size, -sizey) clicked into, "itype:<text>",
                // "ienter" Return; "info" alone printing -- each printing
                // `snapshot: scene3d-info id= t= r= s= parent= lens= light=
                // boxes= focus=`.
                let win = m.editorWindow ?? NSApp.windows.first { $0.isVisible }
                switch kv[0] {
                case "ifield":
                    if let f = ValtzApp.infoField(arg, in: win,
                                                     prefix: "") {
                        win?.makeFirstResponder(f)
                        f.currentEditor()?.selectAll(nil)
                    }
                case "itype":
                    (win?.firstResponder as? NSTextView)?.insertText(
                        arg, replacementRange: NSRange(location: NSNotFound,
                                                       length: 0))
                case "ienter":
                    (win?.firstResponder as? NSTextView)?.insertNewline(nil)
                case "ltype":   // its type's segment, as a click picks it
                    if let id = s.selection.first {
                        m.setSceneLightType(id, to: arg)
                    }
                case "sframe":  // the Frame's ratio menu: "16:9", or WxH
                    let wh = arg.split(separator: "x").compactMap {
                        Double($0) }
                    if wh.count == 2 {
                        m.setSceneFrame(width: wh[0], height: wh[1])
                    }
                case "overlays":  // the viewport's Overlays: on | off
                    s.overlays = arg != "off"
                case "parent":  // its Parent menu's item ("" the root)
                    if let id = s.selection.first {
                        m.setSceneParent(id, to: arg)
                    }
                default: break
                }
                try? await Task.sleep(for: .milliseconds(400))
                let o = s.selection.first.flatMap { s.plan.object($0) }
                func f3(_ v: SIMD3<Double>) -> String {
                    String(format: "%.3f,%.3f,%.3f", v.x, v.y, v.z)
                }
                let t = o.map { $0.transform(at: s.frame) }
                let boxes = InfoFieldFrames.frames.keys
                    .filter { $0.hasPrefix("scene-") }.sorted()
                    .map { k in "\(k.dropFirst(6))="
                        + (ValtzApp.infoField(k, in: win, prefix: "")?
                            .stringValue ?? "?") }
                    .joined(separator: ",")
                let focus = (win?.firstResponder as? NSTextView).flatMap {
                    ($0.delegate as? NSTextField)?.accessibilityIdentifier()
                } ?? "-"
                let lens = o.map { String(format: "%.2fmm/%.1fmm/f%.2f/yfov%.2f",
                                          $0.lens.focal, $0.lens.sensorWidth,
                                          $0.lens.fStop, $0.cameraFov) } ?? "-"
                let light = o.map { o in
                    let z = o.lightSize
                    return "\(o.lightType):\(f3(o.lightColor)):p\(o.lightPower)"
                        + ":r\(z.radius):a\(z.angle):spot\(z.spotAngle)/\(z.spotBlend)"
                        + ":\(z.shape)\(z.size)x\(z.sizeY)"
                } ?? "-"
                print("snapshot: scene3d-info \(kv[0]) \(arg) "
                      + "frame=\(Int(s.plan.frameSize.x))x\(Int(s.plan.frameSize.y)) "
                      + "overlays=\(s.overlays) "
                      + "id=\(o?.id ?? "-") t=\(t.map { f3($0.t) } ?? "-") "
                      + "r=\(t.map { f3($0.r) } ?? "-") "
                      + "s=\(t.map { f3($0.s) } ?? "-") "
                      + "parent=\(o?.parent ?? "-") keyed=\(o?.keyed ?? false) "
                      + "lens=\(lens) light=\(light) "
                      + "boxes=\(boxes) focus=\(focus) "
                      + "undo=\(m.document.undo ?? "-")")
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
            case "import":
                // "import:<file>": a mesh or a cloud brought into Assets
                // (waited for), as a drop from the Finder brings one.
                let url = URL(fileURLWithPath: arg)
                _ = m.importFiles([url])
                for _ in 0..<100 where m.asset(forFile: url) == nil {
                    try? await Task.sleep(for: .milliseconds(100))
                }
                print("snapshot: scene3d-import \(arg) asset=\(m.asset(forFile: url)?.id ?? "-")")
                continue
            case "dropasset", "dropfile", "listed", "timeline", "rows",
                 "tlselect", "tlfold", "tlseek":
                // The Edit side of a 3-D composition: an asset of the
                // list ("dropasset:<name>") or a file ("dropfile:<path>")
                // dropped on the stage; what Assets lists; the timeline
                // in the prompt's place ("timeline:open|close") and its
                // rows, a header pressed, a fold, the ruler -- each
                // printing `snapshot: scene3d-edit <step> listed= rows=
                // selection= frame=`.
                let tm = m.sceneTimelineActions
                switch kv[0] {
                case "dropasset":
                    if let a = m.assets.first(where: { $0.name == arg }) {
                        _ = m.dropAssetOnStage(a.id)
                    }
                case "dropfile":
                    _ = m.dropFilesOnStage([URL(fileURLWithPath: arg)])
                    try? await Task.sleep(for: .seconds(2))
                case "timeline": m.showTimeline(arg != "close")
                case "tlselect": tm.select(arg)
                case "tlfold": tm.toggleFolded(arg)
                case "tlseek": tm.seek(Int(arg) ?? 0)
                default: break
                }
                try? await Task.sleep(for: .milliseconds(400))
                let listed = m.listedAssets.map { "\($0.name):\($0.kind)" }
                    .joined(separator: ",")
                let rows = m.timelineModel.rows.map { r in
                    String(repeating: ">", count: r.depth) + r.id
                        + (r.opens ? (r.folded ? "+" : "-") : "")
                        + (r.keys.isEmpty ? "" : ":k\(r.keys.count)")
                }.joined(separator: ",")
                print("snapshot: scene3d-edit \(kv[0]) \(arg) "
                      + "open=\(m.timelineOpen) scene=\(m.timelineModel.scene) "
                      + "listed=\(listed) rows=\(rows) "
                      + "selection=\(s.selection.sorted().joined(separator: ",")) "
                      + "frame=\(Int(s.frame)) banner=\(m.banner ?? "-")")
                continue
            default:
                break
            }
            try? await Task.sleep(for: .milliseconds(300))
            line(step)
        }
    }
}
