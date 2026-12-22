import AppKit
import SwiftUI

// THE MULTI-SHOT PLANNER (DESIGN §4aa): the Video card's "Multi-shot
// Planner" -- a long clip planned on one timeline (its subjects, actions,
// shots, camera, segments, guides) and made segment by segment. The plan
// is the core's (a text asset tagged "plan", controller/plans.cc); this
// is the window's view of it: the plan open, what is selected, the
// timeline's zoom. Every change is one core op (plan_op "edit"), so it is
// undone with the project, and the core's reply is what is drawn.

// MARK: - The plan as read

struct PlanBlock: Identifiable, Equatable {
    var id: String
    var start: Int
    var end: Int
    var text: String
    var shot: String = "new"
    var length: Int { end - start }
}

struct PlanTrack: Identifiable, Equatable {
    var id: String
    var name: String
    var kind: String           // "subject" | "environment"
    var blocks: [PlanBlock]
}

struct PlanGuide: Identifiable, Equatable {
    var id: String
    var name: String
    var kind: String           // "sound" | "depth" | "pose" | "edges" | ...
    var asset: String
    var start: Int
    var inFrame: Int
    var outFrame: Int
    var length: Int
    var strength: Double
    /// Where its block lies on the plan: its marks from its start.
    var end: Int { start + outFrame - inFrame }
}

/// A picture PINNED at a frame of the plan: the segment there passes
/// through it.
struct PlanPin: Identifiable, Equatable {
    var id: String
    var asset: String
    var start: Int
    /// The denoise's first so many steps it is held for; 0, all.
    var steps: Int
    /// Read as a reference too.
    var reference: Bool
}

struct PlanTake: Identifiable, Equatable {
    var id: String { asset }
    var asset: String
    var from: String
    var state: String          // made | making | failed | gone
    var name: String
    /// A PREVIEW's (384 on the short side): a look, never the segment.
    var preview = false
    /// The job making it ("" none known).
    var job = ""
}

/// A segment's settings as Make reads them: its own (Full) or its
/// PREVIEW's -- a model of its own or the segment's, Favor, Custom, seed.
struct PlanConfig: Equatable {
    var preview: Bool
    var model: String          // "" Auto's (Full) / the segment's (Preview)
    var runsOn: String
    var preference: String
    var custom: Bool
    var tuning: [String: Any]
    var seed: Int

    /// The op's own keys: a preview's edits name it.
    func op(_ seg: String, _ kv: [String: Any]) -> [String: Any] {
        var o: [String: Any] = ["op": "set_segment", "segment": seg]
        if preview { o["config"] = "preview" }
        return o.merging(kv) { $1 }
    }

    static func == (a: Self, b: Self) -> Bool {
        a.preview == b.preview && a.model == b.model && a.runsOn == b.runsOn
            && a.preference == b.preference && a.custom == b.custom
            && a.seed == b.seed
            && NSDictionary(dictionary: a.tuning)
                .isEqual(to: b.tuning)
    }
}

struct PlanSegment: Identifiable, Equatable {
    var id: String
    var start: Int
    var end: Int
    var model: String          // "" Auto's
    var runsOn: String         // the model it would run
    var preference: String
    var custom: Bool
    var tuning: [String: Any]
    var seed: Int
    var method: String         // "" | reference | latents | through | cleaned
    var seconds: Double
    var prompt: String         // the words used
    var raw: String = ""
    var enhancedText: String = ""
    var use: String = "raw"    // raw | enhanced
    /// "<Picture 1>" -> the asset it names (core: as built).
    var names: [String: String] = [:]
    var enhanced: Bool
    var takes: [PlanTake]
    var take: String
    // States (assist::plan_states)
    var promptState = "none"
    var enhancedState = "none"
    var generationState = "none"
    var continuationState = "none"
    var guide = 0
    var clipStart = 0
    var clipFrames = 0
    var held = false
    /// Its latents kept with its take, for the next to continue from.
    var keepLatents = true
    /// Past 768P: drafted and regenerated where a refiner is here, or (off)
    /// made in one pass.
    var regenerate = true
    /// The person's name for it ("" its number).
    var name = ""
    /// Its ATTENTION MAP (core assist/attention-map.h): made in one pass
    /// as chunks continued one from another; nil dense.
    var attention: PlanAttention?
    /// Which settings Make uses: "full" (its own) or "preview".
    var mode = "full"
    var previewModel = ""
    var previewRunsOn = ""
    var previewPreference = "speed"
    var previewCustom = false
    var previewTuning: [String: Any] = [:]
    var previewSeed = -1
    /// Its preview's size (the core's: 384 on the short side).
    var previewWidth = 0
    var previewHeight = 0

    var isPreview: Bool { mode == "preview" }

    var fullConfig: PlanConfig {
        PlanConfig(preview: false, model: model, runsOn: runsOn,
                   preference: preference, custom: custom, tuning: tuning,
                   seed: seed)
    }
    var previewConfig: PlanConfig {
        PlanConfig(preview: true, model: previewModel,
                   runsOn: previewRunsOn.isEmpty ? runsOn : previewRunsOn,
                   preference: previewPreference, custom: previewCustom,
                   tuning: previewTuning, seed: previewSeed)
    }
    /// The settings the segment's mode shows and Make uses.
    var config: PlanConfig { isPreview ? previewConfig : fullConfig }

    /// The job of its latest take still being made, if any.
    var makingJob: String? {
        takes.last { $0.state == "making" && !$0.job.isEmpty }?.job
    }

    /// Its chosen take: "made", "making", "failed", "gone" ("" none).
    var takeMade: String {
        takes.first { $0.asset == take }?.state ?? ""
    }

    /// Its name, else "Segment n" by its place.
    func title(_ index: Int) -> String {
        name.isEmpty ? String(localized: "Segment \(index + 1)") : name
    }

    static func == (a: Self, b: Self) -> Bool {
        a.id == b.id && a.start == b.start && a.end == b.end
            && a.model == b.model && a.runsOn == b.runsOn
            && a.preference == b.preference && a.custom == b.custom
            && a.seed == b.seed && a.method == b.method
            && a.seconds == b.seconds && a.prompt == b.prompt
            && a.enhanced == b.enhanced && a.takes == b.takes
            && a.raw == b.raw && a.enhancedText == b.enhancedText
            && a.use == b.use && a.names == b.names
            && a.enhancedState == b.enhancedState
            && a.take == b.take && a.promptState == b.promptState
            && a.generationState == b.generationState
            && a.continuationState == b.continuationState
            && a.held == b.held && a.keepLatents == b.keepLatents
            && a.regenerate == b.regenerate && a.attention == b.attention
            && a.name == b.name && a.mode == b.mode
            && a.previewConfig == b.previewConfig
            && a.previewWidth == b.previewWidth
            && a.previewHeight == b.previewHeight
            && NSDictionary(dictionary: a.tuning).isEqual(to: b.tuning)
    }
}

struct PlanModelOption: Identifiable, Equatable {
    var id: String
    var name: String
    var ready: Bool
    var methods: [String]
    var frames: Int
    var guide: Int
}

