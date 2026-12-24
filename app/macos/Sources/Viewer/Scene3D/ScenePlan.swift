import Foundation
import simd

/// A 3-D composition as the viewport draws it (DESIGN §6c): the core's
/// scene_plan read -- each object, its keys, what it is, its decoded
/// mesh's or cloud's file in the managed cache. Placed here frame by
/// frame (the keys are evaluated as the core's media::Keyed does: held,
/// linear, a spline), so playback asks the core nothing.
struct ScenePlan: Equatable {
    struct Transform: Equatable {
        var t = SIMD3<Double>(0, 0, 0)
        var r = SIMD3<Double>(0, 0, 0)   // degrees, Euler XYZ
        var s = SIMD3<Double>(1, 1, 1)
    }

    struct Key: Equatable {
        var frame: Int
        var value: Transform
        var interp: KeyInterp
    }

    struct Lens: Equatable {
        var focal = 50.0        // mm
        var sensorWidth = 36.0  // mm
        var fStop = 2.8
    }

    struct LightSize: Equatable {
        var radius = 0.1        // m: a point's, a spot's
        var angle = 0.526       // degrees: a sun's
        var spotAngle = 45.0    // degrees, the cone's whole angle
        var spotBlend = 0.15
        var shape = "square"    // an area's: square rectangle disk ellipse
        var size = 1.0          // m
        var sizeY = 1.0
    }

    struct Object: Equatable, Identifiable {
        var id: String
        var name: String
        var parent: String
        var kind: String          // group mesh gaussians primitive camera light
        var visible: Bool
        var keyed: Bool
        var keys: [Key]
        var bounds: (lo: SIMD3<Double>, hi: SIMD3<Double>)?
        var meshPath: String?
        var triangles: Int
        var splatPath: String?
        var splatCount: Int
        var shape: String         // a primitive's
        var cameraFov: Double     // degrees (vertical)
        var cameraOrtho: Bool
        var cameraOrthoHeight: Double
        var cameraNear: Double
        var cameraFar: Double
        var lightType: String
        var lightColor: SIMD3<Double>
        var lightPower: Double
        /// What Information shows and sets (DESIGN §6c): a camera's lens,
        /// a light's size -- as the core's IR has them.
        var lens = Lens()
        var lightSize = LightSize()
        var baseColor: SIMD4<Double>?
        var metallic: Double
        var roughness: Double
        /// Its material's own light (a three.js MeshBasicMaterial's
        /// colour: unlit), with `baseColor`.
        var emissive = SIMD3<Double>(repeating: 0)
        var missing: Bool
        var sourceName: String?
        /// Seen from inside alone -- a program's sky dome, a room: not
        /// framed or picked from outside.
        var backdrop = false
        /// A SHADED object's parts (SceneShaded.swift), by its mesh's
        /// parts: each its program's material and its uniforms' values;
        /// nil a part drawn by its colour.
        var shading: [ShadedPart?] = []

        static func == (a: Object, b: Object) -> Bool {
            a.id == b.id && a.name == b.name && a.parent == b.parent
                && a.kind == b.kind && a.visible == b.visible
                && a.keyed == b.keyed && a.keys == b.keys
                && a.meshPath == b.meshPath && a.splatPath == b.splatPath
                && a.shape == b.shape && a.cameraFov == b.cameraFov
                && a.cameraOrtho == b.cameraOrtho
                && a.lightType == b.lightType
                && a.lightColor == b.lightColor
                && a.lightPower == b.lightPower
                && a.lens == b.lens && a.lightSize == b.lightSize
                && a.cameraOrthoHeight == b.cameraOrthoHeight
                && a.baseColor == b.baseColor && a.missing == b.missing
                && a.backdrop == b.backdrop
                && a.shading.map { $0?.material }
                    == b.shading.map { $0?.material }
        }

