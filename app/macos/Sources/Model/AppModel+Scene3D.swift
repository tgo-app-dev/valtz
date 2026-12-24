import AppKit
import SwiftUI
import UniformTypeIdentifiers

/// 3-D compositions on the stage (DESIGN §6c): put there, edited from the
/// 3-D toolbar, grabbed as a picture, saved as GLB or PLY.
extension AppModel {
    /// A scene, a mesh or a cloud: what the 3-D viewport shows.
    func isSceneAsset(_ a: AssetDTO) -> Bool {
        ["scene", "mesh", "gaussians"].contains(a.kind)
    }

    /// The stage shows a 3-D composition (or a mesh or cloud alone).
    var sceneOnStage: Bool {
        guard scene3D.active else { return false }
        if genMode {
            let s = genStageAssets
            return s.count == 1 && s[0].id == scene3D.asset
        }
        return stageVisible
    }

    /// Its 3-D toolbar edits it: a composition's, not a file viewed.
    var sceneEditable: Bool {
        guard let id = scene3D.asset, let a = asset(id: id) else {
            return false
        }
        return a.kind == "scene"
    }

    /// Put on the stage: the viewport, the stage's whole room.
    func putSceneOnStage(_ a: AssetDTO) {
        dropStackPlan()
        withAnimation(Self.motion) {
            stage = ViewerState()
            stageVisible = true
            compareEngaged = false
        }
        stageAssetId = a.id
        scene3D.load(self, asset: a.id)
    }

    /// A new, empty-but-for-Blender's-start 3-D composition, made active.
    @discardableResult
    func newScene() -> String? {
        guard let core, let projectId else { return nil }
        let base = String(localized: "Scene")
        var name = base
        var n = 2
        while assets.contains(where: { $0.name == name }) {
            name = "\(base) \(n)"
            n += 1
        }
        let r = core.assetOp(project: projectId, "scene-new", ["name": name])
        guard r.ok, let id = r["asset"] as? String else {
            flash(r.message, level: .error)
            return nil
        }
        reloadAssets()
        if let a = asset(id: id) { setActive(a) }
        return id
    }

    /// Insert's objects: a primitive by its shape, a camera, a light --
    /// at the middle (Blender's 3-D cursor), selected.
    func insertSceneObject(_ what: String) {
        guard sceneEditable else { return }
        let shapes = ["cube", "cylinder", "capsule", "cone", "sphere"]
        var op: [String: Any] = ["op": "add", "frame": Int(scene3D.frame)]
        if shapes.contains(what) {
            op["kind"] = "primitive"
            op["shape"] = what
        } else {
            op["kind"] = what
        }
        if what == "camera" || what == "light" {
            // Up and off to the side, looking back at the middle.
            op["transform"] = ["t": [6, -6, 4], "r": [65, 0, 45]]
        }
        if let r = scene3D.edit(self, op), let id = r["id"] as? String {
            scene3D.selection = [id]
            if scene3D.tool == .select { scene3D.tool = .move }
        }
    }

    /// A mesh or a cloud of the project put in the scene on the stage.
    func addAssetToScene(_ asset: String) {
        guard sceneEditable else { return }
        if let r = scene3D.edit(self, ["op": "add", "kind": "asset",
                                       "asset": asset]),
           let id = r["id"] as? String {
            scene3D.selection = [id]
        }
    }

    /// Information's Frame: the scene's camera's picture, in pixels.
    func setSceneFrame(width: Double, height: Double) {
        guard sceneEditable else { return }
        let w = Int(width.rounded()), h = Int(height.rounded())
        let f = scene3D.plan.frameSize
        guard w != Int(f.x) || h != Int(f.y) else { return }
        scene3D.edit(self, ["op": "frame", "width": w, "height": h])
    }

    /// Information's Parent: put under another object ("" the root),
    /// kept where it is in the world.
    func setSceneParent(_ id: String, to parent: String) {
        guard sceneEditable,
              let o = scene3D.plan.object(id), o.parent != parent else {
            return
        }
        scene3D.edit(self, ["op": "set", "id": id, "parent": parent])
    }

    /// Information's light type: its power kept, but between a sun
    /// (W/m²) and the rest (W) a start's -- 1000 W of sun would blind the
    /// scene.
    func setSceneLightType(_ id: String, to type: String) {
        guard sceneEditable, let o = scene3D.plan.object(id),
              o.kind == "light", o.lightType != type else { return }
        var f: [String: Any] = ["type": type]
        if (type == "sun") != (o.lightType == "sun") {
            f["power"] = type == "sun" ? 4.0 : 1000.0
        }
        scene3D.edit(self, ["op": "set", "id": id, "light": f])
    }

