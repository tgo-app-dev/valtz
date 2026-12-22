import AVFoundation
import AppKit
import SwiftUI

/// The Gen screen's stage (DESIGN §10a Gen): what was sent to it -- from
/// the tray or the library -- side by side, as large as the room lets
/// them be; with ⌘ held, each its (x). Clips and sounds play IN STEP
/// under one transport (GenPlayback). Two pictures alone may be compared
/// (a wipe); one alone is marked up as a copy, on the editor's own stage.
struct GenStage: View {
    @Bindable var model: AppModel

    static let gap: CGFloat = 12
    /// Room round the items for their shadow (radius 10, 4 down).
    static let shadowRoom: CGFloat = 16
    static let bar: CGFloat = 40

    @State private var dropTargeted = false
    /// The stage's width: the scrubber's, its margins off.
    @State private var stageWidth: CGFloat = 0
    /// The transport's width in the row under the stage: what the tools
    /// beside it leave room for.
    @State private var transportWidth: CGFloat = 0

    var body: some View {
        // Nothing sent there while a batch is made: its pictures, each a
        // tile of its own -- never vpipe's one mosaic.
        let sent = model.genStageAssets
        let items = sent.isEmpty ? model.runningBatchAssets : sent
        VStack(spacing: 10) {
            GeometryReader { g in
                if model.genCompareShown {
                    // Compared: the editor's compare -- its canvas zoomed,
                    // panned and wiped as there, its bar of modes below.
                    GenCompareCanvas(model: model)
                        .frame(width: g.size.width, height: g.size.height)
                } else if items.isEmpty {
                    GenEmptyStage(model: model)
                        .frame(width: g.size.width, height: g.size.height)
                } else if items.count == 1,
                          model.isSceneAsset(items[0]) {
                    // A 3-D composition alone: the viewport, the whole
                    // room (DESIGN §6c).
                    GenStageItem(model: model, asset: items[0])
                        .frame(width: g.size.width, height: g.size.height)
                } else if items.count == 1, model.genZoomable,
                          let px = model.genZoomPixels {
                    // One picture or clip: zoomed and panned as the
                    // editor's stage is.
                    GenZoomFrame(model: model, pixels: px) { _ in
                        GenStageItem(model: model, asset: items[0])
                            .overlay {
                                if let c = model.genCropShown,
                                   c.asset == items[0].id {
                                    GenCropOverlay(model: model, crop: c)
                                        .transition(.opacity)
                                }
                            }
                    }
                    .frame(width: g.size.width, height: g.size.height)
                } else {
                    grid(items, size: g.size)
                }
            }
            .onGeometryChange(for: CGFloat.self) { $0.size.width } action: {
                stageWidth = $0
            }
            .onGeometryChange(for: CGSize.self) { $0.size } action: {
                model.genPlayback.stageRoom = $0
            }
            // Another picture, or another pair: fitted again.
            .onChange(of: model.genZoomKey) {
                model.genZoom = nil
                model.genPan = .zero
                model.genCrop = nil
            }
            // Another item, or more than one: the trim left.
            .onChange(of: model.genToolAsset?.id) { model.genTrim = nil }
            if model.genCompareShown {
                // The editor's bar of modes, then an (x) ending the
                // compare -- as the title bar's Compare does.
                HStack(spacing: 16) {
                    CompareBar(
                        mode: model.genViewer.mode,
                        hasB: model.genViewer.b != nil,
                        wipeLine: model.genViewer.wipeLine,
                        current: nil, offersReturn: false,
                        setMode: model.setGenCompareMode,
                        toggleWipeLine: model.toggleGenWipeLine,
                        swap: model.swapGenCompare)
                        .fixedSize()
                        .tourTarget("gen.compare.bar")
                    TitleBarButton(symbol: "xmark", title: "Close",
                                   help: "End the compare: the two pictures side by side again") {
                        model.toggleGenCompare()
                    }
                    .titleBarCapsule()
                }
                .frame(height: Self.bar)
                .transition(.opacity)
            } else if model.genOffersCompare
                        || model.genOffersCharacterSheet {
                // Pictures alone: the compare (two) offered where the one
                // picture's tools would be -- the title bar's Compare --
                // and, the box making pictures, a character reference
                // sheet of them.
                HStack(spacing: 10) {
                    if model.genOffersCompare {
                        TitleBarButton(symbol: "square.split.2x1",
                                       title: "Compare",
                                       help: "Compare the two pictures on the stage",
                                       labeled: true) {
                            model.toggleGenCompare()
                        }
                        .titleBarCapsule()
                    }
                    if model.genOffersCharacterSheet {
                        TitleBarButton(symbol: "person.crop.rectangle.stack",
                                       title: "Character Reference",
                                       help: "The pictures on the stage as references, and a prompt for a character reference sheet of who they show — heads and full figures from the front, at 45° and in profile. Look it over, choose the model and size, then Start",
                                       labeled: true) {
                            model.genCharacterSheet()
                        }
                        .titleBarCapsule()
                    }
                }
                .frame(height: Self.bar)
                .transition(.opacity)
            }
            // A 3-D item alone: its transport and Grab View, in this row
            // as a clip's (not inside the item: its edge band rims the
            // viewport alone).
            if !model.genCompareShown, items.count == 1,
               model.isSceneAsset(items[0]) {
                SceneTransport(model: model)
            }
            // The editor's: the scrubber over the transport -- Loop, the
            // sound, |< << ◁| ▶ |▷ >> >| -- and, one picture or clip
            // alone, its tools beside it.
            if !model.genPlayback.isEmpty || model.genToolAsset != nil {
                VStack(spacing: 6) {
                    if !model.genPlayback.isEmpty {
                        GenScrubber(model: model)
                            .frame(maxWidth: max(360, min(
                                stageWidth - 2 * Self.shadowRoom, 900)))
                    }
                    HStack(spacing: 10) {
                        if !model.genPlayback.isEmpty {
                            // Cropping: the five that find a frame alone.
                            // Always there: as much of it as the row
                            // holds, the tools taking what it leaves.
                            GenTransport(model: model,
                                         playback: model.genPlayback,
                                         compact: model.genCropShown != nil
                                             || model.genTrimShown != nil,
                                         room: transportRoom)
                                .fixedSize()
                                .onGeometryChange(for: CGFloat.self) {
                                    $0.size.width
                                } action: { transportWidth = $0 }
                        }
                        if let c = model.genCropShown {
                            GenCropTools(model: model, crop: c)
                                .transition(.opacity)
                        } else if let t = model.genTrimShown {
                            GenTrimTools(model: model, trim: t)
                                .transition(.opacity)
                        } else if let a = model.genToolAsset {
                            GenAssetTools(
                                model: model, asset: a,
                                room: toolRoom)
                                .transition(.opacity)
                        }
                    }
                    .frame(height: Self.bar)
                }
                .transition(.opacity)
            }
        }
        // Tiles dragged from the tray or the library: onto the stage.
        .overlay {
            if dropTargeted {
                RoundedRectangle(cornerRadius: max(8,
                                                   model.stageCornerRadius),
                                 style: .continuous)
                    .strokeBorder(Color.accentColor, lineWidth: 3)
                    .padding(-4)
                    .allowsHitTesting(false)
            }
        }
        .onDrop(of: DroppedMedia.dropTypes,
                delegate: GenStageDrop(model: model,
                                       targeted: $dropTargeted))
    }

    /// What the transport may take of the row under the stage: all of it
    /// but a folded tools button beside it, where there are tools.
    private var transportRoom: CGFloat {
        guard stageWidth > 0 else { return .infinity }
        let tools = model.genToolAsset != nil && model.genCropShown == nil
            && model.genTrimShown == nil
        return max(0, stageWidth - 2 * Self.shadowRoom - (tools ? 54 : 0))
    }

    /// What the tools of the row under the stage may take: the stage's
    /// width less its margins and the transport beside them.
    private var toolRoom: CGFloat {
        guard stageWidth > 0 else { return .infinity }
        let transport = model.genPlayback.isEmpty ? 0 : transportWidth + 10
        return max(0, stageWidth - 2 * Self.shadowRoom - transport)
    }

    /// The items laid in the columns that make them largest.
    private func grid(_ items: [AssetDTO], size room: CGSize) -> some View {
        // Laid inside a margin, each item's shadow whole at the room's
        // edges.
        let size = CGSize(width: max(1, room.width - 2 * Self.shadowRoom),
                          height: max(1, room.height - 2 * Self.shadowRoom))
        let n = items.count
        let shape = Self.gridShape(items.map(aspect(of:)), in: size,
                                   gap: Self.gap)
        let cols = shape.cols
        let rows = Int((Double(n) / Double(cols)).rounded(.up))
        // Each cell the size the items come out at -- packed together,
        // the gap between them, the grid centred in the room.
        let w = shape.cell.width
        let h = shape.cell.height
        return VStack(spacing: Self.gap) {
            ForEach(0..<rows, id: \.self) { r in
                HStack(spacing: Self.gap) {
                    ForEach(items[(r * cols)..<min(n, (r + 1) * cols)]) { a in
                        GenStageItem(model: model, asset: a)
                            .frame(width: w, height: h)
                            .transition(.scale(scale: 0.92)
                                .combined(with: .opacity))
                    }
                }
            }
        }
        .frame(width: room.width, height: room.height)
    }

