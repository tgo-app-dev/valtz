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
        let aspect = items.map(aspect(of:)).reduce(0, +) / Double(max(1, n))
        var best = (cols: 1, side: CGFloat(0))
        for c in 1...max(1, n) {
            let rows = Int((Double(n) / Double(c)).rounded(.up))
            let w = (size.width - Self.gap * CGFloat(c - 1)) / CGFloat(c)
            let h = (size.height - Self.gap * CGFloat(rows - 1))
                / CGFloat(rows)
            let side = min(w, h * aspect)
            if side > best.side { best = (c, side) }
        }
        let cols = best.cols
        let rows = Int((Double(n) / Double(cols)).rounded(.up))
        // Each cell the size the items come out at -- packed together,
        // the gap between them, the grid centred in the room.
        let w = max(1, best.side)
        let h = max(1, best.side / CGFloat(aspect))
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

    var body: some View {
        ZStack {
            content
        }
        .aspectRatio(aspect, contentMode: .fit)
        // Its edge dragged: into the prompt box, a reference (as the
        // editor's stage's edge).
        .overlay {
            if !making, !cropping {
                GenEdgeBand(model: model, asset: asset)
            }
        }
        .overlay(alignment: .bottomLeading) {
            // Being made, its progress lies there instead.
            if !making, !cropping {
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
    case trim, crop, grabFrame, interpolate, useAsAudio, separate,
         separateLead, editImage, beginning, end, reference, continueClip,
         guideExtraction, superResolution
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
            t += [.grabFrame, .interpolate]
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
        return t + [.guideExtraction, .superResolution]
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
        }
    }

    /// Its words, as the row shows them.
    private func title(_ t: GenTool) -> String {
        switch t {
        case .trim: String(localized: "Trim")
        case .crop: String(localized: "Crop")
        case .grabFrame: String(localized: "Grab Frame")
        case .interpolate: String(localized: "Interpolate")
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
        }
    }

    @ViewBuilder private func button(_ t: GenTool) -> some View {
        switch t {
        case .continueClip:
            GenContinueButton(model: model)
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
                        || t == .guideExtraction {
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
    @State private var confidence = 0.3
    // Edges' (Canny, OpenCV's scale: ControlNet's annotator's 100 / 200).
    @State private var lowThreshold = 100.0
    @State private var highThreshold = 200.0
    @State private var sobel5 = false
    @State private var l2 = false
    @State private var luma = false
    @State private var invert = false

    private var clip: Bool { asset.kind == "video" }
    private var kind: GuideKind { model.genGuideKind }

    var body: some View {
        let models = model.genGuideModels(kind)
        VStack(alignment: .leading, spacing: 14) {
            Text("Guide Extraction")
                .font(.headline)
            Picker("Guide", selection: $model.genGuideKind) {
                ForEach(GuideKind.allCases) { k in
                    Text(verbatim: k.title).tag(k)
                }
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            if kind == .edges {
                if model.genGuideRuns(.edges) {
                    Text("Canny, as ControlNet's annotator draws edges: no model to download.")
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                    settings
                } else {
                    Text("This engine has no edge detector: update Valtz for a newer vpipe.")
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
            } else if models.isEmpty {
                Text(kind == .depth
                     ? "No depth model here: download Depth Pro 2 in Settings › Capabilities › Depth Estimation."
                     : "No pose model here: download Sapiens or RTMW, and the YOLOX person detector beside it, in Settings › Capabilities › Pose Estimation.")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            } else {
                Picker("Model", selection: Binding(
                    get: { chosen[kind] ?? models.first?.model ?? "" },
                    set: { chosen[kind] = $0 })) {
                    ForEach(models, id: \.model) { m in
                        Text(verbatim: m.name).tag(m.model)
                    }
                }
                .pickerStyle(.menu)
                settings
            }
            HStack {
                Spacer()
                Button {
                    model.genExtractGuide(kind, model: modelId(models),
                                          options: options)
                    done()
                } label: {
                    Text("Extract").padding(.horizontal, 8)
                }
                .buttonStyle(.borderedProminent)
                .buttonBorderShape(.capsule)
                .keyboardShortcut(.defaultAction)
                .disabled((kind != .edges && models.isEmpty)
                          || !model.genGuideRuns(kind))
            }
        }
        .padding(16)
        .frame(width: 360)
        .onAppear {
            shortSide = clip ? 768 : 0
        }
    }

    private func modelId(_ models: [ModelOption]) -> String {
        kind == .edges ? "" : chosen[kind] ?? models.first?.model ?? ""
    }

    /// The chosen model's family: RTMW's flip test is cheap, Sapiens'
    /// doubles a clip's work.
    private var rtmw: Bool {
        modelId(model.genGuideModels(.pose)).hasPrefix("rtmw")
    }

    private var flips: Bool { flipTest ?? (rtmw || !clip) }

    private func threshold(_ title: LocalizedStringKey,
                           _ v: Binding<Double>) -> some View {
        HStack(spacing: 10) {
            Text(title)
                .frame(width: 40, alignment: .leading)
            // No step: a step of 5 draws a hundred ticks under it.
            Slider(value: Binding(get: { v.wrappedValue },
                                  set: { v.wrappedValue = ($0 / 5).rounded() * 5 }),
                   in: 0...500)
                .frame(width: 200)
            Text(verbatim: String(Int(v.wrappedValue)))
                .font(.caption.monospacedDigit())
                .foregroundStyle(.secondary)
                .frame(width: 32, alignment: .trailing)
        }
    }

    @ViewBuilder private var settings: some View {
        Picker("Read at", selection: $shortSide) {
            Text("Its Own Size").tag(0)
            Text(verbatim: "512").tag(512)
            Text(verbatim: "768").tag(768)
            Text(verbatim: "1080").tag(1080)
        }
        .pickerStyle(.menu)
        .help("Its short side at most, in pixels: a clip it is to guide is fitted to its frame anyway, and smaller is faster")
        if kind == .edges {
            threshold("Low", $lowThreshold)
                .help("A gradient past this is an edge where it joins a strong one: lower finds more texture")
            threshold("High", $highThreshold)
                .help("A gradient past this is a strong edge: ControlNet's examples use 100 and 200")
            Picker("Sobel", selection: $sobel5) {
                Text(verbatim: "3 × 3").tag(false)
                Text(verbatim: "5 × 5").tag(true)
            }
            .pickerStyle(.segmented)
            .help("The derivative's size: 5 × 5 gives gradients four to eight times larger, so it wants higher thresholds")
            Picker("Read", selection: $luma) {
                Text("Every Colour").tag(false)
                Text("Brightness").tag(true)
            }
            .pickerStyle(.segmented)
            .help("Every colour: each pixel's strongest channel, as cv2.Canny reads a colour picture. Brightness alone loses edges between colours of one brightness")
            HStack(spacing: 12) {
                Toggle("L2 Magnitude", isOn: $l2)
                    .help("The gradient's length, √(dx² + dy²), in place of |dx| + |dy|")
                Toggle("Black on White", isOn: $invert)
                    .help("Black edges on white: a ControlNet reads white on black")
            }
            .toggleStyle(.checkbox)
        } else if kind == .depth {
            Picker("Look", selection: $gray) {
                Text("Grey (for ControlNet)").tag(true)
                Text("Colour").tag(false)
            }
            .pickerStyle(.segmented)
            .help("Grey, near light and far dark, is what a depth ControlNet reads; colour is to look at")
            if clip {
                Picker("Frames", selection: $buffered) {
                    Text("Steadier").tag(true)
                    Text("As They Come").tag(false)
                }
                .pickerStyle(.segmented)
                .help("Steadier: each frame sees the frames after it too, in overlapping windows. As They Come: from the frames before alone")
                Stepper(value: $window, in: 4...64, step: 4) {
                    Text("Window: \(String(window)) frames")
                }
                .help("Frames read together: more is steadier and holds more memory")
            }
        } else {
            Picker("Style", selection: $openpose) {
                Text("OpenPose").tag(true)
                Text("Model's Skeleton").tag(false)
            }
            .pickerStyle(.segmented)
            .help("OpenPose is drawn as DWPose draws it: what pose ControlNets were trained on")
            if openpose {
                HStack(spacing: 12) {
                    Toggle("Body", isOn: $body_)
                    Toggle("Hands", isOn: $hands)
                    Toggle("Face", isOn: $face)
                    Toggle("Feet", isOn: $feet)
                }
                .toggleStyle(.checkbox)
            }
            Picker("Drawn on", selection: $overPicture) {
                Text("Black").tag(false)
                Text("The Picture").tag(true)
            }
            .pickerStyle(.segmented)
            HStack(spacing: 10) {
                Text("Find people at")
                Slider(value: $confidence, in: 0.1...0.9, step: 0.05)
                    .frame(width: 140)
                Text(verbatim: String(format: "%.2f", confidence))
                    .font(.caption.monospacedDigit())
                    .foregroundStyle(.secondary)
            }
            .help("The person detector's confidence: lower finds more people, and more that are not")
            Toggle("Flip Test", isOn: Binding(
                get: { flips },
                set: { flipTest = $0 }))
                .help(rtmw ? "Each person also read mirrored and the two averaged: steadier, and cheap with RTMW"
                           : "Each person also read mirrored and the two averaged: steadier, twice the work with Sapiens")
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
                        form(l)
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

    private func form(_ l: Int) -> some View {
        // Two clips or more play muted: the sound shown off.
        let allClips = playback.clipsMuted
            && playback.clips.count == playback.players.count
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
                muted: playback.muted || allClips,
                sound: model.genFrameRate.isMilliseconds, events: false,
                compact: l == 1, minimal: l == 2,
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