/// A segment's ATTENTION MAP (core assist/attention-map.h): GROUPS of its
/// own frames -- chunks, the GUIDES two neighbours share both ways, the
/// first chunk's opening read by every later one -- and which attend
/// which. A pseudo multi-segment: one prompt, one pass.
struct PlanAttention: Equatable {
    struct Group: Equatable {
        var start: Int
        var kind: String   // chunk | guide | reference
        var chunk: Int     // 1-based; a guide its next's too
    }
    var groups: [Group]
    var map: [[Bool]]
    var pinsFollow: Bool
    /// The preset it was made from, as the section's controls show it.
    var chunks: Int
    var by: String         // equal | shots
    var guide: Int
    var opening: Int
    /// A cell or an edge changed by hand since.
    var edited: Bool

    init(_ j: [String: Any]) {
        func int(_ v: Any?) -> Int { (v as? NSNumber)?.intValue ?? 0 }
        groups = (j["groups"] as? [[String: Any]] ?? []).map {
            Group(start: int($0["start"]),
                  kind: $0["kind"] as? String ?? "chunk",
                  chunk: int($0["chunk"]))
        }
        map = (j["map"] as? [[Any]] ?? []).map { row in
            row.map { int($0) != 0 }
        }
        pinsFollow = j["pins"] as? String == "chunk"
        let p = j["preset"] as? [String: Any] ?? [:]
        chunks = max(2, int(p["chunks"]))
        by = p["by"] as? String ?? "equal"
        guide = p["guide"] == nil ? 24 : int(p["guide"])
        opening = int(p["opening"])
        edited = j["edited"] as? Bool ?? false
    }

    /// As the core keeps it: what set_segment's `attention` takes.
    var json: [String: Any] {
        ["groups": groups.map {
            ["start": $0.start, "kind": $0.kind, "chunk": $0.chunk]
         },
         "map": map.map { $0.map { $0 ? 1 : 0 } },
         "pins": pinsFollow ? "chunk" : "all",
         "preset": ["chunks": chunks, "by": by, "guide": guide,
                    "opening": opening],
         "edited": edited]
    }

    /// A group's short name: R the opening, 1, 2 the chunks, 1·2 the guide
    /// they share.
    func label(_ i: Int) -> String {
        let g = groups[i]
        switch g.kind {
        case "reference": return "R"
        case "guide": return "\(g.chunk)·\(g.chunk + 1)"
        default: return String(g.chunk)
        }
    }

    /// Group i's end, within `frames`.
    func end(_ i: Int, frames: Int) -> Int {
        i + 1 < groups.count ? groups[i + 1].start : frames
    }
}

struct PlanShot: Identifiable, Equatable {
    var id: String
    var start: Int
    var end: Int
    var actions: [String]
}

struct PlanRef: Equatable {
    var asset: String
    var kind: String           // image | video | audio | refmod
}

/// The plan's SOUND, a track each -- by the name the core gives it: the
/// lines spoken, the sounds of what is seen, what is heard throughout,
/// the score.
enum PlanSoundTrack: String, CaseIterable {
    case dialogue, foley, ambience, music

    var title: String {
        switch self {
        case .dialogue: String(localized: "Dialogue")
        case .foley: String(localized: "Foley")
        case .ambience: String(localized: "Ambience")
        case .music: String(localized: "Music")
        }
    }
}

/// A plan as the core reads it (plan_op "read").
struct PlanDoc {
    var plan: String
    var name: String
    var scratch: Bool
    var fpsNum: Int
    var fpsDen: Int
    var width: Int
    var height: Int
    var refs: [PlanRef]
    var ripple: Bool
    var subjects: [PlanTrack]
    var actions: [PlanBlock]
    var camera: [PlanBlock]
    var lighting: [PlanBlock]
    /// Its SOUND, four tracks (PlanSoundTrack).
    var sound: [PlanSoundTrack: [PlanBlock]]
    /// Its SUBTITLES (a plan written from a clip: the words burned into
    /// it, where they show) -- told to no model.
    var subtitles: [PlanBlock] = []
    /// The clip it was written from (Write Plan from Video), "" none: it
    /// plays in the made clips' place when asked (PlanReel's source).
    var source = ""
    /// Still being written from its clip (a draft, the parts to come).
    var writing = false
    var segments: [PlanSegment]
    var guides: [PlanGuide]
    var pins: [PlanPin]
    /// The engine pins pictures (vpipe's minimax-h3-pins/1).
    var pinsPictures: Bool
    /// The engine makes a clip by an attention map (vpipe's
    /// minimax-h3-video-attention/1).
    var videoAttention = false
    var shots: [PlanShot]
    var length: Int
    var models: [PlanModelOption]
    var running: Bool

    var fps: Double {
        fpsDen > 0 ? Double(fpsNum) / Double(fpsDen) : 24
    }

