import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: The prompt's references and their tags (DESIGN §10c).

extension AppModel {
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
        // Not over a plan: the words' side, and in the editor their tab.
        leavePlannerSide(back: true)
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
        usesReferences && audioGuideItem == nil
            && promptAttachments.contains { $0.kind == "audio" }
    }

    /// The row's media as references, in its order, and the clip it
    /// continues: asset ids, nil for one not imported yet.
    var referenceRequest: (refs: [String?], cont: String?) {
        var refs: [String?] = []
        var cont: String?
        for att in promptAttachments
        where att.isMedia && !att.control && !readsNothingOf(att) {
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
        guard usesReferences, !item.continues, !readsNothingOf(item),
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
        // The sound a clip is made to.
        if audioGuideItem?.id == item.id, item.kind == "audio" { return "♪" }
        // Pinned alone: no name to the model.
        if readsNothingOf(item) { return nil }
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

    func stageLatents(tails: [Int]) -> (kept: Bool, fits: [Bool]) {
        latents(of: currentClip, tails: tails)
    }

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
    func continueWith(_ asset: String,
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
        // A plan's row and tab left for the words' before theirs change.
        leavePlannerSide()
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
        // Video again, the planner its model: its plan.
        syncPlannerSide()
    }

    /// The box's words left with the target it leaves, and the ones
    /// left with the target it comes to put back (none yet: empty) --
    /// when the two keep boxes apart (promptHistory).
    func swapPromptWords(from: Modality, to: Modality) {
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
    var outputShape: OutputShape {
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
        if makesEffect {
            let s = songSeconds.map(Double.init) ?? effectDefaultSeconds
            return String(localized: "\(String(Int(s.rounded()))) s")
        }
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

    /// The audio model makes a SOUND EFFECT (MOSS-SoundEffect): the card
    /// shows its Length in seconds, no Score or Lyrics.
    var makesEffect: Bool {
        runningModelInfo?.soundEffect == true
    }

    /// A sound effect's lengths offered, and its length unasked.
    var effectLengths: [Int] {
        runningModelInfo?.songLengths ?? [2, 5, 10, 20, 30]
    }
    var effectDefaultSeconds: Double {
        runningModelInfo?.defaultSeconds ?? 10
    }

    /// The plans the Score row offers: the model's own (ACE Music a
    /// score or none), else all three.
    var songPlans: [SongPlan] {
        guard let names = runningModelInfo?.scorePlans else {
            return SongPlan.allCases
        }
        let plans = SongPlan.allCases.filter { names.contains($0.rawValue) }
        return plans.isEmpty ? SongPlan.allCases : plans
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
}
