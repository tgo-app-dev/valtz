import Foundation

/// Decoders for the JSON documents the controller returns. Field names
/// mirror the C++ side (snake_case, converted automatically).
enum DTO {
    static func decode<T: Decodable>(_ type: T.Type, _ data: Data) -> T? {
        let d = JSONDecoder()
        d.keyDecodingStrategy = .convertFromSnakeCase
        return try? d.decode(type, from: data)
    }

    static func decode<T: Decodable>(_ type: T.Type, _ any: Any?) -> T? {
        guard let any, JSONSerialization.isValidJSONObject(any),
              let data = try? JSONSerialization.data(withJSONObject: any)
        else { return nil }
        return decode(type, data)
    }
}

struct HardwareInfo: Decodable, Sendable {
    var chip: String
    var modelId: String
    var osVersion: String
    var ramGb: Int
    var perfCores: Int
    var efficiencyCores: Int
    var gpuCores: Int
    var gpuMatrixCores: Bool
    /// Neural Engine cores (0: not known).
    var aneCores: Int?
    var gpuWorkingSetGb: Double
    var thermal: String
    var assistantModel: String?
}

struct ModelOption: Decodable, Sendable, Hashable {
    var model: String
    var name: String
    var state: String      // missing | partial | installed
    var fits: Bool
    /// Being downloaded: a job asked of it waits for the download.
    var downloading: Bool?
    var diskGb: Double
    var minRamGb: Int
    var dir: String
    /// Rebuilds a scene from views (Depth Anything 3): a picture read
    /// whole, or a clip -- and the long sides it is read at.
    var scene: Bool?
    var sizes: [Int]?
    /// Its motion kept (NoPo4D): moving Gaussians from a clip alone.
    var moving: Bool?
    /// One picture alone (DA3 Mono / Metric): a photo's cloud, no clip.
    var pictureOnly: Bool?
}

/// What the model field's Auto picks for one modality and op (core
/// Controller::auto_models): `chosen` is "" when nothing in `models` runs
/// here yet.
struct AutoChoice: Decodable, Sendable {
    struct Model: Decodable, Sendable {
        var model: String
        var name: String
        var runs: Bool
    }
    var chosen: String
    /// `chosen` is downloading (none runs now): its job waits for it.
    var waits: Bool?
    var models: [Model]
}

struct CapabilityStatus: Decodable, Sendable, Identifiable {
    var capability: String
    var label: String       // English, from the core's catalog
    /// `label` in the user's language, by the capability's stable id.
    var localizedLabel: String { Self.localizedLabel(capability, label) }

    /// A capability named in the user's language by its id -- a fleet
    /// member's, which comes without a label (`english`: the catalog's,
    /// else the id read as words).
    static func localizedLabel(_ capability: String,
                               _ english: String? = nil) -> String {
        switch capability {
        case "text-to-image": String(localized: "Text to image")
        case "image-edit": String(localized: "Image edit")
        case "text-to-video": String(localized: "Text to video")
        case "image-to-video": String(localized: "Image to video")
        case "reference-to-video": String(localized: "Reference to video")
        case "upscale-image": String(localized: "Image upscale")
        case "upscale-video": String(localized: "Video upscale")
        case "live-preview": String(localized: "Live preview")
        case "prompt-enhance": String(localized: "Prompt enhancement")
        case "intent": String(localized: "Intent detection")
        case "caption": String(localized: "Image captioning")
        case "alpha-output": String(localized: "Transparent output")
        case "audio-output": String(localized: "Video with audio")
        case "audio-transcribe": String(localized: "Transcribe audio")
        case "video-summary": String(localized: "Video summary")
        case "audio-separate": String(localized: "Separate audio")
        case "audio-separate-lead": String(localized: "Separate lead vocals")
        case "micro-agent": String(localized: "Micro agent")
        case "text-to-audio": String(localized: "Text to audio")
        case "text-to-speech": String(localized: "Text to speech")
        case "image-to-mesh": String(localized: "Picture to mesh")
        case "image-to-gaussians": String(localized: "Picture to 3-D Gaussians")
        default: english ?? capability.replacingOccurrences(of: "-", with: " ")
        }
    }
    var availability: String  // ready | needs-download | needs-more-ram | ...
    var chosen: String
    var options: [ModelOption]
    var id: String { capability }
}

struct CatalogModel: Decodable, Sendable, Identifiable {
    var id: String
    var name: String
    var family: String
    var role: String
    var hfPath: String
    var capabilities: [String]
    var diskGb: Double
    var diskMeasured: Bool
    var minRamGb: Int
    var rank: Int
    var license: String
    var gated: Bool
    var notes: String
    /// The grid its pictures are made on: sizes are multiples of it.
    var sizeAlign: Int?
    /// What its prompts call an edit's n-th picture ("<image{n}>"); empty
    /// when it has no such tags.
    var referenceTag: String?
    /// The steps each preference runs here ("speed", "balanced",
    /// "quality") -- a few-step adapter's when it is installed -- and that
    /// adapter's name ("" without one).
    var steps: [String: Int]?
    var turbo: String?
    /// Each preset ("speed", "balanced", "quality") as it runs here: its
    /// steps, its few-step adapter, the LoRAs it needs and lacks, the
    /// switches it sets (core Controller::preset_summary).
    var presets: [String: PresetSummary]?
    /// Its configuration alone here (core catalog `frame`: MiniMax H3's
    /// partitions laid from the text encoder): it runs only with a DiT
    /// given apart in Custom -- the core says so at Start.
    var isFrame: Bool?
    /// A clip's lengths: frames = offset + n × step, at `fps`; its default
    /// and longest. Nil for a model that makes pictures.
    var frameGrid: FrameGrid?
    var fps: Double?
    var frames: Int?
    var maxFrames: Int?
    /// A sound's longest: the model decides a song's length, up to this.
    var maxSeconds: Double?
    /// How a song model reads its prompt (catalog engine.vpipe.song):
    /// its description in lines (MiniMax-Music3), whether it sings only
    /// to lyrics, and whether it plans a score first (YuE2: nil, nil,
    /// nil -- tags, lyrics or none, a score).
    var songCaption: Bool?
    var lyricsRequired: Bool?
    var plansScore: Bool?
    /// The plans it tells apart (ACE Music: "full", "off" -- no melody
    /// alone); nil all three.
    var scorePlans: [String]?
    /// A SOUND EFFECT, not a song (MOSS-SoundEffect): the whole prompt
    /// its caption, as long as asked -- the Length row's seconds, and its
    /// Auto's.
    var soundEffect: Bool?
    var songLengths: [Int]?
    var defaultSeconds: Double?
    /// How a continuation's prompt opens, as its model was trained
    /// ("[video continuation + audio reference]"); nil for one without.
    var continuation: String?
    /// It has a prompt outline (catalog `prompting.outline`): an empty
    /// prompt box can start from it.
    var hasOutline: Bool?
    /// What its enhanced prompt may be written in ("en", "zh") or as
    /// ("json", "plain"): the full editor's choice (catalog
    /// `prompting.languages`, `prompting.formats`).
    var promptLanguages: [String]?
    var promptFormats: [String]?
    /// A clip model that ends on a picture as well as opening on one
    /// (catalog `last_frame`: MiniMax H3 FL2VA).
    var lastFrame: Bool?
    /// A clip model that reads the row's pictures as REFERENCES beside
    /// its keyframes (catalog `references.with_keyframes`: FL2VA, as
    /// Ref2VA reads them -- zero-shot).
    var referencesBeside: Bool?
    /// A clip model made TO A SOUND (catalog `audio_guide`: FL2VA): the
    /// row's sound pinned over the clip, the picture following it.
    var audioGuide: Bool?
    /// ...held clean as the clip's own SOUNDTRACK (catalog `soundtrack`:
    /// FL2VA, Ref2VA), and how many pictures it is PINNED to at its
    /// frames (catalog `pins`), 0 for none -- where the engine does
    /// (vpipe's minimax-h3-pins/1).
    var soundtrack: Bool?
    var pins: Int?
    /// A clip model that FOLLOWS A CONTROL CLIP (catalog `controlnet`:
    /// FL2VA's ControlNet) -- its ControlNet's id; "" or nil for none.
    var controlnet: String?
    /// ...and where the engine lays it BESIDE a first or last frame,
    /// references, a sound or a clip continued through its end (vpipe's
    /// minimax-h3-control-beside-conditions/1); else from words alone.
    var controlBeside: Bool?
    /// It follows SEVERAL control clips at once (the engine's
    /// several_controls): a depth beside a pose, their contributions
    /// summed.
    var controlsSeveral: Bool?
    /// A Vidu S3 task (DESIGN §4y): "avatar", a picture made to speak the
    /// row's sound; "editing", the row's clip edited. Nil for any other.
    var viduTask: String?
    /// It continues a clip THROUGH its tail (FL2VA's guide, DESIGN §4e):
    /// the frames of the tail its first ones redo (22); nil for one that
    /// continues from references, or none.
    var continuesThrough: Int?
    /// ...only where the request asks (Ref2VA, whose continuations read
    /// the clip as a reference unless it says through).
    var continuesThroughAsked: Bool?
    /// ...its guide CLEANED where it can be (FL2VA's).
    var cleansGuide: Bool?
    /// It keeps its clip's latents when asked (catalog `keeps_latents`:
    /// MiniMax H3) -- the generation card's Latents row.
    var keepsLatents: Bool?
    /// Its pictures may be made on a transparent background (catalog
    /// `prompting.transparent`: Qwen-Image 2.1's).
    var transparent: Bool?
    /// How many references the prompt's row may hold for it (catalog
    /// `edit.max_references`: an edit's pictures, the base among them;
    /// `references`: a clip's, by kind and in all) -- a folder dropped on
    /// the row fills it up to them. Nil: it says nothing.
    var maxReferences: Int?
    var referenceLimits: ReferenceLimits?
    struct ReferenceLimits: Decodable, Sendable, Hashable {
        var pictures: Int
        var clips: Int
        var sounds: Int
        var total: Int
    }
    /// The longest side it makes (catalog `max_edge`: FLUX.3 Image
    /// Klein's 4096) -- its 4K size offered; nil when it says nothing.
    var maxEdge: Int?
    /// A clip model's Large on its short side (catalog `large_short_side`:
    /// MAGI-2's 1088, what it is made for -- 1920 × 1088 at 16:9); nil:
    /// 768P.
    var largeShortSide: Int?
    /// Its REFINER past the size it was trained at (catalog `regenerate`:
    /// MiniMax H3 FL2VA past 768 on the short side is drafted at 768 and
    /// regenerated by Open-H3-Regenerate-2K; DESIGN §4q); nil for none.
    var regenerate: Regenerate?
    struct Regenerate: Decodable, Sendable, Hashable {
        /// Its refiners, Auto's order: Open-H3-Regenerate-2K, then its
        /// IC refine (Settings › Upscaling's High-Res Pass With).
        var with: [String]
        var above: Int
        var draft: Int
    }
    /// A quantized variant of `quantizeFrom` (its bits): listed as that
    /// one -- Favor picks the file (core Controller::weights_variant_).
    var quantizeFrom: String?
    var quantizeBits: Int?
    /// Speech: how many voices one text may carry (Drama 3's 16 speakers;
    /// MOSS-TTS one), and whether it is paced to a length asked for.
    var speakers: Int?
    var speechLength: Bool?
}

/// A prompt as a song's words (core assist::split_song): its style, and
/// its lyrics under section headers -- how many sections, how many sung
/// lines.
struct SongWords: Sendable, Equatable {
    var style: String
    var lyrics: String
    var sections: Int
    var lines: Int

    static let none = SongWords(style: "", lyrics: "", sections: 0, lines: 0)
}

/// A Favor preset as it runs here (core Controller::preset_summary).
struct PresetSummary: Decodable, Sendable, Hashable {
    struct Lora: Decodable, Sendable, Hashable {
        var id: String
        var name: String
    }
    var steps: Int
    /// Its few-step adapter's name; "" without one.
    var turbo: String
    /// The LoRAs it runs with, none of them downloaded: it cannot run.
    var missing: [Lora]
    var solAttn: Bool
    var sageAttn: Bool
    var i8Gemm: Bool
    /// The Neural Engine's share (before M5, on Fast and Med: core
    /// models/tuning.cc); nil from an older core.
    var aneFfn: Bool?
    var aneQkv: Bool?
    var motionCache: Bool
    /// Speech: the model's weights held at 8 bits (MOSS-TTS's
    /// `w8_weights`); nil for anything else.
    var w8: Bool?
}

struct FrameGrid: Decodable, Sendable, Hashable {
    var step: Int
    var offset: Int
}

struct ColorDTO: Decodable, Sendable, Hashable {
    var primaries: Int
    var transfer: Int
    var matrix: Int
    var range: Int
    var icc: String?