        /// Its place relative to its parent at `frame`.
        func transform(at frame: Double) -> Transform {
            guard let first = keys.first else { return Transform() }
            if frame <= Double(first.frame) { return first.value }
            guard let last = keys.last, frame < Double(last.frame) else {
                return keys.last!.value
            }
            let b = keys.firstIndex { Double($0.frame) > frame }!
            let a = b - 1
            let ka = keys[a], kb = keys[b]
            if frame == Double(ka.frame) { return ka.value }
            let span = Double(kb.frame - ka.frame)
            let t = (frame - Double(ka.frame)) / span
            switch ka.interp {
            case .hold:
                return ka.value
            case .linear:
                return Self.lerp(ka.value, kb.value, t)
            case .spline:
                break
            }
            var hp: Double? = nil, hn: Double? = nil
            var p = ka.value, n = kb.value
            if a > 0, keys[a - 1].interp != .hold {
                hp = Double(ka.frame - keys[a - 1].frame)
                p = keys[a - 1].value
            }
            if b + 1 < keys.count, kb.interp != .hold {
                hn = Double(keys[b + 1].frame - kb.frame)
                n = keys[b + 1].value
            }
            func s(_ pp: Double, _ aa: Double, _ bb: Double,
                   _ nn: Double) -> Double {
                keySpline(pp, aa, bb, nn, t: t, h: span, hp: hp, hn: hn)
            }
            func v(_ pp: SIMD3<Double>, _ aa: SIMD3<Double>,
                   _ bb: SIMD3<Double>, _ nn: SIMD3<Double>) -> SIMD3<Double> {
                SIMD3(s(pp.x, aa.x, bb.x, nn.x), s(pp.y, aa.y, bb.y, nn.y),
                      s(pp.z, aa.z, bb.z, nn.z))
            }
            return Transform(t: v(p.t, ka.value.t, kb.value.t, n.t),
                             r: v(p.r, ka.value.r, kb.value.r, n.r),
                             s: v(p.s, ka.value.s, kb.value.s, n.s))
        }

        static func lerp(_ a: Transform, _ b: Transform,
                         _ t: Double) -> Transform {
            Transform(t: a.t + (b.t - a.t) * t, r: a.r + (b.r - a.r) * t,
                      s: a.s + (b.s - a.s) * t)
        }
    }

    var asset = ""
    var name = ""
    var rate = 24.0
    /// The rate as a fraction: the scrubber's timecode.
    var frameRate = FrameRate.fallback
    var frames = 250
    var animated = false
    var background = SIMD3<Double>(0.05, 0.05, 0.05)
    var camera = ""
    /// Its FRAME (DESIGN §6c), in pixels: what the scene's camera sees.
    var frameSize = SIMD2<Double>(1920, 1280)
    var frameAspect: Double { frameSize.x / max(1, frameSize.y) }
    var objects: [Object] = []
    /// The programs its shaded objects are drawn with, by material.
    var programs: [String: ShadedProgram] = [:]
    /// Where the viewport opens: the camera a cloud was made from (a
    /// photo's), its eye, its view, its lens, how far ahead the scene is.
    struct ViewFrom: Equatable {
        var eye: SIMD3<Double>
        var forward: SIMD3<Double>
        var yfov: Double
        var focus: Double
    }
    var viewFrom: ViewFrom?

    func object(_ id: String) -> Object? { objects.first { $0.id == id } }

    /// Its place in the world at `frame`: its parents' on its own; a
    /// place being dragged (`override`) in its own's.
    func world(_ id: String, at frame: Double,
               override: [String: Transform] = [:]) -> simd_double4x4 {
        var m = matrix_identity_double4x4
        var seen = Set<String>()
        var at = object(id)
        while let o = at, seen.insert(o.id).inserted {
            m = Self.matrix(override[o.id] ?? o.transform(at: frame)) * m
            at = o.parent.isEmpty ? nil : object(o.parent)
        }
        return m
    }

    /// The core's media::matrix: scaled, turned X then Y then Z, moved.
    static func matrix(_ t: Transform) -> simd_double4x4 {
        let rad = t.r * .pi / 180
        let cx = cos(rad.x), sx = sin(rad.x)
        let cy = cos(rad.y), sy = sin(rad.y)
        let cz = cos(rad.z), sz = sin(rad.z)
        let r0 = SIMD3(cy * cz, cy * sz, -sy)
        let r1 = SIMD3(sx * sy * cz - cx * sz, sx * sy * sz + cx * cz,
                       sx * cy)
        let r2 = SIMD3(cx * sy * cz + sx * sz, cx * sy * sz - sx * cz,
                       cx * cy)
        return simd_double4x4(columns: (
            SIMD4(r0 * t.s.x, 0), SIMD4(r1 * t.s.y, 0), SIMD4(r2 * t.s.z, 0),
            SIMD4(t.t, 1)))
    }