    static func read(_ p: [String: Any]) -> PlanDoc? {
        guard let plan = p["plan"] as? String,
              let d = p["doc"] as? [String: Any] else { return nil }
        func int(_ v: Any?) -> Int {
            (v as? NSNumber)?.intValue ?? 0
        }
        func blocks(_ v: Any?) -> [PlanBlock] {
            (v as? [[String: Any]] ?? []).map {
                PlanBlock(id: $0["id"] as? String ?? "",
                          start: int($0["start"]), end: int($0["end"]),
                          text: $0["text"] as? String ?? "",
                          shot: $0["shot"] as? String ?? "new")
            }
        }
        let fps = d["fps"] as? [NSNumber] ?? [24, 1]
        let source = (d["source"] as? [String: Any])?["asset"] as? String
            ?? ""
        let states = p["states"] as? [String: [String: Any]] ?? [:]
        let takes = p["takes"] as? [String: [String: Any]] ?? [:]
        let runs = p["runs_on"] as? [String: String] ?? [:]
        let previews = p["previews"] as? [String: [String: Any]] ?? [:]
        let held = Set(p["held"] as? [String] ?? [])
        let segs: [PlanSegment] = (d["segments"] as? [[String: Any]] ?? [])
            .map { s in
                let id = s["id"] as? String ?? ""
                let c = s["continue"] as? [String: Any] ?? [:]
                let pr = s["prompt"] as? [String: Any] ?? [:]
                let st = states[id] ?? [:]
                var seg = PlanSegment(
                    id: id, start: int(s["start"]), end: int(s["end"]),
                    model: s["model"] as? String ?? "",
                    runsOn: runs[id] ?? "",
                    preference: s["preference"] as? String ?? "balanced",
                    custom: s["custom"] as? Bool ?? false,
                    tuning: s["tuning"] as? [String: Any] ?? [:],
                    seed: int(s["seed"]),
                    method: c["method"] as? String ?? "",
                    seconds: (c["seconds"] as? NSNumber)?.doubleValue ?? 0,
                    prompt: pr["text"] as? String ?? "",
                    enhanced: pr["enhanced"] as? Bool ?? false,
                    takes: (s["takes"] as? [[String: Any]] ?? []).map { t in
                        let a = t["asset"] as? String ?? ""
                        return PlanTake(
                            asset: a, from: t["from"] as? String ?? "",
                            state: takes[a]?["state"] as? String ?? "gone",
                            name: takes[a]?["name"] as? String ?? "",
                            preview: t["preview"] as? Bool ?? false,
                            job: takes[a]?["job"] as? String
                                ?? t["job"] as? String ?? "")
                    },
                    take: s["take"] as? String ?? "")
                seg.promptState = st["prompt"] as? String ?? "none"
                seg.enhancedState = st["enhanced_prompt"] as? String ?? "none"
                seg.raw = pr["raw"] as? String ?? ""
                seg.enhancedText = pr["enhanced_text"] as? String ?? ""
                seg.use = pr["use"] as? String ?? "raw"
                seg.names = pr["names"] as? [String: String] ?? [:]
                seg.generationState = st["generation"] as? String ?? "none"
                seg.continuationState =
                    st["continuation"] as? String ?? "none"
                seg.guide = int(st["guide"])
                seg.clipStart = int(st["clip_start"])
                seg.clipFrames = int(st["clip_frames"])
                seg.held = held.contains(id)
                seg.keepLatents = s["keep_latents"] as? Bool ?? true
                seg.regenerate = s["regenerate"] as? Bool ?? true
                seg.name = s["name"] as? String ?? ""
                seg.attention = (s["attention"] as? [String: Any])
                    .map(PlanAttention.init)
                seg.mode = s["mode"] as? String ?? "full"
                let pv = s["preview"] as? [String: Any] ?? [:]
                seg.previewModel = pv["model"] as? String ?? ""
                seg.previewPreference = pv["preference"] as? String ?? "speed"
                seg.previewCustom = pv["custom"] as? Bool ?? false
                seg.previewTuning = pv["tuning"] as? [String: Any] ?? [:]
                seg.previewSeed = (pv["seed"] as? NSNumber)?.intValue ?? -1
                let pz = previews[id] ?? [:]
                seg.previewRunsOn = pz["runs_on"] as? String ?? ""
                seg.previewWidth = int(pz["width"])
                seg.previewHeight = int(pz["height"])
                return seg
            }
        return PlanDoc(
            plan: plan, name: p["name"] as? String ?? "",
            scratch: p["scratch"] as? Bool ?? false,
            fpsNum: fps.first?.intValue ?? 24,
            fpsDen: fps.count > 1 ? fps[1].intValue : 1,
            width: int(d["width"]), height: int(d["height"]),
            refs: (d["refs"] as? [[String: Any]] ?? []).map {
                PlanRef(asset: $0["asset"] as? String ?? "",
                        kind: $0["kind"] as? String ?? "image")
            },
            ripple: d["ripple"] as? Bool ?? false,
            subjects: (d["subjects"] as? [[String: Any]] ?? []).map {
                PlanTrack(id: $0["id"] as? String ?? "",
                          name: $0["name"] as? String ?? "",
                          kind: $0["kind"] as? String ?? "subject",
                          blocks: blocks($0["blocks"]))
            },
            actions: blocks(d["actions"]),
            camera: blocks(d["camera"]),
            lighting: blocks(d["lighting"]),
            sound: Dictionary(uniqueKeysWithValues:
                PlanSoundTrack.allCases.map { ($0, blocks(d[$0.rawValue])) }),
            subtitles: blocks(d["subtitles"]),
            source: source,
            writing: (d["source"] as? [String: Any])?["writing"] as? Bool
                ?? false,
            segments: segs,
            guides: (d["guides"] as? [[String: Any]] ?? []).map {
                PlanGuide(id: $0["id"] as? String ?? "",
                          name: $0["name"] as? String ?? "",
                          kind: $0["kind"] as? String ?? "sound",
                          asset: $0["asset"] as? String ?? "",
                          start: int($0["start"]), inFrame: int($0["in"]),
                          outFrame: int($0["out"]),
                          length: int($0["length"]),
                          strength: ($0["strength"] as? NSNumber)?
                              .doubleValue ?? 1)
            },
            pins: (d["pins"] as? [[String: Any]] ?? []).map {
                PlanPin(id: $0["id"] as? String ?? "",
                        asset: $0["asset"] as? String ?? "",
                        start: int($0["start"]), steps: int($0["steps"]),
                        reference: $0["reference"] as? Bool ?? true)
            },
            pinsPictures: p["pins_pictures"] as? Bool ?? false,
            videoAttention: p["video_attention"] as? Bool ?? false,
            shots: (p["shots"] as? [[String: Any]] ?? []).map {
                PlanShot(id: $0["id"] as? String ?? "",
                         start: int($0["start"]), end: int($0["end"]),
                         actions: $0["actions"] as? [String] ?? [])
            },
            length: int(p["length"]),
            models: (p["models"] as? [[String: Any]] ?? []).map {
                PlanModelOption(id: $0["id"] as? String ?? "",
                                name: $0["name"] as? String ?? "",
                                ready: $0["ready"] as? Bool ?? false,
                                methods: $0["methods"] as? [String] ?? [],
                                frames: int($0["frames"]),
                                guide: int($0["guide"]))
            },
            running: p["running"] as? Bool ?? false)
    }

    func segment(_ id: String) -> PlanSegment? {
        segments.first { $0.id == id }
    }
    func block(_ id: String) -> (PlanBlock, String)? {
        if let b = actions.first(where: { $0.id == id }) {
            return (b, "actions")
        }
        if let b = camera.first(where: { $0.id == id }) {
            return (b, "camera")
        }
        if let b = lighting.first(where: { $0.id == id }) {
            return (b, "lighting")
        }
        if let b = subtitles.first(where: { $0.id == id }) {
            return (b, "subtitles")
        }
        for t in PlanSoundTrack.allCases {
            if let b = sound[t]?.first(where: { $0.id == id }) {
                return (b, t.rawValue)
            }
        }
        for t in subjects {
            if let b = t.blocks.first(where: { $0.id == id }) {
                return (b, t.id)
            }
        }
        return nil
    }
    /// A reference's label, as the prompt's tags draw it: "Image 2".
    func refLabel(_ i: Int) -> String {
        let r = refs[i]
        let n = refs[..<i].filter { sameKind($0.kind, r.kind) }.count + 1
        switch r.kind {
        case "video": return String(localized: "Video \(n)")
        case "audio": return String(localized: "Audio \(n)")
        default: return String(localized: "Image \(n)")
        }
    }
    /// The tag that names row place `i` ("<valtz_ref_img_0>").
    func refTag(_ i: Int) -> String {
        let r = refs[i]
        let n = refs[..<i].filter { sameKind($0.kind, r.kind) }.count
        let k = r.kind == "video" ? "vid" : r.kind == "audio" ? "aud" : "img"
        return "<valtz_ref_\(k)_\(n)>"
    }
    private func sameKind(_ a: String, _ b: String) -> Bool {
        func k(_ s: String) -> String {
            s == "video" || s == "audio" ? s : "image"
        }
        return k(a) == k(b)
    }
}

/// What the timeline has selected; the edit region follows it.
enum PlanSelection: Equatable {
    case block(String)         // a subject's, an action's, a camera block
    case shot(Int)
    case segment(String)
    case guide(String)
    case pin(String)
    case track(String)         // a subject track's header
}

// MARK: - The window's planner