    /// Short label, following media/color.h's CICP code points.
    var label: String {
        if let icc, primaries == 2, transfer == 2 { return icc }
        let p: String = switch primaries {
        case 1: "709"
        case 9: "2020"
        case 11: "DCI-P3"
        case 12: "P3"
        case 2: String(localized: "untagged")
        default: "cicp \(primaries)"
        }
        let t: String = switch transfer {
        case 13: "sRGB"
        case 1, 6, 14, 15: "gamma"
        case 8: "linear"
        case 16: "PQ"
        case 18: "HLG"
        default: ""
        }
        return t.isEmpty ? p : "\(p) \(t)"
    }

    var isHDR: Bool { transfer == 16 || transfer == 18 }
}

struct FrameDTO: Decodable, Sendable, Hashable {
    var w: Int
    var h: Int
    var format: String
    var alpha: String
    var bits: Int
    var color: ColorDTO
}

/// A RefMod's summary (DESIGN §4s): MiniMax H3 reference latents, each
/// member a picture, a clip or a sound.
struct RefModDTO: Decodable, Sendable, Hashable {
    struct Member: Decodable, Sendable, Hashable {
        var name: String
        var kind: String       // image | video | audio
        var frames: Int
        var height: Int
        var width: Int
        var tokens: Int
        var seconds: Double
        var description: String?
    }
    var version: Int
    var tokens: Int
    var members: [Member]

    /// What it is named as in the prompt: its first picture's or clip's
    /// kind, else "audio".
    var namedAs: String {
        members.first { $0.kind != "audio" }?.kind
            ?? (members.isEmpty ? "video" : "audio")
    }
}

struct MediaInfoDTO: Decodable, Sendable, Hashable {
    var type: String
    var codec: String
    var codecName: String
    var frame: FrameDTO
    /// A clip's frame rate ([num, den]) and frame count.
    var fps: [Int]?
    var frames: Int?
    /// Its length, [num, den] seconds (a sound's, a clip's).
    var duration: [Int]?
    /// A clip's sound track: whether it has one.
    var audio: SoundTrackDTO?
    /// A RefMod's members (DESIGN §4s; core media::RefMod::to_json).
    var refmod: RefModDTO?

    var seconds: Double? {
        guard let d = duration, d.count == 2, d[1] > 0 else { return nil }
        return Double(d[0]) / Double(d[1])
    }

    /// A clip's length as a layer runs it: its PICTURE's frames (the
    /// movie's duration is its longest track, a soundtrack may run on
    /// past the last frame); without a count, the duration.
    var pictureSeconds: Double? {
        if let n = frames, n > 0, let r = frameRate { return Double(n) / r.fps }
        return seconds
    }

    var frameRate: FrameRate? {
        guard let f = fps, f.count == 2, f[0] > 0, f[1] > 0 else {
            return nil
        }
        return FrameRate(num: f[0], den: f[1])
    }
    /// What the camera or editor recorded, under EXIF's names
    /// (media/exif.h); nil when there is nothing.
    var exif: [String: ExifValue]?
}

/// A clip's sound track as the core reports it ([has, channels, rate]):
/// whether there is one. Anything else reads as none.
struct SoundTrackDTO: Decodable, Sendable, Hashable {
    var has = false

    init(from decoder: Decoder) throws {
        guard var c = try? decoder.unkeyedContainer() else { return }
        has = (try? c.decode(Bool.self)) ?? false
    }
}

/// An EXIF value as the core reports it: text or a number. Anything else
/// reads as text, so one odd value never drops the asset list.
enum ExifValue: Decodable, Sendable, Hashable {
    case text(String)
    case number(Double)

    init(from decoder: Decoder) throws {
        let c = try decoder.singleValueContainer()
        if let d = try? c.decode(Double.self) {
            self = .number(d)
        } else if let s = try? c.decode(String.self) {
            self = .text(s)
        } else {
            self = .text("")
        }
    }

    var text: String? {
        if case .text(let s) = self, !s.isEmpty { return s }
        return nil
    }

    var number: Double? {
        if case .number(let d) = self { return d }
        return nil
    }
}

struct RecipeDTO: Decodable, Sendable, Hashable {
    var op: String
    var model: String
    var params: RecipeParamsDTO?
    var inputs: [RecipeInputDTO]?
    var created: Int64?   // ms since 1970

    var createdDate: Date? {
        created.map { Date(timeIntervalSince1970: Double($0) / 1000) }
    }
}

/// How long a result took to make (core controller/job-timing.h): the
/// whole, and each phase it went through. Read leniently, as the recipe
/// is: a field of an unexpected type is dropped, never the asset list.
/// A state in the project's generation history (core
/// project::HistoryEntry): a generation's result as made, or an edit's
/// base as the model got it -- frozen, by the time it was.
struct HistoryEntryDTO: Decodable, Sendable, Identifiable, Hashable {
    var id: String
    /// Milliseconds since 1970.
    var created: Int64
    /// "base" | "result".
    var role: String
    var path: String
    var width: Int
    var height: Int
    var asset: String
    var version: Int
    var generation: String
    var label: String
    /// Drawn as the model got it (adjusted, cropped, developed): no
    /// file of the asset is this picture.
    var rendered: Bool
    /// A clip made: its frames and length (its movie is `path`); a
    /// song's length.
    var frames: Int?
    var seconds: Double?
    /// What `path` holds: "image", "video" or "audio"; nil from an older
    /// core (a clip then has frames).
    var kind: String?

    var url: URL { URL(fileURLWithPath: path) }
    var date: Date { Date(timeIntervalSince1970: Double(created) / 1000) }
    var isBase: Bool { role == "base" }
    var isClip: Bool { kind == "video" || (kind == nil && (frames ?? 0) > 0) }
    /// A song made: its sound is `path`.
    var isSound: Bool { kind == "audio" }
    /// A picture: what the compare takes.
    var isPicture: Bool { !isClip && !isSound }

    /// What the stage's caption calls it: "Base · 12:38".
    var caption: String {
        let t = date.formatted(date: .omitted, time: .shortened)
        return isBase ? String(localized: "Base · \(t)")
                      : String(localized: "Result · \(t)")
    }
}

struct TimingDTO: Decodable, Sendable, Hashable {
    var seconds: Double?
    var phases: [String: Double]?

    private enum K: String, CodingKey { case seconds, phases }

    init(from d: Decoder) throws {
        let c = try d.container(keyedBy: K.self)
        seconds = try? c.decodeIfPresent(Double.self, forKey: .seconds)
        phases = try? c.decodeIfPresent([String: Double].self, forKey: .phases)
    }
}

/// What a generation or edit was asked for. Every field is optional and
/// read leniently: a value of an unexpected type drops that field, never
/// the asset list it came with.
struct RecipeParamsDTO: Decodable, Sendable, Hashable {
    var prompt: String?
    var negative: String?
    var seed: String?     // shown, never computed with; may exceed Int64
    var steps: Int?
    var width: Int?
    var height: Int?
    /// A clip's: its frames, and the run-time adapter it ran with (a
    /// catalog id).
    var frames: Int?
    var lora: String?
    /// An enhanced prompt's: the model its suggestion was written for.
    var writtenFor: String?
    /// The LoRAs of one's own it ran with, by their files, in their slots'
    /// order ("lora_file", "lora2_file" .. "lora8_file": vpipe's eight).
    var loraFiles: [String] = []
    /// A song's: the score it planned (SongPlan's raw value) and the
    /// longest it was let run, seconds.
    var cot: String?
    var maxSeconds: Double?
    /// A program's drawing (DESIGN §4t): its rate.
    var fpsNum: Int?
    var fpsDen: Int?
    /// "scene": a program drawn as a 3-D scene (its three.js taken).
    var output: String?
    /// A batch's picture: how many pictures the batch was asked for,
    /// and how it ran them ("parallel" | "serial": set on a batch alone).
    var batchSize: Int?
    var batchMode: String?

    private enum K: String, CodingKey {
        case prompt, negative, seed, steps, width, height, frames, lora
        case cot, maxSeconds, writtenFor, fpsNum, fpsDen, output
        case batchSize, batchMode
    }

    /// Any key: the slots' files, read by name.
    private struct AnyKey: CodingKey {
        var stringValue: String
        var intValue: Int? { nil }
        init(stringValue: String) { self.stringValue = stringValue }
        init?(intValue: Int) { nil }
    }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: K.self)
        prompt = try? c.decode(String.self, forKey: .prompt)
        negative = try? c.decode(String.self, forKey: .negative)
        seed = (try? c.decode(UInt64.self, forKey: .seed)).map(String.init)
            ?? (try? c.decode(Int64.self, forKey: .seed)).map(String.init)
        steps = try? c.decode(Int.self, forKey: .steps)
        width = try? c.decode(Int.self, forKey: .width)
        height = try? c.decode(Int.self, forKey: .height)
        frames = try? c.decode(Int.self, forKey: .frames)
        lora = try? c.decode(String.self, forKey: .lora)
        writtenFor = try? c.decode(String.self, forKey: .writtenFor)
        // (Keys arrive camel-cased: "lora2_file" is "lora2File".)
        if let all = try? decoder.container(keyedBy: AnyKey.self) {
            loraFiles = (1...8).compactMap { k in
                try? all.decode(String.self, forKey: AnyKey(
                    stringValue: k == 1 ? "loraFile" : "lora\(k)File"))
            }
        }
        cot = try? c.decode(String.self, forKey: .cot)
        maxSeconds = try? c.decode(Double.self, forKey: .maxSeconds)
        fpsNum = try? c.decode(Int.self, forKey: .fpsNum)
        fpsDen = try? c.decode(Int.self, forKey: .fpsDen)
        output = try? c.decode(String.self, forKey: .output)
        batchSize = try? c.decode(Int.self, forKey: .batchSize)
        batchMode = try? c.decode(String.self, forKey: .batchMode)
    }
}

struct FrameSizeDTO: Decodable, Sendable, Hashable {
    var w: Int
    var h: Int
}

/// A clip's stack, ready for the player to draw (bridge stack_plan): its
/// plan's token, the frame it draws, its timeline, and the clips its
/// video layers show, in order -- the player's tracks.
struct StackPlayback: Equatable, Sendable {
    var plan: UInt64
    var width: Int
    var height: Int
    var frames: Int
    var rate: FrameRate
    var clips: [URL]
    /// Where each clip's spans play on the timeline: [at, length, source,
    /// source length] in seconds, per clip (core media::time_segments).
    var segments: [[[Double]]] = []
    /// What the player sounds: each layer's spans and its volume ramps
    /// ([second, gain]) -- or, when a pitch is shifted, the mixer's file.
    var audio: [StackAudio] = []
    var mix: URL? = nil
    var seconds: Double = 0
    /// Each layer where it lies in time, as the core resolved it (the
    /// timeline draws them).
    var layers: [StackSpan] = []

    /// Sound alone: nothing drawn (no renderer).
    var soundOnly: Bool { plan == 0 }

    /// What the player's composition is made of, hashed (`keyed`): a
    /// change rebuilds it; a new plan alone draws the frames again. Worked
    /// out once, as the plan is read off the main thread: spelled out, a
    /// ten-minute clip's segments were a megabyte of text a comparison,
    /// on the main thread, several times a plan.
    private(set) var shape = 0
    /// The shape but its sound's volumes: what changes with a gain alone
    /// is laid on the playing item (its audio mix), not a player made
    /// again.
    private(set) var soundlessShape = 0

    /// The plan with its shapes worked out.
    func keyed() -> StackPlayback {
        var h = Hasher()
        for c in clips { h.combine(c.path) }
        h.combine(width)
        h.combine(height)
        h.combine(frames)
        h.combine(rate.num)
        h.combine(rate.den)
        func numbers(_ rows: [[Double]]) {
            h.combine(rows.count)
            for r in rows {
                h.combine(r.count)
                for v in r { h.combine(v.bitPattern) }
            }
        }
        for s in segments { numbers(s) }
        for a in audio {
            h.combine(a.file.path)
            numbers(a.segments)
        }
        h.combine(mix?.path ?? "")
        var o = self
        o.soundlessShape = h.finalize()
        var v = Hasher()
        v.combine(o.soundlessShape)
        for a in audio {
            v.combine(a.volume.count)
            for r in a.volume { for x in r { v.combine(x.bitPattern) } }
        }
        o.shape = v.finalize()
        return o
    }
}