    /// A matrix of no shear taken apart (the core's media::transform_of).
    static func transform(of m: simd_double4x4) -> Transform {
        var t = Transform()
        t.t = SIMD3(m[3].x, m[3].y, m[3].z)
        var sx = simd_length(SIMD3(m[0].x, m[0].y, m[0].z))
        let sy = simd_length(SIMD3(m[1].x, m[1].y, m[1].z))
        let sz = simd_length(SIMD3(m[2].x, m[2].y, m[2].z))
        let u = simd_double3x3(SIMD3(m[0].x, m[0].y, m[0].z),
                               SIMD3(m[1].x, m[1].y, m[1].z),
                               SIMD3(m[2].x, m[2].y, m[2].z))
        if u.determinant < 0 { sx = -sx }
        t.s = SIMD3(sx, sy, sz)
        func r(_ row: Int, _ col: Int) -> Double {
            let s = col == 0 ? sx : col == 1 ? sy : sz
            return s == 0 ? 0 : m[col][row] / s
        }
        let sn = min(1, max(-1, -r(2, 0)))
        t.r.y = asin(sn) * 180 / .pi
        if abs(sn) < 0.999999 {
            t.r.x = atan2(r(2, 1), r(2, 2)) * 180 / .pi
            t.r.z = atan2(r(1, 0), r(0, 0)) * 180 / .pi
        } else {
            t.r.x = 0
            t.r.z = atan2(-r(0, 1), r(1, 1)) * 180 / .pi
        }
        return t
    }