    func removeSceneSelection() {
        guard sceneEditable, !scene3D.selection.isEmpty else { return }
        scene3D.edit(self, ["op": "remove",
                            "ids": Array(scene3D.selection)])
        scene3D.selection = []
    }

    func duplicateSceneSelection() {
        guard sceneEditable, !scene3D.selection.isEmpty else { return }
        if let r = scene3D.edit(self, ["op": "duplicate",
                                       "ids": Array(scene3D.selection)]),
           let ids = r["ids"] as? [String] {
            scene3D.selection = Set(ids)
        }
    }

    /// Grab View: the view as it is drawn, without its controls, a
    /// picture in Assets, at the viewport's own pixels.
    func grabSceneView() {
        guard scene3D.active, let grab = scene3D.grab else { return }
        let d = scene3D.drawableSize
        var size = d.width >= 16 && d.height >= 16
            ? CGSize(width: d.width.rounded(), height: d.height.rounded())
            : CGSize(width: 1920, height: 1080)
        if scene3D.throughCamera {
            // Through its camera: the scene's frame, at its own pixels.
            let f = scene3D.plan.frameSize
            let k = min(1, 8192 / max(f.x, f.y))
            size = CGSize(width: (f.x * k).rounded(),
                          height: (f.y * k).rounded())
        }
        guard let img = grab(size) else {
            flash(String(localized: "The view could not be drawn."),
                  level: .error)
            return
        }
        let dir = DroppedMedia.root.appendingPathComponent(UUID().uuidString)
        try? FileManager.default.createDirectory(
            at: dir, withIntermediateDirectories: true)
        let name = "\(scene3D.plan.name) view.png"
        let url = dir.appendingPathComponent(name)
        guard let dest = CGImageDestinationCreateWithURL(
            url as CFURL, UTType.png.identifier as CFString, 1, nil) else {
            return
        }
        CGImageDestinationAddImage(dest, img, nil)
        guard CGImageDestinationFinalize(dest) else { return }
        importMade([url]) { [weak self] ids in
            guard let self, !ids.isEmpty else { return }
            self.flash(String(localized: "Grabbed the view into Assets"))
        }
    }

    /// Save…, a scene on the stage: GLB (meshes, primitives, cameras,
    /// lights, animation) or PLY (its Gaussians).
    func exportScene() {
        guard let id = scene3D.asset, let core, let projectId,
              let window = editorWindow else { return }
        let panel = NSSavePanel()
        panel.title = String(localized: "Save the 3-D Scene")
        let glb = UTType(filenameExtension: "glb") ?? .data
        let ply = UTType(filenameExtension: "ply") ?? .data
        let gaussiansOnly = scene3D.plan.objects.allSatisfy {
            $0.kind == "gaussians" || $0.kind == "group"
        } && scene3D.plan.objects.contains { $0.kind == "gaussians" }
        panel.allowedContentTypes = gaussiansOnly ? [ply, glb] : [glb, ply]
        panel.nameFieldStringValue = scene3D.plan.name
            + (gaussiansOnly ? ".ply" : ".glb")
        panel.message = String(localized: "GLB keeps meshes, primitives, cameras, lights and animation; PLY keeps the Gaussians. Type the extension to choose.")
        panel.directoryURL = panelFolder(.export)
        panel.canCreateDirectories = true
        panel.beginSheetModal(for: window) { [weak self] r in
            MainActor.assumeIsolated {
                guard r == .OK, let url = panel.url, let self else { return }
                let format = url.pathExtension.lowercased() == "ply"
                    ? "ply" : "glb"
                let reply = core.assetOp(project: projectId, "scene-export",
                                         ["asset": id, "path": url.path,
                                          "format": format])
                if reply.ok {
                    self.rememberPanel(.export, chose: url)
                    let left = (reply["left_out"] as? NSNumber)?.intValue ?? 0
                    if left > 0 {
                        let n = String(left)
                        self.flash(String(localized: "Saved \(url.lastPathComponent): \(n) objects GLB cannot carry were left out (Gaussians save as PLY)"),
                                   level: .warning)
                    } else {
                        self.flash(String(localized: "Saved \(url.lastPathComponent)"))
                    }
                } else {
                    self.flash(reply.message, level: .error)
                }
            }
        }
    }
}