    /// The grid the stage lays `aspects.count` items in, in `size`: the
    /// columns that make them largest, each cell their average shape --
    /// the mute button's little stage laid by it too.
    static func gridShape(_ aspects: [Double], in size: CGSize,
                          gap: CGFloat) -> (cols: Int, cell: CGSize) {
        let n = aspects.count
        let aspect = aspects.reduce(0, +) / Double(max(1, n))
        var best = (cols: 1, side: CGFloat(0))
        for c in 1...max(1, n) {
            let rows = Int((Double(n) / Double(c)).rounded(.up))
            let w = (size.width - gap * CGFloat(c - 1)) / CGFloat(c)
            let h = (size.height - gap * CGFloat(rows - 1)) / CGFloat(rows)
            let side = min(w, h * aspect)
            if side > best.side { best = (c, side) }
        }
        return (best.cols, CGSize(width: max(1, best.side),
                                  height: max(1, best.side
                                                 / CGFloat(aspect))))
    }

    static func aspect(of a: AssetDTO) -> Double {
        guard let f = a.info?.frame, f.w > 0, f.h > 0 else {
            return a.kind == "audio" ? 2.5 : 16.0 / 9
        }
        return Double(f.w) / Double(f.h)
    }

    private func aspect(of a: AssetDTO) -> Double {
        guard let f = a.info?.frame, f.w > 0, f.h > 0 else {
            return a.kind == "audio" ? 2.5 : 16.0 / 9
        }
        return Double(f.w) / Double(f.h)
    }
}

/// One item on the Gen stage: a picture fitted, a clip on its player, a
/// sound as its waveform with where the clock is.
private struct GenStageItem: View {
    @Bindable var model: AppModel
    let asset: AssetDTO
    @State private var image: CGImage?

    /// Being made -- a generation, or a picture of a batch: its live
    /// preview, its progress and stop over it.
    private var making: Bool {
        asset.head == 0 && model.genTask(of: asset.id) != nil
    }

    /// "1920 × 1088 @ 24 fps", a picture's "1024 × 1024": a timeline's
    /// canvas and rate, else the file's; nil for a sound or none known.
    private var frameLine: String? {
        guard asset.kind == "image" || asset.kind == "video" else {
            return nil
        }
        var w = 0, h = 0
        var rate: FrameRate?
        if asset.isComposition {
            let c = model.canvasSize(of: asset)
            (w, h) = (c.width, c.height)
            rate = asset.compositionRate
        } else if let f = asset.info?.frame {
            (w, h) = (f.w, f.h)
            rate = asset.info?.frameRate
        }
        guard w > 0, h > 0 else { return nil }
        var line = "\(String(w)) × \(String(h))"
        if asset.kind == "video", let r = rate {
            line += " @ " + OutputFields.rateLabel(
                [Int64(r.num), Int64(r.den)]) + " fps"
        }
        return line
    }

    /// Its shape: what the overlays lie on is the picture, not its cell.
    private var aspect: CGFloat {
        if asset.kind == "audio" { return 2.6 }
        // A timeline (a continuation's): its frame.
        if asset.isComposition {
            let f = model.ownFrame(of: asset)
            if f.width > 0, f.height > 0 {
                return CGFloat(f.width) / CGFloat(f.height)
            }
        }
        if let f = asset.info?.frame, f.w > 0, f.h > 0 {
            return CGFloat(f.w) / CGFloat(f.h)
        }
        if let image { return CGFloat(image.width) / CGFloat(image.height) }
        if let c = model.batchCell(of: asset.id)
            ?? model.taskThumbs[asset.id], c.height > 0 {
            return CGFloat(c.width) / CGFloat(c.height)
        }
        // A tool's result being made: what it is made from (an upscale,
        // an interpolation, a frame grabbed keep its shape).
        if let s = model.genStagePlaceholderSource[asset.id]
            .flatMap({ model.asset(id: $0) }),
           let f = s.info?.frame, f.w > 0, f.h > 0 {
            return CGFloat(f.w) / CGFloat(f.h)
        }
        let d = model.dimensions
        if d.width > 0, d.height > 0 {
            return CGFloat(d.width) / CGFloat(d.height)
        }
        return 16.0 / 9
    }

    private var corner: CGFloat { model.stageCornerRadius }

    /// Cropped: the crop's own marks alone over it.
    private var cropping: Bool { model.genCropShown?.asset == asset.id }

    /// A 3-D composition, a mesh or a cloud ALONE on the stage: the
    /// viewport, the stage's whole room (DESIGN §6c); among others a tile.
    private var sceneAlone: Bool {
        model.isSceneAsset(asset) && model.genStageAssets.count == 1
    }

