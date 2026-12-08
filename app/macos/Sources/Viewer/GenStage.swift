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
            } else if model.genOffersCompare {
                // Two pictures alone: the compare offered where the one
                // picture's tools would be -- the title bar's Compare.
                TitleBarButton(symbol: "square.split.2x1",
                               title: "Compare",
                               help: "Compare the two pictures on the stage",
                               labeled: true) {
                    model.toggleGenCompare()
                }
                .titleBarCapsule()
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
                            GenTransport(model: model,
                                         playback: model.genPlayback,
                                         compact: model.genCropShown != nil
                                             || model.genTrimShown != nil)
                        }
                        if let c = model.genCropShown {
                            GenCropTools(model: model, crop: c)
                                .transition(.opacity)
                        } else if let t = model.genTrimShown {
                            GenTrimTools(model: model, trim: t)
                                .transition(.opacity)
                        } else if let a = model.genToolAsset {
                            GenAssetTools(model: model, asset: a)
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

/// The tools of the one picture or clip on the stage, in the row under
/// it: a clip's Grab Frame and Interpolate, either's Super Resolution.
/// What they make goes to the Scratch Tray (DESIGN §10a Gen).
private struct GenAssetTools: View {
    @Bindable var model: AppModel
    let asset: AssetDTO

    /// The box on clips and something to offer: Continue (GenContinue).
    private var continues: Bool {
        model.genContinuable?.id == asset.id
            && !model.genContinueOptions.isEmpty
    }

    var body: some View {
        if asset.isComposition {
            // A timeline (a continuation's): carried on again, no more --
            // the tools of a file are not its.
            if continues { GenContinueButton(model: model) }
        } else {
            tools
        }
    }

    private var tools: some View {
        HStack(spacing: 10) {
            if model.genCanTrim, asset.kind == "audio" {
                trimButton
            }
            if model.genCanCrop {
                TitleBarButton(symbol: "crop", title: "Crop",
                               help: "Drag a rectangle on it: what it holds, a new picture or clip into the Scratch Tray and onto the stage",
                               labeled: true) {
                    model.beginGenCrop()
                }
                .titleBarCapsule()
            }
            if asset.kind == "video" {
                if model.genCanTrim { trimButton }
                TitleBarButton(symbol: "camera.viewfinder",
                               title: "Grab Frame",
                               help: "The frame where the clock is, as a picture in the Scratch Tray",
                               labeled: true) {
                    model.genGrabFrame()
                }
                .titleBarCapsule()
                TitleBarButton(symbol: "film.stack",
                               title: "Interpolate",
                               help: model.genCanInterpolate
                                   ? "The clip at twice its frame rate, its frames between made by RIFE, into the Scratch Tray"
                                   : "Interpolate: download a RIFE in Settings › Temporal Resampling",
                               labeled: true) {
                    model.genInterpolate()
                }
                .disabled(!model.genCanInterpolate)
                .titleBarCapsule()
            }
            if asset.kind == "audio" {
                // A clip made to it: MiniMax H3 FL2VA's audio guide.
                if model.activeModality == .video {
                    TitleBarButton(symbol: "waveform.and.mic",
                                   title: "Use as Audio",
                                   help: "The sound the clip is made to — its picture follows it, lips with a voice — kept as its sound: MiniMax H3 FL2VA",
                                   labeled: true) {
                        model.genUseAsAudio()
                    }
                    .titleBarCapsule()
                }
                separate("separate", symbol: "person.wave.2",
                         title: "Vocals and Accompaniment",
                         help: "Its voice and its accompaniment, each a sound into the Scratch Tray",
                         missing: "Separating: download a BS-RoFormer in Settings › Capabilities › Stem Separation")
                separate("separate-lead", symbol: "music.mic",
                         title: "Lead and Backing Vocals",
                         help: "A voice's lead and its backing, each a sound into the Scratch Tray — best on vocals already separated",
                         missing: "Lead and backing: download BS-RoFormer Karaoke in Settings › Capabilities › Stem Separation")
            } else {
            if asset.kind == "image" {
                intoPrompt
            }
            if continues {
                GenContinueButton(model: model)
            }
            TitleBarButton(symbol: "arrow.up.left.and.arrow.down.right",
                           title: "Super Resolution",
                           help: "Restore it larger, into the Scratch Tray",
                           on: model.genResolveOpen, labeled: true) {
                model.genResolveOpen.toggle()
            }
            .titleBarCapsule()
            .popover(isPresented: $model.genResolveOpen, arrowEdge: .top) {
                SuperResolutionPanel(model: model, asset: asset) {
                    model.genResolveOpen = false
                }
            }
            }
        }
        .fixedSize()
    }

    private var trimButton: some View {
        TitleBarButton(symbol: "timeline.selection", title: "Trim",
                       help: "Mark where it begins and ends: what lies between, a new one into the Scratch Tray and onto the stage",
                       labeled: true) {
            model.beginGenTrim()
        }
        .titleBarCapsule()
    }

    /// The picture into the prompt's row, as the box below makes use of
    /// it: an image prompt's picture to EDIT or a reference; a clip's
    /// first or last frame, or a reference (DESIGN §10a Gen).
    @ViewBuilder private var intoPrompt: some View {
        switch model.activeModality {
        case .image:
            TitleBarButton(symbol: "pencil", title: "Edit Image",
                           help: "The picture the prompt edits — in place of the one it edited",
                           labeled: true) {
                model.genEditImage()
            }
            .titleBarCapsule()
            useAsReference
        case .video:
            TitleBarButton(symbol: "backward.end", title: "Use as the Beginning",
                           help: "The picture the clip opens on — MiniMax H3 FL2VA",
                           labeled: true) {
                model.genUseAsKeyframe(.first)
            }
            .titleBarCapsule()
            TitleBarButton(symbol: "forward.end", title: "Use as the End",
                           help: "The picture the clip ends on — MiniMax H3 FL2VA",
                           labeled: true) {
                model.genUseAsKeyframe(.last)
            }
            .titleBarCapsule()
            useAsReference
        default:
            EmptyView()
        }
    }

    private var useAsReference: some View {
        TitleBarButton(symbol: "plus.rectangle.on.rectangle",
                       title: "Use as Reference",
                       help: model.activeModality != .video
                           ? "At the end of the prompt's row, a reference the picture draws on"
                           : model.catalog.first { $0.id == model.modelChoice }?
                               .referencesBeside == true
                           ? "At the end of the prompt's row, a reference the clip draws on beside its first and last frames — MiniMax H3 FL2VA"
                           : "At the end of the prompt's row, a reference the clip draws on — MiniMax H3 Ref2VA",
                       labeled: true) {
            model.genUseAsReference()
        }
        .titleBarCapsule()
    }

    private func separate(_ op: String, symbol: String,
                          title: LocalizedStringKey,
                          help: LocalizedStringKey,
                          missing: LocalizedStringKey) -> some View {
        let ready = model.genCanSeparate(op)
        return TitleBarButton(symbol: symbol, title: title,
                              help: ready ? help : missing,
                              labeled: true) {
            model.genSeparate(op)
        }
        .disabled(!ready)
        .titleBarCapsule()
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
                    .textFieldStyle(.roundedBorder)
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

    var body: some View {
        // Two clips or more play muted: the sound shown off.
        let allClips = playback.clipsMuted
            && playback.clips.count == playback.players.count
        HStack(spacing: 10) {
            if !compact {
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
                compact: compact,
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