/// The 3-D TOOLBAR -- the markup toolbar's place while a 3-D composition
/// is on the stage (DESIGN §6c): select, move, rotate, scale (V G R S),
/// Deselect, Insert (a primitive, a camera, a light), Duplicate, Delete,
/// Frame All.
struct Scene3DToolbar: View {
    @Bindable var model: AppModel
    private var s: SceneViewState { model.scene3D }

    var body: some View {
        HStack(spacing: 12) {
            HStack(spacing: 2) {
                ForEach(SceneViewState.Tool.allCases) { t in
                    Button {
                        s.tool = t
                    } label: {
                        Image(systemName: t.symbol)
                            .frame(width: 28, height: 24)
                            .foregroundStyle(s.tool == t ? Color.accentColor
                                                         : .primary)
                            .background(s.tool == t
                                        ? Color.accentColor.opacity(0.15)
                                        : .clear,
                                        in: RoundedRectangle(cornerRadius: 6))
                    }
                    .buttonStyle(.plain)
                    .help(Text(verbatim: "\(t.title) (\(t.key))"))
                }
                Button {
                    s.selection = []
                } label: {
                    Image(systemName: "cursorarrow.slash")
                        .frame(width: 28, height: 24)
                }
                .buttonStyle(.plain)
                .disabled(s.selection.isEmpty)
                .help(Text("Deselect (⌥A)"))
            }
            Divider().frame(height: 18)
            Menu {
                Section("Mesh") {
                    ForEach(["cube", "cylinder", "capsule", "cone",
                             "sphere"], id: \.self) { shape in
                        Button(shapeName(shape)) {
                            model.insertSceneObject(shape)
                        }
                    }
                }
                Button("Camera") { model.insertSceneObject("camera") }
                Button("Light") { model.insertSceneObject("light") }
                let meshes = model.assets.filter {
                    $0.kind == "mesh" || $0.kind == "gaussians"
                }
                if !meshes.isEmpty {
                    Section("From Assets") {
                        ForEach(meshes, id: \.id) { a in
                            Button(a.name) { model.addAssetToScene(a.id) }
                        }
                    }
                }
            } label: {
                Label("Insert", systemImage: "plus")
            }
            .menuStyle(.borderlessButton)
            .fixedSize()
            Button {
                model.duplicateSceneSelection()
            } label: {
                Image(systemName: "plus.square.on.square")
            }
            .buttonStyle(.plain)
            .disabled(s.selection.isEmpty)
            .help(Text("Duplicate (⌘D)"))
            Button {
                model.removeSceneSelection()
            } label: {
                Image(systemName: "trash")
            }
            .buttonStyle(.plain)
            .disabled(s.selection.isEmpty)
            .help(Text("Delete (X)"))
            Divider().frame(height: 18)
            Button {
                s.frameAll()
            } label: {
                Image(systemName: "viewfinder")
            }
            .buttonStyle(.plain)
            .help(Text("Frame Everything (Home)"))
            Text(verbatim: selectionText)
                .font(.caption)
                .foregroundStyle(.secondary)
                .lineLimit(1)
                .layoutPriority(-1)
        }
        .disabled(!model.sceneEditable)
        .controlSize(.small)
        .padding(.horizontal, 12)
        .frame(height: 34)
        .frame(maxWidth: .infinity, alignment: .center)
        .background(.bar)
        .overlay(alignment: .bottom) { Divider() }
    }

    private var selectionText: String {
        let names = s.selection.compactMap { s.plan.object($0)?.name }.sorted()
        if names.isEmpty { return s.plan.name }
        return names.count == 1 ? names[0]
            : String(localized: "\(String(names.count)) objects")
    }

    private func shapeName(_ s: String) -> String {
        switch s {
        case "cube": String(localized: "Cube")
        case "cylinder": String(localized: "Cylinder")
        case "capsule": String(localized: "Capsule")
        case "cone": String(localized: "Cone")
        default: String(localized: "Sphere")
        }
    }
}

// MARK: - To 3D (DESIGN §6c)

extension AppModel {
    /// What To 3D works on: Gen's one item, else what the editor's stage
    /// shows -- a picture or a still, or a CLIP (a scene's Gaussians,
    /// Depth Anything 3) -- never a scene.
    var to3DSource: AssetDTO? {
        let takes = { (a: AssetDTO) in a.kind == "image" || a.kind == "video" }
        if genMode {
            guard let a = genToolAsset, takes(a) else { return nil }
            return a
        }
        guard !sceneOnStage, stageVisible, let a = currentAsset, takes(a)
        else { return nil }
        return a
    }