/// A layer of a timeline in time (core media::LayerTiming): its span in
/// timeline seconds -- `length` nil while it runs on to the end, as a
/// picture does -- what of its source shows there (`from` to `until`,
/// its seconds), what it is, and its file (a sound's waveform).
struct StackSpan: Equatable, Sendable {
    var id: String
    var start: Double
    var length: Double?
    var from: Double
    var until: Double?
    var timed: Bool
    var video: Bool
    var audioOnly: Bool
    var file: URL?
    /// Its source's BEATS where they fall, in timeline seconds (DESIGN
    /// §4v): those attached to what it shows.
    var beats: [Double] = []
    /// Its source's BOOKMARKS where they fall (DESIGN §4w): those of the
    /// transcripts and video summaries attached to what it shows.
    var bookmarks: [StackBookmark] = []
    /// What its source holds, in its seconds, and its speed while it is
    /// one (nil keyed, or untimed): how far its edges are dragged.
    var contentIn: Double?
    var contentOut: Double?
    var speed: Double?

    var end: Double? { length.map { start + $0 } }
}

/// A bookmark on a layer (core media::Bookmark): "speech", "sound" or
/// "scene", where it starts and ends in timeline seconds, its words.
struct StackBookmark: Equatable, Sendable {
    var kind: String
    var at: Double
    var end: Double
    var text: String
}

/// One layer's sound, as the player plays it.
struct StackAudio: Equatable, Sendable {
    var file: URL
    var segments: [[Double]]
    var volume: [[Double]]

}

/// Canvas Size (core media::StackCanvas): `w` x `h` pixels, the stack's
/// own frame's top-left at (x, y).
struct CanvasDTO: Decodable, Sendable, Hashable {
    var w: Int
    var h: Int
    var x: Double
    var y: Double
    /// The project's FRAME (core StackCanvas::framed): what its layers
    /// lie on, its own size, kept apart from any layer's; nil without one.
    var fw: Int?
    var fh: Int?

    /// Resized (Canvas Size): `w` x `h`, the frame at (`x`, `y`).
    var resized: Bool { w > 0 && h > 0 }
    var framed: Bool { (fw ?? 0) > 0 && (fh ?? 0) > 0 }
}

/// A folder of the asset list (core Project::folders).
struct FolderDTO: Decodable, Sendable, Hashable, Identifiable {
    var id: String
    var name: String
}

/// The asset list as the core sends it (bridge assets_json).
/// The ATLAS (core Controller::atlas): the project as a graph, laid out
/// -- each node's column, its row and height in slots.
struct AtlasDTO: Decodable, Sendable {
    var nodes: [AtlasNodeDTO]
    var edges: [AtlasEdgeDTO]
    var columns: Int
    /// Each column's kind: "asset" or "op" (a layer's chain spans
    /// several op columns); none from an older core: assets the even.
    var columnKinds: [String]?
    var height: Double
    /// What the project had written as it was read.
    var revision: String?
}

/// A node: an asset ("asset"), what made one ("op": a recipe's, a flat
/// copy's note), or a composition's layer ("layer") between what it
/// shows and the composition.
struct AtlasNodeDTO: Decodable, Sendable, Hashable, Identifiable {
    var id: String
    var type: String
    var asset: String?
    /// A destination's kind: "timeline", "still", "sound".
    var destination: String?
    var project: Bool?
    /// Nothing made from it, on no layer, not the project's: it may go.
    var leaf: Bool?
    /// Joined to nothing: in the grid under the graph.
    var loose: Bool?
    var op: String?
    var model: String?
    /// The asset an op makes; a layer's composition.
    var into: String?
    var layer: String?
    /// A layer's node: which step of its chain -- "look", "place",
    /// "sound", then "time" next to its composition -- each adjustment a
    /// node of its own.
    var step: String?
    var source: String?
    /// What a layer does: adjust, place, turn, keyed, speed, sound,
    /// timed, mask, hidden, locked, pinned.
    var look: [String]?
    var offset: Int?
    var duration: Int?
    var note: Bool?
    /// A GENERATE NODE (core generate_nodes): the node of type
    /// "generate" -- not run yet, or its result gone -- or the op of the
    /// result it made.
    var generate: GenerateNodeDTO?
    var column: Int
    var row: Double
    var height: Double

    var isAsset: Bool { type == "asset" }
}

extension AtlasNodeDTO {
    /// It is what `open` (AppModel.atlasNodeOpen) names: a generate
    /// node's id, or a placement node's own.
    func opens(_ open: String) -> Bool {
        generate?.id == open
            || (type == "layer" && step == "time" && id == open)
    }
}

/// An Atlas GENERATE NODE (DESIGN §10a Atlas; core generate_nodes): a
/// generation set up before it runs -- its target, its prompt (a text)
/// and its reference row, its model and settings -- and, once started,
/// frozen with the seed it ran with and what it made. (Its Custom
/// values are read apart: AtlasNodeTuning.)
struct GenerateNodeDTO: Decodable, Sendable, Hashable {
    struct Started: Decodable, Sendable, Hashable {
        var job: String
        var asset: String?
        var seed: Int64
        var seedGiven: Bool?
        var model: String?
    }
    var id: String
    /// "image" | "video" | "audio" -- or a prompt made: "bind" (a prompt
    /// bound with its row) | "enhance" (a prompt rewritten for `for`).
    var target: String
    var prompt: String?
    var refs: [String]
    /// Its prompt is BOUND: the row is the prompt's references, not its
    /// own to change.
    var bound: Bool?
    /// An enhance node's: what the prompt is written for ("image" |
    /// "video" | "audio"); `model` the model.
    var `for`: String?
    /// "": Auto's.
    var model: String
    /// "speed" | "balanced" | "quality": Favor, or the preset Custom
    /// starts from.
    var preference: String
    var custom: Bool
    var width: Int
    var height: Int
    var seconds: Double
    var plan: String?
    /// -1: random.
    var seed: Int64
    var started: Started?
    /// Recorded as it was asked -- the editor's Start, the agent's -- not
    /// set up here: Duplicate makes it again.
    var recorded: Bool?
    /// What its own settings do not say, as asked (core
    /// record_generation_): the picture edited, a clip continued and how,
    /// latents kept, references kept whole, lyrics apart, steps.
    var extra: Extra?

    struct Extra: Decodable, Sendable, Hashable {
        var baseAsset: String?
        var noBase: Bool?
        var mode: String?
        var keyframes: String?
        var continueFrom: String?
        var continueLatents: Bool?
        /// Through its end (FL2VA's guide, Ref2VA's asked), its guide
        /// cleaned; the tail read, seconds (0: the model's).
        var continueThrough: Bool?
        var cleanGuide: Bool?
        var tailSeconds: Double?
        var keepLatents: Bool?
        var whole: [String]?
        var referenceSound: Bool?
        var regenerate: Bool?
        var steps: Int?
        var lyrics: String?
        var score: String?
        var voices: [String]?
    }
}

/// An edge: "input" (with its role), "made", "layer", "into", "note".
struct AtlasEdgeDTO: Decodable, Sendable, Hashable {
    var from: String
    var to: String
    var kind: String
    var role: String?
    /// Into a generate node: its place in the node's reference row.
    var index: Int?
}

struct AssetListDTO: Decodable, Sendable {
    var ok: Bool
    var assets: [AssetDTO]
    var folders: [FolderDTO]
    /// What the project had written as it was read (assetsRevision).
    var revision: String?
}

/// An ASSET OPERATION (DESIGN §4j; core asset-ops.h) as this Mac can run
/// it: what is done to an asset with no prompt -- transcribed, summarized,
/// separated, upscaled. One protocol: the menus list these as the core
/// does, and each is asked for by its name (AppModel.runOperation).
struct AssetOperationDTO: Decodable, Sendable, Hashable, Identifiable {
    /// What it does to one kind of asset, and whether it can here.
    struct Take: Decodable, Sendable, Hashable {
        var kind: String
        var op: String
        var capability: String
        var ready: Bool
        var availability: String
        /// What Auto runs -- or would, once downloaded -- and where
        /// Settings › Capabilities lists it.
        var model: String
        var modelName: String
        var family: String
    }
    var name: String
    var label: String
    /// Done to a composition's layer (an upscale), not to the asset.
    var onLayer: Bool
    var makes: [String]
    var takes: [Take]
    var id: String { name }

    func take(_ kind: String) -> Take? { takes.first { $0.kind == kind } }

    /// Its menu item.
    var title: String {
        switch name {
        case "transcribe": String(localized: "Transcribe")
        case "summarize": String(localized: "Summarize Video")
        case "separate": String(localized: "Separate Vocals and Accompaniment")
        case "separate-lead": String(localized: "Separate Lead and Backing Vocals")
        case "beats": String(localized: "Detect Beats")
        case "shots": String(localized: "Detect Shots")
        case "upscale": String(localized: "Render Upscaled")
        case "interpolate": String(localized: "Render Interpolated")
        case "depth": String(localized: "Extract Depth")
        case "pose": String(localized: "Extract Pose")
        case "edges": String(localized: "Extract Edges")
        case "clay": String(localized: "Extract Clay")
        case "mesh": String(localized: "Make a Textured Mesh")
        case "gaussians": String(localized: "Make 3-D Gaussians")
        default: label
        }
    }

    /// What it makes, as the item's help.
    var help: String {
        switch name {
        case "transcribe": String(localized: "Its speech line by line, and the sounds heard, into a text asset")
        case "summarize": String(localized: "What it shows, scene by scene and as a whole, into a text asset")
        case "separate": String(localized: "Its voice and its accompaniment, each into a sound of its own")
        case "separate-lead": String(localized: "Its lead vocals and its backing vocals, each into a sound of its own. Best on a song's vocals: given a whole song, the accompaniment goes with the backing")
        case "beats": String(localized: "Where the beats of its music fall, into a text asset attached to it: on a timeline they are events, and drags snap to them")
        case "shots": String(localized: "Where each shot begins -- a cut, a dissolve, a fade -- and how the camera moves in it, into a text asset attached to it as bookmarks")
        case "upscale": String(localized: "The layer's picture or clip restored at the size it is shown")
        case "interpolate": String(localized: "The layer's clip at the rate its timeline shows it, the frames in between made by RIFE")
        case "depth": String(localized: "Its depth, grey -- near light, far dark -- a picture or clip beside it: a guide a clip can follow")
        case "pose": String(localized: "Its people's poses drawn as skeletons on black, a picture or clip beside it: a guide a clip can follow")
        case "edges": String(localized: "Its edges by Canny, white on black, a picture or clip beside it: a guide a clip can follow")
        case "clay": String(localized: "It as a 2-D clay model, grey under one light: people from Sapiens 2's normals, the rest from a depth model")
        case "mesh": String(localized: "Its object cut out and made a textured 3-D mesh by TRELLIS.2, into a mesh asset a 3-D scene can hold")
        case "gaussians": String(localized: "Its object cut out and made a cloud of 3-D Gaussians by TripoSplat, into an asset a 3-D scene can hold")
        default: label
        }
    }

    /// What to download, and where, while it cannot run.
    var needs: String {
        switch name {
        case "transcribe": String(localized: "Download Qwen3-ASR and Silero VAD in Settings › Capabilities › Listening to transcribe")
        case "summarize": String(localized: "Download Qwen3.5 9B in Settings › Capabilities › Agentic helpers to summarize")
        case "separate": String(localized: "Download BS-RoFormer in Settings › Capabilities › Stem Separation to separate")
        case "separate-lead": String(localized: "Download BS-RoFormer Karaoke in Settings › Capabilities › Stem Separation to separate lead vocals")
        case "beats": String(localized: "This vpipe has no beat tracker: install one with beat-track")
        case "depth": String(localized: "Download Depth Pro 2 in Settings › Capabilities › Depth Estimation to extract depth")
        case "pose": String(localized: "Download a pose model and the person detector in Settings › Capabilities › Pose Estimation to extract poses")
        case "edges": String(localized: "This vpipe has no edge detector: update Valtz for a newer one")
        case "clay": String(localized: "This engine draws no clay model: update Valtz for a newer one.")
        case "shots": String(localized: "Shots are found by Valtz's own plugin: start the engine to find them")
        case "mesh": String(localized: "Download TRELLIS.2 in Settings › Capabilities › To 3D to make a mesh")
        case "gaussians": String(localized: "Download TripoSplat in Settings › Capabilities › To 3D to make 3-D Gaussians")
        default: String(localized: "Download a model for it in Settings › Capabilities")
        }
    }

    /// Said as it starts on `asset`.
    func started(_ asset: String) -> String {
        switch name {
        case "transcribe": String(localized: "Transcribing \(asset): the transcript goes to Assets.")
        case "summarize": String(localized: "Summarizing \(asset): the summary goes to Assets.")
        case "separate": String(localized: "Separating \(asset): its vocals and accompaniment go to Assets.")
        case "separate-lead": String(localized: "Separating \(asset): its lead and backing vocals go to Assets.")
        case "beats": String(localized: "Finding the beats of \(asset): they go to Assets, attached to it.")
        case "shots": String(localized: "Finding the shots of \(asset): they go to Assets, attached to it as bookmarks.")
        case "depth": String(localized: "Extracting the depth of \(asset): it goes to Assets.")
        case "pose": String(localized: "Extracting the poses in \(asset): they go to Assets.")
        case "edges": String(localized: "Extracting the edges of \(asset): they go to Assets.")
        case "clay": String(localized: "Making a clay model of \(asset): it goes to Assets.")
        case "mesh": String(localized: "Making \(asset) a textured mesh: it goes to Assets.")
        case "gaussians": String(localized: "Making \(asset) 3-D Gaussians: they go to Assets.")
        default: title
        }
    }
}

