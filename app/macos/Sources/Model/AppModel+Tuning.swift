import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: Favor's Custom: the Tune panel's model (DESIGN §10a Favor).

extension AppModel {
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
    var tuningIsEdit: Bool { activeModality == .image && willEdit }

    /// A clip is continued: a model's presets are its continuation ones
    /// (core TuningContext::continuation).
    var tuningContinues: Bool {
        usesReferences && referenceRequest.cont != nil
    }

    /// Whose Custom values they are: the model Start runs (a quantized
    /// variant its source's). Not its family's: MiniMax H3's FL2VA and
    /// Ref2VA are one family with Turbo LoRAs, steps and shifts of their
    /// own.
    var tuningKey: String { baseModel(runningModel) }

    /// The Custom values of the model Start runs. A save from before
    /// (by family) is taken for a model alone of its role in its family.
    var customTuning: Tuning? {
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
                               size: tuningSize,
                               regenerate: regenerateHighRes,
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
                               size: tuningSize,
                               regenerate: regenerateHighRes,
                                     overrides: json) else { return }
        tuningInfo = next
        customTunings[tuningKey] = next.tuning
        saveCustomTunings()
    }

    // TuningHost: the card's Custom, for the model Start runs.
    var tuningTitle: String { runningModelInfo?.name ?? "" }

    /// The clip's, as Start asks for it.
    var tuningSize: PixelSize? {
        guard activeModality == .video else { return nil }
        let d = dimensions
        return PixelSize(width: d.width, height: d.height)
    }

    /// What of the size its options turn on: past the size the model was
    /// trained at, its refiner here, regenerated or not.
    var tuningPast: Bool? {
        guard let r = videoRefiner, let d = tuningSize else { return nil }
        return min(d.width, d.height) > r.above ? regenerateHighRes : nil
    }

    var tuningCore: CoreService? { core }

    func tuningWarn(_ text: String) { flash(text, level: .warning) }

    func tuningNote(_ text: String) { flash(text, level: .info) }

    var tuningApp: AppModel? { self }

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
                               size: tuningSize,
                               regenerate: regenerateHighRes,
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
                               controls: controlItem != nil,
                               size: tuningSize,
                               regenerate: regenerateHighRes, overrides: t.json)
            ?? preset
        tuningInfo = info
        customTunings[tuningKey] = info.tuning
        saveCustomTunings()
    }

    /// What a request says: the preset Custom started from, with Custom's
    /// values; or the preset.
    var sentPreference: Preference {
        preference == .custom ? customBase : preference
    }

    var sentTuning: [String: Any]? {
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
            ("anyflow2", String(localized: "AnyFlow 2.0")),
            ("pi_h3", String(localized: "pi-H3")),
            ("ultraframe", String(localized: "UltraFrame")),
            ("two_pass", String(localized: "Two Passes")),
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
            if k == "two_pass", let by = t.refinedBy {
                parts.append(TuningPanel.choiceLabel("two_pass_by", by))
            } else if k == "sol_attn", t.choices["sol_threshold"] == "exact" {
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

    /// A scripted snapshot run neither reads nor writes them: it would
    /// start from (and leave behind) values of a session that is not its.
    static var keepsCustomTunings: Bool {
        ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] == nil
    }

    static func loadCustomTunings() -> [String: Tuning] {
        guard keepsCustomTunings,
              let d = UserDefaults.standard.data(forKey: customTuningsKey),
              let t = try? JSONDecoder().decode([String: Tuning].self,
                                                from: d) else { return [:] }
        return t
    }

    func saveCustomTunings() {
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
            if catalog.first(where: { $0.id == runningModel })?.soundEffect
                == true {
                return String(localized: "Describe the sound — what makes it, where, and how it changes over time")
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

    /// A part of plan writing turned on or off (Settings › Agentic Helper
    /// › Plan Writing).
    func setPlanWriting(_ feature: String, _ value: Any) {
        guard let core else { return }
        let r = core.setPlanWriting([feature: value])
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
}
