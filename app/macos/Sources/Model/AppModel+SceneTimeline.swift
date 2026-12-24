import SwiftUI

/// The timeline while a 3-D composition is on the stage (DESIGN §6c): its
/// OBJECTS as rows -- each under its parent, set in as a folder's layers
/// are, folded shut by the fold before a parent's name -- each with its
/// own keys across the scene's frames. A press on a header selects the
/// object in the viewport (⌘ or ⇧ in or out of the selection), its eye
/// shows or hides it; the ruler and the tracks scrub the scene's frame;
/// the transport plays the scene. Nothing of the layers' (moving, cutting,
/// naming, menus, drops) applies.
extension AppModel {
    /// The timeline shows the 3-D composition on the stage.
    var sceneTimelineShown: Bool {
        scene3D.active && sceneOnStage && !genMode
    }

    var sceneTimelineModel: TimelineModel {
        let s = scene3D
        var m = TimelineModel()
        m.scene = true
        m.readOnly = true
        m.nameWidth = timelineNameWidth
        m.rate = s.plan.frameRate
        m.frames = max(1, s.plan.frames)
        m.playhead = min(m.frames, max(0, Int(s.frame)))
        m.zoom = timelineZoom
        m.selected = s.selection.count == 1 ? s.selection.first!
            : TimelineModel.noLayer
        if s.selection.count > 1 { m.chosen = s.selection }
        let objects = s.plan.objects
        let ids = Set(objects.map(\.id))
        var children: [String: [ScenePlan.Object]] = [:]
        for o in objects {
            // A parent that is gone: the root, as the core reads it.
            let p = ids.contains(o.parent) ? o.parent : ""
            children[p, default: []].append(o)
        }
        var ev: Set<Int> = [0, m.frames]
        func walk(_ parent: String, _ level: Int) {
            for o in children[parent] ?? [] {
                let kids = !(children[o.id] ?? []).isEmpty
                var r = TimelineRow(id: o.id, title: o.name, kind: .object,
                                    visible: o.visible, start: 0, end: nil,
                                    keys: [], cuttable: false)
                r.level = level
                r.opens = kids
                r.folded = kids && s.folded.contains(o.id)
                r.glyph = Self.sceneGlyph(o)
                // One key alone is its still place, no key on the time.
                if o.keyed || o.keys.count > 1 {
                    r.keys = o.keys.map(\.frame)
                    r.movable = Set(r.keys)
                    for (a, b) in zip(o.keys, o.keys.dropFirst())
                        where a.value != b.value {
                        r.ways[a.frame] = a.interp == .hold ? .jumps
                                                            : .moves
                    }
                    ev.formUnion(r.keys.filter { $0 <= m.frames })
                }
                m.rows.append(r)
                if kids && !r.folded { walk(o.id, level + 1) }
            }
        }
        walk("", 0)
        m.events = ev.sorted()
        if searchTarget == .layers, !searchMatches.isEmpty {
            m.found = searchMatchSet
            m.foundCurrent = searchCurrentId
        }
        return m
    }

    /// What a 3-D object is, as a symbol before its name.
    static func sceneGlyph(_ o: ScenePlan.Object) -> String {
        switch o.kind {
        case "camera": "video"
        case "light": "lightbulb"
        case "mesh": "cube.transparent"
        case "gaussians": "aqi.medium"
        case "primitive":
            switch o.shape {
            case "sphere": "circle"
            case "cylinder": "cylinder"
            case "cone": "cone"
            case "capsule": "capsule"
            default: "cube"
            }
        default: "move.3d"
        }
    }

    var sceneTimelineActions: TimelineActions {
        let s = scene3D
        var a = TimelineActions()
        a.seek = { [weak self] f in self?.sceneTimelineSeek(f) }
        a.select = { id in s.selection = [id] }
        a.extendSelection = { id in
            if s.selection.contains(id) {
                s.selection.remove(id)
            } else {
                s.selection.insert(id)
            }
        }
        a.toggleVisible = { [weak self] id in
            guard let self, self.sceneEditable,
                  let o = s.plan.object(id) else { return }
            s.edit(self, ["op": "set", "id": id, "visible": !o.visible])
        }
        a.toggleFolded = { id in
            if s.folded.contains(id) {
                s.folded.remove(id)
            } else {
                s.folded.insert(id)
            }
        }
        a.zoom = { [weak self] z in self?.zoomTimeline(to: z) }
        a.setNameWidth = { [weak self] w in self?.setTimelineNameWidth(w) }
        return a
    }

    /// The scene's frame set from the timeline: paused there.
    func sceneTimelineSeek(_ f: Int) {
        let s = scene3D
        s.playing = false
        s.frame = Double(min(max(0, s.plan.frames - 1), max(0, f)))
    }

    /// |< and >| on the scene: the key, start or end before or after.
    func sceneTimelineEvent(next: Bool) {
        let m = sceneTimelineModel
        let here = Int(scene3D.frame)
        let to = next ? m.events.first { $0 > here }
                      : m.events.last { $0 < here }
        if let to { sceneTimelineSeek(to) }
    }
}