/// What Detect Beats found (core media::Beats, its times kept there).
struct BeatsFoundDTO: Decodable, Sendable, Hashable {
    var tempo: Double
    var count: Int
}

/// A TASK of the queue (DESIGN §3a; core Controller::tasks): a job that
/// makes something -- a generation, an upscale, an export -- in the order
/// they run. `position` 0 is the one running (T0 in Assets).
struct TaskDTO: Decodable, Sendable, Hashable, Identifiable {
    var job: String
    var project: String
    /// The asset it makes ("" an export).
    var asset: String
    /// Every asset it makes, `asset` first: a separation's sources.
    var assets: [String]?
    /// The asset operation it is (transcribe, summarize, separate,
    /// upscale: DESIGN §4j); "" for anything else.
    var operation: String?
    /// What an export is of; an upscale's composition (`layer` its layer).
    var source: String?
    var layer: String?
    /// "generate" | "upscale" | "export".
    var kind: String
    var op: String
    var title: String
    /// "queued" | "running".
    var state: String
    var position: Int
    /// Where it runs: "local" -- one day, a peer.
    var runner: String
    /// Its DiT split with this member (DESIGN §11c): the other half
    /// runs there.
    var split: String?
    var progress: Double
    var destination: String?
    /// What it waits for to download (none: it is in line).
    var waiting: [String]?

    var id: String { job }
    /// Waiting for a download, before it joins the line.
    var waits: Bool { !(waiting ?? []).isEmpty }
    var running: Bool { state == "running" }
    /// "T0", "T1", ...: its place in its runner's queue.
    var badge: String { "T\(position)" }
}

struct RecipeInputDTO: Decodable, Sendable, Hashable {
    var role: String?
    var asset: String?
}

/// A multi-shot plan in sum, for its tile (core plan_summary).
struct PlanSummaryDTO: Decodable, Sendable, Hashable {
    var segments: Int
    var frames: Int
    var seconds: Double
    var width: Int
    var height: Int
    /// Nothing laid out on it yet.
    var empty: Bool
    /// Its first chosen take that is made, "" none.
    var take: String
}

struct AssetDTO: Decodable, Sendable, Identifiable, Hashable {
    var id: String
    var name: String
    var kind: String
    /// What a tag of the prompt names it as: its kind, a RefMod's first
    /// picture's or clip's (else its sound's).
    var namedAs: String {
        kind == "refmod" ? (info?.refmod?.namedAs ?? "video") : kind
    }
    var origin: String
    var head: Int
    var created: Int64
    var modified: Int64
    var sourcePath: String
    var linked: Bool
    var info: MediaInfoDTO?
    var path: String?
    var stale: String?
    var recipe: RecipeDTO?
    var linkState: String?  // ok | relocated | modified | missing
    /// Where its file was looked for when it is not there (an original
    /// moved, a blob gone from the package); nil when it is.
    var missing: String?
    /// Non-destructive changes recorded on the image (core
    /// project::Modifier), applied when a file is made from it.
    var modifiers: [ModifierDTO]?
    /// Its layer stack, bottom first (core project::Layer); nil or empty:
    /// the picture is its own image. Its layers' folders.
    var layers: [LayerDTO]?
    var layerFolders: [LayerFolderDTO]?
    /// How long its current version took to make; nil for a source, or a
    /// result made before it was kept.
    var timing: TimingDTO?
    /// The canvas it is shown on, when resized (core media::StackCanvas):
    /// its size, and where its own frame lies on it.
    var canvas: CanvasDTO?
    /// A clip's timeline length, in its frames; nil: its own.
    var timeline: Int?
    /// A still's pages (DESIGN §6a); nil: one.
    var pages: Int?
    /// With a canvas: the stack's own frame (its bottom layer through its
    /// crop), what its layers lie on.
    var ownFrame: FrameSizeDTO?
    /// The asset list's folder it is in; nil or "": the list's top.
    var folder: String?
    /// A song's score: the ABC it followed (core AssetVersion::outputs).
    var score: String?
    /// What it is beside its kind ("prompt": a captured prompt).
    var tags: [String]?
    /// A prompt's words, its media named by position
    /// ("<valtz_ref_img_0>"), and how much has been made from it -- once
    /// anything, it is kept as it is.
    var text: String?
    var uses: Int?
    /// A prompt's: the prompts made from it by the assistant's
    /// suggestions applied (not counted in `uses`).
    var enhanced: Int?
    /// A BOUND prompt's references, in order (the Atlas's bind node;
    /// through enhancements of it).
    var bound: [String]?
    /// A multi-shot plan's (a text tagged "plan"), in sum.
    var plan: PlanSummaryDTO?
    /// What it IS (core project::AssetClass, DESIGN §6a): "flat",
    /// "markup", "generated", "still", "composition".
    var assetClass: String?
    /// A composition's `path` is its STAND-IN: its bottom-most take of
    /// its own kind, for a poster, a size and what the player plays it
    /// as; the core draws the rest.
    var standIn: Bool?
    /// A composition's frame rate (a sound's counts milliseconds), its
    /// length in its frames, its transitions; whether it is the
    /// project's.
    var rateNum: Int?
    var rateDen: Int?
    var length: Int?
    var transitions: [TransitionDTO]?
    var project: Bool?
    /// A markup's content (core project::Markup).
    var markup: MarkupDTO?
    /// A flat asset FLATTENED from another: which (a note, not a tie).
    var from: FlattenedFromDTO?
    /// A sound's or a clip's BEATS (DESIGN §4v): the beats asset attached
    /// to it, which its timelines' layers show -- nil, none.
    var beats: String?
    /// A beats asset's: what Detect Beats found -- the tempo, how many.
    var beatsFound: BeatsFoundDTO?
    /// A sound's or a clip's BOOKMARKS (DESIGN §4w): the transcripts and
    /// video summaries attached to it, which its timelines' layers mark.
    var bookmarks: [String]?

    /// Kept out of the asset list (core tag "hidden": the Valtz mark's
    /// clip, still and sound), shown by the layers it is on.
    var isHidden: Bool { (tags ?? []).contains("hidden") || isScratch }
    /// The Gen screen's, not accepted (core tag "scratch", DESIGN §10a
    /// Gen): no part of the project -- not in Assets, not in the Atlas.
    var isScratch: Bool { (tags ?? []).contains("scratch") }
    /// In the scratch tray (core tag "tray"): made on the Gen screen, kept
    /// there -- accepted or not -- until the tray is cleared.
    var inTray: Bool { (tags ?? []).contains("tray") }
    /// A beats asset: Detect Beats' text (core tag "beats").
    var isBeats: Bool { kind == "text" && (tags ?? []).contains("beats") }
    /// A text whose moments may be bookmarks (DESIGN §4w): Transcribe's
    /// transcript -- its lines, the sounds heard -- or Summarize Video's
    /// summary -- its scenes.
    var isTranscript: Bool {
        kind == "text" && recipe?.op == "transcribe-audio"
    }
    /// An agent session's transcript (core tag "agent-transcript").
    var isAgentTranscript: Bool {
        kind == "text" && (tags ?? []).contains("agent-transcript")
    }
    var isVideoSummary: Bool {
        kind == "text" && recipe?.op == "summarize-video"
    }
    /// Detect Shots' text (DESIGN §4ab): its shots, bookmarks too.
    var isShots: Bool {
        kind == "text" && recipe?.op == "detect-shots"
    }
    var givesBookmarks: Bool { isTranscript || isVideoSummary || isShots }

    var isComposition: Bool {
        assetClass == "still" || assetClass == "composition"
    }
    /// A composition on a timeline (a clip's, or a sound's).
    var isTimeline: Bool { assetClass == "composition" }
    /// Made -- not a generation still being made: a version of its own,
    /// or drawn by the core (a composition has no version).
    var isMade: Bool { head > 0 || isDrawn }
    var isMarkupAsset: Bool { assetClass == "markup" }
    var isProject: Bool { project == true }
    /// Drawn by the core rather than read from a file.
    var isDrawn: Bool { isComposition || isMarkupAsset }
    /// A timeline's rate; nil for anything else.
    var compositionRate: FrameRate? {
        guard let n = rateNum, let d = rateDen, n > 0, d > 0 else {
            return nil
        }
        return FrameRate(num: n, den: d)
    }
    /// A layer's place in time.
    func time(of layer: String) -> LayerTimeDTO {
        layers?.first { $0.id == layer }?.time ?? LayerTimeDTO()
    }

    /// A still's pages: drawn a page at a time, each layer on its pages
    /// (its time's offset and duration, in pages), its look keyed by page.
    var pageCount: Int { max(1, pages ?? 1) }
    var isPaged: Bool { assetClass == "still" && pageCount > 1 }
    /// A still composition, of one page or more: the timeline's pages.
    var isStill: Bool { assetClass == "still" }

    /// The pages a layer is on, from 0; nil on none.
    func pageSpan(of layer: LayerDTO) -> ClosedRange<Int>? {
        let t = layer.time ?? LayerTimeDTO()
        let last = t.duration > 0
            ? min(t.offset + t.duration, pageCount) - 1 : pageCount - 1
        return t.offset <= last ? t.offset...last : nil
    }

    func isOnPage(_ layer: LayerDTO, _ page: Int) -> Bool {
        guard isPaged else { return true }
        return pageSpan(of: layer)?.contains(page) == true
    }

    /// A captured prompt (core Controller::is_prompt).
    var isPrompt: Bool { kind == "text" && (tags ?? []).contains("prompt") }
    /// A prompt NAMED by the person (core rename_asset, a request's
    /// prompt_name): its name kept as its words change.
    var isNamed: Bool { isPrompt && (tags ?? []).contains("named") }

    /// The prompt it was made from (its recipe's input "prompt").
    var promptInput: String? {
        recipe?.inputs?.first { $0.role == "prompt" }?.asset
    }

    /// An ENHANCED prompt (core apply_suggestion): the assistant's
    /// suggestion applied -- made from the words before it, its upstream.
    var isEnhancedPrompt: Bool { isPrompt && op == "enhance-prompt" }

    /// What made it: "generate-image", "edit-image", "generate-video" (a
    /// GENERATION), "modify" (a modified copy), "capture", "unfreeze";
    /// nil for an import.
    var op: String? { recipe?.op }
    var isGeneration: Bool {
        ["generate-image", "edit-image", "generate-video", "generate-audio",
         "generate-speech"]
            .contains(op ?? "")
    }
    var isCapture: Bool { op == "capture" }
    /// The assets it is made from (its recipe's inputs).
    var inputAssets: [String] {
        recipe?.inputs?.compactMap(\.asset) ?? []
    }

    /// Its layers, bottom first. A composition's own; anything else is
    /// one layer -- itself ("", its own image) -- until an edited copy of
    /// it is made to change.
    var layerStack: [LayerDTO] {
        let l = layers ?? []
        if isComposition { return l }
        return l.isEmpty ? [LayerDTO(id: "", name: "", visible: true,
                                     own: true, source: nil)] : l
    }

    /// A layer's adjustments and crop ("" is the bottom one -- the whole
    /// picture without a stack).
    /// A track keyed by page (a still with pages, or one that had them):
    /// its first key, as the core reads it.
    func adjustments(layer: String) -> ImageAdjustments {
        guard let m = modifiers?.first(where: {
            $0.kind == "adjust" && $0.layer == layer
        }) else { return ImageAdjustments() }
        if m.keys != nil {
            return adjustKeys(layer: layer).value(at: 0) ?? ImageAdjustments()
        }
        // Whole: the sliders, the mixer's points, the grade, the alpha.
        return ImageAdjustments(m.params)
    }

    func crop(layer: String) -> CropSpec {
        guard let m = modifiers?.first(where: {
            $0.kind == "crop" && $0.layer == layer
        }) else { return CropSpec() }
        if m.keys != nil { return cropKeys(layer: layer).value(at: 0) }
        return CropSpec(m.params)
    }

    /// Its "adjust" modifier for the whole image, as the panel's values.
    /// Its crop and rotation (modifier "crop"), and a clip's marks
    /// ("trim").
    var crop: CropSpec {
        modifiers?.first { $0.kind == "crop" && $0.layer.isEmpty }
            .map { CropSpec($0.params) } ?? CropSpec()
    }