    var body: some View {
        Group {
            if sceneAlone {
                // The viewport takes the room it is given: no shape.
                content
            } else {
                ZStack { content }
                    .aspectRatio(aspect, contentMode: .fit)
            }
        }
        // Its edge dragged: into the prompt box, a reference (as the
        // editor's stage's edge).
        .overlay {
            if !making, !cropping {
                GenEdgeBand(model: model, asset: asset)
            }
        }
        .overlay(alignment: .bottomLeading) {
            // Being made, its progress lies there instead; a viewport's
            // corner is its transport's.
            if !making, !cropping, !sceneAlone {
            Text(verbatim: asset.name)
                .font(.system(size: 10, weight: .medium))
                .foregroundStyle(.white)
                .lineLimit(1)
                .padding(.horizontal, 7)
                .padding(.vertical, 3)
                .background(Capsule().fill(.black.opacity(0.45)))
                .padding(8)
            }
        }
        // Several on the stage: the one HEARD says so, and while the mute
        // button's popover is open each its number there.
        .overlay(alignment: .bottomTrailing) {
            let pb = model.genPlayback
            let sounding = model.genStageAssets.filter {
                pb.players[$0.id] != nil
            }
            if pb.choosing, !making, !cropping,
               let at = sounding.firstIndex(where: { $0.id == asset.id }),
               pb.heard == asset.id || pb.soundMenuOpen {
                HStack(spacing: 4) {
                    if pb.soundMenuOpen {
                        Text(String(at + 1))
                            .font(.system(size: 11, weight: .semibold,
                                          design: .rounded))
                    }
                    if pb.heard == asset.id {
                        Image(systemName: "speaker.wave.2.fill")
                            .font(.system(size: 10))
                    }
                }
                .foregroundStyle(.white)
                .padding(.horizontal, 7)
                .frame(height: 20)
                .background(Capsule().fill(pb.heard == asset.id
                                           ? Color.accentColor
                                           : .black.opacity(0.55)))
                .padding(8)
                .allowsHitTesting(false)
                .transition(.opacity)
            }
        }
        // Its size -- a clip's rate after it -- in the buttons' row, at
        // its left, as tall as they are.
        .overlay(alignment: .topLeading) {
            if !making, !cropping, model.genMarkupCopy == nil,
               let line = frameLine {
                Text(verbatim: line)
                    .font(.system(size: 11, weight: .medium)
                        .monospacedDigit())
                    .foregroundStyle(.white)
                    .lineLimit(1)
                    .padding(.horizontal, 9)
                    .frame(height: 22)
                    .background(Capsule().fill(.black.opacity(0.6)))
                    .shadow(radius: 3)
                    .padding(8)
                    .allowsHitTesting(false)
                    .transition(.opacity)
            }
        }
        .overlay(alignment: .topTrailing) {
            // Always there -- a ⌘ held to find it was hidden from
            // everyone not told; markup gives the stage way.
            if !making, !cropping, model.genMarkupCopy == nil {
                HStack(spacing: 6) {
                    // REJECTED from here, as its tile's trash does: a
                    // scratch result removed -- off the stage and out of
                    // the tray -- an accepted one taken out of the tray.
                    if asset.inTray {
                        Button {
                            model.dropScratch(asset.id)
                        } label: {
                            Image(systemName: "trash.circle.fill")
                                .font(.system(size: 22))
                                .symbolRenderingMode(.palette)
                                .foregroundStyle(.white,
                                                 .black.opacity(0.6))
                                .shadow(radius: 3)
                        }
                        .buttonStyle(.plain)
                        .help(asset.isScratch
                              ? "Reject it: removed from the Scratch Tray and the stage"
                              : "Out of the Scratch Tray and off the stage — it stays in the Asset Library")
                    }
                    // A picture, clip or sound of the tray's ACCEPTED
                    // from here, as its tile's tick does (accepted: lit,
                    // nothing to do).
                    if asset.inTray {
                        Button {
                            model.acceptScratch(asset.id)
                        } label: {
                            Image(systemName: "checkmark.circle.fill")
                                .font(.system(size: 22))
                                .symbolRenderingMode(.palette)
                                .foregroundStyle(
                                    .white,
                                    asset.isScratch
                                        ? Color.black.opacity(0.6)
                                        : Color.accentColor)
                                .shadow(radius: 3)
                        }
                        .buttonStyle(.plain)
                        .disabled(!asset.isScratch)
                        .help(asset.isScratch
                              ? "Accept into the Asset Library, with its prompt and references"
                              : "In the Asset Library")
                    }
                    Button {
                        model.removeFromGenStage(asset.id)
                    } label: {
                        Image(systemName: "xmark.circle.fill")
                            .font(.system(size: 22))
                            .symbolRenderingMode(.palette)
                            .foregroundStyle(.white, .black.opacity(0.6))
                            .shadow(radius: 3)
                    }
                    .buttonStyle(.plain)
                    .help("Take it off the stage")
                }
                .padding(8)
                .transition(.scale.combined(with: .opacity))
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        // A timeline drawn again (continued): its picture again.
        .task(id: "\(asset.id)-\(asset.head)-\(model.genRendered[asset.id]?.lastPathComponent ?? "")") {
            await load()
        }
    }

    @ViewBuilder
    private var content: some View {
        if making {
            GenMakingTile(model: model, asset: asset)
        } else {
            made
        }
    }

    @ViewBuilder
    private var made: some View {
        if sceneAlone {
            // Its view controls below the buttons' row.
            SceneStage(model: model, topClear: 38, transport: false)
                .task(id: "\(asset.id)-\(asset.head)") {
                    if model.scene3D.asset != asset.id {
                        model.scene3D.load(model, asset: asset.id)
                    }
                }
                // The stage going from several to one lays the item out
                // anew: the new viewport appears BEFORE the old one goes,
                // and the old one's close emptied the scene the new one
                // had just loaded. Closed only when the last one goes.
                .onAppear { model.scene3D.holders += 1 }
                .onDisappear {
                    model.scene3D.holders -= 1
                    if model.scene3D.holders <= 0,
                       model.scene3D.asset == asset.id {
                        model.scene3D.holders = 0
                        model.scene3D.close()
                    }
                }
        } else if model.isSceneAsset(asset) {
            ZStack {
                RoundedRectangle(cornerRadius: corner, style: .continuous)
                    .fill(Color.primary.opacity(0.06))
                if asset.head > 0,
                   let img = SceneThumbnails.shared.image(for: asset,
                                                          model: model) {
                    Image(decorative: img, scale: 1)
                        .resizable().aspectRatio(contentMode: .fit)
                        .clipShape(RoundedRectangle(cornerRadius: corner,
                                                    style: .continuous))
                } else {
                    Image(systemName: asset.kind == "gaussians"
                          ? "circle.hexagongrid" : "cube")
                        .font(.system(size: 40, weight: .light))
                        .foregroundStyle(.secondary)
                }
            }
        } else {
            flat
        }
    }

    @ViewBuilder
    private var flat: some View {
        switch asset.kind {
        case "video":
            ZStack {
                if let image {
                    Image(decorative: image, scale: 1)
                        .resizable().aspectRatio(contentMode: .fit)
                }
                if let p = model.genPlayback.players[asset.id] {
                    TileVideo(player: p)
                }
            }
            .clipShape(RoundedRectangle(cornerRadius: corner,
                                        style: .continuous))
            .shadow(color: .black.opacity(0.25), radius: 10, y: 4)
        case "audio":
            ZStack {
                RoundedRectangle(cornerRadius: corner, style: .continuous)
                    .fill(Color.primary.opacity(0.06))
                if let image {
                    Image(decorative: image, scale: 1)
                        .resizable()
                        .padding(12)
                }
                GeometryReader { g in
                    let pb = model.genPlayback
                    let d = asset.info?.seconds ?? pb.duration
                    let x = d > 0 ? min(1, pb.time / d) : 0
                    Rectangle().fill(Color.accentColor)
                        .frame(width: 2)
                        .offset(x: 12 + (g.size.width - 24) * x)
                }
            }
        default:
            if let image {
                Image(decorative: image, scale: 1)
                    .resizable()
                    .aspectRatio(contentMode: .fit)
                    .clipShape(RoundedRectangle(cornerRadius: corner,
                                                style: .continuous))
                    .shadow(color: .black.opacity(0.25), radius: 10, y: 4)
            } else {
                ProgressView().controlSize(.small)
            }
        }
    }

    private func load() async {
        // A timeline: its first frame, as the core draws it.
        if asset.isComposition, asset.kind == "video" {
            guard let core = model.core, let project = model.projectId
            else { return }
            let id = asset.id
            image = await Task.detached(priority: .utility) {
                core.thumbnail(project: project, asset: id, maxPixels: 1600)
                    .flatMap { AppModel.loadImage($0) }
            }.value
            return
        }
        guard let url = asset.url else { return }
        if asset.kind == "audio" {
            image = await AudioWaveform.image(url, width: 1200, height: 360)
            return
        }
        if asset.kind == "video" {
            guard let core = model.core, let project = model.projectId
            else { return }
            let id = asset.id
            image = await Task.detached(priority: .utility) {
                core.thumbnail(project: project, asset: id, maxPixels: 1600)
                    .flatMap { AppModel.loadImage($0) }
            }.value
            return
        }
        image = await Task.detached(priority: .userInitiated) {
            AppModel.loadImage(url)
        }.value
    }
}

/// A generation while it is made -- alone, or a picture of a batch: its
/// latest preview (its tile of a batch's live mosaic) in a viewport of
/// its own, the stage's corners, and over it how far it is and its Stop,
/// as a tray tile shows it.
private struct GenMakingTile: View {
    @Bindable var model: AppModel
    let asset: AssetDTO

    private var preview: CGImage? {
        model.batchCell(of: asset.id)
            ?? (model.batchPlace(of: asset.id) == nil
                ? model.taskThumbs[asset.id] : nil)
    }

    var body: some View {
        let shape = RoundedRectangle(
            cornerRadius: max(model.stageCornerRadius, 6),
            style: .continuous)
        ZStack {
            shape.fill(Color.primary.opacity(0.07))
            // A clip's preview is the whole clip at its step: played, as
            // the editor's stage plays it -- not its last frame held.
            if let clip = model.taskClips[asset.id],
               model.batchPlace(of: asset.id) == nil {
                ClipView(clip: clip, fill: true)
            } else if let preview {
                Image(decorative: preview, scale: 1)
                    .resizable()
                    .aspectRatio(contentMode: .fill)
            } else {
                VStack(spacing: 8) {
                    ProgressView().controlSize(.small)
                    if let at = model.batchPlace(of: asset.id) {
                        Text("Picture \(String(at.index + 1))")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                }
            }
        }
        .clipShape(shape)
        // Its step over the preview, as the editor's stage words the one
        // it watches: "Step 3 of 8", "Low resolution pass", "Refining ·
        // step 2 of 5".
        .overlay(alignment: .top) {
            StageLabel(text: model.previewStepLabel(asset: asset.id))
        }
        .overlay(alignment: .bottom) {
            if let t = model.genTask(of: asset.id) {
                GenTaskProgress(model: model, asset: asset.id, task: t,
                                large: true)
                    .frame(maxWidth: 420)
            }
        }
        .shadow(color: .black.opacity(0.2), radius: 8, y: 3)
    }
}

/// Two pictures compared (DESIGN §10a Gen): the editor's compare canvas
/// -- A the first on the stage, B the second -- in every mode its bar
/// offers, zoomed and panned by itself and by the title bar's group.
private struct GenCompareCanvas: View {
    @Bindable var model: AppModel

    var body: some View {
        // Its card as the editor's stage's (DESIGN §10): the picture's
        // fitted size -- the wipe's line within it -- growing with the
        // zoom to the room, cut at View › Round Stage Corners' radius.
        GeometryReader { g in
            let m = GenStage.shadowRoom
            let room = CGSize(width: max(0, g.size.width - 2 * m),
                              height: max(0, g.size.height - 2 * m))
            let aspect = model.genViewer.layoutAspect
            let fw = min(room.width, room.height * aspect)
            let fit = aspect > 0 ? CGSize(width: fw, height: fw / aspect)
                                 : room
            let size = model.genViewer.card(
                in: StageGrowth(room: room, fit: fit))
            canvas
                .frame(width: size.width, height: size.height)
                .clipShape(RoundedRectangle(
                    cornerRadius: model.stageCornerRadius,
                    style: .continuous))
                .shadow(color: .black.opacity(0.25), radius: 10, y: 4)
                .frame(width: g.size.width, height: g.size.height)
        }
    }

    private var canvas: some View {
        let v = model.genViewer
        return CompareCanvasView(
            imageA: v.a, imageB: v.b, fitA: v.aFit, fitB: v.bFit,
            wipeLine: v.wipeLine,
            labelA: v.aLabel, labelB: v.bLabel, mode: v.mode,
            fitRequest: v.fitRequest,
            actualSizeRequest: v.actualSizeRequest,
            zoomInRequest: v.zoomInRequest,
            zoomOutRequest: v.zoomOutRequest,
            unfitRequest: v.unfitRequest,
            fitMargin: 1, background: nil,
            onViewport: { model.genViewer.setViewport($0) },
            onModeFlip: { model.setGenCompareMode($0) })
            .task(id: model.genStageAssets.map(\.id)) {
                await model.loadGenCompare()
            }
    }
}

/// A tool of the one picture or clip on the stage, in the row under it.
enum GenTool: Hashable {
    case trim, crop, grabFrame, interpolate, writePlan, useAsAudio,
         separate, separateLead, editImage, beginning, end, reference,
         continueClip, guideExtraction, superResolution, to3D
}

/// The tools of the one picture or clip on the stage, in the row under
/// it: a clip's Grab Frame and Interpolate, either's Super Resolution.
/// What they make goes to the Scratch Tray (DESIGN §10a Gen). Short of
/// `room` they fold from the right into a ">>" whose panel holds them, a
/// row each -- as the title bar's groups fold.
private struct GenAssetTools: View {
    @Bindable var model: AppModel
    let asset: AssetDTO
    /// The width the row may take.
    var room: CGFloat = .infinity
    /// Each tool's width as last laid out.
    @State private var widths: [GenTool: CGFloat] = [:]
    @State private var moreOpen = false
    @State private var moreAnchor = MenuAnchor()

    private static let spacing: CGFloat = 10
    private static let more: CGFloat = 36

    /// The box on clips and something to offer: Continue (GenContinue).
    private var continues: Bool {
        model.genContinuable?.id == asset.id
            && !model.genContinueOptions.isEmpty
    }

    /// Those it has, in the row's order.
    private var all: [GenTool] {
        // A timeline (a continuation's): carried on again, no more -- the
        // tools of a file are not its.
        if asset.isComposition { return continues ? [.continueClip] : [] }
        var t: [GenTool] = []
        if model.genCanTrim, asset.kind == "audio" { t.append(.trim) }
        if model.genCanCrop { t.append(.crop) }
        if asset.kind == "video" {
            if model.genCanTrim { t.append(.trim) }
            t += [.grabFrame, .interpolate, .writePlan]
        }
        if asset.kind == "audio" {
            // A clip made to it: MiniMax H3 FL2VA's audio guide.
            if model.activeModality == .video { t.append(.useAsAudio) }
            return t + [.separate, .separateLead]
        }
        if asset.kind == "image" {
            switch model.activeModality {
            case .image: t += [.editImage, .reference]
            case .video: t += [.beginning, .end, .reference]
            default: break
            }
        }
        if continues { t.append(.continueClip) }
        // A picture's object made 3-D, or a scene from a picture or a
        // clip (DESIGN §6c).
        let to3D: [GenTool] = asset.kind == "image" || asset.kind == "video"
            ? [.to3D] : []
        return t + [.guideExtraction] + to3D + [.superResolution]
    }

    /// A tool's width before it was laid out: its glyph and words.
    private func width(_ t: GenTool) -> CGFloat {
        if let w = widths[t] { return w }
        return 44 + 7.5 * CGFloat(title(t).count)
    }

    /// Those shown: every one while the room holds them, else folding
    /// from the right, a ">>" holding the rest.
    private var fit: [GenTool] {
        let tools = all
        func span(_ ts: [GenTool]) -> CGFloat {
            ts.reduce(0) { $0 + width($1) }
                + Self.spacing * CGFloat(max(0, ts.count - 1))
        }
        guard room.isFinite, span(tools) > room else { return tools }
        var keep = tools
        while !keep.isEmpty,
              span(keep) + Self.spacing + Self.more > room {
            keep.removeLast()
        }
        return keep
    }

    var body: some View {
        let tools = all
        let shown = fit
        let folded = tools.filter { !shown.contains($0) }
        HStack(spacing: Self.spacing) {
            ForEach(shown, id: \.self) { t in
                button(t)
                    .onGeometryChange(for: CGFloat.self) {
                        $0.size.width
                    } action: {
                        if abs((widths[t] ?? 0) - $0) > 0.5 { widths[t] = $0 }
                    }
            }
            if !folded.isEmpty {
                TitleBarButton(symbol: "chevron.right.2", title: "More",
                               help: "More tools", on: moreOpen) {
                    moreOpen.toggle()
                }
                .background(MenuAnchorView(anchor: moreAnchor))
                .titleBarCapsule()
                .appKitPopover(isPresented: $moreOpen, arrowEdge: .top) {
                    overflow(folded)
                }
                // Super Resolution or Guide Extraction folded: its panel
                // from the ">>".
                .popover(isPresented: folded.contains(.superResolution)
                             ? $model.genResolveOpen : .constant(false),
                         arrowEdge: .top) {
                    SuperResolutionPanel(model: model, asset: asset) {
                        model.genResolveOpen = false
                    }
                }
                .background(Color.clear.popover(
                    isPresented: folded.contains(.guideExtraction)
                        ? $model.genGuideOpen : .constant(false),
                    arrowEdge: .top) {
                    GuideExtractionPanel(model: model, asset: asset) {
                        model.genGuideOpen = false
                    }
                })
                .overlay(Color.clear.popover(
                    isPresented: folded.contains(.to3D)
                        ? $model.to3DOpen : .constant(false),
                    arrowEdge: .top) {
                    To3DPanel(model: model)
                })
            }
        }
        .fixedSize()
    }

    private func symbol(_ t: GenTool) -> String {
        switch t {
        case .trim: "timeline.selection"
        case .crop: "crop"
        case .grabFrame: "camera.viewfinder"
        case .interpolate: "film.stack"
        case .writePlan: "list.bullet.rectangle"
        case .useAsAudio: "waveform.and.mic"
        case .separate: "person.wave.2"
        case .separateLead: "music.mic"
        case .editImage: "pencil"
        case .beginning: "backward.end"
        case .end: "forward.end"
        case .reference: "plus.rectangle.on.rectangle"
        case .continueClip: "arrow.right.to.line"
        case .guideExtraction: "figure.walk.motion"
        case .superResolution: "arrow.up.left.and.arrow.down.right"
        case .to3D: "cube.transparent"
        }
    }

    /// Its words, as the row shows them.
    private func title(_ t: GenTool) -> String {
        switch t {
        case .trim: String(localized: "Trim")
        case .crop: String(localized: "Crop")
        case .grabFrame: String(localized: "Grab Frame")
        case .interpolate: String(localized: "Interpolate")
        case .writePlan: String(localized: "Write Plan")
        case .useAsAudio: String(localized: "Use as Audio")
        case .separate: String(localized: "Vocals and Accompaniment")
        case .separateLead: String(localized: "Lead and Backing Vocals")
        case .editImage: String(localized: "Edit Image")
        case .beginning: String(localized: "Use as the Beginning")
        case .end: String(localized: "Use as the End")
        case .reference: String(localized: "Use as Reference")
        case .continueClip: String(localized: "Continue")
        case .guideExtraction: String(localized: "Guide Extraction")
        case .superResolution: String(localized: "Super Resolution")
        case .to3D: String(localized: "To 3D")
        }
    }

    /// (Words already in the UI's language: shown as they are.)
    private func key(_ t: GenTool) -> LocalizedStringKey {
        LocalizedStringKey(title(t))
    }

    private func help(_ t: GenTool) -> LocalizedStringKey {
        switch t {
        case .trim:
            "Mark where it begins and ends: what lies between, a new one into the Scratch Tray and onto the stage"
        case .crop:
            "Drag a rectangle on it: what it holds, a new picture or clip into the Scratch Tray and onto the stage"
        case .grabFrame:
            "The frame where the clock is, as a picture in the Scratch Tray"
        case .interpolate:
            model.genCanInterpolate
                ? "The clip at twice its frame rate, its frames between made by RIFE, into the Scratch Tray"
                : "Interpolate: download a RIFE in Settings › Temporal Resampling"
        case .writePlan:
            "A multi-shot plan written from this clip — its shots and camera, what is said and heard, what each shot shows — into the Scratch Tray, opened in the planner"
        case .useAsAudio:
            "The sound the clip is made to — its picture follows it, lips with a voice — kept as its sound: MiniMax H3 FL2VA"
        case .separate:
            model.genCanSeparate("separate")
                ? "Its voice and its accompaniment, each a sound into the Scratch Tray"
                : "Separating: download a BS-RoFormer in Settings › Capabilities › Stem Separation"
        case .separateLead:
            model.genCanSeparate("separate-lead")
                ? "A voice's lead and its backing, each a sound into the Scratch Tray — best on vocals already separated"
                : "Lead and backing: download BS-RoFormer Karaoke in Settings › Capabilities › Stem Separation"
        case .editImage:
            "The picture the prompt edits — in place of the one it edited"
        case .beginning:
            "The picture the clip opens on — MiniMax H3 FL2VA"
        case .end:
            "The picture the clip ends on — MiniMax H3 FL2VA"
        case .reference:
            model.activeModality != .video
                ? "At the end of the prompt's row, a reference the picture draws on"
                : model.catalog.first { $0.id == model.modelChoice }?
                    .referencesBeside == true
                ? "At the end of the prompt's row, a reference the clip draws on beside its first and last frames — MiniMax H3 FL2VA"
                : "At the end of the prompt's row, a reference the clip draws on — MiniMax H3 Ref2VA"
        case .continueClip:
            "Continue the clip from its end — its picture and sound, or the latents it kept — into a timeline in the Scratch Tray holding the clip and what carries it on"
        case .guideExtraction:
            "Its depth, its people's poses or its edges, drawn as a guide a clip can follow — MiniMax H3 FL2VA's ControlNet — into the Scratch Tray"
        case .superResolution:
            "Restore it larger, into the Scratch Tray"
        case .to3D:
            "Make it 3-D — a picture's object as a textured mesh or a cloud of 3-D Gaussians, or the scene a picture or a clip shows — into the Scratch Tray"
        }
    }

    private func off(_ t: GenTool) -> Bool {
        switch t {
        case .interpolate: !model.genCanInterpolate
        case .separate: !model.genCanSeparate("separate")
        case .separateLead: !model.genCanSeparate("separate-lead")
        default: false
        }
    }

    private func act(_ t: GenTool) {
        switch t {
        case .trim: model.beginGenTrim()
        case .crop: model.beginGenCrop()
        case .grabFrame: model.genGrabFrame()
        case .interpolate: model.genInterpolate()
        case .writePlan: model.genWritePlan()
        case .useAsAudio: model.genUseAsAudio()
        case .separate: model.genSeparate("separate")
        case .separateLead: model.genSeparate("separate-lead")
        case .editImage: model.genEditImage()
        case .beginning: model.genUseAsKeyframe(.first)
        case .end: model.genUseAsKeyframe(.last)
        case .reference: model.genUseAsReference()
        case .continueClip:
            GenContinueButton.popUp(model: model, from: moreAnchor)
        case .guideExtraction: model.genGuideOpen.toggle()
        case .superResolution: model.genResolveOpen.toggle()
        case .to3D: model.to3DOpen.toggle()
        }
    }

    @ViewBuilder private func button(_ t: GenTool) -> some View {
        switch t {
        case .continueClip:
            GenContinueButton(model: model)
        case .to3D:
            To3DButton(model: model)
        case .guideExtraction:
            TitleBarButton(symbol: symbol(t), title: key(t), help: help(t),
                           on: model.genGuideOpen, labeled: true) {
                act(t)
            }
            .titleBarCapsule()
            .popover(isPresented: $model.genGuideOpen, arrowEdge: .top) {
                GuideExtractionPanel(model: model, asset: asset) {
                    model.genGuideOpen = false
                }
            }
        case .superResolution:
            TitleBarButton(symbol: symbol(t), title: key(t), help: help(t),
                           on: model.genResolveOpen, labeled: true) {
                act(t)
            }
            .titleBarCapsule()
            .popover(isPresented: $model.genResolveOpen, arrowEdge: .top) {
                SuperResolutionPanel(model: model, asset: asset) {
                    model.genResolveOpen = false
                }
            }
        default:
            TitleBarButton(symbol: symbol(t), title: key(t), help: help(t),
                           labeled: true) {
                act(t)
            }
            .disabled(off(t))
            .titleBarCapsule()
        }
    }

    /// The ">>" panel: the tools folded out of the row, a row each.
    private func overflow(_ folded: [GenTool]) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            ForEach(folded, id: \.self) { t in
                Button {
                    moreOpen = false
                    // A popover or a menu of its own: once the panel goes.
                    if t == .continueClip || t == .superResolution
                        || t == .guideExtraction || t == .to3D {
                        DispatchQueue.main.asyncAfter(deadline: .now() + 0.2) {
                            act(t)
                        }
                    } else {
                        act(t)
                    }
                } label: {
                    Label(key(t), systemImage: symbol(t))
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.vertical, 4)
                        .padding(.horizontal, 6)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .disabled(off(t))
                .help(help(t))
            }
        }
        .padding(10)
        .frame(minWidth: 220)
    }
}

/// Super Resolution's popover: the upscaler -- those here that restore
/// its kind, Settings › Upscaling's first -- the scale, 1x to 4x on a
/// slider that snaps to whole ratios or typed, then Upscale.
private struct SuperResolutionPanel: View {
    @Bindable var model: AppModel
    let asset: AssetDTO
    let done: () -> Void
    @State private var upscaler = ""
    @State private var scale: Double = 2
    @State private var typed = "2"

