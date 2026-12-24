import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// The app model's vocabulary: screens, modes, sizes, the prompt's
// items, a job's phase -- what AppModel and the views share.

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
    /// The words it was written from, as the box held them (mentions in
    /// place).
    var from = ""
    /// The prompt asset these words, enhanced from those, are kept as.
    var kept: (before: String, after: String, asset: String)?
    /// What the helper read and wrote, how fast (Settings › Agentic
    /// Helper › Show the Helper's Speed shows it under the suggestion).
    var stats: AgentTurnStats?
}

/// The original and the enhanced prompt, as the editor was left using the
/// enhanced one: `applied` the box's words since.
struct AppliedEnhancement {
    var original: AppModel.PromptWords
    var negative: String
    var enhanced: EnhancedPrompt
    var applied: String
}

/// The words' row and the card's shape, kept while a plan has both.
struct WordsSide {
    var row: [PromptAttachment]
    var shape: OutputShape
    /// What Start made then.
    var modality: Modality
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
    /// Start uses the enhanced one.
    var usesEnhanced = false
    /// A MULTI-SHOT PLAN's tab: the plan asset its page is open on. It
    /// holds no words.
    var plan: String?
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
    /// depth map, a pose -- cut to the clip made by the core. At most
    /// one; beside it the clip is made from the words alone, or with the
    /// row's other roles where the engine lays it beside them.
    var control = false
    /// Its strength as a control (0...2): nil, Custom's ControlNet
    /// strength -- shared between several controls.
    var controlStrength: Double?
    /// The INPAINT MASK (the same ControlNet's inpaint condition): white
    /// where the clip is made again -- a matte clip or picture, or a mask
    /// drawn over a clip (Make Inpaint Mask). At most one.
    var inpaintMask = false
    /// A picture PINNED at frames of the clip (Viggle-Remake's keyframe
    /// lock): the clip passes through it at each -- frames of the clip as
    /// asked, -1 its last. Empty: pinned nowhere.
    var pinFrames: [Int] = []
    /// ...held for the denoise's first so many steps, the rest run
    /// without it (0: held to its end).
    var pinSteps = 0
    /// ...and pinned ALONE: the model does not read it as a reference.
    var pinOnly = false
    /// A sound -- or a clip's own -- HELD as the new clip's soundtrack:
    /// the picture made to it, lips with a voice. At most one.
    var heldSound = false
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
    /// A chunk's step (SeedVR2's): the clip's frames it covers, from 1,
    /// of the clip's; 0 for none.
    var frameFrom = 0
    var frameTo = 0
    var framesOf = 0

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
        frameFrom = p["frame_from"] as? Int ?? 0
        frameTo = p["frame_to"] as? Int ?? 0
        framesOf = p["frames_of"] as? Int ?? 0
    }

    /// The phases in the order a generation runs them.
    static let order = ["prepare", "references", "score", "song", "speech",
                        "transcribe", "summarize", "separate", "clean",
                        "denoise", "enlarge", "regenerate", "read",
                        "decode", "sound", "restore", "interpolate",
                        "extract", "finish"]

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
        case "shots": String(localized: "Finding shots")
        case "separate": String(localized: "Separating")
        case "denoise": kind == .audio ? String(localized: "Rendering")
            : String(localized: "Generating")
        case "decode": String(localized: "Decoding")
        case "sound": kind == .audio ? String(localized: "Decoding")
            : String(localized: "Soundtrack")
        case "restore": String(localized: "Restoring detail")
        // An upscaler's frames read toward a chunk (SeedVR2).
        case "read": String(localized: "Reading the frames")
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
            if framesOf > 0 {
                name = String(localized: "Decoding frames \(String(frameFrom))–\(String(frameTo)) of \(String(framesOf))")
                break
            }
            name = kind == .video ? String(localized: "Decoding the clip")
                : String(localized: "Decoding the picture")
        // An upscaler's input read toward its next chunk (SeedVR2).
        case "read":
            name = framesOf > 0
                ? String(localized: "Reading frames \(String(frameFrom))–\(String(frameTo)) of \(String(framesOf))")
                : String(localized: "Reading the frames")
        case "sound":
            name = kind == .audio ? String(localized: "Decoding the sound")
                : String(localized: "Making the soundtrack")
        case "restore": name = framesOf > 0
            ? String(localized: "Restoring frames \(String(frameFrom))–\(String(frameTo)) of \(String(framesOf))")
            : String(localized: "Restoring detail")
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
