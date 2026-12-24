import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: The prompt's staged media: the row, mentions, undo.

extension AppModel {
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

    var promptState: PromptState {
        PromptState(prompt: prompt, marked: promptMarked,
                    mentions: promptMentions, attachments: promptAttachments,
                    thumbs: referenceThumbs, assetId: promptAssetId,
                    name: promptName)
    }

    func setPromptState(_ s: PromptState) {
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

    /// `back` made the box's undo step, called `name`: ⌘Z puts it back,
    /// ⇧⌘Z what it replaced. On the prompt's undo manager -- the
    /// window's, its typing's -- so ⌘Z reaches it as the text's own
    /// (undoAny).
    func registerPromptUndo(back: PromptState, name: String) {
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

    var currentReturn: StageReturn {
        if adjustsBase, baseAttachment != nil { return .base }
        if let id = stageAssetId { return .asset(id) }
        return .none
    }

    /// A row item made ACTIVE: its own copy on the stage -- made now, the
    /// original left as it was -- and every panel (Information with its
    /// canvas and length, Layers, Adjust, Crop, Trim) works on it, a
    /// picture, a clip or a sound alike. The stage's work comes back when
    /// it is let go.
    func activateReference(_ id: UUID) {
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

    func activeLabel(_ item: PromptAttachment) -> String {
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
    func discardUntouchedCopy(_ id: UUID) {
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
        scene3D.close()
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
    func loadReferenceThumb(_ item: PromptAttachment) {
        // A RefMod is latents: its symbol is its picture.
        if item.kind == "refmod" { return }
        // A Matroska or an AVI: macOS reads its streams only once the
        // import has copied them into a QuickTime file -- that file's
        // frame, once there (`remuxedThumbs` asks again as it lands).
        var read = item.url
        if Self.readThroughRemux(read) {
            guard let made = (item.asset.flatMap { asset(id: $0) }
                ?? asset(forFile: read))?.url else { return }
            read = made
        }
        let url = read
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

    /// A container AVFoundation opens only once the import has copied its
    /// streams into a QuickTime file (the core's Controller::needs_remux).
    nonisolated static func readThroughRemux(_ url: URL) -> Bool {
        remuxKind(url) != nil
    }

    /// Its kind, said by its extension: macOS declares no type for a
    /// Matroska or a WebM (Info.plist imports them, but a build run from
    /// its folder may not be registered yet).
    nonisolated static func remuxKind(_ url: URL) -> String? {
        switch url.pathExtension.lowercased() {
        case "mkv", "mk3d", "webm", "avi": "video"
        case "mka": "audio"
        default: nil
        }
    }

    /// The row's Matroska and AVI files with no thumbnail yet: made now
    /// that an import has landed (their copies' frames).
    func remuxedThumbs() {
        for item in promptAttachments
        where referenceThumbs[item.id] == nil
            && Self.readThroughRemux(item.url) {
            loadReferenceThumb(item)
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
    struct TaskContext {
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
        /// A PLAN's take (DESIGN §4aa): previewed on the stage while the
        /// Planner is open, then viewed -- the plan's, landed nowhere.
        var plan = false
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

    struct StageAtStart {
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

    /// What the stage showed before a base took it: put back when the
    /// prompt has no base again.
    struct StageBeforeBase {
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
    func showBase(_ url: URL, item: PromptAttachment? = nil,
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
    static func fileKey(_ url: URL) -> String {
        url.standardizedFileURL.path
    }

    /// The stage as it was before the base took it.
    func restoreStage() {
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
    func submit(size: (width: Int, height: Int)?,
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
        if offersTransparent && transparentBackground {
            req["transparent"] = true
        }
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
                // A clip kept whole is shown whole: the enhancer sees the
                // part the video model reads.
                req["whole"] = promptAttachments
                    .filter { cutsToLength($0) == false }
                    .compactMap { assetId(of: $0) }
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
        // The full editor's choice: the language it is written in, or
        // Ideogram's form.
        if promptImmersive {
            if runningModelInfo?.promptLanguages?.isEmpty == false {
                req["language"] = promptLanguage
            }
            if runningModelInfo?.promptFormats?.isEmpty == false {
                req["format"] = promptForm
            }
        }
        let r = core.enhancePrompt(req)
        guard r.ok, let job = r.job else {
            flash(r.message, level: .error)
            return
        }
        withAnimation(Self.motion) {
            enhanceJob = job
            enhanceFrom = promptMarked
            enhancedBefore = enhanced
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
        enhancedBefore = nil
    }

    /// The enhanced prompt Start uses in place of the original (the Prompt
    /// Editor's; the small box has one prompt).
    var usedEnhanced: EnhancedPrompt? {
        promptImmersive && promptUsesEnhanced ? enhanced : nil
    }

    /// The original was changed since the enhanced one was written.
    var enhancedStale: Bool {
        guard let e = enhanced, !e.from.isEmpty else { return false }
        return e.from != promptMarked
    }

    /// Both prompts are shown: an enhanced one is here, or being written.
    var showsEnhancedPane: Bool { promptImmersive && suggesting }

    /// Start with the ENHANCED prompt: its words the box's for as long as
    /// the request takes to build, the original then put back -- still
    /// there to change and enhance again.
    func startEnhanced(_ e: EnhancedPrompt) {
        let was = PromptWords(prompt: prompt, marked: promptMarked,
                              mentions: promptMentions,
                              assetId: promptAssetId, name: promptName)
        let no = negative
        guard let id = keepEnhanced() else { return }
        let w = enhancedWords(e)
        prompt = w.prompt
        promptMarked = w.marked
        promptMentions = w.mentions
        promptAssetId = id
        negative = e.negative
        begunEnhanced = true
        startNow()
        prompt = was.prompt
        promptMarked = was.marked
        promptMentions = was.mentions
        promptName = was.name
        // Captured with it: the original is that prompt now.
        promptAssetId = asset(id: id)?.promptInput ?? was.assetId
        negative = no
    }

    /// An enhanced prompt as the box would hold it.
    func enhancedWords(_ e: EnhancedPrompt) -> PromptWords {
        let words = e.prompt as NSString
        var marked = ""
        var mentions: [UUID] = []
        var at = 0
        for (r, pic) in pictureTags(in: words) {
            marked += words.substring(
                with: NSRange(location: at, length: r.location - at))
            marked += "\u{FFFC}"
            mentions.append(pic.id)
            at = r.location + r.length
        }
        marked += words.substring(from: at)
        return PromptWords(
            prompt: marked.replacingOccurrences(of: "\u{FFFC}", with: ""),
            marked: marked, mentions: mentions, assetId: promptAssetId,
            name: promptName)
    }

    /// The enhanced prompt kept as an asset made from the original's --
    /// once for the same two.
    private func keepEnhanced() -> String? {
        guard let e = enhanced else { return nil }
        if let k = e.kept, k.before == promptMarked, k.after == e.prompt,
           asset(id: k.asset) != nil {
            return k.asset
        }
        guard let id = captureEnhanced(e) else { return nil }
        enhanced?.kept = (promptMarked, e.prompt, id)
        return id
    }

    /// The editor left using the enhanced prompt: it is the box's, the
    /// original remembered for the editor's next opening.
    func applyEnhancedToBox() {
        guard let e = enhanced, promptUsesEnhanced else { return }
        let was = PromptWords(prompt: prompt, marked: promptMarked,
                              mentions: promptMentions,
                              assetId: promptAssetId, name: promptName)
        let no = negative
        let id = keepEnhanced()
        var w = enhancedWords(e)
        w.assetId = id ?? w.assetId
        var kept = enhanced ?? e
        kept.from = e.from
        setPromptWords(w)
        negative = e.negative
        promptUsesEnhanced = false
        appliedEnhancement = AppliedEnhancement(
            original: was, negative: no, enhanced: kept, applied: w.prompt)
    }

    /// The editor opened on the words it left: the original and the
    /// enhanced again.
    func restoreAppliedEnhancement() {
        guard let a = appliedEnhancement else { return }
        appliedEnhancement = nil
        guard enhanced == nil, enhanceJob == nil, prompt == a.applied
        else { return }
        setPromptWords(a.original)
        negative = a.negative
        enhanced = a.enhanced
        promptUsesEnhanced = true
    }

    static var storedPromptLanguage: String {
        keepsViewState && UserDefaults.standard
            .string(forKey: "prompt.language") == "zh" ? "zh" : "en"
    }

    static var storedPromptForm: String {
        keepsViewState && UserDefaults.standard
            .string(forKey: "prompt.form") == "plain" ? "plain" : "json"
    }

    /// The suggestion replaces the prompt: its tags ("<image2>") become
    /// the pictures they name, in place (PromptEditor), and the shape it
    /// was written for becomes the output's.
    func acceptEnhanced() {
        guard let e = enhanced else { return }
        if let id = captureEnhanced(e) { promptAssetId = id }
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
    func captureEnhanced(_ e: EnhancedPrompt) -> String? {
        let inline = inlineAssets
        let before = (inline.isEmpty ? prompt : promptMarked)
            .trimmingCharacters(in: .whitespacesAndNewlines)
        guard let core, let projectId, !before.isEmpty else { return nil }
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
            return nil
        }
        reloadAssets()
        return id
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
    func applySuggestedShape(aspect: String, follow: String) {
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
        withAnimation(Self.motion) {
            // Stopped while it was written again: the one before stays.
            let before = enhanced == nil && promptImmersive
                ? enhancedBefore : nil
            dropSuggestion()
            enhanced = before
        }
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

    func canvasChanged(_ r: CoreReply) {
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
    var currentImage: CGImage? {
        switch currentSlot {
        case .a: stage.a
        case .b: stage.b
        case nil: currentAside?.image
        }
    }

    /// The current state drawn again (adjusted, composed): where it shows,
    /// or aside -- with the GPU surface it was drawn into, which the
    /// canvas shows as it is.
    func showCurrent(_ img: CGImage, surface: IOSurface? = nil) {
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
        let name = a.op == "project" && !projectName.isEmpty
            ? projectName : a.name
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

    func compareImage(_ a: AssetDTO) -> CGImage? {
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
    func compare(_ img: CGImage, label: String, id: String,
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
    func canvasSize() -> CGSize? {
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
    func parkB() {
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
    func lined(_ b: CGImage) -> Bool {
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
}
