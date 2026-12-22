import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: Beats and bookmarks attached, the asset list's
// reading, the app's preferences kept here.

extension AppModel {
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
        for wanted in [\AssetDTO.isTranscript, \AssetDTO.isVideoSummary,
                       \AssetDTO.isShots] {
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

    /// The meter as the status row shows it, for the snapshot hooks:
    /// "phase:prefill_tps/decode_tps@decoded", "-" none.
    var agentMeterText: String {
        guard let a = agent,
              let sp = agentLiveSpeed[a.agent] ?? a.liveSpeed else { return "-" }
        let p = sp.prefillTps.map { String(format: "%.0f", $0) } ?? "-"
        let d = sp.decodeTps.map { String(format: "%.1f", $0) } ?? "-"
        return "\(sp.phase ?? "-"):\(p)/\(d)@\(sp.decoded ?? 0)"
    }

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

    static var storedAssetSort: AssetSort {
        guard keepsViewState,
              let d = UserDefaults.standard.data(forKey: assetSortKey),
              let s = try? JSONDecoder().decode(AssetSort.self, from: d)
        else { return AssetSort() }
        return s
    }

    /// The generation card's MEMORY slots (its M 1 2 3), by target and
    /// number: GenerationMemory -- one store for every window.
    var generationMemory: [String: [String: GenerationMemory]] {
        get { GenerationMemoryStore.shared.slots }
        set { GenerationMemoryStore.shared.slots = newValue }
    }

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

    static var storedClipLengthStyle: ClipLengthStyle {
        guard keepsViewState else {
            return ClipLengthStyle(rawValue: ProcessInfo.processInfo
                .environment["VALTZ_SNAPSHOT_LENGTH_STYLE"] ?? "")
                ?? .presets
        }
        return ClipLengthStyle(rawValue: UserDefaults.standard
            .string(forKey: "clip.length_style") ?? "") ?? .presets
    }

    /// The model Start runs keeps its clip's latents when asked: the
    /// card offers the row.
    /// The Background row: a picture model that makes transparency.
    var offersTransparent: Bool {
        activeModality == .image && modalityRuns
            && runningModelInfo?.transparent == true
    }

    var offersKeepLatents: Bool {
        activeModality == .video && modalityRuns
            && runningModelInfo?.keepsLatents == true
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

    /// A result of this kind lands after its timeline's content, not at
    /// the playhead: a clip, At the End.
    func placesAtEnd(_ kind: String) -> Bool {
        kind == "video" && clipPlacement == .end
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

    static func storedPromptHistory() -> PromptHistory {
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

    static var launchAppearanceWords: [String] {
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
    static var lastAppearance: String {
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

    static var storedPlacement: ClipPlacement {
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

    static var storedLandingFit: LandingFit {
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

    static func storedLanding(_ name: String,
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

    func setTimelineNameWidth(_ w: CGFloat) {
        let r = TimelineNSView.nameWidthRange
        timelineNameWidth = min(r.upperBound, max(r.lowerBound, w.rounded()))
    }

    static var storedTimelineNameWidth: CGFloat {
        let w = keepsViewState
            ? UserDefaults.standard.double(forKey: timelineNameWidthKey) : 0
        let r = TimelineNSView.nameWidthRange
        return w > 0 ? min(r.upperBound, max(r.lowerBound, CGFloat(w)))
                     : TimelineNSView.defaultNameWidth
    }

    static var storedTimelineTracks: Bool {
        keepsViewState
            && UserDefaults.standard.bool(forKey: timelineTracksKey)
    }

    static var storedTimelineRows: Int {
        let n = keepsViewState
            ? UserDefaults.standard.integer(forKey: timelineRowsKey) : 0
        return n > 0 ? min(n, timelineRowRange.upperBound) : 3
    }

    var pictureRoom: CGFloat {
        stageVisible ? stageRoom : markRoom.values.reduce(0, +)
    }

    var stageCornerRadius: CGFloat { roundStageCorners ? 10 : 0 }

    /// A view setting kept between launches -- except in a scripted
    /// snapshot run, which saves no choice (as with the language).
    nonisolated static func keep(_ value: Any, as key: String) {
        guard ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] == nil
        else { return }
        UserDefaults.standard.set(value, forKey: key)
    }

    /// A stacked section's share of the height.
    func inspectorWeight(_ tab: InspectorTab) -> Double {
        max(0.01, inspectorWeights[tab] ?? 1)
    }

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

    var lookResting: Bool { !stageDrawnSmall && !compositing
                            && !adjustRendering }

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

    /// The COMPARE is on: B beside A, and its controls under the stage --
    /// while B holds a picture, or turned on by hand with B still empty
    /// (to drop one there). A result fills B only when it changes what was
    /// there -- an edit, a new take over a picture in its layer -- not
    /// when it goes onto a layer of its own; the title bar's compare
    /// button turns it on and off, and a picture put in A or B turns it
    /// on.
    var compareOn: Bool { stage.b != nil || compareEngaged }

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

    var generationIsClip: Bool { generationKind == .video }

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

    /// Its words (the snapshot hooks' `banner=`); set nil, it goes.
    var banner: String? {
        get { notice?.text }
        set { notice = newValue.map { Notice(text: $0) } }
    }

    /// The active layer's source, when it is a clip or a picture.
    var activeLayerSource: AssetDTO? {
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
}
