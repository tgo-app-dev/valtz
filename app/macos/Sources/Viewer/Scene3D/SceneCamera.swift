import Foundation
import simd

/// How the viewport looks at a scene (DESIGN §6c): Blender's orbit view
/// -- a point it turns about, how far, from what side -- perspective or
/// orthographic; or THROUGH the scene's camera (its place and lens).
struct SceneViewCamera: Equatable {
    var target = SIMD3<Double>(0, 0, 0)
    var distance = 17.0
    var yaw = -50.0          // degrees about Z from +X: the eye's side
    var pitch = 25.0         // degrees above the floor
    var fov = 39.6           // vertical, degrees (Blender's 50 mm)
    var ortho = false

    /// Blender's start, looking at the starter's cube.
    static let start = SceneViewCamera()

    var eye: SIMD3<Double> {
        let y = yaw * .pi / 180, p = pitch * .pi / 180
        return target + distance * SIMD3(cos(p) * cos(y), cos(p) * sin(y),
                                         sin(p))
    }

    /// The view's turn alone: what the axis gizmo draws.
    var rotation: simd_double3x3 {
        let v = Self.lookAt(eye: eye, target: target)
        return simd_double3x3(SIMD3(v[0].x, v[0].y, v[0].z),
                              SIMD3(v[1].x, v[1].y, v[1].z),
                              SIMD3(v[2].x, v[2].y, v[2].z))
    }

    func view() -> simd_double4x4 { Self.lookAt(eye: eye, target: target) }

    func projection(aspect: Double) -> simd_double4x4 {
        if ortho {
            let h = distance * tan(fov * .pi / 360)
            return Self.orthographic(halfHeight: h, aspect: aspect,
                                     near: -1000, far: 1000)
        }
        return Self.perspective(fovy: fov, aspect: aspect,
                                near: max(0.01, distance / 1000),
                                far: max(1000, distance * 100))
    }

    /// The units a pixel is, ortho: the view's height over its pixels.
    func orthoHeight() -> Double { 2 * distance * tan(fov * .pi / 360) }

    // A right-handed look: the eye's -Z toward the target, Z up (or Y
    // where it looks straight down or up).
    static func lookAt(eye: SIMD3<Double>,
                       target: SIMD3<Double>,
                       up: SIMD3<Double> = SIMD3(0, 0, 1)) -> simd_double4x4 {
        var f = target - eye
        let len = simd_length(f)
        f = len > 0 ? f / len : SIMD3(0, 1, 0)
        var u = up
        if abs(simd_dot(f, u)) > 0.999 { u = SIMD3(0, 1, 0) }
        let s = simd_normalize(simd_cross(f, u))
        let t = simd_cross(s, f)
        return simd_double4x4(rows: [
            SIMD4(s, -simd_dot(s, eye)),
            SIMD4(t, -simd_dot(t, eye)),
            SIMD4(-f, simd_dot(f, eye)),
            SIMD4(0, 0, 0, 1)])
    }

    static func perspective(fovy: Double, aspect: Double, near: Double,
                            far: Double) -> simd_double4x4 {
        let y = 1 / tan(fovy * .pi / 360)
        let x = y / max(1e-6, aspect)
        let z = far / (near - far)
        // Metal's clip space: depth 0...1.
        return simd_double4x4(rows: [
            SIMD4(x, 0, 0, 0),
            SIMD4(0, y, 0, 0),
            SIMD4(0, 0, z, z * near),
            SIMD4(0, 0, -1, 0)])
    }

    static func orthographic(halfHeight h: Double, aspect: Double,
                             near: Double, far: Double) -> simd_double4x4 {
        let w = h * aspect
        return simd_double4x4(rows: [
            SIMD4(1 / w, 0, 0, 0),
            SIMD4(0, 1 / h, 0, 0),
            SIMD4(0, 0, 1 / (near - far), near / (near - far)),
            SIMD4(0, 0, 0, 1)])
    }

    /// The camera looking along an axis (Blender's numpad views): `axis`
    /// the side it looks FROM ("x" "-x" "y" "-y" "z" "-z").
    mutating func look(from axis: String) {
        switch axis {
        case "x": yaw = 0; pitch = 0
        case "-x": yaw = 180; pitch = 0
        case "y": yaw = 90; pitch = 0
        case "-y": yaw = -90; pitch = 0
        case "z": pitch = 90
        case "-z": pitch = -90
        default: break
        }
    }

    /// Looking from `eye` along `forward` with a lens of `yfov`, turning
    /// about the point `focus` ahead (a photo's camera: the picture as it
    /// was taken, an orbit about what it shows).
    mutating func look(from eye: SIMD3<Double>, along forward: SIMD3<Double>,
                       yfov: Double, focus: Double) {
        let f = simd_normalize(forward)
        target = eye + f * focus
        distance = focus
        pitch = asin(max(-1, min(1, -f.z))) * 180 / .pi
        yaw = atan2(-f.y, -f.x) * 180 / .pi
        fov = yfov
        ortho = false
    }

    /// Framed on `bounds` (the world's): its middle the target, far enough
    /// to see it whole.
    mutating func frame(lo: SIMD3<Double>, hi: SIMD3<Double>) {
        target = (lo + hi) / 2
        let radius = max(0.05, simd_length(hi - lo) / 2)
        distance = radius / sin(fov * .pi / 360) * 1.05
    }
}

/// A scene camera's view: its world matrix (looking down its -Z, +Y up)
/// and its lens.
struct SceneLens {
    var view: simd_double4x4
    var eye: SIMD3<Double>
    var fov: Double
    var ortho: Bool
    var orthoHeight: Double
    var near: Double
    var far: Double

    func projection(aspect: Double) -> simd_double4x4 {
        ortho ? SceneViewCamera.orthographic(halfHeight: orthoHeight / 2,
                                             aspect: aspect, near: near,
                                             far: far)
            : SceneViewCamera.perspective(fovy: fov, aspect: aspect,
                                          near: near, far: far)
    }
}