@MainActor @Observable
final class PlannerModel {
    /// The Video card's Model menu item, in modelChoice's place (no model
    /// id is this).
    static let modelID = "valtz.multishot-planner"

    @ObservationIgnored weak var app: AppModel?
    /// The plan open, as last read.
    var doc: PlanDoc?
    var planId: String? { doc?.plan }
    var selection: PlanSelection?
    /// A new plan's rate (the card's Frame Rate row): [num, den].
    var rate: [Int] = [24, 1]
    /// The timeline: points a frame; its scissors; where it is scrolled.
    var zoom: CGFloat = 3
    var scissors = false
    var scrollX: CGFloat = 0
    /// Its content's width as laid out, inside the page's margins.
    @ObservationIgnored var timelineWidth: CGFloat = 0
    /// Each segment's enhance under way (its job).
    var enhancing: [String: String] = [:]
    /// Why a segment's Make was refused, until it is asked again.
    var refused: [String: String] = [:]
    /// Takes put on the stage as they began: each once, so leaving it
    /// for something else is left alone.
    @ObservationIgnored var offered: Set<String> = []
    /// The take shown in the take preview.
    var previewTake: String?
    /// Start pressed, its reply not back.
    var busyStarting = false
    /// The PLAYHEAD, in the plan's frames, and the rate it plays at (0
    /// paused): the playback row's, the ruler's. The stage follows it,
    /// showing the chosen take of the segment under it at its frame.
    var playhead = 0
    var playRate: Float = 0
    @ObservationIgnored var playClock: Timer?
    @ObservationIgnored var playFrom: (frame: Int, at: CFTimeInterval) =
        (0, 0)
    /// The plan's takes as one movie, and whether it is in the stage's
    /// place: from the playhead's first move until something else is put
    /// there.
    let reel = PlanReel()
    var reelOn = false
    /// The plan's SOURCE clip played in the takes' place (a plan written
    /// from a clip: its playback row's switch) -- not kept.
    var showSource = false
    /// The stage is being changed under the movie, which stays.
    @ObservationIgnored var keepsReel = false
    /// The timeline's headers' column, dragged at its edge.
    var nameWidth: CGFloat = 190
    /// The groups folded: "subjects", "guides".
    var folded: Set<String> = []
    /// Assets' thumbnails as loaded (takes, the prompt's references).
    var thumbs: [String: CGImage] = [:]
    @ObservationIgnored private var thumbsAsked: Set<String> = []

    /// An asset's thumbnail: cached, else asked for off the main thread.
    func thumb(_ asset: String) -> CGImage? {
        if let t = thumbs[asset] { return t }
        guard !asset.isEmpty, !thumbsAsked.contains(asset),
              let core = app?.core, let project = app?.projectId
        else { return nil }
        thumbsAsked.insert(asset)
        Task.detached { [weak self] in
            let url = core.thumbnail(project: project, asset: asset,
                                     maxPixels: 320)
            let img = url.flatMap {
                AppModel.thumbnailImage($0, maxPixels: 320)
            }
            await MainActor.run {
                guard let self else { return }
                if let img { self.thumbs[asset] = img }
                else { self.thumbsAsked.remove(asset) }
            }
        }
        return nil
    }

    /// A take's thumbnail asked for again (it was being made).
    func forgetThumb(_ asset: String) {
        thumbs[asset] = nil
        thumbsAsked.remove(asset)
    }

    static let rates: [(label: String, fps: [Int])] = OutputFields.rates
        .map { ($0.label, $0.fps.map { Int($0) }) }

    var rateLabel: String {
        let r = doc.map { [$0.fpsNum, $0.fpsDen] } ?? rate
        return Self.rates.first { $0.fps == r }?.label
            ?? String(format: "%g", Double(r[0]) / Double(max(1, r[1])))
    }

    // MARK: core calls

    private func op(_ action: String, _ extra: [String: Any] = [:],
                    refusal: ((String) -> Void)? = nil) -> CoreReply? {
        guard let app, let core = app.core, let project = app.projectId
        else { return nil }
        // Where what it makes goes: Gen's the scratch tray, until
        // accepted; anywhere else the project (core plan_scratch_).
        let said = extra.merging(["scratch": app.genMode]) { a, _ in a }
        let r = core.planOp(project: project, action, said)
        if !r.ok {
            app.flash(r.message, level: .error)
            refusal?(r.message)
            return nil
        }
        return r
    }

    /// The plan open, made the first time it is asked for: at the card's
    /// size and rate, the prompt row its references -- in the scratch
    /// tray on Gen.
    @discardableResult
    func ensurePlan() -> Bool {
        if doc != nil { return true }
        guard let app else { return false }
        if openKept() { return true }
        let d = app.dimensions
        guard let r = op("create", [
            "name": String(localized: "Multi-shot Plan"),
            "fps": rate, "width": d.width, "height": d.height,
            "refs": app.rowAssetIds,
        ]) else { return false }
        doc = PlanDoc.read(r.payload)
        return doc != nil
    }

    /// The project's newest plan where it is kept -- the library's; on
    /// Gen the scratch tray's, else the library's -- opened again, if
    /// there is one.
    private func openKept() -> Bool {
        guard let app, let r = op("list", [:]),
              let plans = r.payload["plans"] as? [[String: Any]]
        else { return false }
        func newest(scratch: Bool) -> String? {
            plans.filter { ($0["scratch"] as? Bool ?? false) == scratch }
                .compactMap { $0["asset"] as? String }
                .max()
        }
        guard let id = (app.genMode ? newest(scratch: true) : nil)
                ?? newest(scratch: false) else { return false }
        open(id)
        return doc != nil
    }

    /// The plan open is the scratch tray's: kept with the project -- its
    /// references with it, not its takes -- once saved to the library.
    var canSaveToLibrary: Bool { doc?.scratch == true }

    func saveToLibrary() {
        guard let app, let id = planId, canSaveToLibrary else { return }
        app.acceptScratch(id)
        reload()
    }

    /// A new plan begun beside the one open, which stays where it is kept:
    /// at the card's size and rate, its row empty.
    func startNew() {
        guard let app else { return }
        let was = doc
        leavePlan()
        app.promptAttachments.removeAll()
        app.promptChanged()
        let d = app.dimensions
        guard let r = op("create", [
            "name": String(localized: "Multi-shot Plan"),
            "fps": rate, "width": d.width, "height": d.height,
            "refs": [String](),
        ]) else {
            doc = was
            return
        }
        doc = PlanDoc.read(r.payload)
        // A tab of its own, the one before still open in its.
        app.syncPlanTab()
    }

    /// Nothing is laid out on the plan open: a new one would be the same.
    var isEmptyPlan: Bool {
        guard let d = doc else { return true }
        return d.segments.isEmpty && d.subjects.isEmpty && d.actions.isEmpty
            && d.camera.isEmpty && d.lighting.isEmpty && d.guides.isEmpty
            && d.pins.isEmpty && d.sound.values.allSatisfy(\.isEmpty)
            && d.subtitles.isEmpty
    }