    /// The source is a clip: Gaussians alone, by a model that rebuilds a
    /// scene from views.
    var to3DFromClip: Bool { to3DSource?.kind == "video" }

    /// Whether `op` ("mesh" | "gaussians") runs here -- on `model`
    /// ("auto": Auto's pick; from a clip, the first scene model here),
    /// downloaded and fit for this Mac.
    func to3DReady(_ op: String, model: String = "auto") -> Bool {
        let clip = to3DFromClip
        if clip && op == "mesh" { return false }
        guard assetOperations.first(where: { $0.name == op })?
            .take(clip ? "video" : "image")?.ready == true
        else { return false }
        if model == "auto" && !clip { return true }
        return to3DModels(op).contains {
            ($0.model == model || (model == "auto" && $0.scene == true))
                && (!clip || ($0.scene == true && $0.pictureOnly != true))
                && $0.state == "installed" && $0.fits
        }
    }

    /// The models that make `op`'s kind, best first (capability
    /// image-to-mesh / image-to-gaussians), here or not.
    func to3DModels(_ op: String) -> [ModelOption] {
        capability(op == "mesh" ? "image-to-mesh" : "image-to-gaussians")?
            .options ?? []
    }

    /// The model `op` runs on: the one asked, else Auto's -- from a
    /// clip, the first scene model here (else the first listed).
    func to3DModel(_ op: String, asked: String) -> String {
        if asked != "auto" { return asked }
        if to3DFromClip {
            let scenes = to3DModels(op).filter {
                $0.scene == true && $0.pictureOnly != true
            }
            return (scenes.first { $0.state == "installed" && $0.fits }
                    ?? scenes.first)?.model ?? ""
        }
        let chosen = capability(op == "mesh" ? "image-to-mesh"
                                             : "image-to-gaussians")?.chosen
            ?? ""
        // A moving model (NoPo4D) never makes a picture's: the best here
        // that does, as the core picks it.
        let opts = to3DModels(op)
        if opts.first(where: { $0.model == chosen })?.moving == true {
            let still = opts.filter { $0.moving != true }
            return (still.first { $0.state == "installed" && $0.fits }
                    ?? still.first)?.model ?? ""
        }
        return chosen
    }

    /// The model `op` runs on keeps the clip's motion (NoPo4D).
    func to3DMoving(_ op: String, asked: String) -> Bool {
        let id = to3DModel(op, asked: asked)
        return to3DModels(op).first { $0.model == id }?.moving == true
    }

    /// The model `op` runs on rebuilds a scene (Depth Anything 3): read
    /// whole, at the long sides it lists.
    func to3DScene(_ op: String, asked: String) -> ModelOption? {
        let id = to3DModel(op, asked: asked)
        return to3DModels(op).first { $0.model == id && $0.scene == true }
    }

    /// Whether `id` -- a clean-up model, Qwen-Image 2.1 or its Turbo --
    /// is here to clean a picture up before it is made 3-D.
    func to3DCleanUpHere(_ id: String) -> Bool {
        guard let c = capability("image-edit") else { return false }
        return c.options.contains { $0.model == id && $0.state == "installed" }
    }

    /// Any clean-up model here.
    var to3DCanCleanUp: Bool {
        to3DCleanUpHere("qwen-image-2.1-turbo")
            || to3DCleanUpHere("qwen-image-2.1")
    }

    /// Asked from the panel: Gen's result to the Scratch Tray and the
    /// stage, the editor's to Assets.
    func makeTo3D(_ op: String, model: String? = nil,
                  options: [String: Any]) {
        to3DOpen = false
        if genMode {
            genMakeTo3D(op, model: model, options: options)
            return
        }
        guard let a = to3DSource,
              let r = runOperation(op, on: a.id, model: model,
                                   options: options), r.ok
        else { return }
        if let o = assetOperations.first(where: { $0.name == op }) {
            flash(o.started(a.name))
        }
    }
}

/// TO 3D's button: its panel under it.
struct To3DButton: View {
    @Bindable var model: AppModel