    var trim: TrimSpec {
        modifiers?.first { $0.kind == "trim" }
            .map { TrimSpec($0.params) } ?? TrimSpec()
    }

    /// Its marks counted at `rate` -- the ones recorded at another (a
    /// sound marked in hundredths before milliseconds) moved over, to the
    /// nearest.
    func trim(at rate: FrameRate) -> TrimSpec {
        guard let m = modifiers?.first(where: { $0.kind == "trim" }) else {
            return TrimSpec()
        }
        var t = TrimSpec(m.params)
        let num = m.params["rate_num"] ?? 0, den = m.params["rate_den"] ?? 0
        guard num > 0, den > 0,
              Int(num) != rate.num || Int(den) != rate.den else { return t }
        let k = rate.fps / (num / den)
        t.markIn = t.markIn.map { Int((Double($0) * k).rounded()) }
        t.markOut = t.markOut.map { Int((Double($0) * k).rounded()) }
        return t
    }

    /// A clip's adjustment and crop tracks; empty with none (a still's
    /// flat value reads as one key at the first frame).
    var adjustKeys: Keyframes<ImageAdjustments> { adjustKeys(layer: "") }
    var cropKeys: ClipCrop { cropKeys(layer: "") }

    /// A layer's tracks, on a clip with a stack ("" is the clip itself).
    func adjustKeys(layer: String) -> Keyframes<ImageAdjustments> {
        Self.adjustKeys(modifier("adjust", layer))
    }

    func cropKeys(layer: String) -> ClipCrop {
        Self.cropKeys(modifier("crop", layer))
    }

    /// A layer's SPEED and SOUND tracks (its "speed" / "audio"
    /// modifiers), keyed from its own start; empty with none.
    func speedKeys(layer: String) -> Keyframes<LayerSpeed> {
        Self.speedKeys(modifier("speed", layer))
    }

    func soundKeys(layer: String) -> Keyframes<LayerSound> {
        Self.soundKeys(modifier("audio", layer))
    }

    /// The same, of a modifier already found (the timeline's: every
    /// layer's at once).
    static func adjustKeys(_ m: ModifierDTO?) -> Keyframes<ImageAdjustments> {
        guard let m else { return Keyframes() }
        return Keyframes(m.keys ?? [m.params], interps: m.keyInterps) {
            ImageAdjustments($0)
        }
    }

    static func cropKeys(_ m: ModifierDTO?) -> ClipCrop {
        m.map(ClipCrop.init) ?? ClipCrop()
    }

    static func speedKeys(_ m: ModifierDTO?) -> Keyframes<LayerSpeed> {
        guard let m else { return Keyframes() }
        return Keyframes(m.keys ?? []) { LayerSpeed(rate: $0["rate"] ?? 1) }
    }

    static func soundKeys(_ m: ModifierDTO?) -> Keyframes<LayerSound> {
        guard let m else { return Keyframes() }
        return Keyframes(m.keys ?? []) {
            LayerSound($0)
        }
    }

    /// Its pitch follows its speed, as a tape's (core
    /// Controller::pitch_follows_speed), rather than being held.
    func pitchFollowsSpeed(layer: String) -> Bool {
        (modifier("audio", layer)?.params["follow_speed"] ?? 0) != 0
    }

    /// Its reverb's room (core Controller::reverb_room_of): beside its
    /// keys, the defaults where none is written.
    func reverbRoom(layer: String) -> ReverbRoom {
        let p = modifier("audio", layer)?.params ?? [:]
        var r = ReverbRoom()
        if let d = p["reverb_pre_delay"], d.isFinite {
            r.preDelay = min(ReverbRoom.preDelayRange.upperBound,
                             max(0, d))
        }
        if let s = p["reverb_size"], s.isFinite { r.size = min(1, max(0, s)) }
        return r
    }

    /// Its field (core Controller::sound_field_of): beside its keys, at
    /// rest where none is written.
    func soundField(layer: String) -> SoundField {
        let p = modifier("audio", layer)?.params ?? [:]
        var f = SoundField()
        if let b = p["bass_mono"], b.isFinite {
            f.bassMono = min(SoundField.bassMonoRange.upperBound, max(0, b))
        }
        if let c = p["crossfeed"], c.isFinite { f.crossfeed = min(1, max(0, c)) }
        return f
    }

    private func modifier(_ kind: String, _ layer: String) -> ModifierDTO? {
        modifiers?.first { $0.kind == kind && $0.layer == layer }
    }

    var adjustments: ImageAdjustments {
        guard let m = modifiers?.first(where: {
            $0.kind == "adjust" && $0.layer.isEmpty
        }) else { return ImageAdjustments() }
        return ImageAdjustments(m.params)
    }

    var linkProblem: Bool {
        linkState == "missing" || linkState == "modified"
    }

    var isDerived: Bool { origin == "derived" }
    var isVisual: Bool { ["image", "video", "contact-sheet", "mask"].contains(kind) }
    var url: URL? { path.map { URL(fileURLWithPath: $0) } }
}

/// What a flat asset was flattened from (core Asset::from).
struct FlattenedFromDTO: Decodable, Sendable, Hashable {
    var asset: String?
}

/// Where two overlapping layers meet (core project::Transition).
struct TransitionDTO: Decodable, Sendable, Hashable {
    var from: String
    var to: String
    var kind: String
}

/// A composition layer's place in time (core project::LayerTime): its
/// marks in its source (in its own frames at rate_num/rate_den -- a
/// sound's milliseconds), where it starts on the timeline and how long it
/// runs (the composition's frames; 0: its span). -1: unset.
struct LayerTimeDTO: Decodable, Sendable, Hashable {
    var `in`: Int = -1
    var out: Int = -1
    var rateNum: Int = 0
    var rateDen: Int = 1
    var offset: Int = 0
    var duration: Int = 0

    init() {}

    private enum K: String, CodingKey {
        case `in`, out, rateNum, rateDen, offset, duration
    }

    init(from d: Decoder) throws {
        let c = try d.container(keyedBy: K.self)
        `in` = (try? c.decodeIfPresent(Int.self, forKey: .in)).flatMap { $0 }
            ?? -1
        out = (try? c.decodeIfPresent(Int.self, forKey: .out))
            .flatMap { $0 } ?? -1
        rateNum = (try? c.decodeIfPresent(Int.self, forKey: .rateNum))
            .flatMap { $0 } ?? 0
        rateDen = (try? c.decodeIfPresent(Int.self, forKey: .rateDen))
            .flatMap { $0 } ?? 1
        offset = (try? c.decodeIfPresent(Int.self, forKey: .offset))
            .flatMap { $0 } ?? 0
        duration = (try? c.decodeIfPresent(Int.self, forKey: .duration))
            .flatMap { $0 } ?? 0
    }

    /// Its marks as the Trim panel holds them.
    var marks: TrimSpec {
        var t = TrimSpec()
        if `in` >= 0 { t.markIn = `in` }
        if out >= 0 { t.markOut = out }
        return t
    }
    var rate: FrameRate? {
        rateNum > 0 && rateDen > 0 ? FrameRate(num: rateNum, den: rateDen)
                                   : nil
    }

    /// As the core reads it (bridge set_layer_time).
    var json: [String: Int] {
        ["in": `in`, "out": out, "rate_num": rateNum, "rate_den": rateDen,
         "offset": offset, "duration": duration]
    }
}

struct ModifierDTO: Decodable, Sendable, Hashable {
    var kind: String
    var layer: String
    /// Numbers; a value of another type is left out, never the asset
    /// list it came with.
    var params: [String: Double]
    /// A clip's track: its keyframes, each a key's numbers with its
    /// "frame" (core media/keyframes.h); nil for a still's flat value.
    var keys: [[String: Double]]?
    /// A clip's crop: its rotation's own keys ({"frame", "rotate"}).
    var rotateKeys: [[String: Double]]?
    /// Each key's way on to the next ("hold", "spline"; nil linear), in
    /// the order of `keys` / `rotateKeys` -- the one string in a key.
    var keyInterps: [String?]?
    var rotateInterps: [String?]?
    /// A clip's crop: its clipped edges' own keys ({"frame", "clip_t",
    /// "clip_r", "clip_b", "clip_l"}), and their ways on.
    var clipKeys: [[String: Double]]?
    var clipInterps: [String?]?

    private enum K: String, CodingKey { case kind, layer, params }
    /// "keys" and "rotate_keys" -- the decoder converts snake case, so
    /// the property is camel case (as "rotate_keys" it never matched, and
    /// a clip's turn track read as none).
    private struct Track: Decodable {
        var keys: [[String: LenientNumber]]?
        var rotateKeys: [[String: LenientNumber]]?
        var clipKeys: [[String: LenientNumber]]?
    }
    private struct Interps: Decodable {
        var keys: [KeyInterpDTO]?
        var rotateKeys: [KeyInterpDTO]?
        var clipKeys: [KeyInterpDTO]?
    }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: K.self)
        kind = (try? c.decode(String.self, forKey: .kind)) ?? ""
        layer = (try? c.decode(String.self, forKey: .layer)) ?? ""
        var p: [String: Double] = [:]
        if let raw = try? c.decode([String: LenientNumber].self,
                                   forKey: .params) {
            for (k, v) in raw { if let d = v.value { p[k] = d } }
        }
        params = p
        if let t = try? c.decode(Track.self, forKey: .params) {
            keys = t.keys?.map { $0.compactMapValues(\.value) }
            rotateKeys = t.rotateKeys?.map { $0.compactMapValues(\.value) }
            clipKeys = t.clipKeys?.map { $0.compactMapValues(\.value) }
        }
        if let t = try? c.decode(Interps.self, forKey: .params) {
            keyInterps = t.keys?.map(\.interp)
            rotateInterps = t.rotateKeys?.map(\.interp)
            clipInterps = t.clipKeys?.map(\.interp)
        }
    }
}

/// A key's "interp", or nil for anything else.
private struct KeyInterpDTO: Decodable {
    let interp: String?
    private enum K: String, CodingKey { case interp }
    init(from decoder: Decoder) throws {
        interp = try? decoder.container(keyedBy: K.self)
            .decode(String.self, forKey: .interp)
    }
}

/// A number, or nil for anything else.
private struct LenientNumber: Decodable {
    let value: Double?
    init(from decoder: Decoder) throws {
        value = try? decoder.singleValueContainer().decode(Double.self)
    }
}

struct PathsInfo: Decodable, Sendable {
    var projects: String
    var defaultProject: String
    var models: String
    var modelRoots: [String]
    var cache: String
    var cacheBytes: Int64
    var cacheBudgetBytes: Int64
    var cacheInternal: Bool
    var engine: String
}

/// Where the projects, models and cache are kept (Controller::locations;
/// Settings › General › Storage).
struct LocationsInfo: Decodable, Sendable {
    struct Place: Decodable, Sendable {
        var path: String
        var defaultPath: String
        var isDefault: Bool
        var there: Bool
        var `internal`: Bool
        var missingAtLaunch: Bool
        /// The models', the cache's in use.
        var bytes: Int64?
        /// The models folders kept where they were, still used.
        var kept: [Kept]?
        /// The cache in use: its default while the one chosen is not there.
        var inUse: String?

        enum CodingKeys: String, CodingKey {
            case path, isDefault, there, `internal`, missingAtLaunch, bytes,
                 kept, inUse
            case defaultPath = "default"
        }
    }

    struct Kept: Decodable, Sendable {
        var path: String
        var there: Bool
        var `internal`: Bool
    }

    struct Moving: Decodable, Sendable {
        var job: String
        /// "projects", "models", "cache" -- or "model": one model moved
        /// between the models folder and the slow one (`model`).
        var what: String
        var to: String
        var model: String?
    }

    /// The SLOW models folder (Controller::set_slow_models): where it is,
    /// its drive, what it holds.
    struct Slow: Decodable, Sendable {
        var path: String
        var there: Bool
        var `internal`: Bool
        var volume: String?
        var link: String?
        var bytes: Int64?

        enum CodingKeys: String, CodingKey {
            case path, there, `internal`, volume, bytes
            case link = "protocol"
        }
    }

    var projects: Place
    var models: Place
    var cache: Place
    var modelsSlow: Slow?
    var moving: Moving?
}

struct IntentInfo: Sendable {
    var intent: String
    var confidence: Double
    var fromModel: Bool

    var label: String {
        switch intent {
        case "generate-image": String(localized: "Generate image")
        case "edit-image": String(localized: "Edit image")
        case "generate-video": String(localized: "Generate video")
        case "animate-image": String(localized: "Animate image")
        case "upscale": String(localized: "Upscale")
        case "describe": String(localized: "Describe")
        default: "—"
        }
    }

    var symbol: String {
        switch intent {
        case "generate-image": "photo"
        case "edit-image": "wand.and.stars"
        case "generate-video", "animate-image": "film"
        case "upscale": "arrow.up.left.and.arrow.down.right"
        case "describe": "text.bubble"
        default: "questionmark"
        }
    }
}

