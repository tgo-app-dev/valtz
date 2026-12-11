import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

/// What the window shows, picked in the ☰ column: the editor (the prompt,
/// its cards and the stage -- or the stage alone, VIEW ONLY: AppModel
/// .viewOnly), the ATLAS -- the project as a graph of what each asset is
/// made from (Views/AtlasView) -- or the log of what the engine reports.
enum AppScreen: String, CaseIterable, Identifiable, Sendable {
    case editor, atlas, agent, trainer, log
    var id: String { rawValue }
    /// The project's screens, at the navigation bar's top; the trainer
    /// and the log -- which are not the project's -- at its foot, above
    /// Settings. The AGENT's (AppModel.agentTabOffered): its chat alone,
    /// the page its own (AgentScreen).
    var ofTheProject: Bool {
        self == .editor || self == .atlas || self == .agent
    }

    /// Its tab's word in the navigation bar (NavBar): a verb a screen --
    /// Edit, Atlas, Train, Log -- View Only's "View" beside them.
    var tabLabel: String {
        switch self {
        case .editor: String(localized: "Edit")
        case .atlas: String(localized: "Atlas")
        // Its own word here (助手): the target's "Agent" is 智能体.
        case .agent: String(localized: "nav.agent", defaultValue: "Agent")
        case .trainer: String(localized: "Train")
        case .log: String(localized: "Log")
        }
    }

    var label: String {
        switch self {
        case .editor: String(localized: "Editor")
        case .atlas: String(localized: "Atlas")
        case .agent: String(localized: "Agent")
        case .trainer: String(localized: "LoRA Trainer")
        case .log: String(localized: "Log")
        }
    }

    var symbol: String {
        switch self {
        case .editor: "square.and.pencil"
        case .atlas: "point.3.connected.trianglepath.dotted"
        case .agent: "wand.and.stars"
        case .trainer: "dumbbell"
        case .log: "text.alignleft"
        }
    }
}

/// What the title bar's search looks through (its magnifier's menu):
/// the editor's settings, the layers' names, the assets' names.
enum SearchTarget: String, CaseIterable, Identifiable, Sendable {
    /// `atlas`: the Atlas's nodes -- its screen's only target.
    case ui, layers, assets, atlas
    var id: String { rawValue }
    var label: String {
        switch self {
        case .ui: String(localized: "Settings and Controls")
        case .layers: String(localized: "Layer Names")
        case .assets: String(localized: "Asset Names")
        case .atlas: String(localized: "Atlas Nodes")
        }
    }
    /// The field's grey words while it is empty.
    var prompt: String {
        switch self {
        case .ui: String(localized: "Search")
        case .layers: String(localized: "Search Layers")
        case .assets: String(localized: "Search Assets")
        case .atlas: String(localized: "Search the Atlas")
        }
    }
}

/// How the search lights a row: not found, found, the current match.
enum SearchLevel: Sendable { case none, hit, current }

/// Compare modes, after vpipe's compare-image view: A, B, side by side,
/// stacked, vertical and horizontal wipe -- plus difference.
enum CompareMode: String, CaseIterable, Identifiable, Sendable {
    case a, b, sideBySide, stacked, wipe, wipeHorizontal, difference
    var id: String { rawValue }

    var label: String {
        switch self {
        case .a: "A"
        case .b: "B"
        case .sideBySide: "A | B"
        case .stacked: "A / B"
        case .wipe: String(localized: "Wipe")
        case .wipeHorizontal: String(localized: "Wipe")
        case .difference: String(localized: "Difference")
        }
    }

    var symbol: String {
        switch self {
        case .a: "a.square"
        case .b: "b.square"
        case .sideBySide: "rectangle.split.2x1"
        case .stacked: "rectangle.split.1x2"
        case .wipe: "square.split.2x1"
        case .wipeHorizontal: "square.split.1x2"
        case .difference: "minus.square"
        }
    }

    var help: String {
        switch self {
        case .a: String(localized: "Show A")
        case .b: String(localized: "Show B")
        case .sideBySide: String(localized: "Side by side")
        case .stacked: String(localized: "Stacked")
        case .wipe: String(localized: "Vertical wipe")
        case .wipeHorizontal: String(localized: "Horizontal wipe")
        case .difference: String(localized: "Difference |A − B|")
        }
    }

    /// Every mode but A needs a second image.
    var needsB: Bool { self != .a }
}

/// How an image lies on a viewer's CANVAS -- the pixel grid of the image
/// it is compared with. Most images are the canvas (`.identity`). An
/// edit's original is not: the engine filled the result's frame with it
/// and centre-cropped the rest (graph-builder.cc's base fit, vpipe
/// image-resample `fit: crop`). To line up with the result, the original
/// is shown cropped to that frame and scaled by the ratio the engine
/// resampled it with -- at its own pixels, all of them kept: the viewer
/// scales, it never resamples.
struct CanvasFit: Equatable, Sendable {
    /// Canvas pixels per image pixel.
    var scale: CGFloat = 1
    /// Where the image's top-left corner lies, in canvas pixels (a crop
    /// that starts part-way into a pixel starts a little before 0).
    var origin: CGPoint = .zero

    static let identity = CanvasFit()

    /// `original` placed as the engine fitted it onto a canvas of
    /// `canvas` pixels: scaled to fill it, centre-cropped. The crop is
    /// to whole pixels; `origin` keeps the fraction, so the two line up
    /// exactly.
    static func centreCrop(_ original: CGImage, onto canvas: CGSize)
        -> (image: CGImage, fit: CanvasFit) {
        let iw = CGFloat(original.width), ih = CGFloat(original.height)
        guard iw > 0, ih > 0, canvas.width > 0, canvas.height > 0 else {
            return (original, .identity)
        }
        let s = max(canvas.width / iw, canvas.height / ih)
        // The frame, in the original's pixels (vpipe's crop geometry).
        let x0 = (iw - canvas.width / s) / 2
        let y0 = (ih - canvas.height / s) / 2
        let eps: CGFloat = 1e-4
        let ix0 = max(0, (x0 + eps).rounded(.down))
        let iy0 = max(0, (y0 + eps).rounded(.down))
        let ix1 = min(iw, (iw - x0 - eps).rounded(.up))
        let iy1 = min(ih, (ih - y0 - eps).rounded(.up))
        let rect = CGRect(x: ix0, y: iy0, width: ix1 - ix0, height: iy1 - iy0)
        let fit = CanvasFit(scale: s,
                            origin: CGPoint(x: (ix0 - x0) * s,
                                            y: (iy0 - y0) * s))
        guard rect.size != CGSize(width: iw, height: ih) else {
            return (original, fit)
        }
        return (original.cropping(to: rect) ?? original, fit)
    }
}

/// One side of the stage's compare.
enum StageSlot: Sendable {
    case a, b
    var other: StageSlot { self == .a ? .b : .a }
}

/// What a viewer shows: image A and optionally image B to compare with.
///
/// Each image has its CanvasFit; a new image starts as the canvas
/// (`.identity`), so code that sets an image without a fit never
/// inherits the last one's.
struct ViewerState {
    var a: CGImage? {
        didSet {
            if a !== oldValue { aFit = .identity; aCompared = nil; aSurface = nil }
        }
    }
    /// A's pixels as a GPU surface, when they were drawn into one
    /// (GPUPicture): what the canvas shows, with no copy.
    var aSurface: IOSurface?
    var aFit = CanvasFit.identity
    var aLabel = ""
    /// What A shows, put there to compare (inspector › Assets): an
    /// asset's id, or the history entry of a base as the model got it.
    var aCompared: String?
    var b: CGImage? {
        didSet {
            if b !== oldValue { bFit = .identity; bCompared = nil; bSurface = nil }
        }
    }
    var bSurface: IOSurface?
    var bFit = CanvasFit.identity
    var bLabel = ""
    var bCompared: String?
    /// A clip on show instead of a still: a finished video (its file; `a`
    /// is then its poster frame, for the layout and a drag), or a video's
    /// live preview, looped as each step arrives.
    var video: URL?
    var clip: PreviewClip?
    var mode: CompareMode = .a
    /// The wipe's divider is drawn. Hidden, it still moves: the pointer
    /// over where it is still turns into the resize cursor.
    var wipeLine = true
    /// Bumped to ask the canvas to fit / show 1:1 / zoom a step / stop
    /// fitting.
    var fitRequest = 0
    var actualSizeRequest = 0
    var zoomInRequest = 0
    var zoomOutRequest = 0
    var unfitRequest = 0
    /// The requests together, as a clip's player takes them.
    var zoomRequests: ZoomRequests {
        ZoomRequests(fit: fitRequest, actual: actualSizeRequest,
                     zoomIn: zoomInRequest, zoomOut: zoomOutRequest,
                     unfit: unfitRequest)
    }
    /// As the canvas reports it: device pixels per image pixel (1 is
    /// 1:1; nil with no image), and whether it is fitting -- fitted again
    /// whenever the view or the image changes -- and what its zoom lays
    /// out, in points: the stage's card grows to it (StageGrowth).
    private(set) var zoom: CGFloat?
    private(set) var fitting = true
    private(set) var content: CGSize?

    mutating func setViewport(_ v: CompareCanvas.Viewport) {
        if zoom != v.zoom { zoom = v.zoom }
        if fitting != v.fitting { fitting = v.fitting }
        if content != v.content { content = v.content }
    }

    /// The stage's card in `growth`: fitted while fitting, else as large
    /// as what the zoom lays out, from the fit to the room.
    func card(in growth: StageGrowth) -> CGSize {
        growth.card(fitting ? nil : content)
    }

    /// It shows a clip -- played, not compared (a finished one zooms:
    /// ClipZoomView).
    var showsMotion: Bool { video != nil || clip != nil }

    /// Showing actual pixels (to within rounding of the percentage).
    var isActualSize: Bool {
        zoom.map { abs($0 - 1) < 0.005 } ?? false
    }

    var zoomText: String {
        zoom.map { "\(Int(($0 * 100).rounded()))%" } ?? ""
    }

    /// A and B change places, each with its fit and label.
    mutating func swapAB() {
        let (oa, ob, fa, fb, la, lb) = (a, b, aFit, bFit, aLabel, bLabel)
        let (ha, hb) = (aCompared, bCompared)
        let (sa, sb) = (aSurface, bSurface)
        a = ob
        b = oa
        aFit = fb
        bFit = fa
        aLabel = lb
        bLabel = la
        aCompared = hb
        bCompared = ha
        aSurface = sb
        bSurface = sa
    }

    /// Width / height of what the canvas lays out (two images side by
    /// side are twice as wide).
    var layoutAspect: CGFloat {
        guard let a, a.height > 0 else { return 1 }
        let r = CGFloat(a.width) / CGFloat(a.height)
        guard b != nil, !showsMotion else { return r }
        switch mode {
        case .sideBySide: return r * 2
        case .stacked: return r / 2
        default: return r
        }
    }
}

/// Favor: a preset of steps and adapters, or -- Custom -- the model
/// family's options at values of one's own (core models/tuning.h).
enum Preference: String, CaseIterable, Identifiable, Sendable {
    case speed, balanced, quality, custom
    var id: String { rawValue }
    /// Short, to keep the Favor row narrow: its hint says what it does.
    var label: String {
        switch self {
        case .speed: String(localized: "Fast", comment: "Favor: fewer steps")
        case .balanced: String(localized: "Med",
                               comment: "Favor: the model's default steps")
        case .quality: String(localized: "Fine", comment: "Favor: more steps")
        case .custom: String(localized: "Tune",
                             comment: "Favor: one's own settings")
        }
    }
    /// The longer names it went by, still found by the settings search.
    var searchName: String {
        switch self {
        case .speed: String(localized: "Speed")
        case .balanced: String(localized: "Balanced")
        case .quality: String(localized: "Quality")
        case .custom: String(localized: "Custom")
        }
    }
    /// What it does to the step count.
    var hint: String {
        switch self {
        case .speed: String(localized: "Half the steps")
        case .balanced: String(localized: "Model default")
        case .quality: String(localized: "1.5× the steps")
        case .custom: String(localized: "Your own settings")
        }
    }
    static let presets: [Preference] = [.speed, .balanced, .quality]
}

/// The inspector's sections (its navigation row, or its stacked panels).
/// The inspector's sections. Its LAYERS section is retired: the timeline
/// -- in the prompt's place, any composition's -- has all it had.
enum InspectorTab: String, CaseIterable, Identifiable, Sendable {
    case info, assets
    var id: String { rawValue }

    var label: LocalizedStringKey {
        switch self {
        case .info: "Information"
        case .assets: "Assets"
        }
    }

    var symbol: String {
        switch self {
        case .info: "info.circle"
        case .assets: "photo.stack"
        }
    }
}

/// The title bar's zoom group.
enum ZoomStep: Sendable {
    case zoomOut, actualSize, fit, zoomIn
}

/// What a generation makes: a picture, a clip or a sound -- a song (the
/// tab over the prompt). Its raw value is the core's modality name.
/// PROCEDURAL is the fourth: the prompt is what to draw, and a model
/// writes a PROGRAM -- JavaScript run in a sandboxed page -- that draws
/// it as a picture or a clip (DESIGN §4t). The AGENT is the fifth: the
/// prompt is a request the agent works on the document with the
/// editor's tools (DESIGN §9b). Both are agent sessions: their card,
/// their chat, their tabs -- each target its own.
enum Modality: String, CaseIterable, Identifiable, Sendable {
    case video, image, audio, procedural, agent
    var id: String { rawValue }

    var label: String {
        switch self {
        case .image: String(localized: "Image")
        case .video: String(localized: "Video")
        case .audio: String(localized: "Audio")
        case .procedural: String(localized: "Procedural")
        case .agent: String(localized: "Agent")
        }
    }

    /// Its glyph on the tab.
    var symbol: String {
        switch self {
        case .image: "photo"
        case .video: "video"
        case .audio: "waveform"
        case .procedural: "curlybraces"
        case .agent: "wand.and.stars"
        }
    }

    /// Its prompt box's key, ⌘ and its place on the tab (View › Video
    /// Prompt, ...; the Agent's ⇧⌘P too).
    var key: KeyEquivalent {
        switch self {
        case .video: "1"
        case .image: "2"
        case .audio: "3"
        case .procedural: "4"
        case .agent: "5"
        }
    }

    var shortcut: String { "⌘" + String(key.character) }

    /// A session of a model with tools, not a generation: the Agent, and
    /// Procedural's program writer.
    var isAgentic: Bool { self == .agent || self == .procedural }
}

/// What a song plans before it is sung (YuE2's `cot`): a score of its
/// melody and chords, of its melody only, or none.
enum SongPlan: String, CaseIterable, Identifiable, Sendable {
    case full, melody, off
    var id: String { rawValue }

    var label: String {
        switch self {
        case .full: String(localized: "Full")
        case .melody: String(localized: "Melody")
        case .off: String(localized: "None")
        }
    }

    /// What it does (the segment's tooltip).
    var hint: String {
        switch self {
        case .full: String(localized: "Plan a score of melody and chords first, then sing and play to it")
        case .melody: String(localized: "Plan the melody only, then arrange around it")
        case .off: String(localized: "No score: straight to the song")
        }
    }
}

/// The output's shape: square, or which way its long side runs. With a
/// custom size it is not chosen but read off the size (an indicator).
enum Orientation: String, CaseIterable, Identifiable, Sendable {
    /// In the Aspect Ratio row's order: wide, square, tall.
    case landscape, square, portrait
    var id: String { rawValue }
    var label: String {
        switch self {
        case .square: String(localized: "Square")
        case .portrait: String(localized: "Portrait")
        case .landscape: String(localized: "Landscape")
        }
    }
    /// Its glyph on the Aspect Ratio row (the label is its tooltip and
    /// what VoiceOver reads): a 16:9 frame, a square, a 9:16 one -- the
    /// two told apart at a glance, as SF Symbols' rectangles are not.
    @MainActor var glyph: NSImage {
        let (w, h): (CGFloat, CGFloat) = switch self {
        case .landscape: (16, 9)
        case .square: (11, 11)
        case .portrait: (9, 16)
        }
        let side: CGFloat = 17
        let img = NSImage(size: NSSize(width: side, height: side),
                          flipped: false) { _ in
            let r = NSRect(x: (side - w) / 2, y: (side - h) / 2,
                           width: w, height: h).insetBy(dx: 0.75, dy: 0.75)
            let p = NSBezierPath(roundedRect: r, xRadius: 1.5, yRadius: 1.5)
            p.lineWidth = 1.5
            NSColor.black.setStroke()
            p.stroke()
            return true
        }
        img.isTemplate = true
        img.accessibilityDescription = label
        return img
    }

    init(width: Int, height: Int) {
        self = width == height ? .square
            : width > height ? .landscape : .portrait
    }
}

/// How much longer the long side is, for a portrait or landscape output.
enum AspectRatio: String, CaseIterable, Identifiable, Sendable {
    case fourThree = "4:3", threeTwo = "3:2", wide = "16:9"
    var id: String { rawValue }
    /// Long side / short side.
    var ratio: Double {
        let p = rawValue.split(separator: ":").compactMap { Double($0) }
        return p.count == 2 ? p[0] / p[1] : 1
    }
    /// As the picture is shaped: "3:2" landscape, "2:3" portrait.
    func label(_ o: Orientation) -> String {
        guard o == .portrait else { return rawValue }
        return rawValue.split(separator: ":").reversed().joined(separator: ":")
    }
}

/// A size typed by hand (or taken from the base), in pixels.
struct PixelSize: Equatable, Sendable {
    var width: Int
    var height: Int

    /// Edges a size is held to -- a base taken, a shape kept. A size
    /// TYPED may go past it to the longest side its model makes (catalog
    /// `max_edge`: MiniMax-H3-Image's 8192).
    static let edges = 256...4096

    /// "1200x800", "1200 × 800" or "1200*800", each side held to
    /// `edges`, or up to `maxEdge` where that is longer.
    init?(parsing text: String, maxEdge: Int = 0) {
        let parts = text.split { "xX×*".contains($0) }
            .map { $0.trimmingCharacters(in: .whitespaces) }
        guard parts.count == 2, let w = Int(parts[0]), let h = Int(parts[1]),
              w > 0, h > 0 else { return nil }
        let r = Self.edges.lowerBound...max(Self.edges.upperBound, maxEdge)
        self.init(width: w.clamped(to: r), height: h.clamped(to: r))
    }

    init(width: Int, height: Int) {
        self.width = width
        self.height = height
    }
}

extension Comparable {
    func clamped(to r: ClosedRange<Self>) -> Self {
        min(max(self, r.lowerBound), r.upperBound)
    }
}

enum SizeClass: Int, CaseIterable, Identifiable, Sendable {
    case draft = 512, standard = 1024, large = 2048
    /// 4K: 4096 pixels on the LONG side (4096 x 4096 square, 4096 x 2304
    /// at 16:9) -- offered only for a model that makes them (catalog
    /// `max_edge`: FLUX.3 Image Klein, MiniMax-H3-Image), for pictures. A clip's is 2K:
    /// 2560 on the long side (2560 x 1440 at 16:9), offered where the clip
    /// model's refiner is here (DESIGN §4q: drafted at 768, regenerated).
    case ultra = 4096
    var id: Int { rawValue }
    /// The side of the square of its area, for what is made: a picture is
    /// about rawValue² pixels (Large about 4 MP); a clip about 832 × 480,
    /// 960 × 544 at 16:9 -- the sizes video models are made for, and time
    /// grows with every pixel of every frame -- its Large 768P, 768 on
    /// its SHORT side whatever its shape (`videoShortSide`; this the side
    /// of its area at 16:9).
    func edge(_ m: Modality) -> Int {
        guard m == .video else { return rawValue }
        switch self {
        case .draft: return 632
        case .standard: return 723
        case .large: return 1028
        case .ultra: return 2560   // the long side, as a picture's 4K
        }
    }
    /// A clip's Large: 768 on its short side (768P), what the video
    /// models make in one pass (MiniMax H3; past it, drafted there and
    /// regenerated).
    static let videoShortSide = 768

    func label(_ m: Modality) -> String {
        switch self {
        case .draft: String(localized: "Draft")
        case .standard: String(localized: "Standard")
        case .large: String(localized: "Large")
        case .ultra: m == .video ? String(localized: "2K")
                                 : String(localized: "4K")
        }
    }
    /// A picture's preset, as its segment's tooltip says it.
    var tip: String {
        switch self {
        case .draft: String(localized: "About 512 × 512 pixels: the quickest")
        case .standard: String(localized: "About 1024 × 1024 pixels")
        case .large: String(localized: "About 2048 × 2048 pixels: about 4 megapixels")
        case .ultra: String(localized: "4096 pixels on the long side: up to 16 times Standard's pixels, and many times longer to make")
        }
    }
    /// A clip's preset, as its segment's tooltip says it.
    var videoTip: String {
        switch self {
        case .draft: String(localized: "About 832 × 480 at 16:9: the quickest")
        case .standard: String(localized: "About 960 × 544 at 16:9")
        case .large: String(localized: "768P: 768 pixels on the short side, 1376 × 768 at 16:9")
        case .ultra: String(localized: "2560 pixels on the long side: drafted at 768P and regenerated")
        }
    }
}

/// The output size settings, kept per modality (AppModel.setModality).
struct OutputShape: Sendable {
    var orientation: Orientation
    var aspectRatio: AspectRatio
    var sizeClass: SizeClass
    var customSize: PixelSize?
    var sizeIsBase: Bool

    /// A picture starts square at the Standard size; a clip landscape,
    /// 16:9, at the Draft size (832 × 480).
    static func defaults(for m: Modality) -> OutputShape {
        m == .video
            ? OutputShape(orientation: .landscape, aspectRatio: .wide,
                          sizeClass: .draft, customSize: nil,
                          sizeIsBase: false)
            : OutputShape(orientation: .square, aspectRatio: .threeTwo,
                          sizeClass: .standard, customSize: nil,
                          sizeIsBase: false)
    }
}

/// The simple-mode composer's panels, opened from their tabs under the
/// prompt card.
enum ComposerPanel: Sendable, CaseIterable {
    case adjust     // adjustments: a picture's, or a clip's (keyed)
    case color      // the color mixer: the same look's, keyed with it
    case grade      // the color grade: the same look's, keyed with it
    case crop       // crop and rotation: a picture's, or a clip's (keyed)
    case trim       // a clip's mark-in and mark-out
    case audio      // the selected layer's sound: gain, pitch, equalizer
    case generate   // the generation settings
}

/// A request to the stage's player; a new `token` is a new request.
///   seek    show frame N, exactly, paused
///   play    play at a rate: 1 forward, -1 backward, faster beyond, 0 is
///           pause
///   step    N frames on (or back), paused
struct VideoCommand: Equatable, Sendable {
    enum Kind: Equatable, Sendable {
        case seek(Int)
        /// Frame n, playing on if it played (a mark just set).
        case place(Int)
        /// A scrub let go (StageScrubber): frame n, then on at the rate
        /// the press found -- one command, so the seek is not lost to
        /// the play sent after it.
        case scrubbed(Int, resume: Float)
        case play(Float)
        case step(Int)
        /// Its sound off, or on again.
        case mute(Bool)
        /// Muted or not, then at a rate -- from a moment ahead on the
        /// host's clock, prerolled, the time said back (onCue): a
        /// voice-over's take lined up by it. 0: paused there.
        case cued(Float, muted: Bool)
    }
    var kind: Kind
    var token: Int
}

/// What Save… writes the image or video on screen as: its own file, or
/// an export -- the core's export-media job, through vpipe's
/// Apple-native writers: deeper, or another codec, its colour and EXIF
/// kept. The raw values are the core's format names. The save panel
/// lists PNG and TIFF once each, their depth an option of their own
/// (SaveOptions).
enum ExportChoice: String, CaseIterable, Identifiable, Sendable {
    case original
    case png16, tiff16, exr, png, tiff, jpeg
    /// A picture as a PDF: a still's shapes and words kept as vectors, its
    /// pages one file (the core's media/pdf.h).
    case pdf
    case prores4444, prores422hq, hevc10, h264
    case wav, m4a
    var id: String { rawValue }

    var video: Bool {
        switch self {
        case .prores4444, .prores422hq, .hevc10, .h264: true
        default: false
        }
    }

    /// For a sound: written by the core to the sample, its trim cut.
    var sound: Bool { self == .wav || self == .m4a }

    /// What it writes: "image", "video" or "audio" (an asset's kind).
    var kind: String { sound ? "audio" : video ? "video" : "image" }

    /// The file's extension; the original keeps its own.
    var ext: String? {
        switch self {
        case .original: nil
        case .png16, .png: "png"
        case .tiff16, .tiff: "tif"
        case .exr: "exr"
        case .jpeg: "jpg"
        case .pdf: "pdf"
        case .prores4444, .prores422hq, .hevc10: "mov"
        case .h264: "mp4"
        case .wav: "wav"
        case .m4a: "m4a"
        }
    }

    /// The format, whatever its depth: the 16-bit choices as their
    /// 8-bit ones.
    var format: ExportChoice {
        switch self {
        case .png16: .png
        case .tiff16: .tiff
        default: self
        }
    }

    /// The choice in `format` at a depth: 16 bits per channel or 8. Only
    /// PNG and TIFF have one.
    func deep(_ on: Bool) -> ExportChoice {
        switch format {
        case .png: on ? .png16 : .png
        case .tiff: on ? .tiff16 : .tiff
        default: self
        }
    }

    var hasDepth: Bool { format == .png || format == .tiff }

    func label(originalExt: String) -> String {
        switch self {
        case .original:
            String(localized: "Original (\(originalExt.uppercased()))")
        case .png, .png16: String(localized: "PNG")
        case .tiff, .tiff16: String(localized: "TIFF")
        case .exr: String(localized: "OpenEXR (linear, half float)")
        case .jpeg: String(localized: "JPEG")
        case .pdf: String(localized: "PDF (vectors kept)")
        case .prores4444: String(localized: "ProRes 4444 (keeps alpha)")
        case .prores422hq: String(localized: "ProRes 422 HQ")
        case .hevc10: String(localized: "HEVC")
        case .h264: String(localized: "H.264")
        case .wav: String(localized: "WAV (uncompressed)")
        case .m4a: String(localized: "AAC (.m4a)")
        }
    }
}

/// The assistant's rewrite of the prompt, offered until accepted or
/// dismissed. `aspect` ("3:2") or `follow` ("<image1>"): the shape a
/// model maker's rewriter wrote it for.
struct EnhancedPrompt: Sendable {
    var prompt: String
    var negative: String
    var title: String
    var aspect: String
    var follow: String
    /// The model it was written for (the one Start would run then).
    var model = ""
    /// What the helper read and wrote, how fast (Settings › Agentic
    /// Helper › Show the Helper's Speed shows it under the suggestion).
    var stats: AgentTurnStats?
}

/// B set aside while the compare is off (AppModel.toggleCompare).
struct ParkedSide {
    var image: CGImage
    var fit: CanvasFit
    var label: String
    var surface: IOSurface?
    var compared: String?
    var aLabel: String
}

/// A prompt open in immersive editing (PromptStudio), as a tab: its
/// words as the text view holds them -- mentions (U+FFFC, each of
/// `mentions`) and positional tags in place -- the prompt asset they came
/// from, and the assistant's suggestion for them. The row of media is
/// the session's, shared by every tab: a tag names a place in it, a
/// mention one of its media.
struct PromptTab: Identifiable, Sendable {
    let id = UUID()
    var marked = ""
    var mentions: [UUID] = []
    var assetId: String?
    var enhanced: EnhancedPrompt?
    /// Its name, given by the person before its prompt is in Assets.
    var name: String?
    /// A TEXT ASSET opened from Assets to look at (DESIGN §10c): the asset,
    /// its words as they were, and whether something was made from it --
    /// READ ONLY, then. DO-NOT-APPLY while it is read only or unedited: it
    /// never becomes the prompt box's (AppModel.tabDoNotApply).
    var source: String?
    var sourceWords: String?
    var readOnly = false

    /// Its words alone: mentions, tags and Markdown's markers left out.
    var words: String {
        marked.replacingOccurrences(of: "\u{FFFC}", with: "")
    }
}

/// A file put into the prompt: staged in the row over its text, as a
/// thumbnail, and mentioned in the text where it was dragged.
struct PromptAttachment: Identifiable, Hashable, Sendable {
    let id: UUID
    let url: URL
    let kind: String  // "image" | "video" | "audio" | "refmod" | "file"
    /// A RefMod's (DESIGN §4s): what it is named as in the prompt -- its
    /// first picture's or clip's kind, else "audio" (RefModFile).
    var refmodKind: String?
    /// What a tag of the prompt names it as: its kind, a RefMod's member's.
    var namedAs: String { kind == "refmod" ? (refmodKind ?? "video") : kind }
    /// A reference a clip draws on: a picture, a clip, a sound, a RefMod.
    var isMedia: Bool { ["image", "video", "audio", "refmod"].contains(kind) }
    /// The BASE: the picture being edited -- the result dragged from the
    /// stage, or a picture dropped on the stage. At most one; the other
    /// pictures are REFERENCES, drawn from as they are.
    var isBase = false
    /// The asset it stands for, once known: one put in from the asset
    /// list, or the MODIFIED copy made when it was first changed here --
    /// a file of its own resolves when its import lands.
    var asset: String?
    /// `asset` is this item's own modified copy, made here: changed in
    /// place. Any other asset is copied before it is changed.
    var ownCopy = false
    /// A clip CONTINUED (Ref2VA): its tail is what the new clip carries
    /// on from -- picture and sound -- rather than a reference to draw
    /// on. At most one.
    var continues = false
    /// ...continued FROM THE LATENTS it kept (DESIGN §4e): Ref2VA
    /// carries them beside its pixels, FL2VA is guided through its tail
    /// by them -- Continue's latent options. Off: read as a reference.
    var fromLatents = false
    /// ...through its end with its guide CLEANED (DESIGN §4e): the
    /// guide's frames restored by an image edit, their latents ramped in
    /// -- Continue's Through Its End, Cleaned.
    var cleaned = false
    /// ...THROUGH its end (Continue's Through Its End): on a model whose
    /// guide is asked for (Ref2VA) the request says so; FL2VA, chosen,
    /// always is.
    var through = false
    /// A clip or a sound referenced WHOLE (Ref2VA): not cut to the clip's
    /// length, as every other one is -- its scissors badge off.
    var whole = false
    /// A RefMod given to the video model ALONE (DESIGN §4s), as ComfyUI's
    /// "Apply H3 RefMod" gives one: its latents the DiT's, the prompt
    /// encoder never reading it -- no name for the words, nothing
    /// decoded. Off, it is shown to the prompt encoder too.
    var latentsOnly = false
    /// What the person said this picture is to a clip that opens and ends
    /// on pictures (FL2VA, chosen): the frame it ENDS on, or no keyframe
    /// at all. The one it opens on is the base (`isBase`); nil, as the
    /// row's order gives it (AppModel.keyframes).
    var keyframe: KeyframeMark?
    /// A clip the new one FOLLOWS (FL2VA's ControlNet): an edge map, a
    /// depth map, a pose -- cut to the clip's length by the core. At most
    /// one; the clip is then made from words alone.
    var control = false
    /// What its copy was made from.
    var original: String?
}

/// A picture marked for a clip's keyframes (PromptAttachment.keyframe).
enum KeyframeMark: String, Sendable, Hashable {
    case last, neither
}

/// What a picture of the row is to a clip opening or ending on pictures:
/// as the Start makes it (AppModel.keyframeRole), and as the row's menu
/// sets it (AppModel.setKeyframe).
enum KeyframeRole: String, Sendable, Hashable {
    case first, last
    case neither = "none"
}

struct LogLine: Identifiable {
    let id = UUID()
    let level: String
    let text: String
}

struct JobInfo {
    var title: String
    var purpose: String
    var state: String
    var progress: Double
    /// The model a download fetches.
    var model = ""
    /// What it is doing now, while it runs.
    var phase: JobPhase?
    /// The project it works on ("": none -- a download, a chat).
    var project = ""
    /// When it left the queue: an agent's shot watched only later is
    /// timed from there (AppModel.watchAgentShot).
    var started: Date?

    /// Work on this Mac's models -- a download, a compress, a quantize --
    /// or a job served for a fleet member: in no project, so it runs on
    /// while projects change. Start Over and New Anonymous Project
    /// waited for a download before (2026-10-16).
    var inNoProject: Bool { Self.noProjectPurposes.contains(purpose) }
    static let noProjectPurposes: Set<String> =
        ["download", "compress", "quantize", "fleet", "relocate", "train"]

    var live: Bool { state == "queued" || state == "running" }
}

/// What a running job is doing -- the core's phases (engine.h, kPhase*)
/// -- and how far along it is, counted as finely as vpipe counts it: a
/// denoise per transformer block, a decode per tile, a download per
/// byte. Between counts the core's ESTIMATE moves on at the recent pace,
/// at least once a second, never past the next count: a block of a long
/// clip can take 20 s.
/// A NOTICE (AppModel.flash): what just happened -- done, a warning, an
/// error -- shown for a few seconds over the composer, an error's and a
/// warning's tinted.
struct Notice: Equatable {
    enum Level { case info, warning, error }
    var text: String
    var level: Level = .info
}

struct JobPhase: Equatable {
    var phase: String
    var done = 0
    var total = 0
    var detail = ""
    var label = ""
    var estimate = -1.0   // 0...1; -1 while nothing is counted
    var rate = 0.0        // of the whole per second; 0 unknown
    /// What an uncounted phase has made so far: a song's score in
    /// tokens, the song in seconds; nil for none.
    var made: Double?
    /// Seconds the whole job has left (core controller/job-timing.h):
    /// nil until a count has passed 5%.
    var left: Double?
    /// A model compressed part by part: which pass (from 1), of how many.
    var pass = 0
    var passes = 0
    /// A clip refined in its own denoise (MAGI-2's 1080p refiner): the
    /// steps done of the phase running's own -- the preview's 20, then
    /// the refine's 5 -- and the refine's after the preview; 0 for none.
    var step = 0
    var steps = 0
    var refineSteps = 0

    init(phase: String) { self.phase = phase }

    /// From a job.progress event; nil for one that names no phase (an
    /// import's).
    init?(_ p: [String: Any]) {
        guard let phase = p["phase"] as? String else { return nil }
        self.phase = phase
        done = p["done"] as? Int ?? 0
        total = p["total"] as? Int ?? 0
        detail = p["detail"] as? String ?? ""
        label = p["label"] as? String ?? ""
        estimate = p["estimate"] as? Double ?? -1
        rate = p["rate"] as? Double ?? 0
        left = p["left"] as? Double
        made = p["made"] as? Double
        pass = p["pass"] as? Int ?? 0
        passes = p["passes"] as? Int ?? 0
        step = p["step"] as? Int ?? 0
        steps = p["steps"] as? Int ?? 0
        refineSteps = p["refine_steps"] as? Int ?? 0
    }

    /// The phases in the order a generation runs them.
    static let order = ["prepare", "references", "score", "song", "speech",
                        "transcribe", "summarize", "separate", "clean",
                        "denoise", "enlarge", "regenerate", "decode",
                        "sound", "restore", "interpolate", "extract",
                        "finish"]

    /// A phase's name, as the inspector lists how long each took -- a
    /// song's sound rendered and decoded, a clip's soundtrack.
    static func name(_ phase: String, kind: Modality = .image) -> String {
        switch phase {
        case "prepare": String(localized: "Preparing")
        case "references": String(localized: "Reading the pictures")
        case "score": String(localized: "Planning the score")
        case "song": String(localized: "Writing the song")
        case "speech": String(localized: "Speaking")
        case "transcribe": String(localized: "Transcribing")
        case "summarize": String(localized: "Summarizing")
        case "separate": String(localized: "Separating")
        case "denoise": kind == .audio ? String(localized: "Rendering")
            : String(localized: "Generating")
        case "decode": String(localized: "Decoding")
        case "sound": kind == .audio ? String(localized: "Decoding")
            : String(localized: "Soundtrack")
        case "restore": String(localized: "Restoring detail")
        // A clip's frames made between its frames (DESIGN §4u).
        case "interpolate": String(localized: "Interpolating")
        // A guide extracted -- a depth map, poses (DESIGN §4e Guides).
        case "extract": String(localized: "Extracting")
        // A continuation's guide cleaned before its denoise (DESIGN §4e).
        case "clean": String(localized: "Cleaning the guide")
        // A clip regenerated (DESIGN §4q): its draft's latent enlarged,
        // then refined at the size asked.
        case "enlarge": String(localized: "Enlarging the draft")
        case "regenerate": String(localized: "Regenerating")
        // A family that refines in its own denoise (MAGI-2's 1080p
        // refiner): the refine's share of its count.
        case "refine": String(localized: "Refining")
        case "finish": String(localized: "Finishing")
        case "export": String(localized: "Exporting")
        // A program drawn, a frame at a time (DESIGN §4t).
        case "drawing": String(localized: "Drawing")
        default: phase
        }
    }

    /// How far along (the estimate between counts); nil while nothing is
    /// counted.
    var fraction: Double? {
        if estimate >= 0 { return min(1, estimate) }
        return total > 0 ? min(1, Double(done) / Double(total)) : nil
    }

    /// "47%", "47.3%", "47.35%": as many decimals as it takes to move at
    /// least every five seconds at the pace it is going (up to three: a
    /// percent in 80 minutes). Cut, not rounded, so it never shows the
    /// next figure early.
    var percent: String? {
        guard let f = fraction else { return nil }
        let five = rate * 5   // of the whole, in five seconds
        let digits = rate <= 0 || five >= 0.01 ? 0
            : five >= 0.001 ? 1 : five >= 0.0001 ? 2 : 3
        let scale = pow(10, Double(2 + digits))
        let cut = ((f * scale) + 1e-9).rounded(.down) / scale
        return cut.formatted(.percent.precision(.fractionLength(digits)))
    }

    /// "Generating · 47%", "Preparing…", "Writing the song · 1:12": what
    /// a job that makes `kind` is doing.
    func caption(kind: Modality) -> String {
        let name: String
        switch phase {
        case "prepare": return String(localized: "Preparing…")
        case "finish": return String(localized: "Finishing…")
        case "references": name = String(localized: "Reading the pictures")
        // A song's two passes before its sound: uncounted (the model says
        // when each ends), the song's length growing as it is written.
        case "score": return String(localized: "Planning the score…")
        case "song":
            guard let made else {
                return String(localized: "Writing the song…")
            }
            let t = AppModel.songTime(made)
            return String(localized: "Writing the song · \(t)")
        // Speech: its seconds so far -- counted when a length was asked.
        case "speech":
            if percent == nil {
                guard let made else { return String(localized: "Speaking…") }
                let t = AppModel.songTime(made)
                return String(localized: "Speaking · \(t)")
            }
            name = String(localized: "Speaking")
        case "denoise":
            // A clip refined after its preview: the preview's own steps,
            // and the refine's to come (never the two as one count).
            if refineSteps > 0, steps > 0 {
                let d = String(step), n = String(steps)
                let r = String(refineSteps)
                guard let pct = percent else {
                    return String(localized: "Generating · step \(d) of \(n), then \(r) refine steps")
                }
                return String(localized: "Generating · step \(d) of \(n), then \(r) refine steps · \(pct)")
            }
            name = kind == .audio ? String(localized: "Rendering the sound")
                : String(localized: "Generating")
        case "refine":
            guard steps > 0 else { name = String(localized: "Refining"); break }
            let d = String(step), n = String(steps)
            guard let pct = percent else {
                return String(localized: "Refining · step \(d) of \(n)")
            }
            return String(localized: "Refining · step \(d) of \(n) · \(pct)")
        case "decode":
            name = kind == .video ? String(localized: "Decoding the clip")
                : String(localized: "Decoding the picture")
        case "sound":
            name = kind == .audio ? String(localized: "Decoding the sound")
                : String(localized: "Making the soundtrack")
        case "restore": name = String(localized: "Restoring detail")
        case "interpolate": name = String(localized: "Interpolating frames")
        case "extract": name = String(localized: "Extracting the guide")
        // A continuation's guide cleaned (DESIGN §4e): its frames decoded,
        // then each restored by an image edit -- counted a frame at a time.
        case "clean":
            if total <= 0 {
                return String(localized: "Cleaning the guide…")
            }
            let d = String(done), n = String(total)
            return String(localized: "Cleaning the guide · frame \(d) of \(n)")
        // A clip regenerated (DESIGN §4q): the draft made (denoise), its
        // latent enlarged -- uncounted while the upscaler loads -- then
        // refined at the size asked.
        case "enlarge":
            if percent == nil {
                return String(localized: "Enlarging the draft…")
            }
            name = String(localized: "Enlarging the draft")
        case "regenerate": name = String(localized: "Regenerating at full size")
        case "export": name = String(localized: "Exporting")
        case "drawing": name = String(localized: "Drawing the program")
        case "download": name = label.isEmpty
            ? String(localized: "Downloading")
            : String(localized: "Downloading \(label)")
        // A model compressed (DESIGN §8b): its weights quantized, a part
        // a pass -- the estimate is the whole's.
        case "quantize": name = passes > 1
            ? String(localized: "Compressing, part \(String(pass)) of \(String(passes))")
            : String(localized: "Quantizing")
        case "calibrate": name = String(localized: "Calibrating")
        default: name = label   // the engine's own words
        }
        guard let pct = percent else { return name }
        return String(localized: "\(name) · \(pct)")
    }
}

@MainActor @Observable
final class AppModel: TuningHost {
    let core: CoreService?
    var startupError: String?

    // Navigation
    /// The navigation bar's tab drawn as under the pointer, by a snapshot
    /// run (TASKS `navhover:`): its tab id, or "settings".
    var navHoverProbe: String?
    /// The NAVIGATION BAR along the window's left (NavBar), its screens as
    /// card tabs: shown unless ☰ in the title bar hid it -- remembered
    /// between launches; a first launch of a version that has it shows it
    /// -- but by a scripted snapshot run (shown, VALTZ_SNAPSHOT_NAV=0 not).
    var navOpen = AppModel.storedNav {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(navOpen, forKey: Self.navKey)
            }
        }
    }
    var screen: AppScreen = .editor
    /// While the Agent's screen is shown (AgentScreen): where the person
    /// was in the editor as it opened, and the box's target before it.
    @ObservationIgnored var agentStageKept: [String: Any]?
    @ObservationIgnored var targetBeforeAgentScreen: Modality?
    /// The ATLAS (Views/AtlasView): the project's graph as the core laid
    /// it out, read while the screen shows it -- and what was read.
    var atlas: AtlasLayout?
    @ObservationIgnored var atlasRead: String?
    /// Its node selected (its edges lit), the asset opened large, the one
    /// playing in place -- its player, or its rendering being made -- and
    /// its zoom.
    var atlasSelected: String?
    /// Where an asset made from the Atlas -- its + or its ground's menu
    /// -- was put, in the graph's points (its card's top left): laid
    /// there while it is joined to nothing (AtlasLayout), kept in the
    /// project's view state (`atlasPlaced`, saved with it, no undo).
    var atlasPlaced: [String: CGPoint] = [:]
    @ObservationIgnored var atlasPlacedProject: String?
    /// A node being DRAGGED on the Atlas: its id, how far it has moved
    /// (points of the screen, at the zoom) -- drawn there, its edges with
    /// it, until let go.
    var atlasNodeDrag: AtlasNodeDrag?
    var atlasExpanded: String?
    var atlasPlaying: String?
    var atlasPlayer: AVPlayer?
    var atlasPreparing = false
    var atlasZoom: CGFloat = 1
    /// Where its scroll view is: what is in sight (zoomed points) and the
    /// viewport -- a zoom keeps the graph's point under the pointer, or
    /// the middle, where it was (setAtlasZoom).
    var atlasPosition = ScrollPosition()
    var atlasVisible = CGRect(x: 0, y: 0, width: 1000, height: 700)
    var atlasViewport = CGSize(width: 1000, height: 700)
    /// The asset opened large, playing: the editor's controls drive it.
    var atlasPlayback: AtlasPlayback?
    @ObservationIgnored var atlasEndWatch: (any NSObjectProtocol)?
    /// Its cards' pictures, kept as they scroll out of sight and back.
    @ObservationIgnored var atlasPictures: [String: CGImage] = [:]
    /// A GENERATE NODE opened out (its id: Views/AtlasGenerate), its
    /// Custom panel shown, and what that panel edits.
    var atlasNodeOpen: String?
    var atlasNodeTuneOpen = false
    var atlasNodeTuning: AtlasNodeTuning?
    /// What is typed in a node's fields (by node, then field) and not yet
    /// taken -- kept while its panel is shut and opened again.
    var atlasNodeFields: [String: [String: String]] = [:]
    /// The graph moving to the layout read last (AtlasMotion): where it
    /// moves from, and the phase it moves by -- animated, one step a
    /// layout -- and the phase as last drawn, where a motion caught
    /// midway goes on from.
    var atlasMotion = AtlasMotion()
    var atlasPhase: Double = 0
    @ObservationIgnored var atlasShownPhase: Double = 0
    /// A glide of its scroll view under way (atlasGlide).
    @ObservationIgnored var atlasGlideTask: Task<Void, Never>?
    /// Where its scroll view was as a drag on the graph's ground began
    /// (atlasDrag).
    @ObservationIgnored var atlasDragFrom: CGPoint?
    /// VIEW ONLY (DESIGN §10a): the editor as a viewer -- the ☰ column's
    /// eye, or Tab where nothing in the window takes keys. The stage
    /// alone: the prompt or the timeline, the cards over them, the panels
    /// and the markup put away; the inspector's Information only, nothing
    /// in it to edit; nothing dropped on the stage instantiated. Zoom and
    /// pan, the compare, the player's transport and scrubber -- a still's
    /// pages -- still work. Leaving it puts back what was open
    /// (setViewOnly).
    private(set) var viewOnly = false
    /// THE GEN SCREEN (DESIGN §10a Gen; Simple/GenMode.swift): the editor
    /// for making -- the same prompt box and generation card, no other
    /// card, the Video, Image and Audio targets alone; the SCRATCH TRAY
    /// and the Asset Library in the inspector's place; a stage of several
    /// pictures and clips at once. What is made there is the tray's, no
    /// part of the project until accepted.
    var genMode = false
    /// What the Gen stage shows, in order: assets of the tray or the
    /// library, sent there.
    var genStage: [String] = []
    /// A stage tool's result while it is made (DESIGN §10a Gen): the
    /// asset it is made from, whose shape its tile takes until it has
    /// one of its own.
    var genStagePlaceholderSource: [String: String] = [:]
    /// Which of the two panels lies in front: the tray, or the library.
    var genShelf: GenShelf = .tray
    /// How each panel is sorted (its menu); not kept between launches.
    var traySort = GenSort()
    var librarySort = GenSort()
    /// Two pictures on the Gen stage compared (the title bar's Compare),
    /// shown as the editor's compare shows A and B: its canvas, its bar
    /// of modes (genViewer).
    var genCompare = false
    var genViewer = ViewerState()
    /// Super Resolution's popover open, under the stage's one item.
    var genResolveOpen = false
    /// Guide Extraction's popover open, under the stage's one picture or
    /// clip, and the kind it opens on (DESIGN §4e Guides).
    var genGuideOpen = false
    var genGuideKind: GuideKind = .depth
    /// The Gen stage's CROP being set on its one picture or clip (the
    /// row's Crop), and its cut being made.
    var genCrop: GenCrop?
    var genCropBusy = false
    /// Its TRIM being set on its one clip or sound (the row's Trim), its
    /// cut being made, and the rate a sound is stepped at meanwhile.
    var genTrim: GenTrim?
    var genTrimBusy = false
    var genTrimAudioRate = 30
    /// Gen's TIMELINES drawn to play (GenContinue): each one's movie, as
    /// the core renders it; how many times each was asked again.
    var genRendered: [String: URL] = [:]
    @ObservationIgnored var genRenderEpoch: [String: Int] = [:]
    @ObservationIgnored var genRendering: Set<String> = []
    /// The Gen stage's ZOOM, where one picture or clip is on it or two are
    /// compared: device pixels per image pixel, nil while it fits (as the
    /// editor's stage counts it); `genPan` the picture's middle off the
    /// room's, in points; `genFitZoom` what fitting is now, the view's.
    var genZoom: CGFloat?
    var genPan: CGSize = .zero
    var genFitZoom: CGFloat = 1
    /// The room the zoomed picture lies in, the view's (points), and the
    /// screen's pixels per point.
    @ObservationIgnored var genRoom: CGSize = .zero
    @ObservationIgnored var genRoomFrame: CGRect = .zero
    @ObservationIgnored var genBacking: CGFloat = 2
    /// The one picture marked up (the title bar's Markup on the Gen
    /// stage): its edited copy, a scratch composition the stage's markup
    /// draws on, and the picture it copies -- made a flat picture of the
    /// tray as the markup is put away.
    var genMarkupCopy: String?
    var genMarkupSource: String?
    /// The Gen stage's clips and sounds, played in step.
    let genPlayback = GenPlayback()
    /// A snapshot run's tile with its capsule shown (a hover a posted
    /// event does not give).
    var genHoverShown: String?
    /// The tiles picked in the panel in front (a click, ⌘ and ⇧ clicks):
    /// a drag from one of them carries them all.
    var genSelection: Set<String> = []
    @ObservationIgnored var genSelectionAnchor: String?
    /// The Scratch Tray shows its results' PROMPTS -- each as written and,
    /// enhanced, the words before it -- not its tiles.
    var genTrayPrompts = false
    /// A BATCH (Start's menu, the Gen screen's pictures): how many the
    /// menu's row says, 1-9; and the count the Start under way sends.
    var batchCount = 1
    var batchSeeds = "increment"
    var batchMode = "parallel"
    @ObservationIgnored var startBatch = 1
    /// Start's AppKit menu while it is open (a snapshot run closes it).
    @ObservationIgnored var startMenuOpen: NSMenu?
    /// A batch's live preview, by its job: vpipe's one mosaic of every
    /// picture, and how its cells lie (cut into one tile a picture).
    var batchPreviews: [String: BatchPreview] = [:]
    /// Pictures stopped while they were made, by asset: their tiles say
    /// so until the job ends and they go.
    var batchStopped: Set<String> = []
    /// What view-only put away, put back as it ends: the markup toolbar,
    /// the Prompt Editor. (The timeline only goes out of reach -- it is
    /// not offered meanwhile, timelineAvailable -- and its wish stays.)
    @ObservationIgnored private var viewOnlyPutAway:
        (markup: Bool, immersive: Bool)?
    /// When view only last ended: the prompt box coming back then leaves
    /// the keyboard where it is (promptKeepsOffKeyboard).
    @ObservationIgnored private var viewOnlyEnded: Date?
    /// The prompt box, coming back as view only ends, takes no keyboard:
    /// the next Tab toggles view only again, not a tab typed in the box.
    var promptKeepsOffKeyboard: Bool {
        viewOnlyEnded.map { Date().timeIntervalSince($0) < 1 } ?? false
    }
    /// The Assets list holds SwiftUI's focus (AssetsSection): a key view
    /// AppKit's first responder does not show, so Tab is its.
    var assetListFocused = false
    /// The Log screen's rows (read while it is shown).
    let logState = LogState()

    // Title bar
    /// Simple mode's name in the title bar. Simple mode works in the
    /// shared default project, so its session is anonymous: a name that
    /// is fresh each launch.
    var anonymousName = AppModel.randomAnonymousName()
    /// The open project is the anonymous session -- incognito: a package
    /// in the temporary directory, kept while the session lives and
    /// deleted, with everything made in it, on Start Over and at exit.
    private(set) var isAnonymous = false
    /// The title is being renamed (a field in the title bar).
    var renamingTitle = false
    var inspectorOpen = false
    /// The inspector's column is in the window: open, on the editor.
    var showsInspectorColumn: Bool {
        inspectorOpen && !genMode && (screen == .editor || screen == .agent)
    }

    /// The editor's narrowest: the composer's column whole -- 680 between
    /// its margins. Its cards' rows hold the composer near 640 however
    /// little room it is given, so with the inspector open at the
    /// window's old 820 the editor had 520 and the prompt card ran past
    /// both its edges.
    static let editorMinWidth: CGFloat = 820
    /// The window's narrowest: the editor's, and the inspector beside it
    /// while it is open.
    var windowMinWidth: CGFloat {
        Self.editorMinWidth
            + (showsInspectorColumn ? InspectorColumn.width : 0)
            + (genMode && screen == .editor ? GenShelfColumn.width : 0)
            + (navOpen ? NavBar.width : 0)
    }
    /// The inspector's width as its left edge was dragged to (its edge
    /// included), its first width the least -- remembered between
    /// launches, but by a scripted snapshot run.
    var inspectorWidth: CGFloat = AppModel.storedInspectorWidth {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(Double(inspectorWidth),
                                          forKey: Self.inspectorWidthKey)
            }
        }
    }
    /// The window's content width, as the root view lays it out.
    var rootWidth: CGFloat = 0
    /// The inspector's width shown: as dragged, but never so wide that the
    /// editor -- the stage, the timeline, the prompt box -- has less than
    /// its least; a window too narrow for it narrows the inspector first.
    var inspectorShownWidth: CGFloat {
        let room = rootWidth > 0 ? rootWidth - Self.editorMinWidth
                                 : inspectorWidth
        return max(InspectorColumn.width, min(inspectorWidth, room))
    }
    /// A drag of the inspector's edge to `width`: held to its least and to
    /// what the editor leaves.
    func dragInspector(to width: CGFloat) {
        let most = rootWidth > 0 ? rootWidth - Self.editorMinWidth
                                 : .greatestFiniteMagnitude
        inspectorWidth = max(InspectorColumn.width,
                             min(width.rounded(), most))
    }
    /// The status bar along the window's bottom (View › Show Status Bar):
    /// the machine's load and thermal state, remembered between launches
    /// -- except by a scripted snapshot run, which neither reads nor
    /// writes it.
    var showsStatusBar = AppModel.storedStatusBar {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(showsStatusBar,
                                          forKey: Self.statusBarKey)
            }
        }
    }
    /// RAM's popover open (a click on its meter): what Valtz holds in
    /// memory, model by model (MemoryPopover).
    var memoryPopoverOpen = false
    /// The Fleet meter's popover open (a click on it): each member's
    /// arithmetic, and the paired member's link (FleetPopover).
    var fleetPopoverOpen = false
    /// The status bar's items its context menu unchecked: remembered as
    /// the bar is.
    var hiddenStatusItems = AppModel.storedHiddenStatusItems {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(
                    hiddenStatusItems.map(\.rawValue).sorted(),
                    forKey: Self.statusItemsKey)
            }
        }
    }

    /// Settings › Experimental › Procedural: the Procedural tab over the
    /// prompt (⌘4) -- programs written and drawn (DESIGN §4t) -- off
    /// until switched on, remembered as the Agent's is
    /// (VALTZ_SNAPSHOT_EXPERIMENTAL=procedural switches it on for a run).
    /// Settings › Experimental's LoRA Trainer: the ☰ column's trainer
    /// (DESIGN §8c). Off, the screen goes (a training goes on).
    private(set) var trainerEnabled = AppModel.storedTrainerEnabled {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(trainerEnabled,
                                          forKey: Self.trainerEnabledKey)
            }
        }
    }

    func setTrainerEnabled(_ on: Bool) {
        guard on != trainerEnabled else { return }
        withAnimation(Self.motion) {
            trainerEnabled = on
            if !on && screen == .trainer { screen = .editor }
        }
    }

    private(set) var proceduralEnabled = AppModel.storedProceduralEnabled {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(proceduralEnabled,
                                          forKey: Self.proceduralEnabledKey)
            }
        }
    }

    /// Procedural switched on or off. Off, its tab goes -- the prompt back
    /// to pictures if it was there -- and its session at work stops.
    func setProceduralEnabled(_ on: Bool) {
        guard on != proceduralEnabled else { return }
        withAnimation(Self.motion) {
            proceduralEnabled = on
            if !on {
                if modality == .procedural {
                    setModality(screen == .agent ? .agent : .image)
                }
                agentDismiss(.procedural)
            }
        }
    }

    /// Is the target's tab there: Procedural only while Settings ›
    /// Experimental has it on (the Agent's always is).
    func targetEnabled(_ m: Modality) -> Bool {
        switch m {
        case .procedural: proceduralEnabled
        default: true
        }
    }

    /// Settings › Agentic Helper › Show Speed: each of the agent's turns
    /// with its prefill and decode speed in small type under it, for
    /// debugging -- off until switched on, remembered as the status bar is
    /// (VALTZ_SNAPSHOT_AGENT_SPEED switches it on for its run).
    private(set) var agentShowsSpeed = AppModel.storedAgentShowsSpeed {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(agentShowsSpeed,
                                          forKey: Self.agentSpeedKey)
            }
        }
    }

    func setAgentShowsSpeed(_ on: Bool) {
        guard on != agentShowsSpeed else { return }
        withAnimation(Self.motion) { agentShowsSpeed = on }
    }

    /// The prompt's tabs: what a generation makes, and the Agent while it
    /// is switched on.
    var modalities: [Modality] {
        Modality.allCases.filter {
            targetEnabled($0)
                // Gen: what a generation makes -- Video, Image, Audio.
                && !(genMode && ($0.isAgentic || $0 == .procedural))
        }
    }

    func showsStatusItem(_ item: StatusBarItem) -> Bool {
        !hiddenStatusItems.contains(item)
    }

    func setStatusItem(_ item: StatusBarItem, shown: Bool) {
        withAnimation(Self.motion) {
            if shown {
                hiddenStatusItems.remove(item)
            } else {
                hiddenStatusItems.insert(item)
            }
        }
    }
    /// What the status bar shows (it polls only while the bar is shown).
    let monitor: MachineMonitor
    /// The LoRA trainer's state (the ☰ column's trainer, DESIGN §8c).
    @ObservationIgnored private(set) lazy var trainer = TrainerModel(app: self)
    /// Auto-update (Sparkle, when built in): Check for Updates…, and
    /// Settings › General › Updates.
    var updater: Updater { Updater.shared }
    private static let inspectorWidthKey = "view.inspectorWidth"
    /// A key of its own, not the old ☰ panel's (which was never kept):
    /// absent, the bar is shown.
    private static let navKey = "view.navBar"
    private static let statusBarKey = "view.statusBar"
    private static let statusItemsKey = "view.statusBarHidden"
    private static let proceduralEnabledKey = "experimental.procedural"
    private static let trainerEnabledKey = "experimental.trainer"
    private static let agentSpeedKey = "helper.agentSpeed"
    private static var keepsViewState: Bool {
        ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] == nil
    }
    private static var storedInspectorWidth: CGFloat {
        let w = keepsViewState
            ? UserDefaults.standard.double(forKey: inspectorWidthKey) : 0
        return max(InspectorColumn.width, CGFloat(w))
    }
    private static var storedNav: Bool {
        guard keepsViewState,
              UserDefaults.standard.object(forKey: navKey) != nil
        else { return true }
        return UserDefaults.standard.bool(forKey: navKey)
    }
    private static var storedStatusBar: Bool {
        keepsViewState && UserDefaults.standard.bool(forKey: statusBarKey)
    }
    private static var storedProceduralEnabled: Bool {
        keepsViewState
            && UserDefaults.standard.bool(forKey: proceduralEnabledKey)
    }
    private static var storedTrainerEnabled: Bool {
        keepsViewState && UserDefaults.standard.bool(forKey: trainerEnabledKey)
    }
    private static var storedAgentShowsSpeed: Bool {
        keepsViewState && UserDefaults.standard.bool(forKey: agentSpeedKey)
    }
    private static var storedHiddenStatusItems: Set<StatusBarItem> {
        guard keepsViewState,
              let raw = UserDefaults.standard.stringArray(
                  forKey: statusItemsKey) else { return [] }
        return Set(raw.compactMap(StatusBarItem.init(rawValue:)))
    }
    /// The pointer is over the title bar: its bottom edge shows, as in
    /// Preview.
    var titlebarHover = false
    /// The pointer is just outside the result on the stage: it can be
    /// dragged -- into the prompt, as the picture to edit.
    var stageDragReady = false
    /// The markup toolbar (its tools are still to come).
    var markupOpen = false
    /// The title bar's search: it finds the text in the prompt and the
    /// settings in the composer's cards.
    ///
    /// Its effects run from the view (RootView's onChange), not a didSet:
    /// a change made inside an @Observable property's didSet happens
    /// within that property's own mutation, and the card it opened was
    /// never seen by the views.
    var searchText = ""
    /// Bumped by Find (⌘F) to focus the search field.
    var findRequest = 0
    /// Bumped to open the share button's menu (a scripted snapshot).
    var shareRequest = 0
    /// The composer rows that match the search (SettingsRow ids).
    var searchHits: Set<String> = []
    /// What the title bar's search looks through, chosen at its
    /// magnifier: the editor's settings (`searchHits`), the layers' names
    /// (the timeline's rows), the assets' names (Assets' rows).
    var searchTarget: SearchTarget = .ui
    /// What it found, in the order ‹ › go through it -- ids of settings
    /// rows, layers or assets -- and the current one's place.
    var searchMatches: [String] = []
    var searchMatchSet: Set<String> = []
    var searchIndex = 0
    var searchCurrentId: String? {
        searchMatches.indices.contains(searchIndex)
            ? searchMatches[searchIndex] : nil
    }
    /// An asset of Assets gone to by the search: the list scrolls to it.
    var assetScrollTarget: String?
    var assetScrollCount = 0
    /// The card that was open before a search opened another.
    private var panelBeforeSearch: ComposerPanel?
    private var searchOpenedPanel = false

    // Machine and models
    var hardware: HardwareInfo?
    /// Settings › Capabilities: families, features, resources.
    var capabilityTree: CapabilityTree?
    /// Settings › Agentic Helper: the helpers, the chosen one, the one in
    /// use.
    var helpers: HelperList?
    /// Settings › Valtz Server (DESIGN §9e): the MCP server's and the
    /// inference provider's settings, and whether it listens.
    var server: ServerSettings?
    var serverState: ServerState?
    /// Why the last change could not listen (a port taken); "" none.
    var serverError = ""
    /// Settings › Upscaling: each upscaler's arithmetic.
    var upscalers: [UpscalerSettings] = []
    /// Which one each kind runs (Settings › Upscaling's pick, Auto's).
    var upscalerKinds: [UpscalerKind] = []
    /// Settings › Temporal Resampling: the frame interpolators (RIFE) and
    /// their options, and which one runs.
    var interpolators: [UpscalerSettings] = []
    var interpolatorPick = InterpolatorPick()

    /// The ASSET OPERATIONS (DESIGN §4j) as this Mac runs them -- what is
    /// done to an asset with no prompt -- read with the capabilities.
    var assetOperations: [AssetOperationDTO] = []

    func operation(_ name: String) -> AssetOperationDTO? {
        assetOperations.first { $0.name == name }
    }

    /// The operations done to `a` itself (not to a layer of it): its
    /// menu's, in the core's order.
    func operations(for a: AssetDTO) -> [AssetOperationDTO] {
        // Edges: listed once an engine extracts them (a placeholder now).
        assetOperations.filter {
            !$0.onLayer && $0.take(a.kind) != nil
                && ($0.name != "edges" || $0.take(a.kind)?.ready == true)
        }
    }

    /// An ASSET OPERATION asked for (core run_asset_operation): what it
    /// makes is in Assets from the request, a task. A refusal is said.
    @discardableResult
    func runOperation(_ name: String, on asset: String,
                      layer: String? = nil, model: String? = nil,
                      options: [String: Any] = [:]) -> CoreReply? {
        guard let core, let projectId else { return nil }
        var req: [String: Any] = ["project": projectId, "operation": name,
                                  "asset": asset]
        if let layer { req["layer"] = layer }
        if let model { req["model"] = model }
        if !options.isEmpty { req["options"] = options }
        let r = core.runAssetOperation(req)
        guard r.ok else {
            flash(r.message, level: .error)
            return r
        }
        reloadAssets()
        reloadTasks()
        return r
    }

    // MARK: Beats (DESIGN §4v)

    /// The beats asset Detect Beats made from `a` last -- found or still
    /// being found -- else nil.
    func beatsMade(from a: AssetDTO) -> AssetDTO? {
        assets.filter { b in
            b.isBeats && b.recipe?.inputs?.contains {
                $0.role == "source" && $0.asset == a.id } == true
        }.max { $0.created < $1.created }
    }

    /// The sounds and clips beats or bookmarks may be attached to, newest
    /// first: what a beats asset's menu offers, a transcript's, a
    /// summary's.
    var beatsTargets: [AssetDTO] {
        assets.filter { ($0.kind == "audio" || $0.kind == "video")
                        && !$0.isProject }
            .sorted { $0.created > $1.created }
    }

    /// `beats` attached to `media` (a sound or a clip) -- nil, taken off:
    /// its layers on every timeline show them, or none. One command.
    func attachBeats(_ beats: String?, to media: String) {
        guard let core, let projectId else { return }
        let r = core.assetOp(project: projectId, "attach-beats",
                             ["asset": media, "beats": beats ?? ""])
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        reloadAssets()
        if clipOnStage { refreshStackPlan() }
    }

    // MARK: Bookmarks (DESIGN §4w)

    /// What may be `a`'s bookmarks: the transcripts and video summaries
    /// attached to it, then the newest of each made from it -- found or
    /// still being made.
    func bookmarkTexts(of a: AssetDTO) -> [AssetDTO] {
        var out = (a.bookmarks ?? []).compactMap { asset(id: $0) }
        for wanted in [\AssetDTO.isTranscript, \AssetDTO.isVideoSummary] {
            let made = assets.filter { t in
                t[keyPath: wanted] && t.recipe?.inputs?.contains {
                    $0.role == "source" && $0.asset == a.id } == true
            }.max { $0.created < $1.created }
            if let made, !out.contains(where: { $0.id == made.id }) {
                out.append(made)
            }
        }
        return out
    }

    /// `text` -- a transcript or a video summary -- attached to `media`
    /// (a sound or a clip), or taken off: its layers on every timeline
    /// mark its moments, or not. One command.
    func attachBookmarks(_ text: String, to media: String, _ on: Bool) {
        guard let core, let projectId else { return }
        let r = core.assetOp(project: projectId, "attach-bookmarks",
                             ["asset": media, "text": text, "on": on])
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        reloadAssets()
        if clipOnStage { refreshStackPlan() }
    }

    /// From an asset's menu: the operation on it, what it does said.
    @discardableResult
    func perform(_ op: AssetOperationDTO, on a: AssetDTO) -> [String] {
        guard let r = runOperation(op.name, on: a.id), r.ok else { return [] }
        flash(op.started(a.name))
        return r["assets"] as? [String] ?? []
    }
    /// Settings › Agentic Helper › Agent: where its model thinks, whether
    /// each step is asked for, the cloud's provider and model.
    var agentSettings: AgentSettings?
    /// The AGENT's session the prompt shows (DESIGN §9b): the last one
    /// started in this project, as the core last said it is; and its
    /// words as they are written this turn.
    var agent: AgentSession?
    var agentWriting = ""
    /// Its reasoning this turn, as it is written (a model that thinks):
    /// the chat's Thinking block, live.
    var agentThinking = ""
    /// SKILLS dragged into the agent's chat or box, to be loaded with the
    /// next words (DESIGN §9b): shown in the row by name, sent as files.
    var agentSkillFiles: [StagedSkill] = []
    /// Each session's live speed as its helper tells it ("agent.speed"):
    /// the chat's meter, ahead of the session's state.
    var agentLiveSpeed: [String: AgentLiveSpeed] = [:]
    /// The meter as the status row shows it, for the snapshot hooks:
    /// "phase:prefill_tps/decode_tps@decoded", "-" none.
    var agentMeterText: String {
        guard let a = agent,
              let sp = agentLiveSpeed[a.agent] ?? a.liveSpeed else { return "-" }
        let p = sp.prefillTps.map { String(format: "%.0f", $0) } ?? "-"
        let d = sp.decodeTps.map { String(format: "%.1f", $0) } ?? "-"
        return "\(sp.phase ?? "-"):\(p)/\(d)@\(sp.decoded ?? 0)"
    }
    /// The agent's TABS (Simple/AgentTabs): a conversation each, one with
    /// Valtz's tools at most; the one shown (`agentTabIndex`) is live in
    /// `agent`, `agentWriting` and the box.
    var agentTabs: [AgentTab] = [AgentTab(skills: "full")]
    var agentTabIndex = 0
    /// The other agentic target's tabs, kept while this one's are shown
    /// (swapAgentTarget).
    @ObservationIgnored var agentTargets: [Modality: AgentTarget] = [:]
    /// A step's note, typed before it is skipped (told to the model).
    var agentNote = ""
    /// The stage FOLLOWS the agent's work (its composition, the page or
    /// the time its last step was on) until the person looks elsewhere --
    /// another asset, page or frame: the agent works on in what it was
    /// asked about, the person looks where they like, and Follow on its
    /// card brings the stage back to it (followAgent). The agent never
    /// follows the stage: what it works on was taken as it was asked.
    /// Following, a clip it makes plays its preview on the stage as it is
    /// made (followAgentShots).
    var agentFollows = true
    /// The stage moved by following the agent, not by the person: it does
    /// not stop the following.
    @ObservationIgnored var agentSteering = false
    /// The project's revision as the agent's steps last had it read again
    /// (reloadAgent): a step that wrote nothing reads nothing again.
    @ObservationIgnored var agentSeenRevision: String?
    /// Where the agent's chat lies in the window (SwiftUI's global space):
    /// a dev hook's drop is aimed at it.
    @ObservationIgnored var agentChatFrame: CGRect = .zero
    /// The fleet (DESIGN §11): this Mac's place in one, the job it serves
    /// for a member (its window given over to it, the mark in blue), the
    /// offers waiting for an answer.
    var fleet: FleetStatus?
    var fleetServing: FleetServing?
    var fleetAsks: [FleetJob] = []
    var capabilities: [CapabilityStatus] = []
    var catalog: [CatalogModel] = []
    var engine = ""
    var paths: PathsInfo?
    /// Where the projects, models and cache are kept, and a move under way
    /// (Settings › General › Storage; StorageLocations).
    var locations: LocationsInfo?
    /// How much wired memory the local models may hold (Settings ›
    /// General › Memory; refreshWiredLimit).
    var wiredLimit: WiredLimit?
    /// Settings › General › Reproducibility, as the core keeps it
    /// (refreshReproducibility): read by every job the core makes.
    var reproducibility: Reproducibility?
    /// Settings › General › Generations' names of generated assets, as
    /// the core keeps them (refreshAssetNaming).
    var assetNaming: AssetNaming?
    /// A folder's change refused or failed: said in Settings, where it was
    /// asked.
    var locationError: String?
    /// The folders not there at launch, said once.
    @ObservationIgnored var locationsWarned = false

    // Project
    var projectId: String? {
        // Another project's markups -- and list -- are not this one's.
        didSet {
            if projectId != oldValue {
                markupCopies = [:]
                assetsRead = nil
                // An MCP client works on the window in front's project.
                if EditorWindows.shared.front === self {
                    tellServerFront()
                }
            }
        }
    }
    /// The revision of the asset list last read (CoreService
    /// assetsRevision): a reload with nothing written since is skipped --
    /// an action's own reload and the core's "assets.changed" after it
    /// read a list of 16 000 two or three times, 430 ms each (2026-10-23).
    @ObservationIgnored var assetsRead: String?
    /// The app's copy of each markup's objects, by asset id, under the
    /// stamp they had (reloadAssets, followPatch): a markup of thousands
    /// travels with the asset list no more.
    @ObservationIgnored var markupCopies: [String: (stamp: String,
                                                     objects: [MarkupObject])]
        = [:]
    var projectName = ""
    var projectPath = ""
    var assets: [AssetDTO] = [] {
        didSet {
            assetIndex = Dictionary(
                assets.indices.map { (assets[$0].id, $0) },
                uniquingKeysWith: { first, _ in first })
            assetsRevision &+= 1
        }
    }
    /// Counts the list's changes: what is worked out from it is kept until
    /// it changes (stageLayerIds, timelineLayout).
    @ObservationIgnored private(set) var assetsRevision = 0
    /// The stage stack's layers' ids, for the asset and revision they were
    /// read from (activeLayer).
    @ObservationIgnored var stageLayerIdsMemo:
        (asset: String, revision: Int, ids: Set<String>)?
    /// The timeline's rows as last laid out, and what from
    /// (timelineLayout).
    @ObservationIgnored var timelineLayoutMemo:
        (key: TimelineLayoutKey, model: TimelineModel)?
    /// Where each asset is in `assets`, by id: a lookup scanned the list,
    /// and every view pass makes several -- a project of 16 000 assets, or
    /// a stack of 16 000 layers each looking up its source, multiplied
    /// them (2026-10-23).
    @ObservationIgnored private var assetIndex: [String: Int] = [:]

    /// The asset `id`, when the list has it. Read through `assets` found
    /// or not, so a view asking follows the list: one asking for an asset
    /// not listed yet looked at the (unobserved) index alone, and was not
    /// drawn again when the list brought it.
    func asset(id: String) -> AssetDTO? {
        let list = assets
        guard let i = assetIndex[id], list.indices.contains(i),
              list[i].id == id else { return nil }
        return list[i]
    }
    /// The asset list's folders, in order.
    var assetFolders: [FolderDTO] = []
    /// The project's output: what exporting it writes (ProjectOutput).
    var projectOutput = OutputSettingsDTO()
    /// The folders folded in the asset list (each opens by default).
    var closedFolders: Set<String> = []
    /// The asset whose name is being typed in the asset list.
    var renamingAsset: String?
    /// The Assets panel as THUMBNAILS -- a grid of bigger pictures, a
    /// folder opened into its own grid -- or as the list. Remembered.
    var assetsGrid: Bool = AppModel.keepsViewState
        && UserDefaults.standard.bool(forKey: AppModel.assetsGridKey) {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(assetsGrid,
                                          forKey: Self.assetsGridKey)
            }
        }
    }
    static let assetsGridKey = "view.assetsGrid"
    /// The folder the thumbnails show (nil: the top, every folder a
    /// thumbnail of its own). Gone with its folder.
    var assetsGridFolder: String?
    /// A clip or a sound played on its thumbnail (TilePlayer).
    @ObservationIgnored let tilePlayer = TilePlayer()
    /// How the Assets panel orders what it holds: by when each was
    /// imported or made, its name or its kind, either way; folders on top
    /// or among the assets. Remembered for every project.
    var assetSort: AssetSort = AppModel.storedAssetSort {
        didSet {
            if Self.keepsViewState,
               let d = try? JSONEncoder().encode(assetSort) {
                UserDefaults.standard.set(d, forKey: Self.assetSortKey)
            }
        }
    }
    static let assetSortKey = "view.assetSort"
    private static var storedAssetSort: AssetSort {
        guard keepsViewState,
              let d = UserDefaults.standard.data(forKey: assetSortKey),
              let s = try? JSONDecoder().decode(AssetSort.self, from: d)
        else { return AssetSort() }
        return s
    }
    /// The asset list's filter: the words a row's name -- or its
    /// folder's -- has; "" lists every asset.
    var assetFilter = ""
    /// The Layers section's find (its magnifier): open, and the words.
    var layerFindOpen = false
    var layerFind = ""
    /// The match Return goes to (↑ ↓ move it).
    var layerFindMark = 0
    /// A layer the Layers section brings into sight, asked for by a count
    /// (the same layer asked again scrolls to it again).
    var layerScrollTarget: String?
    var layerScrollCount = 0
    /// Where the Layers list and its selected row are on screen (a
    /// snapshot run reads whether a layer gone to is in sight).
    @ObservationIgnored var layerListFrame: CGRect = .zero
    @ObservationIgnored var activeLayerRowFrame: CGRect = .zero

    // Prompt
    var prompt = ""
    /// Bumped when `prompt` is replaced programmatically, so the inline
    /// text view reloads it.
    var promptRevision = 0
    /// The prompt's MEDIA, staged in the row over its text, in the order
    /// they go to the model: the base (the picture to edit) leads, then
    /// the references as the row has them.
    var promptAttachments: [PromptAttachment] = []
    /// A thumbnail of the row being dragged, and the row's order when it
    /// began (ReferenceRow).
    var rowDrag: RowDrag?
    /// Their thumbnails, as they load.
    var referenceThumbs: [UUID: CGImage] = [:]
    /// The picture whose pencil the EDIT-BASE SUGGESTION points at: the
    /// first picture staged in an image prompt, not marked the base
    /// (DESIGN §10a). Gone with a click anywhere else.
    var baseHint: UUID?
    /// A task's latest preview frame, by the asset it makes: its row's
    /// picture in Assets while it runs.
    var taskThumbs: [String: CGImage] = [:]
    /// A clip task's latest preview, by the asset it makes: the whole clip
    /// at its step, played -- Gen's tile, as the editor's stage plays it.
    var taskClips: [String: PreviewClip] = [:]
    /// The staged media the text MENTIONS, in order (a thumbnail dragged
    /// from the row into the text): one per U+FFFC of `promptMarked`.
    var promptMentions: [UUID] = []
    /// The prompt with its mentions in place: U+FFFC where each sits.
    /// Sent with the assets at those places ("inline"), the core turns a
    /// picture into what the model calls it ("<image2>").
    var promptMarked = ""
    /// The row item ACTIVE on the stage (clicked in the row): its own
    /// copy is what every panel works on; none: the stage's own work.
    var focusedReference: UUID?
    @ObservationIgnored var stageReturn: StageReturn?
    @ObservationIgnored var lastStageDrag: URL?
    /// The picture dropped on the stage, while the stage shows it: it
    /// drags back into the prompt from the band around it, as a result
    /// does -- so a base taken out of the prompt can be put back.
    private(set) var stageBaseURL: URL?
    /// The base of the generation in flight: compared against (B) when
    /// its result lands. `fitted`: the engine edits it, so it is cropped
    /// to the result's frame and lines up with it (CanvasFit).
    private var generationBase: (image: CGImage, label: String,
                                 fitted: Bool)?
    var negative = ""
    var intent: IntentInfo?

    // Generation settings (the simple-mode drawer)
    /// What to make: a picture or a clip.
    var modality: Modality = .image
    /// The model field: "" is AUTO -- the core's pick for the modality and
    /// for what Start does (generate, or edit when pictures are attached;
    /// `auto`) -- else a model, which runs for both (editing only if it
    /// can; otherwise the pictures stay compare-only).
    var modelChoice = ""
    /// Auto's picks, by modality and op (core auto_models).
    private(set) var auto: [String: [String: AutoChoice]] = [:]
    /// The output size: a preset (size class, orientation and, unless
    /// square, aspect ratio), or a CUSTOM size -- typed, or the base's
    /// own, taken when a base comes into the prompt. A custom size sets
    /// the orientation itself and has no aspect ratio to pick.
    var orientation: Orientation = .landscape
    var aspectRatio: AspectRatio = .threeTwo
    var sizeClass: SizeClass = .standard
    var customSize: PixelSize?
    /// The custom size is the base's own (adoptBaseSize), not one the
    /// user chose: the assistant is not told it (an edit follows its
    /// base anyway).
    private var sizeIsBase = false
    var preference: Preference = .balanced
    /// Favor's Custom: each model's option values (`tuningKey`), kept
    /// between launches, and the preset Custom starts from (and sends
    /// with them).
    var customTunings: [String: Tuning] = AppModel.loadCustomTunings()
    /// The generation card's MEMORY slots (its M 1 2 3), by target and
    /// number: GenerationMemory -- one store for every window.
    var generationMemory: [String: [String: GenerationMemory]] {
        get { GenerationMemoryStore.shared.slots }
        set { GenerationMemoryStore.shared.slots = newValue }
    }
    var customBase: Preference = .balanced
    /// The options the Custom panel draws, for the model Start runs.
    var tuningInfo: TuningInfo?
    /// The Custom panel is open.
    var showsTuning = false
    /// The model the intro's tour shows Custom's panel for, in its demo
    /// window -- in place of the one Start would run. Never Start's: the
    /// tour's Start is shown, not run.
    var tourModel: String?
    /// The Prompt Editor's popover of the generation card's settings (its
    /// toolbar's button) -- Tune's options open inside it.
    var showsGenerationSettings = false
    /// It was open when the mouse last went down. The popover shuts itself
    /// on a press outside it -- on the very control that opens it, too --
    /// before that click lands; asked then whether to open, a click on
    /// Custom saw it shut and opened it again.
    @ObservationIgnored private var tuningOpenAtPress = false
    @ObservationIgnored private var tuningPressWatch: Any?
    var seedText = ""      // empty = random
    /// A clip's length: a preset, in seconds as offered, or -- nil -- a
    /// length typed in the Length field, kept as `clipCustomFrames`.
    /// Either is made as the nearest length the video model makes
    /// (`clipFrames`: 17n + 5 frames for H3).
    var clipSeconds: Int? = AppModel.defaultClipSeconds
    var clipCustomFrames: Int?
    static let clipLengths = [2, 3, 5, 10, 15]
    static let defaultClipSeconds = 5
    /// How the generation card's Length row picks a clip's length
    /// (Settings › General › Prompt Box): PRESETS in seconds beside the
    /// field (the default), or a SLIDER that snaps to the lengths the
    /// video model makes -- 17n + 5 frames for MiniMax H3, up to its
    /// longest -- and to whole seconds while no video model is here. Kept
    /// between launches; a snapshot run takes
    /// VALTZ_SNAPSHOT_LENGTH_STYLE=slider.
    enum ClipLengthStyle: String, CaseIterable, Sendable {
        case presets, slider
    }
    var clipLengthStyle = AppModel.storedClipLengthStyle {
        didSet { Self.keep(clipLengthStyle.rawValue, as: "clip.length_style") }
    }
    private static var storedClipLengthStyle: ClipLengthStyle {
        guard keepsViewState else {
            return ClipLengthStyle(rawValue: ProcessInfo.processInfo
                .environment["VALTZ_SNAPSHOT_LENGTH_STYLE"] ?? "")
                ?? .presets
        }
        return ClipLengthStyle(rawValue: UserDefaults.standard
            .string(forKey: "clip.length_style") ?? "") ?? .presets
    }
    /// A clip made from references keeps the first sound reference as
    /// its soundtrack -- a music video's song, as it is -- rather than the
    /// one generated with its picture.
    var keepSongSound = true
    /// A clip made KEEPS ITS LATENTS with it (the generation card's
    /// Latents row; DESIGN §4e): a continuation can then carry on from
    /// them -- the model's own frames and sound -- not only from its
    /// picture and sound read again. Off by default: they take room in
    /// the project.
    var keepLatents = false
    /// A clip past its model's trained size (768P for MiniMax H3), its
    /// refiner here, is DRAFTED there and REGENERATED at the size by
    /// Open-H3-Regenerate-2K -- the default -- or, off, made at the size
    /// in ONE PASS, as the model makes any length (the generation card's
    /// High-res pass row; the request's `regenerate`: DESIGN §4q).
    var regenerateHighRes = true
    /// The model Start runs keeps its clip's latents when asked: the
    /// card offers the row.
    var offersKeepLatents: Bool {
        activeModality == .video && modalityRuns
            && runningModelInfo?.keepsLatents == true
    }
    /// The prompt asset the box's words came from (DESIGN §10c): one used
    /// in the box, or the one the last Start captured. Start gives it
    /// back to the core, which keeps it for the same words, changes it in
    /// place while nothing is made from it, or makes a new one.
    var promptAssetId: String?
    /// The name the person gave the box's prompt (the Prompt Editor's
    /// tab, DESIGN §10c) while it is in no prompt asset yet: Start names
    /// the prompt it captures so. One in Assets is named there
    /// (`promptTabName`).
    var promptName: String?
    /// A song's plan: the score it writes before it sings.
    var songPlan: SongPlan = .full
    /// The longest a song may run, in seconds; nil: as long as the model
    /// makes it (it ends the song itself, up to its cap -- YuE2's six
    /// minutes).
    var songSeconds: Int?
    static let songLengths = [30, 60, 120, 240]
    /// Sound CAPTURED into a blank composition of sound alone (DESIGN
    /// §7b): the sources there, the one chosen (its id), and the
    /// recording's state as the core reports it (Capture.swift).
    var captureSources: [CaptureSourceDTO] = []
    var captureSource = ""
    var capture = CaptureStateDTO()
    @ObservationIgnored var capturePoll: Task<Void, Never>?
    /// What the attach menu is capturing for the prompt's row: a sound,
    /// or the camera (AttachCapture.swift) -- or a VOICE-OVER recorded
    /// onto the timeline on the stage (VoiceOver.swift).
    var attachCapture: AttachCapture?
    /// The voice-over's: the composition it records onto, the microphone,
    /// the frame a take under way started at (nil: none is), the player's
    /// mute before it, the takes landed and where the last one went.
    var voiceOverComposition: String?
    var voiceOverSource = ""
    var voiceOverFrom: Int?
    @ObservationIgnored var voiceOverMutedBefore = false
    var voiceOverTakes = 0
    var voiceOverLast: Int?
    /// The host time the player last said a cued start began at (the
    /// snapshot hooks print it).
    @ObservationIgnored var lastCue: Double?
    /// The row item a capture just became, while the card flies into its
    /// thumbnail (ComposerStack's ghost): hidden until it lands there.
    var capturedItem: UUID?
    /// That thumbnail's frame in the prompt card: where the ghost goes.
    var capturedThumbFrame: CGRect?
    var camera = CameraStateDTO()
    @ObservationIgnored var cameraPoll: Task<Void, Never>?
    /// The asset VIEWED from the list -- a single click -- and the one to
    /// return to when it leaves: the ACTIVE one (nil: an empty stage).
    var viewedAsset: String?
    @ObservationIgnored var viewReturn: String?
    /// Where the asset list and the stage card are in the window (top-left
    /// origin): a click outside both ends a viewing (endViewingIfOutside).
    @ObservationIgnored var assetListFrame: CGRect = .zero
    @ObservationIgnored var stageCardFrame: CGRect = .zero
    /// The bar under the card -- the compare bar, or a clip's scrubber,
    /// transport, Grab Frame and Continue: the stage's own, so a click on
    /// it leaves a viewing as it is.
    @ObservationIgnored var stageBarFrame: CGRect = .null
    /// The stage card off the desk: 0 on it, 1 lifted -- larger, faded
    /// out. A viewed asset is put down with it, and taken off.
    var stageLift = 0.0
    /// The anonymous session's owner lock (a file descriptor held while
    /// this Valtz runs it; -1 none): AppModel.removeOrphanSessions.
    @ObservationIgnored var sessionLock: Int32 = -1
    /// About how long SPEECH runs (MOSS-TTS, DESIGN §4g), in seconds; nil:
    /// as long as its words take.
    var speechSeconds: Int?
    static let speechLengths = [5, 10, 20, 30, 60]
    /// The output shape of the modality not in use, for when it comes
    /// back: pictures and clips are shaped apart (a clip starts
    /// landscape, 16:9, at the Draft size).
    private var otherShapes: [Modality: OutputShape] = [:]
    /// Which composer panel is open (at most one).
    var openPanel: ComposerPanel?
    /// The Crop card's zoom: X and Y together, their ratio kept (the
    /// lock between them), or apart. Remembered between launches.
    /// Information's W and H held to their ratio (its lock): a typed or
    /// jogged one scales the other.
    var selectionAspectLocked = false
    var cropZoomLocked = !AppModel.keepsViewState || UserDefaults.standard
        .object(forKey: AppModel.cropZoomLockKey) as? Bool ?? true {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(cropZoomLocked,
                                          forKey: Self.cropZoomLockKey)
            }
        }
    }
    static let cropZoomLockKey = "crop.zoomLocked"
    /// The TIMELINE in the prompt's place (DESIGN §10a Timeline): asked
    /// for (its switch beside the box), shown while the stage works on a
    /// timeline or a still with pages (`timelineOpen`).
    var timelineWanted = false
    /// Settings › General › Generations (DESIGN §10a Timeline): a result
    /// LANDING as a new layer of a composition that holds something
    /// already slides the timeline in for the prompt -- or does nothing;
    /// the switch back to the prompt flashes once when the timeline came
    /// by itself; the inspector opens on Assets as tasks reach two
    /// (revealTasks), and as the results made reach two (off unless
    /// checked). Kept between launches -- a scripted snapshot run takes
    /// VALTZ_SNAPSHOT_LANDING's instead ("timeline=off,flash=on,
    /// tasks=off,results=on"), saving nothing.
    var landingOpensTimeline = AppModel.storedLanding(
        "timeline", default: true) {
        didSet { Self.keep(landingOpensTimeline, as: "landing.timeline") }
    }
    var landingFlashesSwitch = AppModel.storedLanding(
        "flash", default: true) {
        didSet { Self.keep(landingFlashesSwitch, as: "landing.flash") }
    }
    var revealsTasks = AppModel.storedLanding("tasks", default: true) {
        didSet { Self.keep(revealsTasks, as: "landing.tasks") }
    }
    var revealsResults = AppModel.storedLanding("results", default: false) {
        didSet { Self.keep(revealsResults, as: "landing.results") }
    }
    /// A generated CLIP landing on the stage plays at once (on, as ever)
    /// -- muted at first if asked (`mutesNewClips`, off; only while it
    /// plays by itself). What is put on the stage by hand plays as before.
    var autoplaysNewClips = AppModel.storedLanding("autoplay",
                                                   default: true) {
        didSet { Self.keep(autoplaysNewClips, as: "landing.autoplay") }
    }
    var mutesNewClips = AppModel.storedLanding("muted", default: false) {
        didSet { Self.keep(mutesNewClips, as: "landing.muted") }
    }
    /// Where a generated CLIP lands on a timeline (Settings › General ›
    /// Generations): at the PLAYHEAD where it was asked for (the default,
    /// as ever -- with the playhead on the timeline's last frame, the new
    /// clip's first frame lies over it and covers it), or at the END,
    /// after what the timeline holds as the clip lands: nothing under it,
    /// no gap before it, clips queued one after another end to end (core
    /// Controller::place_result's `at_end`). Kept between launches -- a
    /// snapshot run takes VALTZ_SNAPSHOT_LANDING's "place=end".
    enum ClipPlacement: String, CaseIterable, Sendable {
        case playhead, end
    }
    var clipPlacement = AppModel.storedPlacement {
        didSet { Self.keep(clipPlacement.rawValue, as: "landing.place") }
    }
    /// A generated picture or clip of another SIZE than the canvas it
    /// lands on (Settings › General › Generations' Size Mismatch): left
    /// at its own size, centred (the default, as ever); scaled to fit
    /// inside the canvas, its shape kept, the rest left clear; or the
    /// canvas made its size, what was there kept at its own about the
    /// centre (core Controller::place_result's `fit`). Kept between
    /// launches -- a snapshot run takes VALTZ_SNAPSHOT_LANDING's
    /// "fit=center|fit|canvas".
    enum LandingFit: String, CaseIterable, Sendable {
        case center, fit, canvas
    }
    var landingFit = AppModel.storedLandingFit {
        didSet { Self.keep(landingFit.rawValue, as: "landing.fit") }
    }
    /// A result of this kind lands after its timeline's content, not at
    /// the playhead: a clip, At the End.
    func placesAtEnd(_ kind: String) -> Bool {
        kind == "video" && clipPlacement == .end
    }
    /// Where a generated PICTURE lands on a still (Settings › General ›
    /// Generations): a new layer on the page shown (the default, as ever),
    /// or a NEW PAGE of its own, added after the last -- the stage going
    /// to it (core Controller::place_result's `new_page`). Kept between
    /// launches -- a snapshot run takes VALTZ_SNAPSHOT_LANDING's
    /// "pictures=on".
    var picturesOnNewPage = AppModel.storedLanding("pictures",
                                                    default: false) {
        didSet { Self.keep(picturesOnNewPage, as: "landing.pictures") }
    }
    /// The PROMPT BOX's words by target (Settings › General › Prompt
    /// Box): each target -- Video, Image, Audio, Agent -- keeps its own
    /// (the default), the Agent apart from the three that generate, or
    /// one box for all (as before). Switching target puts the words left
    /// there back, nothing when there are none yet; the row's media stay
    /// (a clip opens on the picture in it). Kept between launches -- a
    /// snapshot run takes VALTZ_SNAPSHOT_PROMPT_HISTORY's, saving nothing.
    enum PromptHistory: String, CaseIterable {
        case perTarget = "target", agentApart = "agent", shared = "shared"

        /// The words a target shares a box with.
        func group(_ m: Modality) -> String {
            switch self {
            case .perTarget: m.rawValue
            case .agentApart: m.isAgentic ? m.rawValue : "generate"
            case .shared: "all"
            }
        }
    }
    var promptHistory = AppModel.storedPromptHistory() {
        didSet { Self.keep(promptHistory.rawValue, as: "prompt.history") }
    }
    /// PROCEDURAL's size and length (its card): what its programs are
    /// drawn at unless the person asks the writer for another -- a still,
    /// or a clip of so many seconds at the project's rate. Kept between
    /// launches.
    var proceduralWidth = UserDefaults.standard
        .object(forKey: "procedural.width") as? Int ?? 1280 {
        didSet { Self.keep(proceduralWidth, as: "procedural.width") }
    }
    var proceduralHeight = UserDefaults.standard
        .object(forKey: "procedural.height") as? Int ?? 720 {
        didSet { Self.keep(proceduralHeight, as: "procedural.height") }
    }
    /// 0: a still.
    var proceduralSeconds = UserDefaults.standard
        .object(forKey: "procedural.seconds") as? Double ?? 0 {
        didSet { Self.keep(proceduralSeconds, as: "procedural.seconds") }
    }
    /// The drawings put on the stage as they landed (showProgramDrawn):
    /// each once -- and the programs' jobs watched as they drew, which
    /// view their own as they land.
    @ObservationIgnored var programsShown: Set<String> = []
    @ObservationIgnored var programJobsWatched: Set<String> = []
    /// Render Again's sheet (Assets' menu), while it is open.
    var renderAgain: RenderAgainForm?
    private static func storedPromptHistory() -> PromptHistory {
        let env = ProcessInfo.processInfo.environment
        if !keepsViewState {
            return PromptHistory(
                rawValue: env["VALTZ_SNAPSHOT_PROMPT_HISTORY"] ?? "")
                ?? .perTarget
        }
        return PromptHistory(rawValue: UserDefaults.standard
            .string(forKey: "prompt.history") ?? "") ?? .perTarget
    }
    /// What a SCROLL does over the stage (Settings › General › Pointing
    /// Device, DESIGN §10a): macOS does not say which device a scroll
    /// came from -- a Magic Mouse scrolls in points, with phases, as a
    /// trackpad does, and a MacBook's trackpad is there whatever is used
    /// -- so the person says. TRACKPAD (the default, as before): a scroll
    /// pans the picture, or a zoomed clip, either way; a pinch, or ⌘ and
    /// a scroll up or down, zooms. MOUSE: a scroll zooms about the
    /// pointer; ⌘ and a scroll pans. A wheel that turns by lines --
    /// never a trackpad -- zooms under Trackpad too, as it always has
    /// (`StageScroll`). Kept between launches -- a snapshot run takes
    /// VALTZ_SNAPSHOT_POINTER's, saving nothing.
    enum PointingDevice: String, CaseIterable, Sendable {
        case trackpad, mouse
    }
    var pointingDevice = AppModel.storedPointingDevice {
        didSet {
            Self.keep(pointingDevice.rawValue, as: "pointer.device")
            StageScroll.device = pointingDevice
        }
    }
    static var storedPointingDevice: PointingDevice {
        let key = keepsViewState
            ? UserDefaults.standard.string(forKey: "pointer.device")
            : ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT_POINTER"]
        return key.flatMap(PointingDevice.init(rawValue:)) ?? .trackpad
    }
    /// The look Valtz OPENS in (Settings › General › Appearance, DESIGN
    /// §10a): LIGHT or DARK whatever the system's appearance, SYSTEM's
    /// (the default, as before: following it while open), or LAST USED
    /// -- as Valtz last looked: the light bulb's last choice, else what
    /// it opened in. Taken at the launch alone (applyLaunchAppearance,
    /// before any window); the bulb switches it meanwhile. Kept between
    /// launches -- a snapshot run takes VALTZ_SNAPSHOT_LAUNCH_APPEARANCE's
    /// ("last:dark": Last Used, last seen dark), saving nothing.
    enum LaunchAppearance: String, CaseIterable, Sendable {
        case light, dark, system, last
    }
    var launchAppearance = AppModel.storedLaunchAppearance {
        didSet {
            Self.keep(launchAppearance.rawValue, as: "appearance.launch")
        }
    }
    private static var launchAppearanceWords: [String] {
        (ProcessInfo.processInfo.environment[
            "VALTZ_SNAPSHOT_LAUNCH_APPEARANCE"] ?? "")
            .split(separator: ":").map(String.init)
    }
    static var storedLaunchAppearance: LaunchAppearance {
        let key = keepsViewState
            ? UserDefaults.standard.string(forKey: "appearance.launch")
            : launchAppearanceWords.first
        return key.flatMap(LaunchAppearance.init(rawValue:)) ?? .system
    }
    /// How Valtz last looked -- "light", "dark" or "system" -- for Last
    /// Used: noted at each launch and by the bulb.
    private static var lastAppearance: String {
        (keepsViewState
            ? UserDefaults.standard.string(forKey: "appearance.last")
            : launchAppearanceWords.dropFirst().first) ?? "system"
    }
    /// The launch's look, set before any window shows (AppDelegate's
    /// applicationWillFinishLaunching: set later, a window would open in
    /// the system's look and turn), and noted as the last.
    static func applyLaunchAppearance() {
        var look = storedLaunchAppearance.rawValue
        if look == "last" { look = lastAppearance }
        switch look {
        case "light": NSApp.appearance = NSAppearance(named: .aqua)
        case "dark": NSApp.appearance = NSAppearance(named: .darkAqua)
        default:
            look = "system"
            NSApp.appearance = nil
        }
        keep(look, as: "appearance.last")
    }
    /// The words each box group was left with; the agent's last sent,
    /// for when its box was emptied by Start.
    struct PromptWords {
        var prompt = ""
        var marked = ""
        var mentions: [UUID] = []
        var assetId: String?
        var name: String?
    }
    @ObservationIgnored var promptWordsBy: [String: PromptWords] = [:]
    @ObservationIgnored var agentWordsSent: PromptWords?
    /// The switch back to the prompt asked to flash, once it is shown
    /// (TimelineSwitch takes it): the timeline came by itself.
    var switchFlash: Date?
    /// What the landings did, for the snapshot summary: the timeline
    /// opened by itself, the switch flashed, Assets shown for a result.
    @ObservationIgnored var landingCounts = (timeline: 0, flash: 0,
                                             results: 0)
    private static var storedPlacement: ClipPlacement {
        guard keepsViewState else {
            let spec = ProcessInfo.processInfo
                .environment["VALTZ_SNAPSHOT_LANDING"] ?? ""
            for item in spec.split(separator: ",") {
                let kv = item.split(separator: "=").map(String.init)
                if kv.count == 2, kv[0] == "place" {
                    return ClipPlacement(rawValue: kv[1]) ?? .playhead
                }
            }
            return .playhead
        }
        return (UserDefaults.standard.string(forKey: "landing.place"))
            .flatMap(ClipPlacement.init(rawValue:)) ?? .playhead
    }
    private static var storedLandingFit: LandingFit {
        guard keepsViewState else {
            let spec = ProcessInfo.processInfo
                .environment["VALTZ_SNAPSHOT_LANDING"] ?? ""
            for item in spec.split(separator: ",") {
                let kv = item.split(separator: "=").map(String.init)
                if kv.count == 2, kv[0] == "fit" {
                    return LandingFit(rawValue: kv[1]) ?? .center
                }
            }
            return .center
        }
        return (UserDefaults.standard.string(forKey: "landing.fit"))
            .flatMap(LandingFit.init(rawValue:)) ?? .center
    }
    private static func storedLanding(_ name: String,
                                      default fallback: Bool) -> Bool {
        guard keepsViewState else {
            let spec = ProcessInfo.processInfo
                .environment["VALTZ_SNAPSHOT_LANDING"] ?? ""
            for item in spec.split(separator: ",") {
                let kv = item.split(separator: "=").map(String.init)
                if kv.count == 2, kv[0] == name { return kv[1] == "on" }
            }
            return fallback
        }
        return UserDefaults.standard.object(forKey: "landing." + name)
            as? Bool ?? fallback
    }
    /// The timeline's rows of layers in view (its ⌃ ⌄), remembered
    /// between launches (not by a scripted snapshot run).
    var timelineRows = AppModel.storedTimelineRows {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(timelineRows,
                                          forKey: Self.timelineRowsKey)
            }
        }
    }
    /// The TRACK VIEW (DESIGN §10a Timeline): the layers laid in tracks,
    /// as a traditional editor shows them -- remembered as the rows are.
    var timelineTracks = AppModel.storedTimelineTracks {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(timelineTracks,
                                          forKey: Self.timelineTracksKey)
            }
        }
    }
    /// The timeline's headers' column, as dragged at its edge: longer
    /// names, or more of the time -- remembered as the rows are.
    var timelineNameWidth = AppModel.storedTimelineNameWidth {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(Double(timelineNameWidth),
                                          forKey: Self.timelineNameWidthKey)
            }
        }
    }
    func setTimelineNameWidth(_ w: CGFloat) {
        let r = TimelineNSView.nameWidthRange
        timelineNameWidth = min(r.upperBound, max(r.lowerBound, w.rounded()))
    }
    private static let timelineNameWidthKey = "view.timelineNameWidth"
    private static var storedTimelineNameWidth: CGFloat {
        let w = keepsViewState
            ? UserDefaults.standard.double(forKey: timelineNameWidthKey) : 0
        let r = TimelineNSView.nameWidthRange
        return w > 0 ? min(r.upperBound, max(r.lowerBound, CGFloat(w)))
                     : TimelineNSView.defaultNameWidth
    }
    private static let timelineTracksKey = "view.timelineTracks"
    private static var storedTimelineTracks: Bool {
        keepsViewState
            && UserDefaults.standard.bool(forKey: timelineTracksKey)
    }
    static let timelineRowRange = 1...12
    private static let timelineRowsKey = "view.timelineRows"
    private static var storedTimelineRows: Int {
        let n = keepsViewState
            ? UserDefaults.standard.integer(forKey: timelineRowsKey) : 0
        return n > 0 ? min(n, timelineRowRange.upperBound) : 3
    }
    /// The timeline's zoom: how many times the whole of it fits (1: all
    /// of it in view).
    var timelineZoom = 1.0
    /// The timeline's SCISSORS: a click on a clip cuts it there.
    var timelineCutting = false
    /// The file panels' folders kept for this session only (an anonymous
    /// one's attachments and exports; FileHistory).
    @ObservationIgnored var sessionPanelFolders: [String: URL] = [:]
    /// Layer folders folded shut, in the Layers section and the timeline
    /// ("<composition>/<folder>"): how they are looked at, not kept.
    var foldedLayerFolders: Set<String> = []
    /// A long prompt stays three rows tall and scrolls, instead of the
    /// box growing with it (to half the window).
    var promptCompact = false
    /// The box was made compact by a tray opening -- Adjust, Crop, Trim,
    /// or the generation card short of room -- not by its own toggle: it
    /// grows back when that tray goes.
    @ObservationIgnored private var compactForPanel = false
    /// The editor's height and, of it, the picture's above the cards --
    /// the stage's slot, or the mark and the room around it -- as last
    /// laid out (SimpleView): what a tray opening would leave it.
    @ObservationIgnored var editorRoom: CGFloat = 0
    /// The composer's width as laid out, the column it is given, and each
    /// drawer's content as laid out (the snapshot summary's `composer=`):
    /// the composer is never wider than its column.
    @ObservationIgnored var composerWidth: CGFloat = 0
    @ObservationIgnored var composerColumn: CGFloat = 0
    @ObservationIgnored var drawerWidths: [String: CGFloat] = [:]
    /// The tray's cards' headers as their scroll view last said (the
    /// summary's `headers=`), and its ‹ › in the window (`headerScroll=`).
    @ObservationIgnored var trayHeaders = "-"
    @ObservationIgnored var trayScrollFrame: CGRect = .null
    @ObservationIgnored var stageRoom: CGFloat = 0
    @ObservationIgnored var markRoom: [Int: CGFloat] = [:]
    var pictureRoom: CGFloat {
        stageVisible ? stageRoom : markRoom.values.reduce(0, +)
    }
    /// The share of the editor's height the picture keeps while the
    /// generation card is open; short of it, the box goes to its three
    /// rows.
    static let pictureShare: CGFloat = 0.3
    /// The person sized the box (its own button) with the generation card
    /// open: the card's room leaves it so until a tray opens or closes.
    @ObservationIgnored private var promptSizeChosen = false
    @ObservationIgnored private var roomCheckQueued = false
    /// IMMERSIVE prompt editing (View › Edit Prompt in Full; PromptStudio):
    /// the prompt the window's height under a toolbar of its own, the
    /// stage a small preview at the top left, the cards put away -- and
    /// several prompts open, as tabs. The ACTIVE tab is the prompt itself
    /// (`prompt`, `promptMarked`, ...); the others wait in `promptTabs`.
    /// Back in the box, the prompt is the tab last open.
    var promptImmersive = false
    /// The editor is being EDITED: something typed (or styled) in it
    /// since it opened. Then a click on an asset only views it in the
    /// small stage, the editor kept; a double-click (to work on it) still
    /// takes the editor away.
    var editorEdited = false
    /// The Prompt Editor's toolbar's foot, in the window: the small stage
    /// keeps a margin under it.
    var editorToolbarBottom: CGFloat = 0
    var promptTabs: [PromptTab] = []
    var activePromptTab = 0
    /// The tab whose name is being typed in its header, if any.
    var renamingPromptTab: UUID?
    /// The prompt box as it was when the editor opened: what it stays when
    /// the editor goes from a do-not-apply tab (closing tabs never
    /// changes it).
    @ObservationIgnored var boxTab: PromptTab?
    /// Markdown drawn as it reads (PromptMarkdown: bold bold, its markers
    /// hidden away from the caret) -- or the text as typed. Kept between
    /// launches.
    var promptMarkdown = UserDefaults.standard
        .object(forKey: "promptMarkdown") as? Bool ?? true {
        didSet { Self.keep(promptMarkdown, as: "promptMarkdown") }
    }
    /// The stage's corners rounded (View › Round Stage Corners) -- or
    /// square, to see a picture's own corners. Kept between launches.
    var roundStageCorners = UserDefaults.standard
        .object(forKey: "roundStageCorners") as? Bool ?? true {
        didSet { Self.keep(roundStageCorners, as: "roundStageCorners") }
    }
    var stageCornerRadius: CGFloat { roundStageCorners ? 10 : 0 }
    /// A view setting kept between launches -- except in a scripted
    /// snapshot run, which saves no choice (as with the language).
    nonisolated static func keep(_ value: Any, as key: String) {
        guard ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] == nil
        else { return }
        UserDefaults.standard.set(value, forKey: key)
    }
    /// The inspector's sections STACKED -- each under a header that folds
    /// it, several open at once, as an image editor's panels -- or one at
    /// a time, picked in its navigation row (the default). Kept between
    /// launches.
    var inspectorStacked = UserDefaults.standard
        .object(forKey: "inspectorStacked") as? Bool ?? false {
        didSet { Self.keep(inspectorStacked, as: "inspectorStacked") }
    }
    /// Stacked, the sections folded to their header. Kept between
    /// launches.
    var inspectorFolded: Set<InspectorTab> = Set(
        (UserDefaults.standard.stringArray(forKey: "inspectorFolded") ?? [])
            .compactMap(InspectorTab.init(rawValue:))) {
        didSet {
            Self.keep(inspectorFolded.map(\.rawValue).sorted(),
                      as: "inspectorFolded")
        }
    }

    /// Stacked, the open sections' shares of the height (each 1 until a
    /// divider between two is dragged; a double-click on one evens them).
    /// Kept between launches.
    var inspectorWeights: [InspectorTab: Double] = Dictionary(
        uniqueKeysWithValues: ((UserDefaults.standard
            .dictionary(forKey: "inspectorWeights") as? [String: Double])
            ?? [:]).compactMap { k, v in
                InspectorTab(rawValue: k).map { ($0, v) }
            }) {
        didSet {
            Self.keep(Dictionary(uniqueKeysWithValues: inspectorWeights.map {
                ($0.key.rawValue, $0.value)
            }), as: "inspectorWeights")
        }
    }
    /// A stacked section's share of the height.
    func inspectorWeight(_ tab: InspectorTab) -> Double {
        max(0.01, inspectorWeights[tab] ?? 1)
    }
    /// Stacked, each open section's height as laid out: what a divider's
    /// drag turns into shares.
    @ObservationIgnored var inspectorHeights: [InspectorTab: CGFloat] = [:]

    /// A section shown: picked -- or, stacked, unfolded.
    func revealInspector(_ tab: InspectorTab) {
        inspectorTab = tab
        if inspectorStacked { inspectorFolded.remove(tab) }
    }

    /// Stacked, a section's header clicked: folded, or open again.
    func toggleInspectorFold(_ tab: InspectorTab) {
        if inspectorFolded.contains(tab) {
            inspectorFolded.remove(tab)
        } else {
            inspectorFolded.insert(tab)
        }
    }
    /// The text view being written in -- the prompt's, or the Prompt
    /// Editor's suggestion beside it: what the toolbar's B / I / U format.
    @ObservationIgnored weak var promptTextView: NSTextView?
    /// The prompt box's own text view (not the suggestion's): what ⌘1 to
    /// ⌘4 put the keyboard in.
    @ObservationIgnored weak var promptBox: NSTextView?

    // Adjustments (simple mode): of the picture on the stage
    /// Applied live to what the stage shows, and RECORDED ON THE IMAGE as
    /// its modifier (core project::Modifier) -- never baked into its
    /// file: they are applied when a file is made from it (Save..., an
    /// export) and, for the picture to edit, when the model receives it
    /// (the result's recipe records them). Layers will come; a set of
    /// adjustments may then apply to one of them only.
    /// For a CLIP on the stage it is what the clip shows at the frame on
    /// screen: its adjustment track's value there (`clipAdjustKeys`).
    var adjustments = ImageAdjustments() {
        didSet {
            if adjustments != oldValue && !keyedStage { renderAdjusted() }
        }
    }
    /// The write of `adjustments` to the asset, a moment after the last
    /// change (a slider drag is many changes).
    private var persistTask: Task<Void, Never>?

    // Crop and trim (simple mode): of what is on the stage
    /// The Crop panel's crop and rotation of the picture on the stage --
    /// like the adjustments, RECORDED ON THE IMAGE as its "crop" modifier
    /// and made real only where pixels leave Valtz. The stage lays it
    /// out live (`stageCropPlacement`).
    /// For a clip, its crop track's value at the frame on screen.
    var crop = CropSpec() {
        didSet { if crop != oldValue && !keyedStage { cropChanged() } }
    }
    /// A CLIP's adjustments and crop are tracks of keyframes (core
    /// media/keyframes.h): it starts with one key at its first frame, and
    /// the values between keys are interpolated linearly. The panels show
    /// and edit the values at the frame on screen.
    var clipAdjustKeys = Keyframes<ImageAdjustments>()
    var clipCropKeys = ClipCrop()
    /// The parts of the look a held Bypass button leaves out of what the
    /// stage shows -- only the showing: nothing recorded changes, and
    /// letting go shows them again.
    var bypassed: Set<KeyTrack> = []
    /// The Color panel's Bypass held: the stage shows the selected layer
    /// without its color mixer, the Adjust panel's values kept (and
    /// Adjust's Bypass keeps the mixer).
    var mixBypassed = false
    /// The Grade panel's Bypass held: the stage shows the selected layer
    /// without its color grade, the other panels' values kept.
    var gradeBypassed = false
    /// The Color panel's TARGET tool (ColorMixer.swift): a press on the
    /// stage reads the colour there and puts its hue's points on the
    /// curves, a drag moves them -- across its saturation, up and down its
    /// luminance, with ⌘ its hue.
    var colorTargeting = false
    /// The hue the target tool's drag works on, marked across the planes
    /// while it lasts.
    var colorTargetHue: Double?
    /// The target tool's drag under way.
    @ObservationIgnored var colorTargetDrag: ColorTargetDrag?
    /// The layer of the picture on the stage that the panels and a
    /// generation work on ("" is the bottom one; core project::Layer).
    var selectedLayer = ""
    /// NO layer selected -- ⌘D on a timeline (deselectLayer) -- on the
    /// composition with this id: nothing marked on the stage before or
    /// after a clip, the panels waiting, a result landing on top. Lapses
    /// when another is on the stage; a layer chosen ends it.
    var layerDeselectedOn: String?
    /// The layers selected in the layer editor (⌘-click adds one): the
    /// selected one among them; two can be merged.
    var selectedLayers: Set<String> = []
    /// The markup toolbar's tool, settings and work in hand.
    let markup = MarkupState()
    /// The inspector's section: the picture's information, or its layers.
    var inspectorTab: InspectorTab = .info
    /// Information › Canvas › Change…: the Canvas Size popover is open.
    var showsCanvasSize = false
    /// Information's sound, intermediate-format and colour-space popovers,
    /// open.
    var showsAudioFormat = false
    var showsIntermediate = false
    var showsColorSpace = false
    @ObservationIgnored private var compositing = false
    @ObservationIgnored private var compositeAgain = false
    /// The scale the next draw asked for meanwhile is made at: the
    /// largest asked (a draw at the picture's size wins over a live one).
    @ObservationIgnored private var compositeAgainScale = 0.0
    /// THE LOOK MOVING -- a slider dragged, the target tool: when it last
    /// changed; whether the stage shows a draw at the viewport's size,
    /// which one at the picture's own replaces once the look rests; and
    /// that rest's wait.
    @ObservationIgnored private var lookMovedAt: CFTimeInterval = 0
    @ObservationIgnored private var stageDrawnSmall = false
    @ObservationIgnored private var lookRestTask: Task<Void, Never>?
    /// A picture without a stack (the Adjust and Color panels' own draw):
    /// one draw at a time, the next at the scale asked meanwhile; and its
    /// picture kept smaller -- by powers of two -- for its live draws.
    @ObservationIgnored private var adjustRendering = false
    @ObservationIgnored private var adjustAgainScale = 0.0
    @ObservationIgnored private var originalLevels:
        (of: ObjectIdentifier, levels: [Int: CGImage])?
    /// A snapshot run's count of the look's draws shown: live ones, ones
    /// at the picture's size, and when the last came (VALTZ_SNAPSHOT_COLOR
    /// `sweep:`).
    @ObservationIgnored var lookDraws = (small: 0, full: 0,
                                         shownAt: CFTimeInterval(0))
    var lookResting: Bool { !stageDrawnSmall && !compositing
                            && !adjustRendering }
    private var clipKeysPersistTask: Task<Void, Never>?
    /// The GUIDES over what the stage shows -- a picture, a clip, a
    /// preview (View › Show Guides). Kept between launches.
    var showsGuides = UserDefaults.standard
        .object(forKey: "showsGuides") as? Bool ?? false {
        didSet { Self.keep(showsGuides, as: "showsGuides") }
    }
    /// Guides set by hand, by the asset they were set on (in its pixels);
    /// any other's are the thirds. The project's view state keeps them
    /// ("guides"): saved with it.
    var guideSets: [String: GuideSet] = [:]
    /// Where what the guides measure lies on the stage's card (points
    /// from its top left): the picture's canvas, as zoomed and panned.
    var stageCanvasRect: CGRect?
    /// Where a ZOOMED clip's frame lies on the card (points from its top
    /// left); nil while it is fitted -- the card, as the player fits it.
    var stageVideoRect: CGRect?
    /// A guide whose number is being typed over (GuideMarks) -- its
    /// triangle then dragged, `guideDragging`, meanwhile.
    var guideEditing: GuideRef?
    var guideDragging: GuideRef?
    /// Markup moved snaps to the guides (the markup toolbar's magnet).
    /// Kept between launches.
    var snapsToGuides = UserDefaults.standard
        .object(forKey: "snapsToGuides") as? Bool ?? false {
        didSet { Self.keep(snapsToGuides, as: "snapsToGuides") }
    }
    /// Each picture to edit's crop, by file, as `baseAdjustments`.
    @ObservationIgnored
    private var baseCrops: [String: CropSpec] = [:]
    private var cropPersistTask: Task<Void, Never>?
    /// The selected layer's MARKS in what it shows (DESIGN §6a: a layer's
    /// time) -- in its source's own frames, a sound's milliseconds.
    var trim = TrimSpec() {
        didSet { if trim != oldValue { scheduleTrimPersist() } }
    }
    /// Where the selected layer STARTS on the timeline, in its frames.
    var trimOffset = 0 {
        didSet { if trimOffset != oldValue { scheduleTrimPersist() } }
    }
    /// The selected layer's SPEED and SOUND (DESIGN §6a) -- the Trim
    /// panel's rows -- keyed from its own start as its look is; and its
    /// pitch following its speed (a tape's) or held.
    var layerSpeed = Keyframes<LayerSpeed>() {
        didSet { if layerSpeed != oldValue { scheduleTrimPersist() } }
    }
    var layerSound = Keyframes<LayerSound>() {
        didSet { if layerSound != oldValue { scheduleTrimPersist() } }
    }
    var pitchFollowsSpeed = false {
        didSet {
            if pitchFollowsSpeed != oldValue { scheduleTrimPersist() }
        }
    }
    /// Its reverb's room -- pre-delay and size, the layer's own, not
    /// keyed (the Audio panel's).
    var layerRoom = ReverbRoom() {
        didSet { if layerRoom != oldValue { scheduleTrimPersist() } }
    }
    /// Its field -- bass mono and crossfeed, the layer's own, not keyed
    /// (the Audio panel's Space).
    var layerField = SoundField() {
        didSet { if layerField != oldValue { scheduleTrimPersist() } }
    }
    private var trimPersistTask: Task<Void, Never>?
    /// The frame the clip on the stage shows (its player reports it).
    var videoFrame = 0
    /// File › Insert Valtz Mark being drawn (insertValtzMark): the menu
    /// item off meanwhile.
    var insertingMark = false
    /// The page of the still on the stage it shows and the panels work on,
    /// from 0 (DESIGN §6a).
    var stagePage = 0
    /// Asks the stage's player to show a frame. Only the clip on the
    /// stage when it was sent takes it: putting another there clears it
    /// (`forgetVideoCommand`).
    var videoCommand: VideoCommand?
    /// The last command's token: counted on through a session's reset
    /// and a cleared command, so a player that took one never mistakes a
    /// new one for it.
    @ObservationIgnored private var videoCommandSerial = 0
    /// The stage's player's rate, as it reports it (0 is paused).
    var videoRate: Float = 0
    /// Its sound off, as it reports it (the transport's mute button).
    var videoMuted = false
    /// The layers the Trim panel's values and the keyed tracks were read
    /// from (loadTrim, loadClipTracks): written back onto that layer only.
    @ObservationIgnored var trimLayer: String?
    @ObservationIgnored var clipTracksLayer: String?
    /// The Trim panel's values as loaded: only what has changed in the
    /// panel since is written back (persistTrim).
    @ObservationIgnored private var trimLoaded = TrimValues()
    /// The last frame of the clip on the stage, as its player knows it.
    var videoLastFrame: Int?
    /// The latest result as generated, before adjustments.
    private var stageOriginal: CGImage?
    /// The picture to edit as read, before adjustments (on the stage while
    /// `stageBaseURL` is set).
    private var stageBaseOriginal: CGImage?
    /// Each picture to edit's adjustments, by file: what Start lays on it.
    /// Not observed -- read at Start, and when the picture returns to the
    /// stage.
    @ObservationIgnored
    private var baseAdjustments: [String: ImageAdjustments] = [:]
    /// Its asset: what share and the inspector act on in simple mode.
    private(set) var stageAssetId: String?
    /// What a generated clip's landing put on the stage (the clip, or
    /// the composition it went into): muted or not, as Settings › General
    /// › Generations say.
    var landedClip: String?
    /// What the stage's player starts playing BY ITSELF (DESIGN §10a):
    /// a generated clip landing in the editor's sight, as Settings ›
    /// General › Generations say, and an asset PREVIEWED -- viewed from
    /// Assets, a made clip's Show on Stage -- each once, as its player is
    /// made (`stageAutoplayed`). Anything else put on the stage waits,
    /// still, and so does the stage made again: the Log or the Atlas left,
    /// the Prompt Editor opened or shut. Every player made played, so
    /// coming back from the Log started the timeline (2026-11-02).
    private(set) var autoplayAsk: String?
    var stageAutoplay: Bool {
        autoplayAsk != nil && autoplayAsk == stageAssetId
    }
    /// `id` -- about to be on the stage -- played as its player is made.
    func askAutoplay(_ id: String?) {
        autoplayAsk = id
    }
    /// The stage's player started as it was asked: asked no more.
    func stageAutoplayed() {
        autoplayAsk = nil
    }
    /// The stage's player taken out of the window, showing `id` at
    /// `frame`: one made for it again -- the editor back from the Log,
    /// the Prompt Editor's small stage -- is put there, paused.
    func stagePlayerGone(_ id: String?, frame: Int) {
        guard let id, id == stageAssetId, stage.video != nil else { return }
        // Stopped with it: its rate never said so (the transport read
        // playing while the Log was up).
        videoRate = 0
        sendVideo(.seek(frame))
    }
    var stageMuted: Bool {
        landedClip == stageAssetId && autoplaysNewClips && mutesNewClips
    }
    /// Where the CURRENT STATE shows -- the result as it is now (adjusted,
    /// its stack composed), or the picture to edit: A, B after a swap,
    /// nil while history states hold both sides (it is then kept aside,
    /// drawn as it changes, and Return to Current brings it back).
    private(set) var currentSlot: StageSlot? = .a
    @ObservationIgnored private var currentAside: (image: CGImage,
                                                   fit: CanvasFit,
                                                   label: String,
                                                   surface: IOSurface?)?
    /// The canvas the compare lines its pictures up on: the current
    /// state's pixel grid, kept while history states hold both sides.
    @ObservationIgnored private var stageCanvas: CGSize?
    /// The generation history, oldest first (core project::HistoryEntry).
    private(set) var history: [HistoryEntryDTO] = []
    /// The COMPARE is on: B beside A, and its controls under the stage --
    /// while B holds a picture, or turned on by hand with B still empty
    /// (to drop one there). A result fills B only when it changes what was
    /// there -- an edit, a new take over a picture in its layer -- not
    /// when it goes onto a layer of its own; the title bar's compare
    /// button turns it on and off, and a picture put in A or B turns it
    /// on.
    var compareOn: Bool { stage.b != nil || compareEngaged }
    /// Turned on by hand (its button), B or not.
    private(set) var compareEngaged = false
    /// B while the compare is off: what turning it on brings back.
    @ObservationIgnored private var parkedB: ParkedSide?
    private var adjustTask: Task<Void, Never>?

    // Assistant
    var enhanceJob: String?
    /// The suggestion as far as the assistant has written it (the core's
    /// assist.partial), shown while it writes; `enhanced` once it is done.
    var enhanceDraft = ""
    /// The tab the running suggestion is for (nil: the box, no tabs).
    var enhanceTab: UUID?
    /// The model the running suggestion is written for.
    var enhanceFor = ""
    var enhanced: EnhancedPrompt?

    // Jobs
    var jobs: [String: JobInfo] = [:]
    /// Exports running, and where each one goes.
    private var exportJobs: [String: URL] = [:]
    /// A clip's export, shown on the stage while it runs -- a long one is
    /// minutes, an hour's clip many: the frames it writes, small, as they
    /// go (a generation's preview), its progress and Stop. The stage is
    /// left as it was under it, and is there again when the export ends.
    /// (Going between the two while it runs is for later.)
    struct ExportShow {
        var job: String
        var file: String        // the destination's name
        var preview: CGImage?
        var started = Date.now
        /// When it should end, by the core's estimate; nil before one.
        var ends: Date?
    }
    var exportShow: ExportShow?
    /// The task the STAGE WATCHES -- its preview, its phase and time; nil
    /// while the stage shows anything else (the task runs on: Assets
    /// lists it, T0, T1, ...; a click there watches it again).
    var generationJob: String?
    /// The stage FOLLOWS THE QUEUE (DESIGN §3a): from a Start on it
    /// watches the generation running now -- the one ahead of those queued
    /// after it, then each as it starts -- until something else is put on
    /// the stage (`putOnStage`: an asset set active or viewed, a project
    /// opened), which it then keeps. Watching the newest, queued, it
    /// showed no preview until the queue had drained to it.
    @ObservationIgnored var followsQueue = false
    /// The task Start began last: its prompt, captured, is the box's.
    @ObservationIgnored private var lastBegun: String?
    /// The TASK QUEUE (DESIGN §3a): this project's generations, upscales
    /// and exports, in the order they run -- the core's list.
    var tasks: [TaskDTO] = []
    /// What the app keeps of each task it started (TaskContext), by job.
    @ObservationIgnored private var taskContexts: [String: TaskContext] = [:]
    /// When Start began it, and whether it makes a clip.
    var generationStarted: Date?
    /// When the running generation should end, by the core's estimate
    /// (JobPhase.left): nil until a count has passed 5%. Kept between
    /// events that carry none.
    var generationEnds: Date?
    /// What the running generation makes: a picture, a clip or a song.
    var generationKind: Modality = .image
    var generationIsClip: Bool { generationKind == .video }
    var liveStep = 0
    var liveSteps = 0
    /// A clip refined after its preview (MAGI-2's): the refine's steps,
    /// after the preview's `liveSteps`; 0 for none.
    var liveRefineSteps = 0
    /// The stage's words over a live preview: its step of the preview's
    /// own, and -- a refined clip's -- the refine's to come.
    var liveStepLabel: String {
        Self.stepLabel(liveStep, of: liveSteps, refine: liveRefineSteps)
    }

    /// "Step 3 of 8"; a refined clip's "..., then 5 refine steps".
    static func stepLabel(_ step: Int, of steps: Int,
                          refine: Int) -> String {
        let s = String(step), n = String(steps)
        guard refine > 0 else {
            return String(localized: "Step \(s) of \(n)")
        }
        let r = String(refine)
        return String(localized: "Step \(s) of \(n), then \(r) refine steps")
    }

    /// The words over a task's live preview, as the editor's stage says
    /// them over the one it watches -- by the asset it makes (Gen's tile
    /// being made, each task its own): a regenerated clip's decoded draft
    /// "Low resolution pass", a refine's "Refining · step 2 of 5", else
    /// the preview's step; "" before any step.
    func previewStepLabel(asset: String) -> String {
        guard let job = tasks.first(where: {
            $0.asset == asset || ($0.assets ?? []).contains(asset)
        })?.job, let ctx = taskContexts[job] else { return "" }
        if ctx.clip?.draft == true {
            return String(localized: "Low resolution pass")
        }
        if let ph = jobs[job]?.phase, ph.phase == "refine", ph.steps > 0 {
            let d = String(ph.step), n = String(ph.steps)
            return String(localized: "Refining · step \(d) of \(n)")
        }
        guard ctx.steps > 0 else { return "" }
        return Self.stepLabel(ctx.step, of: ctx.steps,
                              refine: ctx.refineSteps)
    }

    var stage = ViewerState()
    /// Simple mode shows no result area until the first preview arrives.
    var stageVisible = false
    /// A finished clip plays again and again (the bar under the stage),
    /// rather than once.
    var loopClips = false
    /// Bumped to play the mark's light sweep once (MarkView).
    var markSweep = 0
    /// The screens whose mark has swept since the launch: the editor's,
    /// Gen's and the trainer's empty stages, each once.
    private var startupSweepsDone: Set<String> = []
    private var lastStageResult: (image: CGImage, label: String)?

    /// The notice floating over the composer (SimpleView's NoticeCapsule):
    /// what just happened, a warning, or an error -- for a few seconds.
    var notice: Notice?
    /// Its words (the snapshot hooks' `banner=`); set nil, it goes.
    var banner: String? {
        get { notice?.text }
        set { notice = newValue.map { Notice(text: $0) } }
    }

    /// An upscale running (Render Upscaled, the Crop panel): its job.
    var upscaleJob: String?
    /// Render Interpolated's job (DESIGN §4u): the layer's clip at the
    /// rate its timeline shows it, by RIFE.
    var interpolateJob: String?

    /// The active layer's source, when it is a clip or a picture.
    private var activeLayerSource: AssetDTO? {
        guard let id = stageStack?.layerStack
                .first(where: { $0.id == activeLayer })?.source else {
            return nil
        }
        return asset(id: id)
    }

    /// The Crop panel offers to RENDER UPSCALED (DESIGN §4f): the layer
    /// shows a clip scaled up at one size -- one key at most -- and an
    /// upscaler for clips runs here (the asset operation's take).
    var canUpscaleLayer: Bool {
        guard let src = activeLayerSource, !src.isDrawn,
              operation("upscale")?.take(src.kind)?.ready == true
        else { return false }
        if keyedStage && clipCropKeys.place.keys.count > 1 { return false }
        return abs(crop.scaleX) > 1.001 || abs(crop.scaleY) > 1.001
    }

    /// Scaled up at one size, but what the layer shows is a COMPOSITION:
    /// an upscaler restores one picture or clip, so it is made flat first
    /// (Flatten First), then upscaled.
    var upscaleNeedsFlatten: Bool {
        guard let src = activeLayerSource, src.isDrawn,
              operation("upscale")?.take(src.kind)?.ready == true
        else { return false }
        if keyedStage && clipCropKeys.place.keys.count > 1 { return false }
        return abs(crop.scaleX) > 1.001 || abs(crop.scaleY) > 1.001
    }
    /// The layer's composition being made flat (Flatten First).
    var flatteningLayer = false
    var activeLayerSourceName: String { activeLayerSource?.name ?? "" }

    /// Flatten First: the layer's composition made flat and shown in its
    /// place, its marks, look and placement kept -- then it can be
    /// upscaled. Off the main thread: a long timeline is encoded.
    func flattenLayerForUpscale() {
        guard let core, let projectId, let stack = stageStack,
              !flatteningLayer else { return }
        persistCrop()
        if clipOnStage { persistClipTracks() }
        let target = composedTarget(stack.id)
        let layer = activeLayer
        withAnimation(Self.motion) { flatteningLayer = true }
        Task { @MainActor [weak self] in
            let r = await Task.detached {
                core.layerOp(project: projectId, asset: target, "flatten",
                             layer: layer)
            }.value
            guard let self else { return }
            withAnimation(Self.motion) { self.flatteningLayer = false }
            if !r.ok {
                self.flash(r.message, level: .error)
                return
            }
            self.layersChanged()
            self.selectLayer(layer)
            self.flash(String(localized: "Flattened: the layer shows a flat copy, which can be upscaled"))
        }
    }

    /// The size the upscale makes: the source's times the scale, even.
    var upscaleTarget: (width: Int, height: Int)? {
        guard let src = activeLayerSource, let w = src.info?.frame.w,
              let h = src.info?.frame.h, w > 0, h > 0 else { return nil }
        func even(_ v: Double) -> Int { max(2, Int((v / 2).rounded()) * 2) }
        return (even(Double(w) * max(1, abs(crop.scaleX))),
                even(Double(h) * max(1, abs(crop.scaleY))))
    }

    /// Render Upscaled: the layer's clip at its scale, by the upscaler; the
    /// layer then shows the result at scale 1 -- the asset operation
    /// "upscale" on the layer (DESIGN §4j).
    func upscaleLayer() {
        guard let stack = stageStack, upscaleJob == nil else { return }
        persistCrop()
        if clipOnStage { persistClipTracks() }
        guard let r = runOperation("upscale", on: composedTarget(stack.id),
                                   layer: activeLayer),
              r.ok, let job = r.job else { return }
        withAnimation(Self.motion) {
            upscaleJob = job
            memoryFailure = nil
        }
    }

    func stopUpscale() {
        if let job = upscaleJob { cancel(job: job) }
    }

    /// "Restoring detail · 34%" once the frames come out; restoring, in
    /// words, while the first group is made.
    var upscaleCaption: String {
        guard let job = upscaleJob, let p = jobs[job]?.phase else {
            return String(localized: "Preparing…")
        }
        return p.phase == "restore" ? p.caption(kind: .video)
            : String(localized: "Restoring detail…")
    }

    /// How far, as the caption counts it -- the restoring's own; nil
    /// (the bar going to and fro) only while the caption counts nothing.
    var upscaleFraction: Double? {
        guard let job = upscaleJob, let p = jobs[job]?.phase,
              p.phase == "restore" else { return nil }
        return p.fraction
    }

    /// The last generation refused for lack of memory: what it asked for
    /// and what to change (MemoryFailure), shown over the prompt until
    /// dismissed or the next Start.
    var memoryFailure: MemoryFailure?

    /// A setting to change for the clip to fit, highlighted while it is
    /// still at (or past) what failed: lowered, it is no longer marked.
    var suggestsShorterClip: Bool {
        guard let f = memoryFailure, let s = f.seconds,
              activeModality == .video else { return false }
        return Double(clipFrames) / clipFPS >= s - 0.01
    }
    var suggestsSmallerSize: Bool {
        guard let f = memoryFailure, let w = f.width, let h = f.height
        else { return false }
        let d = dimensions
        return d.width * d.height >= w * h
    }
    var suggestsFewerReferences: Bool {
        guard let f = memoryFailure, let n = f.references, n > 0
        else { return false }
        return promptAttachments.filter(\.isMedia).count >= n
    }

    /// The upscaler the memory card says to read a quarter of the size
    /// with, still reading its clip's own (Settings › Upscaling).
    var suggestsReadingAQuarter: Bool {
        guard let id = memoryFailure?.readQuarterOf,
              let u = upscalers.first(where: { $0.id == id }) else {
            return false
        }
        return (u.info.tuning.choices["read_at"] ?? "source") != "quarter"
    }

    /// The memory card's suggestion taken: that upscaler reads a quarter
    /// of the size shown from now on, as Settings › Upscaling would set it.
    func readAQuarter(_ id: String) {
        setUpscaleOption(id, "read_at", "quarter")
    }

    /// A row of the generation card the memory card points at.
    func memorySuggests(_ row: String) -> Bool {
        switch row {
        case SettingsRow.length: suggestsShorterClip
        case SettingsRow.size: suggestsSmallerSize
        default: false
        }
    }

    /// The memory card's suggestion: the generation card opened on it.
    func showMemorySuggestion() {
        withAnimation(Self.motion) { openPanel = .generate }
    }

    func dismissMemoryFailure() {
        withAnimation(Self.motion) { memoryFailure = nil }
    }
    var log: [LogLine] = []
    var showModels = false

    private var intentTask: Task<Void, Never>?
    private var bannerTask: Task<Void, Never>?

    /// Every state change the user sees. `VALTZ_ANIMATION_SCALE` (a dev
    /// knob) slows it down, to inspect or snapshot a transition midway.
    static let motion = Animation.smooth(duration: 0.45 * animationScale)
    static let animationScale = ProcessInfo.processInfo
        .environment["VALTZ_ANIMATION_SCALE"].flatMap(Double.init) ?? 1

    /// A window's model (EditorWindows): the process's one core, its
    /// events handed over by EditorWindows; `opening` what the window
    /// shows first -- a project that cannot be opened or made, an
    /// anonymous session in its place.
    init(opening: EditorWindows.Opening, createIfMissing: Bool = false) {
        let svc = EditorWindows.shared.core
        core = svc
        monitor = MachineMonitor(core: svc)
        guard let svc else {
            startupError = CoreService.createError
            return
        }
        engine = svc.engine
        refreshMachine()
        watchTextFocus()
        switch opening {
        case .anonymous:
            break
        case .open(let path):
            // createIfMissing: dev / test runs (VALTZ_DEFAULT_PROJECT).
            openProject(path: path, createIfMissing: createIfMissing)
        case .create(let url):
            createProject(at: url)
        }
        if projectId == nil { startAnonymousSession() }
    }

    /// Quit, and open again -- a language change takes effect at launch.
    /// The new Valtz starts once this one has gone: at launch it clears
    /// what a session left behind, which would be this one's still.
    func relaunch() {
        let pid = ProcessInfo.processInfo.processIdentifier
        let p = Process()
        p.executableURL = URL(fileURLWithPath: "/bin/sh")
        p.arguments = [
            "-c",
            "while /bin/kill -0 \(pid) 2>/dev/null; do /bin/sleep 0.2; done; "
                + "/usr/bin/open \"$0\"",
            Bundle.main.bundleURL.path,
        ]
        do {
            try p.run()
        } catch {
            flash(String(localized: "Could not restart Valtz: \(error.localizedDescription)"), level: .error)
            return
        }
        NSApp.terminate(nil)
    }

    /// Quitting would delete what this session has made (an anonymous
    /// session lives only while Valtz runs).
    var quitLosesWork: Bool { isAnonymous && !assets.isEmpty }

    // MARK: - Machine and models

    func refreshMachine() {
        guard let core else { return }
        hardware = DTO.decode(HardwareInfo.self, core.hardwareJSON())
        capabilities = DTO.decode([CapabilityStatus].self,
                                  core.capabilitiesJSON()) ?? []
        catalog = DTO.decode([CatalogModel].self, core.catalogJSON()) ?? []
        paths = DTO.decode(PathsInfo.self, core.pathsJSON())
        refreshLocations()
        auto = DTO.decode([String: [String: AutoChoice]].self,
                          core.autoJSON()) ?? [:]
        capabilityTree = DTO.decode(CapabilityTree.self,
                                    core.capabilityTreeJSON())
        helpers = DTO.decode(HelperList.self, core.assistantsJSON())
        (upscalers, upscalerKinds) = core.upscaleSettings()
        (interpolators, interpolatorPick) = core.interpolateSettings()
        assetOperations = core.assetOperations()
        agentSettings = DTO.decode(AgentSettings.self,
                                   core.agentSettingsJSON())
        reloadFleet()
        // A chosen model that went away (deleted, moved) gives way to Auto.
        if !modelChoice.isEmpty,
           !modelOptions(for: activeModality).contains(where: {
               $0.model == modelChoice
           }) {
            modelChoice = ""
        }
    }

    /// What runs -- here, or on a fleet member (DESIGN §11) -- read
    /// again: the capabilities, the models, Auto's picks.
    func refreshRunnable() {
        guard let core else { return }
        capabilities = DTO.decode([CapabilityStatus].self,
                                  core.capabilitiesJSON()) ?? capabilities
        catalog = DTO.decode([CatalogModel].self, core.catalogJSON())
            ?? catalog
        auto = DTO.decode([String: [String: AutoChoice]].self,
                          core.autoJSON()) ?? auto
        assetOperations = core.assetOperations()
    }

    /// Auto's pick for `op` ("generate" | "edit") in the modality; "" when
    /// nothing runs here.
    func autoPick(_ op: String, _ m: Modality? = nil) -> String {
        auto[(m ?? activeModality).rawValue]?[op]?.chosen ?? ""
    }

    /// Auto's pick for `op` is downloading: its job waits for it.
    func autoWaits(_ op: String, _ m: Modality? = nil) -> Bool {
        auto[(m ?? activeModality).rawValue]?[op]?.waits == true
    }

    /// The modality Start makes: the card's Create row.
    var activeModality: Modality { modality }

    /// The models the field offers for a modality: installed (or
    /// downloading -- a job asked of one waits for it), fitting this Mac,
    /// in the core's ranking -- for pictures, the ones that make or edit
    /// them; for clips, the video models.
    func modelOptions(for m: Modality) -> [ModelOption] {
        // Clips: the models that make one from words or a picture
        // (Ref2VA's references have no graph yet).
        let caps = switch m {
        case .image: ["text-to-image", "image-edit"]
        case .video: ["text-to-video", "image-to-video",
                      "reference-to-video", "make-refmod"]
        case .audio: ["text-to-audio", "text-to-speech"]
        case .procedural, .agent: [String]()
        }
        // A quantized variant is its source, listed once by the source's
        // name: Favor picks which file runs (Fast and Med the 8-bit pack).
        var seen = Set<String>()
        var out: [ModelOption] = []
        for c in caps {
            for var o in capability(c)?.options ?? []
            where (o.state == "installed" || o.downloading == true)
                && o.fits {
                let base = baseModel(o.model)
                guard !seen.contains(base) else { continue }
                seen.insert(base)
                if base != o.model {
                    o.model = base
                    o.name = catalog.first { $0.id == base }?.name ?? o.name
                }
                out.append(o)
            }
        }
        return out
    }

    /// The model a quantized variant was made from (catalog `quantize`);
    /// any other, itself.
    func baseModel(_ id: String) -> String {
        guard let from = catalog.first(where: { $0.id == id })?
            .quantizeFrom, !from.isEmpty else { return id }
        return from
    }

    /// The model that runs when Start generates (no pictures to edit).
    var imageModel: String {
        modelChoice.isEmpty ? baseModel(autoPick("generate")) : modelChoice
    }

    /// The model that runs when Start edits: Auto's edit pick, or the
    /// chosen model if it can edit ("" if it cannot -- the pictures are
    /// then compare-only).
    var editModel: String {
        if modelChoice.isEmpty { return baseModel(autoPick("edit")) }
        return installedEditModels.contains { $0.model == modelChoice }
            ? modelChoice : ""
    }

    /// The model Start runs now.
    var runningModel: String {
        // The intro's tour showing a model's Tune panel, downloaded or
        // not (MiniMax H3 FL2VA's): its demo window's alone.
        if let t = tourModel { return t }
        if activeModality == .audio { return audioModel }
        if controlItem != nil { return controlModel }
        if usesReferences { return videoReferenceModel }
        return willEdit ? editModel : imageModel
    }

    /// The voice speech is spoken in (DESIGN §4g): the row's first sound,
    /// else its first clip -- whose sound it is. None: a voice of the
    /// model's own.
    var speechVoice: PromptAttachment? {
        promptAttachments.first { $0.kind == "audio" }
            ?? promptAttachments.first { $0.kind == "video" }
    }

    /// The model the Audio tab runs: the one chosen, else Auto's -- its
    /// speech list when the row holds a voice to speak in, as the core
    /// picks it.
    var audioModel: String {
        if !modelChoice.isEmpty { return modelChoice }
        let speech = baseModel(autoPick("edit", .audio))
        if speechVoice != nil, !speech.isEmpty { return speech }
        return baseModel(autoPick("generate", .audio))
    }

    /// The Audio tab SPEAKS: the model it runs reads words aloud
    /// (MOSS-TTS), rather than singing a song.
    var speaks: Bool {
        activeModality == .audio
            && catalog.first { $0.id == audioModel }?.capabilities
                .contains("text-to-speech") == true
    }

    /// Speech's Length as the brief says it: "about 10 s", or "Auto
    /// length" -- as long as the words take.
    var speechLengthText: String {
        guard let s = speechSeconds else {
            return String(localized: "Auto length")
        }
        return String(localized: "about \(String(s)) s")
    }

    /// What the Voice row says: the row's voice, or a voice of its own.
    var speechVoiceText: String {
        if speechSpeakers > 1 { return speechVoicesText }
        guard let v = speechVoice else {
            return String(localized: "Its own: put a sound in the prompt to speak in its voice")
        }
        return Self.voiceName(v)
    }

    /// The tray's word for a script's voices: "2 voices".
    var speechVoicesSummary: String {
        let n = min(speechVoices.count, speechSpeakers)
        switch n {
        case 0: return String(localized: "Its own voices")
        case 1: return String(localized: "1 voice")
        default: return String(localized: "\(n) voices")
        }
    }

    /// How many voices the speech model reads one text in: Drama 3's
    /// speakers, else one.
    var speechSpeakers: Int {
        catalog.first { $0.id == audioModel }?.speakers ?? 1
    }

    /// Whether the speech model is paced to a length asked for (MOSS-TTS;
    /// Drama 3 decides its own).
    var speechTakesLength: Bool {
        catalog.first { $0.id == audioModel }?.speechLength ?? true
    }

    /// A script's voices, speaker 0 first, as the core takes them: the
    /// voice (the row's first sound, else its first clip), then every
    /// other sound or clip in the row.
    var speechVoices: [PromptAttachment] {
        let rest = promptAttachments.filter {
            ($0.kind == "audio" || $0.kind == "video")
                && $0.id != speechVoice?.id
        }
        return (speechVoice.map { [$0] } ?? []) + rest
    }

    /// The Voices row of a model of several speakers: each voice, by the
    /// speaker it is.
    private var speechVoicesText: String {
        let voices = speechVoices.prefix(speechSpeakers)
        guard !voices.isEmpty else {
            return String(localized: "Its own: put sounds in the prompt -- one a speaker, in order -- to speak in their voices")
        }
        return voices.map(Self.voiceName).joined(separator: ", ")
    }

    private static func voiceName(_ v: PromptAttachment) -> String {
        let name = v.url.deletingPathExtension().lastPathComponent
        return v.kind == "video"
            ? String(localized: "\(name)'s sound") : name
    }

    /// The model a clip from references runs: the chosen one, if it reads
    /// references, else Auto's video edit pick (MiniMax H3 Ref2VA); ""
    /// when none can.
    /// The RefMod maker chosen under Video (catalog `make-refmod`, DESIGN
    /// §4s): Start makes a RefMod of the row's pictures, clips and sounds,
    /// not a clip -- the words, if any, its description.
    var makesRefMod: Bool {
        activeModality == .video && !modelChoice.isEmpty
            && catalog.first(where: { $0.id == modelChoice })?.capabilities
                .contains("make-refmod") == true
    }

    var videoReferenceModel: String {
        if !modelChoice.isEmpty,
           catalog.first(where: { $0.id == modelChoice })?.capabilities
               .contains("reference-to-video") == true {
            return modelChoice
        }
        return autoPick("edit", .video)
    }

    /// A model CHOSEN for a clip that reads no references (MiniMax H3
    /// FL2VA): it runs whatever the row holds -- never Auto's Ref2VA in
    /// its place. Its pictures are the clip's keyframes (`keyframes`);
    /// the rest of the row it does not read.
    var videoChoicePinned: Bool {
        activeModality == .video && !modelChoice.isEmpty && !makesRefMod
            && catalog.first(where: { $0.id == modelChoice })?.capabilities
                .contains("reference-to-video") == false
    }

    /// The model a clip FOLLOWING A CONTROL CLIP runs (catalog
    /// `controlnet`: FL2VA's ControlNet): the one chosen, if it follows
    /// one, else Auto's clip-from-words pick, if it does; "" for none.
    var controlModel: String {
        let id = modelChoice.isEmpty ? autoPick("generate", .video)
                                     : modelChoice
        let cn = catalog.first { $0.id == id }?.controlnet ?? ""
        return cn.isEmpty ? "" : id
    }

    /// The row's clip marked CONTROL CLIP: the new clip follows it -- its
    /// edges, depth or pose -- cut to the clip's length by the core, and
    /// is made from the words alone. Nil where no model follows one.
    var controlItem: PromptAttachment? {
        guard activeModality == .video, !makesRefMod,
              !controlModel.isEmpty else { return nil }
        return promptAttachments.first { $0.control && $0.kind == "video" }
    }

    /// A row item's menu offers Control Clip: a clip, under Video, where
    /// the model Start would run for it follows one.
    func offersControl(_ item: PromptAttachment) -> Bool {
        activeModality == .video && item.kind == "video" && !makesRefMod
            && !controlModel.isEmpty
    }

    /// The clip marked -- or unmarked -- as the one the new clip follows:
    /// one at a time, so marking it lets any other go.
    func toggleControl(_ id: UUID) {
        guard let i = promptAttachments.firstIndex(where: { $0.id == id }),
              promptAttachments[i].kind == "video" else { return }
        let on = !promptAttachments[i].control
        withAnimation(Self.motion) {
            for j in promptAttachments.indices {
                promptAttachments[j].control = false
            }
            promptAttachments[i].control = on
            if on {
                promptAttachments[i].continues = false
            }
        }
        // Custom offers its strength only beside one.
        refreshTuning()
        if on, promptAttachments.contains(where: {
            $0.isMedia && $0.id != id
        }) {
            flash(String(localized: "A clip following a control clip is made from the words alone: the rest of the row is left out."), level: .info)
        }
    }

    /// The control clip's length as it is cut: the clip's, in seconds.
    var controlCutSeconds: Double {
        Double(clipFrames) / max(1, clipFPS)
    }

    /// The pictures a clip opens and ends on (FL2VA's keyframes): the
    /// one marked to edit -- or, with such a model chosen, the row's
    /// first picture not marked otherwise -- and, for a model that ends
    /// on one, the picture marked LAST, else the next unmarked one after
    /// a first. Marked last with none to open on, the clip ends on it
    /// alone (L2VA, vpipe 4a4a1f3a). Nil when the clip is made from
    /// words or from references.
    var keyframes: (first: PromptAttachment?, last: PromptAttachment?)? {
        guard activeModality == .video, !usesReferences, opensOnPicture,
              controlItem == nil
        else { return nil }
        let pics = promptAttachments.filter { $0.kind == "image" }
        let ends = runningModelInfo?.lastFrame == true
        // Continued through a clip's end, it opens on that clip's tail:
        // a picture marked LAST alone is a keyframe -- beside references
        // (FL2VA's), the rest of the pictures.
        if guidedContinuation != nil {
            guard ends, readsReferencesBeside,
                  let last = pics.first(where: { $0.keyframe == .last })
            else { return nil }
            return (nil, last)
        }
        let free = { (p: PromptAttachment) in
            !p.isBase && (p.keyframe == nil || (!ends && p.keyframe == .last))
        }
        let first = pics.first(where: \.isBase)
            ?? (videoChoicePinned ? pics.first(where: free) : nil)
        let last: PromptAttachment? = !ends ? nil
            : pics.first { $0.keyframe == .last && !$0.isBase }
                ?? first.flatMap { f in
                    pics.first { free($0) && $0.id != f.id }
                }
        guard first != nil || last != nil else { return nil }
        return (first, last)
    }

    /// What `item` is to the clip as Start makes it -- its first frame,
    /// its last, or neither -- while the person may say (a chosen model
    /// that opens on pictures: `offersKeyframeRoles`); nil otherwise.
    func keyframeRole(_ item: PromptAttachment) -> KeyframeRole? {
        guard offersKeyframeRoles, item.kind == "image" else { return nil }
        let k = keyframes
        return item.id == k?.first?.id ? .first
            : item.id == k?.last?.id ? .last : .neither
    }

    /// The row's pictures can be said to be a clip's first frame, its
    /// last, or neither: a model CHOSEN that opens on pictures (FL2VA),
    /// which reads nothing else of the row.
    var offersKeyframeRoles: Bool { videoChoicePinned && opensOnPicture }

    /// A model CHOSEN that reads the row's pictures as REFERENCES beside
    /// its keyframes (FL2VA, as Ref2VA reads them -- zero-shot: catalog
    /// `references.with_keyframes`). A picture that is no keyframe is one
    /// of them.
    var readsReferencesBeside: Bool {
        videoChoicePinned && runningModelInfo?.referencesBeside == true
    }

    /// The row's pictures FL2VA reads as references: those that are not
    /// its first or last frame, in the row's order.
    var besideReferences: [PromptAttachment] {
        guard readsReferencesBeside, controlItem == nil else { return [] }
        let k = keyframes
        return promptAttachments.filter {
            $0.kind == "image" && $0.id != k?.first?.id
                && $0.id != k?.last?.id
        }
    }

    /// The SOUND a chosen model makes the clip to (catalog `audio_guide`:
    /// FL2VA) -- the row's first sound: pinned over the clip, lips
    /// following a voice, and kept as its sound. None beside a clip
    /// continued through its end (it keeps that clip's).
    var audioGuideItem: PromptAttachment? {
        guard videoChoicePinned, runningModelInfo?.audioGuide == true,
              guidedContinuation == nil, controlItem == nil
        else { return nil }
        return promptAttachments.first { $0.kind == "audio" }
    }

    /// FL2VA opening on a picture beside references: zero-shot, its first
    /// frame keeps the subject but not always the scene. Said at Start,
    /// with the way that holds: open on the picture, then continue
    /// through its end with the references.
    var firstFrameBesideReferences: Bool {
        readsReferencesBeside && keyframes?.first != nil
            && !besideReferences.isEmpty
    }

    /// Said where it applies: the first frame may not hold beside
    /// references, and the way that does.
    func warnFirstFrameBesideReferences() {
        guard firstFrameBesideReferences else { return }
        flash(String(localized: "The first frame may not hold beside references: its subject stays, but the scene can change. To keep it exactly, make the clip from the first frame alone, then continue it through its end with the references (keep its latents for continuing)."), level: .warning)
    }

    /// A model that ends a clip on a picture (FL2VA): the row's menu
    /// offers Last Frame.
    var endsOnPicture: Bool { runningModelInfo?.lastFrame == true }

    /// A picture said to be the clip's FIRST frame (the base: it leads the
    /// row), its LAST (one picture at a time), or NEITHER -- left out of
    /// the clip. A picture let go of a role goes back to the row's order:
    /// the first one unmarked opens the clip, the next ends it.
    func setKeyframe(_ id: UUID, _ role: KeyframeRole) {
        guard let i = promptAttachments.firstIndex(where: { $0.id == id }),
              promptAttachments[i].kind == "image" else { return }
        switch role {
        case .first:
            if !promptAttachments[i].isBase { toggleBase(id) }
            if let j = promptAttachments.firstIndex(where: { $0.id == id }) {
                withAnimation(Self.motion) {
                    promptAttachments[j].keyframe = nil
                }
            }
        case .last, .neither:
            baseHint = nil
            withAnimation(Self.motion) {
                if role == .last {
                    for j in promptAttachments.indices
                    where promptAttachments[j].keyframe == .last {
                        promptAttachments[j].keyframe = nil
                    }
                }
                promptAttachments[i].isBase = false
                promptAttachments[i].keyframe =
                    role == .last ? KeyframeMark.last : .neither
            }
        }
        warnFirstFrameBesideReferences()
    }

    /// The n-th picture of the row (0 first) said to be the clip's first
    /// frame, its last, or neither (the snapshot hooks' REFS `key=`).
    func setKeyframe(picture n: Int, _ role: KeyframeRole) {
        let pics = promptAttachments.filter { $0.kind == "image" }
        if pics.indices.contains(n) { setKeyframe(pics[n].id, role) }
    }

    /// Row items the clip Start makes does not read: beside a chosen
    /// model's keyframes -- or the clip it continues through its tail --
    /// the rest of its media.
    var unreadVideoMedia: [PromptAttachment] {
        // Following a control clip: the words alone, beside it.
        if let c = controlItem {
            return promptAttachments.filter { $0.isMedia && $0.id != c.id }
        }
        guard videoChoicePinned else { return [] }
        let k = keyframes
        let g = guidedContinuation
        let refs = Set(besideReferences.map(\.id))
        let sound = audioGuideItem?.id
        return promptAttachments.filter {
            $0.isMedia
                && $0.id != k?.first?.id && $0.id != k?.last?.id
                && $0.id != g?.id && !refs.contains($0.id)
                && $0.id != sound
        }
    }

    /// The clip a model CHOSEN that continues THROUGH a tail (FL2VA's
    /// guide, DESIGN §4e) carries on: the row's clip to continue. Its
    /// last frames -- the latents it kept, else its pixels encoded --
    /// are pinned over the new clip's first, which redo them; the clip
    /// is made at its size, the Length after them.
    var guidedContinuation: PromptAttachment? {
        guard videoChoicePinned, runningModelInfo?.continuesThrough != nil,
              controlItem == nil
        else { return nil }
        return promptAttachments.first { $0.continues && $0.kind == "video" }
    }

    /// The clip continued THROUGH its end on any model: FL2VA's above,
    /// or Ref2VA's, asked (Continue's Through Its End), its references
    /// read beside it.
    var throughContinuation: PromptAttachment? {
        if let g = guidedContinuation { return g }
        guard usesReferences else { return nil }
        return promptAttachments.first {
            $0.continues && $0.through && $0.kind == "video"
        }
    }

    /// Start makes a clip FROM REFERENCES (Ref2VA): the row holds a clip,
    /// a sound, a clip to continue, or pictures -- all but one picture
    /// marked as the one to open on, which stays FL2VA's first frame. A
    /// model chosen that reads none never does.
    var usesReferences: Bool {
        guard activeModality == .video, !videoChoicePinned, !makesRefMod,
              !promptAttachments.isEmpty, controlItem == nil,
              !videoReferenceModel.isEmpty else { return false }
        let media = promptAttachments.filter(\.isMedia)
        // (The generate model's own ability, not opensOnPicture: that
        // asks the running model, which is this.)
        if media.count == 1, media[0].kind == "image", media[0].isBase,
           catalog.first(where: { $0.id == imageModel })?.capabilities
               .contains("image-to-video") == true {
            return false
        }
        return !media.isEmpty
    }

    // MARK: The prompt's references (DESIGN §10c)

    /// A positional tag's kind for a row item's ("img", "vid", "aud").
    nonisolated static func refKind(_ kind: String) -> String? {
        ["image": "img", "video": "vid", "audio": "aud"][kind]
    }

    /// The positional tags in `text` ("<valtz_ref_img_0>": the row's
    /// first picture), each with its kind, index and range.
    nonisolated static func refTags(in text: String)
        -> [(text: String, kind: String, index: Int, range: NSRange)] {
        guard let re = try? NSRegularExpression(
            pattern: #"<valtz_ref_(img|vid|aud)_([0-9]{1,6})>"#) else {
            return []
        }
        let ns = text as NSString
        return re.matches(in: text,
                          range: NSRange(location: 0, length: ns.length))
            .map { m in
                (ns.substring(with: m.range),
                 ns.substring(with: m.range(at: 1)),
                 Int(ns.substring(with: m.range(at: 2))) ?? 0, m.range)
            }
    }

    /// How many of each kind the row holds: what a tag can name.
    var rowKindCounts: [String: Int] {
        var n: [String: Int] = [:]
        for att in promptAttachments {
            if let k = Self.refKind(att.namedAs) { n[k, default: 0] += 1 }
        }
        return n
    }

    /// What the row has at a tag's place: its `index`-th medium of the
    /// kind ("img", "vid", "aud"), in the row's order.
    func rowItem(kind: String, index: Int) -> PromptAttachment? {
        let of = promptAttachments.filter { Self.refKind($0.namedAs) == kind }
        return of.indices.contains(index) ? of[index] : nil
    }

    /// What the CHOSEN MODEL calls a row item a tag can name -- short as
    /// the row's badge shows it ("P1", "2") and said out ("Picture 1",
    /// "Image 2") -- with its tag's place (kind, index within the kind).
    /// One source for the tags drawn in the text and the "@" list, so
    /// both follow the model as it changes; an item the model numbers
    /// none of goes by its place ("I3", "Image 3").
    struct RefName: Equatable {
        var kind: String    // "img" | "vid" | "aud"
        var index: Int
        var short: String
        var long: String
    }
    func refNames() -> [UUID: RefName] {
        let named = usesReferences || readsReferencesBeside
        let tags = named ? referenceTags : [:]
        var counts: [String: Int] = [:]
        var out: [UUID: RefName] = [:]
        for att in promptAttachments {
            guard let k = Self.refKind(att.namedAs) else { continue }
            let index = counts[k, default: 0]
            counts[k] = index + 1
            let kindName = RefTagAttachment.kindName(k)
            var name = RefName(
                kind: k, index: index,
                short: String(kindName.prefix(1)) + String(index + 1),
                long: kindName + " " + String(index + 1))
            if usesReferences || (named && tags[assetId(of: att) ?? ""]
                                        .map { !$0.isEmpty } == true) {
                if let id = assetId(of: att), let tag = tags[id],
                   !tag.isEmpty {
                    let said = tag.trimmingCharacters(
                        in: CharacterSet(charactersIn: "<>"))
                    name.long = said
                    name.short = String(said.prefix(1))
                        + said.filter(\.isNumber)
                }
            } else if let n = referenceNumber(att) {
                name.short = String(n)
                name.long = kindName + " " + String(n)
            }
            out[att.id] = name
        }
        return out
    }

    /// A row item's name for a person, for the "@" list: its asset's,
    /// else its file's.
    func rowItemName(_ att: PromptAttachment) -> String {
        if let id = assetId(of: att), let a = asset(id: id), !a.name.isEmpty {
            return a.name
        }
        return att.url.deletingPathExtension().lastPathComponent
    }

    /// Does the row have a medium at the tag's place?
    func refTagBound(kind: String, index: Int) -> Bool {
        (rowKindCounts[kind] ?? 0) > index
    }

    /// The prompt's tags that name nothing in the row yet -- to fill in,
    /// as a function's arguments, before Start.
    var unboundRefTags: [String] {
        Self.refTags(in: prompt).filter {
            !refTagBound(kind: $0.kind, index: $0.index)
        }.map(\.text)
    }

    /// The row's media, in order, as the core counts the tags' places.
    var rowAssetIds: [String] {
        promptAttachments.filter { Self.refKind($0.namedAs) != nil }
            .compactMap { assetId(of: $0) }
    }

    /// A captured prompt into the box: its words, its media named by
    /// POSITION -- bound to whatever the row has there, red where it has
    /// nothing yet. The row is filled in as a function's arguments are;
    /// the prompt is the one Start keeps or changes (DESIGN §10c).
    func usePrompt(_ a: AssetDTO) {
        guard a.isPrompt, let text = a.text else { return }
        promptMentions = []
        promptMarked = text
        setPrompt(text)
        // A BOUND prompt brings its references: the row, in order, the
        // places its tags name (what was in the row goes).
        if let refs = a.bound, !refs.isEmpty {
            promptAttachments.removeAll()
            addAssetReferences(refs.filter { asset(id: $0) != nil })
        }
        promptAssetId = a.id
        // Its name, if the person gave it one, is the asset's.
        promptName = nil
        dropSuggestion()
    }

    /// A sound is among the references: the Soundtrack row's choice.
    var hasSongReference: Bool {
        usesReferences && promptAttachments.contains { $0.kind == "audio" }
    }

    /// The row's media as references, in its order, and the clip it
    /// continues: asset ids, nil for one not imported yet.
    private var referenceRequest: (refs: [String?], cont: String?) {
        var refs: [String?] = []
        var cont: String?
        for att in promptAttachments where att.isMedia {
            if att.continues { cont = assetId(of: att) } else {
                refs.append(assetId(of: att))
            }
        }
        return (refs, cont)
    }

    /// What the model calls each staged reference ("<Picture 1>"), by
    /// asset -- the core's naming, in the order it reads them.
    var referenceTags: [String: String] {
        guard let core, let projectId else { return [:] }
        // FL2VA's pictures beside its keyframes, named as it names them.
        if readsReferencesBeside {
            let refs = besideReferences.compactMap { assetId(of: $0) }
            guard !refs.isEmpty else { return [:] }
            return core.videoReferenceTags(
                project: projectId, model: imageModel, references: refs,
                continueFrom: nil, latentsOnly: [])
        }
        guard usesReferences else { return [:] }
        let r = referenceRequest
        return core.videoReferenceTags(
            project: projectId, model: videoReferenceModel,
            references: r.refs.compactMap { $0 }, continueFrom: r.cont,
            latentsOnly: latentsOnlyIds)
    }

    /// The RefMods given to the video model alone, by asset.
    var latentsOnlyIds: [String] {
        promptAttachments.filter { readsLatentsOnly($0) == true }
            .compactMap { assetId(of: $0) }
    }

    /// A RefMod the clip draws on: given to the video model alone (true)
    /// or shown to the prompt encoder too (false); nil for any other row
    /// item, or no references read.
    func readsLatentsOnly(_ item: PromptAttachment) -> Bool? {
        guard usesReferences, item.kind == "refmod" else { return nil }
        return item.latentsOnly
    }

    /// Its menu's Latents Only.
    func toggleLatentsOnly(_ id: UUID) {
        guard let i = promptAttachments.firstIndex(where: { $0.id == id })
        else { return }
        withAnimation(Self.motion) {
            promptAttachments[i].latentsOnly.toggle()
        }
    }

    /// The row's badge for a staged item: what the model calls it -- a
    /// picture's number ("1", the base first) for an edit or a clip's
    /// keyframes (1 the first, 2 the last), a clip's reference's kind
    /// and number ("P1", "V1", "A1").
    /// What a reference model calls a row item ("Video 1"), while it
    /// reads references: its badge, said out.
    func referenceName(_ item: PromptAttachment) -> String? {
        guard usesReferences || readsReferencesBeside,
              let id = assetId(of: item),
              let tag = referenceTags[id], !tag.isEmpty else { return nil }
        return tag.trimmingCharacters(in: CharacterSet(charactersIn: "<>"))
    }

    /// A row item the clip reads as a reference, cut to the clip's length
    /// (true) or whole (false) -- a clip's or a sound's scissors badge;
    /// nil for one it is not (a picture, the clip continued, no
    /// references read).
    func cutsToLength(_ item: PromptAttachment) -> Bool? {
        guard usesReferences, !item.continues,
              item.kind == "video" || item.kind == "audio" else { return nil }
        return !item.whole
    }

    /// The scissors badge: the clip or sound cut to the clip's length, or
    /// used whole.
    func toggleWhole(_ id: UUID) {
        guard let i = promptAttachments.firstIndex(where: { $0.id == id })
        else { return }
        withAnimation(Self.motion) { promptAttachments[i].whole.toggle() }
    }

    /// The clip's length as the model makes it, in seconds: what a
    /// reference is cut to.
    var referenceCutSeconds: Double {
        let fps = catalog.first { $0.id == videoReferenceModel }?.fps ?? 24
        return Double(clipFrames) / max(1, fps)
    }

    func referenceBadge(_ item: PromptAttachment) -> String? {
        // The sound a clip is made to (FL2VA's audio guide).
        if audioGuideItem?.id == item.id { return "♪" }
        if usesReferences || (readsReferencesBeside
                              && besideReferences.contains { $0.id == item.id }) {
            guard let id = assetId(of: item),
                  let tag = referenceTags[id], !tag.isEmpty else { return nil }
            // "<Picture 1>" -> "P1": an identifier, the model's, as text.
            let name = tag.trimmingCharacters(in: CharacterSet(
                charactersIn: "<>"))
            return String(name.prefix(1)) + name.filter(\.isNumber)
        }
        return referenceNumber(item).map { String($0) }
    }

    /// The lengths Continue offers of the clip's end -- people guide a
    /// continuation with 2 to 5 seconds, never more -- each as the model
    /// takes it: rounded UP to its grid (17n + 5 frames for H3: 2 s is 56
    /// frames, 2.33 s at 24 fps), down to what the clip holds. Those that
    /// come out the same are offered once. The core makes them so.
    static let guideSeconds = [2, 3, 4, 5]
    struct GuideLength: Hashable {
        var asked: Int        // seconds asked for
        var frames: Int       // at the model's rate
        var seconds: Double   // what that is
    }
    var guideLengths: [GuideLength] { guideLengths(of: nil) }

    /// The lengths for `clip` (nil: the one on the stage).
    func guideLengths(of clip: AssetDTO?) -> [GuideLength] {
        let m = catalog.first { $0.id == videoReferenceModel }
        let fps = m?.fps ?? 24
        let step = max(1, m?.frameGrid?.step ?? 1)
        let off = max(1, m?.frameGrid?.offset ?? 1)
        // The clip's length, in the model's frames.
        let length: Int?
        let rate: FrameRate
        if let clip {
            length = clip.isComposition ? (clip.timeline ?? clip.length)
                                        : (clip.timeline ?? clip.info?.frames)
            rate = clip.compositionRate ?? clip.info?.frameRate ?? .fallback
        } else {
            length = stageClipLength
            rate = stageFrameRate
        }
        let fit = length.map {
            Int((Double($0) * fps / max(rate.fps, 1) + 1e-6)
                .rounded(.down))
        }
        var out: [GuideLength] = []
        for s in Self.guideSeconds {
            var f = Int((Double(s) * fps - 1e-6).rounded(.up))
            f = f <= off ? off : off + (f - off + step - 1) / step * step
            if let fit, f > fit {
                f = fit < off + step ? fit : off + (fit - off) / step * step
            }
            guard f > 0, !out.contains(where: { $0.frames == f }) else {
                continue
            }
            out.append(GuideLength(asked: s, frames: f,
                                   seconds: Double(f) / fps))
        }
        return out
    }

    /// Where a timeline's continuation lands, by its guide: on that
    /// timeline, from its last frame as it was continued.
    struct ContinuationLanding {
        var onto: String
        var offset: Int
    }
    @ObservationIgnored var continuationLandings: [String: ContinuationLanding] = [:]

    /// Carry the clip on the stage on (Ref2VA) from its last `seconds`
    /// (0: the length the model's continuations take): a GUIDE is made
    /// of them -- a timeline of their own, as long as the model takes
    /// (core continuation_guide), in Assets -- and goes into the prompt's
    /// row as the clip to CONTINUE, picture and sound; the card makes a
    /// clip, and an empty prompt opens as the model's continuations do.
    /// A timeline's guide shows the clip its end is -- or a capture of
    /// it, frozen -- never the timeline, which the continuation lands on
    /// after its last frame: no cycle of the clip made from the timeline
    /// that shows it.
    /// `clip` (nil: the one on the stage); `maker`: the clip whose
    /// model a continuation through its end follows (nil: `clip`) --
    /// Gen's timeline holding the clip it continues. The guide made, if
    /// one was.
    @discardableResult
    func continueClip(seconds: Int, method: ContinueMethod = .reference,
                      clip given: AssetDTO? = nil,
                      maker: AssetDTO? = nil) -> String? {
        guard let core, let projectId, let clip = given ?? currentClip,
              clip.kind == "video" else { return nil }
        flushPanels()
        // Through its end: a guide of the frames FL2VA redoes, at its
        // grid -- a plain clip itself, as it is.
        let through = method.throughEnd
            ? throughModel(for: maker ?? clip) : nil
        if method.throughEnd {
            guard let through else { return nil }
            if !clip.isComposition {
                continueWith(clip.id, method: method, through: through)
                return nil
            }
        }
        let name: String
        if through != nil {
            name = String(localized: "\(clip.name), its end")
        } else if seconds > 0 {
            let shown = guideLengths(of: maker ?? clip)
                .first { $0.asked == seconds }
            let len = String(format: "%.1f",
                             shown?.seconds ?? Double(seconds))
            name = String(localized: "\(clip.name), last \(len) s")
        } else {
            name = String(localized: "\(clip.name), its end")
        }
        let r = core.assetOp(project: projectId, "guide", [
            "asset": clip.id, "seconds": through != nil ? 0 : Double(seconds),
            "model": through?.id ?? videoReferenceModel,
            "name": name,
            "capture_name": String(localized: "\(clip.name), as continued"),
        ])
        guard r.ok, let guide = r["asset"] as? String else {
            flash(r.message, level: .error)
            return nil
        }
        if let tl = r["composition"] as? String,
           let end = (r["end"] as? NSNumber)?.intValue {
            continuationLandings[guide] = ContinuationLanding(onto: tl,
                                                              offset: end)
        }
        reloadAssets()
        continueWith(guide, method: method, through: through)
        return guide
    }

    /// A FRAME of the clip on the stage, where the player is: a still
    /// composition showing it from that frame (core grab_frame), in
    /// Assets -- and in the prompt's row while the box is shown, a
    /// picture to open a clip on, to edit, to refer to. With the
    /// timeline in the box's place it stays in Assets: the frame is
    /// being worked on there, not prompted with.
    func grabFrame() {
        guard let core, let projectId, let clip = currentClip,
              clip.kind == "video" else { return }
        flushPanels()
        // No further than the clip on the stage shows: at its end the
        // playhead could stand a frame past its last picture.
        let frame = min(videoFrame, videoLastFrame ?? videoFrame)
        let r = core.assetOp(project: projectId, "grab", [
            "asset": clip.id, "frame": frame,
            "name": String(localized: "\(clip.name), frame \(String(frame))"),
        ])
        guard r.ok, let still = r["asset"] as? String else {
            flash(r.message, level: .error)
            return
        }
        reloadAssets()
        if timelineOpen || addAssetReferences([still]).isEmpty {
            flash(String(localized: "Grabbed in Assets"))
        }
    }

    /// The clip on the stage carried on as it is: its tail, up to its
    /// mark-out (the catalog's length). A timeline through a guide of
    /// its end, as the menu's lengths are: never itself.
    func continueClip(method: ContinueMethod = .reference) {
        guard let clip = currentClip, clip.kind == "video" else { return }
        if clip.isComposition || method.throughEnd {
            continueClip(seconds: 0, method: method)
            return
        }
        continueWith(clip.id, method: method)
    }

    /// How Continue carries a clip on (DESIGN §4e): its last seconds READ
    /// AS A REFERENCE by Ref2VA, picture and sound, as always -- or, for
    /// a clip that kept its latents (the card's Latents row), from THEM:
    /// Ref2VA carrying them beside its pixels, or FL2VA guided THROUGH
    /// its end by them, its last frames redone.
    enum ContinueMethod: Equatable {
        case reference, latents, through, cleaned

        /// Through the clip's end (FL2VA's guide), cleaned or not.
        var throughEnd: Bool { self == .through || self == .cleaned }
    }

    /// The model that continues a clip through its end (DESIGN §4e): the
    /// one chosen, else the one that made the clip -- Ref2VA guided
    /// through a Ref2VA clip's end, its references read beside it -- else
    /// Auto's for clips from words (FL2VA). Only models that run here
    /// (Auto's picks) and take a guide.
    var throughModel: CatalogModel? { throughModel(for: currentClip) }

    func throughModel(for clip: AssetDTO?) -> CatalogModel? {
        let runs = [autoPick("generate", .video), autoPick("edit", .video)]
            .filter { !$0.isEmpty }
        // A timeline: SEEN THROUGH -- the clip its end shows alone, whose
        // latents a continuation through it carries, is the one made.
        let shown = clip.flatMap { $0.isComposition ? tailClip(of: $0) : $0 }
        let made = shown?.recipe?.model ?? ""
        for id in [modelChoice, made, autoPick("generate", .video)]
        where runs.contains(id) {
            if let m = catalog.first(where: {
                $0.id == id && $0.continuesThrough != nil
            }) {
                return m
            }
        }
        return nil
    }

    /// What Continue's menu offers the clip on the stage: from its kept
    /// latents -- through its end, its last seconds carried -- where they
    /// cover them; its last seconds as a reference where Ref2VA is here.
    struct ContinueOptions {
        var through: (frames: Int, model: String, cleans: Bool)?
        var latentGuides: [GuideLength] = []
        var guides: [GuideLength] = []
        var isEmpty: Bool {
            through == nil && latentGuides.isEmpty && guides.isEmpty
        }
    }
    var continueOptions: ContinueOptions { continueOptions(for: nil) }

    /// What it offers `clip` (nil: the one on the stage).
    func continueOptions(for clip: AssetDTO?) -> ContinueOptions {
        var o = ContinueOptions()
        let lengths = guideLengths(of: clip)
        let refs = !autoPick("edit", .video).isEmpty
        if refs { o.guides = lengths }
        let through = throughModel(for: clip ?? currentClip)
        let tails = (through?.continuesThrough.map { [$0] } ?? [])
            + lengths.map(\.frames)
        let kept = latents(of: clip ?? currentClip, tails: tails)
        guard kept.kept else { return o }
        var fits = kept.fits[...]
        if let t = through, let n = t.continuesThrough {
            if fits.popFirst() == true {
                o.through = (n, t.name, t.cleansGuide == true)
            }
        }
        if refs {
            o.latentGuides = zip(lengths, fits).filter(\.1).map(\.0)
        }
        return o
    }

    /// What the clip on the stage kept of its latents, and which tails --
    /// frames -- they carry whole (core kept_latents): asked again as the
    /// asset list changes.
    @ObservationIgnored private var latentsMemo:
        (id: String, rev: Int, tails: [Int], kept: Bool, fits: [Bool])?
    func stageLatents(tails: [Int]) -> (kept: Bool, fits: [Bool]) {
        latents(of: currentClip, tails: tails)
    }

    /// The clip a timeline's end shows ALONE -- its last 22 frames
    /// (FL2VA's guide) one plain clip, nothing over or beside it, no look
    /// along it (core kept_latents' `clip`, continued_tail_) -- else nil:
    /// what a continuation of the timeline from kept latents carries.
    @ObservationIgnored private var tailMemo:
        (id: String, rev: Int, clip: String?)?
    func tailClip(of timeline: AssetDTO) -> AssetDTO? {
        guard let core, let projectId, timeline.isComposition,
              timeline.kind == "video" else { return nil }
        if let m = tailMemo, m.id == timeline.id, m.rev == assetsRevision {
            return m.clip.flatMap { asset(id: $0) }
        }
        let r = core.assetOp(project: projectId, "latents",
                             ["asset": timeline.id, "tails": [Int]()])
        let clip = r.ok ? r["clip"] as? String : nil
        tailMemo = (timeline.id, assetsRevision, clip)
        return clip.flatMap { asset(id: $0) }
    }

    func latents(of clip: AssetDTO?,
                 tails: [Int]) -> (kept: Bool, fits: [Bool]) {
        let none = (kept: false, fits: tails.map { _ in false })
        guard let core, let projectId, let clip,
              clip.kind == "video" else { return none }
        if let m = latentsMemo, m.id == clip.id, m.rev == assetsRevision,
           m.tails == tails {
            return (m.kept, m.fits)
        }
        let r = core.assetOp(project: projectId, "latents",
                             ["asset": clip.id, "tails": tails])
        let kept = r.ok && (r["kept"] as? Bool ?? false)
        let fits = (r["fits"] as? [Any])?.map {
            ($0 as? NSNumber)?.boolValue ?? false
        } ?? none.fits
        latentsMemo = (clip.id, assetsRevision, tails, kept, fits)
        return (kept, fits.count == tails.count ? fits : none.fits)
    }

    /// `asset` into the row as the clip to continue -- the only one --
    /// carried on as `method` says. The prompt comes back where the
    /// timeline was: what is left to do is in its box.
    private func continueWith(_ asset: String,
                              method: ContinueMethod = .reference,
                              through: CatalogModel? = nil) {
        guard let id = addAssetReferences([asset]).first else { return }
        if timelineOpen { showTimeline(false) }
        var list = promptAttachments
        for j in list.indices {
            list[j].continues = list[j].id == id
            list[j].fromLatents = list[j].continues && method != .reference
            list[j].cleaned = list[j].continues && method == .cleaned
            list[j].through = list[j].continues && method.throughEnd
        }
        withAnimation(Self.motion) { promptAttachments = list }
        if modality != .video {
            withAnimation(Self.motion) { setModality(.video) }
        }
        // Through its end: the model that is guided so, chosen. Else a
        // reference model's: another chosen gives way to Auto.
        if method.throughEnd, let t = through ?? throughModel {
            modelChoice = t.id
        } else if videoChoicePinned {
            modelChoice = ""
        }
        // (Through its end the clip is no reference: none named.)
        if guidedContinuation == nil, !method.throughEnd,
           prompt.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
           let lead = catalog.first(where: { $0.id == videoReferenceModel })?
               .continuation, !lead.isEmpty {
            // The clip continued as the box names the row -- its tag, drawn
            // as the clip; the model is told its own name for it, <Video 1>.
            // (Written as "<Video 1>", it stayed words: no clip shown.)
            let place = promptAttachments.filter { $0.kind == "video" }
                .firstIndex { $0.id == id } ?? 0
            setPrompt(lead + " The video continues from the end of "
                      + "<valtz_ref_vid_\(place)>. ")
        }
        promptChanged()
    }

    /// A scripted snapshot asking for Continue's menu.
    var continueMenuRequest = 0

    /// A finished clip on the stage can be continued here: by a model of
    /// references, or -- from the latents it kept -- one that continues
    /// through its tail.
    var canContinueClip: Bool {
        guard clipOnStage, currentClip?.kind == "video", !isGenerating
        else { return false }
        if !autoPick("edit", .video).isEmpty { return true }
        guard let n = throughModel?.continuesThrough else { return false }
        return stageLatents(tails: [n]).fits.first == true
    }

    /// Make pictures or clips. A model chosen for the other kind gives way
    /// to Auto.
    func setModality(_ m: Modality) {
        guard m != modality, targetEnabled(m) else { return }
        // An agent at work holds the project: the box is its alone -- and
        // Procedural's, which adds to Assets and changes nothing.
        guard m.isAgentic || !agentHolds else { return }
        swapPromptWords(from: modality, to: m)
        // Procedural and the Agent each keep their own sessions and tabs.
        if modality.isAgentic || m.isAgentic {
            swapAgentTarget(from: modality, to: m)
        }
        otherShapes[modality] = outputShape
        outputShape = otherShapes[m] ?? OutputShape.defaults(for: m)
        modality = m
        if !modelOptions(for: m).contains(where: { $0.model == modelChoice }) {
            modelChoice = ""
        }
        // A clip that opens on the picture in the prompt takes its shape.
        if m == .video, let b = baseAttachment, b.kind == "image" {
            adoptBaseSize(b.url)
        }
        // The Agent's screen holds the chat alone: a target of the
        // editor's (Continue from Assets, say) takes the editor with it.
        if screen == .agent && !m.isAgentic { show(.editor) }
    }

    /// The box's words left with the target it leaves, and the ones
    /// left with the target it comes to put back (none yet: empty) --
    /// when the two keep boxes apart (promptHistory).
    private func swapPromptWords(from: Modality, to: Modality) {
        let a = promptHistory.group(from), b = promptHistory.group(to)
        guard a != b else { return }
        var left = PromptWords(prompt: prompt, marked: promptMarked,
                               mentions: promptMentions,
                               assetId: promptAssetId, name: promptName)
        // An agent's box emptied by its Start: its last request is what
        // it was left with.
        if from.isAgentic, prompt.isEmpty, let sent = agentWordsSent {
            left = sent
        }
        promptWordsBy[a] = left
        setPromptWords(promptWordsBy[b] ?? PromptWords())
    }

    /// Words into the box, the row as it is: a mention of media no longer
    /// in the row goes with it.
    func setPromptWords(_ w: PromptWords) {
        let ids = Set(promptAttachments.map(\.id))
        promptAssetId = w.assetId
        promptName = w.name
        promptMentions = w.mentions.filter { ids.contains($0) }
        promptMarked = promptMentions.count == w.mentions.count
            ? w.marked : w.prompt
        prompt = w.prompt
        dropSuggestion()
        promptRevision += 1
        promptChanged()
    }

    /// The size settings as one value, to keep per modality.
    private var outputShape: OutputShape {
        get {
            OutputShape(orientation: orientation, aspectRatio: aspectRatio,
                        sizeClass: sizeClass, customSize: customSize,
                        sizeIsBase: sizeIsBase)
        }
        set {
            orientation = newValue.orientation
            aspectRatio = newValue.aspectRatio
            sizeClass = newValue.sizeClass
            customSize = newValue.customSize
            sizeIsBase = newValue.sizeIsBase
        }
    }

    /// The catalog entry of the model Start runs.
    var runningModelInfo: CatalogModel? {
        catalog.first { $0.id == runningModel }
    }

    /// The length the video model makes nearest to `want` frames
    /// (offset + n × step), from one step past the offset up to its
    /// longest.
    func clipFrames(near want: Double) -> Int {
        let m = runningModelInfo
        guard let g = m?.frameGrid, g.step > 0 else {
            return max(1, Int(want.rounded()))
        }
        var n = max(1, Int(((want - Double(g.offset)) / Double(g.step))
            .rounded()))
        if let most = m?.maxFrames, most > 0 {
            n = min(n, max(1, (most - g.offset) / g.step))
        }
        return g.offset + n * g.step
    }

    /// The frames `seconds` makes on the video model.
    func clipFrames(seconds: Double) -> Int {
        clipFrames(near: seconds * clipFPS)
    }

    var clipFrames: Int {
        if let s = clipSeconds { return clipFrames(seconds: Double(s)) }
        return clipFrames(near: Double(clipCustomFrames
            ?? Self.defaultClipSeconds * 24))
    }
    var clipFPS: Double { runningModelInfo?.fps ?? 24 }

    /// "5.2 s": the clip as it will be made. A duration is a quantity,
    /// but written as text: one decimal, no grouping.
    var clipDurationText: String {
        String(format: "%.1f", Double(clipFrames) / clipFPS) + " s"
    }

    /// "124 frames · 5.2 s": what the length makes. Frame counts are
    /// written as text (no grouping).
    var clipLengthText: String {
        let n = String(clipFrames)
        return String(localized: "\(n) frames · \(clipDurationText)")
    }

    /// The Length slider's scale, in frames: from the model's shortest
    /// clip to its longest -- at most `sliderSeconds` (a longer one is
    /// typed) -- a step apart, so every stop is a length it makes. No
    /// video model here (its grid unknown): whole seconds.
    struct ClipLengthScale: Equatable {
        var lowest: Int
        var highest: Int
        var step: Int
    }
    static let sliderSeconds = 30.0
    var clipLengthScale: ClipLengthScale {
        let fps = clipFPS
        if let g = runningModelInfo?.frameGrid, g.step > 0 {
            let lowest = g.offset + g.step
            let highest = max(clipFrames(near: Self.sliderSeconds * fps),
                              lowest)
            return ClipLengthScale(lowest: lowest, highest: highest,
                                   step: g.step)
        }
        let second = max(1, Int(fps.rounded()))
        return ClipLengthScale(lowest: second,
                               highest: second * Int(Self.sliderSeconds),
                               step: second)
    }

    /// The length as `frames` asks, made as the nearest the model makes:
    /// the preset with that length where there is one, else typed.
    func setClipFrames(_ frames: Double) {
        let made = clipFrames(near: frames)
        if let s = Self.clipLengths.first(where: {
            clipFrames(seconds: Double($0)) == made
        }) {
            if clipSeconds != s || clipCustomFrames != nil {
                clipSeconds = s
                clipCustomFrames = nil
            }
        } else if clipSeconds != nil || clipCustomFrames != made {
            clipSeconds = nil
            clipCustomFrames = made
        }
    }

    /// A length typed in the Length field: frames ("124 frames", "124 f")
    /// or seconds ("5 s", "5.2 sec", or a bare number), in English or in
    /// the UI's language. It is made as the nearest length the model
    /// makes; the preset with that length is chosen if there is one.
    /// False when it cannot be read.
    @discardableResult
    func setClipLength(_ text: String) -> Bool {
        guard let want = Self.parseClipLength(text, fps: clipFPS) else {
            return false
        }
        setClipFrames(want)
        return true
    }

    /// Frames wanted, from "124 frames", "124f", "5 s", "5.2 sec", "5",
    /// "124 帧", "5 秒" -- or the field's own "124 frames · 5.2 s" (its
    /// frames).
    nonisolated static func parseClipLength(_ text: String,
                                            fps: Double) -> Double? {
        let t = text.lowercased().trimmingCharacters(in: .whitespaces)
            .replacingOccurrences(of: ",", with: ".")
        let digits = t.prefix { $0.isNumber || $0 == "." }
        guard let v = Double(digits), v > 0, v.isFinite else { return nil }
        let unit = t.dropFirst(digits.count)
            .trimmingCharacters(in: .whitespaces)
        let frames = ["f", "fr", "frame", "frames", "帧"]
        let seconds = ["", "s", "sec", "secs", "second", "seconds", "秒"]
        if frames.contains(where: { unit == $0 || unit.hasPrefix($0 + " ") })
            || unit.hasPrefix("frames") || unit.hasPrefix("帧") {
            return v
        }
        if seconds.contains(unit) { return v * fps }
        return nil
    }

    /// "2:00", "0:30": a song's length, minutes and seconds.
    nonisolated static func songTime(_ seconds: Double) -> String {
        let s = max(0, Int(seconds.rounded()))
        return String(format: "%d:%02d", s / 60, s % 60)
    }

    /// The Length row's choice as the brief says it: "up to 2:00", or
    /// "Auto length" -- the model ends the song itself.
    var songLengthText: String {
        guard let s = songSeconds else {
            return String(localized: "Auto length")
        }
        let t = Self.songTime(Double(s))
        return String(localized: "up to \(t)")
    }

    /// The prompt as a song's words -- its style, and its lyrics under
    /// section headers -- as the core reads them.
    var songWords: SongWords {
        core?.songText(prompt,
                       caption: runningModelInfo?.songCaption == true)
            ?? .none
    }

    /// The song model plans a score before it sings (YuE2): the card's
    /// Score row. MiniMax-Music3 plans none.
    var songPlansScore: Bool {
        runningModelInfo?.plansScore ?? true
    }

    /// What the song will sing, as the Lyrics row says it: "3 sections ·
    /// 12 lines", or that it has no words -- the music from the
    /// description alone, or, for a model that sings only to lyrics,
    /// that it needs them.
    var songLyricsText: String {
        let w = songWords
        guard !w.lyrics.isEmpty else {
            if runningModelInfo?.lyricsRequired == true {
                return String(localized: "None yet: this model needs lyrics — for music alone, [Instrumental]")
            }
            return String(localized: "None: the music from the description")
        }
        // Each counted in its own plural (the String Catalog's).
        return String(localized: "\(w.sections) sections") + " · "
            + String(localized: "\(w.lines) lines")
    }

    /// What the Length row's choice does: the model ends a song itself,
    /// up to its longest; a song past a length chosen is cut there.
    var songLengthHint: String {
        guard let s = songSeconds else {
            let most = AppModel.songTime(runningModelInfo?.maxSeconds ?? 360)
            return String(localized: "The model ends it, by \(most) at most")
        }
        let t = AppModel.songTime(Double(s))
        return String(localized: "Cut at \(t) if it runs longer")
    }

    /// A lyrics file (.txt) into the prompt, after its words: the song
    /// sings it -- vpipe's songs-from-lyrics, one file a song. A file
    /// without section headers is sung as one verse.
    func addLyrics(from url: URL) {
        guard var text = (try? String(contentsOf: url, encoding: .utf8))
            ?? (try? String(contentsOf: url, encoding: .isoLatin1)) else {
            flash(String(localized: "Could not read \(url.lastPathComponent)"), level: .error)
            return
        }
        text = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { return }
        if (core?.songText(text).sections ?? 0) == 0 {
            text = "[Verse]\n" + text
        }
        let lead = prompt.trimmingCharacters(in: .whitespacesAndNewlines)
        prompt = lead.isEmpty ? text : lead + "\n\n" + text
        promptMarked = prompt
        promptMentions = []
        promptRevision += 1
    }

    /// The model Start runs can open a clip on a picture (the picture to
    /// edit becomes its first frame).
    var opensOnPicture: Bool {
        activeModality == .video
            && runningModelInfo?.capabilities.contains("image-to-video")
                == true
    }

    /// What a preference does on the model Start runs: its step count --
    /// a few-step adapter's when one is installed ("6 steps · Turbo") --
    /// for a clip, the flow matching's for a song; the scaling for a
    /// picture.
    var preferenceHint: String {
        if preference == .custom { return customSummary }
        // A RefMod (DESIGN §4s): how its latents are kept -- the catalog's
        // presets for the maker.
        if makesRefMod {
            switch preference {
            case .speed: return String(localized: "Compressed, pooled alone")
            case .balanced: return String(localized: "Compressed · 500 refinement steps")
            default: return String(localized: "Full reference")
            }
        }
        guard let p = runningModelInfo?.presets?[preference.rawValue] else {
            return preference.hint
        }
        // Its configuration alone: a DiT is given in Custom.
        if runningModelInfo?.isFrame == true {
            return String(localized: "Needs a DiT: choose one in Custom")
        }
        // It runs with a LoRA that is not downloaded: Start asks for it.
        if !p.missing.isEmpty { return String(localized: "Needs a Turbo LoRA") }
        // Speech: how its weights are held, and its int8 GEMMs.
        if speaks {
            let w = p.w8 == true ? String(localized: "8-bit weights")
                                 : String(localized: "bf16 weights")
            return p.i8Gemm ? String(localized: "\(w) · int8 GEMMs") : w
        }
        let steps = p.turbo.isEmpty
            ? String(localized: "\(p.steps) steps")
            : String(localized: "\(p.steps) steps · Turbo")
        // Before M5, Fast and Med give the Neural Engine a share.
        return p.aneFfn == true ? String(localized: "\(steps) · ANE") : steps
    }

    /// The LoRAs the preset Start would run with, none of them
    /// downloaded (Custom names its own).
    var presetMissingLoRAs: [PresetSummary.Lora] {
        // A frame's want is a DiT, not the preset's LoRA (for the stock
        // DiT): the core refuses its Start saying so.
        guard preference != .custom, runningModelInfo?.isFrame != true
        else { return [] }
        return runningModelInfo?.presets?[preference.rawValue]?.missing ?? []
    }

    /// The preset needs a LoRA that is not downloaded: asked for, in
    /// Settings › Capabilities, on its family.
    func askForPresetLoRA(_ missing: [PresetSummary.Lora]) {
        guard let m = runningModelInfo else { return }
        let names = missing.map(\.name).joined(separator: String(localized: " or "))
        if ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] != nil {
            FileHandle.standardError.write(Data(
                "snapshot: needs-lora model=\(m.id) preference=\(preference.rawValue) loras=\(missing.map(\.id).joined(separator: ","))\n".utf8))
            return
        }
        let alert = NSAlert()
        alert.messageText = String(localized: "\(preference.label) needs a Turbo LoRA")
        alert.informativeText = String(localized: "\(m.name) runs \(preference.label) with \(names), which is not downloaded. Download it in Settings › Capabilities, or choose another setting.")
        alert.addButton(withTitle: String(localized: "Open Capabilities"))
        alert.addButton(withTitle: String(localized: "Cancel"))
        if alert.runModal() == .alertFirstButtonReturn {
            openCapabilities(family: m.family)
        }
    }

    /// Settings on its Capabilities page, `family` opened there.
    var settingsPageRequest: String?
    /// Where Settings is, and where it has been: its ‹ › go back and
    /// forth through this, as System Settings' do.
    var settingsHistory = SettingsHistory(SettingsPlace.firstShown)
    /// What Settings' sidebar search field holds.
    var settingsSearch = ""
    /// A setting picked from the search's results: its row scrolled to
    /// and pulsing (SettingsMarks).
    var settingsReveal: SettingsReveal?
    var capabilitiesFamily: String?
    /// A gated model whose download sheet is open (Capabilities).
    var gatedDownload: CapabilityTree.Member?
    /// Where that gated download goes: "slow" the slow models folder.
    var gatedStorage = ""
    /// Why a model's last download failed, by model id: shown under its
    /// row until it is tried again.
    var downloadFailures: [String: String] = [:]
    /// A model's files as last CHECKED (a link made or refused, Check
    /// Files), by model id: shown under its row (DESIGN §8b).
    var modelChecks: [String: ModelCheck] = [:]
    /// How a model's last compress went, by model id: shown under its row
    /// -- what it freed, or why it did not.
    var compressNotes: [String: ModelCheck.Note] = [:]
    /// The model whose files' READ SPEED is being tested (Capabilities'
    /// Test Read Speed), one at a time; and a test that failed, its why
    /// under the row.
    var readSpeedTesting: String?
    var readSpeedNotes: [String: ModelCheck.Note] = [:]
    /// A model whose compress is being confirmed: its alert open
    /// (Capabilities), at that width.
    var compressAsk: (member: CapabilityTree.Member, bits: Int)?
    /// A copy kept beside its original: which of the two to keep, the
    /// other deleted -- asked (`compressed`: the copy kept).
    var compressKeepAsk: (member: CapabilityTree.Member, compressed: Bool)?
    /// A download whose cancel is being confirmed (Capabilities): its
    /// alert open -- what came down would be deleted.
    var downloadCancelAsk: CapabilityTree.Member?
    /// Downloads asked to stop and not stopped yet, by model id: true
    /// cancelled (its files to be deleted), false paused. Their rows say
    /// so until the job ends.
    var downloadStopping: [String: Bool] = [:]
    /// A token the snapshot hooks type into the gated sheet.
    @ObservationIgnored var snapshotGatedToken: String?
    func openCapabilities(family: String?) {
        capabilitiesFamily = family
        openSettingsPage("capabilities")
    }

    /// Settings opened on a page (its SettingsPlace raw name).
    func openSettingsPage(_ raw: String) {
        settingsPageRequest = raw
        // The app menu's Settings…, as a person would choose it.
        if let app = NSApp.mainMenu?.items.first?.submenu,
           let i = app.items.firstIndex(where: { $0.keyEquivalent == "," }) {
            app.performActionForItem(at: i)
        }
    }

    // MARK: Layers

    /// The picture on the stage when it is one of the project's -- a
    /// result, or one put there -- rather than a picture to edit or a
    /// clip: what the Layers section works on.
    var stagePicture: AssetDTO? {
        guard !adjustsBase, stage.video == nil,
              stage.clip == nil, stageOriginal != nil,
              let id = stageAssetId else { return nil }
        return asset(id: id).flatMap { $0.kind == "image" ? $0 : nil }
    }

    /// The picture on the stage has a layer stack.
    var stageLayered: Bool { !(stagePicture?.layers ?? []).isEmpty }

    /// The picture on the stage is drawn by the core: it has a stack, or
    /// is shown on a canvas of its own size (Canvas Size).
    var stageComposed: Bool { stageLayered || stagePicture?.canvas != nil }

    /// What the Layers section works on: the picture on the stage, or
    /// the finished clip -- whose layers are pictures, clips and markup
    /// over it, each with its own keyed tracks.
    var stageStack: AssetDTO? {
        if let pic = stagePicture { return pic }
        guard clipOnStage, let c = currentClip,
              c.kind == "video" || c.isTimeline else {
            return nil
        }
        return c
    }

    /// The clip on the stage is drawn by the core: it has layers, a canvas
    /// of its own size or a timeline of its own length.
    var clipComposed: Bool {
        guard clipOnStage, let c = currentClip else { return false }
        return !(c.layers ?? []).isEmpty || c.canvas != nil
            || c.timeline != nil
    }

    /// The selected layer, if the stack has it; else the bottom one.
    var activeLayer: String {
        guard let s = stageStack else { return "" }
        let ids = stageLayerIds(s)
        if ids.contains(selectedLayer) {
            return selectedLayer
        }
        // Layer 0, or -- gone from the project's -- the bottom one.
        return ids.contains("") ? "" : s.layerStack.first?.id ?? ""
    }

    /// The ids of `s`'s layers, kept while the asset list is unchanged:
    /// asked of the stack itself, a timeline of 16 000 layers -- each row
    /// asking for the active layer -- went through it 16 000 times
    /// (2026-10-23).
    private func stageLayerIds(_ s: AssetDTO) -> Set<String> {
        if let m = stageLayerIdsMemo, m.asset == s.id,
           m.revision == assetsRevision {
            return m.ids
        }
        let ids = Set(s.layerStack.map(\.id))
        stageLayerIdsMemo = (s.id, assetsRevision, ids)
        return ids
    }

    /// The stack on the stage keeps a frame of its own (the project's
    /// composition, core StackCanvas::framed): layer 0 lies on it as every
    /// layer does.
    var stageFramed: Bool { stageStack?.canvas?.framed == true }

    /// The layer is PLACED on the stack's frame by its crop -- every layer
    /// of the project's, any but the bottom one of a picture's own stack
    /// (whose crop is the frame).
    func isPlacedLayer(_ id: String) -> Bool { !id.isEmpty || stageFramed }

    /// The layer at the bottom of the stage's stack: nothing beneath it to
    /// mask.
    func isBottomLayer(_ id: String) -> Bool {
        stageStack?.layerStack.first?.id == id
    }

    var stageHasHiddenLayer: Bool {
        stagePicture?.layerStack.contains { !$0.visible } == true
    }

    /// No layer of the composition on the stage selected (deselectLayer).
    var layerNoneSelected: Bool {
        guard let d = layerDeselectedOn else { return false }
        return d == stageStack?.id
    }

    /// `id` is the layer selected -- not while none is.
    func isSelectedLayer(_ id: String) -> Bool {
        !layerNoneSelected && activeLayer == id
    }

    /// A layer of a timeline -- or of a still's pages -- can be let go.
    var canDeselectLayer: Bool {
        !layerNoneSelected && stageStack != nil
            && (clipOnStage || (pagedOnStage && timelineOpen))
    }

    /// ⌘D on a timeline: no layer selected, its panels' values kept --
    /// the stage no longer marked "before the clip" or "after" where the
    /// playhead is off it (DESIGN §10a Timeline).
    func deselectLayer() {
        guard canDeselectLayer, let s = stageStack else { return }
        if clipOnStage {
            persistClipTracks()
            persistTrim()
        } else {
            persistClipTracks()
        }
        layerDeselectedOn = s.id
        selectedLayers = []
    }

    /// ⌘D, Edit › Deselect: the markup's selection first, else the
    /// timeline's layer.
    var canDeselect: Bool { markupCanDeselect || canDeselectLayer }

    func deselect() {
        if markupCanDeselect {
            deselectMarkup()
        } else {
            deselectLayer()
        }
    }

    /// A layer chosen: the panels show and change its values -- on a
    /// clip, its tracks.
    func selectLayer(_ id: String) {
        layerDeselectedOn = nil
        // A snapshot run: how long a posted click took to get here.
        if AppDelegate.postedClickAt > 0 {
            print("snapshot: select-layer \(id.isEmpty ? "0" : id) after-click="
                  + "\(Int((CACurrentMediaTime() - AppDelegate.postedClickAt) * 1000))ms")
            AppDelegate.postedClickAt = 0
        }
        if pagedOnStage, let pic = stagePicture {
            // A still with pages: its tracks, keyed by page.
            persistClipTracks()
            selectedLayer = id
            selectedLayers = [id]
            loadClipTracks(pic, layer: activeLayer)
            bypassed = []
            mixBypassed = false
            gradeBypassed = false
            recomposite()
            return
        }
        if clipOnStage, let clip = stageStack {
            persistClipTracks()
            persistTrim()
            selectedLayer = id
            selectedLayers = [id]
            loadClipTracks(clip, layer: activeLayer)
            loadTrim(clip)
            bypassed = []
            mixBypassed = false
            gradeBypassed = false
            refreshStackPlan()
            return
        }
        guard let pic = stagePicture else { return }
        persistAdjustments()
        persistCrop()
        selectedLayer = id
        selectedLayers = [id]
        adjustments = pic.adjustments(layer: id)
        crop = pic.crop(layer: id)
        bypassed = []
        mixBypassed = false
        gradeBypassed = false
    }

    /// A clip layer's tracks into the panels: as recorded, or one key at
    /// the first frame.
    func loadClipTracks(_ clip: AssetDTO, layer: String) {
        clipTracksLayer = layer
        let a = clip.adjustKeys(layer: layer)
        clipAdjustKeys = a.isEmpty ? Keyframes(start: ImageAdjustments()) : a
        var cc = clip.cropKeys(layer: layer)
        if cc.place.isEmpty { cc.place = Keyframes(start: CropSpec()) }
        if cc.turn.isEmpty { cc.turn = Keyframes(start: Turn()) }
        if cc.edge.isEmpty { cc.edge = Keyframes(start: EdgeClip()) }
        clipCropKeys = cc
        refreshClipValues()
    }

    /// A new, empty layer, selected -- the next generation is made on
    /// it, the next mark drawn on it: ON TOP of the stack (the Layers
    /// section's and the timeline's +), or right above `above` (a row's
    /// Add Layer Above). The + put it above the selected layer -- layer 0
    /// unless another was chosen -- and on a timeline of clips and
    /// pictures a mark drawn on it lay under them all, out of sight.
    func addLayer(above: String? = nil) {
        guard let core, let projectId, let pic = stageStack else { return }
        persistAdjustments()
        persistCrop()
        if keyedStage { persistClipTracks() }
        let target = composedTarget(pic.id)
        let under = above ?? pic.layerStack.last?.id ?? activeLayer
        var extra: [String: Any] = ["above": under]
        // A still with pages: on the page shown, alone.
        if pagedOnStage { extra["page"] = stagePage }
        let r = core.layerOp(project: projectId, asset: target, "add",
                             extra: extra)
        guard r.ok, let id = r["layer"] as? String else {
            note("error", r.message)
            return
        }
        layersChanged()
        selectLayer(id)
    }

    /// Up (+1) or down (-1) the stack.
    func moveLayer(_ id: String, by: Int) {
        layerOp("move", id, ["by": by])
    }

    /// A layer DUPLICATED right above it -- a markup's drawing and
    /// objects copied (drawn on apart), anything else shown by both, its
    /// looks and time with it -- "Layer 2 Copy", selected.
    func duplicateLayer(_ id: String) {
        guard let core, let projectId, let pic = stageStack,
              let l = pic.layerStack.first(where: { $0.id == id }) else {
            return
        }
        // What the panels hold of it, recorded first: the copy takes it.
        flushPanels()
        commitSelection()
        let title = l.title
        let r = core.layerOp(project: projectId,
                             asset: composedTarget(pic.id), "duplicate",
                             layer: id,
                             extra: ["name": String(localized: "\(title) Copy")])
        guard r.ok, let made = r["layer"] as? String else {
            flash(r.message, level: .error)
            return
        }
        layersChanged()
        selectLayer(made)
    }

    func setLayerVisible(_ id: String, _ visible: Bool) {
        layerOp(visible ? "show" : "hide", id)
    }

    /// A layer LOCKED, or unlocked (DESIGN §6a): locked, nothing changes
    /// it -- its content, look, time, mask; nor is it removed -- until it
    /// is unlocked. A selection of its markup is let go.
    func setLayerLocked(_ id: String, _ locked: Bool) {
        if locked, markup.selectionLayer == id { deselectMarkup() }
        layerOp(locked ? "lock" : "unlock", id)
    }

    /// A layer made a TRACK SEPARATOR of the timeline's track view, or
    /// not (DESIGN §10a Timeline): a track of its own, never laid in the
    /// track below it. Only how the timeline shows the layers -- a locked
    /// layer takes it too.
    func setLayerSeparator(_ id: String, _ on: Bool) {
        layerOp("separator", id, ["on": on])
    }

    /// Several layers -- a track of the timeline's track view -- shown or
    /// hidden, locked or unlocked: one command.
    func setLayersVisible(_ ids: [String], _ visible: Bool) {
        layerOp(visible ? "show" : "hide", "", ["layers": ids])
    }

    func setLayersLocked(_ ids: [String], _ locked: Bool) {
        if locked, let s = markup.selectionLayer, ids.contains(s) {
            deselectMarkup()
        }
        layerOp(locked ? "lock" : "unlock", "", ["layers": ids])
    }

    func isLayerSeparator(_ id: String) -> Bool {
        stageStack?.layerStack.first { $0.id == id }?.trackSeparator
            ?? false
    }

    /// A layer of the stack on the stage, locked.
    func isLayerLocked(_ id: String) -> Bool {
        stageStack?.layerStack.first { $0.id == id }?.locked ?? false
    }

    func renameLayer(_ id: String, _ name: String) {
        layerOp("rename", id, ["name": name])
    }

    /// Any layer but the last of a picture's -- layer 0 too, with a layer
    /// above it (core Controller::remove_layer) -- and any but a clip's
    /// own. A composition's ONLY layer goes too, a blank taking its place
    /// (a timeline's last clip), unless it is blank already.
    func canRemoveLayer(_ id: String) -> Bool {
        guard let stack = stageStack,
              let layer = stack.layerStack.first(where: { $0.id == id }),
              !layer.locked else {
            return false
        }
        if stack.isComposition && stack.layerStack.count == 1 {
            return !layer.isEmpty
        }
        if stack.isComposition && (stageFramed || stack.kind == "audio") {
            return stack.layerStack.count > 1
        }
        if !id.isEmpty { return true }
        return stack.kind == "image" && stack.layerStack.count > 1
    }

    func removeLayer(_ id: String) {
        guard canRemoveLayer(id) else { return }
        // A picture's own layer 0 goes: the layer above takes its place --
        // and keeps the name it showed ("Layer 2"). (The project's goes as
        // any layer does.)
        if id.isEmpty, !stageFramed, let stack = stageStack?.layerStack,
           stack.count > 1, stack[1].name.isEmpty {
            renameLayer(stack[1].id, stack[1].title)
        }
        let only = stageStack?.layerStack.count == 1
        if selectedLayer == id { selectedLayer = "" }
        layerOp("remove", id)
        // The only layer gone: the blank in its place is the one selected.
        if only, let blank = stageStack?.layerStack.first {
            selectedLayer = blank.id
        }
        if keyedStage, let clip = stageStack {
            loadClipTracks(clip, layer: activeLayer)
            // The Trim and Audio panels the removed layer's no more: its
            // sound and marks were left there, to be written to no layer.
            if clipOnStage, trimLayer != activeLayer { loadTrim(clip) }
            return
        }
        if let pic = stagePicture {
            adjustments = pic.adjustments(layer: activeLayer)
            crop = pic.crop(layer: activeLayer)
        }
        // Back to a single picture: it is its own image again.
        if !stageComposed, let pic = stagePicture,
           let url = pic.url, let img = Self.loadImage(url) {
            stage.a = img
        }
    }

    private func layerOp(_ op: String, _ id: String,
                         _ extra: [String: Any] = [:]) {
        guard let core, let projectId, let pic = stageStack else { return }
        guard !refusedForAgent() else { return }
        let r = core.layerOp(project: projectId,
                             asset: composedTarget(pic.id), op,
                             layer: id, extra: extra)
        if !r.ok { flash(r.message, level: .error) }
        layersChanged()
    }

    func layersChanged() {
        reloadAssets()
        // A source given to a blank can move it (a clip after what is
        // there, a still a second long).
        refreshTrim()
        deselectHiddenLayer()
        if clipOnStage { refreshStackPlan() } else { recomposite() }
    }

    // MARK: Layer folders (DESIGN §6a)

    /// The stack's folders.
    var stageLayerFolders: [LayerFolderDTO] { stageStack?.layerFolders ?? [] }

    func layerFolderName(_ id: String) -> String {
        stageLayerFolders.first { $0.id == id }?.name ?? ""
    }

    /// The selected layers -- several ⌘-clicked, else the one selected --
    /// in a new folder, where the topmost of them is.
    func groupSelectedLayers() {
        guard let core, let projectId, let stack = stageStack else { return }
        let ids = selectedLayers.count > 1 ? Array(selectedLayers)
                                           : [activeLayer]
        let n = String(stageLayerFolders.count + 1)
        let r = core.layerOp(project: projectId,
                             asset: composedTarget(stack.id), "group",
                             extra: ["layers": ids,
                                     "name": String(localized: "Folder \(n)")])
        if !r.ok { flash(r.message, level: .error) }
        layersChanged()
    }

    func ungroupLayers(_ folder: String) {
        layerOp("ungroup", "", ["folder": folder])
    }

    func renameLayerFolder(_ folder: String, _ name: String) {
        layerOp("folder-rename", "", ["folder": folder, "name": name])
    }

    /// Every layer of the folder shown or hidden.
    func setFolderVisible(_ folder: String, _ visible: Bool) {
        layerOp(visible ? "folder-show" : "folder-hide", "",
                ["folder": folder])
    }

    /// Layers moved to lie right above `above` (nil: at the bottom), in
    /// `folder` ("": in none) -- a drag in the Layers section or the
    /// timeline's headers.
    func placeLayers(_ ids: [String], above: String?, folder: String) {
        var extra: [String: Any] = ["layers": ids, "folder": folder]
        if let above { extra["above"] = above }
        layerOp("place", "", extra)
    }

    // MARK: Finding a layer

    /// The layers the Layers section's find lists, top first: those whose
    /// name, what they show or their folder's name has every word typed.
    var layerFindMatches: [LayerDTO] {
        let words = Self.filterWords(layerFind)
        return (stageStack?.layerStack ?? []).reversed().filter { l in
            Self.matches(words, in: [l.title, source(of: l)?.name,
                                     l.folder.map(layerFolderName)])
        }
    }

    /// A layer gone to from the find: its folder opened, it selected, the
    /// list scrolled to it.
    func goToLayer(_ id: String) {
        guard let l = stageStack?.layerStack.first(where: { $0.id == id })
        else { return }
        guard id == activeLayer || !refusedForColorTarget() else { return }
        if let f = l.folder, isFolderFolded(f) { toggleFolderFolded(f) }
        selectLayer(id)
        layerFindOpen = false
        layerScrollTarget = id
        layerScrollCount += 1
    }

    /// A filter's words: each found, in any case and with any accents, in
    /// one of a row's texts.
    nonisolated static func filterWords(_ text: String) -> [String] {
        text.split(whereSeparator: \.isWhitespace).map(String.init)
    }

    nonisolated static func matches(_ words: [String],
                                    in texts: [String?]) -> Bool {
        words.allSatisfy { w in
            texts.contains { $0?.localizedStandardContains(w) == true }
        }
    }

    /// A folder folded shut (its layers out of sight), or open.
    func isFolderFolded(_ folder: String) -> Bool {
        foldedLayerFolders.contains("\(stageStack?.id ?? "")/\(folder)")
    }

    func toggleFolderFolded(_ folder: String) {
        let k = "\(stageStack?.id ?? "")/\(folder)"
        withAnimation(Self.motion) {
            if foldedLayerFolders.contains(k) {
                foldedLayerFolders.remove(k)
            } else {
                foldedLayerFolders.insert(k)
            }
        }
    }

    /// What a drag of a layer's row carries: this, and its id (a clip's
    /// layer has no file to carry); a still's carries its file, matched
    /// back to it here.
    static let layerPrefix = "valtz-layer:"
    @ObservationIgnored var layerDrag: (id: String, url: URL?)?

    /// The layer a drop carries: by its marker, or its file.
    func draggedLayer(text: String? = nil, url: URL? = nil) -> String? {
        if let t = text, t.hasPrefix(Self.layerPrefix) {
            return String(t.dropFirst(Self.layerPrefix.count))
        }
        if let url, let d = layerDrag, d.url == url { return d.id }
        return nil
    }

    /// A picture or a clip dropped on a layer: what it shows from now on
    /// -- imported first if need be.
    /// An asset of the list dropped on a layer's row: what it shows.
    func setLayerSource(_ id: String, asset: String) {
        guard let core, let projectId, let stack = stageStack,
              asset != stack.id else { return }
        let r = core.layerOp(project: projectId,
                             asset: composedTarget(stack.id), "source",
                             layer: id, extra: ["source": asset])
        if !r.ok { flash(r.message, level: .error) }
        layersChanged()
    }

    func setLayerSource(_ id: String, from url: URL) {
        guard let core, let projectId, let stack = stageStack else { return }
        importFiles([url])
        let stackId = composedTarget(stack.id)
        Task { @MainActor [weak self] in
            for _ in 0..<600 {
                guard let self else { return }
                if let a = self.asset(forFile: url) {
                    guard a.id != stackId else { return }
                    let r = core.layerOp(project: projectId, asset: stackId,
                                         "source", layer: id,
                                         extra: ["source": a.id])
                    if !r.ok { self.flash(r.message, level: .error) }
                    self.layersChanged()
                    return
                }
                try? await Task.sleep(for: .milliseconds(100))
            }
        }
    }

    // MARK: Pages (a still's; DESIGN §6a)

    /// The still on the stage has PAGES: it is drawn a page at a time, and
    /// its layers' looks are keyed by page as a clip's are by frame.
    var pagedOnStage: Bool { stagePicture?.isPaged == true }
    var stagePages: Int { stagePicture?.pageCount ?? 1 }
    /// A still's pages stepped under the stage, where a clip's transport
    /// is -- its page row and ← → -- while the timeline, which steps them
    /// otherwise, is not shown (editing or view only).
    var stagePagesShown: Bool {
        stageVisible && pagedOnStage && !clipOnStage && stagePages > 1
            && !timelineOpen && !promptImmersive
    }

    /// The panels KEY what they change: a clip's tracks at its frame, a
    /// still's with pages at its page.
    var keyedStage: Bool { clipOnStage || pagedOnStage }

    /// Where a key goes: the frame on screen -- or the page -- counted
    /// from the selected layer's own start, as its keys are.
    var keyFrame: Int {
        let at = clipOnStage ? videoFrame : stagePage
        guard let s = stageStack, s.isComposition else { return at }
        return at - s.time(of: activeLayer).offset
    }

    /// The stage at a page of the still (from 0): what the panels show
    /// and key there.
    func goToPage(_ n: Int) {
        guard pagedOnStage else { return }
        let to = min(max(0, n), stagePages - 1)
        guard to != stagePage else { return }
        guard !refusedForColorTarget() else { return }
        noteNavigation()
        persistClipTracks()
        stagePage = to
        refreshClipValues()
        recomposite()
    }

    /// A page after the one on the stage, which the stage then shows: what
    /// runs across it continues there (core Controller::add_page).
    func addPage() {
        guard let core, let projectId, let pic = stagePicture else { return }
        guard !refusedForColorTarget() else { return }
        flushPanels()
        let was = pic.isPaged
        let r = core.layerOp(project: projectId, asset: composedTarget(pic.id),
                             "page-add", extra: ["after": stagePage])
        guard r.ok, let made = r["page"] as? Int else {
            flash(r.message, level: .error)
            return
        }
        pagesChanged(to: made, was: was)
    }

    /// The page on the stage gone, with the layers only it had.
    func removePage() {
        guard let core, let projectId, let pic = stagePicture,
              pic.isPaged else { return }
        guard !refusedForColorTarget() else { return }
        flushPanels()
        let r = core.layerOp(project: projectId, asset: composedTarget(pic.id),
                             "page-remove", extra: ["page": stagePage])
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        pagesChanged(to: min(stagePage, stagePages - 2), was: true)
    }

    /// The stage at `page` after the pages changed: the panels' tracks
    /// read again (the core moved their keys with their pages) -- or, back
    /// to one page, its values.
    private func pagesChanged(to page: Int, was: Bool) {
        reloadAssets()
        guard let pic = stagePicture else { return }
        stagePage = max(0, min(page, pic.pageCount - 1))
        if !pic.layerStack.contains(where: { $0.id == selectedLayer }) {
            selectedLayer = pic.layerStack.last?.id ?? ""
            selectedLayers = [selectedLayer]
        }
        if pic.isPaged {
            loadClipTracks(pic, layer: activeLayer)
        } else if was {
            adjustments = pic.adjustments(layer: activeLayer)
            crop = pic.crop(layer: activeLayer)
        }
        recomposite()
    }

    /// Is the layer on the page the stage shows?
    func isLayerOnPage(_ l: LayerDTO) -> Bool {
        guard let pic = stagePicture else { return true }
        return pic.isOnPage(l, stagePage)
    }

    /// The pages a layer is on, as its row says it: "Page 2", "Pages
    /// 2–4"; nil with no pages.
    func pageSpanText(_ l: LayerDTO) -> String? {
        guard let pic = stagePicture, pic.isPaged else { return nil }
        guard let span = pic.pageSpan(of: l) else {
            return String(localized: "On no page")
        }
        let a = String(span.lowerBound + 1), b = String(span.upperBound + 1)
        return span.count == 1 ? String(localized: "Page \(a)")
            : String(localized: "Pages \(a)–\(b)")
    }

    /// Which pages a layer is on, from the page on the stage.
    enum LayerPages { case thisPage, fromHere, every }

    func setLayerPages(_ id: String, _ which: LayerPages) {
        guard let core, let projectId, let pic = stagePicture,
              pic.isPaged else { return }
        persistClipTracks()
        let (first, count): (Int, Int) = switch which {
        case .thisPage: (stagePage, 1)
        case .fromHere: (stagePage, 0)
        case .every: (0, 0)
        }
        let r = core.layerOp(project: projectId, asset: composedTarget(pic.id),
                             "pages", layer: id,
                             extra: ["first": first, "count": count])
        if !r.ok { flash(r.message, level: .error) }
        layersChanged()
        if id == activeLayer, let p = stagePicture {
            loadClipTracks(p, layer: activeLayer)
        }
    }

    // MARK: A clip's stack, played

    /// The plan the player draws the clip's stack with: the core's
    /// (media::StackRenderer), made again when a layer, the canvas, the
    /// timeline or the selected layer's tracks change.
    var stackPlayback: StackPlayback?
    @ObservationIgnored private(set) var stackPlanning = false
    @ObservationIgnored private var stackPlanAgain = false
    /// A sound's values were written: its poster (a composition of sound
    /// alone: its mix's waveform) drawn again with the next plan.
    @ObservationIgnored var stackPosterAgain = false
    /// A poster was asked for and has not been put on the stage yet: the
    /// next plan to land asks again (refreshStackPlan).
    @ObservationIgnored private var stackPosterOwed = false
    /// Dev and snapshot aid: the stack plans made, the last one's making
    /// (ms, its mix's or shaped sound's included) and when one was last
    /// put on the stage.
    @ObservationIgnored var stackPlanStats = (made: 0, lastMs: 0.0,
                                              appliedAt: 0.0)
    /// The source frame the player goes to once the plan of the marks
    /// just set lands (holdPlayer(onSource:)).
    @ObservationIgnored private var trimSeekSource: Int?

    /// A new plan for the clip on the stage -- with the selected layer's
    /// tracks as the panels hold them, less what a held Bypass leaves out
    /// -- or none when the clip is just itself. One at a time; changes
    /// meanwhile make one more, the newest. The old plan is let go a
    /// moment later, once frames in flight are drawn.
    func refreshStackPlan() {
        guard let core, let projectId, clipComposed,
              let clip = currentClip else {
            dropStackPlan()
            return
        }
        if stackPlanning {
            stackPlanAgain = true
            return
        }
        stackPlanning = true
        let rate = stageFrameRate
        let layer = activeLayer
        // The panels' look is the layer's they were read from
        // (loadClipTracks), as their sound is (trimLayer): laid on another
        // -- a plan made as a selected voice-over was removed, before the
        // panels read the layer then active -- that one was drawn as the
        // removed one looked, a zoomed clip at 1 (2026-11-12).
        let look = clipTracksLayer == layer ? stageClipLook : nil
        let id = clip.id
        let firstPoster = stackPlayback == nil
        // The markup objects being changed are drawn live, over it.
        let hidden = markupHiddenIds
        let painted = markup.painted
        // The selected layer's sound as the Audio panel holds it.
        let sound: Keyframes<LayerSound>? = trimLayer == layer
            && !layerSound.isEmpty ? layerSound : nil
        let started = CACurrentMediaTime()
        Task { @MainActor [weak self] in
            let made = await Task.detached {
                let live = look.map {
                    (layer: layer,
                     adjust: $0.adjust.json(rate: rate) { $0.json } as Any,
                     crop: $0.crop.json(rate: rate) as Any)
                }
                let liveSound = sound.map {
                    (layer: layer,
                     sound: $0.json(rate: rate) { $0.json } as Any)
                }
                return core.stackPlan(project: projectId, asset: id,
                                      live: live, liveSound: liveSound,
                                      hidden: hidden)
            }.value
            guard let self else {
                if let made { core.releaseStackPlan(made.plan) }
                return
            }
            self.stackPlanning = false
            self.stackPlanStats.made += 1
            self.stackPlanStats.lastMs = (CACurrentMediaTime() - started) * 1000
            if let made, self.currentClip?.id == id, self.clipComposed {
                self.stackPlanStats.appliedAt = CACurrentMediaTime()
                let old = self.stackPlayback
                // A sound's waveform drawn again for what changes it
                // (not each live volume: its mix made each time), and
                // once its values are written.
                let reshaped = old?.soundlessShape != made.soundlessShape
                    || self.stackPosterAgain
                self.stackPosterAgain = false
                self.stackPlayback = made
                if let old { self.releaseLater(old.plan) }
                // And whenever the poster asked for is still owed, or the
                // stage's picture is not of the plan's shape. A poster is
                // dropped as stale when a newer plan lands before it --
                // a clip landing on an empty stage, a canvas resized, a
                // clip placed: two plans in a row -- and the newer one,
                // of the same shape, asked for none: the card stayed laid
                // out square, posterless, or as the composition shown
                // before (the project's wide canvas over a portrait one).
                if firstPoster || reshaped || self.stackPosterOwed
                    || !self.stagePosterFits(made) {
                    // (A sound's waveform as before: its mix rendered.)
                    self.stackPosterOwed = !made.soundOnly
                    self.stackPoster(made, id)
                }
            } else if let made {
                core.releaseStackPlan(made.plan)
            }
            if self.stackPlanAgain {
                self.stackPlanAgain = false
                self.refreshStackPlan()
            } else {
                self.placeOnTrimSource()
                // A stroke painted into it is in the frames now.
                if made != nil { self.markupComposited(painted: painted) }
            }
        }
    }

    /// The stack's first frame, as the clip's poster (the layout, a drag)
    /// -- a composition of sound alone, its mix's waveform.
    private func stackPoster(_ s: StackPlayback, _ id: String) {
        guard let core else { return }
        if s.soundOnly {
            guard let projectId else { return }
            Task { @MainActor [weak self] in
                let mix = await Task.detached {
                    core.renderedPath(project: projectId, asset: id)
                }.value
                guard let mix,
                      let img = await AudioWaveform.image(mix, width: 1600,
                                                          height: 400),
                      let self, self.currentClip?.id == id,
                      self.stackPlayback?.plan == s.plan else { return }
                self.stage.a = img
                self.stackPosterOwed = false
            }
            return
        }
        Task { @MainActor [weak self] in
            // Nothing on it yet (a timeline just set up): its frame, black,
            // so the stage takes the timeline's shape -- it was square.
            let img = await Task.detached {
                core.stackStill(plan: s.plan, frame: 0)
            }.value ?? Self.blankPoster(width: s.width, height: s.height)
            guard let self, let img, self.currentClip?.id == id,
                  self.stackPlayback?.plan == s.plan else { return }
            self.stage.a = img
            self.stackPosterOwed = false
        }
    }

    /// The stage's picture has the plan's frame's shape, to a pixel (the
    /// card is laid out by it: StageState.layoutAspect). A composition
    /// of sound alone's is its waveform, whatever its shape.
    private func stagePosterFits(_ s: StackPlayback) -> Bool {
        guard let a = stage.a, a.width > 0, a.height > 0 else { return false }
        guard !s.soundOnly, s.width > 0, s.height > 0 else { return true }
        let want = Double(s.width) / Double(s.height)
        let w = Double(a.width), h = Double(a.height)
        return abs(h * want - w) <= 1 || abs(w / want - h) <= 1
    }

    /// A black picture of a frame's shape (its longer edge 256 pixels):
    /// what an empty timeline shows, and the stage's aspect.
    nonisolated static func blankPoster(width: Int, height: Int) -> CGImage? {
        guard width > 0, height > 0 else { return nil }
        let k = 256 / Double(max(width, height))
        let w = max(1, Int((Double(width) * k).rounded()))
        let h = max(1, Int((Double(height) * k).rounded()))
        guard let ctx = CGContext(
            data: nil, width: w, height: h, bitsPerComponent: 8,
            bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
            bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else {
            return nil
        }
        ctx.setFillColor(CGColor(gray: 0, alpha: 1))
        ctx.fill(CGRect(x: 0, y: 0, width: w, height: h))
        return ctx.makeImage()
    }

    private func releaseLater(_ plan: UInt64) {
        guard let core else { return }
        Task {
            try? await Task.sleep(for: .seconds(2))
            core.releaseStackPlan(plan)
        }
    }

    /// The clip is itself again (or gone from the stage).
    private func dropStackPlan() {
        guard let old = stackPlayback else { return }
        stackPlayback = nil
        releaseLater(old.plan)
        // Still on the stage: its own first frame is its poster again.
        guard clipOnStage, let url = stage.video else { return }
        Task { [weak self] in
            guard let poster = await Self.posterFrame(url) else { return }
            guard let self, self.stage.video == url,
                  self.stackPlayback == nil else { return }
            self.stage.a = poster
        }
    }

    /// The stage drawn again from the stack -- by the core, as a file is
    /// made of it, with the selected layer's values as the panels hold
    /// them (less what a held Bypass leaves out). One draw at a time;
    /// changes meanwhile make one more, the newest. `scale` < 1: at the
    /// size the viewport shows it, while the look moves (`liveScale`).
    func recomposite(scale: Double = 1) {
        guard let core, let projectId, let pic = stagePicture,
              stageComposed else { return }
        if compositing {
            compositeAgain = true
            compositeAgainScale = max(compositeAgainScale, scale)
            return
        }
        compositing = true
        let look = (layer: activeLayer,
                    adjust: shownAdjustments(adjustments),
                    crop: shownCrop)
        let id = pic.id
        // The markup objects being changed are drawn live, over it.
        let hidden = markupHiddenIds
        let page = pic.isPaged ? stagePage : 0
        let painted = markup.painted
        let began = CACurrentMediaTime()
        Task { @MainActor [weak self] in
            // Drawn by the core on the GPU into a surface the canvas shows
            // as it is; read in place where pixels are wanted.
            let made: (GPUPicture, Double)? = await Task.detached {
                let t0 = CACurrentMediaTime()
                guard let s = core.flattenSurface(
                          project: projectId, asset: id, look: look,
                          hidden: hidden, page: page, scale: scale),
                      let img = GPUPicture.cgImage(
                          over: s,
                          colorSpace: CGColorSpace(name: CGColorSpace.sRGB)!)
                else { return nil }
                return (GPUPicture(image: img, surface: s),
                        CACurrentMediaTime() - t0)
            }.value
            guard let self else { return }
            self.compositing = false
            if let (made, drew) = made, self.stagePicture?.id == id,
               self.stageComposed {
                if scale >= 1 {
                    self.showCurrent(made.image, surface: made.surface)
                    self.lookDraws.full += 1
                    self.lookDraws.shownAt = CACurrentMediaTime()
                } else if !self.showSmall(made.surface) {
                    // Not the picture it was made for: one at its size.
                    self.compositeAgain = true
                    self.compositeAgainScale = 1
                }
                self.markupComposited(painted: painted)
                // A snapshot run: each draw's time -- the core's, and
                // from the change until it is on the stage.
                if TimelineNSView.tracing {
                    print("snapshot: composite core=\(Int(drew * 1000))ms "
                          + "shown=\(Int((CACurrentMediaTime() - began) * 1000))ms "
                          + "size=\(made.image.width)x\(made.image.height)")
                }
            }
            if self.compositeAgain {
                self.compositeAgain = false
                let next = self.compositeAgainScale
                self.compositeAgainScale = 0
                self.recomposite(scale: next)
            }
        }
    }

    /// A change soon after the last -- a slider dragged, the target tool
    /// -- is drawn at the size the viewport shows the picture (a 48 MP
    /// picture shown at a quarter: a sixteenth of its pixels drawn, and
    /// of the surface the screen takes); once the look rests, at its
    /// own. A change alone (a click, Reset) is drawn at its own at once.
    static let lookRest = 0.25
    /// VALTZ_LIVE_DRAWS=0: every draw at the picture's size (a run timed
    /// without the live draws).
    static let liveDrawsOff =
        ProcessInfo.processInfo.environment["VALTZ_LIVE_DRAWS"] == "0"

    /// What the stage's picture is shown at -- screen pixels a picture
    /// pixel -- when under three quarters: a live draw's scale; else 1.
    /// Only for the current state in A, laid out without a crop of the
    /// stage's own.
    private var liveScale: Double {
        guard !Self.liveDrawsOff, currentSlot == .a,
              stageCropPlacement == nil,
              let r = stageCanvasRect, let img = stage.a,
              img.width > 0, img.height > 0 else { return 1 }
        let backing = NSApp.keyWindow?.backingScaleFactor
            ?? NSScreen.main?.backingScaleFactor ?? 2
        let s = Double(max(r.width / CGFloat(img.width),
                           r.height / CGFloat(img.height)) * backing)
        return s > 0 && s < 0.75 ? max(s, 1.0 / 32) : 1
    }

    /// The look changed: the scale to draw it at now, and -- moving -- the
    /// draw at the picture's own size waited for as it rests.
    private func lookChanged() -> Double {
        let now = CACurrentMediaTime()
        let moving = now - lookMovedAt < Self.lookRest
        lookMovedAt = now
        guard moving else { return 1 }
        lookRestTask?.cancel()
        lookRestTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(
                Int(Self.lookRest * 1000) + 50))
            guard !Task.isCancelled, let self, self.stageDrawnSmall else {
                return
            }
            self.redrawAdjusted()
        }
        return liveScale
    }

    /// A live draw shown in the current state's place: its surface alone,
    /// laid out by the current picture's own pixels (the canvas stretches
    /// it to them) until the draw at its size replaces both. False when
    /// the current picture is not the one it was drawn for (another
    /// shape): nothing shown.
    private func showSmall(_ surface: IOSurface) -> Bool {
        guard currentSlot == .a, let img = stage.a, img.width > 0
        else { return false }
        let k = Double(surface.width) / Double(img.width)
        guard k < 1, abs(Double(surface.height)
                         - Double(img.height) * k) <= 1.5 else {
            return false
        }
        stage.aSurface = surface
        stageDrawnSmall = true
        lookDraws.small += 1
        lookDraws.shownAt = CACurrentMediaTime()
        return true
    }

    /// `original` a power of two smaller (1 / 2^level), kept while it is
    /// the picture drawn -- made once, the first live draw that needs it.
    private func keptLevel(_ level: Int, of original: CGImage) -> CGImage? {
        guard let kept = originalLevels,
              kept.of == ObjectIdentifier(original) else { return nil }
        return kept.levels[level]
    }
    private func keepLevel(_ img: CGImage, _ level: Int,
                           of original: CGImage) {
        let id = ObjectIdentifier(original)
        if originalLevels?.of != id { originalLevels = (id, [:]) }
        originalLevels?.levels[level] = img
    }

    /// The stack flattened to a file -- what a drag from the stage
    /// carries: the whole picture, as the stage shows it.
    func flattenedFile() -> URL? {
        guard let core, let projectId, let pic = stagePicture else {
            return nil
        }
        persistAdjustments()
        persistCrop()
        try? FileManager.default.createDirectory(
            at: Self.shareRoot, withIntermediateDirectories: true)
        let out = Self.shareRoot.appendingPathComponent(exportFileName)
        return core.flatten(project: projectId, asset: pic.id,
                            to: out.path,
                            page: pic.isPaged ? stagePage : 0).ok ? out : nil
    }

    /// One layer alone, as it shows (its look, on the canvas) -- what a
    /// layer dragged into the prompt carries, to edit by itself.
    func layerFile(_ id: String) -> URL? {
        guard let core, let projectId, let pic = stagePicture,
              let layer = pic.layerStack.first(where: { $0.id == id }),
              !layer.isEmpty else { return nil }
        persistAdjustments()
        persistCrop()
        try? FileManager.default.createDirectory(
            at: Self.shareRoot, withIntermediateDirectories: true)
        let base = (exportFileName as NSString).deletingPathExtension
        let out = Self.shareRoot.appendingPathComponent(
            "\(base) \(layer.title).png")
        return core.flatten(project: projectId, asset: pic.id, to: out.path,
                            only: id,
                            page: pic.isPaged ? stagePage : 0).ok ? out : nil
    }

    // MARK: Favor's Custom

    /// Favor chosen: a preset, or Custom -- which starts from the preset
    /// it replaces the first time a family has none of its own, and opens
    /// its panel.
    func choosePreference(_ p: Preference) {
        guard p != preference else {
            if p == .custom { toggleTuning() }
            return
        }
        if p == .custom {
            customBase = preference
            preference = .custom
            refreshTuning()
            showsTuning = true
        } else {
            preference = p
            showsTuning = false
        }
    }

    /// Custom's panel from what opens it -- Favor's Custom again, or its
    /// summary beside it: shut if it was open as the click began, else
    /// opened.
    func toggleTuning() {
        let wasOpen = tuningOpenAtPress || showsTuning
        tuningOpenAtPress = false
        if wasOpen {
            showsTuning = false
        } else {
            refreshTuning()
            showsTuning = true
        }
    }

    /// Notes, at each press, whether Custom's panel was open (installed
    /// once, by the card that shows Favor).
    func watchTuningPresses() {
        guard tuningPressWatch == nil else { return }
        tuningPressWatch = NSEvent.addLocalMonitorForEvents(
            matching: .leftMouseDown
        ) { [weak self] event in
            MainActor.assumeIsolated {
                if let self { self.tuningOpenAtPress = self.showsTuning }
            }
            return event
        }
    }

    /// The edit is a picture's (the options of an edit, for its model).
    private var tuningIsEdit: Bool { activeModality == .image && willEdit }
    /// A clip is continued: a model's presets are its continuation ones
    /// (core TuningContext::continuation).
    private var tuningContinues: Bool {
        usesReferences && referenceRequest.cont != nil
    }

    /// Whose Custom values they are: the model Start runs (a quantized
    /// variant its source's). Not its family's: MiniMax H3's FL2VA and
    /// Ref2VA are one family with Turbo LoRAs, steps and shifts of their
    /// own.
    private var tuningKey: String { baseModel(runningModel) }

    /// The Custom values of the model Start runs. A save from before
    /// (by family) is taken for a model alone of its role in its family.
    private var customTuning: Tuning? {
        if let t = customTunings[tuningKey] { return t }
        guard let m = runningModelInfo,
              catalog.filter({
                  $0.family == m.family && $0.role == m.role
                      && $0.quantizeFrom == nil
              }).count == 1 else { return nil }
        return customTunings[m.family]
    }

    /// The options for the model Start runs, settled with its Custom
    /// values (its first time: the preset's, kept as its own; an older
    /// save's Turbo selector folded into the LoRA list).
    func refreshTuning() {
        guard preference == .custom, let core, !runningModel.isEmpty,
              runningModelInfo != nil else {
            tuningInfo = nil
            return
        }
        let kept = customTuning
        let info = core.tuning(model: runningModel,
                               preference: customBase.rawValue,
                               edit: tuningIsEdit,
                               continues: tuningContinues,
                               controls: controlItem != nil,
                               overrides: kept?.json ?? [:])
        tuningInfo = info
        if let info, customTunings[tuningKey] == nil
            || kept?.choices["turbo"] != nil {
            customTunings[tuningKey] = info.tuning
            saveCustomTunings()
        }
    }

    /// Weights Custom has on whose files are gone (core models::left_out:
    /// "wanted", not found) -- each LoRA's, DiT's and VAE's name -- which
    /// a generation leaves out.
    func leftOutWeights(_ info: TuningInfo?) -> [String] {
        guard let info else { return [] }
        let loras = info.tuning.loras.filter { $0.missing && $0.on }
            .map { info.name($0) }
        let parts = ["dits", "vaes"]
            .flatMap { info.tuning.checkpoints[$0] ?? [] }
            .filter { $0.missing && $0.on }
            .map(\.name)
        return loras + parts
    }

    /// Start's word for them, once its task is begun.
    func warnLeftOut(_ names: [String]) {
        let list = names.formatted(.list(type: .and))
        flash(String(localized: "Not found, so left out: \(list). The generation runs without them; put the files back, or remove them from Custom's list."), level: .warning)
    }
    /// What `start` found left out, said by `began`.
    @ObservationIgnored private var startLeftOut: [String] = []

    /// Custom's values settled by the core, kept as the family's. With
    /// `stepsFollow` the steps are left to the preset's count for what
    /// changed (an adapter's own).
    func settleTuning(_ t: Tuning, stepsFollow: Bool = false) {
        guard let core else { return }
        var json = t.json
        if stepsFollow { json["steps"] = nil }
        guard let next = core.tuning(model: runningModel,
                                     preference: customBase.rawValue,
                                     edit: tuningIsEdit,
                                     continues: tuningContinues,
                               controls: controlItem != nil,
                                     overrides: json) else { return }
        tuningInfo = next
        customTunings[tuningKey] = next.tuning
        saveCustomTunings()
    }

    // TuningHost: the card's Custom, for the model Start runs.
    var tuningTitle: String { runningModelInfo?.name ?? "" }
    var tuningRegenerates: Bool { regenerateDraft != nil }
    var tuningCore: CoreService? { core }
    func tuningWarn(_ text: String) { flash(text, level: .warning) }
    func tuningNote(_ text: String) { flash(text, level: .info) }
    var tuningModel: String { runningModel }
    var tuningProject: String? { projectId }
    var tuningBase: Preference { customBase }
    func loadTuning(_ t: Tuning, base: Preference?) {
        if let base, base != .custom { customBase = base }
        settleTuning(t)
    }

    /// Custom back to a preset's values, for this model: its LoRA list
    /// is the preset's (the Turbo LoRA, on, when it runs one), and the
    /// weights dropped before stay listed, off.
    func resetTuning(to p: Preference) {
        guard let core, runningModelInfo != nil else { return }
        let before = tuningInfo?.tuning
        customBase = p
        guard let preset = core.tuning(model: runningModel,
                                       preference: p.rawValue,
                                       edit: tuningIsEdit,
                                       continues: tuningContinues,
                               controls: controlItem != nil,
                                       overrides: [:]) else { return }
        var t = preset.tuning
        for var l in before?.loras ?? []
            where !t.loras.contains(where: { $0.path == l.path }) {
            l.on = false
            t.loras.append(l)
        }
        for (key, cs) in before?.checkpoints ?? [:] {
            t.checkpoints[key] = cs.map { var c = $0; c.on = false; return c }
        }
        let info = core.tuning(model: runningModel, preference: p.rawValue,
                               edit: tuningIsEdit,
                               continues: tuningContinues,
                               controls: controlItem != nil, overrides: t.json)
            ?? preset
        tuningInfo = info
        customTunings[tuningKey] = info.tuning
        saveCustomTunings()
    }

    /// What a request says: the preset Custom started from, with Custom's
    /// values; or the preset.
    private var sentPreference: Preference {
        preference == .custom ? customBase : preference
    }
    private var sentTuning: [String: Any]? {
        guard preference == .custom, let t = customTuning else {
            return nil
        }
        return t.json
    }

    /// "8 steps · HyperFlow · Sol · int8": Custom's values, briefly.
    var customSummary: String {
        guard let info = tuningInfo else { return Preference.custom.hint }
        let t = info.tuning
        var parts: [String] = []
        if let n = t.numbers["steps"] {
            let steps = String(Int(n.rounded()))
            parts.append(String(localized: "\(steps) steps"))
        }
        if t.loras.contains(where: { $0.on && $0.path == info.turboLoRA }) {
            parts.append(String(localized: "Turbo"))
        }
        let names: [(String, String)] = [
            ("hyperflow", String(localized: "HyperFlow")),
            ("pika_flex", String(localized: "Pika H3 Flex")),
            ("pi_h3", String(localized: "pi-H3")),
            ("ultraframe", String(localized: "UltraFrame")),
            ("hyperflow_flash", String(localized: "HyperFlow H3 Flash")),
            ("taomate", String(localized: "TaoMate")),
            ("taomate_lora", String(localized: "LoRA only")),
            ("vdn", String(localized: "VDN")),
            ("sol_attn", String(localized: "Sol")),
            ("sage_attn", String(localized: "Sage")),
            ("i8_gemm", String(localized: "int8")),
            ("vae_i8_gemm", String(localized: "VAE int8")),
            ("ane_ffn", String(localized: "ANE")),
            ("motion_cache", String(localized: "MotionCache")),
        ]
        for (k, name) in names where t.flags[k] == true {
            // int8's tier, past its default: "int8 Per Token".
            if k == "sol_attn", t.choices["sol_threshold"] == "exact" {
                parts.append(String(localized: "Sol exact"))
            } else if k == "i8_gemm", let tier = t.choices["i8_gemm_tier"],
               tier != "accurate" {
                let shown = TuningPanel.choiceLabel("i8_gemm_tier", tier)
                parts.append(String(localized: "int8 \(shown)"))
            } else if k == "vae_i8_gemm",
                      let tier = t.choices["vae_i8_gemm_tier"],
                      tier != "accurate" {
                let shown = TuningPanel.choiceLabel("vae_i8_gemm_tier", tier)
                parts.append(String(localized: "VAE int8 \(shown)"))
            } else if k == "ane_ffn", t.flags["ane_int8"] == true {
                // The Neural Engine's int8: "ANE int8 Per Token".
                let shown = TuningPanel.choiceLabel(
                    "ane_int8_tier", t.choices["ane_int8_tier"] ?? "token")
                parts.append(String(localized: "ANE int8 \(shown)"))
            } else {
                parts.append(name)
            }
        }
        for l in t.loras where l.on && l.path != info.turboLoRA {
            parts.append(l.name)
        }
        for key in ["dits", "vaes"] {
            if let c = t.checkpoints[key]?.first(where: { $0.on }) {
                parts.append(c.name)
            }
        }
        return parts.joined(separator: " · ")
    }

    private static let customTuningsKey = "favor.custom"

    /// A scripted snapshot run neither reads nor writes them: it would
    /// start from (and leave behind) values of a session that is not its.
    private static var keepsCustomTunings: Bool {
        ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] == nil
    }

    private static func loadCustomTunings() -> [String: Tuning] {
        guard keepsCustomTunings,
              let d = UserDefaults.standard.data(forKey: customTuningsKey),
              let t = try? JSONDecoder().decode([String: Tuning].self,
                                                from: d) else { return [:] }
        return t
    }

    private func saveCustomTunings() {
        guard Self.keepsCustomTunings else { return }
        if let d = try? JSONEncoder().encode(customTunings) {
            UserDefaults.standard.set(d, forKey: Self.customTuningsKey)
        }
    }

    /// A composer tray opened (or none): Adjust, Crop and Trim work on the
    /// stage, not the words -- the prompt box shrinks to its three rows,
    /// and grows back as it was when the tray goes, unless its own toggle
    /// was used meanwhile. The generation card does so too where the
    /// window is short: when the composer, `grows` taller by it (and by
    /// the box grown back, `regrows`, if a tray had shrunk it), would
    /// leave the picture above less than `pictureShare` of the height.
    /// Run from the view (onChange), not a didSet.
    func panelChanged(to p: ComposerPanel?, grows: CGFloat = 0,
                      regrows: CGFloat = 0) {
        promptSizeChosen = false
        let stageWork = p == .adjust || p == .crop || p == .trim
            || p == .audio
        let needs = grows + (compactForPanel && promptCompact ? regrows : 0)
        let shortOfRoom = p == .generate && !promptImmersive
            && editorRoom > 0
            && pictureRoom - needs < editorRoom * Self.pictureShare
        // Trim's ← and → step the clip: the prompt gives up the keyboard
        // (its caret took them; a click in it gets them back).
        if p == .trim, let w = editorWindow, w.firstResponder is NSText {
            w.makeFirstResponder(nil)
        }
        if stageWork || shortOfRoom {
            if !promptCompact {
                compactForPanel = true
                withAnimation(Self.motion) { promptCompact = true }
            }
        } else if compactForPanel {
            compactForPanel = false
            if promptCompact {
                withAnimation(Self.motion) { promptCompact = false }
            }
        }
    }

    /// The prompt box's own toggle (its corner button): the person's
    /// choice, which a tray closing leaves as it is.
    func togglePromptCompact() {
        compactForPanel = false
        if openPanel == .generate { promptSizeChosen = true }
        withAnimation(Self.motion) { promptCompact.toggle() }
    }

    /// Laid out again (SimpleView's measures) with the generation card
    /// open: the picture left less than its share -- the prompt grown by
    /// typing, a paste, a long suggestion used, the window made shorter --
    /// and the box goes to its three rows, as the card opening short of
    /// room makes it; it grows back when the card goes. Once the layout's
    /// measures are all in.
    func roomMeasured() {
        guard openPanel == .generate, !roomCheckQueued else { return }
        roomCheckQueued = true
        Task { @MainActor [weak self] in
            guard let self else { return }
            self.roomCheckQueued = false
            guard self.openPanel == .generate, !self.promptCompact,
                  !self.promptSizeChosen, !self.promptImmersive,
                  self.editorRoom > 0,
                  self.pictureRoom < self.editorRoom * Self.pictureShare
            else { return }
            self.compactForPanel = true
            withAnimation(Self.motion) { self.promptCompact = true }
        }
    }

    /// What the empty prompt box says: how the model Start runs reads a
    /// prompt -- a song's style and lyrics, speech's fields and words, a
    /// clip's action and sound, a picture's description -- by what that
    /// model does, not only the tab.
    var promptHint: String {
        if inVoiceOver {
            return String(localized: "Voice-over: press Record and speak as the timeline plays. No prompt is used.")
        }
        let caps = catalog.first { $0.id == runningModel }?.capabilities
            ?? []
        switch activeModality {
        case .audio:
            if caps.contains("text-to-speech") {
                return String(localized: "Type the words to speak — or drop in a voice to speak in")
            }
            return String(localized: "Describe the music — genre, mood, instruments, voice — then add lyrics under [Verse] and [Chorus]")
        case .video:
            if caps.contains("reference-to-video")
                && !caps.contains("text-to-video") {
                return String(localized: "Drop in pictures, clips and sounds, and name them <Picture 1>, <Video 1>, <Audio 1>")
            }
            return String(localized: "Describe the clip and its sound — or drop in a picture to open on")
        case .image:
            if caps.contains("image-edit") {
                return String(localized: "Describe the picture — or drop in pictures and say what to change")
            }
            return String(localized: "Describe the picture — subject, setting, light, style")
        case .procedural:
            if agent?.listening == true {
                return String(localized: "Say what to change — another palette, slower, a loop")
            }
            if let a = agent, !a.ended {
                return String(localized: "Say more — it reads it at its next turn")
            }
            return String(localized: "Describe what to draw — “a starfield warping into hyperspace”, “these photos as a turning cube” — drop in pictures, clips or a program to use")
        case .agent:
            if agent?.listening == true {
                if agentSkills != "full" {
                    return String(localized: "Reply — paste or drop pictures to talk about them")
                }
                return String(localized: "Tell the agent what to do next")
            }
            // At work: what is said now is told at its next turn.
            if let a = agent, !a.ended {
                return String(localized: "Tell the agent more — it reads it at its next turn")
            }
            // A tab without Valtz's tools: a chat.
            if agentSkills != "full" {
                return String(localized: "Ask anything — paste or drop pictures to talk about them")
            }
            return String(localized: "Ask for something to make — “a five-slide deck on the water cycle, a picture on each”")
        }
    }

    /// A model's name, from the catalog.
    func modelName(_ id: String) -> String {
        catalog.first { $0.id == id }?.name ?? id
    }

    /// Video and audio are listed (Auto's order is settled), but nothing
    /// runs for them until a model that makes them is installed here --
    /// for clips, from words or from references: either has the same
    /// rows, Length among them.
    var modalityRuns: Bool {
        switch activeModality {
        case .image: true
        case .video: !autoPick("generate").isEmpty
            || !autoPick("edit").isEmpty
        default: !autoPick("generate").isEmpty
        }
    }

    func capability(_ id: String) -> CapabilityStatus? {
        capabilities.first { $0.capability == id }
    }

    var installedImageModels: [ModelOption] {
        capability("text-to-image")?.options.filter {
            $0.state == "installed" && $0.fits
        } ?? []
    }

    var imageModelName: String {
        imageModel.isEmpty ? String(localized: "No model")
                           : modelName(imageModel)
    }

    var installedEditModels: [ModelOption] {
        guard capability("image-edit")?.availability == "ready" else {
            return []
        }
        return capability("image-edit")?.options.filter {
            $0.state == "installed" && $0.fits
        } ?? []
    }

    var editModelName: String {
        editModel.isEmpty ? String(localized: "No edit model")
                          : modelName(editModel)
    }

    /// Start will EDIT: a picture is attached and an edit model is
    /// installed. The result is the size set in the drawer -- the base's
    /// own unless changed (its custom size).
    var willEdit: Bool {
        activeModality == .image && !editModel.isEmpty && hasEditPictures
    }

    /// Pictures an edit would use are attached to the prompt.
    var hasEditPictures: Bool {
        promptAttachments.contains { $0.kind == "image" }
    }

    var assistantReady: Bool {
        capability("prompt-enhance")?.availability == "ready"
    }

    /// A model downloaded from `source` ("" the one chosen), into the
    /// slow models folder where `storage` is "slow".
    func download(model: String, token: String = "", source: String = "",
                  storage: String = "") {
        guard let core else { return }
        downloadFailures[model] = nil
        let r = core.downloadModel(model, token: token, source: source,
                                   storage: storage)
        if !r.ok {
            note("error", r.message)
            downloadFailures[model] = r.message
        }
    }

    /// Where downloads come from (Settings › Capabilities' Download From),
    /// kept by the core for every download after; the page follows
    /// through models.changed.
    func setDownloadSource(_ name: String) {
        guard let core else { return }
        let r = core.setDownloadSource(name)
        if !r.ok { flash(r.message, level: .error) }
    }

    /// The version a line of versions runs (Settings › Capabilities'
    /// version pop-up: lightx2v's Turbo LoRAs), "" Automatic -- kept by
    /// the core; the page follows through models.changed.
    func setModelVersion(line: String, version: String) {
        guard let core else { return }
        let r = core.setModelVersion(line, version)
        if !r.ok { flash(r.message, level: .error) }
    }

    /// Settings › General › Memory: the wired limit as the core has it --
    /// set only when it changed, so a page reading it every two seconds
    /// is drawn again only then.
    func refreshWiredLimit() {
        guard let core else { return }
        let w = DTO.decode(WiredLimit.self, core.wiredLimitJSON())
        if w != wiredLimit { wiredLimit = w }
    }

    /// A wired limit set (bytes; 0 Automatic): kept by the core and given
    /// to the engine -- a lower one once the work under way ends.
    func setWiredLimit(_ bytes: Int64) {
        guard let core else { return }
        let r = core.setWiredLimit(bytes)
        if !r.ok { flash(r.message, level: .error) }
        refreshWiredLimit()
    }

    /// Settings › General › Reproducibility as the core has it -- set
    /// only when it changed (another window's Settings may have set it).
    func refreshReproducibility() {
        guard let core else { return }
        let r = DTO.decode(Reproducibility.self, core.reproducibilityJSON())
        if r != reproducibility { reproducibility = r }
    }

    func refreshAssetNaming() {
        guard let core else { return }
        let n = DTO.decode(AssetNaming.self, core.assetNamingJSON())
        if n != assetNaming { assetNaming = n }
    }

    /// How generated assets are named from now on ("type", "summary"):
    /// kept by the core for every result after.
    func setAssetNaming(_ generated: String) {
        guard let core else { return }
        let r = core.setAssetNaming(["generated": generated])
        if !r.ok { flash(r.message, level: .error) }
        refreshAssetNaming()
    }

    /// A switch of it set ("skip_autotune", "lock_ane_split"): kept by the
    /// core for every job after -- the next picture, clip or sound.
    func setReproducibility(_ changes: [String: Any]) {
        guard let core else { return }
        let r = core.setReproducibility(changes)
        if !r.ok { flash(r.message, level: .error) }
        refreshReproducibility()
    }

    /// A row's download: from `source` -- Hugging Face asking for a gated
    /// model's license and token first (its sheet); another source's gate,
    /// if it has one, is its own and answers in the row.
    func startDownload(_ m: CapabilityTree.Member, from source: String,
                       storage: String = "") {
        if m.isGated && source == "huggingface" {
            gatedStorage = storage
            gatedDownload = m
        } else {
            download(model: m.model, source: source, storage: storage)
        }
    }

    /// A model moved between the models folder and the slow one
    /// (Settings › Capabilities' drive button): `to` "fast" | "slow" --
    /// a task of the core's, its bar on the row.
    func moveModel(_ m: CapabilityTree.Member, to: String) {
        guard let core else { return }
        let r = core.moveModel(m.model, to: to)
        if !r.ok { flash(r.message, level: .error) }
        refreshLocations()
    }

    /// The gated sheet's Download: the token goes to this download only
    /// -- through the core into the fetch, in memory -- and the sheet
    /// closes, taking it with it.
    func downloadGated(_ member: CapabilityTree.Member, token: String) {
        let t = token.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !t.isEmpty else { return }
        // The sheet is Hugging Face's gate: from there, whatever is chosen.
        download(model: member.model, token: t, source: "huggingface",
                 storage: gatedStorage)
        gatedDownload = nil
        gatedStorage = ""
    }

    /// A running download PAUSED (Capabilities' pause button): what came
    /// down stays -- the row's Resume goes on from there, a launch later
    /// too. What waited for it fails, saying the download was stopped.
    func pauseDownload(model: String) {
        guard let core else { return }
        let r = core.stopDownload(model, discard: false)
        if r.ok { downloadStopping[model] = false } else { flash(r.message, level: .error) }
    }

    /// A download CANCELLED -- running, queued, or paused before: what
    /// came down is deleted (by the core, once the download has let go of
    /// its files), the model back to not installed.
    func cancelDownload(model: String) {
        guard let core else { return }
        downloadFailures[model] = nil
        let downloading = jobs.values.contains {
            $0.purpose == "download" && $0.model == model
                && ($0.state == "queued" || $0.state == "running")
        }
        let r = core.stopDownload(model, discard: true)
        if !r.ok {
            flash(r.message, level: .error)
        } else if downloading {
            downloadStopping[model] = true
        }
    }

    /// A quantized variant made here from its source (Settings ›
    /// Capabilities' Quantize): a job, its row's progress.
    func quantize(model: String) {
        guard let core else { return }
        let r = core.quantizeModel(model)
        if !r.ok { flash(r.message, level: .error) }
    }

    func rescanModels() {
        core?.rescanModels()
        refreshMachine()
    }

    /// A model used from a file or folder where it already is -- its files
    /// checked first: what was found, refused or linked, stays under its
    /// row (`modelChecks`).
    func linkModel(_ id: String, to url: URL) {
        guard let core else { return }
        let r = core.linkModel(id, path: url.path)
        if let check = ModelCheck(r["check"] as? [String: Any]) {
            modelChecks[id] = check
        } else if !r.ok {
            modelChecks[id] = nil
            flash(r.message, level: .error)
        }
        refreshMachine()
    }

    /// `parts`: the Draw Things checkpoints its parts run from let go,
    /// the model's own used again.
    func unlinkModel(_ id: String, parts: Bool = false) {
        guard let core else { return }
        let r = core.unlinkModel(id, parts: parts)
        if !r.ok { flash(r.message, level: .error) }
        modelChecks[id] = nil
        refreshMachine()
    }

    /// Its files, where it is installed, checked as a link's are.
    func checkModel(_ id: String) {
        guard let core else { return }
        let r = core.checkModel(id)
        if let check = ModelCheck(r["check"] as? [String: Any]) {
            modelChecks[id] = check
        } else if !r.ok {
            flash(r.message, level: .error)
        }
    }

    /// How fast its files come off where it is now (Settings ›
    /// Capabilities, a model past 10 GB): up to ten seconds of reads off
    /// the main thread; the result kept by the core, in its row.
    func testReadSpeed(_ id: String) {
        guard let core, readSpeedTesting == nil else { return }
        readSpeedTesting = id
        readSpeedNotes[id] = nil
        Task {
            let r = await Task.detached(priority: .userInitiated) {
                core.measureReadSpeed(id)
            }.value
            if !r.ok {
                readSpeedNotes[id] = .init(level: "error", text: r.message)
            } else if let s = DTO.decode(CapabilityTree.ReadSpeed.self,
                                         r["speed"]) {
                readSpeedNotes[id] = Self.readSpeedNote(s)
            }
            capabilityTree = DTO.decode(CapabilityTree.self,
                                        core.capabilityTreeJSON())
            readSpeedTesting = nil
        }
    }

    /// What a read-speed test leaves to say under its row: nothing read
    /// (all in memory already, or a file that would not read), or other
    /// work beside it.
    static func readSpeedNote(_ s: CapabilityTree.ReadSpeed)
        -> ModelCheck.Note? {
        if s.read == 0 && !s.error.isEmpty {
            return .init(level: "error", text: s.error)
        }
        if s.read == 0 && s.cached > 0 {
            return .init(level: "info", text: String(localized: "All of it is in memory already, so nothing came off the drive to time. Test again once other work has used the memory."))
        }
        if s.busy {
            return .init(level: "warning", text: String(localized: "Other work ran during the test and shared the drive: the figure may be low."))
        }
        return nil
    }

    /// Its download replaced by a copy quantized to `bits` (Settings ›
    /// Capabilities' compress button, once confirmed) -- or, keeping the
    /// original, the copy in use beside it, to try first: a job, its row's
    /// progress; refused, why under the row.
    func compress(model: String, bits: Int, keepOriginal: Bool = false) {
        guard let core else { return }
        compressNotes[model] = nil
        let r = core.compressModel(model, bits: bits,
                                   keepOriginal: keepOriginal)
        if !r.ok {
            compressNotes[model] = .init(level: "error", text: r.message)
        }
    }

    /// A copy kept beside its original: which one the model runs from
    /// now on (its compress menu).
    func useCompressed(model: String, _ compressed: Bool) {
        guard let core else { return }
        compressNotes[model] = nil
        let r = core.useCompressed(model, compressed)
        if !r.ok {
            compressNotes[model] = .init(level: "error", text: r.message)
        }
        refreshMachine()
    }

    /// ...and one of the two kept, the other deleted -- asked first
    /// (`compressKeepAsk`): what it freed, under the row.
    func keepCompressed(model: String, _ compressed: Bool) {
        guard let core else { return }
        let r = core.keepCompressed(model, compressed)
        if r.ok {
            let freed = Int64(r["freed"] as? Int ?? 0)
                .formatted(.byteCount(style: .file))
            compressNotes[model] = .init(
                level: "info",
                text: compressed
                    ? String(localized: "The compressed copy kept, its original deleted: \(freed) freed.")
                    : String(localized: "The original kept, the compressed copy deleted: \(freed) freed."))
        } else {
            compressNotes[model] = .init(level: "error", text: r.message)
        }
        refreshMachine()
    }

    /// The agentic helper chosen ("" Auto), kept by the core for later
    /// runs and valtzctl.
    func chooseHelper(_ id: String) {
        guard let core else { return }
        let r = core.chooseAssistant(id)
        if !r.ok { flash(r.message, level: .error) }
        helpers = DTO.decode(HelperList.self, core.assistantsJSON())
        refreshAgentPlan()
    }

    /// The micro agent's model ("" Auto, "off", an id) or one of its
    /// tasks ("names", "refine", "enhance") switched, kept by the core.
    func setMicro(_ changes: [String: Any]) {
        guard let core else { return }
        let r = core.setMicro(changes)
        if !r.ok { flash(r.message, level: .error) }
        helpers = DTO.decode(HelperList.self, core.assistantsJSON())
    }

    /// How a helper thinks, for Enhance and the agent's turns on it.
    func setHelperThinking(_ model: String, level: String) {
        guard let core else { return }
        let r = core.setHelperThinking(model, level: level)
        if !r.ok { flash(r.message, level: .error) }
        helpers = DTO.decode(HelperList.self, core.assistantsJSON())
    }

    /// What the helper drafts with: "mtp", or "dflash" at `bits`.
    func setHelperDrafter(_ kind: String, bits: Int) {
        guard let core else { return }
        let r = core.setAssistantDrafter(kind, bits: bits)
        if !r.ok { flash(r.message, level: .error) }
        helpers = DTO.decode(HelperList.self, core.assistantsJSON())
    }

    /// The helper's context at most, in tokens; 0: Auto (its own, as far
    /// as this Mac's memory holds it).
    func setHelperContext(_ tokens: Int) {
        guard let core else { return }
        let r = core.setAssistantContext(tokens)
        if !r.ok { flash(r.message, level: .error) }
        helpers = DTO.decode(HelperList.self, core.assistantsJSON())
        // What the agent's model holds counts its context.
        refreshAgentPlan()
    }

    /// The agent's settings read again -- what its model holds (`plan`)
    /// follows the helper chosen and its Context.
    func refreshAgentPlan() {
        guard let core, agentSettings != nil else { return }
        agentSettings = DTO.decode(AgentSettings.self,
                                   core.agentSettingsJSON())
            ?? agentSettings
    }

    /// How long the helper stays loaded after a request, in seconds.
    func setHelperKeepLoaded(_ seconds: Double) {
        guard let core else { return }
        let r = core.setAssistantKeepLoaded(seconds)
        if !r.ok { flash(r.message, level: .error) }
        helpers = DTO.decode(HelperList.self, core.assistantsJSON())
    }

    /// An upscaler's option set (Settings › Upscaling), kept by the core
    /// for every later upscale -- valtzctl's too.
    func setUpscaleOption(_ model: String, _ key: String, _ value: Any) {
        guard let core else { return }
        let r = core.setUpscaleTuning(model, [key: value])
        if !r.ok { flash(r.message, level: .error) }
        (upscalers, upscalerKinds) = core.upscaleSettings()
    }

    /// An upscaler back at its defaults.
    func resetUpscaler(_ model: String) {
        guard let core else { return }
        let r = core.setUpscaleTuning(model, [:], reset: true)
        if !r.ok { flash(r.message, level: .error) }
        (upscalers, upscalerKinds) = core.upscaleSettings()
    }

    /// An interpolator's option set (Settings › Temporal Resampling),
    /// kept by the core for every later interpolation -- valtzctl's too.
    func setInterpolateOption(_ model: String, _ key: String, _ value: Any) {
        guard let core else { return }
        let r = core.setInterpolateTuning(model, [key: value])
        if !r.ok { flash(r.message, level: .error) }
        (interpolators, interpolatorPick) = core.interpolateSettings()
    }

    func resetInterpolator(_ model: String) {
        guard let core else { return }
        let r = core.setInterpolateTuning(model, [:], reset: true)
        if !r.ok { flash(r.message, level: .error) }
        (interpolators, interpolatorPick) = core.interpolateSettings()
    }

    /// The interpolator Render Interpolated runs ("" Auto).
    func useInterpolator(_ model: String) {
        guard let core else { return }
        let r = core.useInterpolator(model)
        if !r.ok { flash(r.message, level: .error) }
        (interpolators, interpolatorPick) = core.interpolateSettings()
        assetOperations = core.assetOperations()
    }

    /// The upscaler Render Upscaled runs for `kind` ("" Auto), kept by
    /// the core -- valtzctl's `upscaler use` too.
    func useUpscaler(kind: String, _ model: String) {
        guard let core else { return }
        let r = core.useUpscaler(kind: kind, model)
        if !r.ok { flash(r.message, level: .error) }
        (upscalers, upscalerKinds) = core.upscaleSettings()
        assetOperations = core.assetOperations()
    }

    /// A video summary's seconds a frame (DESIGN §4i); 0: Auto.
    func setVideoEvery(_ seconds: Double) {
        guard let core else { return }
        let r = core.setVideoEvery(seconds)
        if !r.ok { flash(r.message, level: .error) }
        helpers = DTO.decode(HelperList.self, core.assistantsJSON())
    }

    /// A video summary's frame size (DESIGN §4i): "standard", "high",
    /// "highest".
    func setVideoSize(_ level: String) {
        guard let core else { return }
        let r = core.setVideoSize(level)
        if !r.ok { flash(r.message, level: .error) }
        helpers = DTO.decode(HelperList.self, core.assistantsJSON())
    }

    // MARK: - Navigation

    /// ☰ in the title bar (⌃⌘N, View › Hide Navigation): the navigation
    /// bar hidden or shown again -- the window widened for it where it is
    /// narrower than the editor and the bar need.
    func toggleNav() {
        withAnimation(Self.motion) { navOpen.toggle() }
        fitWindowToNav()
    }

    /// The bar shown in a window at its least: wider by the bar, kept on
    /// the screen. Hidden, the window keeps its width.
    func fitWindowToNav() {
        guard navOpen, let win = editorWindow else { return }
        let room = win.screen?.visibleFrame ?? win.frame
        var f = win.frame
        let need = min(windowMinWidth, room.width)
        guard f.width < need - 0.5 else { return }
        f.size.width = need
        f.origin.x = min(max(f.origin.x, room.minX), room.maxX - need)
        win.setFrame(f, display: true, animate: win.isVisible)
    }

    /// A screen, from the navigation bar's tabs -- the editor to edit:
    /// view-only ends.
    func show(_ s: AppScreen) {
        guard s == screen || !refusedForColorTarget() else { return }
        let was = screen
        // The Agent's: where the person is, read before the screen goes.
        var kept: [String: Any]?
        if s == .agent && was != .agent {
            guard canEnterAgentScreen else { return }
            kept = agentStage
        }
        if s == .editor { setViewOnly(false) }
        // The Gen screen is the editor's own: left for any tab but its.
        leaveGen()
        if s != .atlas { leaveAtlas() }
        // The screen first, the box's target after: switching the target
        // lays the text views out at once -- a pass in which the views read
        // the screen; read before it changed, the navigation bar kept
        // the old tab lit beside the new page.
        withAnimation(Self.motion) { screen = s }
        if let kept { enterAgentScreen(kept: kept) }
        if was == .agent && s != .agent { leaveAgentScreen() }
        if s == .atlas { reloadAtlas(force: true) }
        if s == .trainer { trainer.reload() }
    }

    /// The navigation bar's View tab: the editor, view-only.
    func showViewOnly() {
        let was = screen
        leaveGen()
        leaveAtlas()
        withAnimation(Self.motion) { screen = .editor }
        if was == .agent { leaveAgentScreen() }
        setViewOnly(true)
    }

    func toggleViewOnly() { setViewOnly(!viewOnly) }

    /// ⌘1 ⌘2 ⌘3 ⌘4 (⇧⌘P the Agent's too): the prompt box for that target
    /// -- the editor shown, view only and the timeline left, the box's
    /// target switched, the keyboard in its words. A box that comes back
    /// for it (view only ending, the timeline going) takes the keyboard
    /// as it appears.
    func focusPrompt(_ m: Modality) {
        guard targetEnabled(m), closingTasks == nil,
              fleetServing == nil, m.isAgentic || !agentHolds
        else { return }
        if screen != .editor { show(.editor) }
        setViewOnly(false)
        viewOnlyEnded = nil
        if timelineOpen { showTimeline(false) }
        if m != modality {
            withAnimation(Self.motion) { setModality(m) }
        }
        editorWindow?.makeKeyAndOrderFront(nil)
        if let tv = promptBox, let w = tv.window, tv.isEditable {
            w.makeFirstResponder(tv)
        }
    }

    /// ⇧⌘P: the PROMPT box, the keyboard in it to type. With the timeline
    /// in its place, the prompt back as it was -- its target kept -- (the
    /// key of the timeline's switch back, shown on it under ⌘?); else the
    /// Agent's box (View › Agent Prompt). The key monitor's: a menu item
    /// takes one key.
    func promptKey(_ e: NSEvent) -> Bool {
        let mods = e.modifierFlags.intersection(.deviceIndependentFlagsMask)
            .subtracting([.numericPad, .function, .capsLock])
        guard mods == [.command, .shift],
              e.keyCode == 35
                || e.charactersIgnoringModifiers?.lowercased() == "p",
              closingTasks == nil, fleetServing == nil
        else { return false }
        if !e.isARepeat {
            focusPrompt(composerShowsTimeline ? modality : .agent)
        }
        return true
    }

    /// A NEW project -- File › New…, New Anonymous Project, Start Over --
    /// is made to be worked on: shown in the editor, the Log screen left
    /// and view only ended. What view only put away was the project
    /// before's: it stays away. The prompt box takes the keyboard as it
    /// comes, as at any start.
    private func showEditorForNewProject() {
        viewOnlyPutAway = nil
        show(.editor)
        viewOnlyEnded = nil
    }

    /// VIEW ONLY on or off (`viewOnly`). On: the Prompt Editor left, the
    /// markup's selection let go and its toolbar put away, the keyboard
    /// taken from the text it was in (the box goes); off: those back as
    /// they were.
    func setViewOnly(_ on: Bool) {
        guard on != viewOnly else { return }
        if on {
            viewOnlyPutAway = (markupOpen, promptImmersive)
            if markupOpen { commitSelection() }
            editorWindow?.makeFirstResponder(nil)
            withAnimation(Self.motion) {
                if promptImmersive { exitImmersivePrompt() }
                markupOpen = false
                viewOnly = true
            }
        } else {
            let back = viewOnlyPutAway
            viewOnlyPutAway = nil
            viewOnlyEnded = Date()
            withAnimation(Self.motion) {
                viewOnly = false
                if back?.markup == true { markupOpen = true }
            }
            if back?.immersive == true, !promptImmersive {
                withAnimation(Self.motion) { enterImmersivePrompt() }
            }
        }
    }

    /// TAB toggles VIEW ONLY where nothing in the editor's window takes
    /// keys: no text, list, control or focused Assets list has the
    /// keyboard -- where Tab would move the focus, it still does. Plain
    /// Tab; ⇧Tab is left to the window.
    func viewOnlyKey(_ e: NSEvent) -> Bool {
        guard e.keyCode == 48, screen == .editor, fleetServing == nil,
              let w = e.window, !(w is NSPanel),
              editorWindow == nil || w === editorWindow else { return false }
        let mods = e.modifierFlags.intersection(.deviceIndependentFlagsMask)
            .subtracting([.numericPad, .function, .capsLock])
        guard mods.isEmpty, !assetListFocused else { return false }
        let fr = w.firstResponder
        if fr is NSText || fr is NSTableView || fr is NSOutlineView
            || fr is NSCollectionView || fr is NSControl { return false }
        if !e.isARepeat { toggleViewOnly() }
        return true
    }

    // MARK: - Projects

    func openProject(path: String, createIfMissing: Bool = false) {
        guard let core else { return }
        // Open in another window: that one, in front -- a project is
        // shown in one window at a time.
        if let other = EditorWindows.shared.model(showing: path,
                                                  except: self) {
            other.bringToFront()
            return
        }
        var r = core.openProject(path: path)
        if !r.ok && createIfMissing {
            let name = URL(fileURLWithPath: path)
                .deletingPathExtension().lastPathComponent
            r = core.createProject(path: path, name: name)
        }
        guard r.ok, let id = r["project"] as? String else {
            note("error", String(localized: "Could not open \(path): \(r.message)"))
            flash(String(localized: "Could not open \(path): \(r.message)"), level: .error)
            return
        }
        // The project before goes (its changes were saved, or let go, by
        // confirmClose).
        if let before = projectId, before != id {
            retireProject(before, path: projectPath, anonymous: isAnonymous)
            withAnimation(Self.motion) { resetSession() }
        }
        projectId = id
        projectPath = path
        isAnonymous = false
        refreshDocument()
        loadGuides()
        // What the open found.
        if r["recovered"] as? Bool == true {
            flash(String(localized: "Your unsaved changes were restored. Revert to Saved goes back to the saved version."))
        }
        if let missing = r["missing_extensions"] as? [[String: Any]],
           !missing.isEmpty {
            let names = missing.map {
                ($0["name"] as? String) ?? ($0["id"] as? String) ?? ""
            }.joined(separator: ", ")
            flash(String(localized: "This project uses extensions that aren't installed (\(names)): their parts are skipped, and kept for the next save."), level: .warning)
        }
        projectName = r["name"] as? String
            ?? URL(fileURLWithPath: path).deletingPathExtension()
                .lastPathComponent
        restoreWindowSize()
        reloadAssets()
        // Its work, as it was left: the project's composition -- still,
        // its player where the last Save left it, a timeline in the
        // timeline (not the prompt).
        if let view = projectViews.first {
            putOnStage(view)
            restorePlayhead(on: view)
            showTimeline(view.isTimeline)
        }
        // In the mode it was left in (Gen, Edit, View, Atlas).
        restoreProjectMode()
    }

    /// A Valtz project (its package), as a drop names it.
    nonisolated static func isProjectFile(_ u: URL) -> Bool {
        u.isFileURL && u.pathExtension.lowercased() == "valtz"
    }

    /// A project dropped on the window: opened once the drop is over (an
    /// alert inside the drag would hold the Finder), the one open saved
    /// or let go first -- as the Finder's double-click opens one. The
    /// project already open stays as it is.
    func openDropped(_ url: URL) {
        Task { @MainActor [weak self] in
            guard let self else { return }
            if !isAnonymous, projectId != nil,
               url.standardizedFileURL.path
                   == URL(fileURLWithPath: projectPath).standardizedFileURL
                       .path {
                return
            }
            // Open in another window: that one comes to the front.
            if let other = EditorWindows.shared.model(showing: url.path,
                                                      except: self) {
                other.bringToFront()
                return
            }
            closeProject(.open) { [weak self] in
                self?.rememberPanel(.project, chose: url)
                self?.openProject(path: url.path)
            }
        }
    }

    /// The PROJECT's composition (DESIGN §6a; core project_composition) --
    /// what the stage shows of the work: one, or none until the first
    /// result or a setup.
    var projectViews: [AssetDTO] {
        assets.filter(\.isProject)
    }

    func isProjectView(_ id: String) -> Bool {
        assets.contains { $0.id == id && $0.isProject }
    }

    /// The project set up from the inspector (Information › Project): a
    /// still or a timeline, `width` x `height` (0 x 0: sound alone) --
    /// the project's composition from now on; the old one stays an asset.
    func newProjectComposition(still: Bool, width: Int, height: Int) {
        guard let core, let projectId else { return }
        let r = core.assetOp(project: projectId, "new-composition", [
            "still": still, "width": width, "height": height,
            "as_project": true, "name": projectName ?? "",
        ])
        guard r.ok, let id = r["asset"] as? String else {
            flash(r.message, level: .error)
            return
        }
        reloadAssets()
        if let a = asset(id: id) { putOnStage(a) }
    }

    /// That composition the project's.
    func useAsProject(_ a: AssetDTO) {
        guard let core, let projectId, a.isComposition else { return }
        // Resized before (its canvas then made its frame): its layers'
        // places may move, the panels' values written first.
        flushPanels()
        let r = core.assetOp(project: projectId, "project", ["asset": a.id])
        if !r.ok { flash(r.message, level: .error) }
        reloadAssets()
        if let doc = asset(id: a.id) {
            putOnStage(doc)
        }
    }

    /// A FLAT asset of `a` as it is drawn (a picture, a movie, a sound):
    /// made off the main thread -- a long timeline is encoded.
    func flattenAsset(_ a: AssetDTO) {
        guard let core, let projectId else { return }
        let name = String(localized: "\(a.name), flattened")
        flash(String(localized: "Flattening \(a.name)…"))
        Task { @MainActor [weak self] in
            let r = await Task.detached {
                core.assetOp(project: projectId, "flatten",
                             ["asset": a.id, "name": name])
            }.value
            guard let self else { return }
            if !r.ok { self.flash(r.message, level: .error) }
            self.reloadAssets()
        }
    }

    /// The layer showing a composition, decomposed: that composition's
    /// layers in its place, its placement and time carried over.
    func decomposeLayer(_ id: String) {
        layerOp("decompose", id)
        if let stack = stageStack, !stack.layerStack.contains(where: {
            $0.id == selectedLayer
        }) {
            selectedLayer = ""
            selectedLayers = []
        }
    }

    /// The layer shows a composition (a still, a timeline): it can be
    /// decomposed.
    func showsComposition(_ layer: LayerDTO) -> Bool {
        guard let s = layer.source else { return false }
        return asset(id: s)?.isComposition == true
    }

    /// What a layer shows, as the asset it is.
    func source(of layer: LayerDTO) -> AssetDTO? {
        layer.source.flatMap { s in asset(id: s) }
    }

    /// A change to what the stage shows goes to a COMPOSITION (DESIGN
    /// §6a): a flat or generated asset there is first wrapped in its
    /// edited copy -- the same picture, clip or sound -- which the stage
    /// shows from then on; the original never changes.
    func composedTarget(_ id: String) -> String {
        guard let a = asset(id: id), !a.isDrawn,
              a.kind == "image" || a.kind == "video" || a.kind == "audio",
              let core, let projectId else { return id }
        let r = core.assetOp(project: projectId, "modify", [
            "asset": id,
            "name": String(localized: "\(a.name), edited"),
        ])
        guard r.ok, let made = r["asset"] as? String else {
            note("error", r.message)
            return id
        }
        reloadAssets()
        if stageAssetId == id { stageAssetId = made }
        return made
    }

    func createProject(at url: URL) {
        guard let core else { return }
        let r = core.createProject(
            path: url.path,
            name: url.deletingPathExtension().lastPathComponent)
        if r.ok {
            openProject(path: url.path)
            showEditorForNewProject()
        } else {
            note("error", r.message)
        }
    }

    /// The list read again where it holds linked originals: their states
    /// on disk are read with it.
    func recheckLinks() {
        if assets.contains(where: \.linked) { reloadAssets(force: true) }
    }

    /// `force`: read whatever the project's revision -- a linked
    /// original's state on disk is no record of it.
    func reloadAssets(force: Bool = false) {
        guard let core, let projectId else { return }
        if !force, let read = assetsRead,
           core.assetsRevision(project: projectId) == read {
            return
        }
        let (got, r) = core.assets(project: projectId)
        // Never quietly: a list that cannot be read leaves every new
        // result unfindable, and each one looks failed.
        guard r.ok else {
            note("error", String(localized: "Could not read the project's assets: \(r.message)"))
            return
        }
        guard let got else {
            note("error", String(localized: "Could not read the project's assets: \(String(localized: "unexpected data"))"))
            return
        }
        var list = got.assets
        assetsRead = got.revision
        // A layer showing a MARKUP carries its content, as the markup
        // toolbar and the layer rows read it -- its objects as the list
        // brought them (a few hundred), else the app's own copy of them,
        // fetched only when its stamp is new (markupCopies).
        var markups: [String: MarkupDTO] = [:]
        for i in list.indices where list[i].isMarkupAsset {
            guard var m = list[i].markup else { continue }
            m.objects = copiedObjects(list[i].id, m)
            list[i].markup = m
            markups[list[i].id] = m
        }
        if !markups.isEmpty {
            for i in list.indices where list[i].isComposition {
                guard var ls = list[i].layers else { continue }
                for j in ls.indices {
                    if let s = ls[j].source, let m = markups[s] {
                        ls[j].markup = m
                    }
                }
                list[i].layers = ls
            }
        }
        assets = list
        assetFolders = got.folders
        healPromptRow()
        reloadHistory()
        reloadOutput()
        if screen == .atlas { reloadAtlas() }
        // A picture to edit adjusted before its import finished: record
        // it now that it is an asset.
        if adjustsBase, let url = stageBaseURL,
           let a = asset(forFile: url), a.adjustments != adjustments {
            persistAdjustments()
        }
        if adjustsBase, let url = stageBaseURL,
           let a = asset(forFile: url), a.crop != crop {
            persistCrop()
        }
    }

    /// The objects of markup `id` as `m` says they are now: those the list
    /// brought, kept as the copy; else the copy of that stamp -- the app's
    /// own edits keep it up (followPatch) -- else fetched and kept.
    private func copiedObjects(_ id: String, _ m: MarkupDTO) -> [MarkupObject] {
        if m.inline {
            markupCopies[id] = (m.stamp, m.objects)
            return m.objects
        }
        if let c = markupCopies[id], c.stamp == m.stamp { return c.objects }
        guard let core, let projectId else { return [] }
        let r = core.assetOp(project: projectId, "markup-objects",
                             ["asset": id])
        guard r.ok else {
            note("error", r.message)
            return []
        }
        // One object the app cannot read dropped, not the list.
        let objects = DTO.decode(MarkupDTO.self, ["objects": r["objects"]
                                                  ?? []])?.objects ?? []
        markupCopies[id] = ((r["stamp"] as? String) ?? m.stamp, objects)
        return objects
    }

    /// A patch's reply (the core's patch-objects) laid on the copy of
    /// markup `id`: the changed objects in their places, new ones on top,
    /// the removed gone -- as the core laid them. Kept under the stamp it
    /// gives when the count agrees; else the copy dropped (fetched again).
    func followPatch(_ id: String, _ r: CoreReply) {
        guard let old = markupCopies[id], let stamp = r["stamp"] as? String,
              let count = (r["count"] as? NSNumber)?.intValue else {
            markupCopies[id] = nil
            return
        }
        let changed = DTO.decode(MarkupDTO.self, ["objects": r["objects"]
                                                  ?? []])?.objects ?? []
        let gone = Set((r["removed"] as? [String]) ?? [])
        var objects = gone.isEmpty ? old.objects
            : old.objects.filter { !gone.contains($0.id) }
        var at = Dictionary(objects.indices.map { (objects[$0].id, $0) }) {
            a, _ in a
        }
        for o in changed {
            if let i = at[o.id] {
                objects[i] = o
            } else {
                at[o.id] = objects.count
                objects.append(o)
            }
        }
        markupCopies[id] = objects.count == count ? (stamp, objects) : nil
    }

    /// `placement`: "copy" for files Valtz made (DroppedMedia), deleted
    /// after -- a clip would be linked in place. The import's job.
    @discardableResult
    func importFiles(_ urls: [URL], placement: String? = nil) -> String? {
        // A project's own file -- a result dragged from the stage into the
        // prompt -- is that asset already: nothing to import.
        let fresh = urls.filter { asset(forFile: $0) == nil }
        guard let core, let projectId, !fresh.isEmpty else { return nil }
        // An import ADDS: let through while an agent works, as the core's
        // hold lets it -- a picture attached to a chat's words beside the
        // agent with Valtz's tools (DESIGN §9b).
        var req: [String: Any] = ["project": projectId,
                                  "paths": fresh.map { $0.path }]
        if let placement { req["placement"] = placement }
        let r = core.importFiles(req)
        if !r.ok { note("error", r.message) }
        return r["job"] as? String
    }

    /// The assets files become as their import lands, in their order:
    /// polled, as a drop on the stage waits for its file, until each has
    /// one, the import failed, or a minute went by (nil for those).
    func importedAssets(_ files: [URL], job: String?) async -> [String?] {
        for _ in 0..<600 {
            let ids = files.map { asset(forFile: $0)?.id }
            if !ids.contains(nil) { return ids }
            if let job, let s = jobs[job]?.state,
               s == "failed" || s == "cancelled" {
                return ids
            }
            try? await Task.sleep(for: .milliseconds(100))
        }
        return files.map { asset(forFile: $0)?.id }
    }

    /// What a drop made a file of (DroppedMedia: a promised file, bytes,
    /// a download) into the project: imported as COPIES, the files
    /// deleted once they are assets (or failed); then `then` with the
    /// assets, in order. `folder`: put in that folder of Assets.
    func importMade(_ files: [URL], into folder: String? = nil,
                    then: @escaping @MainActor ([String]) -> Void = { _ in }) {
        guard !files.isEmpty else { return }
        let job = importFiles(files, placement: "copy")
        Task { @MainActor [weak self] in
            let ids = await self?.importedAssets(files, job: job) ?? []
            files.forEach(DroppedMedia.discard)
            let got = ids.compactMap { $0 }
            guard let self else { return }
            if let folder, !folder.isEmpty {
                for id in got { self.moveAsset(id, to: folder) }
            }
            then(got)
        }
    }

    /// Words dropped on Assets -- a passage out of a browser, a text
    /// file's -- kept as TEXT assets (prompts: Use in Prompt puts one in
    /// the box), each named by `names` where it has one.
    @discardableResult
    func addTextAssets(_ texts: [String], names: [String?] = [],
                       into folder: String? = nil) -> [String] {
        guard let core, let projectId else { return [] }
        var made: [String] = []
        for (i, t) in texts.enumerated() {
            var req: [String: Any] = ["project": projectId, "prompt": t]
            if i < names.count, let n = names[i], !n.isEmpty {
                req["prompt_name"] = n
            }
            let r = core.capturePrompt(req)
            if !r.ok {
                flash(r.message, level: .error)
                continue
            }
            if let id = r["asset"] as? String { made.append(id) }
        }
        reloadAssets()
        if let folder, !folder.isEmpty {
            for id in made { moveAsset(id, to: folder) }
        }
        return made
    }

    /// The imported asset for a dropped file, once its import finished.
    /// The prompt row's items that name an asset this project no longer
    /// has -- an undo, a redo or Revert to Saved took away the asset an
    /// item was given (a picture from Assets, the stage captured into the
    /// prompt, Continue's guide, a row picture's own edited copy) -- found
    /// again by their file: an edited copy's file is its original's, a
    /// file imported is its asset. One no asset holds leaves the row,
    /// said. Start sent the id regardless, and the core refused it
    /// ("recipe input 'reference' refers to a missing asset", reported on
    /// a Ref2VA clip). Items still importing name none and are left alone.
    func healPromptRow() {
        guard !assets.isEmpty || !promptAttachments.isEmpty else { return }
        let here = Set(assets.map(\.id))
        var list = promptAttachments
        var gone: [PromptAttachment] = []
        var changed = false
        for i in list.indices {
            guard let a = list[i].asset, !here.contains(a) else { continue }
            changed = true
            if let found = asset(forFile: list[i].url) {
                list[i].asset = found.id
                list[i].ownCopy = false
            } else {
                gone.append(list[i])
            }
        }
        guard changed else { return }
        let goneIds = Set(gone.map(\.id))
        list.removeAll { goneIds.contains($0.id) }
        withAnimation(Self.motion) { promptAttachments = list }
        for g in gone {
            if focusedReference == g.id { endActivation(restore: true) }
            referenceThumbs[g.id] = nil
        }
        promptChanged()
        if !gone.isEmpty {
            let names = gone.map(\.url.lastPathComponent)
                .joined(separator: ", ")
            flash(String(localized: "\(names) is no longer in this project, and left the prompt."), level: .warning)
        }
    }

    func asset(forFile url: URL) -> AssetDTO? {
        let path = url.standardizedFileURL.path
        func same(_ p: String?) -> Bool {
            guard let p, !p.isEmpty else { return false }
            return URL(fileURLWithPath: p).standardizedFileURL.path == path
        }
        // What was imported from there, or the asset whose media it is
        // (a result, dragged in from the stage).
        return assets.last { same($0.sourcePath) || same($0.path) }
    }

    // MARK: - Prompt

    func promptChanged() {
        intentTask?.cancel()
        let text = prompt
        let atts = promptAttachments.map { ["kind": $0.kind,
                                            "name": $0.url.lastPathComponent] }
        intentTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(300))
            guard !Task.isCancelled, let self, let core = self.core else {
                return
            }
            // Heuristic only while typing; the model is for submit.
            _ = core.detectIntent(["text": text, "attachments": atts,
                                   "use_model": false])
        }
    }

    /// Replace the prompt text (the inline attachments stay).
    func setPrompt(_ text: String) {
        prompt = text
        promptRevision += 1
        promptChanged()
    }

    // MARK: - Generation

    /// The output size: a preset at about size² pixels, both edges
    /// multiples of 64, or the custom size on the model's grid -- the
    /// size the engine will make (it rounds to that grid itself).
    var dimensions: (width: Int, height: Int) {
        if let c = customSize {
            let g = sizeGrid
            func snap(_ v: Int) -> Int {
                max(g, Int((Double(v) / Double(g)).rounded()) * g)
            }
            return (snap(c.width), snap(c.height))
        }
        let size = shownSizeClass
        let edge = size.edge(activeModality)
        let r = orientation == .square ? 1 : aspectRatio.ratio
        // 4K is its long side; a clip's Large its short side (768P); the
        // others an area.
        let area = Double(edge * edge)
        let shortSided = size == .large && activeModality == .video
        let side = Double(videoLargeShort)
        let long = size == .ultra ? Double(edge)
            : shortSided ? side * r : (area * r).squareRoot()
        let short = size == .ultra ? Double(edge) / r
            : shortSided ? side : area / long
        // A clip's edges are on the video model's grid (32 for H3), so
        // 16:9 Draft is 832 × 480; a picture's on 64.
        let grid = activeModality == .video ? Double(sizeGrid) : 64
        func snap(_ v: Double) -> Int {
            max(256, Int((v / grid).rounded()) * Int(grid))
        }
        return orientation == .portrait ? (snap(short), snap(long))
                                        : (snap(long), snap(short))
    }

    /// The pixel grid of the model Start will run: sizes are multiples
    /// of it (Qwen-Image 2.1 makes them of 32).
    private var sizeGrid: Int {
        let id = willEdit ? editModel : imageModel
        return max(16, catalog.first { $0.id == id }?.sizeAlign ?? 16)
    }

    /// The longest side a size typed for a picture may have: the model
    /// Start will run's (catalog `max_edge`: MiniMax-H3-Image's 8192),
    /// else `PixelSize.edges`' 4096. Past it the core refuses by name.
    var typedMaxEdge: Int {
        guard activeModality == .image else { return 0 }
        let id = willEdit ? editModel : imageModel
        return catalog.first { $0.id == id }?.maxEdge ?? 0
    }

    /// The model Start will run makes 4096 pixels a side (catalog
    /// `max_edge`: FLUX.3 Image Klein): a picture's Size row offers 4K.
    var makes4K: Bool {
        guard activeModality == .image else { return false }
        let id = willEdit ? editModel : imageModel
        return (catalog.first { $0.id == id }?.maxEdge ?? 0) >= 4096
    }

    /// The REFINER of the clip model Start runs (catalog `regenerate`:
    /// MiniMax H3's Open-H3-Regenerate-2K, for FL2VA and Ref2VA; DESIGN
    /// §4q) -- a continuation's too, as the core regenerates one past
    /// 768P (from its clip's kept draft latent); nil for none.
    /// A clip's Large on its short side: the clip model Start runs says
    /// (MAGI-2: 1088, 1920 × 1088 at 16:9), else 768P.
    var videoLargeShort: Int {
        runningModelInfo?.largeShortSide ?? SizeClass.videoShortSide
    }

    /// The Size row's tooltips for a clip: Large as the model has it.
    var videoSizeTips: [String] {
        sizeClasses.map { c in
            guard c == .large, videoLargeShort != SizeClass.videoShortSide
            else { return c.videoTip }
            let short = videoLargeShort
            let long = Int((Double(short) * 16 / 9 / 32).rounded(.down)) * 32
            return String(localized: "\(String(short))P: \(String(short)) pixels on the short side, \(String(long)) × \(String(short)) at 16:9 -- what this model is made for")
        }
    }

    var videoRefiner: CatalogModel.Regenerate? {
        guard activeModality == .video else { return nil }
        return runningModelInfo?.regenerate
    }

    /// The clip Start makes is refined on ANOTHER model than its draft's
    /// (a Ref2VA clip's refine runs FL2VA, which reads no references):
    /// its words are the prompt's "regenerate_prompt:" segment, else made
    /// from the prompt (core Controller::refine_words_).
    var refinesOnAnotherModel: Bool {
        regenerateDraft != nil && !refinerInContext &&
            runningModelInfo?.capabilities.contains("reference-to-video")
            == true
    }

    /// The refiner a clip past 768P is regenerated by, as Settings ›
    /// Upscaling's High-Res Pass With settles it (core refiner_of_).
    var runningRefiner: UpscalerSettings? {
        let id = upscalerKinds.first { $0.kind == "regenerate" }?.runs ?? ""
        return upscalers.first { $0.id == id }
    }

    /// Its name, for the card's words.
    var refinerName: String {
        runningRefiner?.name ?? "Open-H3-Regenerate-2K"
    }

    /// It holds the draft IN CONTEXT (Open-H3-Regenerate-2K-IC): on
    /// Ref2VA, with the draft as its reference, words its own.
    var refinerInContext: Bool { runningRefiner?.inContext ?? false }

    /// That refiner is here: installed with its latent upscaler and its
    /// model, on an engine that has the latent upscaler (Settings ›
    /// Upscaling's listing says it).
    var refinerReady: Bool {
        guard let r = videoRefiner else { return false }
        return refinerReady(r)
    }

    /// The clip Start makes is DRAFTED at this size and REGENERATED at
    /// the size asked: past the model's trained size (768 on H3's short
    /// side), its refiner here, the High-res pass row on -- as the core
    /// decides it (Controller::generate_video); nil when it is made at
    /// the size.
    var regenerateDraft: PixelSize? {
        regenerateHighRes ? regenerateOffered : nil
    }

    /// The clip Start makes COULD be drafted at this size and regenerated
    /// (past the trained size, its refiner here): the card offers the
    /// High-res pass row; nil when there is no choice to make.
    var regenerateOffered: PixelSize? {
        guard videoRefiner != nil, let m = runningModelInfo else { return nil }
        let d = dimensions
        return regenerateDraft(model: m.id, width: d.width, height: d.height)
    }

    /// A clip of `model` asked at `width` x `height` is drafted at this
    /// size and regenerated at the size asked -- past the model's trained
    /// size, its refiner here (as the core decides it) -- or nil: made
    /// at the size. The card's, an Atlas generate node's.
    func regenerateDraft(model id: String, width: Int,
                         height: Int) -> PixelSize? {
        guard let m = catalog.first(where: { $0.id == id }),
              let r = m.regenerate, refinerReady(r),
              min(width, height) > r.above else { return nil }
        let g = max(16, m.sizeAlign ?? 32)
        func other(_ along: Int, _ across: Int) -> Int {
            let v = Double(r.draft) * Double(along) / Double(across)
            return max(g, Int((v / Double(g)).rounded()) * g)
        }
        return width >= height
            ? PixelSize(width: other(width, height), height: r.draft)
            : PixelSize(width: r.draft, height: other(height, width))
    }

    /// A refiner is here: installed with its latent upscaler and its
    /// model, on an engine that has the latent upscaler.
    func refinerReady(_ r: CatalogModel.Regenerate) -> Bool {
        r.with.contains { id in
            upscalers.first { $0.id == id }?.ready ?? false
        }
    }

    /// The card's word for a clip drafted at `a` and regenerated at `b`
    /// -- by the refiner that runs: in context, on another model (a
    /// Ref2VA draft on FL2VA), or plainly. The card's, an Atlas node's.
    func regenerateWords(_ a: String, _ b: String,
                         references: Bool) -> String {
        let name = refinerName
        if refinerInContext {
            return String(localized: "Drafted at \(a), then regenerated at \(b) by \(name), the draft held beside it as a reference -- its faces, mouths and lettering kept: slower than the plain refine.")
        }
        if references {
            return String(localized: "Drafted at \(a) from the references, then regenerated at \(b) by \(name) on FL2VA, which reads no references: it reads what follows a “regenerate_prompt:” line in the prompt, else words made from the prompt. Enhance writes that line.")
        }
        return String(localized: "Drafted at \(a), then regenerated at \(b) by \(name): several times the draft's time.")
    }

    /// Past the clip model's trained size with its refiner NOT here: made
    /// at the size, slowly and past what it learned -- the card says
    /// what would regenerate it.
    var regenerateMissing: Bool {
        guard let r = videoRefiner, !refinerReady else { return false }
        let d = dimensions
        return min(d.width, d.height) > r.above
    }

    /// The generation card's word under the Size row past 768P: the
    /// draft and the size it is regenerated at -- or, its refiner not
    /// here, what would regenerate it. Pixel sizes as text, ungrouped.
    var regenerateNote: String? {
        // Through its end (FL2VA's guide): at the size of the clip it
        // continues, whatever the row says -- its tail lies on the new
        // clip's own frames.
        if let g = throughContinuation, let id = assetId(of: g),
           let c = asset(id: id),
           let f = c.ownFrame ?? c.info.map({
               FrameSizeDTO(w: $0.frame.w, h: $0.frame.h)
           }) {
            let n = String(runningModelInfo?.continuesThrough ?? 22)
            return String(localized: "Made at the size of the clip it continues, \(String(f.w)) × \(String(f.h)): its last \(n) frames are redone at it, then it goes on.")
        }
        let d = dimensions
        if let draft = regenerateDraft {
            let a = "\(String(draft.width)) × \(String(draft.height))"
            let b = "\(String(d.width)) × \(String(d.height))"
            return regenerateWords(a, b, references: refinesOnAnotherModel)
        }
        if regenerateOffered != nil, let r = videoRefiner {
            let b = "\(String(d.width)) × \(String(d.height))"
            return String(localized: "Made at \(b) in one pass, past the \(String(r.above)) on its short side the model was trained at: no draft and no refine, and refused before it starts if it does not fit in memory.")
        }
        if regenerateMissing, let r = videoRefiner {
            return String(localized: "Past \(String(r.above)) on its short side the clip is made at this size directly. Open-H3-Regenerate-2K drafts it at \(String(r.draft)) and regenerates it: get it in Settings › Capabilities › MiniMax H3.")
        }
        return nil
    }

    /// The Size row's largest preset: a picture's 4K where the model
    /// makes it, a clip's 2K where its refiner is here.
    var makesUltra: Bool {
        activeModality == .video ? refinerReady : makes4K
    }

    /// The Size row's presets: 4K (2K) only where it is made.
    var sizeClasses: [SizeClass] {
        SizeClass.allCases.filter { $0 != .ultra || makesUltra }
    }

    /// The preset made: 4K chosen, then another model chosen that does
    /// not make it, is Large -- and 4K again when one that does is.
    var shownSizeClass: SizeClass {
        sizeClass == .ultra && !makesUltra ? .large : sizeClass
    }

    /// The orientation shown: chosen, or read off a custom size.
    var shownOrientation: Orientation {
        guard customSize != nil else { return orientation }
        let d = dimensions
        return Orientation(width: d.width, height: d.height)
    }

    /// The aspect ratio has a say: a preset that is not square.
    var showsAspectRatio: Bool {
        customSize == nil && orientation != .square
    }

    /// The size picker's choice; nil while the size is custom. Choosing a
    /// preset leaves the custom size, keeping its shape as near as the
    /// presets go: its orientation, and the closest aspect ratio.
    var sizeChoice: SizeClass? {
        get { customSize == nil ? shownSizeClass : nil }
        set {
            guard let newValue else { return }
            if customSize != nil { keepCustomShape() }
            sizeClass = newValue
            customSize = nil
        }
    }

    private func keepCustomShape() {
        let d = dimensions
        orientation = Orientation(width: d.width, height: d.height)
        guard orientation != .square else { return }
        let r = Double(max(d.width, d.height)) / Double(min(d.width, d.height))
        aspectRatio = AspectRatio.allCases.min {
            abs(Foundation.log($0.ratio / r))
                < abs(Foundation.log($1.ratio / r))
        } ?? aspectRatio
    }

    /// The orientation picker. With a custom size, portrait and landscape
    /// turn it (width and height trade places); any other choice goes
    /// back to the preset nearest its area.
    func setOrientation(_ o: Orientation) {
        guard let c = customSize else {
            orientation = o
            return
        }
        let now = shownOrientation
        if o == now { return }
        if o != .square && now != .square {
            customSize = PixelSize(width: c.height, height: c.width)
            sizeIsBase = false
            return
        }
        let d = dimensions
        keepCustomShape()
        sizeClass = nearestSizeClass(area: d.width * d.height)
        orientation = o
        customSize = nil
    }

    /// A size typed in the size field. False when it cannot be read.
    /// The size of the preset in use leaves it in use.
    @discardableResult
    func setCustomSize(_ text: String) -> Bool {
        guard let size = solvedSize(text)
                ?? PixelSize(parsing: text, maxEdge: typedMaxEdge)
        else { return false }
        let d = dimensions
        if customSize == nil, size.width == d.width, size.height == d.height {
            return true
        }
        customSize = size
        sizeIsBase = false
        return true
    }

    /// The size field's and the generation card's typed fields' width:
    /// one, so they line up.
    static let typedFieldWidth: CGFloat = 150

    /// "1200 x ?" or "? x 800": the side not given worked out from the
    /// shape there is -- the custom size's, else the orientation's and
    /// ratio's -- and put on the model's grid.
    private func solvedSize(_ text: String) -> PixelSize? {
        let parts = text.split(omittingEmptySubsequences: false) {
            "xX×*".contains($0)
        }.map { $0.trimmingCharacters(in: .whitespaces) }
        guard parts.count == 2 else { return nil }
        let unknown: Set<String> = ["?", "？", ""]
        let w = Int(parts[0]), h = Int(parts[1])
        guard (w != nil && unknown.contains(parts[1]))
                || (h != nil && unknown.contains(parts[0])) else {
            return nil
        }
        // Width over height.
        let ratio: Double
        if let c = customSize, c.height > 0 {
            ratio = Double(c.width) / Double(c.height)
        } else {
            let r = orientation == .square ? 1 : aspectRatio.ratio
            ratio = orientation == .portrait ? 1 / r : r
        }
        let g = Double(sizeGrid)
        func snap(_ v: Double) -> Int {
            max(Int(g), Int((v / g).rounded()) * Int(g))
        }
        // The side given on the grid first, as it will be made: the
        // other from it.
        let size = w.map { v -> PixelSize in
            let v = snap(Double(v))
            return PixelSize(width: v, height: snap(Double(v) / ratio))
        } ?? {
            let v = snap(Double(h ?? 0))
            return PixelSize(width: snap(Double(v) * ratio), height: v)
        }()
        guard size.width > 0, size.height > 0 else { return nil }
        return PixelSize(parsing: "\(size.width)x\(size.height)",
                         maxEdge: typedMaxEdge)
    }

    /// A new base sets the output size to its own -- the picture as it
    /// displays (EXIF orientation applied) -- as a custom size, so an
    /// edit keeps its shape and pixels unless another size is chosen.
    /// A base larger than the largest preset is taken at that area, same
    /// shape: generation time and memory grow with the pixels, and a
    /// 12 MP photo would not fit on most Macs.
    func adoptBaseSize(_ url: URL) {
        guard let size = Self.displaySize(url) else { return }
        var w = Double(size.width), h = Double(size.height)
        if activeModality == .video {
            // A clip opening on a picture takes its shape, at the size
            // chosen here: a clip's time grows with every pixel of every
            // frame, so the picture's own resolution is not the measure.
            // (Large: its short side 768, as the preset's.)
            let e = Double(sizeClass.edge(.video))
            let k = sizeClass == .large
                ? Double(videoLargeShort) / min(w, h)
                : (e * e / (w * h)).squareRoot()
            w *= k
            h *= k
        }
        let cap = Double(SizeClass.large.rawValue * SizeClass.large.rawValue)
        if w * h > cap {
            let k = (cap / (w * h)).squareRoot()
            w *= k
            h *= k
        }
        let short = Double(PixelSize.edges.lowerBound)
        if min(w, h) < short {
            let k = short / min(w, h)
            w *= k
            h *= k
        }
        customSize = PixelSize(
            width: Int(w.rounded()).clamped(to: PixelSize.edges),
            height: Int(h.rounded()).clamped(to: PixelSize.edges))
        sizeIsBase = true
    }

    /// A still's size as it displays: its pixels, turned by the EXIF
    /// orientation (5 to 8 are a quarter turn).
    nonisolated static func displaySize(_ url: URL) -> PixelSize? {
        guard let src = CGImageSourceCreateWithURL(url as CFURL, nil),
              let props = CGImageSourceCopyPropertiesAtIndex(src, 0, nil)
                as? [CFString: Any],
              let w = props[kCGImagePropertyPixelWidth] as? Int,
              let h = props[kCGImagePropertyPixelHeight] as? Int
        else { return nil }
        let o = (props[kCGImagePropertyOrientation] as? NSNumber)?.intValue
            ?? 1
        return o >= 5 ? PixelSize(width: h, height: w)
                      : PixelSize(width: w, height: h)
    }

    private func nearestSizeClass(area: Int) -> SizeClass {
        let m = activeModality
        return sizeClasses.filter { $0 != .ultra }.min {
            abs($0.edge(m) * $0.edge(m) - area)
                < abs($1.edge(m) * $1.edge(m) - area)
        } ?? .standard
    }

    var isGenerating: Bool { generationJob != nil }

    /// The mark clicked -- in the editor or view only: its light sweep, the
    /// launch's, once more.
    func replaySweep() {
        markSweep += 1
    }

    /// The mark's light sweep, once per launch on each screen that shows
    /// it (`screen`: "editor", "gen", "trainer"), a moment after it has
    /// appeared.
    func startupSweep(_ screen: String = "editor") {
        guard !startupSweepsDone.contains(screen) else { return }
        startupSweepsDone.insert(screen)
        Task { @MainActor in
            try? await Task.sleep(for: .milliseconds(450))
            markSweep += 1
        }
    }

    var canStart: Bool {
        // A voice-over's box takes no prompt.
        if inVoiceOver { return false }
        let words =
            !prompt.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
        if activeModality.isAgentic {
            // A skill staged goes alone too.
            return (words || !agentSkillFiles.isEmpty) && projectId != nil
        }
        // A RefMod is made of the row's media; its words are optional.
        if makesRefMod {
            return projectId != nil && promptAttachments.contains {
                ["image", "video", "audio"].contains($0.kind)
            }
        }
        // What Start runs: a clip from references its reference model
        // (usesReferences has one), not the one that makes clips from
        // words.
        let runs = switch activeModality {
        case .audio: !audioModel.isEmpty
        case .video: usesReferences || !imageModel.isEmpty
        default: !imageModel.isEmpty
        }
        return words && runs && projectId != nil
    }

    /// Start pressed, its button's or the Prompt Editor's: by ⌘↩ the
    /// button flashes once (startFlash), as a click shows it pressed.
    func startPressed() {
        if NSApp.currentEvent?.type == .keyDown { startFlash += 1 }
        start()
    }

    /// WHERE A START RUNS in a fleet (DESIGN §11): the wedge beside Start
    /// opens a menu of them -- this Mac alone, a member alone, split with
    /// the paired Mac -- each starting there at once; Start itself runs
    /// as the offload policy says. The request's `run_on`, set for the one
    /// Start it is chosen for (every request start() sends is built before
    /// it returns).
    @ObservationIgnored private var startDestination = ""
    func start(on destination: StartDestination) {
        startDestination = destination.runOn
        defer { startDestination = "" }
        start()
    }
    private func destined(_ req: inout [String: Any]) {
        if !startDestination.isEmpty { req["run_on"] = startDestination }
        // Gen: made for the scratch tray, no part of the project yet.
        if genMode { req["scratch"] = true }
    }

    struct StartDestination: Identifiable, Equatable {
        enum Kind: Equatable { case here, member, split }
        var kind: Kind
        var member = ""
        var name = ""
        /// Ready to take it now (a member free, the pair ready); else why
        /// not, in words.
        var ready = true
        var why = ""
        var id: String { runOn }
        var runOn: String {
            switch kind {
            case .here: "here"
            case .member: "member:\(member)"
            case .split: "split"
            }
        }
    }

    /// The wedge's menu: shown while this Mac is in a fleet, for what a
    /// generation makes (not the agent's turns). This Mac; each member
    /// connected; the split with the paired Mac where one is paired.
    var startDestinations: [StartDestination] {
        guard let f = fleet, f.config?.joined == true,
              !activeModality.isAgentic else { return [] }
        var out = [StartDestination(kind: .here)]
        for m in f.members ?? [] where m.state == "connected" {
            let me = m.me
            let ready = me?.accepting != false && me?.busy != true
                && me?.serving != true
            out.append(StartDestination(
                kind: .member, member: m.id, name: m.name, ready: ready,
                why: me?.accepting == false
                    ? String(localized: "Not taking fleet jobs now")
                    : ready ? "" : String(localized: "Busy with another job")))
        }
        if let p = f.pair {
            out.append(StartDestination(
                kind: .split, member: p.member, name: p.name,
                ready: p.connected && p.ready, why: p.why))
        }
        return out
    }

    /// Counted at each ⌘↩ Start: the Start buttons light up once.
    private(set) var startFlash = 0

    /// What is being TYPED in the generation card's Size and Length
    /// fields and not yet taken -- Return, or the keyboard elsewhere,
    /// takes it. A click on Start (or ⌘↩) leaves the field with the
    /// keyboard, so Start takes it itself: a clip was made at the size
    /// shown before 1344 × 768 was typed (Valtz-122).
    @ObservationIgnored var typedSize: String?
    @ObservationIgnored var typedLength: String?
    func takeTypedFields() {
        if let t = typedSize {
            typedSize = nil
            if !setCustomSize(t) { NSSound.beep() }
        }
        if let t = typedLength {
            typedLength = nil
            if !setClipLength(t) { NSSound.beep() }
        }
    }

    /// Simple mode's Start.
    func start() {
        takeTypedFields()
        guard canStart else { return }
        // The target tool on: what Start makes would take the stage.
        guard !refusedForColorTarget() else { return }

        if memoryFailure != nil {
            withAnimation(Self.motion) { memoryFailure = nil }
        }
        // A tag that names nothing: the row is filled in first.
        if let tag = unboundRefTags.first {
            flash(String(localized: "Fill in the reference row first: \(tag) names nothing yet."), level: .warning)
            return
        }
        // The preset runs with a LoRA that is not downloaded: asked for.
        let missing = presetMissingLoRAs
        if !missing.isEmpty {
            askForPresetLoRA(missing)
            return
        }
        // Custom's weights whose files are gone: the core leaves them out;
        // said once the task is begun. Read again now -- a file may have
        // gone since the panel was last open.
        startLeftOut = []
        if preference == .custom, !activeModality.isAgentic {
            refreshTuning()
            startLeftOut = leftOutWeights(tuningInfo)
        }
        // The stage shows the work: a picture clicked in the row goes.
        clearReferenceFocus()
        if activeModality.isAgentic {
            startAgent()
            return
        }
        if activeModality == .video {
            startVideo()
            return
        }
        if activeModality == .audio {
            startAudio()
            return
        }
        // A change still to be written goes to its asset (the modified
        // copy a picture of the prompt is changed through) first.
        persistAdjustments()
        persistCrop()
        var base: String?
        var refs: [String] = []
        for att in promptAttachments where att.kind == "image"
            || att.kind == "video" {
            guard let a = assetId(of: att) else {
                flash(String(localized: "Still importing \(att.url.lastPathComponent)…"), level: .warning)
                return
            }
            if att.isBase && base == nil { base = a } else { refs.append(a) }
        }
        let edits = willEdit && base != nil
        // An edit that stops puts the stage back as it is now -- unless
        // it shows another task, which runs on.
        stageAtStart = edits && generationJob == nil ? StageAtStart(
            stage: stage, visible: stageVisible, original: stageOriginal,
            assetId: stageAssetId, baseURL: stageBaseURL,
            baseOriginal: stageBaseOriginal, beforeBase: stageBeforeBase,
            currentSlot: currentSlot, currentAside: currentAside) : nil
        // What the picture to edit was given in the Adjust panel goes with
        // it; B, when the result lands, is the picture as the model got it.
        let baseAdjust = baseAttachment
            .flatMap { baseAdjustments[Self.fileKey($0.url)] }
            .flatMap { $0.isIdentity ? nil : $0 }
        let baseCrop = baseAttachment
            .flatMap { baseCrops[Self.fileKey($0.url)] }
            .flatMap { $0.isIdentity ? nil : $0 }
        generationBase = baseAttachment.flatMap { att in
            let shown = stageBaseURL.map { Self.fileKey($0) } ==
                Self.fileKey(att.url) ? stage.a : nil
            // As the model gets it: adjusted, then cropped.
            return (shown ?? Self.loadImage(att.url)).map {
                (cropped($0, baseCrop),
                 asset(forFile: att.url)?.name ?? att.url.lastPathComponent,
                 edits)
            }
        }
        // The generation card's size, always (DESIGN §3a): the result lies
        // on whatever it lands on at its own size, centred.
        let dims = dimensions
        // The base's look is its asset's own (its modified copy), rendered
        // for the model by the core -- not asked for again.
        submit(size: dims, base: base, references: refs,
               inline: inlineAssets)
    }

    /// Start, for a clip. It is made from the words -- the pictures in the
    /// prompt are not read -- except that the picture to edit (the base)
    /// becomes the clip's first frame when the model can open on one,
    /// with what the Adjust panel gave it.
    private func startVideo() {
        guard let core, let projectId else { return }
        persistAdjustments()
        if makesRefMod {
            startRefMod(core, projectId)
            return
        }
        let d = dimensions
        var req: [String: Any] = [
            "project": projectId,
            "row": rowAssetIds,
            // With pictures inline, the core drops them with their space.
            "prompt": (promptMentions.isEmpty ? prompt : promptMarked)
                .trimmingCharacters(in: .whitespacesAndNewlines),
            "model": imageModel,
            "preference": sentPreference.rawValue,
            "width": d.width,
            "height": d.height,
            "frames": clipFrames,
        ]
        if let t = sentTuning { req["tuning"] = t }
        if let seed = Int64(seedText) { req["seed"] = seed }
        if let pa = promptAssetId { req["prompt_asset"] = pa }
        if let n = promptGivenName { req["prompt_name"] = n }
        if offersKeepLatents && keepLatents { req["keep_latents"] = true }
        // Past 768P with the refiner here: drafted and regenerated unless
        // the High-res pass row says one pass (the core's default is to
        // regenerate where it can).
        if regenerateOffered != nil && !regenerateHighRes {
            req["regenerate"] = false
        }
        if usesReferences {
            // The row's media as references, in its order (each through
            // its look or its trim); the clip continued, its tail; the
            // mentions named as the model names them.
            for att in promptAttachments where assetId(of: att) == nil
                && att.isMedia {
                flash(String(localized: "Still importing \(att.url.lastPathComponent)…"), level: .warning)
                return
            }
            let r = referenceRequest
            req["model"] = videoReferenceModel
            req["references"] = r.refs.compactMap { $0 }
            req["whole"] = promptAttachments
                .filter { cutsToLength($0) == false }
                .compactMap { assetId(of: $0) }
            req["latents_only"] = latentsOnlyIds
            if let c = r.cont {
                req["continue"] = c
                // From the latents it kept, as Continue's menu said --
                // through its end (Ref2VA's guide, asked for).
                if promptAttachments.contains(where: {
                    $0.continues && $0.fromLatents
                }) {
                    req["continue_latents"] = true
                }
                if promptAttachments.contains(where: {
                    $0.continues && $0.through
                }) {
                    req["continue_through"] = true
                }
            }
            req["reference_sound"] = hasSongReference && keepSongSound
            req["inline"] = inlineAssets
        } else if let g = guidedContinuation {
            // Through its tail: the clip, at its size (the core's) --
            // guided by the latents it kept.
            guard let id = assetId(of: g) else {
                flash(String(localized: "Still importing \(g.url.lastPathComponent)…"), level: .warning)
                return
            }
            req["continue"] = id
            if g.fromLatents { req["continue_latents"] = true }
            if g.cleaned { req["clean_guide"] = true }
            // ...ending on a picture (FL2VA beside references).
            if let l = keyframes?.last { req["last"] = assetId(of: l) }
            req["inline"] = inlineAssets
        } else if let k = keyframes {
            // As each looks: its modified copy, rendered by the core. Its
            // mentions are <Picture 1> to the model -- with both, Picture
            // 1 and Picture 2 (FL2VA); a last alone, <Picture 1> (L2VA).
            for att in [k.first, k.last].compactMap({ $0 })
            where assetId(of: att) == nil {
                flash(String(localized: "Still importing \(att.url.lastPathComponent)…"), level: .warning)
                return
            }
            if let f = k.first { req["first"] = assetId(of: f) }
            if let l = k.last { req["last"] = assetId(of: l) }
            req["inline"] = inlineAssets
        }
        // FOLLOWING A CONTROL CLIP (FL2VA's ControlNet): the clip, cut to
        // the clip's length by the core; the words alone beside it.
        if let c = controlItem {
            guard let id = assetId(of: c) else {
                flash(String(localized: "Still importing \(c.url.lastPathComponent)…"), level: .warning)
                return
            }
            req["control"] = id
            if modelChoice.isEmpty { req["model"] = controlModel }
        }
        // FL2VA reads the rest of its pictures as references (Ref2VA-
        // like), and makes the clip to the row's sound.
        if !usesReferences {
            let besides = besideReferences
            for att in besides + [audioGuideItem].compactMap({ $0 })
            where assetId(of: att) == nil {
                flash(String(localized: "Still importing \(att.url.lastPathComponent)…"), level: .warning)
                return
            }
            if !besides.isEmpty {
                req["references"] = besides.compactMap { assetId(of: $0) }
                req["inline"] = inlineAssets
            }
            if let a = audioGuideItem { req["audio_guide"] = assetId(of: a) }
        }
        // A chosen model reads its keyframes only: the rest is said --
        // but a picture the person said is no keyframe.
        let unread = unreadVideoMedia.filter { $0.keyframe != .neither }
        if controlItem != nil, !unread.isEmpty {
            flash(String(localized: "A clip following a control clip is made from the words alone: \(String(unread.count)) items of the row are left out."), level: .warning)
        } else if let skipped = unread.first {
            let name = modelName(imageModel)
            flash(unread.count == 1
                ? String(localized: "\(name) does not read \(skipped.url.lastPathComponent): it is left out.")
                : String(localized: "\(name) reads its first and last pictures only: \(String(unread.count)) items are left out."), level: .warning)
        }
        generationBase = nil
        destined(&req)
        let r = core.generateVideo(req)
        guard r.ok, let job = r.job else {
            flash(r.message, level: .error)
            return
        }
        began(job: job, kind: .video,
              continues: req["continue"] as? String)
        warnFirstFrameBesideReferences()
    }

    /// A RefMod asset saved as it is (DESIGN §4s): its .safetensors, named
    /// for the asset, where the panel says.
    func saveRefMod(_ a: AssetDTO) {
        guard let from = a.url else { return }
        let panel = NSSavePanel()
        panel.nameFieldStringValue = a.name + ".safetensors"
        if let t = UTType(filenameExtension: "safetensors") {
            panel.allowedContentTypes = [t]
        }
        guard panel.runModal() == .OK, let to = panel.url else { return }
        do {
            let fm = FileManager.default
            if fm.fileExists(atPath: to.path) {
                try fm.removeItem(at: to)
            }
            try fm.copyItem(at: from, to: to)
            flash(String(localized: "Saved “\(to.lastPathComponent)”"))
        } catch {
            flash(error.localizedDescription, level: .error)
        }
    }

    /// Start with the RefMod maker chosen (DESIGN §4s): the row's pictures,
    /// clips and sounds, in its order, made one RefMod -- a task as any,
    /// its result in Assets.
    private func startRefMod(_ core: CoreService, _ projectId: String) {
        let media = promptAttachments.filter {
            ["image", "video", "audio"].contains($0.kind)
        }
        for att in media where assetId(of: att) == nil {
            flash(String(localized: "Still importing \(att.url.lastPathComponent)…"), level: .warning)
            return
        }
        var req: [String: Any] = [
            "project": projectId,
            "model": modelChoice,
            "references": media.compactMap { assetId(of: $0) },
            "prompt": prompt.trimmingCharacters(in: .whitespacesAndNewlines),
            "preference": sentPreference.rawValue,
        ]
        if let t = sentTuning { req["tuning"] = t }
        destined(&req)
        let r = core.generateVideo(req)
        guard r.ok, let job = r.job else {
            flash(r.message, level: .error)
            return
        }
        began(job: job, kind: .video)
    }

    /// Start, for a song. The prompt is its words -- the style, then the
    /// lyrics under section headers (the core splits them); the pictures
    /// in the prompt are not read. The model plans the score and decides
    /// the length, the Length row at most.
    private func startAudio() {
        guard let core, let projectId else { return }
        var req: [String: Any] = [
            "project": projectId,
            "row": rowAssetIds,
            "prompt": (promptMentions.isEmpty ? prompt : promptMarked)
                .trimmingCharacters(in: .whitespacesAndNewlines),
            "model": audioModel,
            "plan": songPlan.rawValue,
            "preference": sentPreference.rawValue,
        ]
        if speaks {
            // Speech: about how long, in the row's voice.
            if speechTakesLength, let s = speechSeconds { req["seconds"] = s }
            if let v = speechVoice, let id = assetId(of: v) {
                req["voice"] = id
            }
        } else if let s = songSeconds {
            req["max_seconds"] = s
        }
        if let pa = promptAssetId { req["prompt_asset"] = pa }
        if let n = promptGivenName { req["prompt_name"] = n }
        if let t = sentTuning { req["tuning"] = t }
        if let seed = Int64(seedText) { req["seed"] = seed }
        generationBase = nil
        destined(&req)
        let r = core.generateAudio(req)
        guard r.ok, let job = r.job else {
            flash(r.message, level: .error)
            return
        }
        began(job: job, kind: .audio)
    }

    /// A job Start began: the light sweeps once, before its first preview,
    /// and a long prompt shrinks to its three rows (the box's own toggle
    /// grows it again) -- the stage takes the height.
    /// Gen: a task a stage tool began -- Interpolate, Super Resolution,
    /// a separation -- ends as Gen's generations do: its tile on the
    /// stage becomes its result (the same asset), a failed or stopped
    /// one's goes.
    func noteGenToolTask(_ job: String, kind: Modality) {
        var ctx = TaskContext(kind: kind, base: nil)
        ctx.scratch = true
        taskContexts[job] = ctx
    }

    private func began(job: String, kind: Modality = .image,
                       continues: String? = nil) {
        markSweep += 1
        if !startLeftOut.isEmpty {
            warnLeftOut(startLeftOut)
            startLeftOut = []
        }
        // Gen: into the scratch tray -- its tile shows it being made; the
        // stage is the person's, and nothing lands.
        if genMode {
            var ctx = TaskContext(kind: kind, base: nil)
            ctx.scratch = true
            // A continuation (Gen's Continue): it lands on the timeline
            // holding the clip it continues, that timeline in the tray.
            if let land = genContinuationBegan(guide: continues) {
                ctx.onto = land.onto
                ctx.offset = land.offset
            }
            taskContexts[job] = ctx
            generationBase = nil
            stageAtStart = nil
            reloadTasks()
            reloadAssets()
            lastBegun = job
            withAnimation(Self.motion) { genShelf = .tray }
            // It goes on the stage, after what is there: its preview as it
            // is made -- a batch's, each picture's -- the result itself
            // once it is.
            if let t = tasks.first(where: { $0.job == job }) {
                let all = (t.assets ?? []).count > 1 ? (t.assets ?? [])
                                                     : [t.asset]
                let new = all.filter { !genStage.contains($0) }
                genLog.info("generation \(job, privacy: .public) on the stage: \(new.count)")
                if !new.isEmpty {
                    withAnimation(Self.motion) {
                        genStage.append(contentsOf: new)
                        if !canGenCompare { genCompare = false }
                    }
                }
            }
            return
        }
        // It lands in the ACTIVE composition, as a new layer: above its
        // selected layer -- in it, when blank -- at the frame or page
        // shown, when it is the one on the stage; else on top. A
        // timeline's continuation, on that timeline after what it
        // carries on, on top -- not where the player stood at Start.
        var ctx = TaskContext(kind: kind, base: generationBase,
                              stageAtStart: stageAtStart)
        if let c = continues, let land = continuationLandings[c],
           asset(id: land.onto)?.isTimeline == true {
            ctx.onto = land.onto
            ctx.offset = land.offset
        } else if let onto = activeComposition {
            ctx.onto = onto.id
            if generationJob == nil, stageStack?.id == onto.id {
                // None selected (⌘D): on top.
                ctx.at = layerNoneSelected ? nil : activeLayer
                if clipOnStage { ctx.offset = videoFrame }
                if pagedOnStage { ctx.offset = stagePage }
            } else if let w = watchedTask, w.onto == onto.id {
                // Asked while the stage watches a task bound there -- the
                // stage shows that task, not the page: on that one's page
                // (or frame), on top -- over it, as one Start after
                // another lands. Queued after a Start on page 2, they
                // landed on page 1.
                ctx.offset = w.offset
            }
        } else {
            ctx.intoProject = projectViews.isEmpty
                || watchedTask?.intoProject == true
        }
        taskContexts[job] = ctx
        generationBase = nil
        stageAtStart = nil
        reloadTasks()
        withAnimation(Self.motion) {
            promptCompact = true
            // The stage shows the work.
            focusedReference = nil
        }
        lastBegun = job
        // The work: the generation running ahead of it, while one does.
        followsQueue = true
        if let run = runningGeneration, run != job {
            if run != generationJob { watchTask(run) }
        } else {
            watchTask(job)
        }
    }

    /// The generation Start began that is running now.
    private var runningGeneration: String? {
        tasks.first {
            taskContexts[$0.job].map { !$0.agents } == true
                && (jobs[$0.job]?.state ?? $0.state) == "running"
        }?.job
    }

    /// A task's row clicked (Show on Stage): the stage watches it -- a
    /// generation running, and the queue after it; one queued, it alone.
    func showTask(_ job: String) {
        guard !refusedForColorTarget() else { return }
        followsQueue = taskContexts[job].map { !$0.agents } == true
            && jobs[job]?.state == "running"
        watchTask(job)
    }

    /// The ACTIVE composition (DESIGN §3a): what is being worked on -- a
    /// composition or a still composition, never a flat asset, which is
    /// only viewed (its first change makes its edited copy, and that is
    /// active). The one on the stage; or the one waiting behind a viewed
    /// asset, a picture to edit, a task the stage watches. Nil: nothing
    /// is -- a generation makes a composition of its own.
    var activeComposition: AssetDTO? {
        activeCompositionId.flatMap { id in
            asset(id: id).flatMap { $0.isComposition ? $0 : nil }
        }
    }

    private var activeCompositionId: String? {
        if generationJob != nil { return watchReturn }
        if viewedAsset != nil { return viewReturn }
        if stageBaseURL != nil { return stageBeforeBase?.assetId }
        return stageAssetId
    }

    /// The active composition while the stage watches a task.
    @ObservationIgnored var watchReturn: String?
    /// The watched task's first frame still to be fitted: a preview takes
    /// the stage at FIT, whatever the stage was zoomed to before it.
    @ObservationIgnored var liveFitPending = false

    /// The task the stage watches, as the app keeps it.
    private var watchedTask: TaskContext? {
        generationJob.flatMap { taskContexts[$0] }
    }

    /// The task queue again, from the core: this project's tasks.
    func reloadTasks() {
        guard let core else { return }
        let r = core.tasks()
        let list = (DTO.decode([TaskDTO].self, r["tasks"]) ?? [])
            .filter { $0.project == projectId }
        if list != tasks {
            withAnimation(Self.motion) { tasks = list }
        }
    }

    /// SEVERAL TASKS under way -- generations, upscales, exports, running
    /// side by side or waiting (DESIGN §3a): the inspector opens on
    /// Assets, where each is a row -- its badge, what it is doing, what it
    /// waits for -- so what runs and what waits is in sight. Once, as
    /// their number reaches two; shut again by hand, it stays shut.
    /// (Settings › General › Generations can turn it off: `revealsTasks`;
    /// and have the second result made open it: `revealsResults`.)
    func revealTasks() {
        withAnimation(Self.motion) {
            inspectorOpen = true
            if inspectorStacked {
                inspectorFolded.remove(.assets)
            } else {
                inspectorTab = .assets
            }
        }
    }

    /// The task making an asset, while it is queued or running -- one of
    /// several it makes too (a separation's sources).
    func task(of asset: String) -> TaskDTO? {
        guard !asset.isEmpty else { return nil }
        return tasks.first {
            $0.asset == asset || ($0.assets ?? []).contains(asset)
        }
    }

    /// The stage WATCHES a task: a generation's latest preview (or, before
    /// one, what it was made from), its phase and time; an export's frames
    /// over the stage; an upscale's composition, its Crop panel's bar. A
    /// queued one shows as waiting.
    func watchTask(_ job: String) {
        guard let t = tasks.first(where: { $0.job == job }) else { return }
        if t.kind == "export" {
            withAnimation(Self.motion) {
                exportShow = ExportShow(
                    job: job,
                    file: ((t.destination ?? "") as NSString)
                        .lastPathComponent)
            }
            return
        }
        if t.kind == "interpolate" {
            if let src = t.source,
               let a = asset(id: src) {
                if stageAssetId != src { setActive(a) }
                if let l = t.layer { selectLayer(l) }
                interpolateJob = job
                withAnimation(Self.motion) { openPanel = .trim }
            }
            return
        }
        if t.kind == "upscale" {
            if let src = t.source,
               let a = asset(id: src) {
                if stageAssetId != src { setActive(a) }
                if let l = t.layer { selectLayer(l) }
                upscaleJob = job
                withAnimation(Self.motion) { openPanel = .crop }
            }
            return
        }
        guard let ctx = taskContexts[job] else { return }
        // Its first frame fitted to the stage (it was only when the stage
        // was empty: one taking a zoomed stage showed at that zoom).
        if generationJob != job { liveFitPending = true }
        if generationJob == nil {
            // What is active stays so while the stage watches.
            watchReturn = activeCompositionId
            // A preview is shown alone: the compare goes off while its
            // button still can -- watching greys it out.
            endCompare()
        }
        if viewedAsset != nil {
            viewedAsset = nil
            viewReturn = nil
        }
        generationStarted = ctx.started
        generationEnds = ctx.ends
        generationKind = ctx.kind
        liveStep = ctx.step
        liveSteps = ctx.steps
        liveRefineSteps = ctx.refineSteps
        withAnimation(Self.motion) { generationJob = job }
        if let clip = ctx.clip {
            showLiveClip(clip)
        } else if let img = ctx.preview {
            showLive(img)
        } else if let base = ctx.base {
            // Nothing drawn yet: what it is made from, waiting.
            fitLiveOnce()
            withAnimation(Self.motion) {
                stage.a = base.image
                stage.video = nil
                stage.clip = nil
                stage.b = nil
                stage.mode = .a
                stage.aLabel = base.label
                stageVisible = true
            }
        } else if stageVisible && t.state == "queued" {
            // A new picture, not begun: the mark and its status.
            withAnimation(Self.motion) { stageVisible = false }
        }
    }

    /// The stage leaves the task it watched, for what was picked; the task
    /// runs on (Assets lists it).
    func unwatchTask() {
        if exportShow != nil {
            withAnimation(Self.motion) { exportShow = nil }
        }
        guard generationJob != nil else { return }
        generationJob = nil
        generationStarted = nil
        generationEnds = nil
    }

    /// A PROGRAM being drawn (DESIGN §4t), watched: its frames on the
    /// stage as they come -- a Procedural session's step, Render Again.
    func watchProgram(_ job: String, clip: Bool, asked: Bool = false) {
        if taskContexts[job] == nil {
            guard jobs[job]?.live ?? true else { return }
            var ctx = TaskContext(kind: clip ? .video : .image, base: nil)
            ctx.program = true
            ctx.asked = asked
            ctx.started = jobs[job]?.started
            taskContexts[job] = ctx
        }
        programJobsWatched.insert(job)
        guard generationJob != job else { return }
        if !tasks.contains(where: { $0.job == job }) { reloadTasks() }
        watchTask(job)
        if !Self.keepsViewState {
            print("snapshot: program-watch job=\(job) clip=\(clip) asked=\(asked) watched=\(generationJob == job)")
        }
    }

    /// One of the AGENT's shots (DESIGN §9b) kept as a task the stage can
    /// watch: its previews kept as they come, for when it is.
    func keepAgentShot(_ job: String) {
        guard taskContexts[job] == nil, jobs[job]?.live ?? true else { return }
        var ctx = TaskContext(kind: .video, base: nil)
        ctx.agents = true
        ctx.started = jobs[job]?.started
        taskContexts[job] = ctx
    }

    /// The stage watches the agent's shot: its TAE preview on the stage --
    /// the Prompt Editor's small one -- its phase and time under it, as a
    /// clip Start made shows it. The agent's timeline waits behind it.
    func watchAgentShot(_ job: String) {
        keepAgentShot(job)
        guard taskContexts[job]?.agents == true, generationJob != job
        else { return }
        if !tasks.contains(where: { $0.job == job }) { reloadTasks() }
        watchTask(job)
    }

    /// The stage watches one of the agent's shots.
    var watchingAgentShot: Bool {
        generationJob.flatMap { taskContexts[$0]?.agents } ?? false
    }

    /// The agent's shot the stage watched let go -- landed, or the
    /// following stopped: the stage on the composition it waited on, the
    /// agent's (the shot is drawn there once the core has laid it).
    func leaveAgentShot() {
        guard watchingAgentShot else { return }
        let back = watchReturn.flatMap { asset(id: $0) }
        unwatchTask()
        if let back {
            putOnStage(back)
        } else {
            clearStage()
        }
    }

    /// The agent moved on to another composition while the stage watched
    /// its shot: the stage goes there once it is let go.
    func agentShotReturns(to id: String) {
        guard watchingAgentShot else { return }
        watchReturn = id
    }

    /// A new estimate of the time left, `left` seconds from now. A small
    /// change is eased in (the recent pace moves a little every second,
    /// and the total beside the elapsed time should not twitch); a large
    /// one -- a new phase, its own estimate -- is taken as it is.
    private func estimateEnd(_ job: String, in left: Double) {
        guard taskContexts[job] != nil else { return }
        let end = Date.now.addingTimeInterval(left)
        if let old = taskContexts[job]?.ends,
           abs(end.timeIntervalSince(old)) < 15 {
            taskContexts[job]?.ends = old.addingTimeInterval(
                end.timeIntervalSince(old) * 0.3)
        } else {
            taskContexts[job]?.ends = end
        }
        if job == generationJob { generationEnds = taskContexts[job]?.ends }
    }

    /// A task's clock -- when it left the queue -- and its estimated end,
    /// as the watched one's (generationStarted / generationEnds): for the
    /// Gen stage's tiles, each its own. Read under a TimelineView's tick.
    func taskTiming(_ job: String) -> (started: Date?, ends: Date?) {
        let c = taskContexts[job]
        return (c?.started ?? jobs[job]?.started, c?.ends)
    }

    /// The stack player's frames drawn and skipped since it was put on
    /// (a snapshot aid); nil without one.
    var stackCounts: (drawn: Int, skipped: Int)? {
        stackPlayback == nil ? nil : StackBox.shown?.counts
    }

    /// What the export on the stage is doing, for its bar and caption.
    var exportPhase: JobPhase? {
        exportShow.flatMap { jobs[$0.job]?.phase }
    }

    /// "Exporting · 34%", "Waiting…": the export on the stage's caption.
    var exportCaption: String {
        guard let job = exportShow?.job else { return "" }
        if let p = jobs[job]?.phase { return p.caption(kind: .video) }
        return jobs[job]?.state == "queued"
            ? String(localized: "Waiting…") : String(localized: "Preparing…")
    }

    /// Stop pressed under the export on the stage: it is cancelled (the
    /// file is not written) and the stage is as it was.
    func stopExport() {
        guard let job = exportShow?.job else { return }
        cancel(job: job)
    }

    /// What the generation is doing, for its progress bar and caption --
    /// while it waits in line, the task running AHEAD of it: the bar went
    /// to and fro under "Queued · T1" for the whole of the clip before it
    /// (two and a half minutes of H3), though that clip was counting.
    var generationPhase: JobPhase? {
        guard let job = generationJob else { return nil }
        if let p = jobs[job]?.phase { return p }
        return taskAhead.flatMap { jobs[$0.job]?.phase }
    }

    /// The task running in the watched task's line while it is queued
    /// there (not waiting for a download): exports have a line of their
    /// own, every other task shares the work's.
    private var taskAhead: TaskDTO? {
        guard let job = generationJob, jobs[job]?.state == "queued",
              let t = tasks.first(where: { $0.job == job }), !t.waits,
              t.position > 0 else { return nil }
        let exporting = t.kind == "export"
        return tasks.first {
            $0.running && $0.job != job && ($0.kind == "export") == exporting
        }
    }

    /// "Generating · 47%"; "Queued · T2" while tasks run before it, or
    /// "Waiting…" behind another job.
    var generationCaption: String {
        guard let job = generationJob else { return "" }
        if let p = jobs[job]?.phase { return p.caption(kind: generationKind) }
        guard jobs[job]?.state == "queued" else {
            return String(localized: "Preparing…")
        }
        if let t = tasks.first(where: { $0.job == job }), t.waits {
            return Self.waitingCaption(t)
        }
        if let t = tasks.first(where: { $0.job == job }), t.position > 0 {
            // ...and how far the one before it is, the bar's.
            if let a = taskAhead, let pct = jobs[a.job]?.phase?.percent {
                return String(localized: "Queued · \(t.badge), after \(a.badge) · \(pct)")
            }
            return String(localized: "Queued · \(t.badge)")
        }
        return String(localized: "Waiting…")
    }

    /// "Waiting for Krea 2 Turbo to download": a task out of the line
    /// until what it needs has downloaded (DESIGN §3a).
    static func waitingCaption(_ t: TaskDTO) -> String {
        let names = (t.waiting ?? []).joined(separator: ", ")
        return String(localized: "Waiting for \(names) to download")
    }

    /// The asset each mention in the text names, in order; "" for one
    /// not imported yet.
    var inlineAssets: [String] {
        promptMentions.map { id in
            promptAttachments.first { $0.id == id }
                .flatMap { assetId(of: $0) } ?? ""
        }
    }

    /// The asset a prompt item stands for: its own (from the list, or its
    /// modified copy), else its file's once imported.
    func assetId(of item: PromptAttachment) -> String? {
        item.asset ?? asset(forFile: item.url)?.id
    }

    /// The picture each tag names, numbered as the core numbers an
    /// edit's pictures: the base first, then the other pictures in the
    /// prompt's order.
    private var numberedPictures: [PromptAttachment] {
        let pics = promptAttachments.filter { $0.kind == "image" }
        return pics.filter(\.isBase) + pics.filter { !$0.isBase }
    }

    /// What the edit model's prompts call its n-th picture ("<image{n}>"),
    /// or "" when it has no such tags.
    var referenceTag: String {
        guard willEdit else { return "" }
        return catalog.first { $0.id == editModel }?.referenceTag ?? ""
    }

    /// The attachment a tag in the prompt names, by number.
    func picture(numbered n: Int) -> PromptAttachment? {
        let pics = numberedPictures
        return n >= 1 && n <= pics.count ? pics[n - 1] : nil
    }

    /// The picture being edited, if the prompt holds one.
    var baseAttachment: PromptAttachment? {
        promptAttachments.first { $0.isBase }
    }

    /// The file of the result on the stage -- or the copy made to drag or
    /// share it adjusted. Dragged into the prompt, it becomes the base.
    func isStageResultFile(_ url: URL) -> Bool {
        let path = url.standardizedFileURL.path
        if path.hasPrefix(Self.shareRoot.standardizedFileURL.path) {
            return true
        }
        if stageBaseURL?.standardizedFileURL.path == path {
            return true
        }
        guard let own = currentAsset?.url else {
            return false
        }
        return own.standardizedFileURL.path == path
    }

    /// A picture dropped on the stage (or on the mark, before anything is
    /// made) becomes the base: it goes into the prompt as the picture to
    /// edit and shows on the stage. False when it is not a picture.
    @discardableResult
    func setBase(from url: URL) -> Bool {
        guard let type = UTType(filenameExtension: url.pathExtension),
              type.conforms(to: .image) else { return false }
        guard showBase(url) else { return false }
        addReferences([url], forceBase: true)
        return true
    }

    // MARK: The prompt's staged media

    /// The prompt CLEARED: its words, its row of media and their mentions,
    /// the assistant's suggestion -- a row item active on the stage let
    /// go first; the picture to edit gone, the stage's own work is back
    /// (baseChanged, from the view).
    /// Clear: the words, the row, the prompt asset they were -- an undo
    /// step of their own ("Undo Clear Prompt"), the caret left in the
    /// empty box. ⌘Z after it crashed Valtz (2026-10-16): the text's
    /// typing steps, of the words gone, were replayed past the end.
    func clearPrompt() {
        let before = promptState
        let had = !before.prompt.isEmpty || !before.attachments.isEmpty
        setPromptState(PromptState())
        promptCompact = false
        withAnimation(Self.motion) { agentSkillFiles = [] }
        guard let tv = promptTextView else { return }
        if had {
            // The typing steps were of the words gone.
            if let storage = tv.textStorage {
                tv.undoManager?.removeAllActions(withTarget: storage)
            }
            registerPromptUndo(back: before,
                               name: String(localized: "Clear Prompt"))
        }
        if tv.isEditable { tv.window?.makeFirstResponder(tv) }
    }

    /// What the box holds, as Clear takes it and its undo puts it back.
    struct PromptState {
        var prompt = ""
        var marked = ""
        var mentions: [UUID] = []
        var attachments: [PromptAttachment] = []
        var thumbs: [UUID: CGImage] = [:]
        var assetId: String?
        var name: String?
    }

    private var promptState: PromptState {
        PromptState(prompt: prompt, marked: promptMarked,
                    mentions: promptMentions, attachments: promptAttachments,
                    thumbs: referenceThumbs, assetId: promptAssetId,
                    name: promptName)
    }

    private func setPromptState(_ s: PromptState) {
        clearReferenceFocus()
        promptAssetId = s.assetId
        promptName = s.name
        promptAttachments = s.attachments
        referenceThumbs = s.thumbs
        promptMentions = s.mentions
        promptMarked = s.marked
        prompt = s.prompt
        dropSuggestion()
        promptRevision += 1
        promptChanged()
    }

    /// The box's own undo steps (Clear's) are registered for this on the
    /// window's undo manager, beside its text's -- which are its
    /// storage's -- so either can go without the other fields'.
    @ObservationIgnored let promptUndoTarget = NSObject()
    /// The revision the last of them left the box at. Its words drawn
    /// keep the steps; words put in at any other (Use in Prompt, a tab,
    /// a suggestion applied) drop them (dropStalePromptUndo).
    @ObservationIgnored private var promptUndoRevision = -1

    /// `back` made the box's undo step, called `name`: ⌘Z puts it back,
    /// ⇧⌘Z what it replaced. On the prompt's undo manager -- the
    /// window's, its typing's -- so ⌘Z reaches it as the text's own
    /// (undoAny).
    private func registerPromptUndo(back: PromptState, name: String) {
        guard let um = promptTextView?.undoManager else { return }
        let now = promptState
        um.registerUndo(withTarget: promptUndoTarget) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self else { return }
                withAnimation(Self.motion) { self.setPromptState(back) }
                self.registerPromptUndo(back: now, name: name)
            }
        }
        um.setActionName(name)
        promptUndoRevision = promptRevision
    }

    /// The box's words replaced from outside its typing (PromptEditor's
    /// replaceText): the text's undo steps were of other words -- their
    /// ranges replayed on these run past the end, NSRangeException --
    /// and Clear's were of another box; both go, unless these are the
    /// words Clear or its undo put there.
    /// A box just made -- back from the timeline -- may not be in the
    /// window yet: the window's manager, then.
    func dropStalePromptUndo(_ tv: NSTextView) {
        guard promptRevision != promptUndoRevision,
              let um = tv.undoManager ?? editorWindow?.undoManager,
              let storage = tv.textStorage else { return }
        um.removeAllActions(withTarget: storage)
        um.removeAllActions(withTarget: promptUndoTarget)
    }

    /// Media into the prompt's row, each file once (one staged already
    /// is that one). A picture is the BASE when `forceBase` (dropped on
    /// the stage) or when it is the stage's result; the base leads the
    /// row, and the one before it becomes a reference. They are imported
    /// as they come. Their ids, in order.
    @discardableResult
    func addReferences(_ urls: [URL], forceBase: Bool = false) -> [UUID] {
        // A project is no reference: it opens, dropped outside the prompt.
        let projects = urls.filter(Self.isProjectFile)
        if !projects.isEmpty && projects.count == urls.count {
            flash(String(localized: "To open a project, drop it outside the prompt."), level: .warning)
            return []
        }
        var list = promptAttachments
        var ids: [UUID] = []
        var baseTaken = false
        var fresh: [PromptAttachment] = []
        for url in urls where url.isFileURL && !Self.isProjectFile(url) {
            let kind = PromptTextView.kind(of: url)
            let base = kind == "image" && !baseTaken
                && (forceBase || isStageResultFile(url))
            if base { baseTaken = true }
            let key = Self.fileKey(url)
            var item: PromptAttachment
            if let i = list.firstIndex(where: { Self.fileKey($0.url) == key }) {
                item = list.remove(at: i)
                if !base {
                    list.insert(item, at: i)
                    ids.append(item.id)
                    continue
                }
            } else {
                item = PromptAttachment(id: UUID(), url: url, kind: kind)
                if kind == "refmod" {
                    item.refmodKind = RefModFile.namedAs(url)
                }
                fresh.append(item)
            }
            if base {
                for j in list.indices { list[j].isBase = false }
                item.isBase = true
                list.insert(item, at: 0)
            } else {
                list.append(item)
            }
            ids.append(item.id)
        }
        withAnimation(Self.motion) { promptAttachments = list }
        for item in fresh { loadReferenceThumb(item) }
        importFiles(urls.filter { !Self.isProjectFile($0) })
        promptChanged()
        return ids
    }

    /// A medium of the row MENTIONED in the words at their caret (its
    /// menu's Insert at Cursor) -- as a drag of its thumbnail into the
    /// text mentions it there: one undoable change, the keyboard in the
    /// box after it.
    var canMentionAtCursor: Bool { promptTextView is PromptTextView }
    func mentionAtCursor(_ id: UUID) {
        guard let t = promptTextView as? PromptTextView,
              promptAttachments.contains(where: { $0.id == id }) else {
            return
        }
        t.insertMentions([id], at: t.cursorIndex)
        t.window?.makeFirstResponder(t)
    }

    /// Out of the row -- and out of the text, where it was mentioned
    /// (PromptEditor drops the mentions of what is not staged).
    func removeReference(_ id: UUID) {
        // Active: let go first, the stage as it was.
        if focusedReference == id { endActivation(restore: true) }
        withAnimation(Self.motion) {
            promptAttachments.removeAll { $0.id == id }
        }
        referenceThumbs[id] = nil
        promptChanged()
    }

    /// The picture to edit, or -- on the base -- none: a picture made
    /// the base leads the row.
    func toggleBase(_ id: UUID) {
        guard let i = promptAttachments.firstIndex(where: { $0.id == id }),
              promptAttachments[i].kind == "image" else { return }
        // The suggestion taken (or the base chosen another way): it goes.
        baseHint = nil
        var list = promptAttachments
        if list[i].isBase {
            list[i].isBase = false
        } else {
            for j in list.indices { list[j].isBase = false }
            var item = list.remove(at: i)
            item.isBase = true
            // The base opens a clip: no other mark of a keyframe on it.
            item.keyframe = nil
            list.insert(item, at: 0)
        }
        withAnimation(Self.motion) { promptAttachments = list }
    }

    /// The n-th picture of the row (0 first) as the base, or not (the
    /// snapshot hooks' badge clicks).
    func toggleBase(picture n: Int) {
        let pics = promptAttachments.filter { $0.kind == "image" }
        if pics.indices.contains(n) { toggleBase(pics[n].id) }
    }

    /// `id` to `index` in the row -- the order the model gets them in.
    /// The base keeps the lead.
    func moveReference(_ id: UUID, to index: Int) {
        guard let from = promptAttachments.firstIndex(where: { $0.id == id }),
              !promptAttachments[from].isBase else { return }
        var list = promptAttachments
        let item = list.remove(at: from)
        let lead = list.first?.isBase == true ? 1 : 0
        list.insert(item, at: min(max(index, lead), list.count))
        guard list != promptAttachments else { return }
        withAnimation(Self.motion) { promptAttachments = list }
    }

    /// A click on a thumbnail (released on it): it becomes the ACTIVE
    /// media -- or, active, it lets go.
    func toggleReferenceFocus(_ id: UUID) {
        guard !refusedForColorTarget() else { return }
        if focusedReference == id {
            endActivation(restore: true)
        } else {
            activateReference(id)
        }
    }

    func clearReferenceFocus() {
        if focusedReference != nil { endActivation(restore: true) }
    }

    /// What the stage goes back to when a row item is let go.
    enum StageReturn {
        case asset(String), base, none
    }

    private var currentReturn: StageReturn {
        if adjustsBase, baseAttachment != nil { return .base }
        if let id = stageAssetId { return .asset(id) }
        return .none
    }

    /// A row item made ACTIVE: its own copy on the stage -- made now, the
    /// original left as it was -- and every panel (Information with its
    /// canvas and length, Layers, Adjust, Crop, Trim) works on it, a
    /// picture, a clip or a sound alike. The stage's work comes back when
    /// it is let go.
    private func activateReference(_ id: UUID) {
        guard !isGenerating, let core, let projectId,
              let i = promptAttachments.firstIndex(where: { $0.id == id })
        else { return }
        let item = promptAttachments[i]
        guard let src = assetId(of: item) else {
            flash(String(localized: "Still importing \(item.url.lastPathComponent)…"), level: .warning)
            return
        }
        // Another active one ends; the stage is about to be replaced.
        if focusedReference != nil {
            endActivation(restore: false)
        } else {
            stageReturn = currentReturn
        }
        var target = src
        if !item.ownCopy {
            let name = asset(id: src)?.name
                ?? item.url.lastPathComponent
            let r = core.assetOp(project: projectId, "modify", [
                "asset": src, "name": String(localized: "\(name), edited"),
            ])
            guard r.ok, let made = r["asset"] as? String else {
                flash(r.message, level: .error)
                return
            }
            promptAttachments[i].asset = made
            promptAttachments[i].ownCopy = true
            promptAttachments[i].original = src
            reloadAssets()
            target = made
        }
        guard let a = asset(id: target) else { return }
        let keep = lastStageResult
        withAnimation(Self.motion) { focusedReference = id }
        putOnStage(a)
        lastStageResult = keep
        // Alone, named as the model will call it.
        withAnimation(Self.motion) {
            stage.b = nil
            stage.bLabel = ""
            stage.mode = .a
            stage.aLabel = activeLabel(promptAttachments[i])
        }
    }

    private func activeLabel(_ item: PromptAttachment) -> String {
        // A clip's keyframes: where it opens, where it ends.
        if let k = keyframes {
            if item.id == k.first?.id {
                return String(localized: "First frame")
            }
            if item.id == k.last?.id { return String(localized: "Last frame") }
        }
        if item.isBase { return String(localized: "To edit") }
        if let n = referenceNumber(item) {
            return String(localized: "Picture \(String(n))")
        }
        return ""
    }

    /// The active row item let go: its changes written; its copy gone if
    /// nothing was changed on it (the item the original again); the stage
    /// as it was, when `restore`.
    func endActivation(restore: Bool) {
        guard let id = focusedReference else { return }
        persistAdjustments()
        persistCrop()
        if clipOnStage {
            persistClipTracks()
            persistTrim()
        }
        withAnimation(Self.motion) { focusedReference = nil }
        discardUntouchedCopy(id)
        let back = stageReturn
        stageReturn = nil
        guard restore else { return }
        switch back {
        case .asset(let a)?:
            if let x = asset(id: a) {
                putOnStage(x)
            } else {
                clearStage()
            }
        case .base?:
            if let b = baseAttachment { showBase(b.url, item: b) }
        default:
            clearStage()
        }
    }

    /// A copy made for an activation that nothing was changed on: gone,
    /// the item the original again.
    private func discardUntouchedCopy(_ id: UUID) {
        guard let core, let projectId,
              let i = promptAttachments.firstIndex(where: { $0.id == id }),
              promptAttachments[i].ownCopy,
              let copy = promptAttachments[i].asset,
              let orig = promptAttachments[i].original,
              let c = asset(id: copy),
              let o = asset(id: orig),
              Self.untouched(c, from: o)
        else { return }
        let r = core.assetOp(project: projectId, "remove", ["asset": copy])
        guard r.ok else { return }
        promptAttachments[i].asset = orig
        promptAttachments[i].ownCopy = false
        promptAttachments[i].original = nil
        reloadAssets()
    }

    /// An edited copy as it was made: a composition of one layer showing
    /// the original, nothing changed -- or a copy of a composition with
    /// nothing changed from it.
    static func untouched(_ c: AssetDTO, from o: AssetDTO) -> Bool {
        if o.isComposition || o.isMarkupAsset {
            return (c.modifiers ?? []) == (o.modifiers ?? [])
                && (c.layers ?? []) == (o.layers ?? [])
                && c.canvas == o.canvas && c.timeline == o.timeline
                && c.markup == o.markup
        }
        let ls = c.layers ?? []
        return (c.modifiers ?? []).isEmpty && ls.count == 1
            && ls[0].source == o.id && ls[0].visible && !ls[0].mask
            && (ls[0].time ?? LayerTimeDTO()) == LayerTimeDTO()
            && c.canvas?.resized != true && c.timeline == nil
    }

    /// Nothing on the stage: the mark again.
    func clearStage() {
        dropStackPlan()
        withAnimation(Self.motion) {
            stage = ViewerState()
            stageVisible = false
            compareEngaged = false
        }
        parkedB = nil
        stageOriginal = nil
        stageAssetId = nil
        currentSlot = .a
        currentAside = nil
        adjustments = ImageAdjustments()
        crop = CropSpec()
    }

    /// A flat asset's EDITED COPY -- a composition of one layer showing it
    /// -- made and set active: only a composition is edited (DESIGN §3a).
    func editCopy(_ a: AssetDTO) {
        let id = composedTarget(a.id)
        if let c = asset(id: id) { setActive(c) }
    }

    /// An asset of the list SET ACTIVE -- a capture too, the project's
    /// composition too: on the stage, what every panel works on, changed
    /// in place.
    func setActive(_ a: AssetDTO) {
        guard !refusedForColorTarget() else { return }
        noteNavigation()
        if focusedReference != nil { endActivation(restore: false) }
        stageReturn = nil
        putOnStage(a)
    }

    /// What the model calls a staged picture, by number -- the base 1,
    /// then the other pictures in the row's order; none for a clip.
    func referenceNumber(_ item: PromptAttachment) -> Int? {
        // A clip's reference: its number within its kind ("<Video 1>").
        if usesReferences {
            return referenceBadge(item).flatMap {
                Int($0.filter(\.isNumber))
            }
        }
        // A clip's keyframes: Picture 1 it opens on, Picture 2 it ends
        // on -- ending on one alone, Picture 1; a chosen model reads
        // nothing else.
        if let k = keyframes {
            return item.id == k.first?.id ? 1
                : item.id == k.last?.id ? (k.first == nil ? 1 : 2) : nil
        }
        if videoChoicePinned { return nil }
        return numberedPictures.firstIndex { $0.id == item.id }
            .map { $0 + 1 }
    }

    /// The file's thumbnail, made here (ImageIO, or a clip's first frame)
    /// -- not QuickLook, whose cache would keep a copy on disk, which the
    /// anonymous session must not leave behind.
    private func loadReferenceThumb(_ item: PromptAttachment) {
        // A RefMod is latents: its symbol is its picture.
        if item.kind == "refmod" { return }
        let url = item.url
        let kind = item.kind
        let id = item.id
        Task { [weak self] in
            let cg: CGImage? = kind == "video"
                ? await PromptTextView.videoFrame(url, maxPixels: 240)
                : kind == "audio"
                ? await AudioWaveform.image(url, width: 240, height: 120)
                : await Task.detached(priority: .userInitiated) {
                    PromptTextView.imageThumbnail(url, maxPixels: 240)
                }.value
            guard let self, let cg,
                  self.promptAttachments.contains(where: { $0.id == id })
            else { return }
            self.referenceThumbs[id] = cg
        }
    }

    /// The prompt's base changed (dropped, toggled on its badge, removed):
    /// it takes the output size, and the stage shows it. With none, the
    /// stage goes back to what it showed before -- the last result, or
    /// the mark when nothing has been made. A result dragged in as the
    /// base is on the stage already, and stays as it is; so does a
    /// generation in flight.
    ///
    /// Run from the view (ComposerStack's onChange), not a didSet.
    func baseChanged(to url: URL?) {
        if let url { adoptBaseSize(url) }
        guard !isGenerating else { return }
        if let url {
            let path = url.standardizedFileURL.path
            if stageBaseURL?.standardizedFileURL.path == path { return }
            if stageBaseURL == nil && isStageResultFile(url) { return }
            showBase(url)
        } else if stageBaseURL != nil {
            restoreStage()
        }
    }

    /// What the stage was when an EDIT started: put back when it stops or
    /// fails. Its live frames take the stage (showLive) -- and with it the
    /// stage's hold on the picture being edited -- so without this a
    /// stopped edit left a preview frame on the stage that no file or
    /// asset is, and the next Start edited from "the picture on the
    /// stage": a picture that was never made. Put back, the stage shows
    /// the original again, the picture to edit.
    /// A task Start began, as the app keeps it: what its result is
    /// compared with (an edit's base) and where it goes (the layer chosen
    /// at Start), the stage as it was at Start (an edit stopped puts it
    /// back), its clock, and its latest preview -- shown at once when
    /// the stage watches it again.
    private struct TaskContext {
        var kind: Modality
        var base: (image: CGImage, label: String, fitted: Bool)?
        /// Where its result lands: the composition active at Start, its
        /// selected layer when it was on the stage, and the frame (or
        /// page) shown there; nil: a composition of its own.
        var onto: String?
        var at: String?
        var offset = 0
        /// Asked with nothing active while the project had no
        /// composition -- or while the stage watched a task asked so: it
        /// lands in the project's, made by the first result to land.
        /// Nine Starts queued at once made eight compositions of one
        /// picture each beside the project's (17 in Assets), where one
        /// after another made the project's nine layers.
        var intoProject = false
        var stageAtStart: StageAtStart?
        /// When it began to run (nil while queued).
        var started: Date?
        var ends: Date?
        var step = 0
        var steps = 0
        var refineSteps = 0
        var preview: CGImage?
        var clip: PreviewClip?
        /// The AGENT's shot (DESIGN §9b), not a Start's: watched while the
        /// stage follows the agent, laid on its timeline by the core --
        /// nothing here lands it, refuses it for memory or stops it.
        var agents = false
        /// A PROGRAM drawn (DESIGN §4t): its frames the stage's preview
        /// as they come, the drawing viewed as it lands -- the core keeps
        /// it in Assets, nothing here lands it. `asked`: by the person
        /// (Render Again), not a session: its failure said here.
        var program = false
        var asked = false
        /// Made on the Gen screen (DESIGN §10a Gen): its result the
        /// scratch tray's -- landed nowhere, watched by no stage.
        var scratch = false
    }

    private struct StageAtStart {
        var stage: ViewerState
        var visible: Bool
        var original: CGImage?
        var assetId: String?
        var baseURL: URL?
        var baseOriginal: CGImage?
        var beforeBase: StageBeforeBase?
        var currentSlot: StageSlot?
        var currentAside: (image: CGImage, fit: CanvasFit, label: String,
                           surface: IOSurface?)?
    }
    @ObservationIgnored private var stageAtStart: StageAtStart?

    /// What the stage showed before a base took it: put back when the
    /// prompt has no base again.
    private struct StageBeforeBase {
        var stage: ViewerState
        var visible: Bool
        var original: CGImage?
        var assetId: String?
        var currentSlot: StageSlot?
        var currentAside: (image: CGImage, fit: CanvasFit, label: String,
                           surface: IOSurface?)?
        var adjustments: ImageAdjustments
        var crop: CropSpec
    }
    private var stageBeforeBase: StageBeforeBase?
    /// The row item the stage shows to adjust (`stagedItem`).
    private var stagedItemId: UUID?

    /// The results the stage holds -- shown, or set aside while a picture
    /// of the prompt (or a running edit) has it, to come back after.
    var stageAssetsHeld: [String] {
        ([stageAssetId, stageBeforeBase?.assetId, stageAtStart?.assetId]
            + taskContexts.values.map { $0.stageAtStart?.assetId })
            .compactMap { $0 }
    }

    /// The picture to edit, on the stage, captioned "To edit". False when
    /// it cannot be read.
    @discardableResult
    private func showBase(_ url: URL, item: PromptAttachment? = nil,
                          label: String? = nil) -> Bool {
        guard let img = Self.loadImage(url) else { return false }
        persistAdjustments()  // what was on the stage keeps its values
        persistCrop()
        if stageBaseURL == nil {
            stageBeforeBase = StageBeforeBase(
                stage: stage, visible: stageVisible, original: stageOriginal,
                assetId: stageAssetId, currentSlot: currentSlot,
                currentAside: currentAside,
                adjustments: adjustments, crop: crop)
        }
        stageBaseURL = url
        withAnimation(Self.motion) {
            stage.a = img
            stage.video = nil
            stage.clip = nil
            // A clip opens on it rather than editing it.
            stage.aLabel = label ?? (opensOnPicture
                ? String(localized: "First frame")
                : String(localized: "To edit"))
            stage.b = nil
            stage.bLabel = ""
            stage.mode = .a
            stageVisible = true
        }
        stage.fitRequest += 1
        // Not a result: nothing to share or inspect until one lands. The
        // picture itself can be adjusted before it is edited, and comes
        // back with what it had.
        stageOriginal = nil
        stageAssetId = nil
        currentSlot = .a
        currentAside = nil
        adjustTask?.cancel()
        stageBaseOriginal = img
        stagedItemId = item?.id
            ?? promptAttachments.first { Self.fileKey($0.url) == Self.fileKey(url) }?.id
        // What its asset carries (the item's modified copy's look), else
        // what it was given here before its import finished.
        let shown = stagedItem.flatMap { assetId(of: $0) }
            .flatMap { id in asset(id: id) }
            ?? asset(forFile: url)
        adjustments = shown?.adjustments
            ?? baseAdjustments[Self.fileKey(url)] ?? ImageAdjustments()
        crop = shown?.crop
            ?? baseCrops[Self.fileKey(url)] ?? CropSpec()
        if !adjustments.isIdentity { renderAdjusted() }
        return true
    }

    /// One file's key, whichever way its URL was spelled.
    private static func fileKey(_ url: URL) -> String {
        url.standardizedFileURL.path
    }

    /// The stage as it was before the base took it.
    private func restoreStage() {
        persistAdjustments()  // the picture to edit keeps its values
        persistCrop()
        stageBaseURL = nil
        stageBaseOriginal = nil
        stagedItemId = nil
        let before = stageBeforeBase
        stageBeforeBase = nil
        adjustTask?.cancel()
        // A clip back on the stage: a player made for it again.
        if before?.stage.video != nil { forgetVideoCommand() }
        withAnimation(Self.motion) {
            if let before {
                stage = before.stage
                stageVisible = before.visible
            } else {
                stage = ViewerState()
                stageVisible = false
            }
        }
        stage.fitRequest += 1
        stageOriginal = before?.original
        stageAssetId = before?.assetId
        currentSlot = before.map { $0.currentSlot } ?? .a
        currentAside = before?.currentAside
        adjustments = before?.adjustments ?? ImageAdjustments()
        crop = before?.crop ?? CropSpec()
    }

    /// `size`: the output's; nil lets an edit follow its base's shape.
    /// `inline`: the asset at each U+FFFC of `promptMarked` (simple
    /// mode); empty sends the plain prompt.
    private func submit(size: (width: Int, height: Int)?,
                        base: String? = nil, references refs: [String],
                        inline: [String] = [],
                        baseAdjust: ImageAdjustments? = nil,
                        baseCrop: CropSpec? = nil) {
        guard let core, let projectId else { return }
        var req: [String: Any] = [
            "project": projectId,
            "prompt": (inline.isEmpty ? prompt : promptMarked)
                .trimmingCharacters(in: .whitespacesAndNewlines),
            "preference": sentPreference.rawValue,
        ]
        if let t = sentTuning { req["tuning"] = t }
        if !inline.isEmpty { req["inline"] = inline }
        // Its tags' row, and the prompt it came from (DESIGN §10c).
        req["row"] = rowAssetIds
        if let pa = promptAssetId { req["prompt_asset"] = pa }
        if let n = promptGivenName { req["prompt_name"] = n }
        if willEdit {
            req["model"] = editModel
            req["mode"] = "edit"
            // The base fills the size asked for (centre-cropped to it);
            // pictures without one are composed into a picture of it.
            if let base {
                req["base"] = base
                if let baseAdjust { req["base_adjust"] = baseAdjust.json }
                if let baseCrop { req["base_crop"] = baseCrop.json }
            }
        } else {
            req["model"] = imageModel
        }
        if let size {
            req["width"] = size.width
            req["height"] = size.height
        }
        if !negative.isEmpty { req["negative"] = negative }
        if let seed = Int64(seedText) { req["seed"] = seed }
        if !refs.isEmpty { req["references"] = refs }
        // A batch (Start's menu): that many pictures, one at the seed and
        // the rest after it, made together -- by Start itself too, as the
        // menu's row says.
        let batch = startBatch > 1 ? startBatch
            : offersBatch ? batchCount : 1
        if batch > 1 {
            req["batch"] = batch
            req["batch_seeds"] = batchSeeds
            req["batch_mode"] = batchMode
        }
        destined(&req)
        let r = core.generateImage(req)
        guard r.ok, let job = r.job else {
            flash(r.message, level: .error)
            return
        }
        began(job: job)
        // Start would have split it with the paired Mac: a batch runs
        // here alone (the core's), said.
        if batch > 1, startDestination.isEmpty,
           let pair = startDestinations.first(where: { $0.kind == .split }),
           pair.ready {
            flash(String(localized: "A batch of \(String(batch)) runs on this Mac alone: splitting with \(pair.name) takes a batch of 1."),
                  level: .warning)
        }
    }

    func stop() {
        // The agent's shot is stopped with the agent (its card's Stop).
        guard !watchingAgentShot else { return }
        if let job = generationJob { cancel(job: job) }
    }

    func cancel(job: String) {
        _ = core?.cancel(job: job)
    }

    /// The assistant rewrites the prompt for the model Start would run.
    /// A model whose makers publish a rewriter (Qwen-Image 2.1) gets
    /// theirs: the assistant is shown an edit's pictures and names them
    /// as the model does. A shape the user chose is part of the request.
    func enhance() {
        takeTypedFields()
        guard let core, !prompt.isEmpty, enhanceJob == nil else { return }
        var req: [String: Any] = [
            // What Start makes, for the model it runs -- whose language
            // the suggestion is written in (English for a model that
            // reads only English). A song's words are its style, then its
            // lyrics.
            "target": activeModality.rawValue,
            "model": runningModel,
            "mode": willEdit ? "edit" : "generate",
        ]
        req["prompt"] = promptMarked
        req["inline"] = inlineAssets
        req["row"] = rowAssetIds
        if let pid = projectId { req["project"] = pid }
        if let b = baseAttachment, let a = assetId(of: b) {
            req["base"] = a
        }
        // A clip's keyframes: the picture it opens on, and ends on --
        // or ends on alone (L2VA), with none to open on.
        if let k = keyframes {
            req["base"] = k.first.flatMap { assetId(of: $0) }
            if let l = k.last { req["last"] = assetId(of: l) }
        }
        req["references"] = promptAttachments
            .filter { !$0.isBase && $0.kind == "image" }
            .compactMap { assetId(of: $0) }
        // A clip as Start would make it -- its length, its frame, the
        // picture it opens on (the base) or its references as Start sends
        // them: a video model's makers' guide is written to them.
        if activeModality == .video {
            req["frames"] = clipFrames
            let d = dimensions
            req["size"] = "\(d.width)x\(d.height)"
            if usesReferences {
                let r = referenceRequest
                req["references"] = r.refs.compactMap { $0 }
                if let c = r.cont { req["continue"] = c }
                req["reference_sound"] = hasSongReference && keepSongSound
                req.removeValue(forKey: "base")
            } else if let g = guidedContinuation, let id = assetId(of: g) {
                // Through its tail: told it carries that clip on.
                req["continue"] = id
                req.removeValue(forKey: "base")
            }
        }
        // A shape the user chose -- not the default square, not the
        // base's own size -- is part of the request.
        if activeModality == .image,
           customSize != nil ? !sizeIsBase : orientation != .square {
            let d = dimensions
            req["size"] = "\(d.width)x\(d.height)"
        }
        // A song's Length: its lyrics are written to fit (Auto: none);
        // speech's, its words.
        if activeModality == .audio,
           let s = speaks ? (speechTakesLength ? speechSeconds : nil)
                          : songSeconds {
            req["seconds"] = s
        }
        let r = core.enhancePrompt(req)
        guard r.ok, let job = r.job else {
            flash(r.message, level: .error)
            return
        }
        withAnimation(Self.motion) {
            enhanceJob = job
            enhanceDraft = ""
            enhanceTab = currentTabId
            enhanceFor = runningModel
            enhanced = nil
        }
    }

    /// The model whose prompt outline an empty box starts from: the one
    /// Start would run, when it has one (catalog `prompting.outline`).
    var outlineModel: CatalogModel? {
        runningModelInfo.flatMap { $0.hasOutline == true ? $0 : nil }
    }

    /// The box empty, it starts from the model's prompt template -- its
    /// sections as it was trained on them, each with a hint, the row's
    /// media already named where they belong (core
    /// assist::prompt_outline). The assistant is not asked: there is
    /// nothing to enhance yet.
    func insertOutline() {
        guard let core, prompt.isEmpty, let m = outlineModel else { return }
        let items = promptAttachments.filter { Self.refKind($0.namedAs) != nil }
        // A clip's keyframes by their places in the row; none, none.
        let k = keyframes
        let place = { (a: PromptAttachment?) -> Int in
            a.flatMap { a in items.firstIndex { $0.id == a.id } } ?? -2
        }
        let text = core.promptOutline(
            model: m.id, row: items.map(\.kind),
            first: place(k?.first), last: place(k?.last),
            seconds: activeModality == .video
                ? Double(clipFrames) / clipFPS : 0)
        guard !text.isEmpty else { return }
        promptMentions = []
        promptMarked = text
        setPrompt(text)
        dropSuggestion()
    }

    /// The assistant's button: words are enhanced; an empty box starts
    /// from the model's prompt template.
    func assistantPressed() {
        if prompt.isEmpty { insertOutline() } else { enhance() }
    }

    var assistantEnabled: Bool {
        // The Agent tab's prompt is a request: nothing to enhance.
        guard enhanceJob == nil, !activeModality.isAgentic, !inVoiceOver
        else { return false }
        return prompt.isEmpty ? outlineModel != nil : assistantReady
    }

    var assistantHelp: String {
        if prompt.isEmpty, let m = outlineModel {
            return String(localized: "Start from \(m.name)'s prompt template")
        }
        return assistantReady
            ? String(localized: "Enhance the prompt with the on-device assistant")
            : String(localized: "Install the assistant model in Settings › Models")
    }

    /// The open prompt's tab (nil before the Prompt Editor made any).
    var currentTabId: UUID? {
        promptTabs.indices.contains(activePromptTab)
            ? promptTabs[activePromptTab].id : nil
    }

    /// The running suggestion is for the prompt open now.
    var enhanceHere: Bool { enhanceTab == nil || enhanceTab == currentTabId }

    /// The assistant is writing a suggestion for the prompt open now.
    var suggestionWriting: Bool {
        enhanced == nil && enhanceJob != nil && enhanceHere
    }

    /// A suggestion is offered, or being written, for the prompt open now.
    var suggesting: Bool { enhanced != nil || suggestionWriting }

    /// The suggestion -- written, or being written -- let go: a running
    /// assistant stopped.
    func dropSuggestion() {
        if let job = enhanceJob {
            cancel(job: job)
            enhanceJob = nil
        }
        enhanceDraft = ""
        enhanceTab = nil
        enhanced = nil
    }

    /// The suggestion replaces the prompt: its tags ("<image2>") become
    /// the pictures they name, in place (PromptEditor), and the shape it
    /// was written for becomes the output's.
    func acceptEnhanced() {
        guard let e = enhanced else { return }
        keepWordsBefore(e)
        negative = e.negative
        withAnimation(Self.motion) {
            enhanced = nil
            applySuggestedShape(aspect: e.aspect, follow: e.follow)
        }
        setPrompt(e.prompt)
    }

    /// The suggestion applied keeps the words it replaces (DESIGN §10c):
    /// the core captures them as a prompt, as Start would, and the
    /// suggestion as a prompt MADE FROM them -- its upstream, kept as it
    /// is, to be put back in the box (Assets' Use Original in Prompt, a
    /// result's Information), changed and enhanced again. The box's
    /// prompt is the enhanced one from now on, named as the box was.
    private func keepWordsBefore(_ e: EnhancedPrompt) {
        let inline = inlineAssets
        let before = (inline.isEmpty ? prompt : promptMarked)
            .trimmingCharacters(in: .whitespacesAndNewlines)
        guard let core, let projectId, !before.isEmpty else { return }
        let after = suggestionMentions(e.prompt)
        var req: [String: Any] = [
            "prompt": before,
            "inline": inline,
            "enhanced": after.marked
                .trimmingCharacters(in: .whitespacesAndNewlines),
            "enhanced_inline": after.inline,
            "row": rowAssetIds,
            "for": e.model,
        ]
        if let pa = promptAssetId { req["prompt_asset"] = pa }
        if let n = promptGivenName { req["prompt_name"] = n }
        let r = core.assetOp(project: projectId, "apply-suggestion", req)
        guard r.ok, let id = r["asset"] as? String else {
            flash(r.message, level: .error)
            return
        }
        promptAssetId = id
        reloadAssets()
    }

    /// A suggestion as the box will hold it: the edit model's own picture
    /// tags ("<image2>") as mentions of those pictures (U+FFFC, each
    /// picture's asset; "" one not imported yet), positional tags as
    /// they are.
    func suggestionMentions(_ text: String)
        -> (marked: String, inline: [String]) {
        let words = text as NSString
        let found = pictureTags(in: words)
        guard !found.isEmpty else { return (text, []) }
        var marked = ""
        var inline: [String] = []
        var at = 0
        for (r, pic) in found {
            marked += words.substring(
                with: NSRange(location: at, length: r.location - at))
            marked += "\u{FFFC}"
            inline.append(assetId(of: pic) ?? "")
            at = r.location + r.length
        }
        marked += words.substring(from: at)
        return (marked, inline)
    }

    /// Where the edit model's own picture tags ("<image2>", its
    /// `referenceTag`) stand in `words`, each with the picture it names:
    /// in order, none overlapping. A suggestion names the pictures so.
    func pictureTags(in words: NSString)
        -> [(range: NSRange, picture: PromptAttachment)] {
        let format = referenceTag
        guard !format.isEmpty else { return [] }
        var found: [(range: NSRange, picture: PromptAttachment)] = []
        for n in 1...max(1, promptAttachments.count) {
            guard let pic = picture(numbered: n) else { continue }
            let tag = format.replacingOccurrences(of: "{n}", with: "\(n)")
            var from = 0
            while from < words.length {
                let r = words.range(
                    of: tag, range: NSRange(location: from,
                                            length: words.length - from))
                guard r.location != NSNotFound else { break }
                if !found.contains(where: {
                    NSIntersectionRange($0.range, r).length > 0 }) {
                    found.append((r, pic))
                }
                from = r.location + r.length
            }
        }
        return found.sorted { $0.range.location < $1.range.location }
    }

    /// The prompt an ENHANCED one was made from: the words before the
    /// suggestion was applied (its upstream).
    func promptUpstream(of a: AssetDTO) -> AssetDTO? {
        guard a.isEnhancedPrompt, let id = a.promptInput else { return nil }
        return asset(id: id)
    }

    /// `follow` ("<image1>"): the size of that picture; else `aspect`
    /// ("3:2"): a preset when one has that shape, else a custom size of
    /// that shape at the present area.
    private func applySuggestedShape(aspect: String, follow: String) {
        if !follow.isEmpty {
            let digits = follow.filter(\.isNumber)
            if let n = Int(digits), let pic = picture(numbered: n) {
                adoptBaseSize(pic.url)
            }
            return
        }
        let parts = aspect.split(separator: ":").compactMap { Double($0) }
        guard parts.count == 2, parts[0] > 0, parts[1] > 0 else { return }
        let r = parts[0] / parts[1]
        if abs(r - 1) < 0.02 {
            customSize = nil
            orientation = .square
            return
        }
        let long = max(r, 1 / r)
        if let preset = AspectRatio.allCases.first(where: {
            abs(Foundation.log($0.ratio / long)) < 0.03
        }) {
            customSize = nil
            orientation = r > 1 ? .landscape : .portrait
            aspectRatio = preset
            return
        }
        let d = dimensions
        let area = Double(d.width * d.height)
        let w = (area * r).squareRoot()
        customSize = PixelSize(
            width: Int(w.rounded()).clamped(to: PixelSize.edges),
            height: Int((area / w).rounded()).clamped(to: PixelSize.edges))
        sizeIsBase = false
    }

    /// Reject: the suggestion goes -- stopped, if it is still being
    /// written.
    func dismissEnhanced() {
        withAnimation(Self.motion) { dropSuggestion() }
    }

    // MARK: - Viewers

    /// The picture an edit result was made from (its recipe's base).
    func baseAsset(of asset: AssetDTO) -> AssetDTO? {
        guard let r = asset.recipe, r.op == "edit-image",
              let id = r.inputs?.first(where: { $0.role == "base" })?.asset
        else { return nil }
        return self.asset(id: id)
    }

    // MARK: Layer looks

    /// What a layer's look changes, for its row in the Layers list: its
    /// adjustments, where it lies (crop, scale, offset), its turn -- and,
    /// on a clip, whether any of them is keyed (changes over time).
    struct LayerLook: Equatable {
        var adjust = false
        var place = false
        var turn = false
        var keyed = false
    }

    /// The selected layer's as the panels hold them now; the others' as
    /// recorded.
    func layerLook(_ id: String) -> LayerLook {
        if keyedStage, let clip = stageStack {
            let live = id == activeLayer
            let a = live ? clipAdjustKeys : clip.adjustKeys(layer: id)
            let c = live ? clipCropKeys : clip.cropKeys(layer: id)
            return LayerLook(adjust: !a.isEmpty && !a.isIdentity,
                             place: (!c.place.isEmpty && !c.place.isIdentity)
                                || (!c.edge.isEmpty && !c.edge.isIdentity),
                             turn: !c.turn.isEmpty && !c.turn.isIdentity,
                             keyed: a.keys.count > 1
                                || c.place.keys.count > 1
                                || c.turn.keys.count > 1
                                || c.edge.keys.count > 1)
        }
        guard let pic = stagePicture else { return LayerLook() }
        let live = id == activeLayer
        let adj = live ? adjustments : pic.adjustments(layer: id)
        let c = live ? crop : pic.crop(layer: id)
        var placed = c
        placed.rotate = 0
        placed.pad = CropSpec().pad
        return LayerLook(adjust: !adj.isIdentity,
                         place: !placed.isIdentity,
                         turn: abs(c.rotate) > 0.0001)
    }

    // MARK: Canvas and timeline

    /// The stack's own frame: its bottom layer through its crop -- what a
    /// canvas is resized from (core Controller::own_frame).
    func ownFrame(of a: AssetDTO) -> (width: Int, height: Int) {
        if let f = a.ownFrame { return (f.w, f.h) }
        let crop = a.kind == "video"
            ? a.cropKeys.place.value(at: 0) ?? CropSpec()
            : a.crop(layer: "")
        if !crop.isIdentity, crop.canvasWidth > 0, crop.canvasHeight > 0 {
            return (crop.canvasWidth, crop.canvasHeight)
        }
        if a.id == stageAssetId, a.kind == "image", let img = stageOriginal {
            return (img.width, img.height)
        }
        let f = a.info?.frame
        return (f?.w ?? 0, f?.h ?? 0)
    }

    /// The canvas as it is: its own frame, or the size it was given --
    /// what Information › Canvas shows and Canvas Size's ×2 doubles.
    func canvasSize(of a: AssetDTO) -> (width: Int, height: Int) {
        if let c = a.canvas, c.resized { return (c.w, c.h) }
        return ownFrame(of: a)
    }

    /// Canvas Size, anchored (0, 0.5, 1 across and down).
    func setCanvas(_ a: AssetDTO, width: Int, height: Int,
                   anchorX: Double, anchorY: Double) {
        guard let core, let projectId else { return }
        // The panels' values first: the resize moves the layers' places.
        flushPanels()
        let r = core.setCanvas(project: projectId, asset: composedTarget(a.id), width: width,
                               height: height, anchorX: anchorX,
                               anchorY: anchorY)
        canvasChanged(r)
    }

    func resetCanvas(_ a: AssetDTO) {
        guard let core, let projectId else { return }
        flushPanels()
        canvasChanged(core.resetCanvas(project: projectId,
                                       asset: composedTarget(a.id)))
    }

    private func canvasChanged(_ r: CoreReply) {
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        reloadAssets()
        // A composition that keeps a frame of its own is resized as that
        // frame (core fold_canvas_): its layers' places changed with it,
        // and the panels take them again -- held, they would be written
        // back over it.
        if let s = stageStack, s.canvas?.framed == true {
            if keyedStage {
                loadClipTracks(s, layer: activeLayer)
            } else {
                crop = s.crop(layer: activeLayer)
            }
        }
        if clipOnStage {
            refreshStackPlan()
            return
        }
        if stageComposed {
            recomposite()
        } else if let pic = stagePicture, let url = pic.url,
                  let img = Self.loadImage(url) {
            // Its own frame again: the picture as read, adjusted.
            stageOriginal = img
            stage.a = img
            redrawAdjusted()
        }
        stage.fitRequest += 1
    }

    /// A timeline's frame rate: what it holds keeps its place in time;
    /// the project's carries the Output's with it.
    func setCompositionRate(_ a: AssetDTO, num: Int64, den: Int64) {
        guard let core, let projectId else { return }
        let r = core.setCompositionRate(project: projectId, asset: a.id,
                                        num: num, den: den)
        if !r.ok { flash(r.message, level: .error) }
        reloadAssets()
        if a.isProject { reloadOutput() }
        if clipOnStage { refreshStackPlan() }
    }

    /// A clip's timeline length, in its frames; 0 is its own.
    func setTimeline(_ a: AssetDTO, frames: Int) {
        guard let core, let projectId else { return }
        let r = core.setTimeline(project: projectId,
                                 asset: composedTarget(a.id),
                                 frames: frames)
        if !r.ok { flash(r.message, level: .error) }
        reloadAssets()
        if clipOnStage { refreshStackPlan() }
    }

    // MARK: History on the stage

    /// The current state's picture as shown: in its side of the compare,
    /// or kept aside while history states hold both.
    private var currentImage: CGImage? {
        switch currentSlot {
        case .a: stage.a
        case .b: stage.b
        case nil: currentAside?.image
        }
    }

    /// The current state drawn again (adjusted, composed): where it shows,
    /// or aside -- with the GPU surface it was drawn into, which the
    /// canvas shows as it is.
    private func showCurrent(_ img: CGImage, surface: IOSurface? = nil) {
        stageDrawnSmall = false
        // What the stage shows is what the next result is compared with:
        // the project as composed, not the file of its layer 0.
        if !isGenerating {
            lastStageResult = (img, String(localized: "Previous"))
        }
        switch currentSlot {
        case .a:
            stage.a = img
            stage.aSurface = surface
        case .b:
            stage.b = img
            stage.bSurface = surface
        case nil:
            currentAside?.image = img
            currentAside?.surface = surface
        }
    }

    /// The history again, from the core: after a result lands, and when
    /// a project opens.
    func reloadHistory() {
        guard let core, let projectId else {
            history = []
            return
        }
        let r = core.history(project: projectId)
        guard r.ok, let list = DTO.decode([HistoryEntryDTO].self,
                                          r["entries"]) else { return }
        if list != history { history = list }
    }

    /// The history state at `url` (its picture's file), if it is one.
    func historyEntry(at url: URL) -> HistoryEntryDTO? {
        let path = url.standardizedFileURL.path
        return history.last { $0.url.standardizedFileURL.path == path }
    }

    /// The picture an asset was made from, as the model got it (its
    /// generation's base in the history): an edit's, or a clip's opening
    /// picture.
    func baseEntry(of a: AssetDTO) -> HistoryEntryDTO? {
        history.last { $0.isBase && $0.isPicture && $0.generation == a.id }
    }

    /// The stage can take a picture to compare: it shows a still, and the
    /// project has another picture -- an asset, or a base as the model
    /// got it.
    var stageTakesCompare: Bool {
        guard stageVisible && !stage.showsMotion && stage.a != nil
              && !isGenerating else { return false }
        return assets.contains {
            $0.kind == "image" && $0.head > 0 && $0.op != "project"
                && $0.id != stageAssetId
        } || history.contains { $0.isBase && $0.isPicture }
    }

    /// A picture of the asset list takes one side of the compare --
    /// dropped on its A or B button, or its menu's Compare -- as it looks:
    /// its file, or with layers or a look of its own, the core's
    /// flattening of it.
    func compareAsset(_ a: AssetDTO, in slot: StageSlot) {
        guard !refusedForColorTarget() else { return }
        guard stageTakesCompare, a.kind == "image",
              let img = compareImage(a) else { return }
        let name = a.op == "project" ? (projectName ?? a.name) : a.name
        compare(img, label: name, id: a.id, in: slot)
    }

    /// What was dropped on A or B: a picture of the asset list (a row's
    /// "valtz-asset:<id>"), or the one an asset was made from (its file).
    /// A clip or a song goes on the stage itself. True when it took the
    /// side.
    func dropOnCompare(_ url: URL, in slot: StageSlot) -> Bool {
        if let id = Self.draggedAssets([url]).first {
            guard stageTakesCompare,
                  let a = asset(id: id),
                  a.kind == "image" else { return false }
            compareAsset(a, in: slot)
            return true
        }
        guard stageTakesCompare, let e = historyEntry(at: url),
              e.isPicture else { return false }
        compare(e, in: slot)
        return true
    }

    /// A base as the model got it takes one side of the compare.
    func compare(_ entry: HistoryEntryDTO, in slot: StageSlot) {
        guard !refusedForColorTarget() else { return }
        guard stageTakesCompare, entry.isPicture,
              let img = Self.loadImage(entry.url) else { return }
        compare(img, label: entry.caption, id: entry.id, in: slot)
    }

    private func compareImage(_ a: AssetDTO) -> CGImage? {
        if (a.layers ?? []).isEmpty, (a.modifiers ?? []).isEmpty,
           let url = a.url {
            return Self.loadImage(url)
        }
        guard let core, let projectId else { return nil }
        try? FileManager.default.createDirectory(
            at: Self.shareRoot, withIntermediateDirectories: true)
        let out = Self.shareRoot.appendingPathComponent(
            "compare-\(a.id)-\(a.modified).png")
        let r = core.flatten(project: projectId, asset: a.id, to: out.path)
        guard r.ok else {
            flash(r.message, level: .error)
            return nil
        }
        return Self.loadImage(out)
    }

    /// A picture takes one side of the compare. It is fitted onto the
    /// canvas, the current state's pixel grid, as an edit's base is
    /// (CanvasFit.centreCrop), so the two line up. A side that showed the
    /// current state no longer does: the state is kept aside, and Return
    /// to Current brings it back.
    private func compare(_ img: CGImage, label: String, id: String,
                         in slot: StageSlot) {
        let canvas = canvasSize()
        stageCanvas = canvas
        let placed = canvas.map { CanvasFit.centreCrop(img, onto: $0) }
            ?? (img, .identity)
        if currentSlot == slot, let shown = currentImage {
            currentAside = (shown, slot == .a ? stage.aFit : stage.bFit,
                            slot == .a ? stage.aLabel : stage.bLabel,
                            slot == .a ? stage.aSurface : stage.bSurface)
            currentSlot = nil
        }
        let hadB = stage.b != nil
        parkedB = nil
        withAnimation(Self.motion) {
            compareEngaged = true
            switch slot {
            case .a:
                stage.a = placed.0
                stage.aFit = placed.1
                stage.aLabel = label
                stage.aCompared = id
            case .b:
                stage.b = placed.0
                stage.bFit = placed.1
                stage.bLabel = label
                stage.bCompared = id
            }
            // A second picture where there was none: shown against A.
            if slot == .b && !hadB && stage.mode == .a {
                stage.mode = .wipe
            }
            // Beside a compared picture, the current one says what it is.
            if currentSlot == .a && stage.aLabel.isEmpty {
                stage.aLabel = String(localized: "Current")
            } else if currentSlot == .b && stage.bLabel.isEmpty {
                stage.bLabel = String(localized: "Current")
            }
        }
        stage.fitRequest += 1
    }

    /// A shows the current state again; B stays as it is.
    func returnToCurrent() {
        guard currentSlot == nil, let aside = currentAside else { return }
        withAnimation(Self.motion) {
            stage.a = aside.image
            stage.aSurface = aside.surface
            stage.aFit = aside.fit
            stage.aLabel = aside.label.isEmpty && stage.b != nil
                ? String(localized: "Current") : aside.label
        }
        currentSlot = .a
        currentAside = nil
        stage.fitRequest += 1
    }

    /// The pixel grid the compare lines up on: a side that is not fitted
    /// onto another is one; failing that, the last one found.
    private func canvasSize() -> CGSize? {
        if let a = stage.a, stage.aFit == .identity {
            return CGSize(width: a.width, height: a.height)
        }
        if let b = stage.b, stage.bFit == .identity {
            return CGSize(width: b.width, height: b.height)
        }
        return stageCanvas
    }

    /// The title bar's compare button: on, or off -- the current state
    /// back in A, B set aside for next time.
    func toggleCompare() {
        guard canToggleCompare else { return }
        guard !refusedForColorTarget() else { return }

        if compareOn {
            endCompare()
            return
        }
        withAnimation(Self.motion) {
            compareEngaged = true
            if stage.b == nil, let p = parkedB {
                stage.b = p.image
                stage.bFit = p.fit
                stage.bLabel = p.label
                stage.bSurface = p.surface
                stage.bCompared = p.compared
                stage.aLabel = p.aLabel
                if lined(p.image) { stage.mode = .wipe }
            }
            parkedB = nil
        }
        stage.fitRequest += 1
    }

    /// The compare off, as its button turns it off: the current state
    /// back in A, B set aside for next time.
    func endCompare() {
        guard compareOn else { return }
        if currentSlot == nil { returnToCurrent() }
        if currentSlot == .b { swapStage() }
        withAnimation(Self.motion) { parkB() }
    }

    /// The compare can be turned on or off: a still on the stage, outside
    /// the Prompt Editor (which offers no comparing).
    var canToggleCompare: Bool {
        stageVisible && !stage.showsMotion && stage.a != nil
            && !promptImmersive && !isGenerating
    }

    /// B set aside, the compare off: A alone.
    private func parkB() {
        if let b = stage.b {
            parkedB = ParkedSide(image: b, fit: stage.bFit,
                                 label: stage.bLabel,
                                 surface: stage.bSurface,
                                 compared: stage.bCompared,
                                 aLabel: stage.aLabel)
        }
        stage.b = nil
        stage.bLabel = ""
        stage.mode = .a
        if stage.aCompared == nil { stage.aLabel = "" }
        compareEngaged = false
    }

    /// B lines up with A: fitted onto it, or the same size.
    private func lined(_ b: CGImage) -> Bool {
        guard let a = stage.a else { return false }
        return stage.bFit != .identity
            || (b.width == a.width && b.height == a.height)
    }

    func swapStage() {
        var v = stage
        v.swapAB()
        withAnimation(Self.motion) { stage = v }
        currentSlot = currentSlot?.other
    }

    // MARK: - Crop and trim

    /// The Crop / Trim tab: once the stage has a picture of its own (as
    /// the Adjust tab), or a finished clip.
    var showsCrop: Bool { showsAdjust }

    /// The Trim tab: a finished clip on the stage.
    var showsTrim: Bool { clipOnStage && !genMode }

    /// The Audio tab is there while the selected layer has a sound to
    /// shape: a sound, a clip with one, a timeline's mix.
    var showsAudio: Bool {
        clipOnStage && layerIsTimed && layerHasSound && !genMode
    }

    /// A finished clip is on the simple stage (not a preview).
    var clipOnStage: Bool {
        stage.video != nil && stage.clip == nil
            && stageAssetId != nil
    }

    // MARK: Keyframes (a clip)

    /// The frames a track has keys at.
    func keyFrames(_ track: KeyTrack) -> [Int] {
        switch track {
        case .adjust: clipAdjustKeys.keys.map(\.frame)
        case .place: clipCropKeys.place.keys.map(\.frame)
        case .turn: clipCropKeys.turn.keys.map(\.frame)
        case .clip: clipCropKeys.edge.keys.map(\.frame)
        // No keys yet: the layer's sound as it is, from its start.
        case .sound: layerSound.isEmpty ? [0] : layerSound.keys.map(\.frame)
        }
    }

    /// The player to the track's previous (or next) key.
    func goToKey(_ track: KeyTrack, forward: Bool) {
        let f = keyFrame
        let keys = keyFrames(track)
        let to = forward ? keys.first { $0 > f } : keys.last { $0 < f }
        guard let to else { return }
        // Keys count from the layer's start; the player and the pages
        // from the composition's.
        let start = f - (clipOnStage ? videoFrame : stagePage)
        if pagedOnStage {
            goToPage(to - start)
        } else {
            seekVideo(to: to - start)
        }
    }

    /// A key here, with the values the clip shows here -- or, on a key,
    /// none (the last one stays).
    func toggleKey(_ track: KeyTrack) {
        // None out of the layer's range: it does not show there.
        guard layerOffStage == nil else { return }
        func toggle<T>(_ k: inout Keyframes<T>) {
            let f = keyFrame
            if k.index(at: f) != nil {
                if k.keys.count > 1 { k.remove(at: f) }
            } else if let v = k.value(at: f) {
                k.set(v, at: f)
            }
        }
        switch track {
        case .adjust: toggle(&clipAdjustKeys)
        case .place: toggle(&clipCropKeys.place)
        case .turn: toggle(&clipCropKeys.turn)
        case .clip: toggle(&clipCropKeys.edge)
        case .sound:
            // Written with the Trim panel's values (its didSet).
            var k = layerSound.isEmpty ? Keyframes(start: LayerSound())
                                       : layerSound
            toggle(&k)
            layerSound = k
            return
        }
        clipTracksChanged()
    }

    /// The key the interpolation pop-up is about -- the one here, else the
    /// one before (the span the player is in) -- and how it goes on to
    /// the next; nil before the first key or off the layer.
    func keyInterp(_ track: KeyTrack) -> (frame: Int, interp: KeyInterp)? {
        guard layerOffStage == nil else { return nil }
        func of<T>(_ k: Keyframes<T>) -> (Int, KeyInterp)? {
            k.spanKey(at: keyFrame).map { (k.keys[$0].frame, k.keys[$0].interp) }
        }
        switch track {
        case .adjust: return of(clipAdjustKeys)
        case .place: return of(clipCropKeys.place)
        case .turn: return of(clipCropKeys.turn)
        case .clip: return of(clipCropKeys.edge)
        case .sound: return nil
        }
    }

    /// How that key goes on to the next: held, linear, a spline (`frame`:
    /// another key's, from the layer's start).
    func setKeyInterp(_ track: KeyTrack, _ how: KeyInterp,
                      at frame: Int? = nil) {
        guard frame != nil || layerOffStage == nil else { return }
        let f = frame ?? keyFrame
        switch track {
        case .adjust: clipAdjustKeys.setInterp(how, at: f)
        case .place: clipCropKeys.place.setInterp(how, at: f)
        case .turn: clipCropKeys.turn.setInterp(how, at: f)
        case .clip: clipCropKeys.edge.setInterp(how, at: f)
        // Linear, as the core reads a sound's keys.
        case .sound: return
        }
        clipTracksChanged()
    }

    /// The player shows another frame: the panels show its values.
    func videoFrameChanged(_ f: Int) {
        videoFrame = f
        refreshClipValues()
    }

    /// `adjustments` and `crop` as the clip has them at the frame on
    /// screen.
    private func refreshClipValues() {
        guard keyedStage else { return }
        let a = clipAdjustKeys.value(at: keyFrame) ?? ImageAdjustments()
        let c = clipCropKeys.value(at: keyFrame)
        if adjustments != a { adjustments = a }
        if crop != c { crop = c }
    }

    /// A track changed: the panels and the player follow, and it is
    /// recorded on the clip a moment later.
    func clipTracksChanged() {
        refreshClipValues()
        if clipComposed { refreshStackPlan() }
        // A still with pages keys its look as a clip does: drawn live at
        // the viewport's size while it moves.
        if pagedOnStage { recomposite(scale: lookChanged()) }
        clipKeysPersistTask?.cancel()
        clipKeysPersistTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(400))
            guard !Task.isCancelled else { return }
            self?.persistClipTracks()
        }
    }

    /// Record the clip's tracks (its "adjust" and "crop" modifiers), now.
    func persistClipTracks() {
        clipKeysPersistTask?.cancel()
        clipKeysPersistTask = nil
        guard let core, let projectId,
              let clip = pagedOnStage ? stagePicture
                  : clipOnStage ? currentClip : nil else { return }
        let rate = stageFrameRate
        let layer = activeLayer
        // Only onto the layer they were read from (persistTrim's reason).
        guard clipTracksLayer == layer else {
            loadClipTracks(clip, layer: layer)
            return
        }
        func same<T: Equatable>(_ a: Keyframes<T>, _ b: Keyframes<T>,
                                _ none: T) -> Bool {
            a == b || (a.isEmpty && b == Keyframes(start: none))
        }
        var changed = false
        // A flat clip is changed through its edited copy.
        var target: String?
        func into() -> String {
            if let target { return target }
            let t = composedTarget(clip.id)
            target = t
            return t
        }
        if !same(clip.adjustKeys(layer: layer), clipAdjustKeys,
                 ImageAdjustments()) {
            let r = core.setKeys(project: projectId, asset: into(),
                                 kind: "adjust", layer: layer,
                                 clipAdjustKeys.json(rate: rate) { $0.json })
            if !r.ok { note("error", r.message) }
            changed = true
        }
        let cc = clip.cropKeys(layer: layer)
        if cc != clipCropKeys
            && !(cc.isEmpty && clipCropKeys.isIdentity
                 && clipCropKeys.pad == ClipCrop.start.pad) {
            let r = core.setKeys(project: projectId, asset: into(),
                                 kind: "crop", layer: layer,
                                 clipCropKeys.json(rate: rate))
            if !r.ok { note("error", r.message) }
            changed = true
        }
        if changed { reloadAssets() }
    }

    /// The clip on the stage's look, for its player: less what a held
    /// Bypass leaves out.
    var stageClipLook: ClipLook? {
        // A sound has no picture to look any way.
        guard clipOnStage, !stageIsAudio else { return nil }
        var crop = clipCropKeys
        if bypassed.contains(.place) { crop.place = Keyframes(start: CropSpec()) }
        if bypassed.contains(.turn) { crop.turn = Keyframes(start: Turn()) }
        if bypassed.contains(.clip) {
            crop.edge = Keyframes(start: EdgeClip())
        }
        return ClipLook(adjust: bypassed.contains(.adjust) || mixBypassed
                                || gradeBypassed
                            ? clipAdjustKeys.mapValues(shownAdjustments)
                            : clipAdjustKeys,
                        crop: crop, rate: stageFrameRate)
    }

    /// Bypass, held (`on`) or let go: the stage shows the picture without
    /// that part of its look, or with it again.
    func setBypass(_ part: KeyTrack, _ on: Bool) {
        guard bypassed.contains(part) != on else { return }
        if on { bypassed.insert(part) } else { bypassed.remove(part) }
        // A still's adjustments are drawn into the stage's picture; its
        // crop and a clip's look follow on their own.
        if part == .adjust && !keyedStage { redrawAdjusted() }
        else if clipComposed { refreshStackPlan() }
        else if stageComposed { recomposite() }
    }

    /// The Color panel's Bypass, held or let go: the stage shows the
    /// selected layer without its color mixer, or with it again.
    func setMixBypass(_ on: Bool) {
        guard mixBypassed != on else { return }
        mixBypassed = on
        if !keyedStage { redrawAdjusted() }
        else if clipComposed { refreshStackPlan() }
        else if stageComposed { recomposite() }
    }

    /// The Grade panel's Bypass, held or let go: the stage shows the
    /// selected layer without its color grade, or with it again.
    func setGradeBypass(_ on: Bool) {
        guard gradeBypassed != on else { return }
        gradeBypassed = on
        if !keyedStage { redrawAdjusted() }
        else if clipComposed { refreshStackPlan() }
        else if stageComposed { recomposite() }
    }

    /// The mixer changes something to leave out.
    var canBypassMix: Bool {
        guard layerOffStage == nil else { return false }
        return keyedStage
            ? clipAdjustKeys.keys.contains { !$0.value.mix.isIdentity }
            : !adjustments.mix.isIdentity
    }

    /// Adjustments as the stage shows them: less what a held Bypass leaves
    /// out -- the Adjust panel's sliders (its Bypass), the mixer (the Color
    /// panel's), the grade (the Grade panel's).
    func shownAdjustments(_ a: ImageAdjustments) -> ImageAdjustments {
        var o = a
        if bypassed.contains(.adjust) {
            o = ImageAdjustments()
            o.mix = a.mix
            o.grade = a.grade
        }
        if mixBypassed { o.mix = ColorMix() }
        if gradeBypassed { o.grade = ColorGrade() }
        return o
    }

    /// The colour the stage would show at `p` (markup's canvas pixels)
    /// without the selected layer's colour mixer -- what the Color
    /// panel's target tool reads, so a hue it moved is found at its own
    /// points again: drawn for the press -- a still small (2048 pixels a
    /// side at most), a clip's frame. nil where it cannot be drawn.
    func unmixedColor(at p: CGPoint) async -> RGBA? {
        if markupOnClip { return await unmixedClipSample(at: p) }
        var look = shownAdjustments(adjustments)
        // The grade comes after the mixer: left out with it.
        look.mix = ColorMix()
        look.grade = ColorGrade()
        guard let drawn = await drawnStill(look) else { return nil }
        return CompareCanvas.shown(in: editorWindow)?
            .sampleColor(atCanvas: p, from: drawn)
    }

    /// The still on the stage drawn once more, small (2048 pixels a side
    /// at most), the selected layer's look `look`: a stack by the core, a
    /// picture alone by the app's own chain -- as the stage draws each.
    /// nil where it cannot be drawn.
    func drawnStill(_ look: ImageAdjustments) async -> CGImage? {
        guard let core, let shown = stage.a else { return nil }
        let scale = min(1, 2048 / Double(max(1, max(shown.width,
                                                    shown.height))))
        var drawn: CGImage?
        if stageComposed && !adjustsBase {
            guard let projectId, let pic = stagePicture else { return nil }
            let l = (layer: activeLayer, adjust: look, crop: shownCrop)
            let id = pic.id, hidden = markupHiddenIds
            let page = pic.isPaged ? stagePage : 0
            drawn = await Task.detached { () -> CGImage? in
                guard let s = core.flattenSurface(
                          project: projectId, asset: id, look: l,
                          hidden: hidden, page: page, scale: scale)
                else { return nil }
                return GPUPicture.cgImage(
                    over: s, colorSpace: CGColorSpace(name: CGColorSpace.sRGB)!)
            }.value
        } else {
            guard let original = adjustsBase ? stageBaseOriginal
                    : stageOriginal else { return nil }
            let chain = core.adjustmentChain(look)
            let level = scale < 1
                ? min(5, max(0, Int(floor(log2(1 / scale))))) : 0
            let kept = level > 0 ? keptLevel(level, of: original) : nil
            drawn = await Task.detached { () -> CGImage? in
                let source = kept ?? (level > 0
                    ? ImageAdjustments.level(level, of: original) : nil)
                    ?? original
                return chain.isEmpty ? source
                    : ImageAdjustments.render(chain, to: source)?.image
            }.value
        }
        return drawn
    }

    /// There is something of `part` to leave out.
    func canBypass(_ part: KeyTrack) -> Bool {
        // The layer not on the stage: nothing of it to see without.
        guard layerOffStage == nil else { return false }
        switch part {
        case .adjust:
            // The Adjust panel's own: the mixer is the Color panel's.
            return keyedStage
                ? clipAdjustKeys.keys.contains { !$0.value.toneIsIdentity }
                : !adjustments.toneIsIdentity
        case .place:
            if keyedStage { return !clipCropKeys.place.isIdentity }
            return crop.offsetX != 0 || crop.offsetY != 0
                || crop.scaleX != 1 || crop.scaleY != 1
        case .turn:
            return keyedStage ? !clipCropKeys.turn.isIdentity
                : crop.rotate != 0
        case .clip:
            return keyedStage ? !clipCropKeys.edge.isIdentity
                : crop.isClipped
        // Nothing to hear without: the sound has no Bypass.
        case .sound: return false
        }
    }

    /// The crop as the stage shows it: less what a held Bypass leaves out.
    private var shownCrop: CropSpec {
        var c = crop
        if bypassed.contains(.place) {
            c.offsetX = 0
            c.offsetY = 0
            c.scaleX = 1
            c.scaleY = 1
        }
        if bypassed.contains(.turn) { c.rotate = 0 }
        if bypassed.contains(.clip) { c.clip = [0, 0, 0, 0] }
        return c
    }

    /// One adjustment, from the panel: on a still, its value; on a clip,
    /// the value at the frame on screen (Keyframes.edit).
    func setAdjustment(_ key: ImageAdjustments.Key, _ v: Double) {
        guard keyedStage else {
            adjustments[key] = v
            return
        }
        // Keys only where the layer shows.
        guard layerOffStage == nil else { return }
        clipAdjustKeys.edit(at: keyFrame) { $0[key] = v }
        clipTracksChanged()
    }

    /// `img` -- a picture, `spec` its crop -- on its canvas; `img` itself
    /// for no crop (or one that cannot be drawn).
    func cropped(_ img: CGImage, _ spec: CropSpec?) -> CGImage {
        guard let spec, !spec.isIdentity, let core,
              let p = core.cropPlacement(spec, width: img.width,
                                         height: img.height)
        else { return img }
        return p.render(img) ?? img
    }

    /// The picture the Crop panel works on, as read: its pixels are the
    /// content's.
    private var cropSubject: CGImage? {
        clipOnStage ? stage.a : adjustsBase ? stageBaseOriginal : stageOriginal
    }

    /// The size of what the selected layer's crop places: its picture or
    /// clip (a markup layer's, the stack's own frame); the bottom one's,
    /// the picture or clip on the stage.
    private var cropContent: (Int, Int)? {
        if let stack = stageStack, isPlacedLayer(activeLayer),
           let l = stack.layerStack.first(where: { $0.id == activeLayer }) {
            if let s = l.source, let a = asset(id: s),
               let f = a.info?.frame, f.w > 0, f.h > 0 {
                return (f.w, f.h)
            }
            let o = ownFrame(of: stack)
            return (o.width, o.height)
        }
        if clipComposed, let f = currentClip?.info?.frame, f.w > 0 {
            return (f.w, f.h)
        }
        return cropSubject.map { ($0.width, $0.height) }
    }

    /// The canvas a crop places its content on, in pixels: its own, or --
    /// an upper layer's -- the stack's own frame (core compose_images).
    func cropCanvas(_ c: CropSpec) -> CGSize {
        if c.canvasWidth == 0, isPlacedLayer(activeLayer),
           let s = stageStack {
            let o = ownFrame(of: s)
            return CGSize(width: o.width, height: o.height)
        }
        return c.canvasSize
    }

    /// The stage shows the picture the Crop panel works on (and no
    /// generation's preview): what the guides go over.
    var stageCropSubjectShown: Bool {
        !isGenerating && !stage.showsMotion
            && (adjustsBase || (stageOriginal != nil && currentSlot == .a))
    }

    /// What the stage's canvas lays out for the crop: where the core puts
    /// the picture on its canvas. None with no crop to show -- and while a
    /// generation's preview has the stage.
    var stageCropPlacement: CropPlacement? {
        // A stack's crops are drawn into its composite.
        guard stageCropSubjectShown, !stageComposed,
              crop != CropSpec(),
              let a = stage.a, let core else { return nil }
        var spec = shownCrop
        if spec.contentWidth == 0 {
            spec.contentWidth = a.width
            spec.contentHeight = a.height
        }
        return core.cropPlacement(spec, width: a.width, height: a.height)
    }

    /// The crop's placement (offsets and scales) changes from the panel
    /// and the stage go through here: the first change takes the
    /// picture's size as the content's. On a clip, the placement track's
    /// value at the frame on screen (Keyframes.edit).
    private func changeCrop(_ change: (inout CropSpec) -> Void) {
        let content = cropContent
        func apply(_ c: inout CropSpec) {
            if c.contentWidth == 0, let (w, h) = content {
                c.contentWidth = w
                c.contentHeight = h
            }
            change(&c)
            c.scaleX = CropSpec.held(c.scaleX)
            c.scaleY = CropSpec.held(c.scaleY)
        }
        if keyedStage {
            guard layerOffStage == nil else { return }
            clipCropKeys.place.edit(at: keyFrame, apply)
            clipTracksChanged()
            return
        }
        var c = crop
        apply(&c)
        crop = c
    }

    /// The placement's text boxes: one value, relative to the frame. A
    /// zoom with X and Y locked takes the other along, their ratio kept.
    func setCropPlacement(_ field: CropField, _ v: Double) {
        changeCrop { c in
            switch field {
            case .offsetX: c.offsetX = v
            case .offsetY: c.offsetY = v
            // Locked, the other keeps its ratio to it -- by size: a flip
            // typed (its sign) flips that axis alone.
            case .scaleX:
                if cropZoomLocked, c.scaleX != 0 {
                    c.scaleY *= abs(v / c.scaleX)
                }
                c.scaleX = v
            case .scaleY:
                if cropZoomLocked, c.scaleY != 0 {
                    c.scaleX *= abs(v / c.scaleY)
                }
                c.scaleY = v
            }
        }
    }

    /// A jog on the Crop card: an offset moved by `d` frame widths (or
    /// heights); a zoom by a factor of e^`d` -- both, locked.
    func nudgeCropPlacement(_ field: CropField, by d: Double) {
        changeCrop { c in
            switch field {
            case .offsetX: c.offsetX = min(10, max(-10, c.offsetX + d))
            case .offsetY: c.offsetY = min(10, max(-10, c.offsetY + d))
            case .scaleX, .scaleY:
                let k = exp(d)
                if cropZoomLocked || field == .scaleX { c.scaleX *= k }
                if cropZoomLocked || field == .scaleY { c.scaleY *= k }
            }
        }
    }

    /// The rotation: a still's; on a clip, the turn track's value at the
    /// frame on screen.
    func setCropRotate(_ degrees: Double) {
        if keyedStage {
            guard layerOffStage == nil else { return }
            clipCropKeys.turn.edit(at: keyFrame) { $0.degrees = degrees }
            clipTracksChanged()
            return
        }
        changeCrop { $0.rotate = degrees }
    }

    /// One clipped edge, from its box: a still's; on a clip, the clip
    /// track's value at the frame on screen. More than leaves a pixel of
    /// the picture that way is held there: only less goes past it.
    func setCropClip(_ edge: CropEdge, _ v: Double) {
        changeClip { c, w, h in
            let most = edge.most(c, width: w, height: h)
            let now = c[edge.rawValue]
            let want = min(1, max(0, v))
            // Already past the most (a smaller picture now): only less.
            c[edge.rawValue] = want <= most ? want
                : max(most, min(now, want))
        }
    }

    /// A jog on a clipped edge: by `d` of the picture's height or width.
    func nudgeCropClip(_ edge: CropEdge, by d: Double) {
        let now = shownClip[edge.rawValue]
        setCropClip(edge, now + d)
    }

    /// The edges clipped as the panel shows them.
    var shownClip: [Double] { crop.clip }

    /// A clip change on a still's crop, or on the clip track's key at the
    /// frame on screen; `change` gets the edges and the picture's size.
    private func changeClip(_ change: (inout [Double], Int, Int) -> Void) {
        let (w, h) = cropContent ?? (crop.contentWidth, crop.contentHeight)
        if keyedStage {
            guard layerOffStage == nil else { return }
            clipCropKeys.edge.edit(at: keyFrame) { change(&$0.edges, w, h) }
            clipTracksChanged()
            return
        }
        changeCrop { change(&$0.clip, w, h) }
    }

    /// The clip's reset: no edge clipped -- a clip's whole clip track,
    /// back to one key at its first frame.
    func resetCropClip() {
        if keyedStage {
            clipCropKeys.edge = Keyframes(start: EdgeClip())
            clipTracksChanged()
            return
        }
        changeCrop { $0.clip = [0, 0, 0, 0] }
    }

    var cropClipIsReset: Bool {
        if keyedStage {
            return clipCropKeys.edge == Keyframes(start: EdgeClip())
                || clipCropKeys.edge.isIdentity
                    && clipCropKeys.edge.keys.count == 1
        }
        return !crop.isClipped
    }

    /// The background, where the picture does not reach: a still's; a
    /// clip's, one colour for the whole clip.
    func setCropPad(_ color: CGColor) {
        let srgb = color.converted(
            to: CGColorSpace(name: CGColorSpace.sRGB)!,
            intent: .defaultIntent, options: nil) ?? color
        let c = srgb.components ?? [0, 0, 0, 1]
        let rgba = (c.count >= 4 ? Array(c.prefix(4))
            : [c[0], c[0], c[0], c.last ?? 1]).map { Double($0) }
        if keyedStage {
            clipCropKeys.pad = rgba
            clipTracksChanged()
            return
        }
        changeCrop { $0.pad = rgba }
    }

    /// The placement's reset: offsets 0, scales 1 -- a clip's whole
    /// placement track, back to one key at its first frame.
    func resetCropPlacement() {
        if keyedStage {
            clipCropKeys.place = Keyframes(start: CropSpec())
            clipTracksChanged()
            return
        }
        changeCrop { c in
            c.offsetX = 0
            c.offsetY = 0
            c.scaleX = 1
            c.scaleY = 1
        }
    }

    /// The rotation's reset: 0 -- a clip's whole turn track, back to one
    /// key at its first frame.
    func resetCropRotate() {
        if keyedStage {
            clipCropKeys.turn = Keyframes(start: Turn())
            clipTracksChanged()
            return
        }
        changeCrop { $0.rotate = 0 }
    }

    /// The placement is as the picture is (offsets 0, scales 1): on a
    /// clip, its whole track.
    var cropPlacementIsReset: Bool {
        if keyedStage {
            return clipCropKeys.place == Keyframes(start: CropSpec())
                || clipCropKeys.place.isIdentity
                    && clipCropKeys.place.keys.count == 1
        }
        return crop.offsetX == 0 && crop.offsetY == 0 && crop.scaleX == 1
            && crop.scaleY == 1
    }

    var cropRotateIsReset: Bool {
        if keyedStage {
            return clipCropKeys.turn == Keyframes(start: Turn())
        }
        return crop.rotate == 0
    }

    /// Reset: a still's crop; a clip's crop tracks, back to one key each.
    func resetCrop() {
        if keyedStage {
            clipCropKeys = ClipCrop.start
            clipTracksChanged()
            return
        }
        crop = CropSpec()
    }

    /// A picture to edit keeps its crop by file (Start sends it); the crop
    /// is recorded on the asset a moment after the last change.
    private func cropChanged() {
        if adjustsBase, let url = stageBaseURL {
            baseCrops[Self.fileKey(url)] = crop
        }
        if stageComposed && !adjustsBase { recomposite(scale: lookChanged()) }
        cropPersistTask?.cancel()
        cropPersistTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(400))
            guard !Task.isCancelled else { return }
            self?.persistCrop()
        }
    }

    /// Record the crop on the picture (its modifier), now.
    func persistCrop() {
        cropPersistTask?.cancel()
        cropPersistTask = nil
        // A still with pages keys its crop (persistClipTracks).
        if pagedOnStage && !adjustsBase { return }
        let layer = adjustsBase ? "" : activeLayer
        guard let core, let projectId, let shown = adjustedAssetId,
              asset(id: shown)?.crop(layer: layer)
                != crop
        else { return }
        let id = writeTarget(shown)
        let r = core.setCrop(project: projectId, asset: id, layer: layer, crop)
        if !r.ok { note("error", r.message) }
        if adjustsBase { refreshStagedThumb() }
    }

    /// The clip on the stage's frame rate, exactly: a composition's own
    /// timeline's.
    var stageFrameRate: FrameRate {
        // A still's pages: one a "second" (its keys count pages).
        if pagedOnStage && !clipOnStage { return FrameRate(num: 1, den: 1) }
        // A sound is marked in milliseconds.
        if stageIsAudio { return .milliseconds }
        if let r = currentClip?.compositionRate { return r }
        return currentClip?.info?.frameRate ?? .fallback
    }

    /// What the marks count in: the selected layer's source's own frames
    /// (a sound's milliseconds; a clip's own rate).
    var trimRate: FrameRate {
        guard let c = currentClip, c.isComposition else {
            return stageFrameRate
        }
        if let r = c.time(of: activeLayer).rate { return r }
        // A composition of sound marks everything in milliseconds -- a
        // clip there is its sound.
        if c.kind == "audio" { return .milliseconds }
        guard let src = c.layers?.first(where: { $0.id == activeLayer })
                .flatMap({ source(of: $0) }) else { return stageFrameRate }
        if src.kind == "audio" { return .milliseconds }
        if let r = src.compositionRate { return r }
        return src.info?.frameRate ?? stageFrameRate
    }

    /// The selected layer's time into the panel: its marks and start, its
    /// speed and sound.
    func loadTrim(_ clip: AssetDTO) {
        let layer = activeLayer
        trimLayer = layer
        let v = trimValues(of: clip, layer: layer)
        trim = v.marks
        trimOffset = v.offset
        layerSpeed = v.speed
        layerSound = v.sound
        pitchFollowsSpeed = v.followsSpeed
        layerRoom = v.room
        layerField = v.field
        trimLoaded = v
    }

    /// A layer's time, speed and sound as the Trim panel holds them.
    private func trimValues(of clip: AssetDTO, layer: String) -> TrimValues {
        var v = TrimValues()
        guard clip.isComposition else { return v }
        let t = clip.time(of: layer)
        v.marks = t.marks
        v.offset = t.offset
        let speed = clip.speedKeys(layer: layer)
        if !speed.isEmpty { v.speed = speed }
        let sound = clip.soundKeys(layer: layer)
        if !sound.isEmpty { v.sound = sound }
        v.followsSpeed = clip.pitchFollowsSpeed(layer: layer)
        v.room = clip.reverbRoom(layer: layer)
        v.field = clip.soundField(layer: layer)
        return v
    }

    /// What the Trim panel holds now.
    private var trimShown: TrimValues {
        TrimValues(marks: trim, offset: trimOffset, speed: layerSpeed,
                   sound: layerSound, followsSpeed: pitchFollowsSpeed,
                   room: layerRoom, field: layerField)
    }

    /// The Trim panel follows the selected layer as the core has it now
    /// -- one the core moved itself (a blank given a markup starts where
    /// the player is) -- unless something is being changed in the panel,
    /// which its write then carries.
    func refreshTrim() {
        guard clipOnStage, let clip = currentClip,
              trimLayer == activeLayer, trimShown == trimLoaded,
              trimValues(of: clip, layer: activeLayer) != trimLoaded
        else { return }
        loadTrim(clip)
    }

    /// A sound plays on the stage (no picture to adjust or crop).
    var stageIsAudio: Bool { currentClip?.kind == "audio" }

    /// The clip on the stage, as an asset.
    var currentClip: AssetDTO? {
        guard stage.video != nil, let id = stageAssetId else { return nil }
        return asset(id: id)
    }

    /// Set the mark-in (or the mark-out) where the player is -- held to
    /// the clip's frames. A mark past the other one clears that one.
    func setMark(in isIn: Bool) {
        // The player outside the clip: no frame of it to mark.
        guard layerOffStage == nil else { return }
        var at = sourceFrameAtPlayhead
        if let len = sourceLength { at = min(at, max(0, len - 1)) }
        var t = trim
        if isIn {
            t.markIn = at
            if let o = t.markOut, o < at { t.markOut = nil }
        } else {
            t.markOut = at
            if let i = t.markIn, i > at { t.markIn = nil }
        }
        trim = t
        holdPlayer(onSource: at)
    }

    /// A mark just set: the player put ON it -- the mark-in where the
    /// kept clip now begins (0:00 on a layer that starts the timeline),
    /// the mark-out where it ends -- so play goes on from that point of
    /// the source. The marks move the clip on the timeline, and the
    /// player kept its timeline time: after a mark-in it stood that much
    /// further into the source, and played from there. Kept at once (the
    /// player plays what is kept), the player put there once the stack's
    /// new plan lands -- a player made again for it resumes at its old
    /// time.
    private func holdPlayer(onSource n: Int) {
        trimSeekSource = n
        persistTrim()
        if !stackPlanning { placeOnTrimSource() }
    }

    private func placeOnTrimSource() {
        guard let n = trimSeekSource else { return }
        trimSeekSource = nil
        let last = stageClipLength.map { $0 - 1 }
        let at = timelineFrame(ofSource: n)
        sendVideo(.place(max(0, min(at, last ?? at))))
    }

    /// The selected layer starts where the player is.
    func setStartAtPlayhead() {
        trimOffset = videoFrame
    }

    /// Its start typed as a time on the COMPOSITION's timeline -- a
    /// timecode ("00:00:01:12", as the field shows it), a frame ("#36"),
    /// or seconds ("1:23.456", "83.456"): false when it cannot be read.
    @discardableResult
    func setStart(typed text: String) -> Bool {
        guard let n = stageFrameRate.parseFrame(text) else { return false }
        trimOffset = n
        return true
    }

    func sendVideo(_ kind: VideoCommand.Kind) {
        // A voice-over's take under way: the player held as it plays --
        // no seek, step, scrub or rate of anyone's but the take's own.
        if voiceOverRecording, case .cued = kind {} else if voiceOverRecording {
            return
        }
        videoCommandSerial += 1
        videoCommand = VideoCommand(kind: kind, token: videoCommandSerial)
    }

    /// A clip put on the stage: the last command was the one shown
    /// before's. A player is made for the new clip, and a player made
    /// takes the command it is handed -- a play pressed on an earlier
    /// clip, or a scrub let go playing, started every generated clip as
    /// it landed whatever Settings › General › Generations said (and a
    /// step or seek put it at another's frame). What is asked from here
    /// on -- an opened project's playhead -- is the new clip's.
    private func forgetVideoCommand() {
        videoCommand = nil
    }

    /// The clip (timeline, sound) on the stage at its first frame or its
    /// last: the editor's small stage's |< and >|.
    func seekStage(end: Bool) {
        seekVideo(to: end ? max(0, (stageClipLength ?? 1) - 1) : 0)
    }

    /// The stage transport's |< and >| (StageTransport): the previous or
    /// next EVENT of the composition worked on, as the timeline's go --
    /// a key, where a layer begins or ends -- else the clip's start or
    /// its last frame.
    func stageEvent(next: Bool) {
        if timelineAsset != nil {
            timelineEvent(next: next)
        } else {
            seekStage(end: next)
        }
    }

    /// The small stage has its own transport under it: something that
    /// plays, or a still's pages to turn.
    var stageHasTransport: Bool {
        clipOnStage || (pagedOnStage && stagePages > 1)
    }

    /// The selected layer's clip at its first frame on the timeline, or
    /// its last (the Trim panel's |< and >|): where it lies, its marks
    /// and speed taken -- a picture's span too, the way back onto a layer
    /// the playhead has left; a clip alone, its own first and last.
    func seekClipEdge(end: Bool) {
        if let c = currentClip, c.isComposition, let k = layerClock {
            let r = stageFrameRate
            let first = max(0, Int((k.start * r.fps - 1e-6).rounded(.up)))
            // A picture running on to the timeline's end: its end.
            let last = k.end.isFinite
                ? max(first, Int((k.end * r.fps - 1e-6).rounded(.up)) - 1)
                : max(first, (stageClipLength ?? 1) - 1)
            seekVideo(to: end ? last : first)
        } else {
            seekVideo(to: end ? max(0, (stageClipLength ?? 1) - 1) : 0)
        }
    }

    /// ← and → step what plays on the stage -- a clip, a timeline, a
    /// sound (⇧ ten steps; ⌥ a sound's millisecond) -- its sound heard at
    /// each; ⌘← and ⌘→ go to its previous or next EVENT, as the
    /// transport's |< and >| do (the timeline's, open); Home and End to
    /// its start and its last frame. A still's pages step too -- on the
    /// timeline open, or as its page row under the stage steps them
    /// (stagePagesShown). Handled -- true -- or left to go on (text, a list,
    /// a control, another window keep their keys). Valtz's own, not the
    /// player's: AVKit's took them only while its view had the keyboard,
    /// which a click on the transport gives the window.
    func trimKey(_ e: NSEvent) -> Bool {
        // The timeline steps too: a clip's frames, a still's pages.
        let timeline = timelineOpen && (clipOnStage || pagedOnStage)
        // A still's pages, the timeline not shown: as its page row
        // (stagePagesShown) steps them.
        let pages = stagePagesShown
        guard clipOnStage || timeline || pages, let w = e.window,
              !(w is NSPanel), editorWindow == nil || w === editorWindow
        else { return false }
        let fr = w.firstResponder
        if fr is NSText || fr is NSTableView || fr is NSOutlineView
            || fr is NSCollectionView || fr is NSControl { return false }
        let mods = e.modifierFlags.intersection(.deviceIndependentFlagsMask)
            .subtracting([.numericPad, .function, .capsLock])
        if pages {
            // ← → a page, ⌘← ⌘→ / Home End the first and the last.
            let k = e.keyCode
            guard [115, 119, 123, 124].contains(k),
                  mods.isEmpty || (mods == .command && k != 115 && k != 119)
            else { return false }
            switch (k, mods) {
            case (115, _), (123, .command): goToPage(0)
            case (119, _), (124, .command): goToPage(stagePages - 1)
            default: goToPage(stagePage + (k == 123 ? -1 : 1))
            }
            return true
        }
        // A voice-over's take under way: the player held, its keys taken
        // and let go.
        if voiceOverRecording && [115, 119, 123, 124].contains(e.keyCode) {
            return true
        }
        // Home, End.
        if e.keyCode == 115 || e.keyCode == 119 {
            guard clipOnStage, mods.isEmpty else { return false }
            seekStage(end: e.keyCode == 119)
            return true
        }
        guard e.keyCode == 123 || e.keyCode == 124 else { return false }
        if mods == .command {
            if timeline {
                timelineEvent(next: e.keyCode == 124)
            } else {
                stageEvent(next: e.keyCode == 124)
            }
            return true
        }
        guard mods.subtracting([.shift, .option]).isEmpty else {
            return false
        }
        let n = mods.contains(.shift) ? 10 : 1
        timelineStep(e.keyCode == 123 ? -n : n)
        return true
    }

    /// SPACE plays or pauses what plays on the stage -- a clip, a
    /// timeline, a sound -- as in any player: from the start again when
    /// it stands at the end. Wherever the keyboard is in the window but
    /// text (the prompt's space is a space), a list or a control (a
    /// focused button's space presses it); held, once. Before the
    /// player's own (AVKit takes Space when it has the keyboard), so the
    /// two never both toggle.
    func playerKey(_ e: NSEvent) -> Bool {
        guard e.keyCode == 49, clipOnStage, fleetServing == nil,
              let w = e.window, !(w is NSPanel),
              editorWindow == nil || w === editorWindow else { return false }
        let mods = e.modifierFlags.intersection(.deviceIndependentFlagsMask)
            .subtracting([.numericPad, .function, .capsLock])
        guard mods.isEmpty else { return false }
        let fr = w.firstResponder
        if fr is NSText || fr is NSTableView || fr is NSOutlineView
            || fr is NSCollectionView || fr is NSControl { return false }
        // A voice-over's take under way: the player plays on as it is.
        if !e.isARepeat && !voiceOverRecording {
            playVideo(rate: videoRate == 0 ? 1 : 0)
        }
        return true
    }

    /// Show frame `n` of the clip on the stage, exactly (paused): one it
    /// has.
    func seekVideo(to n: Int) {
        noteNavigation()
        let last = stageClipLength.map { $0 - 1 }
        sendVideo(.seek(max(0, min(n, last ?? n))))
    }

    /// The scrubber let go at frame `n`: there, playing on at `resume`
    /// (the rate it had when pressed; 0, paused).
    func scrubbed(to n: Int, resume: Float) {
        noteNavigation()
        let last = stageClipLength.map { $0 - 1 }
        sendVideo(.scrubbed(max(0, min(n, last ?? n)), resume: resume))
    }

    /// The frames the clip on the stage runs: its timeline's (Information
    /// › Canvas › Length), else its own. (Its own alone held the player
    /// off the frames a longer timeline adds.)
    var stageClipLength: Int? {
        guard let c = currentClip else { return nil }
        // A composition's: its timeline's, in its frames.
        if c.isComposition, let n = c.length { return c.timeline ?? n }
        // A sound's, in milliseconds: the units its marks count in.
        if stageIsAudio {
            return c.info?.seconds.flatMap {
                let n = ($0 * stageFrameRate.fps).rounded()
                return n.isFinite && abs(n) < 1e15 ? Int(n) : nil
            }
        }
        return c.timeline ?? c.info?.frames
    }

    /// The selected layer's source's length, in what its marks count.
    var sourceLength: Int? {
        guard let c = currentClip else { return nil }
        guard c.isComposition,
              let src = c.layers?.first(where: { $0.id == activeLayer })
                  .flatMap({ source(of: $0) }) else { return stageClipLength }
        if let n = src.length, src.isComposition { return n }
        // A clip's, counted over its picture.
        guard let secs = runSeconds(of: src, asSound: stageIsAudio)
        else { return nil }
        let n = (secs * trimRate.fps).rounded()
        return n.isFinite && abs(n) < 1e15 ? Int(n) : nil
    }

    /// The Trim panel's transport: play at 1× forward or backward, pause,
    /// step a frame, and fast-forward / fast-rewind -- 2×, then 4× and 8×
    /// on each press.
    func playVideo(rate: Float) {
        sendVideo(.play(rate))
    }

    /// A frame on or back; a sound steps 10 ms, and 1 ms with ⌥ held --
    /// its marks are milliseconds.
    func stepVideo(_ frames: Int) {
        guard stageIsAudio else {
            sendVideo(.step(frames))
            return
        }
        let fine = NSEvent.modifierFlags.contains(.option)
        sendVideo(.step(frames * (fine ? 1 : 10)))
    }

    /// A mark typed as a time ("1:23.456", "83.456", "00:01:23.456"):
    /// set where it says -- a sound's marks are milliseconds. False when
    /// it cannot be read.
    @discardableResult
    func setMark(in isIn: Bool, typed text: String) -> Bool {
        guard let seconds = FrameRate.parseTime(text) else { return false }
        var n = trimRate.frame(at: seconds)
        if let len = sourceLength { n = min(n, max(0, len - 1)) }
        var t = trim
        if isIn {
            t.markIn = n
            if let o = t.markOut, o < n { t.markOut = nil }
        } else {
            t.markOut = n
            if let i = t.markIn, i > n { t.markIn = nil }
        }
        trim = t
        holdPlayer(onSource: n)
        return true
    }

    func fastForward() {
        playVideo(rate: videoRate >= 2 ? min(videoRate * 2, 8) : 2)
    }

    /// The transport's mute button: the stage's player silent, or heard
    /// again -- as it plays, whatever the layers' own volumes say.
    func toggleMute() {
        sendVideo(.mute(!videoMuted))
    }

    func fastRewind() {
        playVideo(rate: videoRate <= -2 ? max(videoRate * 2, -8) : -2)
    }

    func resetTrim() {
        trim = TrimSpec()
        trimOffset = 0
    }

    /// The frames the marks keep, when either is set.
    /// Unknown without a mark-out while the source's length is (the
    /// stage between two clips): it counted from Int.max, which a
    /// mark-in at 0 took past the end -- a trap, Valtz 40.
    var trimmedFrames: Int? {
        guard !trim.isIdentity else { return nil }
        let first = max(0, trim.markIn ?? 0)
        let length = sourceLength
        let last: Int
        switch (trim.markOut, length) {
        case let (o?, n?): last = min(o, n - 1)
        case let (o?, nil): last = o
        case let (nil, n?): last = n - 1
        case (nil, nil): return nil
        }
        guard last >= first else { return nil }
        let (n, over) = (last - first).addingReportingOverflow(1)
        return over ? nil : n
    }

    /// "48 frames · 2.0 s"; a sound's "12.345 s".
    func trimLengthText(_ n: Int) -> String {
        let r = trimRate
        let secs = String(format: r.isMilliseconds ? "%.3f" : "%.1f",
                          Double(n) / r.fps) + " s"
        if r.isMilliseconds { return secs }
        let frames = String(n)
        return String(localized: "\(frames) frames · \(secs)")
    }

    private func scheduleTrimPersist() {
        trimPersistTask?.cancel()
        trimPersistTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(300))
            guard !Task.isCancelled else { return }
            self?.persistTrim()
        }
    }

    /// Record the selected layer's time -- its marks and its start -- on
    /// the composition on the stage (a flat clip or sound there is first
    /// wrapped in its edited copy), now.
    func persistTrim() {
        trimPersistTask?.cancel()
        trimPersistTask = nil
        guard let core, let projectId, let clip = currentClip else { return }
        let layer = activeLayer
        // Only onto the layer they were read from: the selection on a
        // layer the stage's stack did not list yet reads layer 0's (the
        // stack's fallback), and a markup stretched on a timeline took the
        // clip's start -- 0 -- while the clip took the markup's.
        guard trimLayer == layer else {
            loadTrim(clip)
            return
        }
        // Only what has changed in the panel since it was loaded: what it
        // left alone is the layer as it WAS, and the core may have moved
        // it since -- a blank given a markup starts where the player is,
        // and its start, read as the blank's 0, went back over the
        // markup's at the next stretch or selection.
        let now = trimShown, base = trimLoaded
        let marksChanged = now.marks != base.marks
        let offsetChanged = now.offset != base.offset
        let speedChanged = now.speed != base.speed
        let soundChanged = now.sound != base.sound
            || now.followsSpeed != base.followsSpeed
            || now.room != base.room
            || now.field != base.field
        guard marksChanged || offsetChanged || speedChanged || soundChanged
        else {
            refreshTrim()
            return
        }
        let was = clip.isComposition ? clip.time(of: layer) : LayerTimeDTO()
        let id = composedTarget(clip.id)
        if (marksChanged && was.marks != trim)
            || (offsetChanged && was.offset != trimOffset) {
            let rate = trimRate
            var t = was
            if marksChanged {
                t.in = trim.markIn ?? -1
                t.out = trim.markOut ?? -1
                t.rateNum = trim.isIdentity ? 0 : rate.num
                t.rateDen = trim.isIdentity ? 1 : rate.den
            }
            if offsetChanged { t.offset = trimOffset }
            let r = core.setLayerTime(project: projectId, asset: id,
                                      layer: layer, t.json)
            if !r.ok { flash(r.message, level: .error) }
        }
        // Keyed in the composition's frames, from the layer's start.
        let rate = stageFrameRate
        if speedChanged {
            let keys = layerSpeed.json(rate: rate) { ["rate": $0.rate] }
            let r = core.layerOp(project: projectId, asset: id, "speed",
                                 layer: layer, extra: ["keys": keys])
            if !r.ok { flash(r.message, level: .error) }
        }
        if soundChanged {
            stackPosterAgain = true
            let keys = layerSound.json(rate: rate) { $0.json }
            let r = core.layerOp(project: projectId, asset: id, "sound",
                                 layer: layer,
                                 extra: ["keys": keys,
                                         "follow_speed": pitchFollowsSpeed,
                                         "reverb_pre_delay": layerRoom.preDelay,
                                         "reverb_size": layerRoom.size,
                                         "bass_mono": layerField.bassMono,
                                         "crossfeed": layerField.crossfeed])
            if !r.ok { flash(r.message, level: .error) }
        }
        // Written: the next write starts from here (one refused, the
        // panel goes back to the layer at its next refresh).
        trimLoaded = now
        reloadAssets()
        refreshStackPlan()
    }

    // MARK: - Adjustments

    /// There is a picture on the stage to adjust: a finished result, or
    /// the picture about to be edited.
    var canAdjust: Bool {
        (stageOriginal != nil || adjustsBase || clipOnStage) && !isGenerating
    }

    /// The Adjust panel works on the picture to edit, before the model
    /// sees it (rather than on a result).
    var adjustsBase: Bool { stageBaseURL != nil && stageBaseOriginal != nil }

    /// The Adjust tab is there once the stage has a picture of its own:
    /// a result, or the picture to edit -- and stays (locked) while a
    /// generation that came from one runs.
    var showsAdjust: Bool {
        // Gen: the generation card alone.
        !genMode && (stageOriginal != nil || adjustsBase
            || (clipOnStage && !stageIsAudio)
            || (isGenerating && watchedTask?.base != nil))
    }

    /// What the stage shows can be dragged out: a finished result on
    /// file, or the picture dropped there to edit.
    var canDragStage: Bool {
        stageVisible && !isGenerating
            && (canExportStage || stageBaseURL != nil)
            // The whole picture: with a layer hidden, there is none.
            && !(stageLayered && stageHasHiddenLayer)
    }

    /// The file a drag from the stage carries: the result (adjusted, a
    /// PNG of what is shown; a stack flattened), else the picture dropped
    /// there.
    func stageDragFile() -> URL? {
        let url = stageComposed && !adjustsBase ? flattenedFile()
            : shownFile() ?? stageBaseURL
        lastStageDrag = url?.standardizedFileURL
        return url
    }

    /// The file a drag from the stage carried last: dropped in the prompt
    /// -- on its text or its row -- the stage is CAPTURED instead
    /// (addStageToPrompt), its edits and what it shows an asset the
    /// generation records, never a loose copy of its pixels.
    func isStageDrag(_ url: URL) -> Bool {
        lastStageDrag != nil && url.standardizedFileURL == lastStageDrag
    }

    /// Reset: a still's adjustments; a clip's whole track, back to one
    /// key at its first frame.
    /// The Adjust panel's Reset: its sliders at rest -- on a clip, in every
    /// key -- the color mixer's and the grade's kept (the Color and Grade
    /// panels').
    func resetAdjustments() {
        let rest = { (a: ImageAdjustments) -> ImageAdjustments in
            var o = ImageAdjustments()
            o.mix = a.mix
            o.grade = a.grade
            return o
        }
        if keyedStage {
            clipAdjustKeys = clipAdjustKeys.collapsingValues(rest)
            clipTracksChanged()
            return
        }
        adjustments = rest(adjustments)
    }

    /// The asset the Adjust panel is working on: the picture to edit, or
    /// the result on the stage.
    private var adjustedAssetId: String? {
        if adjustsBase, let url = stageBaseURL {
            if let item = stagedItem { return assetId(of: item) }
            return asset(forFile: url)?.id
        }
        return stageOriginal != nil ? stageAssetId : nil
    }

    /// The row item the stage shows to adjust: the picture to edit, or a
    /// picture clicked in the row.
    var stagedItem: PromptAttachment? {
        stagedItemId.flatMap { id in promptAttachments.first { $0.id == id } }
    }

    /// Where a change to the staged row item is written: its own MODIFIED
    /// copy (core derive_modified) -- made the first time it is changed,
    /// the original left as it was; changed in place after. nil: written
    /// to `fallback` (no row item, or not imported yet).
    private func writeTarget(_ fallback: String) -> String {
        guard adjustsBase, let id = stagedItemId,
              let i = promptAttachments.firstIndex(where: { $0.id == id })
        else { return composedTarget(fallback) }
        let item = promptAttachments[i]
        if item.ownCopy, let a = item.asset { return a }
        guard let core, let projectId, let src = assetId(of: item),
              let source = asset(id: src) else {
            return fallback
        }
        let r = core.assetOp(project: projectId, "modify", [
            "asset": src,
            "name": String(localized: "\(source.name), edited"),
        ])
        guard r.ok, let made = r["asset"] as? String else {
            note("error", r.message)
            return fallback
        }
        promptAttachments[i].asset = made
        promptAttachments[i].ownCopy = true
        reloadAssets()
        return made
    }

    /// The staged row item's thumbnail, as it now looks (its copy's look).
    private func refreshStagedThumb() {
        guard let core, let projectId, let item = stagedItem,
              item.ownCopy, let a = item.asset else { return }
        let id = item.id
        Task { [weak self] in
            let cg = await Task.detached(priority: .utility) {
                core.thumbnail(project: projectId, asset: a, maxPixels: 240)
                    .flatMap { AppModel.loadImage($0) }
            }.value
            guard let self, let cg else { return }
            self.referenceThumbs[id] = cg
        }
    }

    /// Record the panel's values on the image (its modifier), now. A
    /// picture to edit still importing is written when it lands
    /// (reloadAssets).
    func persistAdjustments() {
        persistTask?.cancel()
        persistTask = nil
        // A still with pages keys its look (persistClipTracks).
        if pagedOnStage && !adjustsBase { return }
        let layer = adjustsBase ? "" : activeLayer
        guard let core, let projectId, let shown = adjustedAssetId,
              asset(id: shown)?.adjustments(layer: layer)
                != adjustments else { return }
        // A picture of the prompt: through its own modified copy.
        let id = writeTarget(shown)
        let r = core.setAdjustments(project: projectId, asset: id,
                                    layer: layer, adjustments)
        if !r.ok { note("error", r.message) }
        if adjustsBase { refreshStagedThumb() }
    }

    /// Re-render what the stage shows -- the result, or the picture to
    /// edit -- with the current adjustments, off the main thread; a newer
    /// change cancels an older render. The picture to edit keeps its own.
    private func renderAdjusted() {
        // What is adjusted is the current state: shown again if history
        // states held both sides.
        if currentSlot == nil { returnToCurrent() }
        if adjustsBase, let url = stageBaseURL {
            baseAdjustments[Self.fileKey(url)] = adjustments
        }
        persistTask?.cancel()
        persistTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(400))
            guard !Task.isCancelled else { return }
            self?.persistAdjustments()
        }
        redrawAdjusted(scale: lookChanged())
    }

    /// The stage's picture drawn again with the adjustments it shows --
    /// none while Bypass is held -- at `scale` of its size (a live draw,
    /// `lookChanged`). A picture without a stack is drawn here, on the
    /// GPU, one draw at a time: each tick of a slider had started one,
    /// and they queued on the GPU, the picture falling further behind
    /// the slider the longer it moved (a 48 MP one ~22 ms a draw).
    private func redrawAdjusted(scale: Double = 1) {
        // A picture with a stack is drawn whole: every layer's look.
        if stageComposed && !adjustsBase {
            recomposite(scale: scale)
            return
        }
        let onBase = adjustsBase
        guard let original = onBase ? stageBaseOriginal : stageOriginal,
              let core else { return }
        let chain = core.adjustmentChain(shownAdjustments(adjustments))
        // Nothing to draw: the picture as read.
        if chain.isEmpty {
            adjustTask?.cancel()
            showCurrent(original)
            return
        }
        if adjustRendering {
            adjustAgainScale = max(adjustAgainScale, scale)
            return
        }
        adjustRendering = true
        // A live draw reads the picture a power of two smaller -- no
        // smaller than the scale -- kept once made.
        let level = scale < 1
            ? min(5, max(0, Int(floor(log2(1 / scale))))) : 0
        let kept = level > 0 ? keptLevel(level, of: original) : nil
        adjustTask = Task { [weak self] in
            // Drawn on the GPU into a surface the canvas shows as it is.
            let (out, made) = await Task.detached(priority: .userInitiated) {
                () -> (GPUPicture?, CGImage?) in
                var source = original
                var made: CGImage?
                if level > 0 {
                    if let kept {
                        source = kept
                    } else if let l = ImageAdjustments.level(level,
                                                             of: original) {
                        source = l
                        made = l
                    }
                }
                return (ImageAdjustments.render(chain, to: source), made)
            }.value
            guard let self else { return }
            self.adjustRendering = false
            if let made { self.keepLevel(made, level, of: original) }
            // A newer picture on the stage, or the stage cleared: not
            // shown; what was asked meanwhile is drawn next.
            if !Task.isCancelled, let out,
               (onBase ? self.stageBaseOriginal : self.stageOriginal)
                   === original {
                if level == 0 {
                    self.showCurrent(out.image, surface: out.surface)
                    self.lookDraws.full += 1
                    self.lookDraws.shownAt = CACurrentMediaTime()
                } else if !self.showSmall(out.surface) {
                    self.adjustAgainScale = 1
                }
            }
            if self.adjustAgainScale > 0 {
                let next = self.adjustAgainScale
                self.adjustAgainScale = 0
                self.redrawAdjusted(scale: next)
            }
        }
    }

    func setStageMode(_ m: CompareMode) {
        withAnimation(Self.motion) { stage.mode = m }
        stage.fitRequest += 1
    }

    func toggleStageWipeLine() {
        withAnimation(Self.motion) { stage.wipeLine.toggle() }
    }

    // MARK: - The project as a document (DESIGN §5b)

    /// What the core says of the project as a document: unsaved changes,
    /// whether it has a file yet, what Undo and Redo would do (a command's
    /// kind).
    struct DocumentState: Equatable {
        var dirty = false
        var untitled = false
        var undo: String?
        var redo: String?
        /// An agent at work on it holds it: read-only to the person.
        var agent = false
        /// The files it uses that are not there -- an original moved or
        /// on a drive not connected, a blob gone from the package
        /// (Project::missing_media): read-only too, to be looked at.
        var missing: [MissingMedia] = []
        /// Its file locked (the Finder's Locked): every change refused --
        /// the alert asks to unlock it or duplicate it (ProjectFile.swift).
        var locked = false
    }
    var document = DocumentState()
    /// The title's panel (Preview's): open, and the file it shows.
    var titlePanelOpen = false
    /// The window's width and the name's, for the title bar's groups to
    /// fit (TitleBarControls: those without room fold into its ">>").
    var titleBarWidth: CGFloat = 1126
    var titleFieldWidth: CGFloat = 200
    /// Each title-bar group's width as laid out.
    var titleGroupWidths: [TitleBarFold: CGFloat] = [:]
    /// The title bar's ">>" panel open.
    var titleMoreOpen = false
    var projectFile: ProjectFileInfo?
    /// A refused change's words, said by the lock's alert (not flashed).
    @ObservationIgnored var lockRefusedText: String?
    @ObservationIgnored var lockAlertUp = false
    /// The window's frame before a double-click on its title bar filled
    /// the screen (TitleBarZoom), for the next to put it back.
    @ObservationIgnored var unzoomedFrame: NSRect?

    /// A file the project uses that is missing (the core's
    /// "missing_media").
    struct MissingMedia: Equatable, Hashable {
        var asset: String
        var name: String
        var path: String
        var how: String   // "original" | "blob"
    }

    /// THE AGENT AT WORK on the project (DESIGN §9b): a session of its --
    /// thinking, acting, waiting for its pictures or the person's word,
    /// paused -- holds it, and the core refuses the person's changes
    /// until it is done or stopped (kAgentAtWork). The editor is
    /// READ-ONLY meanwhile: what would change the project is put away or
    /// greyed -- markup, the panels, the other prompts, undo, drops,
    /// edits in Layers, Assets, the timeline and Information -- while
    /// what only looks goes on: the stage, its pages and transport, zoom,
    /// the compare, Assets and Layers to look through, the agent's own
    /// box and card.
    ///
    /// A project whose FILES ARE MISSING -- copied from another Mac
    /// without them, an original's drive not connected -- is held alike:
    /// open to be looked at (drawn without them), not changed, until they
    /// are back and it is opened again (the core's kProjectMissingMedia).
    var agentHolds: Bool { document.agent || missingHolds }
    /// Files it uses are missing: read-only (above), the agent aside.
    var missingHolds: Bool { !document.missing.isEmpty }

    /// Something would change the project: refused before the core is
    /// asked while an agent holds it, said once in a notice.
    func refusedForAgent() -> Bool {
        guard agentHolds else { return false }
        if document.agent {
            flash(String(localized: "The agent is working on this project: look around freely; changes wait until it is done, or stopped."), level: .warning)
        } else {
            flash(missingNotice, level: .warning)
        }
        return true
    }

    /// What a project with missing files says: how many, the first, and
    /// that it is looked at, not changed.
    var missingNotice: String {
        let n = document.missing.count
        let first = document.missing.first.map {
            URL(fileURLWithPath: $0.path).lastPathComponent
        } ?? ""
        return n == 1
            ? String(localized: "A file this project uses is missing (\(first)): it can be looked at, not changed. Reconnect it and open the project again.")
            : String(localized: "\(n) files this project uses are missing (\(first), …): it can be looked at, not changed. Reconnect them and open the project again.")
    }

    /// The agent took the project: what was open to change it goes -- the
    /// markup toolbar, the panels, the timeline's scissors -- and the box
    /// is the agent's.
    private func agentTookProject() {
        withAnimation(Self.motion) {
            if markupOpen { markupOpen = false }
            openPanel = nil
            timelineCutting = false
            if modality != .agent { setModality(.agent) }
        }
    }
    /// "Don't Save" chosen for the project going: its working copy, with
    /// its unsaved changes, goes with it.
    @ObservationIgnored private var discardOnClose = false

    /// project.changed: the state the core keeps.
    func documentChanged(_ p: [String: Any]) {
        guard let id = p["project"] as? String, id == projectId else { return }
        let next = DocumentState(
            dirty: p["dirty"] as? Bool ?? false,
            untitled: p["untitled"] as? Bool ?? false,
            undo: Self.commandKind(p["undo"]),
            redo: Self.commandKind(p["redo"]),
            agent: p["agent"] as? Bool ?? false,
            missing: (p["missing_media"] as? [[String: Any]] ?? []).map {
                MissingMedia(asset: $0["asset"] as? String ?? "",
                             name: $0["name"] as? String ?? "",
                             path: $0["path"] as? String ?? "",
                             how: $0["how"] as? String ?? "")
            },
            locked: p["locked"] as? Bool ?? false)
        let took = next.agent && !document.agent
        // Its files missing from the first: what would change it put away,
        // and said once (the open's notice).
        let lacking = !next.missing.isEmpty && document.missing.isEmpty
        if next != document { document = next }
        if took { agentTookProject() }
        if lacking { missingTookProject() }
    }

    /// Files the project uses are missing: what was open to change it
    /// goes -- the markup toolbar, the panels, the scissors -- and the
    /// notice says what is missing.
    private func missingTookProject() {
        withAnimation(Self.motion) {
            if markupOpen { markupOpen = false }
            openPanel = nil
            timelineCutting = false
        }
        note("warning", missingNotice)
        flash(missingNotice, level: .warning)
    }

    /// The state asked for (after an open, a save).
    func refreshDocument() {
        guard let core, let projectId else {
            document = DocumentState()
            return
        }
        let r = core.projectState(projectId)
        if r.ok, let st = r["state"] as? [String: Any] {
            documentChanged(st)
        }
    }

    /// What a panel has still to write: written, so it is part of what is
    /// saved -- or undone.
    func flushPanels() {
        persistAdjustments()
        persistCrop()
        if clipOnStage {
            persistClipTracks()
            persistTrim()
        } else if pagedOnStage {
            persistClipTracks()
        }
    }

    /// The project's history, a step back (or forward).
    func undoProject() { stepHistory(forward: false) }
    func redoProject() { stepHistory(forward: true) }

    private func stepHistory(forward: Bool) {
        guard let core, let projectId else { return }
        guard !refusedForAgent() else { return }
        guard !historyBusy else {
            flash(String(localized: "Wait for the work in progress to finish."), level: .warning)
            return
        }
        flushPanels()
        let r = forward ? core.redo(project: projectId)
                        : core.undo(project: projectId)
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        syncAfterHistory()
    }

    /// The stage and the panels as the project now is -- after an undo, a
    /// redo, a revert, or a job that changed it (an upscale's swap).
    /// Nothing the panels held before is written back, now or by a save
    /// still waiting.
    func syncAfterHistory() {
        persistTask?.cancel()
        persistTask = nil
        cropPersistTask?.cancel()
        cropPersistTask = nil
        clipKeysPersistTask?.cancel()
        clipKeysPersistTask = nil
        trimPersistTask?.cancel()
        trimPersistTask = nil
        let before = stageAssetId.flatMap { id in
            asset(id: id)
        }
        reloadAssets()
        refreshDocument()
        deselectHiddenLayer()
        // The markup selection as the project now has it (a drawing's
        // move or placing undone).
        syncMarkupSelection()
        // Reverted: the guides as saved.
        loadGuides()
        guard let id = stageAssetId,
              let a = asset(id: id) else {
            // What was on the stage is gone: the project's work, or
            // nothing.
            if let view = projectViews.first {
                putOnStage(view)
            } else {
                clearStage()
            }
            return
        }
        // Its file is another (a new take undone): shown again whole.
        if a.url != before?.url || a.kind != before?.kind {
            putOnStage(a)
            return
        }
        // A clip's -- or a composition of sound's -- layers, tracks and
        // times as they now are: the panels hold them again (a mark or a
        // start held from before would be written back over the undo),
        // the player its new plan.
        if clipOnStage, a.kind == "video" || a.isTimeline {
            loadClipTracks(a, layer: activeLayer)
            if a.isComposition { loadTrim(a) }
            refreshStackPlan()
            return
        }
        if a.isPaged || before?.isPaged == true {
            // Its pages as they now are: the page shown kept if it is
            // still there, the tracks (or, back to one page, the values).
            stagePage = min(stagePage, a.pageCount - 1)
            if a.isPaged {
                loadClipTracks(a, layer: activeLayer)
            } else {
                adjustments = a.adjustments(layer: activeLayer)
                crop = a.crop(layer: activeLayer)
            }
            recomposite()
            return
        }
        withAnimation(Self.motion) {
            adjustments = a.adjustments(layer: activeLayer)
            crop = a.crop(layer: activeLayer)
        }
        if stageComposed {
            recomposite()
        } else {
            redrawAdjusted()
        }
    }

    /// Save (⌘S): to the project's file -- an untitled one is named first.
    func saveDocument() {
        guard let core, let projectId else { return }
        if document.untitled || isAnonymous {
            saveDocumentAs()
            return
        }
        flushPanels()
        noteWindowSize()
        noteProjectMode()
        notePlayhead()
        let r = core.saveProject(projectId)
        if !r.ok { flash(r.message, level: .error) }
        refreshDocument()
    }

    /// Save As… (⇧⌘S): a new file, the project's from now on.
    func saveDocumentAs() {
        let panel = NSSavePanel()
        panel.title = String(localized: "Save Project")
        panel.nameFieldStringValue = windowTitle + ".valtz"
        panel.allowedContentTypes = [.valtzProject]
        // Where projects were last opened or saved.
        panel.directoryURL = panelFolder(.project)
        guard panel.runModal() == .OK, let url = panel.url else { return }
        rememberPanel(.project, chose: url)
        _ = save(as: url)
    }

    /// Saved at `url` (also the snapshot hook's way).
    @discardableResult
    func save(as url: URL) -> Bool {
        guard let core, let projectId else { return false }
        flushPanels()
        noteWindowSize()
        noteProjectMode()
        notePlayhead()
        let r = core.saveProjectAs(projectId, path: url.path)
        guard r.ok else {
            flash(r.message, level: .error)
            return false
        }
        projectPath = url.path
        projectName = url.deletingPathExtension().lastPathComponent
        isAnonymous = false
        refreshDocument()
        return true
    }

    /// Revert to Saved: the project as last saved; what came since, and
    /// its history, gone.
    func revertDocument(confirm: Bool = true) {
        guard let core, let projectId, !document.untitled, !isAnonymous
        else { return }
        guard !refusedForAgent() else { return }
        if confirm {
            let alert = NSAlert()
            alert.messageText = String(localized: "Revert to the saved version of “\(projectName)”?")
            alert.informativeText = String(localized: "Your changes since it was saved will be lost, and can't be undone.")
            alert.addButton(withTitle: String(localized: "Revert"))
            alert.addButton(withTitle: String(localized: "Cancel"))
            guard alert.runModal() == .alertFirstButtonReturn else { return }
        }
        guard !isBusy else {
            flash(String(localized: "Wait for the work in progress to finish."), level: .warning)
            return
        }
        persistTask?.cancel()
        cropPersistTask?.cancel()
        let r = core.revertProject(projectId)
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        syncAfterHistory()
    }

    /// Before the project goes (another opened, a new one, a quit): its
    /// unsaved changes saved, or thrown away -- or the person cancels
    /// (false). The ANONYMOUS session is deleted when it goes, so one
    /// holding anything -- an asset, a change -- asks too: saved (Save
    /// As: named, it is kept), deleted, or kept open. It went without a
    /// word before, and a session's work with it.
    func confirmClose() -> Bool {
        discardOnClose = false
        guard projectId != nil else { return true }
        if isAnonymous {
            return confirmCloseAnonymous(
                String(localized: "Your work in it will be lost: an anonymous project is deleted when it closes, with everything in it — its results, imports and history — unless you save it."))
        }
        guard document.dirty else { return true }
        // A scripted run keeps what it did, as before files were saved.
        if ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] != nil {
            saveDocument()
            return true
        }
        let alert = NSAlert()
        alert.messageText = String(localized: "Do you want to save the changes made to “\(projectName)”?")
        alert.informativeText = String(localized: "Your changes will be lost if you don't save them.")
        alert.addButton(withTitle: String(localized: "Save"))
        alert.addButton(withTitle: String(localized: "Don't Save"))
        alert.addButton(withTitle: String(localized: "Cancel"))
        switch alert.runModal() {
        case .alertFirstButtonReturn:
            saveDocument()
            return !document.dirty
        case .alertSecondButtonReturn:
            discardOnClose = true
            return true
        default:
            return false
        }
    }

    /// The anonymous session asked about before it goes, when it holds
    /// anything: Save… (Save As; cancelled there, nothing closes), Don't
    /// Save (deleted), Cancel. `info` says what goes. A scripted run takes
    /// VALTZ_SNAPSHOT_CLOSE's answer -- "save:<path>", "discard",
    /// "cancel" -- and without one lets it go, as before.
    func confirmCloseAnonymous(_ info: String) -> Bool {
        guard isAnonymous, !assets.isEmpty || document.dirty else {
            return true
        }
        // The intro's tour project (DESIGN §10e): its samples, never the
        // person's work -- gone without a question.
        if isTourDemo { return true }
        let title = String(localized: "Do you want to save the anonymous project “\(windowTitle)”?")
        let env = ProcessInfo.processInfo.environment
        if env["VALTZ_SNAPSHOT"] != nil {
            let answer = snapshotCloseAnswer
                ?? env["VALTZ_SNAPSHOT_CLOSE"] ?? "discard"
            FileHandle.standardError.write(Data(
                "snapshot: close-alert title=\(title) answer=\(answer) assets=\(assets.count) dirty=\(document.dirty)\n".utf8))
            if answer.hasPrefix("save:") {
                return save(as: URL(fileURLWithPath:
                    String(answer.dropFirst(5))))
            }
            return answer != "cancel"
        }
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = info
        alert.addButton(withTitle: String(localized: "Save…"))
        let dont = alert.addButton(withTitle: String(localized: "Don't Save"))
        dont.hasDestructiveAction = true
        alert.addButton(withTitle: String(localized: "Cancel"))
        switch alert.runModal() {
        case .alertFirstButtonReturn:
            saveDocumentAs()
            // Named now: it is kept. The save panel cancelled: still
            // anonymous, and nothing closes.
            return !isAnonymous
        case .alertSecondButtonReturn:
            return true
        default:
            return false
        }
    }

    // MARK: Closing a project with tasks under way

    /// What closes the project: what the veil says comes next.
    enum CloseReason: Equatable { case quit, open, newProject, newAnonymous,
                                       window }

    /// The project going with its TASKS being stopped: the window veiled
    /// until they have, saying what it waits for (ClosingTasksOverlay).
    struct ClosingTasks: Equatable {
        var project: String
        var reason: CloseReason
        var total: Int
        /// The tasks not stopped yet: their titles.
        var left: [String]
    }
    var closingTasks: ClosingTasks?

    /// The window given over -- to a fleet job served here, or to a
    /// closed project's tasks being stopped: its controls out of reach.
    var windowGivenOver: Bool { fleetServing != nil || closingTasks != nil }

    enum CloseOutcome { case proceed, cancelled, waiting }

    /// An agent session at work in the project: it stops with it, and
    /// the stage follows it until the person looks elsewhere.
    var agentAtWork: Bool {
        guard let a = agent, a.project == projectId else { return false }
        return !a.ended && !a.listening
    }

    /// Before the project goes -- `why`: a quit, another project opened or
    /// made, the window closed -- its TASKS still running or queued
    /// (generations, upscales, exports, transcripts) and an agent at work
    /// are asked about: stopped, what they were making lost, or nothing
    /// goes. Agreed, they are stopped and waited for, the window veiled
    /// meanwhile; then its changes are asked about (`confirm`,
    /// confirmClose's question by default), the project as it will be
    /// left. They ran on before, unasked, after the project had gone
    /// (2026-10-15). `.proceed`: nothing was running and the person
    /// agreed -- go on now; `.cancelled`: nothing goes; `.waiting`: `then`
    /// runs once they have stopped, told whether the person agreed to the
    /// rest.
    func prepareClose(_ why: CloseReason, confirm: (() -> Bool)? = nil,
                      then: @escaping @MainActor (Bool) -> Void)
        -> CloseOutcome
    {
        // Already waiting for one close: the next is not taken.
        guard closingTasks == nil else { return .cancelled }
        let ask = confirm ?? { [unowned self] in self.confirmClose() }
        reloadTasks()
        let live = tasks
        let agent = agentsAtWork
        guard !live.isEmpty || agent else {
            return ask() ? .proceed : .cancelled
        }
        guard confirmStopTasks(live, agent: agent, why) else {
            return .cancelled
        }
        stopTasks(live, agent: agent, why) { then(ask()) }
        return .waiting
    }

    /// The project closed -- asked about, its tasks stopped -- then
    /// `proceed`, now or once they have.
    func closeProject(_ why: CloseReason, confirm: (() -> Bool)? = nil,
                      then proceed: @escaping @MainActor () -> Void) {
        switch prepareClose(why, confirm: confirm,
                            then: { if $0 { proceed() } }) {
        case .proceed: proceed()
        case .cancelled, .waiting: break
        }
    }

    /// The question: the project's tasks named, Stop Tasks and Close (or
    /// Quit) -- what they were making is lost -- or Cancel. A scripted
    /// run takes VALTZ_SNAPSHOT_STOP_TASKS's answer (stop | cancel; stop
    /// without one).
    private func confirmStopTasks(_ live: [TaskDTO], agent: Bool,
                                  _ why: CloseReason) -> Bool {
        let name = projectName ?? windowTitle
        let title = String(localized: "“\(name)” has work still under way")
        var lines = live.prefix(6).map { t in
            "• " + (t.title.isEmpty ? t.op : t.title) + " — "
                + (t.running ? String(localized: "running")
                             : String(localized: "waiting"))
        }
        if live.count > 6 { lines.append("…") }
        if agent {
            lines.append("• " + String(localized: "The agent, at work on it"))
        }
        let info = String(localized: "Closing it stops this work, and what it was making is lost:")
            + "\n\n" + lines.joined(separator: "\n")
        let stop = why == .quit ? String(localized: "Stop and Quit")
                                : String(localized: "Stop and Close")
        let env = ProcessInfo.processInfo.environment
        if env["VALTZ_SNAPSHOT"] != nil {
            let answer = env["VALTZ_SNAPSHOT_STOP_TASKS"] ?? "stop"
            FileHandle.standardError.write(Data(
                "snapshot: stop-tasks title=\(title) tasks=\(live.map { "\($0.badge):\($0.state):\($0.kind)" }.joined(separator: ",")) agent=\(agent) button=\(stop) answer=\(answer)\n".utf8))
            return answer != "cancel"
        }
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = info
        let first = alert.addButton(withTitle: stop)
        first.hasDestructiveAction = true
        alert.addButton(withTitle: String(localized: "Cancel"))
        return alert.runModal() == .alertFirstButtonReturn
    }

    /// The tasks stopped and waited for: the agent first (it would ask
    /// for more), the queued ones before the running (none starts as it
    /// stops), the window veiled -- its keys swallowed, its menus' document
    /// commands greyed -- until the core lists none. Two minutes at most:
    /// one that will not stop is left to the core, which stops what is
    /// left of a project it closes. Then `done`.
    private func stopTasks(_ live: [TaskDTO], agent: Bool,
                           _ why: CloseReason,
                           then done: @escaping @MainActor () -> Void) {
        withAnimation(Self.motion) {
            closingTasks = ClosingTasks(
                project: projectName ?? windowTitle, reason: why,
                total: live.count, left: live.map(\.title))
        }
        // Nothing typed meanwhile.
        editorWindow?.makeFirstResponder(nil)
        if agent { stopAgentTabs() }
        for t in live.sorted(by: { !$0.running && $1.running }) {
            cancel(job: t.job)
        }
        let began = Date.now
        // A scripted run may hold the veil this long, to draw it.
        let hold = Double(ProcessInfo.processInfo
            .environment["VALTZ_SNAPSHOT_STOP_HOLD"] ?? "") ?? 0
        // Polled by a run-loop timer, not a task: a quit asked for from
        // inside a main-actor task waits in a nested run loop that runs no
        // other main-queue work, and a task's poll never ran there.
        let poll = Timer(timeInterval: 0.15, repeats: true) { [weak self] t in
            let finished = MainActor.assumeIsolated { () -> Bool in
                guard let self else { return true }
                return self.stopped(live, since: began, hold: hold)
            }
            guard finished else { return }
            // Gone before what comes next: the question after it is modal,
            // and its run loop would fire this again.
            t.invalidate()
            MainActor.assumeIsolated { [weak self] in
                guard let self else { return }
                withAnimation(Self.motion) { self.closingTasks = nil }
                done()
            }
        }
        RunLoop.main.add(poll, forMode: .common)
    }

    /// One look at the tasks being stopped: the veil's list brought up
    /// to date, any new one stopped too (the agent's last turn may have
    /// asked for one). Done -- none left, or two minutes gone -- true.
    private func stopped(_ live: [TaskDTO], since began: Date,
                         hold: Double) -> Bool {
        reloadTasks()
        for t in tasks where !live.contains(where: { $0.job == t.job }) {
            cancel(job: t.job)
        }
        let left = tasks.map(\.title)
        if closingTasks?.left != left { closingTasks?.left = left }
        let waited = Date.now.timeIntervalSince(began)
        guard (tasks.isEmpty && waited >= hold) || waited > 120 else {
            return false
        }
        if !tasks.isEmpty {
            note("warning", String(localized: "Tasks still stopping after two minutes: the project closes without waiting for them."))
        }
        if ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] != nil {
            FileHandle.standardError.write(Data(String(
                format: "snapshot: tasks-stopped took=%.1fs left=%d\n",
                waited, tasks.count).utf8))
        }
        return true
    }

    /// The project closed in the core: the anonymous session discarded
    /// and deleted; a named one closed -- its working copy kept when it
    /// has changes not saved (resumed at the next open), unless "Don't
    /// Save".
    private func retireProject(_ id: String, path: String,
                               anonymous: Bool) {
        guard let core else { return }
        if !anonymous && !discardOnClose { keepWindowSize() }
        if anonymous {
            _ = core.discardProject(id)
            try? FileManager.default.removeItem(atPath: path)
        } else if discardOnClose {
            _ = core.discardProject(id)
        } else {
            _ = core.closeProject(id)
        }
        discardOnClose = false
    }

    // MARK: The window's size, per project

    /// The editor's window (RootView's WindowReader): a project opened
    /// before it was there is sized once it is.
    @ObservationIgnored weak var editorWindow: NSWindow? {
        didSet {
            guard let w = editorWindow else { return }
            editorWasShown = true
            // Its drops read the drag's own pasteboard (DragBoard).
            DragBoard.watch(w)
            // Its close asks about the project while it is still there.
            if closeGuard?.window !== w {
                closeGuard = WindowCloseGuard(window: w) { [weak self] in
                    self?.confirmWindowClose() ?? true
                }
                closeGuard?.onPaste = { [weak self] in
                    self?.pasteMarkupAnywhere()
                }
                closeGuard?.canPaste = { [weak self] in
                    self?.markupCan(.paste) ?? false
                }
            }
            // Auto-update starts once the editor is there: its prompt over
            // the editor, never before it.
            updater.start()
            // The first window where it was left; the windows after it
            // cascade from the one in front. (Not by a scripted run: it
            // saves no view state.)
            if Self.keepsViewState,
               EditorWindows.shared.models.first === self,
               w.frameAutosaveName.isEmpty {
                w.setFrameAutosaveName("Valtz Editor")
            }
            EditorWindows.shared.shown(self)
            // Unsaved changes: the dot in its close button (RootView keeps
            // it as they come and go).
            w.isDocumentEdited = document.dirty && !isAnonymous
            if let size = pendingWindowSize {
                pendingWindowSize = nil
                applyWindowSize(size)
            }
            // The inspector open from the first: room for it.
            fitWindowToInspector()
        }
    }
    /// The editor's window has been there: closing the last window quits
    /// Valtz from now on (AppDelegate).
    @ObservationIgnored private(set) var editorWasShown = false
    @ObservationIgnored private var closeGuard: WindowCloseGuard?
    /// The project already asked about as the editor's window closed:
    /// the quit that follows does not ask again.
    @ObservationIgnored private(set) var closeConfirmed = false
    /// A scripted run's answer to the next close alert, over
    /// VALTZ_SNAPSHOT_CLOSE (VALTZ_SNAPSHOT_CLOSE_WINDOW's).
    @ObservationIgnored var snapshotCloseAnswer: String?
    /// The intro's tour project (Onboarding): closed without a question.
    @ObservationIgnored var isTourDemo = false

    /// The editor's window asked to close -- its close button: the
    /// project asked about FIRST, while the window is still there, so
    /// Cancel keeps it (before, the window went, and Cancel at the quit
    /// that followed left Valtz running with no window, asking again).
    /// Agreed, what a quit does is done; Valtz then quits as it goes.
    /// With tasks under way the window stays while they are stopped, and
    /// is closed once they have.
    ///
    /// Another editor window open, this one's project is closed with its
    /// window -- the anonymous session deleted -- and Valtz goes on in the
    /// others (EditorWindows.closed).
    func confirmWindowClose() -> Bool {
        if closeConfirmed { return true }
        switch prepareClose(.window, then: { [weak self] ok in
            guard let self, ok else { return }
            self.windowClosing()
            self.editorWindow?.close()  // asks no delegate: it goes
        }) {
        case .proceed:
            windowClosing()
            return true
        case .cancelled, .waiting:
            return false
        }
    }

    /// The window going, its project asked about: the last editor
    /// window's as a quit's -- Valtz quits as it goes, Settings open or
    /// not -- another's closed here, its model let go.
    private func windowClosing() {
        closeConfirmed = true
        guard EditorWindows.shared.models.contains(where: { $0 !== self })
        else {
            closeForQuit()
            DispatchQueue.main.async { NSApp.terminate(nil) }
            return
        }
        if let id = projectId {
            retireProject(id, path: projectPath, anonymous: isAnonymous)
        }
        removeSession(shared: false)
        projectId = nil
        unwatchEvents()
        EditorWindows.shared.closed(self)
    }
    @ObservationIgnored private var pendingWindowSize: CGSize?

    /// The project's view state with `changes` laid over it (nil takes a
    /// key away): its other keys kept -- the window's size, the playhead
    /// the last Save noted. A write that changes nothing is no change to
    /// the project.
    func noteView(_ changes: [String: Any?]) {
        guard let core, let projectId else { return }
        var view = (core.viewState(projectId)["view"] as? [String: Any])
            ?? [:]
        for (k, v) in changes { view[k] = v }
        _ = core.setViewState(projectId, view)
    }

    /// The window's size into the project -- saved with it: Save, Save
    /// As, or alone when it goes clean (keepWindowSize).
    private func noteWindowSize() {
        guard let w = editorWindow else { return }
        noteView(["window": [
            "width": Int(w.frame.width.rounded()),
            "height": Int(w.frame.height.rounded()),
        ]])
    }

    /// Where the player is -- the asset on the stage and its frame (a
    /// still's page) -- into the project, at a SAVE only: moved after, it
    /// is no change to the project, and a close keeps what the Save
    /// noted. Nothing timed on the stage: none.
    private func notePlayhead() {
        var at: [String: Any]?
        if let id = stageAssetId {
            if clipOnStage {
                at = ["asset": id, "frame": videoFrame]
            } else if pagedOnStage {
                at = ["asset": id, "page": stagePage]
            }
        }
        noteView(["playhead": at])
    }

    /// The player where the last Save left it, on `view` when that is
    /// what it was on.
    private func restorePlayhead(on view: AssetDTO) {
        guard let core, let projectId,
              let at = (core.viewState(projectId)["view"]
                  as? [String: Any])?["playhead"] as? [String: Any],
              at["asset"] as? String == view.id else { return }
        if let page = (at["page"] as? NSNumber)?.intValue {
            goToPage(page)
        } else if let frame = (at["frame"] as? NSNumber)?.intValue {
            seekVideo(to: frame)
        }
    }

    /// A named project going -- closed, the app quitting -- with nothing
    /// to save: its window's size kept, written and saved alone when it
    /// changed. (With changes, Save wrote it; let go, it goes with them.)
    private func keepWindowSize() {
        guard let core, let projectId, !isAnonymous, !document.untitled,
              !document.dirty else { return }
        noteWindowSize()
        noteProjectMode()
        refreshDocument()
        if document.dirty {
            _ = core.saveProject(projectId)
            refreshDocument()
        }
    }

    /// The window at the size the project was last looked at.
    private func restoreWindowSize() {
        guard let core, let projectId else { return }
        let r = core.viewState(projectId)
        guard let win = (r["view"] as? [String: Any])?["window"]
                as? [String: Any],
              let w = (win["width"] as? NSNumber)?.doubleValue,
              let h = (win["height"] as? NSNumber)?.doubleValue,
              w > 0, h > 0 else { return }
        let size = CGSize(width: w, height: h)
        if editorWindow == nil {
            pendingWindowSize = size
        } else {
            applyWindowSize(size)
        }
    }

    /// Its top left where it is; within the screen, and no smaller than
    /// the window may be.
    /// The window widened for the inspector -- by how much, to what -- so
    /// shutting it gives that back while the window is still as it was
    /// left.
    @ObservationIgnored private var widenedForInspector:
        (by: CGFloat, to: CGFloat)?

    /// The inspector opened or shut: the window as wide as the editor and
    /// the inspector need -- widened to the right (kept on the screen;
    /// where the screen is narrower, the editor has what is left) -- and
    /// narrowed back as it shuts, if it was widened for it and is the width
    /// it was left at. A window already wide enough is left alone.
    func fitWindowToInspector() {
        guard let win = editorWindow else { return }
        let room = win.screen?.visibleFrame ?? win.frame
        var f = win.frame
        if showsInspectorColumn {
            // Room for it as it was last dragged to, where the screen has
            // it; the least of it otherwise.
            let need = min(max(windowMinWidth,
                               Self.editorMinWidth + inspectorWidth),
                           room.width)
            guard f.width < need - 0.5 else { return }
            widenedForInspector = (need - f.width, need)
            f.size.width = need
            f.origin.x = min(max(f.origin.x, room.minX), room.maxX - need)
            win.setFrame(f, display: true, animate: win.isVisible)
            return
        }
        guard let widened = widenedForInspector else { return }
        widenedForInspector = nil
        guard abs(f.width - widened.to) < 0.5 else { return }
        f.size.width = max(Self.editorMinWidth, f.width - widened.by)
        // After this pass: its minimum, still the inspector's, comes down
        // with the layout.
        DispatchQueue.main.async {
            win.setFrame(f, display: true, animate: win.isVisible)
        }
    }

    private func applyWindowSize(_ size: CGSize) {
        guard let win = editorWindow else { return }
        var f = win.frame
        let room = win.screen?.visibleFrame ?? f
        let w = min(max(size.width, win.minSize.width), room.width)
        let h = min(max(size.height, win.minSize.height), room.height)
        guard abs(w - f.width) > 0.5 || abs(h - f.height) > 0.5 else {
            return
        }
        f.origin.y += f.height - h
        f.size = CGSize(width: w, height: h)
        // Kept on the screen.
        f.origin.x = min(max(f.origin.x, room.minX), room.maxX - w)
        f.origin.y = min(max(f.origin.y, room.minY), room.maxY - h)
        win.setFrame(f, display: true, animate: win.isVisible)
    }

    /// Before the app quits: "Don't Save" carried out.
    func closeForQuit() {
        guard let projectId else { return }
        if !discardOnClose { keepWindowSize() }
        if discardOnClose && !isAnonymous {
            _ = core?.discardProject(projectId)
        }
    }

    /// The text being edited, when one has the focus: ⌘Z undoes its typing
    /// first; with none left (or no text focused), the project's history.
    struct TextUndo: Equatable {
        var canUndo = false
        var canRedo = false
        var undoTitle = ""
        var redoTitle = ""
    }
    var textUndo: TextUndo?

    @ObservationIgnored private var textWatch: Any?
    @ObservationIgnored private var eventMonitors: [Any] = []

    /// The window an event is in is this one's to take: its own, one over
    /// it (a popover, a sheet) -- or, a window no editor's (Settings, a
    /// panel), this one in front. With several windows open, each event is
    /// one model's (EditorWindows.owner).
    func owns(_ event: NSEvent) -> Bool {
        EditorWindows.shared.owner(of: event.window) === self
    }

    /// Its window gone: nothing more of the app's events heard.
    private func unwatchEvents() {
        if let o = textWatch { NotificationCenter.default.removeObserver(o) }
        textWatch = nil
        for m in eventMonitors { NSEvent.removeMonitor(m) }
        eventMonitors = []
        if let m = tuningPressWatch { NSEvent.removeMonitor(m) }
        tuningPressWatch = nil
    }

    /// Watches the focus for the Edit menu: the text being edited -- its
    /// undo, after every event -- and a click away from it, which ends its
    /// editing as in any Mac app (⌘Z is the project's again).
    func watchTextFocus() {
        guard textWatch == nil else { return }
        textWatch = NotificationCenter.default.addObserver(
            forName: NSWindow.didUpdateNotification, object: nil,
            queue: .main
        ) { [weak self] _ in
            MainActor.assumeIsolated { self?.refreshTextUndo() }
        }
        if let m = NSEvent.addLocalMonitorForEvents(
            matching: .leftMouseDown, handler: { [weak self] event in
                MainActor.assumeIsolated {
                    guard let self, self.owns(event) else { return }
                    _ = ShortcutHints.shared.handle(event)
                    self.notePressOnBar(event)
                    Self.endTextEditing(for: event)
                }
                return event
            }) {
            eventMonitors.append(m)
        }
        // ⌘? held, the buttons' keys shown (ShortcutHints): its key or ⌘
        // let go -- or, shown from the menu, a click -- and they go.
        if let m = NSEvent.addLocalMonitorForEvents(
            matching: [.keyUp, .flagsChanged, .rightMouseDown,
                       .otherMouseDown], handler: { [weak self] event in
                MainActor.assumeIsolated {
                    guard let self, self.owns(event) else { return }
                    _ = ShortcutHints.shared.handle(event)
                }
                return event
            }) {
            eventMonitors.append(m)
        }
        // ⌘? held: the buttons' keys shown. The brush's [ ] and ⇧[ ⇧] and
        // the markup tools' keys, wherever the keyboard is in the window
        // but text; ⌘D, the markup's selection let go; ⇧⌘P, the prompt
        // (the Agent's while it is on); the timeline's scissors (S, Escape); the Trim panel's
        // ← →; Space, play / pause.
        if let m = NSEvent.addLocalMonitorForEvents(
            matching: .keyDown, handler: { [weak self] event in
                let handled = MainActor.assumeIsolated {
                    // Another window's (EditorWindows.owner).
                    guard let self, self.owns(event) else { return false }
                    // The intro's tour holds the keys (TourEngine's gate:
                    // Escape ends it, the rest held back).
                    if TourEngine.active != nil { return false }
                    // A closed project's tasks being stopped: the window
                    // takes no key -- typing, its shortcuts, the menus'.
                    if self.closingTasks != nil,
                       event.window === self.editorWindow {
                        return true
                    }
                    if ShortcutHints.shared.handle(event) { return true }
                    // Off the editor -- the Atlas, the Log -- nothing of
                    // the stage's, out of sight, takes a key.
                    if self.screen != .editor {
                        return self.promptKey(event)
                            || self.atlasKey(event)
                    }
                    return self.deselectKey(event)
                        || self.pasteMarkupKey(event)
                        || self.brushKey(event)
                        || self.promptKey(event)
                        || self.scissorsKey(event)
                        || self.markupToolKey(event)
                        || self.viewOnlyKey(event)
                        || self.genTransportKey(event)
                        || self.trimKey(event) || self.playerKey(event)
                }
                return handled ? nil : event
            }) {
            eventMonitors.append(m)
        }
    }

    /// The click is not on text: the text being edited lets go of the
    /// focus.
    static func endTextEditing(for event: NSEvent) {
        guard let w = event.window, w.firstResponder is NSTextView,
              let root = w.contentView?.superview,
              let hit = root.hitTest(event.locationInWindow) else { return }
        var v: NSView? = hit
        while let x = v {
            if x is NSText || x is NSTextField { return }
            if let clip = x as? NSClipView, clip.documentView is NSText {
                return
            }
            if let sv = x as? NSScrollView, sv.documentView is NSText {
                return
            }
            v = x.superview
        }
        w.makeFirstResponder(nil)
    }

    func refreshTextUndo() {
        let window = NSApp.keyWindow ?? NSApp.mainWindow
            ?? NSApp.windows.first { $0.isVisible }
        let tv = window?.firstResponder as? NSTextView
        let next = tv.map { t -> TextUndo in
            let u = t.undoManager
            return TextUndo(canUndo: u?.canUndo ?? false,
                            canRedo: u?.canRedo ?? false,
                            undoTitle: u?.undoMenuItemTitle ?? "",
                            redoTitle: u?.redoMenuItemTitle ?? "")
        }
        if next != textUndo { textUndo = next }
    }

    // MARK: - Anonymous session

    /// Where anonymous sessions live, and the files made to share or drag
    /// an adjusted image: both removed at exit (and at the next launch,
    /// after a crash). Sessions are kept in Valtz's own support folder,
    /// NOT the temporary directory: macOS deletes what is there and has
    /// not been read for some days, and a session's media nobody looks at
    /// -- a stale generation -- went missing under a session left open.
    nonisolated static let sessionRoot = FileManager.default
        .urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        .appendingPathComponent(Bundle.main.bundleIdentifier
                                    ?? "com.tgous.valtz", isDirectory: true)
        .appendingPathComponent("Anonymous", isDirectory: true)
    /// This process's own: another Valtz running beside it -- a test run,
    /// a second copy -- has its own, and neither clears the other's.
    nonisolated static let shareRoot = FileManager.default
        .temporaryDirectory.appendingPathComponent("Valtz Share",
                                                   isDirectory: true)
        .appendingPathComponent(String(getpid()), isDirectory: true)

    /// A session's OWNER LOCK, beside its folder: held (flock) by the Valtz
    /// that runs it, for as long as it runs. Clearing what a crash left
    /// takes only sessions whose lock it can get -- whose Valtz is gone.
    /// (Every launch and quit cleared the whole folder before 2026-10-05:
    /// a Valtz started beside another deleted the other's open session,
    /// its media going missing under it.)
    nonisolated static func lockFile(_ dir: URL) -> URL {
        dir.appendingPathExtension("lock")
    }

    /// Sessions -- and share and drop folders -- that no running Valtz
    /// holds: a crash's, a relaunch's predecessor's. Another running
    /// Valtz's are left alone.
    nonisolated static func removeOrphanSessions() {
        let fm = FileManager.default
        let items = (try? fm.contentsOfDirectory(
            at: sessionRoot, includingPropertiesForKeys: nil)) ?? []
        for url in items where url.pathExtension != "lock" {
            let lock = lockFile(url)
            let fd = open(lock.path, O_RDWR)
            guard fd >= 0 else {
                // No owner ever took it (a lock comes first): a crash's.
                try? fm.removeItem(at: url)
                continue
            }
            if flock(fd, LOCK_EX | LOCK_NB) == 0 {
                try? fm.removeItem(at: url)
                try? fm.removeItem(at: lock)
            }
            close(fd)
        }
        // Share and drop folders of processes no longer there.
        for root in [shareRoot, DroppedMedia.root] {
            for url in (try? fm.contentsOfDirectory(
                at: root.deletingLastPathComponent(),
                includingPropertiesForKeys: nil)) ?? [] {
                guard let pid = Int32(url.lastPathComponent),
                      pid != getpid() else { continue }
                if kill(pid, 0) != 0 && errno == ESRCH {
                    try? fm.removeItem(at: url)
                }
            }
        }
    }

    /// This window's own session folder and its lock -- at quit, Start
    /// Over, its window closed -- and, `shared`, the process's share and
    /// drop folders with them (another window may still be using them:
    /// left for the quit).
    func removeSession(shared: Bool) {
        let fm = FileManager.default
        if isAnonymous, !projectPath.isEmpty {
            let dir = URL(fileURLWithPath: projectPath)
            try? fm.removeItem(at: dir)
            try? fm.removeItem(at: Self.lockFile(dir))
        }
        if sessionLock >= 0 {
            close(sessionLock)
            sessionLock = -1
        }
        if shared { Self.removeSharedFolders() }
    }

    /// The process's share and drop folders: the files made to share or
    /// drag an adjusted picture, what a drop brought that was no file.
    static func removeSharedFolders() {
        let fm = FileManager.default
        try? fm.removeItem(at: shareRoot)
        try? fm.removeItem(at: DroppedMedia.root)
    }

    nonisolated static func randomAnonymousName() -> String {
        "valtz_anonymous_" + (animals.randomElement() ?? "otter")
    }

    /// A fresh anonymous project: a package in the temporary directory,
    /// ephemeral in the core (its thumbnails stay inside it too).
    private func startAnonymousSession() {
        guard let core else { return }
        // A name no other window's anonymous session goes by.
        for _ in 0..<8 where EditorWindows.shared.models.contains(where: {
            $0 !== self && $0.isAnonymous && $0.projectId != nil
                && $0.anonymousName == anonymousName
        }) {
            anonymousName = Self.randomAnonymousName()
        }
        let fm = FileManager.default
        try? fm.createDirectory(at: Self.sessionRoot,
                                withIntermediateDirectories: true)
        // An untitled working copy (DESIGN §5b): nothing of it outside the
        // temporary folder until Save As names it.
        let dir = Self.sessionRoot.appendingPathComponent(UUID().uuidString)
        // Its owner lock first, held while this Valtz runs it.
        let fd = open(Self.lockFile(dir).path, O_CREAT | O_RDWR, 0o644)
        if fd >= 0 {
            if flock(fd, LOCK_EX | LOCK_NB) == 0 {
                sessionLock = fd
            } else {
                close(fd)
            }
        }
        let r = core.createUntitled(dir: dir.path, name: anonymousName)
        guard r.ok, let id = r["project"] as? String else {
            note("error", r.message)
            return
        }
        _ = core.setEphemeral(project: id, true)
        projectId = id
        projectPath = dir.path
        projectName = anonymousName
        isAnonymous = true
        loadGuides()
        reloadAssets()
        refreshDocument()
    }

    /// An anonymous session holding nothing, nothing under way in it: a
    /// project opened goes in its place, not in a window of its own
    /// (EditorWindows.open).
    var holdsNothing: Bool {
        isAnonymous && !sessionHasWork && !document.dirty && !isBusy
            && tasks.isEmpty && closingTasks == nil && fleetServing == nil
    }

    /// Its window in front, the keyboard's.
    func bringToFront() {
        if editorWindow?.isMiniaturized == true {
            editorWindow?.deminiaturize(nil)
        }
        editorWindow?.makeKeyAndOrderFront(nil)
        EditorWindows.shared.makeFront(self)
    }

    /// Settings' preferences read again -- another window's Settings may
    /// have set them (EditorWindows: the defaults changed). The window's
    /// own view state -- its status bar, its inspector -- stays its own.
    func readPreferences() {
        guard Self.keepsViewState else { return }
        func take<T: Equatable>(_ v: T,
                                _ path: ReferenceWritableKeyPath<AppModel, T>) {
            if self[keyPath: path] != v { self[keyPath: path] = v }
        }
        take(Self.storedPromptHistory(), \.promptHistory)
        take(Self.storedLanding("timeline", default: true),
             \.landingOpensTimeline)
        take(Self.storedLanding("flash", default: true),
             \.landingFlashesSwitch)
        take(Self.storedLanding("tasks", default: true), \.revealsTasks)
        take(Self.storedLanding("results", default: false),
             \.revealsResults)
        take(Self.storedLanding("autoplay", default: true),
             \.autoplaysNewClips)
        take(Self.storedLanding("muted", default: false), \.mutesNewClips)
        take(Self.storedPlacement, \.clipPlacement)
        take(Self.storedLandingFit, \.landingFit)
        take(Self.storedPointingDevice, \.pointingDevice)
        take(Self.storedLaunchAppearance, \.launchAppearance)
        if Self.storedAgentShowsSpeed != agentShowsSpeed {
            setAgentShowsSpeed(Self.storedAgentShowsSpeed)
        }
    }

    /// Something is running for the project (a generation, the
    /// assistant, an import): the session cannot be discarded under it.
    /// A download -- any work in no project -- runs on beside it.
    var isBusy: Bool {
        generationJob != nil || enhanceJob != nil
            || jobs.values.contains { $0.live && !$0.inNoProject && isOwn($0) }
    }

    /// A job of this window's: of its project -- or of none (a chat, the
    /// micro agent's), while it is the only window; with several, one of
    /// another window's could be any of them.
    func isOwn(_ j: JobInfo) -> Bool {
        j.project.isEmpty ? !EditorWindows.shared.several
                          : j.project == projectId
    }

    /// Undo and redo wait for the project's own short jobs -- an import,
    /// links refreshed. The TASKS run on through them (DESIGN §3a): a
    /// task's request undone withdraws it.
    var historyBusy: Bool {
        jobs.values.contains {
            ($0.state == "queued" || $0.state == "running") && isOwn($0)
                && ($0.purpose == "import" || $0.purpose == "refresh-links")
        }
    }

    /// The session holds something Start Over would delete.
    var sessionHasWork: Bool {
        !assets.isEmpty || !prompt.isEmpty || !promptAttachments.isEmpty
    }

    /// Start Over: the anonymous session is deleted from disk -- its
    /// package (results, imports, thumbnails) and any shared or dragged
    /// copies -- and a new one begins with a new name, an empty prompt,
    /// no result, and the generation settings and adjustments at their
    /// defaults.
    /// The new one opens where the old one was -- Gen, Edit, View, the
    /// Atlas, or the screen it was on -- not in Edit.
    func startOver() {
        guard isAnonymous, !isBusy else { return }
        anonymousAfresh(keepMode: true)
    }

    /// The anonymous session deleted and a new one begun (Start Over's,
    /// New Anonymous Project's once its work has stopped). `keepMode`:
    /// the window stays in its mode (Start Over); else the new project
    /// is shown in the editor, as any new project is.
    private func anonymousAfresh(keepMode: Bool = false) {
        let mode = projectMode
        guard let core else { return }
        if let id = projectId { _ = core.discardProject(id) }
        removeSession(shared: !EditorWindows.shared.several)
        projectId = nil
        withAnimation(Self.motion) { resetSession() }
        anonymousName = Self.randomAnonymousName()
        startAnonymousSession()
        guard keepMode else {
            showEditorForNewProject()
            return
        }
        viewOnlyPutAway = nil
        // The Agent's screen: its target again (the reset put the box
        // back on pictures) and a tab to talk in.
        if screen == .agent { enterAgentScreen(kept: agentStage) }
        switch mode {
        case "gen":
            syncGenPlayback()
        case "atlas":
            reloadAtlas(force: true)
        // Edit and View as they were; the Agent's, the trainer's or the
        // Log's screen too.
        default:
            break
        }
    }

    /// File › New Anonymous Project: a new ANONYMOUS session -- private,
    /// untitled, deleted when it goes unless Save As names it (DESIGN
    /// §10a). A named project closes first, its changes saved or let go
    /// (confirmClose); an anonymous one is deleted, as Start Over deletes
    /// it -- asked first when it holds work.
    /// Its tasks are asked about and stopped first (prepareClose).
    func newAnonymousProject() {
        guard core != nil else { return }
        // Work that is no task (the assistant, an import): waited for. A
        // download -- any work in no project -- runs on into the new one.
        let taskJobs = Set(tasks.map(\.job))
        guard enhanceJob == nil, !jobs.contains(where: { id, j in
            j.live && !j.inNoProject && isOwn(j)
                && !taskJobs.contains(id) && j.purpose != "build"
                && j.purpose != "export"
        }) else {
            flash(String(localized: "Wait for the work in progress to finish."), level: .warning)
            return
        }
        // An anonymous one is asked about as what goes in its place; a
        // named one as any close.
        var anonymous = isAnonymous
        closeProject(.newAnonymous, confirm: { [unowned self] in
            anonymous = self.isAnonymous
            guard anonymous else { return self.confirmClose() }
            guard self.confirmCloseAnonymous(String(localized: "A new one starts in its place, and this one is deleted with everything in it — its results, imports and history — unless you save it.")) else { return false }
            // Saved: it is a named project now, and closes as one.
            if !self.isAnonymous { anonymous = false }
            return true
        }) { [weak self] in
            guard let self else { return }
            if anonymous {
                anonymousAfresh()
                return
            }
            if let before = projectId {
                retireProject(before, path: projectPath, anonymous: false)
            }
            projectId = nil
            withAnimation(Self.motion) { resetSession() }
            anonymousName = Self.randomAnonymousName()
            startAnonymousSession()
            showEditorForNewProject()
        }
    }

    private func resetSession() {
        // Another project: the target tool's work is done.
        colorTargeting = false
        // Its atlas is the last project's.
        leaveAtlas()
        atlas = nil
        atlasRead = nil
        // Gen's stage, picks and marked-up copy were its media.
        genMarkupCopy = nil
        genMarkupSource = nil
        genStage = []
        genSelection = []
        genCompare = false
        genPlayback.pause()
        // An anonymous session's attachment and export folders go with it.
        sessionPanelFolders = [:]
        // The prompt, with its inline media, and the prompt asset it was.
        prompt = ""
        promptMarked = ""
        promptAssetId = nil
        promptName = nil
        promptAttachments = []
        // The words each target kept (promptHistory) and the agent's last
        // request were the project's that went: a target switched to in
        // this one put them back, after Start Over too.
        promptWordsBy = [:]
        agentWordsSent = nil
        // Its agent's sessions were that project's (stopped with it):
        // one tab again, Valtz's tools its.
        agent = nil
        agentWriting = ""
        agentThinking = ""
        agentTabs = [AgentTab(skills: modality == .procedural ? "procedural"
                                                               : "full")]
        agentTabIndex = 0
        agentTargets = [:]
        agentFollows = true
        referenceThumbs = [:]
        promptMentions = []
        focusedReference = nil
        stageBaseURL = nil
        stageBaseOriginal = nil
        baseAdjustments = [:]
        stageBeforeBase = nil
        generationBase = nil
        promptRevision += 1
        // The window's undo steps were all of the box and the fields of
        // the project that went -- Clear's would put its words and row
        // back into this one. The box dropped them only while it was in
        // the window (dropStalePromptUndo): a project opened into its
        // timeline kept them, ⌘Z reaching them once its own history ran
        // out (2026-10-17).
        (editorWindow ?? promptTextView?.window)?.undoManager?
            .removeAllActions()
        promptUndoRevision = -1
        // The lists' filters were of the project that went.
        assetFilter = ""
        layerFind = ""
        layerFindOpen = false
        negative = ""
        intent = nil
        dropSuggestion()
        promptCompact = false
        // Immersive editing's prompts go with the session's.
        promptTabs = []
        activePromptTab = 0
        promptImmersive = false
        // The image region.
        stage = ViewerState()
        stageVisible = false
        lastStageResult = nil
        stageOriginal = nil
        stageAssetId = nil
        currentSlot = .a
        currentAside = nil
        stageDragReady = false
        adjustTask?.cancel()
        adjustments = ImageAdjustments()
        crop = CropSpec()
        baseCrops = [:]
        trim = TrimSpec()
        videoFrame = 0
        stagePage = 0
        videoCommand = nil
        videoRate = 0
        assets = []
        assetsRead = nil
        // The generation settings, at their defaults.
        modality = .image
        modelChoice = ""
        orientation = .landscape
        aspectRatio = .threeTwo
        sizeClass = .standard
        customSize = nil
        sizeIsBase = false
        otherShapes = [:]
        clipSeconds = Self.defaultClipSeconds
        clipCustomFrames = nil
        preference = .balanced
        showsTuning = false
        seedText = ""
        openPanel = nil
        searchText = ""
        banner = nil
        refreshMachine()  // picks the default models again
    }

    // MARK: - Title bar

    /// Rename the anonymous session (the title bar's name). Blank keeps
    /// the old name. The session is temporary, and so is its name.
    func renameSession(_ name: String) {
        let n = name.trimmingCharacters(in: .whitespacesAndNewlines)
        if !n.isEmpty { anonymousName = n }
        renamingTitle = false
    }

    /// Simple mode's anonymous session, or the open project.
    var windowTitle: String {
        if isAnonymous { return anonymousName }
        return projectName.isEmpty ? "Valtz" : projectName
    }

    /// The Edit menu's Undo: the text's typing while it has some, else the
    /// project's last command ("Undo Add Layer").
    var undoMenuTitle: String {
        if let t = textUndo, t.canUndo { return t.undoTitle }
        guard let kind = document.undo else {
            return String(localized: "Undo")
        }
        return String(localized: "Undo \(Self.commandName(kind))")
    }

    var redoMenuTitle: String {
        if let t = textUndo, t.canRedo { return t.redoTitle }
        guard let kind = document.redo else {
            return String(localized: "Redo")
        }
        return String(localized: "Redo \(Self.commandName(kind))")
    }

    // An agent at work: the text's typing still, the project's history
    // not (it holds the project).
    var canUndoAny: Bool {
        textUndo?.canUndo == true
            || (document.undo != nil && !historyBusy && !agentHolds)
    }

    var canRedoAny: Bool {
        textUndo?.canRedo == true
            || (document.redo != nil && !historyBusy && !agentHolds)
    }

    /// ⌘Z: the text's typing, else the project's history.
    func undoAny() {
        if textUndo?.canUndo == true {
            textView()?.undoManager?.undo()
        } else {
            undoProject()
        }
        refreshTextUndo()
    }

    func redoAny() {
        if textUndo?.canRedo == true {
            textView()?.undoManager?.redo()
        } else {
            redoProject()
        }
        refreshTextUndo()
    }

    /// The text view with the focus, if one has it.
    private func textView() -> NSTextView? {
        let window = NSApp.keyWindow ?? NSApp.mainWindow
            ?? NSApp.windows.first { $0.isVisible }
        return window?.firstResponder as? NSTextView
    }

    /// What a command of the project's history is called, by its kind
    /// (core: Controller::command_).
    /// A command's kind as commandName reads it: an agent's step is
    /// named by its tool ("agent:add_text").
    static func commandKind(_ any: Any?) -> String? {
        guard let c = any as? [String: Any],
              let kind = c["kind"] as? String else { return nil }
        if kind == "agent",
           let tool = (c["args"] as? [String: Any])?["tool"] as? String {
            return "agent:" + tool
        }
        return kind
    }

    static func commandName(_ kind: String) -> String {
        if kind.hasPrefix("agent:") {
            return agentToolTitle(String(kind.dropFirst(6)))
        }
        return switch kind {
        case "import": String(localized: "Import")
        case "generate.image": String(localized: "Generate Picture")
        case "edit.image": String(localized: "Edit Picture")
        case "generate.video": String(localized: "Generate Clip")
        case "generate.audio": String(localized: "Make Song")
        case "build": String(localized: "Build")
        case "adjust": String(localized: "Adjust")
        case "crop": String(localized: "Crop")
        case "trim": String(localized: "Trim")
        case "keys": String(localized: "Keyframes")
        case "remove-adjustment": String(localized: "Remove Adjustment")
        case "keys.move": String(localized: "Move Key")
        case "canvas": String(localized: "Canvas Size")
        case "timeline": String(localized: "Length")
        case "composition.rate": String(localized: "Frame Rate")
        case "page.add": String(localized: "Add Page")
        case "page.remove": String(localized: "Remove Page")
        case "layer.add": String(localized: "Add Layer")
        case "layer.duplicate": String(localized: "Duplicate Layer")
        case "layer.remove": String(localized: "Remove Layer")
        case "layer.move": String(localized: "Move Layer")
        case "layer.show": String(localized: "Show Layer")
        case "layer.hide": String(localized: "Hide Layer")
        case "layer.lock": String(localized: "Lock Layer")
        case "layer.unlock": String(localized: "Unlock Layer")
        case "layer.separator": String(localized: "Track Separator")
        case "layer.rename": String(localized: "Rename Layer")
        case "layer.source": String(localized: "Layer Content")
        case "layer.merge": String(localized: "Merge Layers")
        case "layer.mask": String(localized: "Use as Mask")
        case "layer.unmask": String(localized: "Release Mask")
        case "layer.split": String(localized: "Cut Clip")
        case "layer.slide": String(localized: "Move Clip")
        case "layer.stretch": String(localized: "Stretch")
        case "transition": String(localized: "Transition")
        case "transcribe": String(localized: "Transcribe")
        case "summarize": String(localized: "Summarize Video")
        case "separate": String(localized: "Separate Vocals and Accompaniment")
        case "separate-lead": String(localized: "Separate Lead and Backing Vocals")
        case "beats": String(localized: "Detect Beats")
        case "beats.attach": String(localized: "Attach Beats")
        case "bookmarks.attach": String(localized: "Attach Bookmarks")
        case "upscale": String(localized: "Render Upscaled")
        case "interpolate": String(localized: "Render Interpolated")
        case "depth": String(localized: "Extract Depth")
        case "pose": String(localized: "Extract Pose")
        case "edges": String(localized: "Extract Edges")
        case "layer.group": String(localized: "Group Layers")
        case "layer.ungroup": String(localized: "Ungroup Layers")
        case "layer.folder-rename": String(localized: "Rename Layer Folder")
        case "layer.place": String(localized: "Move Layer")
        case "markup.layer": String(localized: "Markup Layer")
        case "markup.paint": String(localized: "Paint")
        case "markup.objects": String(localized: "Markup")
        case "markup.arrange": String(localized: "Arrange")
        case "markup.align": String(localized: "Align")
        case "markup.distribute": String(localized: "Distribute")
        case "markup.connectors": String(localized: "Add Connectors")
        case "markup.unconnect": String(localized: "Remove Connectors")
        case "markup.pixels": String(localized: "Make Pixels")
        case "markup.paste": String(localized: "Paste Drawing")
        case "markup.place": String(localized: "Place Drawing")
        case "markup.clear": String(localized: "Delete Drawing")
        case "folder.add": String(localized: "New Folder")
        case "folder.rename": String(localized: "Rename Folder")
        case "folder.remove": String(localized: "Delete Folder")
        case "asset.move": String(localized: "Move to Folder")
        case "capture.camera": String(localized: "Camera")
        case "mark.insert": String(localized: "Insert Valtz Mark")
        case "asset.rename": String(localized: "Rename Asset")
        case "asset.remove": String(localized: "Remove Asset")
        case "scratch.accept": String(localized: "Accept to Asset Library")
        case "scratch.clear": String(localized: "Clear Scratch Tray")
        case "scratch.drop": String(localized: "Remove from Scratch Tray")
        case "asset.modify": String(localized: "Modified Copy")
        case "asset.capture": String(localized: "Capture")
        case "asset.place": String(localized: "Place")
        case "asset.instantiate": String(localized: "Place on Stage")
        case "prompt.text", "prompt.capture": String(localized: "Prompt")
        case "prompt.new": String(localized: "New Prompt")
        case "prompt.duplicate": String(localized: "Duplicate Prompt")
        case "prompt.enhance": String(localized: "Apply Suggestion")
        case "tune.save": String(localized: "Save Tune")
        case "composition.new": String(localized: "New Composition")
        case "capture.record": String(localized: "Recording")
        case "generate.speech": String(localized: "Make Speech")
        default: String(localized: "Change")
        }
    }

    /// The viewer on screen: the stage.
    var currentViewer: ViewerState {
        genCompareShown ? genViewer : stage
    }

    /// The fit button: pressed in, it fits now and keeps fitting as the
    /// window, the panels or the image change; released, the zoom stays.
    func toggleFit() {
        if genCompareShown {
            if genViewer.fitting && genViewer.zoom != nil {
                genViewer.unfitRequest += 1
            } else {
                genViewer.fitRequest += 1
            }
            return
        }
        if genZoomRoutes {
            genToggleFit()
            return
        }
        if screen == .atlas {
            atlasFit()
            return
        }
        if screen == .trainer {
            trainer.zoom(trainer.stageZoom == nil ? .actualSize : .fit)
            return
        }
        if currentViewer.fitting && currentViewer.zoom != nil {
            stage.unfitRequest += 1
        } else {
            zoom(.fit)
        }
    }

    /// There is an image on screen to zoom: a picture, or a finished
    /// clip's frames (not a sound's, nor a preview's).
    var canZoom: Bool {
        if genCompareShown { return genViewer.a != nil }
        if genZoomRoutes { return genZoomable }
        if screen == .trainer { return trainer.stagePath != nil }
        if screen == .atlas {
            return atlas.map { !$0.graph.nodes.isEmpty } ?? false
        }
        // The Prompt Editor's stage is a small view, fitted.
        guard screen == .editor && stageVisible && !promptImmersive else {
            return false
        }
        if stage.video != nil {
            return stage.clip == nil && !stageIsAudio && stage.zoom != nil
        }
        return stage.a != nil && !stage.showsMotion
    }

    /// Zoom the stage.
    func zoom(_ step: ZoomStep) {
        func apply(_ v: inout ViewerState) {
            switch step {
            case .zoomOut: v.zoomOutRequest += 1
            case .actualSize: v.actualSizeRequest += 1
            case .fit: v.fitRequest += 1
            case .zoomIn: v.zoomInRequest += 1
            }
        }
        // The trainer's stage has a zoom of its own; the Atlas's graph;
        // the Gen stage's; two pictures compared there, its canvas's.
        if genCompareShown {
            apply(&genViewer)
            return
        }
        if genZoomRoutes {
            genZoomStep(step)
            return
        }
        if screen == .trainer {
            trainer.zoom(step)
            return
        }
        if screen == .atlas {
            switch step {
            case .zoomOut: atlasZoom(by: 1 / 1.25)
            case .actualSize: setAtlasZoom(1)
            case .fit: atlasFit()
            case .zoomIn: atlasZoom(by: 1.25)
            }
            return
        }
        apply(&stage)
    }

    /// The light bulb: the whole app light or dark, whatever the
    /// system's setting -- to proof an image against a light or a dark
    /// ground. `animated` (the bulb itself): the windows fade from one to
    /// the other over two seconds, the ground darkening or lightening
    /// gradually -- a crossfade Core Animation draws of everything they
    /// show (the window's frame view's layer: title bar, glass and stage
    /// too), the new look live under it.
    func setAppearance(dark: Bool, animated: Bool = false) {
        if animated {
            for w in NSApp.windows where w.isVisible {
                guard let layer = w.contentView?.superview?.layer
                    ?? w.contentView?.layer else { continue }
                let fade = CATransition()
                fade.type = .fade
                fade.duration = 2 * Self.animationScale
                fade.timingFunction = CAMediaTimingFunction(
                    name: .easeInEaseOut)
                layer.add(fade, forKey: kCATransition)
            }
        }
        NSApp.appearance = NSAppearance(named: dark ? .darkAqua : .aqua)
        // What Last Used opens in (launchAppearance).
        Self.keep(dark ? "dark" : "light", as: "appearance.last")
    }

    /// The app shows dark now.
    var appearsDark: Bool {
        NSApp.effectiveAppearance.bestMatch(from: [.darkAqua, .aqua])
            == .darkAqua
    }

    /// What share and the inspector act on: the result on the stage.
    var currentAsset: AssetDTO? {
        stageAssetId.flatMap { id in asset(id: id) }
    }

    /// Simple mode's result as shown, when it is adjusted: sharing and
    /// saving take the adjustments with them.
    private var adjustedResult: CGImage? {
        guard !adjustments.isIdentity || !crop.isIdentity,
              stageOriginal != nil,
              let shown = currentImage else { return nil }
        return cropped(shown, crop)
    }

    /// A file name for the image on screen: the asset's name (a prompt,
    /// for a result), made safe, with the extension it will be saved as.
    var exportFileName: String {
        guard let asset = currentAsset else { return "Valtz.png" }
        let ext = currentAdjusted && asset.kind == "image" ? "png"
            : (asset.url?.pathExtension.isEmpty == false
               ? asset.url!.pathExtension : "png")
        var base = asset.name
            .components(separatedBy: CharacterSet(charactersIn: "/:\\"))
            .joined(separator: "-")
            .trimmingCharacters(in: .whitespacesAndNewlines)
        if base.count > 80 { base = String(base.prefix(80)) }
        return (base.isEmpty ? "Valtz" : base) + "." + ext
    }

    /// The file a drag from the stage carries: the asset's own, or --
    /// adjusted -- a PNG of what is shown, in the temporary directory.
    /// Its own file is the asset's, so a drag into the prompt finds it.
    func shownFile() -> URL? {
        guard let url = currentAsset?.url else { return nil }
        guard let img = adjustedResult else { return url }
        let dir = Self.shareRoot
        try? FileManager.default.createDirectory(
            at: dir, withIntermediateDirectories: true)
        let out = dir.appendingPathComponent(exportFileName)
        guard Self.writePNG(img, to: out) else { return nil }
        core?.stampFile(out.path, project: projectId,
                        asset: currentAsset?.id)
        return out
    }

    /// What is on the stage can be saved, shared and dragged out: an
    /// asset with a file, or a COMPOSITION, which the core draws. A
    /// composition is handed a stand-in file -- its bottom-most picture
    /// or clip -- and one of markups alone has none: its export was greyed
    /// (2026-10-15), though the core draws it as any other.
    var canExportStage: Bool {
        guard let a = currentAsset else { return false }
        return a.url != nil || a.isComposition
    }

    /// A file to hand the share sheet: what is shown -- a stack
    /// flattened, an adjusted picture as a PNG -- named as Save… names
    /// it. Not the blob itself: its name is its hash. A linked original
    /// has its own name, and may be large: it goes as it is.
    func shareableFile() -> URL? {
        guard let a = currentAsset else { return nil }
        if stageComposed { return flattenedFile() }
        guard let url = a.url else { return nil }
        if adjustedResult != nil || a.linked { return shownFile() }
        let dir = Self.shareRoot
        try? FileManager.default.createDirectory(
            at: dir, withIntermediateDirectories: true)
        let out = dir.appendingPathComponent(exportFileName)
        try? FileManager.default.removeItem(at: out)
        // A clone on APFS: no bytes copied.
        guard (try? FileManager.default.copyItem(at: url, to: out)) != nil
        else { return url }
        // A picture names its writer, its chunks rewritten beside the
        // blob. A clip or a sound goes as made: stamping it would rewrite
        // the whole file here, on the main thread, as the sheet opens.
        if a.kind == "image" {
            core?.stampFile(out.path, project: projectId, asset: a.id)
        }
        return out
    }

    /// The picture Save… would write, as shown -- for the save panel's
    /// estimate of a JPEG's size.
    var savedPicture: CGImage? {
        guard currentAsset?.kind == "image" else { return nil }
        if let img = adjustedResult { return img }
        // As composed (a composition of markups has no file to read).
        if stageOriginal != nil || stageComposed, let shown = currentImage {
            return shown
        }
        guard let url = currentAsset?.url,
              let src = CGImageSourceCreateWithURL(url as CFURL, nil)
        else { return nil }
        return CGImageSourceCreateImageAtIndex(src, 0, nil)
    }

    /// Save the image on screen (adjusted, if it is) to `dest`.
    /// The picture on screen carries adjustments (its modifier, or the
    /// panel's values on the stage): a file made from it applies them.
    var currentAdjusted: Bool {
        guard let a = currentAsset else { return false }
        // A trimmed sound: its own file is all of it.
        if a.kind == "audio" { return !a.trim.isIdentity }
        // A trimmed clip, or one with a look: its own file would be the
        // whole of it, as made.
        if a.kind == "video" {
            return !a.trim.isIdentity || !a.adjustKeys.isIdentity
                || !a.cropKeys.isIdentity
        }
        guard a.kind == "image" else { return false }
        // A stack's own file is only its bottom layer.
        if !(a.layers ?? []).isEmpty { return true }
        if stageOriginal != nil, a.id == stageAssetId {
            return !adjustments.isIdentity || !crop.isIdentity
        }
        return !a.adjustments.isIdentity || !a.crop.isIdentity
    }

    /// How long the clip or sound on the stage runs, as exported -- a
    /// timeline's length, else the file's (for a bitrate's file size).
    /// The movie's frame as Save… writes it: what an H.264 level must
    /// hold (VideoEncodingRows greys the levels too small for it).
    var exportFrame: (width: Int, height: Int)? {
        guard let a = currentAsset, a.kind == "video" else { return nil }
        let s = canvasSize(of: a)
        return s.width > 0 && s.height > 0 ? s : nil
    }

    var exportSeconds: Double? {
        guard let a = currentAsset else { return nil }
        if a.isTimeline, let n = a.timeline ?? a.length,
           let r = a.compositionRate {
            return Double(n) / r.fps
        }
        return a.info?.seconds
    }

    /// What Save… offers for the image or video on screen: its own file
    /// and the exports for its kind. An adjusted picture's own file would
    /// drop its adjustments, so it offers the exports only -- they apply
    /// them as the file is made.
    var exportChoices: [ExportChoice] {
        guard let a = currentAsset,
              ["image", "video", "audio"].contains(a.kind) else { return [] }
        let exports = ExportChoice.allCases.filter {
            $0 != .original && $0.kind == a.kind
        }
        return currentAdjusted ? exports : [.original] + exports
    }

    /// Save…'s name for what is on the stage: "Save Audio…", "Save
    /// Video…" or "Save Image…" -- and its panel's title.
    /// The File menu's export of what is on the stage (Save is the
    /// project's).
    var saveItemTitle: String {
        switch currentAsset?.kind {
        case "audio": String(localized: "Export Audio…")
        case "video": String(localized: "Export Video…")
        default: String(localized: "Export Image…")
        }
    }

    var savePanelTitle: String {
        switch currentAsset?.kind {
        case "audio": String(localized: "Save Audio")
        case "video": String(localized: "Save Video")
        default: String(localized: "Save Image")
        }
    }

    /// What the save panel's Prompt and Seed would write for what is on
    /// the stage: the one generation it shows (the core's made_from), nil
    /// for none or several -- a picture's or a clip's only.
    var exportMadeFrom: MadeFrom? {
        guard let core, let projectId, let a = currentAsset,
              ["image", "video"].contains(a.kind) else { return nil }
        return core.madeFrom(project: projectId, asset: a.id)
    }

    /// Save the image or video on screen to `dest`: its own file (or what
    /// is shown, adjusted), or exported as `choice` -- a job; the banner
    /// says when it is saved. `quality`: a JPEG's, 1...100.
    /// `promptAndSeed`: the one generation it shows written in the file's
    /// description and comment (made_from) -- an export's, or a picture's
    /// own file stamped after its copy.
    func save(to dest: URL, as choice: ExportChoice, quality: Int? = nil,
              video: [String: Any]? = nil, promptAndSeed: Bool = false) {
        guard choice != .original, let asset = currentAsset else {
            saveCurrent(to: dest, promptAndSeed: promptAndSeed)
            return
        }
        // The export reads the modifiers from the project: the panels'
        // latest values first -- a clip's keyed look and marks too (a crop
        // changed just before was exported without it).
        flushPanels()
        export(asset, to: dest, as: choice, quality: quality, video: video,
               promptAndSeed: promptAndSeed, showOnStage: true)
    }

    /// `asset` exported to `dest` as `choice` -- a job of the export lane,
    /// its row in Assets -- shown on the stage as it goes where it is a
    /// clip the stage could show (`showOnStage`); the Atlas's Export too.
    func export(_ asset: AssetDTO, to dest: URL, as choice: ExportChoice,
                quality: Int? = nil, video: [String: Any]? = nil,
                promptAndSeed: Bool = false, showOnStage: Bool = false) {
        guard let core, let projectId else { return }
        var request: [String: Any] = [
            "project": projectId, "asset": asset.id,
            "format": choice.rawValue, "path": dest.path,
        ]
        if choice == .jpeg, let quality { request["quality"] = quality }
        if choice.video, let video { request["video"] = video }
        if promptAndSeed { request["prompt_and_seed"] = true }
        let r = core.exportAsset(request)
        guard r.ok, let job = r.job else {
            flash(r.message, level: .error)
            return
        }
        exportJobs[job] = dest
        reloadTasks()
        // A clip's export is long: it shows on the stage as it goes --
        // when it runs now (first among the exports: they run beside the
        // generations) and the stage watches no generation; else its row
        // in Assets shows it (a click there puts it on the stage).
        let first = tasks.first { $0.job == job }.map { $0.position == 0 }
            ?? tasks.isEmpty
        if showOnStage, asset.kind == "video", first,
           generationJob == nil {
            withAnimation(Self.motion) {
                exportShow = ExportShow(job: job,
                                        file: dest.lastPathComponent)
            }
        }
    }

    func saveCurrent(to dest: URL, promptAndSeed: Bool = false) {
        guard let a = currentAsset, let src = a.url else { return }
        let fm = FileManager.default
        try? fm.removeItem(at: dest)
        let ok = (try? fm.copyItem(at: src, to: dest)) != nil
        if !ok {
            flash(String(localized: "Could not save \(dest.lastPathComponent)"), level: .error)
            return
        }
        // A picture's own file with its prompt and seed: its metadata
        // rewritten beside the pixels' bytes (a clip's is not offered --
        // its whole file would be written again here).
        if promptAndSeed, a.kind == "image", let projectId {
            core?.stampFile(dest.path, project: projectId, asset: a.id,
                            promptAndSeed: true)
        }
    }

    nonisolated static func writePNG(_ img: CGImage, to url: URL) -> Bool {
        guard let dst = CGImageDestinationCreateWithURL(
            url as CFURL, "public.png" as CFString, 1, nil) else {
            return false
        }
        CGImageDestinationAddImage(dst, img, nil)
        return CGImageDestinationFinalize(dst)
    }

    /// Search, in simple mode: the matching rows of the composer's cards
    /// are marked, and the card with the most of them opens (the one
    /// that was open comes back when the search is cleared). The prompt
    /// marks its own matches (PromptEditor).
    func searchChanged() {
        let q = searchText.trimmingCharacters(in: .whitespaces)
        guard searchTarget == .ui else {
            // The editor's settings no longer lit: the card the search
            // opened shut again.
            if !searchHits.isEmpty { searchHits = [] }
            if searchOpenedPanel {
                withAnimation(Self.motion) { openPanel = panelBeforeSearch }
                searchOpenedPanel = false
            }
            setSearchMatches(q.isEmpty ? [] : searchTarget == .layers
                                 ? layerSearchMatches(q)
                                 : searchTarget == .atlas
                                 ? atlasSearchMatches(q)
                                 : assetSearchMatches(q),
                             keep: nil)
            revealSearchMatch()
            return
        }
        let hits = !q.isEmpty ? SettingsRow.matching(q, in: self) : []
        searchHits = Set(hits.map(\.id))
        setSearchMatches(hits.map(\.id), keep: nil)
        // The card with the most matches; the generation card on a tie.
        // A row always in view (the modality tab) opens none.
        let want: ComposerPanel? = !hits.contains { $0.panel != nil } ? nil
            : [ComposerPanel.generate, .adjust, .crop, .trim,
               .audio].max { a, b in
                hits.filter { $0.panel == a }.count
                    < hits.filter { $0.panel == b }.count
            }
        withAnimation(Self.motion) {
            if let want {
                if !searchOpenedPanel {
                    panelBeforeSearch = openPanel
                    searchOpenedPanel = true
                }
                openPanel = want
            } else if searchOpenedPanel {
                openPanel = panelBeforeSearch
                searchOpenedPanel = false
            }
        }
    }

    /// The search's matches, the current one `keep` where it is among
    /// them (else the first).
    private func setSearchMatches(_ ids: [String], keep: String?) {
        searchMatches = ids
        searchMatchSet = Set(ids)
        searchIndex = keep.flatMap { k in ids.firstIndex(of: k) } ?? 0
    }

    /// The search looks through `t` now.
    func setSearchTarget(_ t: SearchTarget) {
        guard t != searchTarget else { return }
        searchTarget = t
        searchChanged()
    }

    /// The next match (‹ › and Return / ⇧Return), round from the last to
    /// the first.
    func stepSearch(_ by: Int) {
        guard !searchMatches.isEmpty else { return }
        let n = searchMatches.count
        searchIndex = ((searchIndex + by) % n + n) % n
        revealSearchMatch()
    }

    /// How a settings row is lit by the search: found, or the current one.
    func searchLevel(_ id: String) -> SearchLevel {
        guard searchTarget == .ui, searchHits.contains(id) else {
            return .none
        }
        return id == searchCurrentId ? .current : .hit
    }

    /// How a layer's or an asset's row is lit by the search.
    func searchLevel(_ id: String, _ t: SearchTarget) -> SearchLevel {
        guard searchTarget == t, searchMatchSet.contains(id) else {
            return .none
        }
        return id == searchCurrentId ? .current : .hit
    }

    /// Found again where what it looks through changed -- the layers, the
    /// assets -- the current one kept where it still is.
    func refreshSearch() {
        let q = searchText.trimmingCharacters(in: .whitespaces)
        guard searchTarget != .ui, !q.isEmpty else { return }
        setSearchMatches(searchTarget == .layers ? layerSearchMatches(q)
                         : searchTarget == .atlas ? atlasSearchMatches(q)
                         : assetSearchMatches(q),
                         keep: searchCurrentId)
    }

    /// What the search looks through changing: the stage's layers, by name
    /// and folder, or Assets.
    var searchSourceKey: String {
        switch searchTarget {
        case .ui: return ""
        case .layers:
            let s = stageStack
            return (s?.id ?? "") + (s?.layerStack.map {
                $0.id + "\u{1}" + $0.title + "\u{1}" + ($0.folder ?? "")
            }.joined(separator: "\u{2}") ?? "")
        case .assets:
            return listedAssets.map { $0.id + "\u{1}" + $0.name }
                .joined(separator: "\u{2}")
        case .atlas:
            return (atlas?.graph.nodes.map(\.id) ?? [])
                .joined(separator: "\u{2}")
                + listedAssets.map { $0.id + "\u{1}" + $0.name }
                    .joined(separator: "\u{2}")
        }
    }

    /// The layers whose name, what they show or their folder's name has
    /// every word: top first, as the timeline lists them.
    private func layerSearchMatches(_ q: String) -> [String] {
        let words = Self.filterWords(q)
        return (stageStack?.layerStack ?? []).reversed().filter { l in
            Self.matches(words, in: [l.title, source(of: l)?.name,
                                     l.folder.map(layerFolderName)])
        }.map(\.id)
    }

    /// The assets whose name has every word, in Assets' order: each
    /// folder's, then those in none.
    private func assetSearchMatches(_ q: String) -> [String] {
        let words = Self.filterWords(q)
        let found = listedAssets.filter { Self.matches(words, in: [$0.name]) }
        var out: [String] = []
        for f in assetFolders {
            out += found.filter { $0.folder == f.id }.map(\.id)
        }
        out += found.filter { ($0.folder ?? "").isEmpty }.map(\.id)
        return out
    }

    /// The current match shown: a settings row's card opened; a layer's
    /// timeline in the prompt's place, its folder opened, the row in
    /// sight; an asset's Assets shown, its folder opened, in sight.
    func revealSearchMatch() {
        guard let id = searchCurrentId else { return }
        switch searchTarget {
        case .ui:
            let row = SettingsRow.matching(
                searchText.trimmingCharacters(in: .whitespaces), in: self)
                .first { $0.id == id }
            guard let p = row?.panel, p != openPanel else { return }
            withAnimation(Self.motion) {
                if !searchOpenedPanel {
                    panelBeforeSearch = openPanel
                    searchOpenedPanel = true
                }
                openPanel = p
            }
        case .layers:
            if !timelineOpen && timelineAvailable { showTimeline(true) }
            if let l = stageStack?.layerStack.first(where: { $0.id == id }),
               let f = l.folder, isFolderFolded(f) {
                toggleFolderFolded(f)
            }
        case .assets:
            if let f = asset(id: id)?.folder, closedFolders.contains(f) {
                closedFolders.remove(f)
            }
            if !inspectorOpen || inspectorTab != .assets {
                withAnimation(Self.motion) {
                    inspectorOpen = true
                    inspectorTab = .assets
                }
            }
            assetScrollTarget = id
            assetScrollCount += 1
        case .atlas:
            atlasReveal(id)
        }
    }

    nonisolated private static let animals = [
        "axolotl", "badger", "capybara", "dormouse", "egret", "fennec",
        "gecko", "heron", "ibis", "jackal", "kestrel", "lemur", "lynx",
        "manatee", "marten", "narwhal", "ocelot", "okapi", "otter",
        "pangolin", "puffin", "quokka", "quail", "raccoon", "salamander",
        "tapir", "toucan", "urchin", "vole", "walrus", "wombat", "yak",
        "zebra", "meerkat", "koala", "bison", "crane", "dingo", "gibbon",
        "hedgehog",
    ]

    /// Decode with ImageIO, keeping the file's color space (so wide-gamut
    /// and HDR stills display correctly) rather than forcing sRGB.
    /// A still as it DISPLAYS: turned by its EXIF orientation, as the core
    /// turns a picture it feeds a model (media/model-input.mm) -- or a
    /// turned photo would not line up with what was made from it.
    /// A small copy of a picture file, its long edge `maxPixels`.
    nonisolated static func thumbnailImage(_ url: URL,
                                           maxPixels: Int) -> CGImage? {
        guard let src = CGImageSourceCreateWithURL(url as CFURL, nil) else {
            return nil
        }
        return CGImageSourceCreateThumbnailAtIndex(src, 0, [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceThumbnailMaxPixelSize: maxPixels,
        ] as CFDictionary)
    }

    nonisolated static func loadImage(_ url: URL) -> CGImage? {
        guard let src = CGImageSourceCreateWithURL(url as CFURL, nil) else {
            return nil
        }
        let props = CGImageSourceCopyPropertiesAtIndex(src, 0, nil)
            as? [CFString: Any]
        let orientation = (props?[kCGImagePropertyOrientation] as? NSNumber)?
            .intValue ?? 1
        if orientation != 1,
           let w = props?[kCGImagePropertyPixelWidth] as? Int,
           let h = props?[kCGImagePropertyPixelHeight] as? Int {
            // The thumbnail path turns it; at the full size it is the
            // whole picture.
            let opts: [CFString: Any] = [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceCreateThumbnailWithTransform: true,
                kCGImageSourceThumbnailMaxPixelSize: max(w, h),
                kCGImageSourceShouldCacheImmediately: true,
                kCGImageSourceShouldAllowFloat: true,
            ]
            if let img = CGImageSourceCreateThumbnailAtIndex(
                src, 0, opts as CFDictionary) {
                return img
            }
        }
        let opts: [CFString: Any] = [
            kCGImageSourceShouldCacheImmediately: true,
            // OpenEXR and other float stills stay float -- values above
            // 1 included -- for the canvas's extended dynamic range,
            // instead of being tone-mapped into 8 or 16 bits.
            kCGImageSourceShouldAllowFloat: true,
        ]
        return CGImageSourceCreateImageAtIndex(src, 0, opts as CFDictionary)
    }

    // MARK: - Events

    func handle(_ ev: CoreEvent) {
        let p = ev.payload
        // Another window's project's job: its own (a job in no project --
        // a download -- is every window's).
        if ev.kind.hasPrefix("job."), let pid = p["project"] as? String,
           !pid.isEmpty, pid != projectId {
            return
        }
        if ev.kind.hasPrefix("job."), trainer.training {
            trainer.handle(ev)
        }
        if ev.kind.hasPrefix("fleet.") || ev.kind == "job.runner" {
            handleFleet(ev)
            return
        }
        switch ev.kind {
        case "log":
            note(p["level"] as? String ?? "info",
                 "\(p["category"] as? String ?? ""): "
                     + "\(p["message"] as? String ?? "")")
        case "assets.changed":
            reloadAssets()
            // Beats or bookmarks attached, taken off, or made (DESIGN
            // §4v, §4w): the timeline's layers have them through the
            // stack's plan.
            let reason = p["reason"] as? String ?? ""
            let built = reason == "built"
                ? asset(id: p["asset"] as? String ?? "") : nil
            if clipOnStage, reason == "beats" || reason == "bookmarks"
                || built?.isBeats == true
                || built?.givesBookmarks == true {
                refreshStackPlan()
            }
        case "project.changed":
            documentChanged(p)
        case "project.renamed":
            if p["project"] as? String == projectId {
                projectName = p["name"] as? String ?? projectName
                projectPath = p["path"] as? String ?? projectPath
            }
        case "history.changed":
            reloadHistory()
        case "models.changed":
            refreshMachine()
        case "locations.changed":
            if let core {
                paths = DTO.decode(PathsInfo.self, core.pathsJSON())
            }
            refreshLocations()
        case "job.queued":
            if let job = ev.job {
                jobs[job] = JobInfo(title: p["title"] as? String ?? "",
                                    purpose: p["purpose"] as? String ?? "",
                                    state: "queued", progress: 0,
                                    model: p["model"] as? String ?? "",
                                    project: p["project"] as? String ?? "")
            }
            if p["purpose"] as? String == "build"
                || p["purpose"] as? String == "export" {
                reloadTasks()
            }
            // A model on its way: the model field offers it (a job asked
            // of it waits for the download), Auto may pick it.
            if p["purpose"] as? String == "download" {
                refreshRunnable()
            }
            // A generation's prompt, captured: the box's words are it now
            // (the next Start keeps it for the same words).
            if ev.job == lastBegun, let id = p["asset"] as? String {
                reloadAssets()
                if let pa = asset(id: id)?
                    .promptInput {
                    promptAssetId = pa
                }
            }
        case "job.started":
            if let job = ev.job {
                jobs[job]?.state = "running"
                jobs[job]?.started = .now
                // A task's clock starts as it leaves the queue.
                if taskContexts[job] != nil {
                    taskContexts[job]?.started = .now
                    if job == generationJob { generationStarted = .now }
                }
                if !tasks.isEmpty { reloadTasks() }
                // Following the queue: the next generation as it begins,
                // the one before it done.
                if followsQueue, job != generationJob,
                   taskContexts[job].map({ !$0.agents }) == true,
                   generationJob.map({ jobs[$0]?.state != "running" })
                       ?? true {
                    watchTask(job)
                }
                // Following the agent: its shot as it begins.
                if agent != nil { followAgentShots() }
            }
        case "job.progress":
            guard let job = ev.job else { break }
            if let prog = p["progress"] as? Double, prog >= 0 {
                jobs[job]?.progress = prog
            }
            if let phase = JobPhase(p), jobs[job]?.phase != phase {
                jobs[job]?.phase = phase
                // Refining after the preview: the preview's last frames
                // stay on the stage, said to be refined, step by step.
                if job == generationJob, phase.phase == "refine",
                   phase.steps > 0, stage.clip != nil || stage.a != nil,
                   stage.clip?.draft != true {
                    let d = String(phase.step), n = String(phase.steps)
                    stage.aLabel = String(localized: "Refining · step \(d) of \(n)")
                }
                if let left = phase.left { estimateEnd(job, in: left) }
                if job == exportShow?.job, let left = phase.left {
                    exportShow?.ends = Date.now.addingTimeInterval(left)
                }
            }
        case "job.preview":
            guard let job = ev.job else { break }
            // A regenerated clip's decoded draft holds the stage until the
            // result: a TAE step arriving after it is older.
            let draft = p["draft"] as? Bool ?? false
            if !draft, taskContexts[job]?.clip?.draft == true { break }
            if let prog = p["progress"] as? Double, prog >= 0 {
                jobs[job]?.progress = prog
            }
            if job == exportShow?.job, let img = ev.image {
                exportShow?.preview = img
            }
            // A batch's mosaic: kept whole, cut into its pictures' tiles.
            if let m = p["mosaic"] as? [String: Any], let img = ev.image {
                batchPreviews[job, default: BatchPreview()]
                    .take(mosaic: img, m)
            } else if let i = p["batch_index"] as? Int, let img = ev.image {
                // A serial batch's: the picture being made, its own.
                batchPreviews[job, default: BatchPreview()].pictures[i] = img
            }
            // A task's latest frame, kept for when it is watched (the
            // last only: a clip's is the whole clip, every step).
            if taskContexts[job] != nil, let img = ev.image {
                let step = p["step"] as? Int ?? 0
                if let a = tasks.first(where: { $0.job == job })?.asset,
                   !a.isEmpty {
                    taskThumbs[a] = img
                    taskClips[a] = ev.clip.isEmpty ? nil : PreviewClip(
                        frames: ev.clip, fps: p["fps"] as? Double ?? 24,
                        step: step, draft: draft)
                }
                taskContexts[job]?.step = step
                taskContexts[job]?.steps = p["steps"] as? Int ?? 0
                taskContexts[job]?.refineSteps =
                    p["refine_steps"] as? Int ?? 0
                if ev.clip.isEmpty {
                    taskContexts[job]?.preview = img
                    taskContexts[job]?.clip = nil
                } else {
                    taskContexts[job]?.clip = PreviewClip(
                        frames: ev.clip, fps: p["fps"] as? Double ?? 24,
                        step: step, draft: draft)
                }
            }
            if job == generationJob, let ctx = taskContexts[job] {
                liveStep = ctx.step
                liveSteps = ctx.steps
                liveRefineSteps = ctx.refineSteps
                if let clip = ctx.clip {
                    showLiveClip(clip)
                } else if let img = ctx.preview {
                    showLive(img)
                }
            }
        // An MCP client at work on this window's project: said on the
        // screen, for a person looking at Valtz (DESIGN §9e).
        case "mcp.connected", "mcp.call":
            guard (p["project"] as? String) == projectId else { break }
            let client = p["client"] as? String
                ?? String(localized: "An agent")
            let title = p["title"] as? String ?? ""
            if ev.kind == "mcp.connected" {
                flash(String(localized: "\(client) connected over MCP"),
                      level: .info)
            } else if p["asks"] as? Bool == true {
                flash(String(localized: "\(client) asks to \(title): answer in the Agent chat"),
                      level: .warning)
            } else {
                flash(String(localized: "\(client): \(title)…"),
                      level: .info)
            }
        case "agent.changed":
            if (p["agent"] as? String) == agent?.agent {
                reloadAgent()
            } else if let id = p["agent"] as? String {
                reloadAgentTab(session: id)
            }
        case "agent.speed":
            if let id = p["agent"] as? String,
               let sp = DTO.decode(AgentLiveSpeed.self, p["speed"]) {
                agentLiveSpeed[id] = sp
            }
        case "agent.thinking":
            if (p["agent"] as? String) == agent?.agent {
                agentThinking += p["text"] as? String ?? ""
            }
        case "agent.text":
            if (p["agent"] as? String) == agent?.agent {
                agentWriting += p["text"] as? String ?? ""
            } else if let id = p["agent"] as? String {
                agentTabWrote(session: id, p["text"] as? String ?? "")
            }
        case "assist.partial":
            if ev.job == enhanceJob {
                enhanceDraft = p["prompt"] as? String ?? enhanceDraft
            }
        case "assist.enhanced":
            if ev.job == enhanceJob {
                let e = EnhancedPrompt(
                    prompt: p["prompt"] as? String ?? "",
                    negative: p["negative"] as? String ?? "",
                    title: p["title"] as? String ?? "",
                    aspect: p["aspect"] as? String ?? "",
                    follow: p["follow"] as? String ?? "",
                    model: enhanceFor,
                    stats: DTO.decode(AgentTurnStats.self, p["stats"]))
                if enhanceHere {
                    withAnimation(Self.motion) { enhanced = e }
                } else if let i = promptTabs.firstIndex(where: {
                    $0.id == enhanceTab }) {
                    // Written for a tab not open now: it waits there.
                    promptTabs[i].enhanced = e
                }
            }
        case "assist.intent":
            // Asked as the prompt is typed: the window in front's.
            guard EditorWindows.shared.owner(of: nil) === self else { break }
            intent = IntentInfo(
                intent: p["intent"] as? String ?? "unknown",
                confidence: p["confidence"] as? Double ?? 0,
                fromModel: p["from_model"] as? Bool ?? false)
        case "job.finished", "job.failed", "job.cancelled":
            finish(ev)
        default:
            break
        }
    }

    private func showLive(_ img: CGImage) {
        // The live frame takes the stage from the picture to edit (and
        // from any render of its adjustments still on its way).
        adjustTask?.cancel()
        stage.a = img
        stage.video = nil
        stage.clip = nil
        stage.aLabel = liveStepLabel
        stageBaseURL = nil
        stageBaseOriginal = nil
        stageBeforeBase = nil
        if !stageVisible {
            // The first frame: the icon gives way to the result card.
            liveFitPending = false
            stage.fitRequest += 1
            withAnimation(Self.motion) { stageVisible = true }
        } else {
            fitLiveOnce()
        }
    }

    /// The watched task's first frame on a stage already showing
    /// something: fitted, as a preview opened is.
    func fitLiveOnce() {
        guard liveFitPending else { return }
        liveFitPending = false
        stage.fitRequest += 1
    }

    /// A video's live preview: the whole clip as the model has it at this
    /// step, looped on the stage; the next step replaces it. After the
    /// last step the real decoders run (picture and sound): the progress
    /// caption says so.
    private func showLiveClip(_ clip: PreviewClip) {
        adjustTask?.cancel()
        stage.a = clip.frames.first   // the layout's shape, and a poster
        stage.clip = clip
        stage.video = nil
        stage.b = nil
        stage.bLabel = ""
        stage.mode = .a
        stage.aLabel = clip.draft
            ? String(localized: "Low resolution pass")
            : liveStepLabel
        stageBaseURL = nil
        stageBaseOriginal = nil
        stageBeforeBase = nil
        stageOriginal = nil
        if !stageVisible {
            liveFitPending = false
            stage.fitRequest += 1
            withAnimation(Self.motion) { stageVisible = true }
        } else {
            fitLiveOnce()
        }
    }

    private func finish(_ ev: CoreEvent) {
        guard let job = ev.job else { return }
        let state = String(ev.kind.dropFirst(4))
        jobs[job]?.state = state
        jobs[job]?.phase = nil
        if !tasks.isEmpty || taskContexts[job] != nil { reloadTasks() }
        if state == "finished" { jobs[job]?.progress = 1 }
        // Links checked: an original found missing writes nothing.
        if jobs[job]?.purpose == "refresh-links" { reloadAssets(force: true) }
        // A download ended -- stopped as asked, or not: its row is itself
        // again.
        if let j = jobs[job], j.purpose == "download", !j.model.isEmpty {
            downloadStopping[j.model] = nil
        }
        // A folder moved (Settings › General › Storage): where things are
        // now; a failure said in Settings, where it was asked.
        if jobs[job]?.purpose == "relocate" { relocationEnded(ev) }
        // A compress done: what it freed, under its row.
        if state == "finished", let j = jobs[job], j.purpose == "compress",
           !j.model.isEmpty {
            let bits = ev.payload["bits"] as? Int ?? 0
            let freed = Int64(ev.payload["freed"] as? Int ?? 0)
                .formatted(.byteCount(style: .file))
            compressNotes[j.model] = .init(
                level: "info",
                text: ev.payload["kept_original"] as? Bool == true
                    ? String(localized: "Compressed to \(String(bits))-bit, the original kept beside it: the copy is in use. Choose which to keep in the compress menu.")
                    : String(localized: "Compressed to \(String(bits))-bit: \(freed) freed."))
        }
        if ev.kind == "job.failed" {
            let msg = L10n.coreMessage(ev.payload)
            note("error", msg)
            // A download's failure stays under its row in Capabilities,
            // and a compress's.
            if let j = jobs[job], j.purpose == "download", !j.model.isEmpty {
                downloadFailures[j.model] = msg
            }
            if let j = jobs[job], j.purpose == "compress", !j.model.isEmpty {
                compressNotes[j.model] = .init(level: "error", text: msg)
            }
            // Refused for memory: its numbers and what to change stay over
            // the prompt, rather than a line that goes in six seconds.
            let task = taskContexts[job] != nil
            if taskContexts[job]?.agents == true
                || (taskContexts[job]?.program == true
                    && taskContexts[job]?.asked == false) {
                // The agent's shot, a session's program: the agent's to
                // tell, its step says it.
            } else if job == generationJob || job == upscaleJob,
               let f = MemoryFailure(ev.payload, message: msg) {
                withAnimation(Self.motion) { memoryFailure = f }
            } else if task && job != generationJob {
                // A task not watched: whose it was, and why.
                let title = jobs[job]?.title ?? ""
                flash(title.isEmpty ? msg
                      : String(localized: "\(title): \(msg)"), level: .error)
            } else if job == generationJob || job == enhanceJob
                || job == upscaleJob || job == interpolateJob
                || exportJobs[job] != nil {
                flash(msg, level: .error)
            }
        }
        // An interpolation ended: its layer shows the clip at its new
        // rate (the core swapped it; its look as it was).
        if job == interpolateJob {
            withAnimation(Self.motion) { interpolateJob = nil }
            if ev.kind == "job.finished" {
                syncAfterHistory()
                flash(String(localized: "Interpolated: the layer shows its clip with the frames in between made"))
            }
        }
        // An upscale ended: its layer shows the result (the core swapped
        // it), its scale divided by as much.
        if job == upscaleJob {
            withAnimation(Self.motion) { upscaleJob = nil }
            if ev.kind == "job.finished" {
                // The core swapped the layer's source and divided its
                // scale: the panels take the layer as it now is, writing
                // nothing back. Saved first (selectLayer did), the panel's
                // old scale went back over the new clip -- shown right on
                // the stage, exported twice its size from a corner.
                syncAfterHistory()
                flash(String(localized: "Upscaled: the layer shows the result at its own pixels"))
            } else if ev.kind == "job.cancelled" {
                flash(String(localized: "Upscale stopped"))
            }
        }
        if let dest = exportJobs.removeValue(forKey: job),
           ev.kind == "job.finished" {
            // A still's pages: a file each, numbered beside the name.
            if let paths = ev.payload["paths"] as? [String],
               paths.count > 1 {
                let n = String(paths.count)
                let first = (paths.first as NSString?)?.lastPathComponent
                    ?? dest.lastPathComponent
                flash(String(localized: "Saved \(n) pages, from \(first)"))
            } else {
                flash(String(localized: "Saved \(dest.lastPathComponent)"))
            }
        }
        if job == exportShow?.job {
            withAnimation(Self.motion) { exportShow = nil }
            if ev.kind == "job.cancelled" {
                flash(String(localized: "Export stopped"))
            }
        }
        if job == enhanceJob {
            withAnimation(Self.motion) {
                enhanceJob = nil
                enhanceTab = nil
                enhanceDraft = ""
            }
        }
        // A PROGRAM drawn (DESIGN §4t): in Assets already, viewed as it
        // lands -- watched, or the Procedural tab shown; failed or
        // stopped, the stage back as it was.
        if let ctx = taskContexts[job], ctx.program {
            let watched = job == generationJob
            if !Self.keepsViewState {
                print("snapshot: program-landed job=\(job) \(ev.kind) watched=\(watched) previews=\(ctx.step)/\(ctx.steps) preview=\(ctx.preview.map { "\($0.width)x\($0.height)" } ?? "-")")
            }
            let back = watchReturn.flatMap { asset(id: $0) }
            taskContexts[job] = nil
            if let a = ev.payload["asset"] as? String {
                taskThumbs[a] = nil
                taskClips[a] = nil
            }
            if watched { unwatchTask() }
            reloadAssets()
            if ev.kind == "job.finished",
               watched || activeModality == .procedural,
               let id = ev.payload["asset"] as? String,
               let a = asset(id: id) {
                if viewedAsset == a.id {
                    putOnStage(a)
                    askAutoplay(a.id)
                } else {
                    steerForAgent { viewAsset(a) }
                }
            } else if watched {
                if let back { putOnStage(back) } else { clearStage() }
            }
            return
        }
        // A task Start began: its result placed, watched or not.
        // The agent's shot: laid on its timeline by the core, the stage
        // back there -- or on its next shot, running.
        if taskContexts[job]?.agents == true {
            if job == generationJob { leaveAgentShot() }
            taskContexts[job] = nil
            if let a = ev.payload["asset"] as? String {
                taskThumbs[a] = nil
                taskClips[a] = nil
            }
            followAgentShots()
            return
        }
        guard let ctx = taskContexts.removeValue(forKey: job) else {
            // Watched, whatever it was: the stage lets it go (Stop stayed,
            // its arc going round, a click doing nothing).
            if job == generationJob { unwatchTask() }
            return
        }
        if let a = ev.payload["asset"] as? String {
                taskThumbs[a] = nil
                taskClips[a] = nil
            }
        // Gen's: in the scratch tray already -- nothing lands. Watched by
        // the editor's stage (Start on Gen watches it too), the stage lets
        // it go and shows what it showed before: left watched, Stop stayed
        // after the job ended, its arc going round, and the editor's stage
        // held its last preview under a bar going to and fro.
        if ctx.scratch {
            if job == generationJob {
                let back = watchReturn.flatMap { asset(id: $0) }
                unwatchTask()
                if let back { putOnStage(back) } else { clearStage() }
            }
            batchPreviews[job] = nil
            reloadAssets()
            reloadTasks()
            batchStopped = batchStopped.filter { asset(id: $0) != nil }
            genStage = genStage.filter { asset(id: $0) != nil }
            // Failed or stopped: a tile left being made, its task gone,
            // goes -- nothing will replace it.
            if ev.kind != "job.finished" {
                withAnimation(Self.motion) {
                    genStage.removeAll { id in
                        asset(id: id).map {
                            !$0.isMade && genTask(of: $0.id) == nil
                        } ?? true
                    }
                    if !canGenCompare { genCompare = false }
                }
                genStagePlaceholderSource = genStagePlaceholderSource
                    .filter { genStage.contains($0.key) }
            }
            // A continuation made: on its timeline, and that onto the
            // stage too.
            if ev.kind == "job.finished", let onto = ctx.onto,
               let made = ev.payload["asset"] as? String {
                genContinuationLanded(made, job: job, onto: onto,
                                      offset: ctx.offset)
            }
            // A clip or a sound made: its player, in step with the rest.
            syncGenPlayback()
            return
        }
        let watched = job == generationJob
        if watched {
            withAnimation(Self.motion) { generationJob = nil }
        }
        reloadAssets()
        let asset = (ev.payload["asset"] as? String).flatMap { id in
            asset(id: id)
        }
        // A generation is an asset, raw; it LANDS as a new layer of the
        // composition active at Start -- else in a composition of its own
        // (the project's when there is none) -- one command with it, and
        // that composition is what the stage shows.
        var placed: (doc: AssetDTO, layer: String)?
        // An agent at work holds the project: the result stays in Assets,
        // laid nowhere (Use it once the agent is done).
        if state == "finished", let asset, asset.kind == "refmod" {
            // A RefMod is a reference, not a picture to lay anywhere.
            flash(String(localized: "RefMod “\(asset.name)” made, in Assets: drag it into the prompt's row to use it."))
        } else if state == "finished", let asset, agentHolds {
            flash(String(localized: "“\(asset.name)” is in Assets: the agent is working on this project, so it was not laid on the stage."))
        } else if state == "finished", let asset, let core, let projectId,
           asset.kind == "image" || asset.kind == "video"
               || asset.kind == "audio" {
            var req: [String: Any] = ["asset": asset.id, "join": job]
            if landingFit != .center { req["fit"] = landingFit.rawValue }
            if let onto = ctx.onto {
                req["onto"] = onto
                if let at = ctx.at { req["at"] = at }
                req["offset"] = ctx.offset
                if placesAtEnd(asset.kind) { req["at_end"] = true }
                if asset.kind == "image", picturesOnNewPage {
                    req["new_page"] = true
                }
            } else if ctx.intoProject, let project = projectViews.first {
                // On top of what an earlier result of the queue made the
                // project's (a kind it cannot show: one of its own).
                req["onto"] = project.id
                if placesAtEnd(asset.kind) { req["at_end"] = true }
                if asset.kind == "image", picturesOnNewPage {
                    req["new_page"] = true
                }
            }
            let r = core.assetOp(project: projectId, "place-result", req)
            if r.ok, let view = r["asset"] as? String {
                reloadAssets()
                if let doc = self.asset(id: view) {
                    placed = (doc, r["layer"] as? String ?? "")
                }
            } else if !r.ok {
                note("error", r.message)
            }
        }
        // The second result made: Assets shown, where both are
        // (Settings › General › Generations).
        if state == "finished", revealsResults, let asset,
           asset.isGeneration {
            let made = assets.filter { $0.isGeneration && $0.head > 0 }
                .count
            if made == 2 {
                landingCounts.results += 1
                revealTasks()
            }
        }
        guard watched else {
            // Not watched: the stage stays with what is being done there
            // -- drawn again when that is what the result went into.
            guard let placed else { return }
            if placed.doc.id == stageAssetId, generationJob == nil {
                layersChanged()
                showLandedPage(placed)
                landed(on: placed.doc, layer: placed.layer)
            } else if viewedAsset != nil, viewReturn == nil {
                // An asset viewed while nothing was active -- an empty
                // project's first result on its way: the composition it
                // landed in is what the viewing gives way to. It went back
                // to nothing, and the stage stayed empty (2026-11-01).
                viewReturn = placed.doc.id
            } else if stageBare {
                // Nothing there to stay with -- the viewing ended before it
                // landed: the result takes the stage, as one watched does.
                showLanded(placed, result: asset, state: state, task: ctx)
            }
            return
        }
        if let placed {
            showLanded(placed, result: asset, state: state, task: ctx)
        } else {
            // A clip made, not placed: it plays as Settings say.
            if state == "finished", asset?.kind == "video" {
                landedClip = asset?.id
                askLandedAutoplay(asset?.id)
            }
            finishStage(state: state, asset: asset, task: ctx)
        }
        // Following the queue: the next generation, if it began before
        // this one's end was heard. (Its preview follows as it comes; the
        // result just landed shows till then.)
        if followsQueue, let next = runningGeneration { watchTask(next) }
    }

    /// A result placed as `placed`'s layer, on the stage: the composition
    /// it landed in shown, that layer selected, the timeline opened onto
    /// it as Settings say; a clip played as they say.
    private func showLanded(_ placed: (doc: AssetDTO, layer: String),
                            result: AssetDTO?, state: String,
                            task: TaskContext) {
        if state == "finished", result?.kind == "video" {
            landedClip = placed.doc.id
            askLandedAutoplay(placed.doc.id)
        }
        finishStage(state: "finished", asset: placed.doc, result: result,
                    layer: placed.layer, task: task)
        selectLayer(placed.layer)
        showLandedPage(placed)
        landed(on: placed.doc, layer: placed.layer)
    }

    /// The page a result landed on, on the stage -- a picture given a
    /// page of its own (Settings' On a New Page) is not on the page shown.
    func showLandedPage(_ placed: (doc: AssetDTO, layer: String)) {
        guard placed.doc.id == stageAssetId, let pic = stagePicture,
              pic.isPaged,
              let l = placed.doc.layerStack.first(where: {
                  $0.id == placed.layer }),
              let span = pic.pageSpan(of: l), !span.contains(stagePage)
        else { return }
        goToPage(span.lowerBound)
    }

    /// Nothing on the stage of its own: no asset shown or viewed, no
    /// picture to edit, no task watched -- the mark.
    var stageBare: Bool {
        stageAssetId == nil && viewedAsset == nil && stageBaseURL == nil
            && generationJob == nil && exportShow == nil
    }

    /// What is on the stage now, as it is: `asset`, showing `result` --
    /// the generation -- on `layer` (nil: it is the result itself). The
    /// compare opens by itself for an image EDIT only: A the new picture,
    /// B what it was edited from, as the model got it and fitted as the
    /// engine fitted it, so a wipe lines up (editB). Any other result is
    /// shown alone, what was there before set aside for the title bar's
    /// compare button.
    private func finishStage(state: String, asset: AssetDTO?,
                             result: AssetDTO? = nil,
                             layer: String? = nil,
                             task: TaskContext? = nil) {
        unwatchTask()
        if state == "finished", let asset,
           asset.kind == "video" || asset.kind == "audio",
           let url = clipURL(asset) {
            finishClip(asset, url)
            return
        }
        let atStart = task?.stageAtStart
        guard state == "finished", let asset,
              let img = stageImage(asset) else {
            if let atStart, state != "finished" {
                // A stopped or failed edit: the stage as it was at Start,
                // the original the picture to edit again; the caption
                // says what happened.
                generationBase = nil
                stageBaseURL = atStart.baseURL
                stageBaseOriginal = atStart.baseOriginal
                stageBeforeBase = atStart.beforeBase
                stageOriginal = atStart.original
                stageAssetId = atStart.assetId
                currentSlot = atStart.currentSlot
                currentAside = atStart.currentAside
                withAnimation(Self.motion) {
                    stage = atStart.stage
                    stageVisible = atStart.visible
                }
                flash(Self.endLabel(state), level: state == "cancelled"
                      ? .info : state == "finished" ? .warning : .error)
                return
            }
            // Its file is missing (a project copied without it, an
            // original's drive not connected): said as that, not as a
            // result that could not be shown.
            if state == "finished", let asset, let missing = asset.missing {
                if stageVisible {
                    stage.aLabel = String(localized: "File missing")
                }
                flash(String(localized: "The file of “\(asset.name)” is missing: \(missing)"),
                      level: .warning)
                return
            }
            if stageVisible {
                // Keep the last frame; say what happened.
                stage.aLabel = Self.endLabel(state)
            }
            if state == "finished" { reportUnshown() }
            return
        }
        let base = task?.base
        stageBaseURL = nil
        stageBaseOriginal = nil
        stageBeforeBase = nil
        parkedB = nil
        // The size the stage shows: a stack's canvas (drawn below), else
        // the picture's. B's place is in its pixels -- not the first
        // image's: a composition's is its stand-in, its bottom picture,
        // and an edit landing on a square canvas had B laid from the
        // corner at the result's size, off to the top right (2026-10-23).
        let shown: (Int, Int) = {
            guard !(asset.layers ?? []).isEmpty || asset.canvas != nil
            else { return (img.width, img.height) }
            if let c = asset.canvas, c.resized { return (c.w, c.h) }
            let o = ownFrame(of: asset)
            return o.width > 0 && o.height > 0 ? (o.width, o.height)
                                               : (img.width, img.height)
        }()
        let edited = base.flatMap { b in
            b.fitted ? editB(b, result: result ?? asset, shown: asset,
                             layer: layer,
                             canvas: CGSize(width: shown.0,
                                            height: shown.1))
                     : nil
        }
        withAnimation(Self.motion) {
            // B: what an edit was made from, lined up with the result --
            // else, set aside, a picture given to a model that does not
            // edit, or the previous result.
            if let edited {
                stage.b = edited.image
                stage.bFit = edited.fit
                stage.bLabel = edited.label
            } else if let base {
                stage.b = base.image
                stage.bLabel = base.label
            } else if let last = lastStageResult {
                stage.b = last.image
                stage.bLabel = last.label
            } else {
                stage.b = nil
                stage.bLabel = ""
            }
            stage.a = img
            stage.video = nil
            stage.clip = nil
            // A finished single image needs no caption; a comparison does.
            stage.aLabel = stage.b == nil ? "" : String(localized: "New")
            stageVisible = true
            // Compared only after an edit: else B is set aside, and the
            // compare is off.
            if edited == nil {
                parkB()
            }
        }
        // Its look, as recorded (a new take has none): shown, and what the
        // panels change from -- never reset to nothing and written back.
        stageOriginal = img
        // Another still: from its first page.
        if stageAssetId != asset.id { stagePage = 0 }
        stagePage = min(stagePage, asset.pageCount - 1)
        stageAssetId = asset.id
        currentSlot = .a
        currentAside = nil
        adjustTask?.cancel()
        adjustments = asset.adjustments(layer: "")
        crop = asset.crop(layer: "")
        if !adjustments.isIdentity && (asset.layers ?? []).isEmpty
            && asset.canvas == nil {
            redrawAdjusted()
        }
        // A picture with a stack (or on a canvas of its own) shows it,
        // layer 0 selected (or the bottom one, when layer 0 was removed).
        if !(asset.layers ?? []).isEmpty || asset.canvas != nil {
            let l0 = asset.layerStack.contains { $0.id.isEmpty }
                ? "" : asset.layerStack.first?.id ?? ""
            selectedLayer = l0
            adjustments = asset.adjustments(layer: l0)
            crop = asset.crop(layer: l0)
            // Pages: its tracks, at the page shown.
            if asset.isPaged { loadClipTracks(asset, layer: l0) }
            recomposite()
        }
        if stage.mode == .a, let b = stage.b, stage.bFit != .identity
            || (b.width == shown.0 && b.height == shown.1) {
            // Lined up: the new take lands in a wipe against the last, or
            // against what it was edited from.
            setStageMode(.wipe)
        }
        lastStageResult = (img, String(localized: "Previous"))
    }

    /// An edit's B: its base AS THE MODEL GOT IT -- the history's base as
    /// sent (adjusted, cropped, developed), else the picture at Start --
    /// fitted as the engine fitted it for the VAE (filled and
    /// centre-cropped to the result's size: vpipe's image-resample
    /// "crop"), then placed where the result lies on the stage's canvas:
    /// centred at its own size, as a new take or a layer without a crop
    /// lies. Nil where that place is not known (a layer placed by its
    /// crop) or the result's size is not.
    private func editB(_ base: (image: CGImage, label: String, fitted: Bool),
                       result: AssetDTO, shown: AssetDTO, layer: String?,
                       canvas: CGSize)
        -> (image: CGImage, fit: CanvasFit, label: String)? {
        if let layer, !shown.crop(layer: layer).isIdentity { return nil }
        let size: CGSize? = {
            if let f = result.info?.frame, f.w > 0, f.h > 0 {
                return CGSize(width: f.w, height: f.h)
            }
            // The result is what the stage shows.
            return layer == nil ? canvas : nil
        }()
        guard let size else { return nil }
        let sent = baseEntry(of: result).flatMap { Self.loadImage($0.url) }
            ?? base.image
        var (image, fit) = CanvasFit.centreCrop(sent, onto: size)
        fit.origin.x += (canvas.width - size.width) / 2
        fit.origin.y += (canvas.height - size.height) / 2
        return (image, fit, base.label)
    }

    /// A finished clip takes the stage from its preview: the player, its
    /// sound on. There is nothing to compare it with or adjust; its
    /// poster frame (for the layout and a drag) is the preview's until
    /// the clip's own first frame is read.
    private func finishClip(_ asset: AssetDTO, _ url: URL) {
        unwatchTask()
        forgetVideoCommand()
        generationBase = nil
        stageBaseURL = nil
        stageBaseOriginal = nil
        stageBeforeBase = nil
        withAnimation(Self.motion) {
            stage.video = url
            stage.clip = nil
            stage.b = nil
            stage.bLabel = ""
            stage.mode = .a
            stage.aLabel = ""
            stageVisible = true
        }
        stageOriginal = nil
        stageAssetId = asset.id
        currentSlot = .a
        currentAside = nil
        adjustTask?.cancel()
        adjustments = ImageAdjustments()
        crop = CropSpec()
        videoFrame = 0
        // Its look: the tracks it carries, or one key at its first frame.
        if !asset.layerStack.contains(where: { $0.id == selectedLayer }) {
            selectedLayer = ""
            selectedLayers = []
        }
        loadClipTracks(asset, layer: activeLayer)
        // Its selected layer's marks and start.
        loadTrim(asset)
        dropStackPlan()
        refreshStackPlan()
        // The next picture does not compare with a clip.
        lastStageResult = nil
        parkedB = nil
        compareEngaged = false
        let sound = asset.kind == "audio"
        Task { [weak self] in
            // A sound's is its waveform.
            let made = sound
                ? await AudioWaveform.image(url, width: 1600, height: 400)
                : await Self.posterFrame(url)
            guard let poster = made else { return }
            // A stack's poster is its own first frame (stackPoster).
            guard let self, self.stage.video == url,
                  self.stackPlayback == nil else { return }
            self.stage.a = poster
        }
    }

    /// A clip's first frame, upright, as a still.
    nonisolated static func posterFrame(_ url: URL) async -> CGImage? {
        let gen = AVAssetImageGenerator(asset: AVURLAsset(url: url))
        gen.appliesPreferredTrackTransform = true
        return try? await gen.image(at: .zero).image
    }

    /// Dev and snapshot aid: `asset` on the stage, as if it had just been
    /// made (a clip in the player, a picture on the canvas).
    /// A generated clip -- or song -- on the stage as it was made (Show on
    /// Stage, in the asset list): the compare takes pictures only.
    func showMadeOnStage(_ a: AssetDTO) {
        guard a.kind == "video" || a.kind == "audio", let url = a.url else {
            return
        }
        guard !refusedForColorTarget() else { return }

        finishClip(a, url)
        // Previewed: it plays.
        askAutoplay(a.id)
    }

    /// A generated clip landing on the stage, `id` what shows it: played
    /// as Settings › General › Generations say -- where the editor is in
    /// sight. One that lands while the Log or the Atlas is up waits for
    /// the person, still, as anything else put on the stage does.
    private func askLandedAutoplay(_ id: String?) {
        askAutoplay(autoplaysNewClips && screen == .editor ? id : nil)
    }

    func putOnStage(_ asset: AssetDTO) {
        landedClip = nil
        // Put there, not landed or previewed: still (DESIGN §10a).
        askAutoplay(nil)
        // Picked: the stage leaves the task it watched, which runs on --
        // and stays with this as the queue goes on.
        followsQueue = false
        unwatchTask()
        if asset.kind == "video" || asset.kind == "audio",
           let url = clipURL(asset) {
            finishClip(asset, url)
        } else {
            finishStage(state: "finished", asset: asset)
        }
    }

    /// What the player plays a clip or a sound as: its file -- a
    /// composition's stand-in -- or, a timeline with none, a name of its
    /// own (its frames and its sound come from its plan).
    func clipURL(_ a: AssetDTO) -> URL? {
        if let u = a.url { return u }
        guard a.isTimeline else { return nil }
        return URL(string: "valtz-composition:\(a.id)")
    }

    /// A picture-like asset as the stage first shows it: its file (a
    /// composition's stand-in) -- or, a composition with none, a clear
    /// frame of its size, which the core then draws over.
    func stageImage(_ a: AssetDTO) -> CGImage? {
        if let u = a.url, let img = Self.loadImage(u) { return img }
        guard a.isComposition || a.isMarkupAsset else { return nil }
        let size = a.isComposition ? ownFrame(of: a)
            : (width: a.markup?.w ?? 0, height: a.markup?.h ?? 0)
        let w = size.width, h = size.height
        guard w > 0, h > 0, let ctx = CGContext(
            data: nil, width: w, height: h, bitsPerComponent: 8,
            bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else { return nil }
        return ctx.makeImage()
    }

    /// What the stage shows when it is not the project's composition,
    /// named over its top left ("Viewing <name>"); nil while it shows the
    /// project, nothing, or a generation in flight.
    var stageViewingName: String? {
        guard stageVisible, !isGenerating else { return nil }
        if adjustsBase, let url = stageBaseURL {
            return asset(forFile: url)?.name ?? url.lastPathComponent
        }
        guard let id = stageAssetId, !isProjectView(id),
              let a = asset(id: id) else {
            return nil
        }
        return a.name
    }

    /// Dev and snapshot aid: a key of a clip's track at `frame`, with
    /// values by the core's names (adjustment keys; "offset_x",
    /// "offset_y", "scale_x", "scale_y" -- or "scale", both -- for the
    /// placement; "rotate" for the turn).
    func setKey(_ track: KeyTrack, at frame: Int, _ kv: [String: Double]) {
        switch track {
        case .adjust:
            var v = clipAdjustKeys.value(at: frame) ?? ImageAdjustments()
            for k in ImageAdjustments.Key.allCases {
                if let x = kv[k.rawValue] { v[k] = x }
            }
            clipAdjustKeys.set(v, at: frame)
        case .place:
            var c = clipCropKeys.place.value(at: frame) ?? CropSpec()
            if c.contentWidth == 0, let a = stage.a {
                c.contentWidth = a.width
                c.contentHeight = a.height
            }
            for (k, x) in kv {
                switch k {
                case "scale":
                    c.scaleX = x
                    c.scaleY = x
                case "scale_x": c.scaleX = x
                case "scale_y": c.scaleY = x
                case "offset_x": c.offsetX = x
                case "offset_y": c.offsetY = x
                default: break
                }
            }
            clipCropKeys.place.set(c, at: frame)
        case .turn:
            clipCropKeys.turn.set(Turn(degrees: kv["rotate"] ?? 0), at: frame)
        case .clip:
            var e = clipCropKeys.edge.value(at: frame) ?? EdgeClip()
            for (i, edge) in CropEdge.allCases.enumerated() {
                if let x = kv[edge.key] { e.edges[i] = x }
            }
            clipCropKeys.edge.set(e, at: frame)
        case .sound:
            // "volume", "pitch", "eq_0" ... by the core's names.
            var v = layerSound.value(at: frame) ?? LayerSound()
            var p = v.json
            for (k, x) in kv { p[k] = x }
            v = LayerSound(p)
            var k = layerSound.isEmpty ? Keyframes(start: LayerSound())
                                       : layerSound
            k.set(v, at: frame)
            layerSound = k
            return
        }
        clipTracksChanged()
    }

    /// Dev and snapshot aid: crop values by the core's names
    /// ("scale", "rotate", "offset_x", "pad_a", ...).
    func setCropValues(_ kv: [String: Double]) {
        changeCrop { c in
            for (k, v) in kv {
                switch k {
                case "scale":
                    c.scaleX = v
                    c.scaleY = v
                case "scale_x": c.scaleX = v
                case "scale_y": c.scaleY = v
                case "rotate": c.rotate = v
                case "offset_x": c.offsetX = v
                case "offset_y": c.offsetY = v
                case "pad_r": c.pad[0] = v
                case "pad_g": c.pad[1] = v
                case "pad_b": c.pad[2] = v
                case "pad_a": c.pad[3] = v
                default:
                    if let e = CropEdge.allCases.first(where: { $0.key == k }) {
                        c.clip[e.rawValue] = v
                    }
                }
            }
        }
        // A clip's turn, clip and background are its own, not the
        // placement's.
        guard keyedStage else { return }
        if let r = kv["rotate"] { setCropRotate(r) }
        for e in CropEdge.allCases {
            if let v = kv[e.key] { setCropClip(e, v) }
        }
        let pads = ["pad_r", "pad_g", "pad_b", "pad_a"]
        if pads.contains(where: { kv[$0] != nil }) {
            var rgba = clipCropKeys.pad
            for (i, k) in pads.enumerated() {
                if let v = kv[k] { rgba[i] = v }
            }
            clipCropKeys.pad = rgba
            clipTracksChanged()
        }
    }

    /// The caption for a job that ended without a result to show. A job
    /// that FINISHED made its image -- it is in the project -- even when
    /// it cannot be shown; that is not a failure.
    private static func endLabel(_ state: String) -> String {
        switch state {
        case "cancelled": String(localized: "Cancelled")
        case "finished": String(localized: "Made, but not shown")
        default: String(localized: "Failed")
        }
    }

    private func reportUnshown() {
        let why = log.last { $0.level == "error" }?.text
            ?? String(localized: "its asset was not found")
        flash(String(localized: "The image was made and is in the project, but could not be shown: \(why)"), level: .error)
    }

    // MARK: - Messages

    /// A short-lived NOTICE over the composer -- an error's and a
    /// warning's tinted, and longer: the eye has to find them first.
    func flash(_ text: String, level: Notice.Level = .info) {
        // A change refused for the file being locked: the alert says it.
        if level == .error, let t = lockRefusedText, t == text { return }
        bannerTask?.cancel()
        withAnimation(Self.motion) { notice = Notice(text: text, level: level) }
        let seconds: Double = switch level {
        case .info: 6
        case .warning: 8
        case .error: 10
        }
        bannerTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(seconds))
            guard !Task.isCancelled else { return }
            withAnimation(AppModel.motion) { self?.notice = nil }
        }
    }

    /// The notice clicked away before its time.
    func dismissNotice() {
        bannerTask?.cancel()
        withAnimation(Self.motion) { notice = nil }
    }

    func note(_ level: String, _ text: String) {
        log.append(LogLine(level: level, text: text))
        if log.count > 200 { log.removeFirst(log.count - 200) }
    }
}

extension UTType {
    /// A Valtz project: a PACKAGE (Info.plist's exported type, which
    /// conforms to com.apple.package). Looked up by its extension among
    /// packages -- `UTType(filenameExtension:)` alone looks among data
    /// files, finds none, and makes up a dynamic type no project
    /// conforms to: the open panel greyed out every project.
    static let valtzProject = UTType(filenameExtension: "valtz",
                                     conformingTo: .package) ?? .package
}

// MARK: - The generation card's MEMORY (M 1 2 3)

/// One slot of a generation card's memory: the card's settings for its
/// target, as they were when M and the slot's number were clicked --
/// the model, Favor and Custom's values (Tune), the shape and size, a
/// clip's length and its rows, a song's or a voice's, the seed; or
/// Procedural's size, length and where it thinks. Every field is
/// optional in a save, so a later field reads an older slot as unset.
struct GenerationMemory: Codable, Equatable, Sendable {
    var model: String = ""
    /// Favor; "custom" with `customBase` the preset Custom starts from.
    var preference: String = Preference.balanced.rawValue
    var customBase: String?
    /// Custom's values (the Tune panel's) and the model they are of.
    var tuningModel: String?
    var tuning: Tuning?
    var orientation: String?
    var aspectRatio: String?
    var sizeClass: Int?
    var customWidth: Int?
    var customHeight: Int?
    /// The size as made, and a length in seconds: what a generate node
    /// takes (its own settings are those).
    var width: Int?
    var height: Int?
    var seconds: Double?
    var clipSeconds: Int?
    var clipCustomFrames: Int?
    var regenerateHighRes: Bool?
    var keepLatents: Bool?
    var keepSongSound: Bool?
    var songPlan: String?
    var songSeconds: Int?
    var speechSeconds: Int?
    var seed: String?
    var proceduralWidth: Int?
    var proceduralHeight: Int?
    var proceduralSeconds: Double?
    var backend: String?
}

extension AppModel {
    /// The slots kept, by target ("video", "image", "audio",
    /// "procedural") and number: the person's own -- this Mac user's
    /// defaults, across projects and windows; a scripted snapshot run's
    /// in memory alone.
    private static let generationMemoryKey = "generation.memory"

    static func loadGenerationMemory() -> [String: [String: GenerationMemory]] {
        guard keepsCustomTunings,
              let d = UserDefaults.standard.data(forKey: generationMemoryKey),
              let m = try? JSONDecoder().decode(
                  [String: [String: GenerationMemory]].self, from: d)
        else { return [:] }
        return m
    }

    /// What slot `n` of `target` holds; nil before it is set.
    func generationMemorySlot(_ target: Modality, _ n: Int)
        -> GenerationMemory? {
        generationMemory[target.rawValue]?[String(n)]
    }

    /// The card's settings now kept in slot `n` of its target.
    func storeGenerationMemory(_ n: Int) {
        let t = activeModality
        guard t != .agent else { return }
        keepGenerationMemory(captureGenerationMemory(), t, n)
    }

    /// Slot `n` of the card's target put back; before it is set, nothing.
    func recallGenerationMemory(_ n: Int) {
        guard let m = generationMemorySlot(activeModality, n) else { return }
        applyGenerationMemory(m)
    }

    private func keepGenerationMemory(_ m: GenerationMemory, _ t: Modality,
                                      _ n: Int) {
        generationMemory[t.rawValue, default: [:]][String(n)] = m
        saveGenerationMemory()
        flash(String(localized: "The settings are kept in memory \(n)."),
              level: .info)
    }

    /// Slot `n` of `target` emptied (MC, then the number): a recall of it
    /// does nothing again. An empty one stays as it is, unsaid.
    func clearGenerationMemory(_ target: Modality, _ n: Int) {
        guard generationMemorySlot(target, n) != nil else { return }
        generationMemory[target.rawValue]?[String(n)] = nil
        saveGenerationMemory()
        flash(String(localized: "Memory \(n) is cleared."), level: .info)
    }

    private func saveGenerationMemory() {
        guard Self.keepsCustomTunings,
              let d = try? JSONEncoder().encode(generationMemory)
        else { return }
        UserDefaults.standard.set(d, forKey: Self.generationMemoryKey)
    }

    /// The card as it is, for its target.
    func captureGenerationMemory() -> GenerationMemory {
        var m = GenerationMemory()
        let t = activeModality
        if t == .procedural {
            m.proceduralWidth = proceduralWidth
            m.proceduralHeight = proceduralHeight
            m.proceduralSeconds = proceduralSeconds
            m.backend = agentSettings?.backend
            return m
        }
        m.model = modelChoice
        m.preference = preference.rawValue
        m.customBase = customBase.rawValue
        // Custom's values of the model Start runs -- kept whether or not
        // Favor is Custom now: Tune's panel is the card's too.
        if !runningModel.isEmpty, let tu = customTunings[tuningKey] {
            m.tuningModel = runningModel
            m.tuning = tu
        }
        m.seed = seedText
        if t != .audio {
            m.orientation = orientation.rawValue
            m.aspectRatio = aspectRatio.rawValue
            m.sizeClass = sizeClass.rawValue
            // A size taken from a picture in the prompt is that picture's,
            // not a choice to keep.
            if let c = customSize, !sizeIsBase {
                m.customWidth = c.width
                m.customHeight = c.height
            }
            let d = dimensions
            m.width = d.width
            m.height = d.height
        }
        switch t {
        case .video:
            m.clipSeconds = clipSeconds
            m.clipCustomFrames = clipCustomFrames
            m.seconds = Double(clipFrames) / clipFPS
            m.regenerateHighRes = regenerateHighRes
            m.keepLatents = keepLatents
            m.keepSongSound = keepSongSound
        case .audio:
            m.songPlan = songPlan.rawValue
            m.songSeconds = songSeconds
            m.speechSeconds = speechSeconds
            m.seconds = Double(speaks ? speechSeconds ?? 0
                                      : songSeconds ?? 0)
        default:
            break
        }
        return m
    }

    /// A slot's settings on the card.
    func applyGenerationMemory(_ m: GenerationMemory) {
        let t = activeModality
        if t == .procedural {
            if let w = m.proceduralWidth, let h = m.proceduralHeight {
                setProceduralSize(w, h)
            }
            if let s = m.proceduralSeconds { proceduralSeconds = s }
            if let b = m.backend, b != agentSettings?.backend {
                setAgentSettings(["backend": b])
            }
            return
        }
        withAnimation(Self.motion) {
            // A model no longer offered here: the card's own kept, said.
            if m.model.isEmpty
                || modelOptions(for: t).contains(where: { $0.model == m.model }) {
                modelChoice = m.model
            } else {
                flash(String(localized: "\(modelName(m.model)) is not here: the rest of the settings are recalled."),
                      level: .warning)
            }
            if t != .audio {
                if let o = m.orientation.flatMap(Orientation.init) {
                    orientation = o
                }
                if let r = m.aspectRatio.flatMap(AspectRatio.init) {
                    aspectRatio = r
                }
                if let c = m.sizeClass.flatMap(SizeClass.init) {
                    sizeClass = c
                }
                if let w = m.customWidth, let h = m.customHeight {
                    customSize = PixelSize(width: w, height: h)
                } else if m.sizeClass != nil {
                    customSize = nil
                }
                sizeIsBase = false
            }
            switch t {
            case .video:
                if m.clipSeconds != nil || m.clipCustomFrames != nil {
                    clipSeconds = m.clipSeconds
                    clipCustomFrames = m.clipCustomFrames
                } else if let s = m.seconds {
                    // A node's length: a preset where it is one.
                    if Self.clipLengths.contains(Int(s)),
                       Double(Int(s)) == s {
                        clipSeconds = Int(s)
                        clipCustomFrames = nil
                    } else {
                        clipSeconds = nil
                        clipCustomFrames = Int((s * clipFPS).rounded())
                    }
                }
                if let v = m.regenerateHighRes { regenerateHighRes = v }
                if let v = m.keepLatents { keepLatents = v }
                if let v = m.keepSongSound { keepSongSound = v }
            case .audio:
                if let p = m.songPlan.flatMap(SongPlan.init) { songPlan = p }
                if m.songSeconds != nil || m.speechSeconds != nil {
                    songSeconds = m.songSeconds
                    speechSeconds = m.speechSeconds
                } else if let s = m.seconds {
                    let v = s > 0 ? Int(s.rounded()) : nil
                    songSeconds = v
                    speechSeconds = v
                }
            default:
                break
            }
            if let s = m.seed { seedText = s }
            // Custom's values back for the model they are of.
            if let tm = m.tuningModel, let tu = m.tuning {
                customTunings[baseModel(tm)] = tu
                saveCustomTunings()
            }
            let p = Preference(rawValue: m.preference) ?? .balanced
            if p == .custom {
                customBase = m.customBase.flatMap(Preference.init)
                    ?? .balanced
                preference = .custom
            } else {
                preference = p
                showsTuning = false
            }
            refreshTuning()
        }
    }

    // ---- a generate node's (the Atlas)

    /// Slot `n` of the node's target set to the node's settings.
    func storeNodeMemory(_ node: GenerateNodeDTO, _ n: Int) {
        guard let t = Modality(rawValue: node.target),
              [.video, .image, .audio].contains(t) else { return }
        var m = GenerationMemory()
        m.model = node.model
        m.preference = node.custom ? Preference.custom.rawValue
                                   : node.preference
        m.customBase = node.preference
        if node.width > 0, node.height > 0 {
            m.width = node.width
            m.height = node.height
            m.customWidth = node.width
            m.customHeight = node.height
        }
        if node.seconds > 0 { m.seconds = node.seconds }
        m.seed = node.seed >= 0 ? String(node.seed) : ""
        let tm = atlasNodeModel(node)
        if let core, let projectId, !tm.isEmpty {
            let r = core.generateNode(project: projectId, "get",
                                      ["node": node.id])
            let raw = (r.payload["node"] as? [String: Any])?["tuning"]
                as? [String: Any] ?? [:]
            if !raw.isEmpty,
               let info = core.tuning(
                   model: tm, preference: node.preference,
                   edit: t == .image && !node.refs.isEmpty, overrides: raw) {
                m.tuningModel = tm
                m.tuning = info.tuning
            }
        }
        keepGenerationMemory(m, t, n)
    }

    /// Slot `n` of the node's target laid on the node (not one run).
    func recallNodeMemory(_ node: GenerateNodeDTO, _ n: Int) {
        guard let t = Modality(rawValue: node.target),
              let m = generationMemorySlot(t, n), node.started == nil
        else { return }
        let p = Preference(rawValue: m.preference) ?? .balanced
        var s: [String: Any] = [
            "model": m.model,
            "custom": p == .custom,
            "preference": p == .custom
                ? (m.customBase ?? Preference.balanced.rawValue)
                : p.rawValue,
        ]
        if t != .audio, let w = m.width, let h = m.height, w > 0, h > 0 {
            s["width"] = w
            s["height"] = h
        }
        if let sec = m.seconds, sec > 0 { s["seconds"] = sec }
        if let seed = m.seed {
            s["seed"] = Int64(seed) ?? -1
        }
        // Custom's values where they are of the model the node runs.
        if let tu = m.tuning, let tm = m.tuningModel,
           baseModel(tm) == baseModel(m.model.isEmpty
                                      ? atlasNodeModel(node) : m.model) {
            s["tuning"] = tu.json
        }
        atlasNodeFields[node.id] = [:]
        atlasSetNode(node.id, s)
    }
}