    /// The plan open went with the tray (cleared, its tile removed): let
    /// go -- the page, if it is shown, on the kept one or a new one.
    func forgetIfGone() {
        guard let app, let id = planId, app.asset(id: id) == nil else {
            return
        }
        leavePlan()
        if app.promptImmersive && app.isPlanner { ensurePlan() }
    }

    /// The kept plan shown in the shrunk box: never one made just to be
    /// looked at, nor one opened over media the person has put in the row
    /// (a plan opened brings its own).
    func showKept() {
        guard doc == nil, let app, app.projectId != nil,
              app.promptRowEmpty else { return }
        _ = openKept()
    }

    func open(_ plan: String) {
        guard let r = op("read", ["plan": plan]) else { return }
        if let was = planId, was != plan { leavePlan() }
        doc = PlanDoc.read(r.payload)
        selection = nil
        giveCard()
    }

    /// The card and the row take the plan's: its rate, its size and its
    /// references (the plan is not changed by being opened) -- while they
    /// are its, not the words'.
    func giveCard() {
        guard let d = doc, let app, app.rowIsPlans else { return }
        rate = [d.fpsNum, d.fpsDen]
        let dim = app.dimensions
        if d.width > 0, d.height > 0,
           dim.width != d.width || dim.height != d.height {
            _ = app.setCustomSize("\(d.width)x\(d.height)")
        }
        let refs = d.refs.map(\.asset)
        if app.rowAssetIds != refs {
            app.promptAttachments.removeAll()
            _ = app.addAssetReferences(refs.filter { app.asset(id: $0) != nil })
        }
    }

    /// The plan open let go for another: its take off Gen's stage, the
    /// playhead at the start.
    private func leavePlan() {
        pause()
        hideReel()
        reel.drop()
        previewTake = nil
        playhead = 0
        app?.showGenPlanTake(nil)
        close()
    }

    /// Its project went: nothing open.
    func leaveProject() {
        leavePlan()
        thumbs = [:]
        thumbsAsked = []
        refused = [:]
        enhancing = [:]
        offered = []
    }

    func close() {
        doc = nil
        selection = nil
    }

    func reload() {
        guard let id = planId, let app, let core = app.core,
              let project = app.projectId else { return }
        let r = core.planOp(project: project, "read", ["plan": id])
        if r.ok {
            let was = doc
            doc = PlanDoc.read(r.payload)
            takeCard(since: was)
            followTakes()
        } else {
            // Gone (undone, removed): nothing open.
            doc = nil
            selection = nil
        }
    }

    /// The plan's size, rate or references changed elsewhere -- undone,
    /// the agent's -- taken by the card and the row: left as they were,
    /// they were given back to the plan at the next change made on them.
    private func takeCard(since was: PlanDoc?) {
        guard let was, let d = doc, let app, was.plan == d.plan,
              app.rowIsPlans else { return }
        if was.fpsNum != d.fpsNum || was.fpsDen != d.fpsDen {
            rate = [d.fpsNum, d.fpsDen]
        }
        let dim = app.dimensions
        if was.width != d.width || was.height != d.height,
           dim.width != d.width || dim.height != d.height {
            _ = app.setCustomSize("\(d.width)x\(d.height)")
        }
        let refs = d.refs.map(\.asset)
        if was.refs.map(\.asset) != refs, app.rowAssetIds != refs {
            app.promptAttachments.removeAll()
            _ = app.addAssetReferences(
                refs.filter { app.asset(id: $0) != nil })
        }
    }

    /// Ops in order, one undo step; the ids the adds made.
    @discardableResult
    func edit(_ ops: [[String: Any]]) -> [String] {
        // A plan still being written from its clip is laid again as each
        // reading lands: an edit now would be lost.
        if doc?.writing == true {
            app?.flash(String(localized: "The plan is still being written from its clip: it can be edited once it is done."),
                       level: .info)
            return []
        }
        guard ensurePlan(), let id = planId,
              let r = op("edit", ["plan": id, "ops": ops]) else { return [] }
        let was = doc
        doc = PlanDoc.read(r.payload) ?? doc
        // A pin made a reference is in the row too.
        takeCard(since: was)
        return r.payload["made"] as? [String] ?? []
    }

    /// The segment can be made by an attention map: the engine has it and
    /// the model it runs takes one (catalog `video_attention`: H3's FL2VA,
    /// Ref2VA). The core refuses the rest by name.
    func mapsAttention(of s: PlanSegment) -> Bool {
        guard doc?.videoAttention == true else { return false }
        let m = s.config.runsOn
        return m.hasPrefix("minimax-h3-fl2va")
            || m.hasPrefix("minimax-h3-ref2va")
    }

    @discardableResult
    func edit(_ one: [String: Any]) -> String {
        edit([one]).first ?? ""
    }

    /// A picture pinned at a frame of the plan, selected -- in the
    /// prompt's row too, which names it.
    func pin(_ asset: String, at frame: Int) {
        guard let app, let a = app.asset(id: asset), a.kind == "image"
        else {
            app?.flash(String(localized: "Only a picture is pinned in time"),
                       level: .warning)
            return
        }
        if doc?.pinsPictures == false {
            app.flash(String(localized: "This engine does not pin pictures: update Valtz"), level: .warning)
            return
        }
        let made = edit(["op": "add_pin", "asset": asset,
                         "start": max(0, frame)])
        guard !made.isEmpty else { return }
        if !app.rowAssetIds.contains(asset) {
            _ = app.addAssetReferences([asset])
        }
        selection = .pin(made)
    }

    func buildPrompt(_ seg: String) {
        guard let id = planId,
              let r = op("build_prompt", ["plan": id, "segment": seg])
        else { return }
        doc = PlanDoc.read(r.payload) ?? doc
    }

    func enhancePrompt(_ seg: String) {
        guard let id = planId,
              let app,
              let r = op("enhance_prompt", [
                "plan": id, "segment": seg,
                "language": app.promptLanguage])
        else { return }
        if let job = r.job { enhancing[seg] = job }
        reload()
    }

    /// Make: the segment as its mode says (Full or its Preview), where
    /// Make's menu sends it (`runOn`, as Start's: "here", "member:<id>",
    /// "split"; nil the offload policy's). Each Make another take.
    func generate(_ seg: String, runOn: String? = nil) {
        guard let id = planId else { return }
        var req: [String: Any] = ["plan": id, "segment": seg]
        if let runOn { req["run_on"] = runOn }
        refused[seg] = nil
        guard let r = op("generate", req, refusal: { [weak self] in
            self?.refused[seg] = $0
        }) else { return }
        sayDit([r.payload])
        if r.payload["held"] as? Bool == true {
            app?.flash(String(localized: "Held until the take it continues from is made"), level: .info)
        }
        reload()
    }

    /// Takes made on a DiT given for them, said: their model's own weights
    /// are not here, and none was chosen.
    private func sayDit(_ made: [[String: Any]]) {
        guard let d = made.lazy.compactMap({
            $0["runs_on_dit"] as? [String: Any] }).first,
              let m = d["model"] as? String, let on = d["dit"] as? String
        else { return }
        app?.flash(String(localized: "\(m)'s own weights are not here: made on \(on). Choose another in Favor's Custom."), level: .info)
    }

