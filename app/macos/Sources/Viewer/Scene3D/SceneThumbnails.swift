import AppKit
import SwiftUI

/// A 3-D asset's THUMBNAIL (DESIGN §6c): the core draws pictures and
/// clips, never a GLB or a cloud -- so the app's own renderer draws a
/// scene, a mesh or a cloud offscreen, from Blender's three-quarter view
/// framed on everything, rendered shading, and keeps the picture by the
/// asset and its version for the run.
@MainActor
final class SceneThumbnails {
    static let shared = SceneThumbnails()

    private var renderer: SceneRenderer?
    private var made: [String: CGImage] = [:]

    /// Its picture, `pixels` on its long side (drawn once a version).
    func image(for a: AssetDTO, model: AppModel,
               pixels: Int = 512) -> CGImage? {
        let key = "\(a.id)-\(a.head)-\(pixels)"
        if let i = made[key] { return i }
        if renderer == nil { renderer = SceneRenderer() }
        guard let renderer else { return nil }
        let s = SceneViewState()
        s.load(model, asset: a.id)
        guard s.problem == nil, !s.plan.objects.isEmpty else { return nil }
        s.shading = .rendered
        s.frameAll()
        let side = CGFloat(pixels)
        let img = renderer.picture(s.frameState(aspect: 1, helpers: false),
                                   size: CGSize(width: side, height: side))
        if let img { made[key] = img }
        renderer.forget(except: [])
        return img
    }
}
