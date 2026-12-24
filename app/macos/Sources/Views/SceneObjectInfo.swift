import SwiftUI

/// Information on the 3-D composition's SELECTED OBJECT (DESIGN §6c,
/// §10a Information), as Blender's Object and Data properties: its
/// TRANSFORM -- location, rotation, scale, each along X / Y / Z, relative
/// to its parent, at the frame shown -- its PARENT, and what it is: a
/// camera's LENS (focal length and sensor width in millimetres, f-stop),
/// a light's TYPE (point, sun, spot, area), colour, power and size. Each
/// change one scene op, one command; a keyed object's place keys the
/// frame shown, as a drag in the viewport does.
struct SceneObjectSection: View {
    @Bindable var model: AppModel
    let object: ScenePlan.Object
    /// Labels in one column, the boxes after them.
    static let labelWidth: CGFloat = 62
    /// A light's colour as it is being picked, sent once it rests.
    @State private var pendingColor: Color?
    @State private var colorTask: Task<Void, Never>?

    private var s: SceneViewState { model.scene3D }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            // Which object: its name and what it is.
            HStack(alignment: .firstTextBaseline, spacing: 6) {
                InfoBadge(text: Self.kindWord(object))
                Text(verbatim: object.name)
                    .font(.system(size: 12, weight: .semibold))
                    .lineLimit(1)
                    .truncationMode(.middle)
            }
            transform
            parent
            if object.kind == "camera" { lens }
            if object.kind == "light" { light }
        }
    }

    /// What it is, in a word: its badge.
    static func kindWord(_ o: ScenePlan.Object) -> LocalizedStringKey {
        switch o.kind {
        case "camera": "Camera"
        case "light": "scene.light"
        case "mesh": "Mesh"
        case "gaussians": "Gaussians"
        case "primitive": "Primitive"
        default: "Empty"
        }
    }

    // MARK: Transform

    /// Where it is now: a place being dragged, else its keys at the frame.
    private var now: ScenePlan.Transform {
        s.overrides[object.id] ?? object.transform(at: s.frame)
    }

    private var transform: some View {
        let t = now
        return VStack(alignment: .leading, spacing: 6) {
            title("Transform")
            Grid(alignment: .leading, horizontalSpacing: 4,
                 verticalSpacing: 6) {
                GridRow {
                    Color.clear.frame(width: 1, height: 1)
                        .gridCellUnsizedAxes([.horizontal, .vertical])
                    ForEach(["X", "Y", "Z"], id: \.self) { a in
                        Text(verbatim: a)
                            .font(.system(size: 10))
                            .foregroundStyle(.secondary)
                            .frame(maxWidth: .infinity)
                    }
                }
                axes("Location", t.t, decimals: 3, ident: "loc") { v in
                    var n = now
                    n.t = v
                    place(n)
                }
                axes("Rotation", t.r, decimals: 1, ident: "rot") { v in
                    var n = now
                    n.r = v
                    place(n)
                }
                axes("scene.scale", t.s, decimals: 3, ident: "scale") { v in
                    var n = now
                    n.s = v
                    place(n)
                }
            }
            note(object.keyed
                 ? "Relative to its parent: metres, degrees (X, then Y, then Z). It is keyed: a change keys the frame shown."
                 : "Relative to its parent: metres, degrees (X, then Y, then Z).")
        }
    }

    private func axes(_ label: LocalizedStringKey, _ v: SIMD3<Double>,
                      decimals: Int, ident: String,
                      set: @escaping (SIMD3<Double>) -> Void) -> some View {
        GridRow {
            rowLabel(label)
            ForEach(0..<3, id: \.self) { i in
                PixelField(axis: "", value: v[i], width: 58,
                           accessibility: LocalizedStringKey(
                               ["X", "Y", "Z"][i]),
                           ident: "scene-\(ident)-\(["x", "y", "z"][i])",
                           decimals: decimals) { x in
                    var n = v
                    n[i] = x
                    set(n)
                }
            }
        }
    }

    private func place(_ t: ScenePlan.Transform) {
        guard model.sceneEditable else { return }
        s.edit(model, ["op": "place", "id": object.id,
                       "frame": Int(s.frame),
                       "transform": ["t": [t.t.x, t.t.y, t.t.z],
                                     "r": [t.r.x, t.r.y, t.r.z],
                                     "s": [t.s.x, t.s.y, t.s.z]]])
    }

    // MARK: Parent

    /// What it may be put under: anything not itself nor under it.
    private var parents: [CapsuleMenu.Item] {
        var under: Set<String> = [object.id]
        for o in s.plan.objects where under.contains(o.parent) {
            under.insert(o.id)   // parents come before their children
        }
        var items = [CapsuleMenu.Item(value: "",
                                      label: String(localized: "None"),
                                      divider: true)]
        for o in s.plan.objects where !under.contains(o.id) {
            items.append(.init(value: o.id, label: o.name))
        }
        return items
    }

    private var parent: some View {
        VStack(alignment: .leading, spacing: 6) {
            title("Parent")
            HStack(spacing: 8) {
                CapsuleMenu(title: String(localized: "Parent"),
                            items: parents, selection: object.parent,
                            width: 180) { id in
                    model.setSceneParent(object.id, to: id)
                }
                .help("The object it moves with: its place is kept where it is in the world, then read relative to the parent")
            }
        }
    }

    // MARK: Lens

    private var lens: some View {
        let l = object.lens
        return VStack(alignment: .leading, spacing: 6) {
            title("Lens")
            Grid(alignment: .leadingFirstTextBaseline,
                 horizontalSpacing: 6, verticalSpacing: 6) {
                number("Focal Length", l.focal, unit: "mm", least: 1,
                       ident: "focal") { camera(["focal_length": $0]) }
                number("Sensor Width", l.sensorWidth, unit: "mm",
                       least: 1, most: 100, ident: "sensor") {
                    camera(["sensor_width": $0])
                }
                number("F-Stop", l.fStop, unit: "", least: 0.5, most: 128,
                       ident: "fstop", prefix: "f/") {
                    camera(["f_stop": $0])
                }
            }
            note(object.cameraOrtho
                 ? "It looks orthographically: the focal length is kept for when it does not."
                 : "Measured on the scene's frame, the sensor across its longer side: on a 3:2 frame 36 mm is a 36 x 24 full-frame camera. A new sensor or frame keeps the focal length, as a camera's.")
        }
    }

    private func camera(_ fields: [String: Any]) {
        s.edit(model, ["op": "set", "id": object.id, "camera": fields])
    }

    // MARK: Light

    private static let types: [(String, LocalizedStringKey)] = [
        ("point", "Point"), ("sun", "Sun"), ("spot", "scene.spot"),
        ("area", "Area"),
    ]

    private var light: some View {
        let z = object.lightSize
        let type = object.lightType
        return VStack(alignment: .leading, spacing: 6) {
            title("scene.light")
            GlassSegments(
                items: Self.types.map {
                    GlassSegment(value: $0.0, label: $0.1)
                },
                selection: Binding(get: { type }, set: {
                    model.setSceneLightType(object.id, to: $0)
                }),
                fill: true)
            Grid(alignment: .leadingFirstTextBaseline,
                 horizontalSpacing: 6, verticalSpacing: 6) {
                GridRow {
                    rowLabel("Color")
                    ColorPicker("Color", selection: colorBinding,
                                supportsOpacity: false)
                        .labelsHidden()
                        .help("The light's colour")
                }
                number("Power", object.lightPower,
                       unit: type == "sun" ? "W/m²" : "W", least: 0,
                       ident: "power") { light(["power": $0]) }
                switch type {
                case "sun":
                    number("Angle", z.angle, unit: "°", least: 0, most: 180,
                           decimals: 3, ident: "angle") {
                        light(["angle": $0])
                    }
                case "spot":
                    number("Radius", z.radius, unit: "m", least: 0,
                           decimals: 3, ident: "radius") {
                        light(["radius": $0])
                    }
                    number("Spot Size", z.spotAngle, unit: "°", least: 1,
                           most: 180, ident: "spot") {
                        light(["spot_angle": $0])
                    }
                    number("Blend", z.spotBlend, unit: "", least: 0,
                           most: 1, decimals: 3, ident: "blend") {
                        light(["spot_blend": $0])
                    }
                case "area":
                    GridRow {
                        rowLabel("Shape")
                        CapsuleMenu(title: String(localized: "Shape"),
                                    items: Self.shapes,
                                    selection: z.shape, width: 130) {
                            light(["shape": $0])
                        }
                    }
                    let two = z.shape == "rectangle" || z.shape == "ellipse"
                    number(two ? "Size X" : "Size", z.size, unit: "m",
                           least: 0.0001, decimals: 3, ident: "size") {
                        light(["size": $0])
                    }
                    if two {
                        number("Size Y", z.sizeY, unit: "m", least: 0.0001,
                               decimals: 3, ident: "sizey") {
                            light(["size_y": $0])
                        }
                    }
                default:
                    number("Radius", z.radius, unit: "m", least: 0,
                           decimals: 3, ident: "radius") {
                        light(["radius": $0])
                    }
                }
            }
            note(Self.typeNote(type))
        }
    }

    private static let shapes: [CapsuleMenu.Item] = [
        .init(value: "square", label: String(localized: "Square")),
        .init(value: "rectangle", label: String(localized: "Rectangle")),
        .init(value: "disk", label: String(localized: "Disk")),
        .init(value: "ellipse", label: String(localized: "Ellipse")),
    ]

    private static func typeNote(_ type: String) -> LocalizedStringKey {
        switch type {
        case "sun": "Light from far away, the same everywhere, along the way it faces: its power in watts a square metre, its angle across the sky softening shadows."
        case "spot": "A cone of light along the way it faces: its size the cone's whole angle, its blend how softly the edge falls off."
        case "area": "Light from a surface facing the way it faces. The viewport and a glTF light it as a point of its power."
        default: "Light in every direction from a point; its radius softens shadows."
        }
    }

    private func light(_ fields: [String: Any]) {
        s.edit(model, ["op": "set", "id": object.id, "light": fields])
    }

    /// Its colour; a pick sent once it rests a quarter of a second (each
    /// one a command and a plan read again).
    private var colorBinding: Binding<Color> {
        Binding(
            get: {
                if let p = pendingColor { return p }
                let c = object.lightColor
                return Color(.sRGB, red: c.x, green: c.y, blue: c.z)
            },
            set: { c in
                pendingColor = c
                colorTask?.cancel()
                colorTask = Task { @MainActor in
                    try? await Task.sleep(for: .milliseconds(250))
                    guard !Task.isCancelled else { return }
                    let rgb = NSColor(c).usingColorSpace(.sRGB)
                    pendingColor = nil
                    guard let rgb else { return }
                    light(["color": [Double(rgb.redComponent),
                                     Double(rgb.greenComponent),
                                     Double(rgb.blueComponent)]])
                }
            })
    }

    // MARK: Rows

    private func number(_ label: LocalizedStringKey, _ v: Double,
                        unit: String, least: Double = -.infinity,
                        most: Double = .infinity, decimals: Int = 1,
                        ident: String, prefix: String = "",
                        set: @escaping (Double) -> Void) -> some View {
        GridRow {
            rowLabel(label)
            HStack(spacing: 4) {
                if !prefix.isEmpty {
                    Text(verbatim: prefix)
                        .font(.system(size: 11))
                        .foregroundStyle(.secondary)
                }
                PixelField(axis: "", value: v, width: 70, least: least,
                           accessibility: label,
                           ident: "scene-" + ident, decimals: decimals,
                           most: most, set: set)
                if !unit.isEmpty {
                    Text(verbatim: unit)
                        .font(.system(size: 11))
                        .foregroundStyle(.secondary)
                }
            }
        }
    }

    private func title(_ t: LocalizedStringKey) -> some View {
        Text(t).font(.system(size: 11, weight: .semibold))
    }

    private func rowLabel(_ t: LocalizedStringKey) -> some View {
        Text(t)
            .foregroundStyle(.secondary)
            .frame(minWidth: Self.labelWidth, alignment: .trailing)
            .gridColumnAlignment(.trailing)
    }

    private func note(_ t: LocalizedStringKey) -> some View {
        Text(t)
            .font(.system(size: 10))
            .foregroundStyle(.secondary)
            .fixedSize(horizontal: false, vertical: true)
    }
}