    /// The segment's latest take still being made, stopped (its other
    /// takes go on).
    func stop(_ seg: String) {
        guard let job = doc?.segment(seg)?.makingJob else { return }
        app?.cancel(job: job)
        reload()
    }

    /// Start: every segment without a current take made, in order, then
    /// put together -- in the scratch tray on Gen, on the timeline in
    /// Edit, in Assets alone in the Atlas.
    func start() {
        guard let app else { return }
        guard ensurePlan(), let id = planId else { return }
        syncCard()
        guard let d = doc, !d.segments.isEmpty else {
            app.flash(String(localized: "The plan has no segments yet: add one on its segment track."), level: .warning)
            return
        }
        var req: [String: Any] = ["plan": id]
        if app.genMode {
            req["landing"] = "tray"
        } else if app.screen == .atlas {
            req["landing"] = "library"
        } else {
            req["landing"] = "timeline"
            if let c = app.activeComposition?.id { req["onto"] = c }
        }
        guard let r = op("start", req) else { return }
        if r.payload["composition"] != nil {
            app.flash(String(localized: "Every segment was made: put together"), level: .info)
        } else {
            // Those sent and those held for the take before.
            let n = (r.payload["made"] as? [Any])?.count ?? 0
            app.flash(String(localized: "Making \(n) segment(s), then putting them together"), level: .info)
            refused = [:]
            sayDit(r.payload["made"] as? [[String: Any]] ?? [])
        }
        reload()
    }

    /// The card's size and rate -- and the prompt row, the plan's row --
    /// given to the plan where they differ.
    func syncCard() {
        guard let app, let d = doc, app.rowIsPlans else { return }
        let dim = app.dimensions
        var f: [String: Any] = [:]
        if dim.width != d.width || dim.height != d.height {
            f["width"] = dim.width
            f["height"] = dim.height
        }
        if rate != [d.fpsNum, d.fpsDen] { f["fps"] = rate }
        let row = app.rowAssetIds
        if row != d.refs.map(\.asset) { f["refs"] = row }
        guard !f.isEmpty else { return }
        // Taken out of the row, a picture pinned stays at its time and is
        // no reference any more: as one, it would be put back.
        let gone = Set(d.refs.map(\.asset)).subtracting(row)
        edit(d.pins.filter { $0.reference && gone.contains($0.asset) }
            .map { ["op": "set_pin", "pin": $0.id, "reference": false] }
            + [["op": "set", "fields": f]])
    }

    /// The size a segment's clip is made at: the plan's, or its
    /// preview's.
    func clipSize(of s: PlanSegment) -> PixelSize? {
        guard let d = doc, d.width > 0, d.height > 0 else { return nil }
        return s.isPreview && s.previewWidth > 0
            ? PixelSize(width: s.previewWidth, height: s.previewHeight)
            : PixelSize(width: d.width, height: d.height)
    }

    /// The core said something of it: read again.
    func heard(_ kind: String, _ p: [String: Any]) {
        guard let id = planId else { return }
        switch kind {
        case "plan.changed", "plan.assembled", "plan.failed":
            guard p["plan"] as? String == id else { return }
            reload()
            // A segment that waited for the take before, then refused.
            if let seg = p["segment"] as? String, let e = p["refused"] as? [String: Any] {
                let why = L10n.coreMessage(e)
                refused[seg] = why
                app?.flash(why, level: .error)
            }
            if kind == "plan.assembled" {
                app?.flash(String(localized: "The plan's takes are put together"), level: .info)
            } else if kind == "plan.failed" {
                app?.flash(String(localized: "The plan was not put together: a segment failed"), level: .error)
            }
        case "job.finished", "job.failed", "job.cancelled", "job.queued":
            if doc?.running == true || !enhancing.isEmpty {
                // Ended by its own job's event alone: this is heard before
                // the app has the job, and a job just queued, not in its
                // list yet, read as gone -- its circle never showed.
                if kind != "job.queued", let ended = p["job"] as? String {
                    // A segment's Enhance that failed is said: the app
                    // tells only the prompt box's own (its enhanceJob),
                    // and its spinner just stopped -- silent.
                    let mine = enhancing.contains { $0.value == ended }
                    enhancing = enhancing.filter { $0.value != ended }
                    if mine && kind == "job.failed" {
                        app?.flash(L10n.coreMessage(p), level: .error)
                    }
                }
                reload()
            }
        default:
            break
        }
    }

    // MARK: the timeline's zoom

    nonisolated static let leastZoom: CGFloat = 0.05

    /// The whole plan in sight: to the last end of anything on it --
    /// segments, actions, subjects, guides -- in the `width` its content
    /// has, the names' column taken off.
    func fitTimeline(width: CGFloat) {
        zoom = fittedZoom(width: width, names: nameWidth)
        scrollX = 0
    }

    func fittedZoom(width: CGFloat, names: CGFloat) -> CGFloat {
        var end = doc?.length ?? 0
        if let d = doc {
            for b in d.actions + d.camera + d.lighting + d.subtitles
                + d.subjects.flatMap(\.blocks) { end = max(end, b.end) }
            for b in d.sound.values.joined() { end = max(end, b.end) }
            for g in d.guides { end = max(end, g.end) }
            for n in d.pins { end = max(end, n.start + 1) }
        }
        let room = max(40, width - names - 8 - 12)
        return min(40, max(Self.leastZoom, room / CGFloat(max(24, end))))
    }

    /// The timeline's ruler and rows, as the folded groups leave them.
    var timelineHeight: CGFloat {
        let subjects = folded.contains("subjects")
            ? 0 : doc?.subjects.count ?? 0
        let guides = folded.contains("guides") ? 0 : doc?.guides.count ?? 0
        return PlannerTimelineView.rulerHeight
            + PlannerTimelineView.rowHeight * CGFloat(
                subjects + guides + 8 + PlanSoundTrack.allCases.count)
    }

    // MARK: helpers

    func seconds(_ frames: Int) -> String {
        let fps = doc?.fps ?? 24
        return String(format: "%.2f s", Double(frames) / fps)
    }

    func timecode(_ frames: Int) -> String {
        let fps = doc?.fps ?? 24
        let s = Double(frames) / fps
        return String(format: "%d:%05.2f", Int(s) / 60,
                      s.truncatingRemainder(dividingBy: 60))
    }

    /// Frames from "2 s", "48 frames", "1.5": the card's Length field's.
    func frames(_ text: String) -> Int? {
        AppModel.parseClipLength(text, fps: doc?.fps ?? 24)
            .map { Int($0.rounded()) }
    }

    /// A subject's or the row's name as the edit region shows it in
    /// words ("@[Fox]", "@[Image 1]"), and back to the core's tags.
    func shown(_ text: String) -> String {
        guard let d = doc else { return text }
        var s = text
        for i in d.refs.indices {
            s = s.replacingOccurrences(of: d.refTag(i),
                                       with: "@[\(d.refLabel(i))]")
        }
        for t in d.subjects {
            s = s.replacingOccurrences(of: "<valtz_subject_\(t.id)>",
                                       with: "@[\(subjectName(t))]")
        }
        return s
    }