/// One of Favor's options (core models/tuning.h), as the core offers it
/// for a model: its type and range, whether this Mac and install can
/// have it (and why not), and how it bears on the others.
/// A part a few-step method runs on (core Controller::tuning_parts_): a
/// catalog model -- the method's adapter, a DiT it runs over, an
/// upscaler -- and how it stands here.
struct TuningPart: Identifiable, Equatable, Sendable {
    let id: String
    let name: String
    let diskGb: Double
    /// here | downloading | partial | to_download
    let state: String
    let gated: Bool
    /// needs (always) | one_of (one of them) | mode (the mode `mode`'s)
    let role: String
    let mode: String

    init(_ j: [String: Any]) {
        id = j["id"] as? String ?? ""
        name = j["name"] as? String ?? ""
        diskGb = (j["disk_gb"] as? NSNumber)?.doubleValue ?? 0
        state = j["state"] as? String ?? "to_download"
        gated = j["gated"] as? Bool ?? false
        role = j["role"] as? String ?? "needs"
        mode = j["mode"] as? String ?? ""
    }

    var here: Bool { state == "here" }
    /// Here or on its way: a job asked now waits for it.
    var coming: Bool { state == "here" || state == "downloading" }
}

struct TuningOption: Identifiable, Equatable, Sendable {
    let key: String
    let type: String          // "bool" | "int" | "real" | "list" | "choice"
    let available: Bool
    let why: String           // "not-installed", "needs-matrix-cores", ...
    let min: Double
    let max: Double
    let step: Double
    let excludes: [String]    // turned off while it is on
    let fixedSteps: Int?      // the steps while it is on (HyperFlow)
    // Every value it sets while it is on (TaoMate's steps and shifts).
    let fixes: [String: Double]
    let needs: String?        // the option it refines (Sol's threshold)
    let choices: [String]     // a choice's values, in order
    /// A choice's values a switch on withholds, by the switch (the int8
    /// tier's Fast while ANE FFN is on): not to be picked then.
    let withheld: [String: [String]]
    /// The choice that sets it while in force (the ANE's int8, the int8
    /// tier): TuningInfo.setBy says when.
    let follows: String?
    /// A real that takes a value a denoising step too (MiniMax H3's Sol
    /// threshold): its value a number, or a schedule "1,1.5,1.75".
    let schedule: Bool
    /// The Dials list's: a clip's dials take a schedule over its time (a
    /// picture's a constant strength alone).
    let curves: Bool
    // The LoRA list's: how many run at once (vpipe's slots), the catalog
    // Turbo LoRA's file ("" when not installed) and the names its entries
    // go by, and the preset's steps with the Turbo LoRA on, and off.
    let slots: Int
    let turbo: String
    let names: [String: String]
    let stepsOn: Int?
    let stepsOff: Int?
    /// The model's ACCELERATION LoRAs (the LoRA list's), for the quick
    /// pick -- its few-step adapters, not HyperFlow's or TaoMate's -- and
    /// the shifts the model runs at without one.
    let fast: [FastLoRA]
    let shiftOff: [String: Double]
    /// An extension's own option (catalog `engine.vpipe.options`): the
    /// text it goes by, read by the core in the UI's language -- the app
    /// has none of its own for it -- and the group it is listed in. nil
    /// for Valtz's options.
    let declaredLabel: String?
    let declaredNote: String?
    let declaredHelp: String?
    let declaredGroup: String?
    /// A few-step METHOD's parts (core Controller::tuning_parts_): what it
    /// runs on, each with its download state -- the Tune panel's badge.
    let parts: [TuningPart]
    var id: String { key }

    init(_ j: [String: Any]) {
        key = j["key"] as? String ?? ""
        type = j["type"] as? String ?? "bool"
        available = j["available"] as? Bool ?? false
        why = j["why"] as? String ?? ""
        min = j["min"] as? Double ?? 0
        max = j["max"] as? Double ?? 0
        step = j["step"] as? Double ?? 1
        excludes = j["excludes"] as? [String] ?? []
        fixedSteps = (j["fixes"] as? [String: Any])?["steps"] as? Int
        fixes = ((j["fixes"] as? [String: Any]) ?? [:]).compactMapValues {
            ($0 as? NSNumber)?.doubleValue
        }
        needs = j["needs"] as? String
        choices = j["choices"] as? [String] ?? []
        withheld = j["withheld"] as? [String: [String]] ?? [:]
        follows = j["follows"] as? String
        schedule = j["schedule"] as? Bool ?? false
        curves = j["curves"] as? Bool ?? false
        slots = j["slots"] as? Int ?? 8
        turbo = j["turbo"] as? String ?? ""
        names = j["names"] as? [String: String] ?? [:]
        stepsOn = j["steps_on"] as? Int
        stepsOff = j["steps_off"] as? Int
        fast = (j["fast"] as? [[String: Any]] ?? []).map(FastLoRA.init)
        parts = (j["parts"] as? [[String: Any]] ?? []).map(TuningPart.init)
        shiftOff = ((j["shift_off"] as? [String: Any]) ?? [:])
            .compactMapValues { ($0 as? NSNumber)?.doubleValue }
        let declared = j["declared"] as? Bool ?? false
        func text(_ k: String) -> String? {
            guard declared, let s = j[k] as? String, !s.isEmpty else { return nil }
            return s
        }
        declaredLabel = declared ? (text("label") ?? key) : nil
        declaredNote = text("note")
        declaredHelp = text("help")
        declaredGroup = text("group")
    }
}

/// A few-step ACCELERATION LoRA a model takes (core models/tuning.h's
/// "fast"): Capabilities' name for it, its file ("" not installed), the
/// steps and shifts it runs at.
struct FastLoRA: Equatable, Sendable, Identifiable {
    let id: String
    let name: String
    let path: String
    let steps: Int
    let config: [String: Double]

    init(_ j: [String: Any]) {
        id = j["id"] as? String ?? ""
        name = j["name"] as? String ?? id
        path = j["path"] as? String ?? ""
        steps = j["steps"] as? Int ?? 8
        config = ((j["config"] as? [String: Any]) ?? [:])
            .compactMapValues { ($0 as? NSNumber)?.doubleValue }
    }

    var installed: Bool { !path.isEmpty }
}

/// A LoRA in Custom's list -- the catalog's Turbo LoRA among them, by its
/// file: up to eight on (vpipe's slots).
struct TuningLoRA: Equatable, Codable, Sendable, Identifiable {
    var path: String
    var scale: Double = 1
    /// On; for a file not found (`missing`), on as it was -- it does not
    /// run, Start says so, and it runs again once the file is back.
    var on = false
    var missing = false
    /// Of a clip's two passes, the one it runs in (1, 2); nil: both.
    var pass: Int?
    /// In both: its strength in the second, where the core lowers it (a
    /// few-step LoRA's). The core's to say, never sent.
    var secondScale: Double?
    var id: String { path }
    var name: String { URL(fileURLWithPath: path).deletingPathExtension()
        .lastPathComponent }

    var json: [String: Any] {
        var out: [String: Any] = ["path": path, "scale": scale, "on": on]
        if let pass { out["pass"] = pass }
        return out
    }
}

/// A community checkpoint for a model's DiT or VAE: the one on replaces
/// the model's own part.
struct TuningCheckpoint: Equatable, Codable, Sendable, Identifiable {
    var path: String
    var on = false
    var missing = false
    var id: String { path }
    /// Its file's name; a model's part folder ("transformer", "vae") with
    /// the model's: "Krea-2-Turbo/vae".
    var name: String {
        let url = URL(fileURLWithPath: path).deletingPathExtension()
        let last = url.lastPathComponent
        let parts = ["transformer", "vae", "unet", "dit"]
        guard parts.contains(last.lowercased()) else { return last }
        return url.deletingLastPathComponent().lastPathComponent + "/" + last
    }
    var json: [String: Any] { ["path": path, "on": on] }
}

/// A DIAL (MiniMax H3's steering: a direction made from prompt pairs,
/// added to every prompt row; MATLOWAI/H3-Dials): its file, on, and a
/// CONSTANT strength -- or, a clip, a SCHEDULE of strengths over the
/// clip's time (points x 0...1, strength -3...3; two or more). Its file's
/// own words for the panel (core models::dial_about).
struct TuningDial: Equatable, Codable, Sendable, Identifiable {
    var path: String
    var on = true
    var missing = false
    var strength = 1.0
    /// [x, strength], sorted by x; empty or one point: the constant.
    var points: [[Double]] = []
    var name = ""
    var about = ""
    var negative = ""
    var positive = ""
    var notes = ""
    var id: String { path }
    var scheduled: Bool { points.count >= 2 }

    var json: [String: Any] {
        var j: [String: Any] = ["path": path, "on": on, "strength": strength]
        if scheduled { j["points"] = points }
        return j
    }

    init(path: String) {
        self.path = path
        name = URL(fileURLWithPath: path).deletingPathExtension()
            .lastPathComponent
    }

    init(_ j: [String: Any]) {
        path = j["path"] as? String ?? ""
        // A file not found is off in the core's values, "wanted" where it
        // was on: kept on here, so it holds until the file is back.
        on = j["on"] as? Bool ?? false || j["wanted"] as? Bool ?? false
        missing = j["missing"] as? Bool ?? false
        strength = j["strength"] as? Double ?? 1
        points = (j["points"] as? [[Any]] ?? []).compactMap { p in
            guard p.count == 2, let x = (p[0] as? NSNumber)?.doubleValue,
                  let y = (p[1] as? NSNumber)?.doubleValue else { return nil }
            return [x, y]
        }
        let a = j["about"] as? [String: Any] ?? [:]
        name = a["name"] as? String
            ?? URL(fileURLWithPath: path).deletingPathExtension()
                .lastPathComponent
        about = a["description"] as? String ?? ""
        negative = a["negative"] as? String ?? ""
        positive = a["positive"] as? String ?? ""
        notes = a["notes"] as? String ?? ""
    }

    /// The strength at clip time x: the constant, or the schedule's,
    /// linear between its points, held before the first and after the
    /// last (as vpipe's curve).
    func value(at x: Double) -> Double {
        guard scheduled else { return strength }
        if x <= points[0][0] { return points[0][1] }
        for i in 1..<points.count where x <= points[i][0] {
            let (x0, y0) = (points[i - 1][0], points[i - 1][1])
            let (x1, y1) = (points[i][0], points[i][1])
            return x1 > x0 ? y0 + (y1 - y0) * (x - x0) / (x1 - x0) : y1
        }
        return points[points.count - 1][1]
    }
}

/// Favor's option values: switches, numbers, the LoRA list and the
/// community DiT / VAE checkpoints, by key.
struct Tuning: Equatable, Codable, Sendable {
    var flags: [String: Bool] = [:]
    var numbers: [String: Double] = [:]
    /// The choices (the int8 GEMMs' tier: "i8_gemm_tier"), by key -- and
    /// an older save's Turbo LoRA selector ("turbo": "" | id | file): sent
    /// as it is, the core folds it into the LoRA list, and what it settles
    /// has none.
    var choices: [String: String] = [:]
    /// A real's SCHEDULE where it takes one (TuningOption.schedule): a
    /// value a step, "1,1.5,1.75", in its number's place.
    var schedules: [String: String] = [:]
    var loras: [TuningLoRA] = []
    /// "dits", "vaes": each part's community checkpoints.
    var checkpoints: [String: [TuningCheckpoint]] = [:]
    /// MiniMax H3's DIALS, in order.
    var dials: [TuningDial] = []
    /// The keys whose numbers are whole (sent as integers).
    var integers: Set<String> = []

    init() {}

    init(from d: Decoder) throws {
        let c = try d.container(keyedBy: CodingKeys.self)
        flags = try c.decodeIfPresent([String: Bool].self, forKey: .flags) ?? [:]
        numbers = try c.decodeIfPresent([String: Double].self,
                                        forKey: .numbers) ?? [:]
        choices = try c.decodeIfPresent([String: String].self,
                                        forKey: .choices) ?? [:]
        schedules = try c.decodeIfPresent([String: String].self,
                                          forKey: .schedules) ?? [:]
        loras = try c.decodeIfPresent([TuningLoRA].self, forKey: .loras) ?? []
        checkpoints = try c.decodeIfPresent([String: [TuningCheckpoint]].self,
                                            forKey: .checkpoints) ?? [:]
        dials = try c.decodeIfPresent([TuningDial].self, forKey: .dials) ?? []
        integers = try c.decodeIfPresent(Set<String>.self,
                                         forKey: .integers) ?? []
    }