    var body: some View {
        let choices = model.genUpscalers(for: asset.kind)
        VStack(alignment: .leading, spacing: 14) {
            Text("Super Resolution")
                .font(.headline)
            if choices.isEmpty {
                Text("No upscaler for this here: download one in Settings › Capabilities › Upscalers.")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            } else {
                Picker("Model", selection: $upscaler) {
                    ForEach(choices) { u in
                        Text(verbatim: u.name).tag(u.id)
                    }
                }
                .pickerStyle(.menu)
            }
            HStack(spacing: 10) {
                Text("Scale")
                Slider(value: Binding(
                    get: { min(4, max(1, scale)) },
                    set: { v in
                        scale = v.rounded()
                        typed = Self.text(scale)
                    }), in: 1...4, step: 1)
                    .frame(width: 170)
                TextField("Scale", text: $typed)
                    .labelsHidden()
                    .frame(width: 48)
                    .multilineTextAlignment(.trailing)
                    .capsuleTextField()
                    .onSubmit(take)
                    .onChange(of: typed) { _, _ in take() }
                Text(verbatim: "×")
                    .foregroundStyle(.secondary)
            }
            if let f = asset.info?.frame, f.w > 0, f.h > 0 {
                let w = Self.even(Double(f.w) * scale)
                let h = Self.even(Double(f.h) * scale)
                Text(verbatim: "\(f.w) × \(f.h) → \(w) × \(h)")
                    .font(.caption.monospacedDigit())
                    .foregroundStyle(.secondary)
            }
            HStack {
                Spacer()
                Button {
                    model.genSuperResolution(model: upscaler, scale: scale)
                    done()
                } label: {
                    Text("Upscale").padding(.horizontal, 8)
                }
                .buttonStyle(.borderedProminent)
                .buttonBorderShape(.capsule)
                .keyboardShortcut(.defaultAction)
                .disabled(upscaler.isEmpty || scale <= 1)
            }
        }
        .padding(16)
        .frame(width: 340)
        .onAppear {
            upscaler = model.genDefaultUpscaler(for: asset.kind) ?? ""
        }
    }

