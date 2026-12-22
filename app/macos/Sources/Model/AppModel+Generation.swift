import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: The prompt and its generations: sizes, models, Start.

extension AppModel {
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
    var sizeGrid: Int {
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
        // Custom's, where it names one.
        if preference == .custom, let by = tuningInfo?.tuning.refinedBy,
           let r = videoRefiner {
            return upscalers.first {
                r.with.contains($0.id)
                    && $0.inContext == (by == "regenerate-ic")
            }
        }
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
        guard preference == .custom, let t = tuningInfo?.tuning else {
            return regenerateHighRes ? regenerateOffered : nil
        }
        // Custom's Two Passes say it: by a refiner, of a draft smaller
        // than the clip.
        guard t.refinedBy != nil, let r = videoRefiner, refinerReady(r),
              let d = tuningSize else { return nil }
        let draft = t.draftSize(of: d,
                                align: runningModelInfo?.sizeAlign ?? 32)
        return min(draft.width, draft.height) < min(d.width, d.height)
            ? draft : nil
    }

    /// The clip Start makes COULD be drafted at this size and regenerated
    /// (past the trained size, its refiner here): the card offers the
    /// High-res pass row; nil when there is no choice to make -- or it is
    /// made in Custom, its Two Passes.
    var regenerateOffered: PixelSize? {
        guard videoRefiner != nil, let m = runningModelInfo else { return nil }
        if preference == .custom { return nil }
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
        // Custom's other two passes: its panel says the draft.
        if preference == .custom, tuningInfo?.tuning.twoPassBy != nil {
            return nil
        }
        if refinerReady, let r = videoRefiner,
           min(d.width, d.height) > r.above {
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

    func keepCustomShape() {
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

    /// "1200 x ?" or "? x 800": the side not given worked out from the
    /// shape there is -- the custom size's, else the orientation's and
    /// ratio's -- and put on the model's grid.
    func solvedSize(_ text: String) -> PixelSize? {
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

    func nearestSizeClass(area: Int) -> SizeClass {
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
        // A plan: its segments are what Start makes.
        if isPlanner { return projectId != nil && !planner.busyStarting }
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

    func start(on destination: StartDestination) {
        startDestination = destination.runOn
        defer { startDestination = "" }
        start()
    }

    func destined(_ req: inout [String: Any]) {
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
        if !isPlanner, !activeModality.isAgentic, let e = usedEnhanced {
            startEnhanced(e)
            return
        }
        begunEnhanced = false
        startNow()
    }

    /// Start, with the box's words as they are.
    func startNow() {
        if isPlanner {
            planner.start()
            return
        }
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
    func startVideo() {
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
        // regenerate where it can; Custom's Two Passes say it themselves).
        if tuningPast == false {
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
        // the clip made by the core -- the words alone beside it, or the
        // row's other roles where the engine lays it beside them.
        let controls = controlItems
        if !controls.isEmpty {
            var list: [[String: Any]] = []
            for c in controls {
                guard let id = assetId(of: c) else {
                    flash(String(localized: "Still importing \(c.url.lastPathComponent)…"), level: .warning)
                    return
                }
                var e: [String: Any] = ["asset": id]
                if let s = c.controlStrength { e["strength"] = s }
                list.append(e)
            }
            // A strength each or none (the core shares Custom's): one
            // given lends the rest their share of what is left.
            if controls.contains(where: { $0.controlStrength != nil }),
               controls.contains(where: { $0.controlStrength == nil }) {
                let set = controls.compactMap(\.controlStrength)
                let rest = max(0, 1 - set.reduce(0, +))
                let n = Double(controls.count - set.count)
                for k in list.indices where list[k]["strength"] == nil {
                    list[k]["strength"] = rest / n
                }
            }
            req["controls"] = list
            if modelChoice.isEmpty { req["model"] = controlModel }
        }
        // INPAINTED: the mask, and the clip it masks where the row holds
        // one (a mask drawn over a clip names its own).
        if let mk = inpaintMaskItem {
            for att in [mk, inpaintSourceItem].compactMap({ $0 })
            where assetId(of: att) == nil {
                flash(String(localized: "Still importing \(att.url.lastPathComponent)…"), level: .warning)
                return
            }
            req["inpaint_mask"] = assetId(of: mk)
            if let s = inpaintSourceItem { req["inpaint"] = assetId(of: s) }
            if modelChoice.isEmpty { req["model"] = controlModel }
        }
        // FL2VA reads the rest of its pictures as references (Ref2VA-
        // like), and makes the clip to the row's sound.
        if !usesReferences {
            let besides = besideReferences
            for att in besides where assetId(of: att) == nil {
                flash(String(localized: "Still importing \(att.url.lastPathComponent)…"), level: .warning)
                return
            }
            if !besides.isEmpty {
                req["references"] = besides.compactMap { assetId(of: $0) }
                req["inline"] = inlineAssets
            }
        }
        // The sound the clip is made to; its pictures pinned.
        for att in [audioGuideItem].compactMap({ $0 })
            + pinRequest.map(\.item) where assetId(of: att) == nil {
            flash(String(localized: "Still importing \(att.url.lastPathComponent)…"), level: .warning)
            return
        }
        if let a = audioGuideItem { req["audio_guide"] = assetId(of: a) }
        let pins = pinRequest
        if !pins.isEmpty {
            req["pins"] = pins.map {
                ["picture": assetId(of: $0.item) ?? "", "frame": $0.frame,
                 "steps": $0.steps] as [String: Any]
            }
        }
        // A chosen model reads its keyframes only: the rest is said --
        // but a picture the person said is no keyframe.
        let unread = unreadVideoMedia.filter { $0.keyframe != .neither }
        if controlAlone, !unread.isEmpty {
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
    func startRefMod(_ core: CoreService, _ projectId: String) {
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
    func startAudio() {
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

    func began(job: String, kind: Modality = .image,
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
    var runningGeneration: String? {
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

    var activeCompositionId: String? {
        if generationJob != nil { return watchReturn }
        if viewedAsset != nil { return viewReturn }
        if stageBaseURL != nil { return stageBeforeBase?.assetId }
        return stageAssetId
    }

    /// The task the stage watches, as the app keeps it.
    var watchedTask: TaskContext? {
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
    func estimateEnd(_ job: String, in left: Double) {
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
    var taskAhead: TaskDTO? {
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
    var numberedPictures: [PromptAttachment] {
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
}