/// A 3-D composition's FRAME (DESIGN §6c, Information): what its camera
/// sees -- the passepartout through it, Grab View's picture, the frame
/// its cameras' lenses are measured on. 3:2 by default: with a 36 mm
/// sensor, a full-frame camera's 36 x 24.
struct SceneFrameSection: View {
    @Bindable var model: AppModel

    private static let ratios: [(String, Double, Double)] = [
        ("3:2", 3, 2), ("16:9", 16, 9), ("4:3", 4, 3), ("1:1", 1, 1),
        ("2.39:1", 2.39, 1), ("2:3", 2, 3), ("9:16", 9, 16),
    ]

    var body: some View {
        let f = model.scene3D.plan.frameSize
        VStack(alignment: .leading, spacing: 6) {
            Text("Frame").font(.system(size: 11, weight: .semibold))
            HStack(spacing: 4) {
                PixelField(axis: "", value: f.x, width: 62, least: 16,
                           accessibility: "Width", ident: "scene-frame-w",
                           decimals: 0, most: 16384) {
                    model.setSceneFrame(width: $0, height: f.y)
                }
                Text(verbatim: "×").foregroundStyle(.secondary)
                PixelField(axis: "", value: f.y, width: 62, least: 16,
                           accessibility: "Height", ident: "scene-frame-h",
                           decimals: 0, most: 16384) {
                    model.setSceneFrame(width: f.x, height: $0)
                }
                CapsuleMenu(title: String(localized: "Aspect Ratio"),
                            items: Self.ratios.map {
                                .init(value: $0.0, label: $0.0)
                            },
                            selection: Self.ratio(f), width: 90) { r in
                    guard let q = Self.ratios.first(where: { $0.0 == r })
                    else { return }
                    // Its longer side kept.
                    let long = max(f.x, f.y)
                    let w = q.1 >= q.2 ? long : long * q.1 / q.2
                    let h = q.1 >= q.2 ? long * q.2 / q.1 : long
                    model.setSceneFrame(width: w.rounded(),
                                        height: h.rounded())
                }
                .help("Its shape, its longer side kept")
            }
            Text("What the scene's camera sees, in pixels: drawn through it, and Grab View's picture through it. Its cameras' lenses are measured on it.")
                .font(.system(size: 10))
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    static func ratio(_ f: SIMD2<Double>) -> String {
        let a = f.x / max(1, f.y)
        return ratios.first { abs($0.1 / $0.2 - a) < 0.005 }?.0 ?? ""
    }
}