    /// The typed scale, held to 1...4 -- a whole ratio or between.
    private func take() {
        let t = typed.replacingOccurrences(of: "×", with: "")
            .replacingOccurrences(of: "x", with: "")
            .trimmingCharacters(in: .whitespaces)
        guard let v = Double(t), v.isFinite else { return }
        scale = min(4, max(1, v))
    }

    private static func text(_ v: Double) -> String {
        v == v.rounded() ? String(Int(v)) : String(format: "%.2f", v)
    }

    private static func even(_ x: Double) -> Int {
        max(2, Int((x / 2).rounded()) * 2)
    }
}

/// Guide Extraction's popover (DESIGN §4e Guides): what the guide is of --
/// Depth, Pose, Edges (Canny: no model) -- the model that extracts it
/// here, its own settings, then Extract. Its result, a picture or a clip
/// of the same length, goes to the Scratch Tray and the stage: a CONTROL
/// CLIP a MiniMax H3 FL2VA clip follows.
struct GuideExtractionPanel: View {
    @Bindable var model: AppModel
    let asset: AssetDTO
    let done: () -> Void
    @State private var chosen: [GuideKind: String] = [:]
    // Read at: its short side at most (0 its own).
    @State private var shortSide = 768
    // Depth's.
    @State private var gray = true
    @State private var buffered = true
    @State private var window = 16
    // Pose's.
    @State private var openpose = true
    @State private var body_ = true
    @State private var hands = true
    @State private var face = true
    @State private var feet = false
    @State private var overPicture = false
    // Set by the person, else the model's own (RTMW's on; Sapiens' on a
    // picture, off on a clip, where it doubles the work).
    @State private var flipTest: Bool?
    // A dancer and their mirror: one figure kept, its reflection mending it.
    @State private var mirror = false
    @State private var confidence = 0.3
    // Edges' (Canny, OpenCV's scale: ControlNet's annotator's 100 / 200).
    @State private var lowThreshold = 100.0
    @State private var highThreshold = 200.0
    @State private var sobel5 = false
    @State private var l2 = false
    @State private var luma = false
    @State private var invert = false
    // Clay's: what it is of (nil: people where a normal model is here,
    // else the scene), its light, the depth model.
    @State private var claySubject: String?
    @State private var clayLight = "left"
    @State private var depthChoice: String?

    // The rows' segments, menus and sliders one width; the labels' too.
    @State private var rowWidth: CGFloat = Self.rowWidth
    @State private var kindWidth: CGFloat = 0
    @State private var labelWidth: CGFloat = 0
    private static let rowWidth: CGFloat = 280

    private var clip: Bool { asset.kind == "video" }
    private var kind: GuideKind { model.genGuideKind }

    var body: some View {
        let models = model.genGuideModels(kind)
        VStack(alignment: .leading, spacing: 12) {
            FilledSegments(items: GuideKind.allCases.map {
                               (tag: $0, label: $0.title) },
                           selection: bound($model.genGuideKind),
                           width: $kindWidth)
                .fixedSize()
                .frame(maxWidth: .infinity)
            if let note = note(models) {
                Text(note)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .multilineTextAlignment(.center)
                    .frame(width: Self.rowWidth + 80)
                    .fixedSize(horizontal: false, vertical: true)
            }
            if kind == .edges ? model.genGuideRuns(.edges)
                : kind == .clay ? model.genGuideRuns(.clay)
                    && (!models.isEmpty || !depthModels.isEmpty)
                : !models.isEmpty {
                rows(models)
            }
            HStack {
                Spacer()
                Button("Extract") {
                    model.genExtractGuide(kind, model: modelId(models),
                                          options: options)
                    done()
                }
                .buttonStyle(.borderedProminent)
                .keyboardShortcut(.defaultAction)
                .disabled(!ready(models) || !model.genGuideRuns(kind))
            }
        }
        .padding(16)
        .fixedSize()
        .capsuleControls()
        .tint(.accentColor)
        .onAppear {
            shortSide = clip ? 768 : 0
        }
    }