    var body: some View {
        TitleBarButton(symbol: "cube.transparent", title: "To 3D",
                       help: "Make the picture's object 3-D: a textured mesh or a cloud of 3-D Gaussians, its background removed first",
                       on: model.to3DOpen, labeled: true) {
            model.to3DOpen.toggle()
        }
        .titleBarCapsule()
        .popover(isPresented: $model.to3DOpen, arrowEdge: .top) {
            To3DPanel(model: model)
        }
    }
}

/// TO 3D's panel: what it is made into -- a TEXTURED MESH (TRELLIS.2) or
/// 3-D GAUSSIANS (TripoSplat), centred -- then the generation card's
/// rows, a label each and segments of one width: Favor, Size, a mesh's
/// Texture; Clean Up a menu -- None, Vision's cut-out, Qwen-Image 2.1 (or
/// its Turbo) keeping the object alone first; lighter ones, a matting
/// model, to come -- then Make. A SCENE model (Depth Anything 3) reads
/// the picture whole: its Size the long side it reads at, no Clean Up; a
/// CLIP takes Gaussians by a scene model alone, its Views row how many of
/// its frames.
struct To3DPanel: View {
    @Bindable var model: AppModel
    @AppStorage("to3d.kind") private var kind = "mesh"
    @AppStorage("to3d.favor") private var favor = "med"
    @AppStorage("to3d.clean") private var clean = "vision"
    @AppStorage("to3d.detail") private var detail = "full"
    @AppStorage("to3d.texture") private var texture = "uv"
    @AppStorage("to3d.gaussians") private var gaussians = 262144
    @AppStorage("to3d.meshModel") private var meshModel = "auto"
    @AppStorage("to3d.gaussiansModel") private var gaussiansModel = "auto"
    @AppStorage("to3d.sceneSize") private var sceneSize = 504
    @AppStorage("to3d.views") private var views = 12
    /// A moving cloud's frames (NoPo4D: 16 by its makers' default).
    @AppStorage("to3d.movingFrames") private var movingFrames = 16
    /// A still scene's output (Depth Anything 3): the photo's own pixels
    /// placed at their depth, or the model's Gaussians.
    @AppStorage("to3d.sceneOutput") private var sceneOutput = "photo"
    /// How much of each view's depth is kept, nearest first.
    @AppStorage("to3d.farKeep") private var farKeep = 0.85
    /// A photo's cloud: each view's least confident share dropped (0.4,
    /// as Depth Anything 3's own exporter).
    @AppStorage("to3d.dropConfidence") private var dropConfidence = 0.4
    /// A picture's lens: its EXIF's where its camera recorded one, or the
    /// model's guess.
    @AppStorage("to3d.lens") private var lens = "auto"
    /// The rows' segments and the Clean Up menu, one width -- set, so the
    /// popover is laid out once at its size (the segments grow to the
    /// widest's labels, never shrink).
    @State private var rowWidth: CGFloat = Self.rowWidth
    private static let rowWidth: CGFloat = 300
    @State private var kindWidth: CGFloat = 0
    @State private var labelWidth: CGFloat = 0

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            what
            rows
            footer
        }
        .padding(16)
        .fixedSize()
        .capsuleControls()
        .tint(.accentColor)
        .onAppear(perform: settle)
    }

    private var clip: Bool { model.to3DFromClip }
    /// The model asked -- from a clip, Auto's in place of one that reads
    /// no scene.
    private var asked: String {
        if kind == "mesh" { return meshModel }
        if clip, gaussiansModel != "auto",
           let o = model.to3DModels("gaussians").first(where: {
               $0.model == gaussiansModel }),
           o.scene != true || o.pictureOnly == true {
            return "auto"
        }
        return gaussiansModel
    }
    private var ready: Bool { model.to3DReady(kind, model: asked) }
    /// The Gaussians model that will run rebuilds a scene.
    private var scene: ModelOption? {
        kind == "gaussians" ? model.to3DScene(kind, asked: asked) : nil
    }
    private var sceneSizes: [Int] {
        let s = scene?.sizes ?? []
        return s.isEmpty ? [504] : s
    }
    /// The mesh model that will run: Pixal3D has 1024 and 1536 cascades,
    /// TRELLIS.2 512 and 1024.
    private var posedViews: Bool {
        model.to3DModel(kind, asked: asked) == "pixal3d"
    }
    /// The model that will run reads one picture alone (DA3 Mono /
    /// Metric): a photo's cloud, always through a lens.
    private var pictureModel: Bool { scene?.pictureOnly == true }
    /// ...Depth Pro 2: its own focal-length estimator, where it is here.
    private var depthPro: Bool {
        pictureModel && model.to3DModel(kind, asked: asked)
            .hasPrefix("depth-pro2")
    }
    /// The Gaussians model that will run keeps the clip's motion.
    private var moving: Bool {
        kind == "gaussians" && clip && model.to3DMoving(kind, asked: asked)
    }

    /// Opened on what runs here, where only the other does; a clean-up
    /// not here gives way to Vision's.
    private func settle() {
        let other = kind == "mesh" ? "gaussians" : "mesh"
        if clip { kind = "gaussians" }
        else if !model.to3DReady(kind) && model.to3DReady(other) {
            kind = other
        }
        if clean.hasPrefix("qwen"), !model.to3DCleanUpHere(clean) {
            clean = "vision"
        }
        if meshModel != "auto", !model.to3DReady("mesh", model: meshModel) {
            meshModel = "auto"
        }
        if gaussiansModel != "auto",
           !model.to3DReady("gaussians", model: gaussiansModel) {
            gaussiansModel = "auto"
        }
    }

    private func bound<T>(_ b: Binding<T>) -> Binding<T?> {
        Binding { b.wrappedValue } set: { if let v = $0 { b.wrappedValue = v } }
    }

    private var what: some View {
        VStack(spacing: 8) {
            FilledSegments(items: clip
                           ? [("gaussians", String(localized: "3-D Gaussians"))]
                           : [("mesh", String(localized: "Textured Mesh")),
                              ("gaussians", String(localized: "3-D Gaussians"))],
                           selection: bound($kind), width: $kindWidth)
                .fixedSize()
                .frame(maxWidth: .infinity)
            Text(moving
                 ? "NoPo4D: the clip rebuilt as MOVING 3-D Gaussians — each with its own moment, how long it lasts and how it moves — kept moving and played over the clip's length in a 3-D scene; an export bakes a PLY a frame. Seconds on an M5."
                 : depthPro
                 ? "Depth Pro 2: one picture's depth in metres, sharp at hair and leaves, placed through the photo's own lens (its EXIF, else its focal-length estimator, else a standard lens), each pixel in the photo's own colour. Seconds on an M5."
                 : pictureModel
                 ? "Depth Anything 3 for one picture: its depth — in metres by Metric — placed through the photo's own lens (its EXIF, else a standard one), each pixel in the photo's own colour, the sky left out. Seconds on an M5."
                 : scene != nil
                 ? "Depth Anything 3: the scene a picture shows — or a clip walks round — rebuilt in 3-D from its depth, read whole (nothing cut out): each pixel in the photo's own colour, or the model's own Gaussians. It opens as the photo was taken. Seconds on an M5."
                 : kind == "mesh" && posedViews
                 ? "Pixal3D: TRELLIS.2's cascade reading the picture where each voxel projects -- closer to the picture -- triangles with base colour and metal / roughness textures, a GLB."
                 : kind == "mesh"
                 ? "TRELLIS.2: the object as triangles with base colour and metal / roughness textures, a GLB. About a minute on an M5 Max at Fast."
                 : "TripoSplat: the object as up to 262,144 3-D Gaussians, its unseen sides invented, a PLY. Seconds on an M5.")
                .font(.caption)
                .foregroundStyle(.secondary)
                .multilineTextAlignment(.center)
                .frame(width: Self.rowWidth + 80)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    private func label(_ s: LocalizedStringKey) -> some View {
        Text(s)
            .foregroundStyle(.secondary)
            .fixedSize()
            .onGeometryChange(for: CGFloat.self) { $0.size.width } action: {
                if $0 > labelWidth { labelWidth = $0 }
            }
            .frame(minWidth: labelWidth, alignment: .trailing)
            .gridColumnAlignment(.trailing)
    }

    private func segments<T: Hashable>(_ items: [(T, String)],
                                       _ b: Binding<T>) -> some View {
        FilledSegments(items: items.map { (tag: $0.0, label: $0.1) },
                       selection: bound(b), width: $rowWidth)
            .fixedSize()
            .gridColumnAlignment(.leading)
    }

    private var rows: some View {
        Grid(alignment: .leading, horizontalSpacing: 10, verticalSpacing: 8) {
            GridRow {
                label("Model")
                CapsuleMenu(title: String(localized: "Model"),
                            items: modelItems, selection: asked,
                            width: rowWidth) {
                    if kind == "mesh" { meshModel = $0 }
                    else { gaussiansModel = $0 }
                }
            }
            GridRow {
                label("Favor")
                segments([("fast", String(localized: "Fast")),
                          ("med", String(localized: "Med")),
                          ("fine", String(localized: "Fine"))], $favor)
            }
            // Depth Pro 2 reads at its own size: no Size row.
            if !(scene != nil && (scene?.sizes ?? []).isEmpty) {
            GridRow {
                label("Size")
                if kind == "mesh" && posedViews {
                    segments([("full", "1024"), ("fine", "1536")],
                             fineDetail)
                } else if kind == "mesh" {
                    segments([("full", String(localized: "Full (1024)")),
                              ("draft", String(localized: "Draft (512)"))],
                             coarseDetail)
                } else if scene != nil {
                    segments(sceneSizes.map { ($0, String($0)) },
                             sceneSizeBound)
                } else {
                    segments([(32768, "32k"), (65536, "65k"),
                              (131072, "131k"), (262144, "262k")],
                             $gaussians)
                }
            }
            }
            if scene != nil && !moving {
                // A single picture's model (Mono / Metric): a photo's
                // cloud alone.
                if !pictureModel {
                    GridRow {
                        label("Output")
                        segments([("photo", String(localized: "Photo")),
                                  ("gaussians",
                                   String(localized: "Model Gaussians"))],
                                 $sceneOutput)
                            .help("Photo: each pixel placed at its depth in the picture's own colour. Model Gaussians: the model's own 3-D Gaussians.")
                    }
                }
                GridRow {
                    label("Depth Kept")
                    segments([(0.7, "70%"), (0.85, "85%"), (0.95, "95%")],
                             $farKeep)
                        .help("How much of each view's depth is kept, nearest first: less leaves out the far, stretched end")
                }
                // ...no confidence there: nothing to drop by it.
                if sceneOutput == "photo" && !pictureModel {
                    GridRow {
                        label("Least Sure Dropped")
                        segments([(0.0, "0%"), (0.2, "20%"), (0.4, "40%"),
                                  (0.6, "60%")], $dropConfidence)
                            .help("How much of each view the model is least sure of is left out — its blurred edges and the gaps between objects. Depth Anything 3's own exporter drops 40%")
                    }
                }
                if !clip && (sceneOutput == "photo" || pictureModel) {
                    GridRow {
                        label("Lens")
                        if pictureModel && !depthPro {
                            segments([("auto",
                                       String(localized: "From the Photo")),
                                      ("model",
                                       String(localized: "Standard Lens"))],
                                     $lens)
                                .help("From the Photo: the focal length its camera recorded (its EXIF), so the depth is laid out through the lens that took it; a standard lens, 55° across, where it recorded none. Standard Lens: always 55° across")
                        } else {
                            segments([("auto",
                                       String(localized: "From the Photo")),
                                      ("model",
                                       String(localized: "Model's Guess"))],
                                     $lens)
                                .help("From the Photo: the focal length its camera recorded (its EXIF), so the depth is laid out through the lens that took it; the model's guess where it recorded none. Model's Guess: always the model's")
                        }
                    }
                }
            }
            if moving {
                GridRow {
                    label("Frames")
                    segments([(8, "8"), (16, "16"), (24, "24"), (32, "32")],
                             $movingFrames)
                        .help("How many of the clip's frames, spread over it, its moving Gaussians are made from")
                }
            } else if scene != nil && clip {
                GridRow {
                    label("Views")
                    segments([(6, "6"), (12, "12"), (18, "18"), (24, "24")],
                             $views)
                        .help("How many of the clip's frames, spread over it, the scene is rebuilt from")
                }
            }
            if kind == "mesh" {
                GridRow {
                    label("Texture")
                    segments([("uv", String(localized: "Baked")),
                              ("vertex", String(localized: "Vertex Colours")),
                              ("none", String(localized: "None"))], $texture)
                }
            }
            if scene == nil {
                GridRow {
                    label("Clean Up")
                    CapsuleMenu(title: String(localized: "Clean Up"),
                                items: cleanItems, selection: clean,
                                width: rowWidth) {
                        clean = $0
                    }
                    .help(cleanHelp)
                }
            }
        }
    }

    /// A scene's read size as the model has it: one it lacks read as its
    /// first.
    private var sceneSizeBound: Binding<Int> {
        Binding { sceneSizes.contains(sceneSize) ? sceneSize
                                                 : sceneSizes[0] }
            set: { sceneSize = $0 }
    }

    /// Size as the model has it: a choice it lacks read as Full.
    private var fineDetail: Binding<String> {
        Binding { detail == "fine" ? "fine" : "full" } set: { detail = $0 }
    }
    private var coarseDetail: Binding<String> {
        Binding { detail == "draft" ? "draft" : "full" } set: { detail = $0 }
    }

    /// Auto (its pick named), then each model of the kind -- one not
    /// downloaded or too big for this Mac greyed, said so.
    private var modelItems: [CapsuleMenu.Item] {
        let auto = model.to3DModel(kind, asked: "auto")
        let autoName = model.to3DModels(kind).first { $0.model == auto }?.name
        var items = [CapsuleMenu.Item(
            value: "auto",
            label: autoName.map { String(localized: "Auto (\($0))") }
                ?? String(localized: "Auto"),
            divider: true)]
        for o in model.to3DModels(kind)
        where clip ? o.scene == true && o.pictureOnly != true
                   : o.moving != true {
            let here = o.state == "installed" && o.fits
            let note = !o.fits ? String(localized: "too big for this Mac")
                : o.state == "installed" ? ""
                : String(localized: "not downloaded")
            items.append(CapsuleMenu.Item(
                value: o.model,
                label: note.isEmpty ? o.name : "\(o.name) · \(note)",
                disabled: !here))
        }
        return items
    }

    private var cleanItems: [CapsuleMenu.Item] {
        [CapsuleMenu.Item(value: "none", label: String(localized: "None")),
         CapsuleMenu.Item(value: "vision",
                          label: String(localized: "Vision Framework"),
                          divider: true),
         CapsuleMenu.Item(value: "qwen-image-2.1-turbo",
                          label: "Qwen-Image 2.1 Turbo",
                          disabled: !model.to3DCleanUpHere(
                              "qwen-image-2.1-turbo")),
         CapsuleMenu.Item(value: "qwen-image-2.1", label: "Qwen-Image 2.1",
                          disabled: !model.to3DCleanUpHere("qwen-image-2.1"))]
    }

    private var cleanHelp: String {
        switch clean {
        case "none":
            String(localized: "The picture as it is, nothing cut out: best for one already on a clear or plain background")
        case "vision":
            String(localized: "The object lifted off its background by macOS's Vision framework: fast, the picture's own transparency kept where it has one")
        default:
            String(localized: "Qwen-Image 2.1 keeps the object alone on a transparent background — whole, nothing in front of it — before it is made 3-D: slower, cleaner")
        }
    }

    @ViewBuilder private var footer: some View {
        if !ready {
            HStack(alignment: .top, spacing: 6) {
                Image(systemName: "arrow.down.circle")
                Text(clip
                     ? "Download NoPo4D — a clip made moving — or Depth Anything 3 Giant — the scene it walks round — in Settings › Capabilities › To 3D."
                     : kind == "mesh"
                     ? "Download TRELLIS.2 or Pixal3D — with DINOv3, gated: accept Meta's licence on Hugging Face — in Settings › Capabilities › To 3D."
                     : "Download TripoSplat in Settings › Capabilities › To 3D.")
                    .fixedSize(horizontal: false, vertical: true)
            }
            .font(.caption)
            .foregroundStyle(.orange)
            .frame(width: Self.rowWidth + 80, alignment: .leading)
        }
        HStack {
            if !ready {
                Button("Open Capabilities") {
                    model.to3DOpen = false
                    model.openCapabilities(family: "to3d")
                }
            }
            Spacer()
            Button("Make") { make() }
                .buttonStyle(.borderedProminent)
                .keyboardShortcut(.defaultAction)
                .disabled(!ready || model.to3DSource == nil)
        }
    }

    private func make() {
        var o: [String: Any] = ["favor": favor, "clean_up": clean]
        if scene != nil {
            o = ["favor": favor, "size": sceneSizeBound.wrappedValue]
            if clip { o["views"] = moving ? movingFrames : views }
            if !moving {
                o["output"] = pictureModel ? "photo" : sceneOutput
                o["far_keep"] = farKeep
                o["drop_confidence"] = dropConfidence
                if !clip && (sceneOutput == "photo" || pictureModel) {
                    o["lens"] = lens
                }
            }
        } else if kind == "mesh" {
            o["detail"] = detail
            o["texture"] = texture
        } else {
            o["gaussians"] = gaussians
        }
        model.makeTo3D(kind, model: asked == "auto" ? nil : asked,
                       options: o)
    }
}