    /// From the core's settled values, typed by its options.
    init(_ values: [String: Any], _ options: [TuningOption]) {
        for o in options {
            switch o.type {
            case "bool": flags[o.key] = values[o.key] as? Bool ?? false
            case "sigmas":
                // A schedule as run, "1,0.9,...,0" -- "" none -- sent
                // back as it is.
                schedules[o.key] = values[o.key] as? String ?? ""
            case "choice":
                choices[o.key] = values[o.key] as? String ?? o.choices.first
            case "list" where o.key == "loras":
                // A file not found is off in the core's values, "wanted"
                // where it was on: kept on here, so the choice is sent
                // back and holds until the file is back (core loras_of).
                loras = (values[o.key] as? [[String: Any]] ?? []).map {
                    TuningLoRA(path: $0["path"] as? String ?? "",
                               scale: $0["scale"] as? Double ?? 1,
                               on: $0["on"] as? Bool ?? false
                                   || $0["wanted"] as? Bool ?? false,
                               missing: $0["missing"] as? Bool ?? false,
                               pass: $0["pass"] as? Int,
                               secondScale: $0["second_scale"] as? Double)
                }
            case "list" where o.key == "dials":
                dials = (values[o.key] as? [[String: Any]] ?? [])
                    .map(TuningDial.init)
            case "list":
                checkpoints[o.key] = (values[o.key] as? [[String: Any]] ?? [])
                    .map {
                        TuningCheckpoint(path: $0["path"] as? String ?? "",
                                         on: $0["on"] as? Bool ?? false
                                             || $0["wanted"] as? Bool
                                             ?? false,
                                         missing: $0["missing"] as? Bool
                                             ?? false)
                    }
            default:
                if let v = values[o.key] as? Double { numbers[o.key] = v }
                if o.schedule, let s = values[o.key] as? String {
                    schedules[o.key] = s
                }
                if o.type == "int" { integers.insert(o.key) }
            }
        }
    }

    /// What makes a clip's second pass: nil for a clip made in one --
    /// "own" the model's own DiT, "regenerate" / "regenerate-ic" a
    /// refiner, "ultraframe" DWD UltraFrame.
    var twoPassBy: String? {
        if flags["ultraframe"] == true { return "ultraframe" }
        guard flags["two_pass"] == true else { return nil }
        return choices["two_pass_by"] ?? "own"
    }
    /// ...a refiner of NVIDIA's.
    var refinedBy: String? {
        twoPassBy.flatMap { $0.hasPrefix("regenerate") ? $0 : nil }
    }

    /// The size a clip of `c` is drafted at (core models::draft_size): a
    /// share of it, or its short side in pixels, never past the clip's.
    func draftSize(of c: PixelSize, align: Int) -> PixelSize {
        let g = Double(max(1, align))
        func grid(_ v: Double) -> Int {
            max(Int(g), Int((v / g).rounded()) * Int(g))
        }
        let w = Double(c.width), h = Double(c.height)
        if choices["two_pass_size_by"] != "edge" {
            let s = min(1, max(0.25, numbers["two_pass_scale"] ?? 0.8))
            return PixelSize(width: grid(w * s), height: grid(h * s))
        }
        let e = numbers["two_pass_edge"] ?? 768
        if e >= min(w, h) { return c }
        return w >= h ? PixelSize(width: grid(e * w / h), height: grid(e))
                      : PixelSize(width: grid(e), height: grid(e * h / w))
    }

    /// As a request carries it.
    var json: [String: Any] {
        var out: [String: Any] = [:]
        for (k, v) in flags { out[k] = v }
        for (k, v) in numbers {
            out[k] = integers.contains(k) ? Int(v.rounded()) as Any : v as Any
        }
        for (k, v) in choices { out[k] = v }
        for (k, v) in schedules { out[k] = v }
        out["loras"] = loras.map(\.json)
        for (k, v) in checkpoints { out[k] = v.map(\.json) }
        out["dials"] = dials.map(\.json)
        return out
    }
}

/// Favor's options for one model: what the core settles, and the options
/// as it offers them, in the order a panel lists them.
struct TuningInfo: Equatable, Sendable {
    let family: String
    let tuning: Tuning
    let options: [TuningOption]
    /// The options another one SET as the values stand, by that one
    /// (core tuning_options' "set_by": the ANE's int8 by the int8 tier).
    var setBy: [String: String] = [:]

    /// The LoRA list's option (its slots, the Turbo LoRA's file, names).
    var loraOption: TuningOption? { options.first { $0.key == "loras" } }
    /// The catalog Turbo LoRA's file, or "".
    var turboLoRA: String { loraOption?.turbo ?? "" }

    /// What a LoRA goes by: the catalog's name, else its file's.
    func name(_ l: TuningLoRA) -> String { loraOption?.names[l.path] ?? l.name }
}

/// One layer of a picture's stack (core project::Layer): "" is the
/// bottom one; `own` shows the picture's own image, `source` another
/// picture -- the content made on it -- `markup` what the markup toolbar
/// put on it; none of them, nothing yet. A `mask` masks the layer beneath
/// it and is not drawn.
struct LayerDTO: Decodable, Sendable, Hashable, Identifiable {
    var id: String
    var name: String
    var visible: Bool
    var own: Bool
    var source: String?
    /// The markup it shows (a markup asset's content; the app fills it
    /// in as the assets load -- AppModel.reloadAssets).
    var markup: MarkupDTO? = nil
    var mask = false
    /// LOCKED (core Controller::set_layer_locked): what it shows, its
    /// look, its time are not changed until it is unlocked.
    var locked = false
    /// A TRACK SEPARATOR (core project::Layer::track_separator): in the
    /// timeline's track view it starts a track of its own, never laid in
    /// the track of the layers below it.
    var trackSeparator = false
    var time: LayerTimeDTO? = nil
    /// The folder it is in (AssetDTO.layerFolders); nil: none.
    var folder: String? = nil

    /// What it shows: a name given, or "Layer 0" (id ""), "Layer 2".
    var title: String {
        if !name.isEmpty { return name }
        return String(localized: "Layer \(id.isEmpty ? "0" : id)")
    }
    var isEmpty: Bool { !own && source == nil && markup == nil }
    var isMarkup: Bool { markup != nil }

    init(id: String, name: String, visible: Bool, own: Bool,
         source: String?) {
        (self.id, self.name, self.visible, self.own, self.source) =
            (id, name, visible, own, source)
    }

    private enum K: String, CodingKey {
        case id, name, visible, own, source, markup, mask, locked, time
        case folder
        case trackSeparator   // track_separator: convertFromSnakeCase
    }

    init(from d: Decoder) throws {
        let c = try d.container(keyedBy: K.self)
        id = try c.decode(String.self, forKey: .id)
        name = (try? c.decodeIfPresent(String.self, forKey: .name))
            .flatMap { $0 } ?? ""
        visible = (try? c.decodeIfPresent(Bool.self, forKey: .visible))
            .flatMap { $0 } ?? true
        own = (try? c.decodeIfPresent(Bool.self, forKey: .own))
            .flatMap { $0 } ?? false
        source = (try? c.decodeIfPresent(String.self, forKey: .source))
            .flatMap { $0 }
        markup = (try? c.decodeIfPresent(MarkupDTO.self, forKey: .markup))
            .flatMap { $0 }
        mask = (try? c.decodeIfPresent(Bool.self, forKey: .mask))
            .flatMap { $0 } ?? false
        locked = (try? c.decodeIfPresent(Bool.self, forKey: .locked))
            .flatMap { $0 } ?? false
        trackSeparator = (try? c.decodeIfPresent(
            Bool.self, forKey: .trackSeparator)).flatMap { $0 } ?? false
        time = (try? c.decodeIfPresent(LayerTimeDTO.self, forKey: .time))
            .flatMap { $0 }
        folder = (try? c.decodeIfPresent(String.self, forKey: .folder))
            .flatMap { $0 }.flatMap { $0.isEmpty ? nil : $0 }
    }
}

/// A folder of a composition's layers (core project::LayerFolder): its
/// layers lie together in the stack, each naming it.
struct LayerFolderDTO: Decodable, Sendable, Hashable, Identifiable {
    var id: String
    var name: String
}

/// A generation refused for lack of memory (job.failed with "memory",
/// core `out_of_memory`): vpipe's numbers -- what the step asked for, part
/// by part, each budget's need and room, the resource plan by phase -- and
/// what to change, from the request: the clip's length, the size, the
/// references.
struct MemoryFailure: Sendable, Equatable {
    struct Part: Sendable, Equatable { let name: String; let bytes: UInt64 }
    struct Gate: Sendable, Equatable {
        let name: String
        let need: UInt64
        let have: UInt64
        let ok: Bool
    }

    let message: String
    /// "denoise" | "decode": where it was refused.
    let step: String
    let need: UInt64
    let parts: [Part]
    let gates: [Gate]
    /// The resource plan, before anything loaded: its peak and phases.
    let planPeak: UInt64
    let planPhase: String
    let phases: [Part]
    let ram: UInt64
    /// What it was asked for: change these.
    let seconds: Double?
    let width: Int?
    let height: Int?
    let references: Int?
    /// An upscaler read at its clip's own size (RelayVSR's Read At):
    /// that upscaler's id, to read a quarter of the size shown instead.
    let readQuarterOf: String?

    init?(_ p: [String: Any], message: String) {
        guard let memory = p["memory"] as? [String: Any] else { return nil }
        func bytes(_ a: Any?) -> UInt64 { (a as? NSNumber)?.uint64Value ?? 0 }
        func parts(_ a: Any?) -> [Part] {
            (a as? [[String: Any]] ?? []).map {
                Part(name: $0["name"] as? String ?? "", bytes: bytes($0["bytes"]))
            }
        }
        let refusal = memory["refusal"] as? [String: Any] ?? [:]
        let plan = memory["plan"] as? [String: Any] ?? [:]
        let suggest = p["suggest"] as? [String: Any] ?? [:]
        self.message = message
        step = refusal["step"] as? String ?? ""
        need = bytes(refusal["need"])
        self.parts = parts(refusal["parts"])
        gates = (refusal["gates"] as? [[String: Any]] ?? []).map {
            Gate(name: $0["name"] as? String ?? "", need: bytes($0["need"]),
                 have: bytes($0["have"]), ok: $0["ok"] as? Bool ?? true)
        }
        planPeak = bytes(plan["peak"])
        planPhase = plan["phase"] as? String ?? ""
        phases = parts(plan["phases"])
        ram = bytes(plan["ram"])
        let length = suggest["length"] as? [String: Any]
        seconds = (length?["seconds"] as? NSNumber)?.doubleValue
        let size = suggest["resolution"] as? [String: Any]
        width = (size?["width"] as? NSNumber)?.intValue
        height = (size?["height"] as? NSNumber)?.intValue
        references = ((suggest["references"] as? [String: Any])?["count"]
            as? NSNumber)?.intValue
        readQuarterOf = (suggest["read_at"] as? [String: Any])?["model"]
            as? String
    }

    /// "22.2 GB", "512 MB": as text, never grouped.
    static func size(_ b: UInt64) -> String {
        let gb = Double(b) / Double(1 << 30)
        return gb >= 1 ? String(format: "%.1f GB", gb)
                       : String(format: "%.0f MB", Double(b) / Double(1 << 20))
    }

    /// vpipe's names for what a step holds, as a person reads them.
    static func partName(_ n: String) -> String {
        switch n {
        case "transformer": String(localized: "Transformer")
        case "weights": String(localized: "Weights")
        case "frame_ring": String(localized: "Keyframes' keys and values")
        case "vdn_branch": String(localized: "VDN branch")
        case "sol_attn": String(localized: "Sol-Attn")
        case "spark_attn": String(localized: "Spark-Attn")
        case "sage_attn": String(localized: "SageAttention")
        case "ane": String(localized: "ANE modules")
        case "decoded_frames": String(localized: "Decoded frames")
        case "frames_u8": String(localized: "Frames for the file")
        case "gpu_working_set": String(localized: "GPU working set")
        case "reclaimable_ram": String(localized: "Free memory")
        case "condition": String(localized: "Prompt and references")
        case "denoise": String(localized: "Denoising")
        case "decode": String(localized: "Decoding the frames")
        case "decode-audio": String(localized: "Decoding the sound")
        default: n
        }
    }
}

// ---- the agent (Controller::agent_state, DESIGN §9b) --------------------

/// Where the agent's model thinks: this Mac's helper, a fleet member's,
/// or a cloud API.
struct AgentBackendInfo: Decodable, Sendable, Equatable {
    var kind: String?      // local | fleet | cloud
    var model: String?
    var `where`: String?   // a member's name, a provider
}