    /// Read from the core's reply.
    static func read(_ j: [String: Any], asset: String) -> ScenePlan {
        var p = ScenePlan()
        p.asset = asset
        p.name = j["name"] as? String ?? ""
        if let r = j["rate"] as? [NSNumber], r.count == 2,
           r[1].doubleValue > 0 {
            p.rate = r[0].doubleValue / r[1].doubleValue
            p.frameRate = FrameRate(num: r[0].intValue, den: r[1].intValue)
        }
        p.frames = (j["frames"] as? NSNumber)?.intValue ?? 250
        p.animated = j["animated"] as? Bool ?? false
        if let b = j["background"] as? [NSNumber], b.count == 3 {
            p.background = SIMD3(b[0].doubleValue, b[1].doubleValue,
                                 b[2].doubleValue)
        }
        p.camera = j["camera"] as? String ?? ""
        if let f = j["frame"] as? [NSNumber], f.count == 2,
           f[0].doubleValue > 0, f[1].doubleValue > 0 {
            p.frameSize = SIMD2(f[0].doubleValue, f[1].doubleValue)
        }
        if let v = j["view_from"] as? [String: Any],
           let e = v["eye"] as? [Double], e.count == 3,
           let f = v["forward"] as? [Double], f.count == 3 {
            p.viewFrom = ViewFrom(
                eye: SIMD3(e[0], e[1], e[2]),
                forward: simd_normalize(SIMD3(f[0], f[1], f[2])),
                yfov: (v["yfov"] as? Double) ?? 39.6,
                focus: max(0.01, (v["focus"] as? Double) ?? 1))
        }
        func v3(_ a: Any?, _ d: SIMD3<Double>) -> SIMD3<Double> {
            guard let a = a as? [NSNumber], a.count == 3 else { return d }
            return SIMD3(a[0].doubleValue, a[1].doubleValue, a[2].doubleValue)
        }
        func num(_ a: Any?, _ d: Double) -> Double {
            (a as? NSNumber)?.doubleValue ?? d
        }
        for o in j["objects"] as? [[String: Any]] ?? [] {
            var keys: [Key] = []
            for k in o["keys"] as? [[String: Any]] ?? [] {
                let t = Transform(t: v3(k["t"], .zero), r: v3(k["r"], .zero),
                                  s: v3(k["s"], .one))
                keys.append(Key(
                    frame: (k["frame"] as? NSNumber)?.intValue ?? 0,
                    value: t,
                    interp: KeyInterp(rawValue: k["interp"] as? String
                                      ?? "linear") ?? .linear))
            }
            var bounds: (SIMD3<Double>, SIMD3<Double>)?
            if let b = o["bounds"] as? [NSNumber], b.count == 6 {
                bounds = (SIMD3(b[0].doubleValue, b[1].doubleValue,
                                b[2].doubleValue),
                          SIMD3(b[3].doubleValue, b[4].doubleValue,
                                b[5].doubleValue))
            }
            let mesh = o["mesh"] as? [String: Any]
            let splats = o["splats"] as? [String: Any]
            let prim = o["primitive"] as? [String: Any]
            let cam = o["camera"] as? [String: Any]
            let light = o["light"] as? [String: Any]
            let mat = o["material_values"] as? [String: Any]
            var base: SIMD4<Double>?
            if let c = mat?["base_color"] as? [NSNumber], c.count == 4 {
                base = SIMD4(c[0].doubleValue, c[1].doubleValue,
                             c[2].doubleValue, c[3].doubleValue)
            }
            p.objects.append(Object(
                id: o["id"] as? String ?? "",
                name: o["name"] as? String ?? "",
                parent: o["parent"] as? String ?? "",
                kind: o["kind"] as? String ?? "group",
                visible: o["visible"] as? Bool ?? true,
                keyed: o["keyed"] as? Bool ?? false,
                keys: keys,
                bounds: bounds,
                meshPath: mesh?["path"] as? String,
                triangles: (mesh?["triangles"] as? NSNumber)?.intValue ?? 0,
                splatPath: splats?["path"] as? String,
                splatCount: (splats?["count"] as? NSNumber)?.intValue ?? 0,
                shape: prim?["shape"] as? String ?? "",
                cameraFov: (cam?["yfov"] as? NSNumber)?.doubleValue ?? 39.6,
                cameraOrtho: cam?["ortho"] as? Bool ?? false,
                cameraOrthoHeight: (cam?["ortho_height"] as? NSNumber)?
                    .doubleValue ?? 6,
                cameraNear: (cam?["znear"] as? NSNumber)?.doubleValue ?? 0.1,
                cameraFar: (cam?["zfar"] as? NSNumber)?.doubleValue ?? 1000,
                lightType: light?["type"] as? String ?? "point",
                lightColor: v3(light?["color"], .one),
                lightPower: (light?["power"] as? NSNumber)?.doubleValue
                    ?? 1000,
                lens: Lens(
                    focal: num(cam?["focal_length"], 50),
                    sensorWidth: num(cam?["sensor_width"], 36),
                    fStop: num(cam?["f_stop"], 2.8)),
                lightSize: LightSize(
                    radius: num(light?["radius"], 0.1),
                    angle: num(light?["angle"], 0.526),
                    spotAngle: num(light?["spot_angle"], 45),
                    spotBlend: num(light?["spot_blend"], 0.15),
                    shape: light?["shape"] as? String ?? "square",
                    size: num(light?["size"], 1),
                    sizeY: num(light?["size_y"], 1)),
                baseColor: base,
                metallic: (mat?["metallic"] as? NSNumber)?.doubleValue ?? 0,
                roughness: (mat?["roughness"] as? NSNumber)?.doubleValue
                    ?? 0.5,
                emissive: v3(mat?["emissive"], .zero),
                missing: o["missing"] as? Bool ?? false,
                sourceName: o["source_name"] as? String,
                backdrop: o["backdrop"] as? Bool ?? false,
                shading: ((o["shading"] as? [String: Any])?["parts"]
                          as? [Any] ?? []).map { ShadedPart.read($0) }))
        }
        for (k, v) in j["programs"] as? [String: Any] ?? [:] {
            if let d = v as? [String: Any], let prog = ShadedProgram.read(d) {
                p.programs[k] = prog
            }
        }
        return p
    }
}

extension ScenePlan.Object {
    /// Its bounds in its own frame: given, or a point.
    var ownBounds: (lo: SIMD3<Double>, hi: SIMD3<Double>) {
        if let b = bounds { return b }
        let r = kind == "camera" || kind == "light" ? 0.5 : 0.25
        return (SIMD3(repeating: -r), SIMD3(repeating: r))
    }
}
