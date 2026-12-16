import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: The machine, its models, and what each task runs on.

extension AppModel {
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
        if controlItem != nil || inpaintMaskItem != nil {
            return controlModel
        }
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
    var speechVoicesText: String {
        let voices = speechVoices.prefix(speechSpeakers)
        guard !voices.isEmpty else {
            return String(localized: "Its own: put sounds in the prompt -- one a speaker, in order -- to speak in their voices")
        }
        return voices.map(Self.voiceName).joined(separator: ", ")
    }

    static func voiceName(_ v: PromptAttachment) -> String {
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
    /// `controlnet`: FL2VA's and Ref2VA's ControlNet): the one chosen, if
    /// it follows one, else -- Auto -- the reference model where the row
    /// holds references beside the controls (Ref2VA, drawing on them as
    /// ComfyUI's workflows do), else the clip-from-words pick; "" for
    /// none.
    var controlModel: String {
        let follows = { (id: String) in
            !(self.catalog.first { $0.id == id }?.controlnet ?? "").isEmpty
        }
        if !modelChoice.isEmpty {
            return follows(modelChoice) ? modelChoice : ""
        }
        let r = videoReferenceModel
        if controlRowHoldsReferences, !r.isEmpty, follows(r) { return r }
        let id = autoPick("generate", .video)
        return follows(id) ? id : ""
    }

    /// The row holds media a reference model reads beside its control
    /// clips: anything but the controls, a picture marked to open on --
    /// and nothing inpainted (that stays the clip-from-words model's).
    var controlRowHoldsReferences: Bool {
        guard !promptAttachments.contains(where: \.inpaintMask) else {
            return false
        }
        return promptAttachments.contains {
            $0.isMedia && !$0.control && !($0.kind == "image" && $0.isBase)
                && !$0.continues
        }
    }

    /// The control model reads references beside its controls (Ref2VA).
    var controlReadsReferences: Bool {
        let c = controlModel
        return !c.isEmpty && c == videoReferenceModel
            && catalog.first(where: { $0.id == c })?.capabilities
                .contains("reference-to-video") == true
    }

    /// The row's clip marked CONTROL CLIP: the new clip follows it -- its
    /// edges, depth or pose -- cut to the clip's length by the core: from
    /// the words alone, or (`controlBeside`) beside the clip's first or
    /// last frame, FL2VA's references, its sound and a clip it continues
    /// through its end. Nil where no model follows one.
    var controlItem: PromptAttachment? { controlItems.first }

    /// Every clip marked CONTROL CLIP, in the row's order -- several where
    /// the engine follows them together (a depth and a pose).
    var controlItems: [PromptAttachment] {
        guard activeModality == .video, !makesRefMod,
              !controlModel.isEmpty else { return [] }
        return promptAttachments.filter {
            $0.control && $0.kind == "video" && !$0.inpaintMask
        }
    }

    /// The engine follows several control clips at once.
    var controlsSeveral: Bool {
        catalog.first { $0.id == controlModel }?.controlsSeveral == true
    }

    /// A control clip's strength, as the menu shows it: its own, else its
    /// share of Custom's (nil: Custom's, one control).
    func controlStrengthShown(_ item: PromptAttachment) -> Double? {
        if let s = item.controlStrength { return s }
        let n = controlItems.count
        return n > 1 ? 1.0 / Double(n) : nil
    }

    /// A control clip's strength set (nil: Custom's, shared).
    func setControlStrength(_ id: UUID, _ s: Double?) {
        guard let i = promptAttachments.firstIndex(where: { $0.id == id })
        else { return }
        promptAttachments[i].controlStrength = s
    }

    /// The row's item marked INPAINT MASK: the clip is made again where
    /// it is white, kept elsewhere (the ControlNet's inpaint condition).
    /// Nil where no model follows a control.
    var inpaintMaskItem: PromptAttachment? {
        guard activeModality == .video, !makesRefMod,
              !controlModel.isEmpty else { return nil }
        return promptAttachments.first {
            $0.inpaintMask && ($0.kind == "video" || $0.kind == "image")
        }
    }

    /// The clip it inpaints: the row's clip that is no mask, control or
    /// clip continued -- nil where a mask drawn over a clip names its own
    /// (the core finds it under the drawing).
    var inpaintSourceItem: PromptAttachment? {
        guard let m = inpaintMaskItem else { return nil }
        return promptAttachments.first {
            $0.kind == "video" && $0.id != m.id && !$0.control
                && !$0.continues
        }
    }

    /// A row item's menu offers Inpaint Mask: a clip or a picture, under
    /// Video, where a model follows a control.
    func offersInpaintMask(_ item: PromptAttachment) -> Bool {
        activeModality == .video && !makesRefMod && !controlModel.isEmpty
            && (item.kind == "video" || item.kind == "image")
    }

    /// The item marked -- or unmarked -- as the inpaint mask: one at a
    /// time, never also the control clip.
    func toggleInpaintMask(_ id: UUID) {
        guard let i = promptAttachments.firstIndex(where: { $0.id == id })
        else { return }
        let on = !promptAttachments[i].inpaintMask
        withAnimation(Self.motion) {
            for j in promptAttachments.indices {
                promptAttachments[j].inpaintMask = false
            }
            promptAttachments[i].inpaintMask = on
            if on {
                promptAttachments[i].control = false
                promptAttachments[i].continues = false
                promptAttachments[i].isBase = false
            }
        }
        refreshTuning()
    }

    /// An INPAINT MASK to draw over the clip `item` shows: a timeline of
    /// it with a markup over its whole length (core make_inpaint_mask),
    /// put on the stage with the markup tools, and into the row as the
    /// mask -- what is drawn there is made again, the rest kept.
    func makeInpaintMask(_ item: PromptAttachment) {
        guard let core, let projectId, let clip = assetId(of: item),
              let a = asset(id: clip) else { return }
        let r = core.assetOp(project: projectId, "inpaint-mask", [
            "asset": clip,
            "name": String(localized: "\(a.name) mask"),
        ])
        guard r.ok, let mask = r["asset"] as? String else {
            flash(r.message, level: .error)
            return
        }
        reloadAssets()
        // The clip's item named by its asset: a timeline's stand-in is its
        // clip's file, which would read the mask as the clip.
        if let i = promptAttachments.firstIndex(where: { $0.id == item.id }) {
            promptAttachments[i].asset = clip
        }
        if let added = addAssetReferences([mask]).first,
           let i = promptAttachments.firstIndex(where: { $0.id == added }),
           !promptAttachments[i].inpaintMask {
            toggleInpaintMask(added)
        }
        if let m = asset(id: mask) {
            setActive(m)
            if !agentHolds { markupOpen = true }
        }
        flash(String(localized: "Draw where the clip is made again: what you draw on the mask's markup is regenerated, the rest of the clip kept."), level: .info)
    }

    /// The engine lays the control beside the row's other roles -- first
    /// and last frames, FL2VA's references, a sound, a continuation
    /// through a clip's end (catalog `control_beside`, the engine's).
    var controlBeside: Bool {
        catalog.first { $0.id == controlModel }?.controlBeside == true
    }

    /// A control clip that leaves the rest of the row out: the engine
    /// makes a clip following one from the words alone.
    var controlAlone: Bool {
        (controlItem != nil || inpaintMaskItem != nil) && !controlBeside
    }

    /// A row item's menu offers Control Clip: a clip, under Video, where
    /// the model Start would run for it follows one.
    func offersControl(_ item: PromptAttachment) -> Bool {
        activeModality == .video && item.kind == "video" && !makesRefMod
            && !controlModel.isEmpty
    }

    /// The clip marked -- or unmarked -- as one the new clip follows:
    /// several where the engine follows them together, else one at a
    /// time, marking it letting any other go.
    func toggleControl(_ id: UUID) {
        guard let i = promptAttachments.firstIndex(where: { $0.id == id }),
              promptAttachments[i].kind == "video" else { return }
        let on = !promptAttachments[i].control
        let several = controlsSeveral
        withAnimation(Self.motion) {
            if !several {
                for j in promptAttachments.indices {
                    promptAttachments[j].control = false
                }
            }
            promptAttachments[i].control = on
            if !on { promptAttachments[i].controlStrength = nil }
            if on {
                promptAttachments[i].continues = false
            }
        }
        // Custom offers its strength only beside one.
        refreshTuning()
        if on {
            promptAttachments[i].inpaintMask = false
        }
        if on, !controlBeside, promptAttachments.contains(where: {
            $0.isMedia && $0.id != id && !$0.control
        }) {
            flash(String(localized: "A clip following a control clip is made from the words alone: the rest of the row is left out."), level: .info)
        }
    }

    /// The control clip's length as it is cut: the clip MADE's, in
    /// seconds -- a continuation through a clip's end its redone tail
    /// too, which the control's first frames lie over.
    var controlCutSeconds: Double {
        let redone = guidedContinuation != nil
            ? runningModelInfo?.continuesThrough ?? 0 : 0
        return Double(clipFrames + redone) / max(1, clipFPS)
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
              !controlAlone
        else { return nil }
        // A picture marked as the inpaint mask is no keyframe.
        let pics = promptAttachments.filter {
            $0.kind == "image" && !$0.inpaintMask && !isPinned($0)
        }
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
        guard readsReferencesBeside, !controlAlone else { return [] }
        let k = keyframes
        return promptAttachments.filter {
            $0.kind == "image" && !$0.inpaintMask && $0.id != k?.first?.id
                && $0.id != k?.last?.id && !readsNothingOf($0)
        }
    }

    /// The SOUND a chosen model makes the clip to (catalog `audio_guide`:
    /// FL2VA) -- the row's first sound: pinned over the clip, lips
    /// following a voice, and kept as its sound. None beside a clip
    /// continued through its end (it keeps that clip's).
    var audioGuideItem: PromptAttachment? {
        guard activeModality == .video, guidedContinuation == nil,
              !controlAlone else { return nil }
        // One held by its menu (a sound, or a clip's own): Ref2VA's, or
        // FL2VA's over the row's first.
        if runningModelInfo?.soundtrack == true,
           let held = promptAttachments.first(where: \.heldSound) {
            return held
        }
        guard videoChoicePinned, runningModelInfo?.audioGuide == true
        else { return nil }
        return promptAttachments.first { $0.kind == "audio" }
    }

    // MARK: Pinned pictures

    /// A picture of the row may be PINNED at frames of the clip (the
    /// running model and engine hold it: Ref2VA, FL2VA).
    func offersPins(_ item: PromptAttachment) -> Bool {
        activeModality == .video && item.kind == "image" && !makesRefMod
            && !isPlanner && !item.inpaintMask && !controlAlone
            && (runningModelInfo?.pins ?? 0) > 0
    }

    /// It is pinned, and the clip Start makes is held to it.
    func isPinned(_ item: PromptAttachment) -> Bool {
        !item.pinFrames.isEmpty && offersPins(item)
    }

    /// A row item the model reads nothing of as a REFERENCE: a picture
    /// pinned alone, a sound held as the soundtrack (a clip whose sound
    /// is held is still read).
    func readsNothingOf(_ item: PromptAttachment) -> Bool {
        (item.pinOnly && isPinned(item))
            || (item.kind == "audio" && audioGuideItem?.id == item.id)
    }

    /// The pins as the request names them: each picture at each of its
    /// frames.
    var pinRequest: [(item: PromptAttachment, frame: Int, steps: Int)] {
        promptAttachments.filter(isPinned).flatMap { p in
            p.pinFrames.map { (p, $0, p.pinSteps) }
        }
    }

    /// A picture pinned at `frames` (none: let go), held for `steps`.
    /// Pinned, it is no first or last frame.
    func setPin(_ id: UUID, frames: [Int], steps: Int, only: Bool) {
        guard let i = promptAttachments.firstIndex(where: { $0.id == id }),
              promptAttachments[i].kind == "image" else { return }
        var seen = Set<Int>()
        let list = frames.filter { seen.insert($0).inserted }
        withAnimation(Self.motion) {
            promptAttachments[i].pinFrames = list
            promptAttachments[i].pinSteps = max(0, steps)
            promptAttachments[i].pinOnly = only
            if !list.isEmpty {
                promptAttachments[i].isBase = false
                promptAttachments[i].keyframe = nil
            }
        }
    }

    /// Its menu's Pin at a Time: a first pin in the middle of the clip
    /// (its card opened to set it), one there already kept.
    func openPins(_ id: UUID) {
        guard let item = promptAttachments.first(where: { $0.id == id })
        else { return }
        if item.pinFrames.isEmpty {
            setPin(id, frames: [clipFrames / 2], steps: item.pinSteps,
                   only: item.pinOnly)
        }
        pinEditing = id
    }

    /// Frames typed: "12", "0:01.5", "1.5 s", "last", several apart by
    /// commas; nil for what is none. Frames of the clip as asked.
    func pinFrames(typed: String) -> [Int]? {
        var out: [Int] = []
        for part in typed.split(whereSeparator: { ",;，、".contains($0) }) {
            let t = part.trimmingCharacters(in: .whitespaces).lowercased()
            if t.isEmpty { continue }
            if t == "last" || t == String(localized: "last").lowercased() {
                out.append(-1)
            } else if let f = Int(t) {
                out.append(f < 0 ? f : min(f, clipFrames - 1))
            } else {
                var seconds = 0.0
                let digits = t.hasSuffix("s")
                    ? String(t.dropLast()).trimmingCharacters(in: .whitespaces)
                    : t
                for p in digits.split(separator: ":",
                                      omittingEmptySubsequences: false) {
                    guard let v = Double(p), v >= 0 else { return nil }
                    seconds = seconds * 60 + v
                }
                out.append(min(Int((seconds * clipFPS).rounded()),
                               clipFrames - 1))
            }
        }
        return out
    }

    /// A pin's frame as its card and tooltip write it: "12 (0.50 s)".
    func pinText(_ frame: Int) -> String {
        frame == -1 ? String(localized: "last")
            : "\(frame) (" + String(format: "%.2f",
                                    Double(frame < 0 ? clipFrames + frame
                                                     : frame) / clipFPS)
                + " s)"
    }

    /// A sound, or a clip's own, may be HELD as the soundtrack by its
    /// menu: where the running model does; FL2VA's first sound is already.
    func offersHeldSound(_ item: PromptAttachment) -> Bool {
        guard activeModality == .video, !makesRefMod, !controlAlone,
              runningModelInfo?.soundtrack == true, !item.continues,
              guidedContinuation == nil else { return false }
        return item.kind == "audio"
            || (item.kind == "video" && !item.control
                && (item.asset ?? asset(forFile: item.url)?.id)
                    .flatMap { asset(id: $0) }?.info?.audio != nil)
    }

    func toggleHeldSound(_ id: UUID) {
        withAnimation(Self.motion) {
            for j in promptAttachments.indices {
                promptAttachments[j].heldSound =
                    promptAttachments[j].id == id
                        && !promptAttachments[j].heldSound
            }
        }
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
        // Following a control clip from the words alone: the rest.
        let c = controlItem
        if controlAlone {
            let kept = Set([c?.id, inpaintMaskItem?.id,
                            inpaintSourceItem?.id].compactMap { $0 })
            return promptAttachments.filter {
                $0.isMedia && !kept.contains($0.id)
            }
        }
        // Ref2VA beside its controls reads the rest as references.
        if usesReferences { return [] }
        guard videoChoicePinned || c != nil || inpaintMaskItem != nil
        else { return [] }
        let k = keyframes
        let g = guidedContinuation
        let refs = Set(besideReferences.map(\.id))
        let sound = audioGuideItem?.id
        return promptAttachments.filter {
            $0.isMedia
                && $0.id != k?.first?.id && $0.id != k?.last?.id
                && $0.id != g?.id && !refs.contains($0.id)
                && $0.id != sound && !$0.control && !isPinned($0)
                && $0.id != inpaintMaskItem?.id
                && $0.id != inpaintSourceItem?.id
        }
    }

    /// The clip a model CHOSEN that continues THROUGH a tail (FL2VA's
    /// guide, DESIGN §4e) carries on: the row's clip to continue. Its
    /// last frames -- the latents it kept, else its pixels encoded --
    /// are pinned over the new clip's first, which redo them; the clip
    /// is made at its size, the Length after them.
    var guidedContinuation: PromptAttachment? {
        guard videoChoicePinned, runningModelInfo?.continuesThrough != nil,
              !controlAlone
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
              !promptAttachments.isEmpty,
              controlItem == nil || controlReadsReferences,
              inpaintMaskItem == nil,
              !videoReferenceModel.isEmpty else { return false }
        // The control clips are no references.
        let media = promptAttachments.filter { $0.isMedia && !$0.control }
        // (The generate model's own ability, not opensOnPicture: that
        // asks the running model, which is this.)
        if media.count == 1, media[0].kind == "image", media[0].isBase,
           catalog.first(where: { $0.id == imageModel })?.capabilities
               .contains("image-to-video") == true {
            return false
        }
        return !media.isEmpty
    }
}