    func stored(_ text: String) -> String {
        guard let d = doc else { return text }
        var s = text
        for i in d.refs.indices {
            s = s.replacingOccurrences(of: "@[\(d.refLabel(i))]",
                                       with: d.refTag(i))
        }
        for t in d.subjects {
            s = s.replacingOccurrences(of: "@[\(subjectName(t))]",
                                       with: "<valtz_subject_\(t.id)>")
        }
        return s
    }

    func subjectName(_ t: PlanTrack) -> String {
        t.name.isEmpty
            ? (t.kind == "environment" ? String(localized: "Environment")
                                       : String(localized: "Subject"))
            : t.name
    }

    func modelName(_ id: String) -> String {
        doc?.models.first { $0.id == id }?.name
            ?? app?.modelName(id) ?? id
    }

    /// The methods a segment's model continues by.
    func methods(of s: PlanSegment) -> [String] {
        doc?.models.first { $0.id == s.runsOn }?.methods
            ?? ["reference", "latents", "through"]
    }

    static func methodLabel(_ m: String) -> String {
        switch m {
        case "reference": String(localized: "Its Last Seconds as a Reference")
        case "latents": String(localized: "From Its Kept Latents")
        case "through": String(localized: "Through Its End")
        case "cleaned": String(localized: "Through Its End, Cleaned")
        default: String(localized: "None")
        }
    }
}

// MARK: - AppModel: the planner chosen

extension AppModel {
    /// The Video card runs the Multi-shot Planner.
    var isPlanner: Bool {
        activeModality == .video && plannerOn
    }

    /// A plan asset opened (Assets, the tray, the Atlas): the Video card
    /// on the planner, the Prompt Editor on it.
    func openPlan(_ id: String) {
        if planner.planId != id { planner.setShowSource(false) }
        withAnimation(Self.motion) { openPlannerSide(id) }
        if promptImmersive {
            withAnimation(Self.motion) { syncPlanTab() }
        } else {
            enterImmersivePrompt()
        }
    }

    /// The card's Edit: into the planner, as the box's expand button.
    func editPlan() {
        guard planner.ensurePlan() else { return }
        planner.syncCard()
        if !promptImmersive { enterImmersivePrompt() }
    }

    /// An asset is a plan (a text tagged "plan").
    func isPlanAsset(_ a: AssetDTO) -> Bool {
        a.kind == "text" && (a.tags ?? []).contains("plan")
    }
}

extension AppModel {
    /// The plan's takes as one movie in the stage's place.
    var planReelShown: Bool {
        promptImmersive && isPlanner && planner.reelOn
    }

    /// What is on the stage, the editor's or Gen's: changed, the plan's
    /// movie is no longer over it.
    var stageHolds: String {
        [viewedAsset, stageAssetId, genPlanTake, generationJob]
            .map { $0 ?? "-" }.joined(separator: "|")
            + "|" + genStage.joined(separator: ",")
    }
}

// MARK: - Latents

extension PlannerModel {
    /// The segment after `s` continues from its latents (from them
    /// carried, through its end, cleaned): they are kept, whatever was
    /// asked (the core keeps them so).
    func latentsNeeded(after s: PlanSegment) -> Bool {
        guard let segs = doc?.segments,
              let i = segs.firstIndex(where: { $0.id == s.id }),
              i + 1 < segs.count else { return false }
        return ["latents", "through", "cleaned"]
            .contains(segs[i + 1].method)
    }
}

// MARK: - The card's memory

extension PlannerModel {
    /// A segment's settings kept in the Video target's slot `n`: its
    /// model, Favor, Custom's values and seed (the card's memory).
    func keepMemory(of segment: PlanSegment, in n: Int) {
        guard let app else { return }
        // The settings shown: its own, or its preview's.
        let c = segment.config
        var m = GenerationMemory()
        m.model = c.model
        m.preference = c.custom ? Preference.custom.rawValue : c.preference
        m.customBase = c.preference
        if c.custom, let info = app.core?.tuning(
            model: c.runsOn, preference: c.preference,
            edit: false, size: clipSize(of: segment),
            regenerate: segment.regenerate, overrides: c.tuning) {
            m.tuning = info.tuning
            m.tuningModel = c.runsOn
        }
        m.seed = c.seed >= 0 ? String(c.seed) : nil
        m.keepLatents = segment.keepLatents
        app.keepGenerationMemory(m, .video, n)
    }

    /// Slot `n` recalled into a segment: a model the plan offers, Favor,
    /// Custom's values, the seed. Empty: nothing.
    func recallMemory(_ n: Int, into segment: PlanSegment) {
        guard let app, let m = app.generationMemorySlot(.video, n) else {
            return
        }
        let custom = m.preference == Preference.custom.rawValue
        var op = segment.config.op(segment.id, [
            "custom": custom, "seed": Int(m.seed ?? "") ?? -1])
        if m.model != Self.modelID,
           doc?.models.contains(where: { $0.id == m.model }) == true
               || m.model.isEmpty {
            op["model"] = m.model
        }
        op["preference"] = custom ? (m.customBase ?? "balanced")
                                  : m.preference
        if custom, let t = m.tuning { op["tuning"] = t.json }
        if let k = m.keepLatents, !segment.isPreview { op["keep_latents"] = k }
        edit(op)
    }
}

// MARK: - Playback

/// The plan PLAYED: its chosen takes as one movie (PlanReel) in the
/// stage's place, the playhead where the movie is -- or, past its last
/// take and with none made, where a clock at the plan's rate is.
extension PlannerModel {
    /// The plan's shape.
    var aspect: CGFloat {
        guard let d = doc, d.width > 0, d.height > 0 else { return 16 / 9 }
        return CGFloat(d.width) / CGFloat(d.height)
    }

    /// The movie of the chosen takes that are made, in the stage's place;
    /// false with none.
    private func showReel() -> Bool {
        guard let app, let d = doc else { return false }
        // The source: one part, the clip from its start -- the plan's
        // frames are its times (laid from them).
        let source: [PlanReel.Part]? = showSource
            ? sourceURL.map { [.init(url: $0, start: 0,
                                    end: max(1, d.length), guide: 0)] }
            : nil
        let parts = source ?? d.segments.compactMap { s -> PlanReel.Part? in
            guard s.takes.contains(where: { $0.asset == s.take
                                            && $0.state == "made" }),
                  let url = app.asset(id: s.take)?.url else { return nil }
            return .init(url: url, start: s.start, end: s.end,
                         guide: s.guide)
        }
        guard !parts.isEmpty else {
            hideReel()
            return false
        }
        reel.prepare(.init(parts: parts, width: d.width, height: d.height,
                           fps: [d.fpsNum, d.fpsDen]))
        reel.player.isMuted = app.videoMuted
        if !reelOn {
            // What the stage played under it stops.
            if app.videoRate != 0 { app.playVideo(rate: 0) }
            if app.genPlayback.playing { app.genPlayback.pause() }
            reelOn = true
        }
        return true
    }

    /// The clip the plan was written from, where it is.
    var sourceURL: URL? {
        guard let d = doc, !d.source.isEmpty else { return nil }
        return app?.asset(id: d.source)?.url
    }