/// One step: a call the model made to a tool, as it went.
struct AgentStep: Decodable, Sendable, Equatable, Identifiable {
    var n: Int
    var tool: String
    var title: String
    /// proposed | running | waiting | done | failed | skipped
    var state: String
    /// Its arguments as text -- a program's code left out, `code` --
    /// and its result.
    var argsText: String?
    var resultText: String?
    var error: String?
    var job: String?
    var question: String?
    /// The program it was given (render_program's `code`): the chat shows
    /// it as a code block.
    var code: String?
    var id: Int { n }
}

/// A core message's fields: what L10n.coreMessage words.
struct AgentMessageFields: Decodable, Sendable, Equatable {
    var message: String?
    var key: String?
    var args: [String: String]?

    var text: String {
        L10n.coreMessage(["message": message ?? "", "key": key as Any,
                          "args": args ?? [:]])
    }
}

/// A message of its conversation, as the app shows it.
struct AgentMessage: Decodable, Sendable, Equatable {
    var role: String
    var content: String
    var calls: [String]?
    var name: String?
    /// The person's own words, as typed (the content adds where they
    /// were, and Valtz's notes), and the assets they attached.
    var said: String?
    var attached: [String]?
    /// An assistant's reasoning (a model that thinks): the chat's
    /// Thinking block, folded.
    var thinking: String?
    /// The skills the person loaded with it, by name (their text is the
    /// model's alone).
    var skills: [String]?
    /// Pictures shown to the model with it.
    var shown: Int?
    /// An assistant's: what its turn cost and how fast it went.
    var stats: AgentTurnStats?
    /// A compaction's (role "compaction"): the messages it summarized,
    /// the tokens the conversation took then, its model's context.
    var compacted: Int?
    var tokens: Int?
    var limit: Int?
}

/// A turn's cost and speed (the core's agent::turn_stats): what it read
/// (prefill) and wrote (decode) -- tokens, time, tokens a second -- by
/// vpipe's clock for the helper, a cloud's first words for its prefill;
/// the conversation it went on from; the whole turn. Shown in small type
/// under the turn while Settings › Agentic Helper › Show Speed is on.
struct AgentTurnStats: Decodable, Sendable, Equatable {
    var prefillTokens: Double?
    var prefillMs: Double?
    var prefillTps: Double?
    var decodeTokens: Double?
    var decodeMs: Double?
    var decodeTps: Double?
    var cachedTokens: Double?
    var reused: Double?
    /// memory | disk | stage | new: where the conversation came from.
    var restored: String?
    var ctxPos: Double?
    /// Its drafter (mtp | dflash): the tokens a verify forward bought,
    /// and how many of its drafts were kept, in percent.
    var drafter: String?
    var perRound: Double?
    var acceptedPct: Double?
    var firstMs: Double?
    var turnMs: Double?
    /// Its reply cut off at its limit (the tokens it was given; 0 not
    /// known): shown whether or not the speed is.
    var cutOff: Int?

    var isEmpty: Bool { turnMs == nil }

    /// The line under the turn: "prefill 680 tok · 3,400 tok/s   decode
    /// 69 tok · 46.0 tok/s   MTP 2.37 a round · 69% kept   7,700 reused,
    /// in memory · ctx 8,501 · turn 2.1 s".
    var line: String {
        var parts: [String] = []
        if let n = prefillTokens {
            if let r = prefillTps {
                parts.append(String(localized: "prefill \(Self.count(n)) tok · \(Self.rate(r)) tok/s"))
            } else {
                parts.append(String(localized: "prefill \(Self.count(n)) tok"))
            }
        } else if let ms = prefillMs {
            // A vpipe that says how long a chat read, not how much.
            parts.append(String(localized: "prefill \(Self.seconds(ms)) s"))
        }
        if let n = decodeTokens {
            if let r = decodeTps {
                parts.append(String(localized: "decode \(Self.count(n)) tok · \(Self.rate(r)) tok/s"))
            } else {
                parts.append(String(localized: "decode \(Self.count(n)) tok"))
            }
        } else if let ms = decodeMs {
            // A vpipe that says how long it wrote, not how much.
            parts.append(String(localized: "decode \(Self.seconds(ms)) s"))
        }
        if let r = perRound {
            let name = drafter == "dflash" ? "DFlash" : "MTP"
            let round = r.formatted(.number.precision(.fractionLength(2)))
            if let p = acceptedPct {
                parts.append(String(localized: "\(name) \(round) a round · \(Int(p.rounded()))% kept"))
            } else {
                parts.append(String(localized: "\(name) \(round) a round"))
            }
        }
        var more: [String] = []
        if let n = cachedTokens {
            more.append(String(localized: "\(Self.count(n)) cached"))
        }
        if let n = reused {
            switch restored {
            case "memory":
                more.append(String(localized: "\(Self.count(n)) reused, in memory"))
            case "disk":
                more.append(String(localized: "\(Self.count(n)) reused, read from disk"))
            default:
                if n > 0 {
                    more.append(String(localized: "\(Self.count(n)) reused"))
                } else {
                    more.append(String(localized: "a new conversation"))
                }
            }
        }
        if let n = ctxPos {
            more.append(String(localized: "ctx \(Self.count(n))"))
        }
        if let ms = turnMs {
            more.append(String(localized: "turn \(Self.seconds(ms)) s"))
        }
        if !more.isEmpty { parts.append(more.joined(separator: " · ")) }
        return parts.joined(separator: "   ")
    }

    private static func count(_ n: Double) -> String {
        Int(n.rounded()).formatted()
    }

    private static func rate(_ r: Double) -> String {
        r.formatted(.number.precision(.fractionLength(r >= 100 ? 0 : 1)))
    }

    private static func seconds(_ ms: Double) -> String {
        (ms / 1000).formatted(.number.precision(.fractionLength(ms >= 10000 ? 0 : 1)))
    }
}

/// A session: the request, its state, its steps.
struct AgentSession: Decodable, Sendable, Equatable {
    var agent: String
    var project: String
    /// thinking | review | acting | waiting | paused | asking | done |
    /// failed | stopped (starting, before its first turn)
    var state: String
    var review: Bool
    /// Its Valtz tools: "full" | "chat" | "none" (AgentTab).
    var skills: String?
    var backend: AgentBackendInfo?
    var prompt: String
    var composition: String?
    var error: String?
    /// Its message as the core gave it ({message, key, args}): worded in
    /// the UI's language (L10n.coreMessage).
    var errorFields: AgentMessageFields?
    var writing: String?
    /// Its reasoning so far this turn (a model that thinks).
    var thinking: String?
    var turns: Int?
    var pending: Int?
    var steps: [AgentStep]
    var messages: [AgentMessage]?
    /// The last turn's cost and speed.
    var stats: AgentTurnStats?
    /// Its helper's live speed, the last it told: the status row's meter.
    var liveSpeed: AgentLiveSpeed?
    /// How full its model's context is: the chat's ring.
    var context: AgentContext?
    /// Times the conversation was compacted to go on within it.
    var compactions: Int?
    /// Its transcript in Assets (a text asset), once it has rested.
    var transcript: String?
    /// The multi-shot plan it made last (a planner's, skills "plan").
    var plan: String?

    /// Working on its own: the person need not answer.
    var busy: Bool {
        ["starting", "thinking", "acting", "waiting", "compacting"]
            .contains(state)
    }
    /// Over: a new request starts another.
    var ended: Bool { state == "stopped" }
    /// Waiting for the person's words: done, failed, asking.
    var listening: Bool { ["done", "failed", "asking"].contains(state) }
    /// The step waiting for the person's word.
    var proposed: AgentStep? { steps.last { $0.state == "proposed" } }
    /// What stopped it, in the UI's language; nil when nothing did.
    var errorText: String? {
        guard let e = error, !e.isEmpty else { return nil }
        return errorFields?.text ?? e
    }
}

/// A turn's LIVE SPEED as its helper reads and writes (vpipe's text-chat
/// stream_speed, through the core's "agent.speed"): the last prefill
/// piece's tokens a second, and the decode's over its last 128 tokens --
/// the round's so far while it has fewer.
struct AgentLiveSpeed: Decodable, Sendable, Equatable {
    /// "prefill" while a prompt is read, "decode" while the reply is
    /// written.
    var phase: String?
    var prefillTps: Double?
    var prefillTokens: Int?
    var prefillDone: Int?
    var prefillTotal: Int?
    var decodeTps: Double?
    var decoded: Int?
}

/// How full a session's model's context is (the core's estimate of what
/// its next turn would take, past the last turn's count) -- and where it
/// is compacted to go on.
struct AgentContext: Decodable, Sendable, Equatable {
    var used: Int?
    var counted: Int?
    var limit: Int?
    /// The share it is compacted at, percent; 0: never (it stops there).
    var compactAt: Int?

    /// Its share of the context, 0...1; nil while its size is not known.
    var fraction: Double? {
        guard let limit, limit > 0 else { return nil }
        return min(1, max(0, Double(used ?? 0) / Double(limit)))
    }
}

/// Settings › Agentic Helper › Agent.
struct AgentCloudSettings: Decodable, Sendable, Equatable {
    var provider: String
    var model: String
    var baseUrl: String
    var maxTokens: Int?
    /// The model's context window, tokens; 0: the provider's own.
    var contextTokens: Int?
}

/// What the agent's model holds on this Mac (the core's
/// agent_memory_plan_): its resident part, its experts, the cache asked
/// for and Auto's, its context -- the model's own, Auto's, the most that
/// fits, what it is given -- and what that holds. GB are decimal.
struct AgentMemoryPlan: Decodable, Sendable, Equatable {
    var model: String
    var name: String
    var streams: Bool
    var diskGb: Double
    var residentGb: Double
    var context: HelperList.Context
    var contextGb: Double
    /// What it reads from the SSD, and its experts alone (the cache's
    /// share of it); the least cache it runs with; what it holds beside
    /// the cache (its resident part less that floor, which it counts),
    /// and the working memory vpipe books beside its context.
    var ssdGb: Double?
    var expertsGb: Double?
    var floorGb: Double?
    var restGb: Double?
    var workingGb: Double?
    var memoryGb: Double?
    var cacheAutoGb: Double?
    /// The most a size asked for gets here (the GPU's working set beside
    /// the rest, past the headroom Auto keeps), and the size asked for.
    var cacheMostGb: Double?
    var cacheAskedGb: Double?
    var cacheGb: Double?
    var allResident: Bool?
    var holdsGb: Double?
    /// A table it reads by row from disk (Qwen3.8 Flash-Next's n-gram
    /// embedding) and where it is: "off" (read from disk), "held" (the
    /// Agent's N-gram Table on, and it fits), "disk" (on, but not taken:
    /// `ngramWhy` "cache" -- a cache under every expert -- or "memory").
    var ngramGb: Double?
    var ngram: String?
    var ngramWhy: String?
}

struct AgentSettings: Decodable, Sendable, Equatable {
    var backend: String     // helper | cloud
    /// The model it thinks with here: a helper's id, "" the Agentic
    /// Helper's; `using` the one that runs (the Agentic Helper's while the
    /// one named is not downloaded).
    var model: String?
    var using: String?
    /// The most that model may hold, GB: its expert cache sized within it,
    /// its context counted in it. 0: no limit but the Mac's memory.
    var memoryGb: Int?
    /// Its routed experts' cache, GB, where they stream from disk
    /// (DeepSeek V4.1 Flash, Qwen3.8 Flash-Next): at most this. 0 Auto,
    /// what the memory leaves it.
    var expertCacheGb: Int?
    /// Its prompts read in int8 (vpipe's i8_prefill: a prefill's GEMMs
    /// on an M5's matrix cores): "auto" as the model asks, "on", "off".
    /// `i8PrefillModel` what Auto is for the model that runs (Qwen3.8
    /// Flash-Next's on), `matrixCores` whether this GPU runs them at all.
    var i8Prefill: String?
    var i8PrefillModel: Bool?
    var matrixCores: Bool?
    /// Its n-gram table held in memory where it fits (vpipe's
    /// ngram_resident; the plan's `ngram` says whether it is).
    var ngramResident: Bool?
    /// What that model holds here, as the core works it out.
    var plan: AgentMemoryPlan?
    var review: Bool
    var lease: Double
    /// A long conversation compacted past its model's context (DESIGN
    /// §9b); off, a session stops there.
    var compact: Bool?
    /// The context a new session's model would have here, tokens (the
    /// chat's ring before anything is said); 0 not known.
    var contextTokens: Int?
    var cloud: AgentCloudSettings
    var keys: [String: Bool]
}

/// A movie's audio track, as an import reads it (core
/// import_audio_tracks): what the import's chooser lists.
struct AudioTrackDTO: Decodable, Sendable, Hashable {
    var index: Int
    var codec: String
    var channels: Int
    var rate: Double
    var seconds: Double
    var language: String
    var title: String
}

/// The import's question: which of a movie's audio tracks to keep.
struct AudioTrackAsk: Identifiable {
    let id = UUID()
    let file: URL
    let tracks: [AudioTrackDTO]
}