    /// What the kind is, or why it cannot run here.
    private func note(_ models: [ModelOption]) -> String? {
        switch kind {
        case .edges:
            model.genGuideRuns(.edges)
                ? String(localized: "Canny, as ControlNet's annotator draws edges: no model to download.")
                : String(localized: "This engine has no edge detector: update Valtz for a newer vpipe.")
        case .depth:
            models.isEmpty
                ? String(localized: "No depth model here: download Depth Pro 2 in Settings › Capabilities › Depth Estimation.")
                : nil
        case .pose:
            models.isEmpty
                ? String(localized: "No pose model here: download Sapiens or RTMW, and the YOLOX person detector beside it, in Settings › Capabilities › Pose Estimation.")
                : nil
        case .clay:
            !model.genGuideRuns(.clay)
                ? String(localized: "This engine draws no clay model: update Valtz for a newer one.")
                : models.isEmpty && depthModels.isEmpty
                ? String(localized: "No model here: download Sapiens 2 Normal (people) in Settings › Capabilities › Surface Normals, or Depth Pro 2 (the scene) in Depth Estimation.")
                : subject != "scene" && models.isEmpty
                ? String(localized: "People need Sapiens 2 Normal: download it in Settings › Capabilities › Surface Normals.")
                : subject != "people" && depthModels.isEmpty
                ? String(localized: "The scene needs a depth model: download Depth Pro 2 in Settings › Capabilities › Depth Estimation.")
                : String(localized: "Grey clay under one light: people from Sapiens 2's normals, where Vision finds them; the rest from a depth model's depth.")
        }
    }

    /// Whether Extract can run: the models its kind -- and clay's subject
    /// -- needs are here.
    private func ready(_ models: [ModelOption]) -> Bool {
        switch kind {
        case .edges: true
        case .clay:
            (subject == "scene" || !models.isEmpty)
                && (subject == "people" || !depthModels.isEmpty)
        default: !models.isEmpty
        }
    }

    /// Clay's subject: as chosen, else people where a normal model is
    /// here, else the scene.
    private var subject: String {
        claySubject
            ?? (model.genGuideModels(.clay).isEmpty ? "scene" : "people")
    }

    private var depthModels: [ModelOption] { model.genGuideModels(.depth) }

    private var depthId: String {
        depthChoice ?? depthModels.first?.model ?? ""
    }

    private func modelId(_ models: [ModelOption]) -> String {
        if kind == .clay && subject == "scene" { return depthId }
        return kind == .edges ? ""
            : chosen[kind] ?? models.first?.model ?? ""
    }

    /// The chosen model's family: RTMW's flip test is cheap, Sapiens'
    /// doubles a clip's work.
    private var rtmw: Bool {
        modelId(model.genGuideModels(.pose)).hasPrefix("rtmw")
    }

    private var flips: Bool { flipTest ?? (rtmw || !clip) }

    private func bound<T>(_ b: Binding<T>) -> Binding<T?> {
        Binding { b.wrappedValue } set: { if let v = $0 { b.wrappedValue = v } }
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

    /// A slider the rows' width, its value after it.
    private func slider(_ v: Binding<Double>, in range: ClosedRange<Double>,
                        step: Double, format: String) -> some View {
        HStack(spacing: 8) {
            Slider(value: Binding(get: { v.wrappedValue },
                                  set: { v.wrappedValue =
                                             ($0 / step).rounded() * step }),
                   in: range)
            Text(verbatim: String(format: format, v.wrappedValue))
                .font(.caption.monospacedDigit())
                .foregroundStyle(.secondary)
                .frame(width: 34, alignment: .trailing)
        }
        .frame(width: rowWidth)
    }

    private func rows(_ models: [ModelOption]) -> some View {
        Grid(alignment: .leading, horizontalSpacing: 10, verticalSpacing: 8) {
            if kind == .clay {
                GridRow {
                    label("Subject")
                    segments([("people", String(localized: "People")),
                              ("scene", String(localized: "Scene")),
                              ("both", String(localized: "Both"))],
                             Binding(get: { subject },
                                     set: { claySubject = $0 }))
                        .help("People: drawn from Sapiens 2's normals where Vision finds a person, the rest black. Scene: everything from a depth model's depth. Both: people from their normals over the scene from its depth")
                }
            }
            if kind != .edges && (kind != .clay || subject != "scene") {
                GridRow {
                    label("Model")
                    CapsuleMenu(title: String(localized: "Model"),
                                items: models.map {
                                    CapsuleMenu.Item(value: $0.model,
                                                     label: $0.name)
                                },
                                selection: modelId(models),
                                width: rowWidth) { chosen[kind] = $0 }
                }
            }
            if kind == .clay && subject != "people" {
                GridRow {
                    label("Depth Model")
                    CapsuleMenu(title: String(localized: "Depth Model"),
                                items: depthModels.map {
                                    CapsuleMenu.Item(value: $0.model,
                                                     label: $0.name)
                                },
                                selection: depthId,
                                width: rowWidth) { depthChoice = $0 }
                }
            }
            GridRow {
                label("Read at")
                segments([(0, String(localized: "Own")), (512, "512"),
                          (768, "768"), (1080, "1080")], $shortSide)
                    .help("Its short side at most, in pixels: a clip it is to guide is fitted to its frame anyway, and smaller is faster")
            }
            switch kind {
            case .edges: edgeRows
            case .depth: depthRows
            case .pose: poseRows
            case .clay: clayRows
            }
        }
    }

    @ViewBuilder private var edgeRows: some View {
        GridRow {
            label("Low")
            slider($lowThreshold, in: 0...500, step: 5, format: "%.0f")
                .help("A gradient past this is an edge where it joins a strong one: lower finds more texture")
        }
        GridRow {
            label("High")
            slider($highThreshold, in: 0...500, step: 5, format: "%.0f")
                .help("A gradient past this is a strong edge: ControlNet's examples use 100 and 200")
        }
        GridRow {
            label("Sobel")
            segments([(false, "3 × 3"), (true, "5 × 5")], $sobel5)
                .help("The derivative's size: 5 × 5 gives gradients four to eight times larger, so it wants higher thresholds")
        }
        GridRow {
            label("Read")
            segments([(false, String(localized: "Every Colour")),
                      (true, String(localized: "Brightness"))], $luma)
                .help("Every colour: each pixel's strongest channel, as cv2.Canny reads a colour picture. Brightness alone loses edges between colours of one brightness")
        }
        GridRow {
            label("Options")
            HStack(spacing: 12) {
                Toggle("L2 Magnitude", isOn: $l2)
                    .help("The gradient's length, √(dx² + dy²), in place of |dx| + |dy|")
                Toggle("Black on White", isOn: $invert)
                    .help("Black edges on white: a ControlNet reads white on black")
            }
            .toggleStyle(.checkbox)
        }
    }

    @ViewBuilder private var depthRows: some View {
        GridRow {
            label("Look")
            segments([(true, String(localized: "Grey (for ControlNet)")),
                      (false, String(localized: "Colour"))], $gray)
                .help("Grey, near light and far dark, is what a depth ControlNet reads; colour is to look at")
        }
        if clip {
            GridRow {
                label("Frames")
                segments([(true, String(localized: "Steadier")),
                          (false, String(localized: "As They Come"))],
                         $buffered)
                    .help("Steadier: each frame sees the frames after it too, in overlapping windows. As They Come: from the frames before alone")
            }
            GridRow {
                label("Window")
                segments([(8, "8"), (16, "16"), (32, "32"), (64, "64")],
                         $window)
                    .help("Frames read together: more is steadier and holds more memory")
            }
        }
    }

    @ViewBuilder private var clayRows: some View {
        GridRow {
            label("Light")
            segments([("left", String(localized: "Left")),
                      ("right", String(localized: "Right")),
                      ("top", String(localized: "Top")),
                      ("front", String(localized: "Front"))], $clayLight)
                .help("Where the key light comes from: from above at the left or the right, from above, or from the camera")
        }
    }

    @ViewBuilder private var poseRows: some View {
        GridRow {
            label("Style")
            segments([(true, "OpenPose"),
                      (false, String(localized: "Model's Skeleton"))],
                     $openpose)
                .help("OpenPose is drawn as DWPose draws it: what pose ControlNets were trained on")
        }
        if openpose {
            GridRow {
                label("Parts")
                HStack(spacing: 12) {
                    Toggle("Body", isOn: $body_)
                    Toggle("Hands", isOn: $hands)
                    Toggle("Face", isOn: $face)
                    Toggle("Feet", isOn: $feet)
                }
                .toggleStyle(.checkbox)
            }
        }
        GridRow {
            label("Drawn on")
            segments([(false, String(localized: "Black")),
                      (true, String(localized: "The Picture"))],
                     $overPicture)
        }
        GridRow {
            label("Find people at")
            slider($confidence, in: 0.1...0.9, step: 0.05, format: "%.2f")
                .help("The person detector's confidence: lower finds more people, and more that are not")
        }
        GridRow {
            label("Flip Test")
            Toggle("Read Mirrored Too", isOn: Binding(
                get: { flips },
                set: { flipTest = $0 }))
                .toggleStyle(.checkbox)
                .help(rtmw ? "Each person also read mirrored and the two averaged: steadier, and cheap with RTMW"
                           : "Each person also read mirrored and the two averaged: steadier, twice the work with Sapiens")
        }
        GridRow {
            label("Mirror")
            Toggle("A Dancer and Their Reflection", isOn: $mirror)
                .toggleStyle(.checkbox)
                // Every pose model's layout has its left and right known:
                // RTMW's COCO-WholeBody, Sapiens 2's Goliath.
                .help("A dancer and their reflection in a mirror read as one: the one facing the camera kept, the other filling in what it missed and steadying it")
        }
    }

    private var options: [String: Any] {
        var o: [String: Any] = ["short_side": shortSide]
        switch kind {
        case .depth:
            o["look"] = gray ? "gray" : "color"
            o["video_mode"] = buffered ? "buffered" : "unbuffered"
            o["window"] = window
        case .pose:
            o["style"] = openpose ? "openpose" : "skeleton"
            o["body"] = body_
            o["hands"] = hands
            o["face"] = face
            o["feet"] = feet
            o["over"] = overPicture ? "picture" : "black"
            o["flip_test"] = flips
            o["confidence"] = confidence
            if mirror { o["mirror"] = true }
        case .clay:
            o["subject"] = subject
            o["light"] = clayLight
            if subject != "people" { o["depth_model"] = depthId }
        case .edges:
            o["low_threshold"] = lowThreshold
            o["high_threshold"] = highThreshold
            o["aperture"] = sobel5 ? 5 : 3
            o["l2_gradient"] = l2
            o["channels"] = luma ? "luma" : "color"
            o["invert"] = invert
        }
        return o
    }
}

/// Nothing on the stage: where to bring something from. (What is being
/// made goes on the stage as it begins.)
private struct GenEmptyStage: View {
    @Bindable var model: AppModel