    /// The source shown in the takes' place, or the takes again -- where
    /// the playhead is, playing on if it played.
    func setShowSource(_ on: Bool) {
        guard on != showSource else { return }
        showSource = on
        seek(playhead)
    }

    /// The stage as it was under the movie.
    func hideReel() {
        guard reelOn else { return }
        if playRate != 0 { pause() }
        reel.pause()
        reelOn = false
    }

    /// The playhead put at `f` (the plan's frames), the stage with it.
    func seek(_ f: Int) {
        let len = doc?.length ?? 0
        playhead = max(0, min(f, max(0, len - 1)))
        playFrom = (playhead, CACurrentMediaTime())
        if showReel() { reel.go(to: playhead, rate: max(0, playRate)) }
    }

    /// Played at `rate` (1 forward, -1 backward), or paused (0).
    func play(_ rate: Float) {
        guard rate != 0 else { pause(); return }
        guard let d = doc, d.length > 1 else { return }
        if rate > 0, playhead >= d.length - 1 { playhead = 0 }
        if rate < 0, playhead <= 0 { playhead = d.length - 1 }
        playRate = rate
        // The clip left on the stage beneath the plan's movie stops: one
        // soundtrack at a time.
        if let app, app.videoRate != 0 { app.sendVideo(.play(0)) }
        seek(playhead)
        playClock?.invalidate()
        let clock = Timer(timeInterval: 1.0 / 60, repeats: true) {
            [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
        // Scrolled or dragged elsewhere, it goes on.
        RunLoop.main.add(clock, forMode: .common)
        playClock = clock
    }

    /// Paused where it is, the stage on its frame.
    func pause() {
        playClock?.invalidate()
        playClock = nil
        guard playRate != 0 else { return }
        playRate = 0
        if reelOn { reel.go(to: playhead, rate: 0) }
    }

    /// A frame on or back, paused -- its sound heard, as the stage's
    /// steps are.
    func step(_ n: Int) {
        pause()
        seek(playhead + n)
        if reelOn { reel.sound(at: playhead) }
    }

    /// Where |< and >| go: the start, the end, and where a segment or an
    /// action begins or ends.
    var events: [Int] {
        guard let d = doc else { return [0] }
        var e: Set<Int> = [0, max(0, d.length - 1)]
        for s in d.segments { e.insert(s.start); e.insert(s.end) }
        for b in d.actions { e.insert(b.start); e.insert(b.end) }
        return e.filter { $0 <= max(0, d.length - 1) }.sorted()
    }

    func event(next: Bool) {
        pause()
        let e = events
        let to = next ? e.first { $0 > playhead }
                      : e.last { $0 < playhead }
        seek(to ?? (next ? e.last ?? 0 : 0))
    }

    private func tick() {
        guard let d = doc, playRate != 0 else { return }
        let now = CACurrentMediaTime()
        let f: Int
        if playRate > 0, reelOn, let t = reel.playing {
            // Where the movie is; the clock from there, should it end.
            f = Int((t * d.fps + 0.01).rounded(.down))
            playFrom = (f, now)
        } else if playRate > 0, reelOn, reel.pending {
            playFrom = (playhead, now)
            return
        } else {
            f = playFrom.frame + Int(((now - playFrom.at) * d.fps
                                      * Double(playRate)).rounded(.down))
        }
        if f >= d.length - 1 || f <= 0 && playRate < 0 {
            playhead = max(0, min(f, d.length - 1))
            pause()
            return
        }
        guard f != playhead else { return }
        playhead = f
        // Backward, frame by frame.
        if playRate < 0, reelOn { reel.go(to: f, rate: 0) }
    }

    // MARK: takes being made

    /// The plan's takes under way kept as tasks the stage can watch, their
    /// previews as they come -- and the one running put on the stage as it
    /// begins, once, while the Planner is open: not over a task of another
    /// kind watched there, nor over an asset that is not the plan's.
    func followTakes() {
        guard let app, let d = doc else { return }
        for t in d.segments.flatMap(\.takes)
        where t.state == "making" && !t.job.isEmpty {
            if app.taskContexts[t.job] == nil,
               app.jobs[t.job]?.live ?? true {
                var ctx = AppModel.TaskContext(kind: .video, base: nil)
                ctx.plan = true
                ctx.started = app.jobs[t.job]?.started
                app.taskContexts[t.job] = ctx
            }
            guard app.isPlanner, app.promptImmersive, playRate == 0,
                  app.jobs[t.job]?.state == "running",
                  !offered.contains(t.job) else { continue }
            if !app.genMode {
                if let w = app.generationJob,
                   app.taskContexts[w]?.plan != true { continue }
                if let v = app.viewedAsset, !d.segments.contains(where: {
                    $0.takes.contains { $0.asset == v } }) { continue }
            }
            offered.insert(t.job)
            watchTake(t)
        }
    }

    /// A take being made on the stage: its preview as it denoises, its
    /// phase and time under it -- Gen's stage in its tile, the editor's as
    /// a clip Start made.
    func watchTake(_ t: PlanTake) {
        guard let app, !t.job.isEmpty else { return }
        hideReel()
        if app.asset(id: t.asset) == nil { app.reloadAssets() }
        if !app.tasks.contains(where: { $0.job == t.job }) {
            app.reloadTasks()
        }
        if app.genMode {
            app.showGenPlanTake(t.asset)
        } else {
            app.watchTask(t.job)
        }
    }

    /// A take made (or not): the one the stage watched is what it shows --
    /// failed or stopped, what it showed before.
    func takeLanded(_ id: String, made: Bool, watched: Bool,
                    back: AssetDTO?) {
        guard let app else { return }
        reload()
        forgetThumb(id)
        // The plan played over it: the stage under it changes unseen.
        if reelOn {
            keepsReel = true
            Task { @MainActor [weak self] in
                try? await Task.sleep(for: .milliseconds(400))
                self?.keepsReel = false
            }
        }
        if app.genMode {
            guard app.genPlanTake == id else { return }
            if made { showTake(id) } else { app.showGenPlanTake(nil) }
            return
        }
        // The next take, begun already (reload() above put it there),
        // keeps the stage.
        guard watched, app.generationJob == nil else { return }
        if made, let a = app.asset(id: id) {
            // At once, not the animated swap a click has: that puts it
            // there a moment later, over the next take just begun.
            app.viewAsset(a, quiet: true)
            if doc?.running != true { app.askAutoplay(id) }
        } else if let back {
            app.putOnStage(back)
        } else {
            app.clearStage()
        }
    }

    /// Why a take was not made, kept by its segment.
    func takeFailed(_ job: String, _ why: String) {
        if let s = doc?.segments.first(where: {
            $0.takes.contains { $0.job == job } }) {
            refused[s.id] = why
        }
    }

    /// A take clicked in the Takes row, shown on the stage: Gen's -- the
    /// stage in the editor's left column -- or the editor's.
    func showTake(_ id: String) {
        guard let app, let a = app.asset(id: id) else { return }
        hideReel()
        if app.genMode {
            app.showGenPlanTake(id)
            app.syncGenPlayback()
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.2) {
                app.genPlayback.seek(0)
            }
        } else {
            app.viewAsset(a)
        }
    }
}