    var body: some View {
        VStack(spacing: 12) {
            // The editor's mark, its sweep once as Gen first shows it.
            HeroMark(sweep: model.markSweep, replay: model.replaySweep)
                .opacity(model.fleetServing == nil ? 1 : 0)
                .onAppear { model.startupSweep("gen") }
            Text("Drag pictures, clips and sounds here from the Scratch Tray, the Asset Library or the Finder — or double-click one")
                .font(.callout)
                .foregroundStyle(.secondary)
                .multilineTextAlignment(.center)
                .frame(maxWidth: 320)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
}

/// The zoom of the Gen stage's one picture or clip, or of two compared
/// (DESIGN §10a Gen): laid at its zoom, moved by its pan, cut at the
/// room -- dragged, scrolled and pinched as the editor's stage is (the
/// scroll by Settings' Pointing Device), the title bar's group and keys
/// setting it through the model.
private struct GenZoomFrame<Content: View>: View {
    @Bindable var model: AppModel
    /// The picture's own pixels.
    let pixels: CGSize
    @ViewBuilder let content: (CGSize) -> Content
    @State private var monitor: Any?
    @State private var dragFrom: CGSize?

    private var backing: CGFloat {
        model.editorWindow?.backingScaleFactor ?? 2
    }

    var body: some View {
        GeometryReader { g in
            // Fitted inside a margin, its shadow whole: fitted to the
            // room itself, cut at it, the shadow went at the top and
            // the bottom (the side the picture filled).
            let m = GenStage.shadowRoom
            let fit = min(max(1, g.size.width - 2 * m) / pixels.width,
                          max(1, g.size.height - 2 * m) / pixels.height)
                * backing
            let z = model.genZoom ?? fit
            let size = CGSize(width: pixels.width * z / backing,
                              height: pixels.height * z / backing)
            let zoomed = model.genZoom != nil
            content(size)
                .frame(width: size.width, height: size.height)
                .offset(zoomed ? model.genPan : .zero)
                .frame(width: g.size.width, height: g.size.height)
                // Cut at the room once zoomed past it; until then the
                // cut lies past the margin, the shadow inside it.
                .clipShape(RoundedRectangle(
                    cornerRadius: model.stageCornerRadius,
                    style: .continuous)
                    .inset(by: zoomed ? 0 : -m))
                .contentShape(Rectangle())
                // Zoomed past the room: a drag pans (the wipe's divider
                // and an item's edge keep theirs).
                .gesture(DragGesture(minimumDistance: 2)
                    .onChanged { v in
                        let from = dragFrom ?? model.genPan
                        dragFrom = from
                        model.genPan = model.genClamped(CGSize(
                            width: from.width + v.translation.width,
                            height: from.height + v.translation.height),
                            zoom: z)
                    }
                    .onEnded { _ in dragFrom = nil },
                    including: zoomed && model.genCropShown == nil
                        ? .all : .subviews)
                .onGeometryChange(for: CGRect.self) {
                    $0.frame(in: .global)
                } action: { r in
                    model.genRoomFrame = r
                    model.genRoom = r.size
                }
                .onAppear { report(fit) }
                .onChange(of: fit) { report(fit) }
        }
        .onAppear { watch(true) }
        .onDisappear { watch(false) }
    }

    private func report(_ fit: CGFloat) {
        model.genBacking = backing
        if model.genFitZoom != fit { model.genFitZoom = fit }
    }

    /// The scroll and the pinch over it: a monitor (no view of the stage
    /// takes them).
    private func watch(_ on: Bool) {
        if on, monitor == nil {
            monitor = NSEvent.addLocalMonitorForEvents(
                matching: [.scrollWheel, .magnify]
            ) { [weak model] e in
                guard let model, model.genZoomable,
                      let w = e.window, w === model.editorWindow,
                      let h = w.contentView?.bounds.height else { return e }
                let p = CGPoint(x: e.locationInWindow.x,
                                y: h - e.locationInWindow.y)
                let r = model.genRoomFrame
                guard r.contains(p) else { return e }
                let about = CGSize(width: p.x - r.midX, height: p.y - r.midY)
                if e.type == .magnify {
                    model.genZoom(by: 1 + e.magnification, about: about,
                                  animated: false)
                    return nil
                }
                switch StageScroll.of(e, device: StageScroll.device) {
                case .pan(let dx, let dy)?:
                    guard model.genZoom != nil else { return e }
                    model.genPanBy(CGSize(width: dx, height: -dy))
                    return nil
                case .zoom(let f)?:
                    model.genZoom(by: f, about: about, animated: false)
                    return nil
                case nil:
                    return e
                }
            }
        } else if !on, let m = monitor {
            NSEvent.removeMonitor(m)
            monitor = nil
        }
    }
}

/// The Gen stage's transport: everything played in step -- |< play / pause
/// >|, where the clock is along the longest, mute (two clips or more
/// muted always), loop.
struct GenTransport: View {
    @Bindable var model: AppModel
    @Bindable var playback: GenPlayback
    /// The crop's row beside it: no Loop or mute (kept as they were),
    /// no fast wind.
    var compact = false
    /// The width it may take: the whole -- Loop, the sound, seven
    /// buttons -- else the five, else three (|< ▶ >|).
    var room: CGFloat = .infinity
    /// Each form's own width, measured out of sight.
    @State private var widths: [Int: CGFloat] = [:]

    /// 0 the whole, 1 the five, 2 the three: the first that fits.
    private var level: Int {
        let first = compact ? 1 : 0
        for l in first...2 {
            guard let w = widths[l] else { return first }
            if w <= room { return l }
        }
        return 2
    }

    var body: some View {
        form(level)
            // Each measured where it is not seen: what decides the one
            // shown.
            .background {
                ZStack {
                    ForEach(0..<3, id: \.self) { l in
                        form(l, measured: true)
                            .fixedSize()
                            .onGeometryChange(for: CGFloat.self) {
                                $0.size.width
                            } action: { widths[l] = $0 }
                    }
                }
                .hidden()
                .allowsHitTesting(false)
                // No ⌘? labels for the copies measured.
                .environment(\.shortcutHintsHidden, true)
            }
    }

    /// `measured`: a copy laid out out of sight for its width alone --
    /// its mute button with no menu: bound to the same flag, its popover
    /// and the one shown presented and dismissed each other, the menu
    /// opening and closing as it liked.
    private func form(_ l: Int, measured: Bool = false) -> some View {
        let menu = !measured && l == 0
        return HStack(spacing: 10) {
            if l == 0 {
                TitleBarButton(symbol: "repeat", title: "Loop",
                               help: playback.loop
                                   ? "Play once"
                                   : "Play again and again",
                               on: playback.loop) { playback.loop.toggle() }
                    .titleBarCapsule()
            }
            TransportButtons(
                rate: playback.rate,
                muted: playback.silent,
                sound: model.genFrameRate.isMilliseconds, events: false,
                compact: l == 1, minimal: l == 2,
                // Several on the stage: which one is heard, chosen.
                muteMenu: playback.choosing && menu
                    ? AnyView(GenSoundChooser(model: model,
                                              playback: playback))
                    : nil,
                muteMenuShown: menu ? $playback.soundMenuOpen
                                    : .constant(false),
                act: .init(
                    mute: { playback.muted.toggle() },
                    // |< >|: a trim's marks first, then the ends.
                    previous: { model.genPrevious() },
                    rewind: { playback.fastRewind() },
                    stepBack: { model.genStep(-1) },
                    playPause: {
                        playback.rate == 1 ? playback.pause()
                            : playback.play()
                    },
                    stepForward: { model.genStep(1) },
                    forward: { playback.fastForward() },
                    next: { model.genNext() }))
        }
    }
}

/// The mute button's popover where several items are on the stage: the
/// stage in little -- laid as its grid lays them -- each clip and sound
/// numbered in order, the one heard lit; a click hears it (the others
/// muted), Mute All under them hears none. Pictures stand as they lie,
/// faint, no number.
struct GenSoundChooser: View {
    @Bindable var model: AppModel
    @Bindable var playback: GenPlayback

    /// The little stage's width at most.
    private static let width: CGFloat = 260

    var body: some View {
        let items = model.genStageAssets
        let sounding = items.filter { playback.players[$0.id] != nil }
        let room = playback.stageRoom.width > 0 && playback.stageRoom.height > 0
            ? playback.stageRoom : CGSize(width: 16, height: 9)
        // The stage scaled to the popover: its shape kept, its grid laid
        // in it as the stage lays it.
        let scale = Self.width / room.width
        let little = CGSize(width: Self.width,
                            height: min(220, room.height * scale))
        let gap = GenStage.gap * scale
        let shape = GenStage.gridShape(items.map(GenStage.aspect(of:)),
                                       in: little, gap: max(3, gap))
        let cols = shape.cols
        let rows = Int((Double(items.count) / Double(cols)).rounded(.up))
        VStack(spacing: 12) {
            Text("Hear")
                .font(.headline)
                .frame(maxWidth: .infinity, alignment: .leading)
            VStack(spacing: max(3, gap)) {
                ForEach(0..<rows, id: \.self) { r in
                    HStack(spacing: max(3, gap)) {
                        ForEach(items[(r * cols)..<min(items.count,
                                                      (r + 1) * cols)]) { a in
                            cell(a, number: sounding.firstIndex {
                                $0.id == a.id
                            }.map { $0 + 1 })
                            .frame(width: shape.cell.width,
                                   height: shape.cell.height)
                        }
                    }
                }
            }
            .frame(width: little.width, height: little.height)
            Button {
                playback.heard = nil
            } label: {
                Label("Mute All", systemImage: "speaker.slash.fill")
                    .frame(maxWidth: .infinity)
            }
            .buttonStyle(.bordered)
            .buttonBorderShape(.capsule)
            .controlSize(.large)
            .tint(playback.heard == nil ? .accentColor : nil)
            .help("No clip or sound heard")
        }
        .padding(14)
        .frame(width: Self.width + 28)
    }

    @ViewBuilder
    private func cell(_ a: AssetDTO, number: Int?) -> some View {
        let heard = playback.heard == a.id
        let shape = RoundedRectangle(cornerRadius: 5, style: .continuous)
        if let number {
            Button {
                playback.heard = a.id
            } label: {
                ZStack {
                    shape.fill(heard ? Color.accentColor
                                     : Color.secondary.opacity(0.22))
                    VStack(spacing: 2) {
                        Text(String(number))
                            .font(.system(size: 17, weight: .semibold,
                                          design: .rounded))
                        Image(systemName: heard
                            ? "speaker.wave.2.fill"
                            : a.kind == "audio" ? "waveform" : "film")
                            .font(.system(size: 10))
                    }
                    .foregroundStyle(heard ? Color.white : Color.primary)
                }
                .contentShape(shape)
            }
            .buttonStyle(.plain)
            .help(heard ? String(localized: "\(a.name) is heard")
                        : String(localized: "Hear \(a.name)"))
        } else {
            // A picture: where it lies, not heard.
            shape.fill(Color.secondary.opacity(0.08))
                .overlay(Image(systemName: "photo")
                    .font(.system(size: 10))
                    .foregroundStyle(.tertiary))
        }
    }
}

/// The editor's scrubber over Gen's clock: the time, the track, the
/// length -- a clip's timecode, a sound's milliseconds.
struct GenScrubber: View {
    @Bindable var model: AppModel

    var body: some View {
        let r = model.genFrameRate
        let t = model.genTrimShown
        ScrubberRow(frame: r.frame(at: model.genPlayback.time),
                    length: model.genFrameCount,
                    units: r,
                    marks: (t?.markIn.map { r.frame(at: t!.seconds($0)) },
                            t?.markOut.map { r.frame(at: t!.seconds($0)) }),
                    seek: { model.genSeekFrame($0) },
                    letGo: { model.genScrubbed($0, resume: $1) },
                    rate: { model.genPlayback.rate },
                    step: { model.genStep($0) })
    }
}

/// A Gen stage item's EDGE: dragged, the item goes -- into the prompt box
/// a reference, as the editor's stage's edge does. Four strips round it
/// (macOS 26 takes a drag source's whole frame, whatever its shape).
private struct GenEdgeBand: View {
    @Bindable var model: AppModel
    let asset: AssetDTO
    @State private var over: Set<Int> = []

    static let band: CGFloat = 14

    var body: some View {
        GeometryReader { g in
            let w = g.size.width, h = g.size.height
            let b = min(Self.band, w / 4, h / 4)
            let strips = [
                CGRect(x: 0, y: 0, width: w, height: b),
                CGRect(x: 0, y: h - b, width: w, height: b),
                CGRect(x: 0, y: b, width: b, height: max(0, h - 2 * b)),
                CGRect(x: w - b, y: b, width: b, height: max(0, h - 2 * b)),
            ]
            ZStack(alignment: .topLeading) {
                ForEach(0..<4, id: \.self) { i in
                    let r = strips[i]
                    Color.clear
                        .contentShape(Rectangle())
                        .frame(width: r.width, height: r.height)
                        .onContinuousHover { phase in
                            switch phase {
                            case .active: over.insert(i)
                            case .ended: over.remove(i)
                            }
                        }
                        .pointerStyle(.grabIdle)
                        .help("Drag into the prompt box to use it as a reference")
                        .onDrag {
                            genLog.info("drag from the stage's edge")
                            return NSItemProvider(object:
                                AppModel.assetDrag([asset.id]) as NSString)
                        } preview: {
                            preview
                        }
                        .offset(x: r.minX, y: r.minY)
                }
            }
            .frame(width: w, height: h, alignment: .topLeading)
            // Over the edge: ready, a light rim shows where to take it.
            .overlay {
                if !over.isEmpty || model.genHoverShown == asset.id {
                    RoundedRectangle(cornerRadius: model.stageCornerRadius,
                                     style: .continuous)
                        .strokeBorder(Color.white.opacity(0.9),
                                      lineWidth: 3)
                        .shadow(color: .black.opacity(0.4), radius: 3)
                        .allowsHitTesting(false)
                }
            }
        }
    }

    private var preview: some View {
        Image(systemName: asset.kind == "video" ? "film"
                          : asset.kind == "audio" ? "waveform" : "photo")
            .font(.system(size: 26))
            .foregroundStyle(.white)
            .frame(width: 72, height: 56)
            .background(RoundedRectangle(cornerRadius: 8)
                .fill(.black.opacity(0.55)))
    }
}

/// Dropped on the Gen stage: tiles -- from the tray, the library, several
/// at once -- each put on it, after what is there; or media from OUTSIDE
/// -- the Finder's files, a folder's media, a browser's picture --
/// taken as the Scratch Tray takes them (imported as scratch) and put on
/// the stage too.
struct GenStageDrop: DropDelegate {
    let model: AppModel
    @Binding var targeted: Bool

    private var pasteboard: NSPasteboard { DragBoard.pasteboard }

    func validateDrop(info: DropInfo) -> Bool {
        guard model.genMode else { return false }
        let pb = pasteboard
        let ids = DroppedMedia.rows(pb)
        if !ids.isEmpty {
            return ids.contains { !model.genStage.contains($0) }
        }
        return !model.agentHolds && DroppedMedia.peek(pb).media
    }

    func dropEntered(info: DropInfo) {
        if validateDrop(info: info) { targeted = true }
    }

    func dropExited(info: DropInfo) { targeted = false }

    func performDrop(info: DropInfo) -> Bool {
        targeted = false
        let pb = pasteboard
        let rows = DroppedMedia.rows(pb)
        guard rows.isEmpty else {
            let ids = rows.filter { !model.genStage.contains($0) }
            guard !ids.isEmpty else { return false }
            genLog.info("dropped on the stage: \(ids.count)")
            model.sendToGenStage(ids)
            return true
        }
        let intake = DroppedMedia.take(pb)
        AppModel.dropLog.notice("taken on the Gen stage: \(intake.files.count) file(s), makes \(intake.makes)")
        model.takeIntoTray(intake, toStage: true)
        return true
    }
}
