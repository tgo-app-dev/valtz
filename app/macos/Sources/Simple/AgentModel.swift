import Foundation
import SwiftUI

/// THE AGENT in the app (DESIGN §9b): Start with the Agent tab over the
/// prompt asks the agent -- a new session, or the next words to the one
/// listening -- and the card over the prompt, or the Prompt Editor's
/// card, shows it working: its words as they come, each step, the
/// one waiting for the person's word.
extension AppModel {
    /// Start in the Agent tab: the request to a new session -- or, while
    /// one listens (done, failed, asking) or works, the person's next
    /// words to it.
    func startAgent() {
        guard let core, let projectId else { return }
        let words = prompt.trimmingCharacters(in: .whitespacesAndNewlines)
        // Skills staged go with the words -- or alone.
        let skills = activeModality.isAgentic
            ? agentSkillFiles.map(\.url.path) : []
        guard !words.isEmpty || !skills.isEmpty else { return }
        if let a = agent, a.project == projectId, !a.ended {
            // What the panels still have to write, written before it holds
            // the project again (a session done is the person's).
            if a.listening { flushPanels() }
            // The row's media go with these words: attached to them --
            // and Procedural's card as it is now (set to Still after a
            // clip, it was never told).
            let r = core.agentSay(
                a.agent, words, stage: agentStage, row: rowAssetIds,
                render: activeModality == .procedural
                    && a.skills == "procedural" ? proceduralRender : nil,
                skillFiles: skills)
            guard r.ok else { flash(r.message, level: .error); return }
            clearAgentPrompt()
            reloadAgent()
            return
        }
        // The panels' last change written first: from the request on the
        // project is the agent's, and a write after it is refused.
        flushPanels()
        var req: [String: Any] = [
            "project": projectId,
            "prompt": words,
            "row": rowAssetIds,
            // Programs are drawn as they come -- Procedural's, or a
            // Programs tab's: nothing to ask about, nothing they change.
            "review": activeModality == .procedural
                || agentSkills == "procedural"
                ? false : agentSettings?.review ?? true,
            // The tab's tools: one tab with Valtz's (the core refuses a
            // second while it is there).
            "skills": agentSkills,
        ]
        // What its programs are drawn at: the Procedural card's size and
        // length -- a Programs tab of the Agent's too.
        if activeModality == .procedural || agentSkills == "procedural" {
            req["render"] = proceduralRender
        }
        if let c = activeComposition { req["composition"] = c.id }
        req["stage"] = agentStage
        if !skills.isEmpty { req["skill_files"] = skills }
        let r = core.agentStart(req)
        guard r.ok, let id = r["agent"] as? String else {
            flash(r.message, level: .error)
            return
        }
        withAnimation(Self.motion) {
            agentWriting = ""
            agentThinking = ""
            agent = AgentSession(agent: id, project: projectId,
                                 state: "starting",
                                 review: req["review"] as? Bool ?? true,
                                 skills: agentSkills,
                                 prompt: words, steps: [])
            agentFollows = true
        }
        clearAgentPrompt()
        reloadAgent()
    }

    /// The row as the prompt box shows it: its media -- and, in the
    /// Agent's targets, the skills staged with them.
    var promptRowEmpty: Bool {
        promptAttachments.isEmpty
            && (agentSkillFiles.isEmpty || !activeModality.isAgentic)
    }

    /// Files dropped on the agent's chat or box that are SKILLS (a
    /// folder with a SKILL.md, or a Markdown file naming one: the core's
    /// read_skill) staged to load with the next words -- each once, by
    /// name. The rest handed back, for the row as before. Outside the
    /// Agent's targets, all handed back.
    func stageSkills(_ urls: [URL]) -> [URL] {
        guard activeModality.isAgentic, let core else { return urls }
        var rest: [URL] = []
        var took = 0
        for url in urls {
            var dir: ObjCBool = false
            let exists = FileManager.default.fileExists(atPath: url.path,
                                                        isDirectory: &dir)
            let md = ["md", "markdown"].contains(
                url.pathExtension.lowercased())
            guard exists, dir.boolValue || md else {
                rest.append(url)
                continue
            }
            let r = core.agentSkillInfo(url.path)
            guard r.ok, let name = r["name"] as? String else {
                // A folder or a Markdown file that is no skill: as before
                // (a folder's media, a text).
                rest.append(url)
                continue
            }
            took += 1
            if agentSkillFiles.contains(where: { $0.name == name }) {
                continue
            }
            let skill = StagedSkill(
                url: url, name: name,
                description: r["description"] as? String ?? "")
            withAnimation(Self.motion) { agentSkillFiles.append(skill) }
        }
        if took > 0 { promptChanged() }
        return rest
    }

    /// Where the person is as they speak -- "this page", "the current
    /// frame", "the selected layer": the active composition, and when the
    /// stage shows it (no task watched, nothing viewed), its page or the
    /// player's frame, the selected layer and its selected objects. The
    /// core tells the model with the words; it cannot ask the app.
    var agentStage: [String: Any] {
        if screen == .agent, let kept = agentStageKept { return kept }
        guard let c = activeComposition else { return [:] }
        var s: [String: Any] = ["composition": c.id]
        guard generationJob == nil, viewedAsset == nil,
              stageStack?.id == c.id else { return s }
        if pagedOnStage { s["page"] = stagePage + 1 }
        if clipOnStage { s["frame"] = videoFrame }
        s["layer"] = activeLayer
        if markupOpen, !markup.selectedIds.isEmpty {
            s["objects"] = Array(markup.selectedIds).sorted()
        }
        return s
    }

    /// The box emptied of what was just sent -- the text view too, by
    /// the revision: the model's words alone emptied left them in the
    /// view, under the empty box's grey hint. Its media go too: each was
    /// ATTACHED to those words, as a chat attaches them (shown in their
    /// bubble, listed for the agent's tools), and the next words carry
    /// their own. (The row stayed before, and went with every message.)
    private func clearAgentPrompt() {
        // What it was asked: the agent's box comes back with it after
        // another target's (AppModel.promptHistory).
        agentWordsSent = PromptWords(prompt: prompt, marked: promptMarked,
                                     mentions: promptMentions,
                                     assetId: promptAssetId,
                                     name: promptName)
        promptMarked = ""
        promptMentions = []
        setPrompt("")
        let sent = Set(promptAttachments.map(\.id))
        withAnimation(Self.motion) {
            promptAttachments = []
            agentSkillFiles = []
        }
        for id in sent { referenceThumbs[id] = nil }
        promptChanged()
    }

    /// The Prompt Editor in the Agent tab is a CHAT (AgentChat): the
    /// conversation, its status row, an input at its foot -- unless the
    /// assistant's suggestion splits the card, or a text asset is being
    /// looked at in a tab of its own (a transcript opened from it).
    var agentChat: Bool {
        if screen == .agent { return activeModality.isAgentic }
        return promptImmersive && activeModality.isAgentic && !suggesting
            && !activeTabDoNotApply
    }

    /// The navigation bar's AGENT tab: where the Agent has something to
    /// think with -- the model it
    /// thinks with here downloaded (its own, or the Agentic Helper's: the
    /// settings' `using`; another helper downloaded but not chosen would
    /// fail its first turn), or the cloud set up (a key in the Keychain,
    /// or an OpenAI-compatible server's address).
    var agentTabOffered: Bool {
        guard let s = agentSettings else { return false }
        if let using = s.using, !using.isEmpty,
           helpers?.models.contains(where: {
               $0.id == using && $0.state == "installed"
           }) == true {
            return true
        }
        let p = s.cloud.provider
        return s.keys[p] == true
            || (p == "openai-compatible" && !s.cloud.baseUrl.isEmpty)
    }

    /// The AGENT's screen (AgentScreen) may open: offered, its target on.
    var canEnterAgentScreen: Bool {
        agentTabOffered && targetEnabled(.agent)
    }

    /// The AGENT's screen opened: the box's target the Agent's while it
    /// is, the one before kept to come back to; and where the person was
    /// in the editor -- its composition, page or frame, layer, objects --
    /// kept as what "this page", "this layer" mean to the agent meanwhile
    /// (agentStage): the stage is not shown. `kept`: agentStage as the
    /// editor had it, read before the screen changed (AppModel.show).
    func enterAgentScreen(kept: [String: Any]) {
        agentStageKept = kept
        if modality != .agent {
            targetBeforeAgentScreen = modality
            setModality(.agent)
        }
        if agentTabs.isEmpty {
            agentTabs = [AgentTab(skills: "full")]
            agentTabIndex = 0
        }
    }

    /// Back from it: the box's target as it was -- unless an agent at
    /// work holds the box -- and the editor's place its own again.
    func leaveAgentScreen() {
        agentStageKept = nil
        if let m = targetBeforeAgentScreen {
            targetBeforeAgentScreen = nil
            if modality == .agent { setModality(m) }
        }
    }

    /// How full the agent's model's context is: the session's, or --
    /// nothing said yet -- the context a new one would have.
    var agentContext: AgentContext? {
        if let c = agent?.context { return c }
        guard let s = agentSettings else { return nil }
        return AgentContext(used: 0, counted: 0, limit: s.contextTokens,
                            compactAt: s.compact == false ? 0 : 90)
    }

    /// The session's transcript (a text asset of Assets) opened to read,
    /// in the Prompt Editor's tab of its own.
    func openAgentTranscript() {
        guard let id = agent?.transcript else { return }
        // Read in the editor's Prompt Editor, a tab of its own.
        if screen == .agent { show(.editor) }
        reloadAssets()
        guard let a = asset(id: id), a.kind == "text" else {
            flash(String(localized: "Its transcript is not in Assets any more."),
                  level: .warning)
            return
        }
        openTextAsset(a)
    }

    /// The session as the core says it is now.
    func reloadAgent() {
        guard let core, let id = agent?.agent else { return }
        let r = core.agentState(id)
        guard r.ok,
              let next = DTO.decode(AgentSession.self, r["session"])
        else { return }
        let was = agent
        // Its words: the core's for the turn, when a new turn began or the
        // turn ended -- else what the stream has added since.
        if next.state != "thinking" || was?.state != "thinking"
            || (next.writing ?? "").count > agentWriting.count {
            agentWriting = next.writing ?? ""
        }
        if next.state != "thinking" || was?.state != "thinking"
            || (next.thinking ?? "").count > agentThinking.count {
            agentThinking = next.thinking ?? ""
        }
        withAnimation(Self.motion) { agent = next }
        showProgramDrawn(was: was, next: next)
        // Following it: the composition it works on is the one the stage
        // shows. The person looking elsewhere is left there (agentFollows).
        // While the stage plays its shot's preview, it goes there after.
        if agentFollows, let c = next.composition, !c.isEmpty,
           activeComposition?.id != c, viewedAsset == nil {
            if watchingAgentShot {
                agentShotReturns(to: c)
            } else {
                stageAgentComposition(c)
            }
        }
        // What it changed: the list and what the stage shows are read
        // again, as after an undo -- wherever the person is looking. Only
        // when it wrote something: a step that looked (get_composition,
        // a wait for its pictures) changed nothing to read again.
        if next.steps.count != was?.steps.count
            || next.steps.last?.state != was?.steps.last?.state {
            let rev = projectId.flatMap { core.assetsRevision(project: $0) }
            if rev == nil || rev != agentSeenRevision {
                agentSeenRevision = rev
                syncAfterHistory()
            }
            // Following it: the page or the time its step worked on.
            if agentFollows, let step = next.steps.last {
                showAgentStep(step)
            }
        }
        followAgentShots()
    }

    /// The agent's SHOTS under way (generate_video's steps waiting for
    /// their clip, its job given): each kept as a task the stage can
    /// watch, its previews kept as they come -- and, while the stage
    /// follows the agent and watches nothing of the person's, the one
    /// running watched: its TAE preview on the stage (the Prompt Editor's
    /// small one) as a clip Start made plays it, until it lands on the
    /// agent's timeline. A shot still queued is not: the timeline stays.
    func followAgentShots() {
        guard let a = agent, a.project == projectId,
              (a.skills ?? "full") == "full" else { return }
        let shots = a.steps.compactMap { s -> String? in
            guard s.tool == "generate_video", s.state == "waiting",
                  let job = s.job, !job.isEmpty else { return nil }
            return job
        }
        for job in shots { keepAgentShot(job) }
        guard agentFollows, agentAtWork, viewedAsset == nil,
              exportShow == nil, generationJob == nil,
              let run = shots.first(where: { jobs[$0]?.state == "running" })
        else { return }
        watchAgentShot(run)
    }

    /// The stage on the page -- or, on a timeline, at the time -- the
    /// step worked on, if it named one and the stage shows its
    /// composition.
    private func showAgentStep(_ step: AgentStep) {
        // Its shot's preview holds the stage: the step is shown after.
        guard activeComposition?.id == agent?.composition,
              !watchingAgentShot else { return }
        steerForAgent {
            if step.state == "done" || step.state == "waiting",
               let page = Self.agentStepPage(step),
               activeComposition?.isPaged == true,
               page - 1 != stagePage {
                goToPage(page - 1)
            }
            // On a timeline: the player where the step put something.
            if step.state == "done", let at = Self.agentStepStart(step),
               activeComposition?.isTimeline == true {
                seekVideo(to: Int((at * stageFrameRate.fps).rounded()))
            }
        }
    }

    /// The stage moved for the agent: the following goes on.
    func steerForAgent(_ move: () -> Void) {
        let was = agentSteering
        agentSteering = true
        move()
        agentSteering = was
    }

    /// The person moved the stage -- another asset viewed or set active,
    /// another page, the player sought: while an agent works, the stage
    /// stops following it (Follow on its card brings it back).
    func noteNavigation() {
        guard !agentSteering, agentFollows, agentAtWork else { return }
        withAnimation(Self.motion) { agentFollows = false }
    }

    /// Follow (the agent's card): the stage back on what the agent works
    /// on -- an asset viewed put away -- at its last step's page or time,
    /// and following it again.
    func followAgent() {
        guard let a = agent else { return }
        withAnimation(Self.motion) { agentFollows = true }
        steerForAgent { endViewing() }
        if let c = a.composition, !c.isEmpty {
            stageAgentComposition(c)
        }
        if let step = a.steps.last(where: {
            $0.state == "done" || $0.state == "waiting" }) {
            showAgentStep(step)
        }
        // A shot of its running: its preview on the stage again.
        followAgentShots()
    }

    /// Following, its button pressed (the agent's card): the stage stays
    /// where it is -- off a shot's preview, on the agent's composition --
    /// and the same button follows it again.
    func unfollowAgent() {
        withAnimation(Self.motion) { agentFollows = false }
        leaveAgentShot()
    }

    /// Where on a timeline a step put something (its result's "start",
    /// seconds), if it did.
    static func agentStepStart(_ step: AgentStep) -> Double? {
        guard let text = step.resultText,
              let data = text.data(using: .utf8),
              let j = try? JSONSerialization.jsonObject(with: data)
                as? [String: Any] else { return nil }
        return (j["start"] as? Double) ?? (j["start"] as? Int).map(Double.init)
    }

    /// The page a step worked on (its "page" argument, from 1), if any.
    static func agentStepPage(_ step: AgentStep) -> Int? {
        guard let text = step.argsText,
              let data = text.data(using: .utf8),
              let j = try? JSONSerialization.jsonObject(with: data)
                as? [String: Any] else { return nil }
        if let n = j["page"] as? Int { return n }
        if let d = j["page"] as? Double { return Int(d) }
        return nil
    }

    /// The agent's composition put on the stage -- once the asset list
    /// knows it.
    private func stageAgentComposition(_ id: String, tries: Int = 0) {
        if activeComposition?.id == id { return }
        // The person looked elsewhere meanwhile: they stay there.
        guard agentFollows else { return }
        if let a = asset(id: id) {
            steerForAgent { setActive(a) }
            return
        }
        guard tries < 10 else { return }
        reloadAssets()
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(200))
            self?.stageAgentComposition(id, tries: tries + 1)
        }
    }

    // ---- the person's word on a step

    func agentApprove(_ step: AgentStep) {
        agentReview(step, "approve")
    }

    func agentSkip(_ step: AgentStep) {
        agentReview(step, "skip", note: agentNote)
        agentNote = ""
    }

    func agentApproveAll(_ step: AgentStep) {
        agentReview(step, "approve_all")
    }

    private func agentReview(_ step: AgentStep, _ decision: String,
                             note: String = "") {
        guard let core, let id = agent?.agent else { return }
        let r = core.agentReview(id, step: step.n, decision: decision,
                                 note: note)
        if !r.ok { flash(r.message, level: .error) }
    }

    /// pause | resume | stop | review | auto
    func agentControl(_ action: String) {
        guard let core, let id = agent?.agent else { return }
        let r = core.agentControl(id, action)
        if !r.ok { flash(r.message, level: .error) }
        reloadAgent()
    }

    /// A finished session put away: the next request starts another.
    /// A target's sessions put away: those shown or kept for it stopped,
    /// its tabs fresh -- the Agent's, or Procedural's (Settings ›
    /// Experimental switching that off).
    func agentDismiss(_ target: Modality? = nil) {
        let shown = target == nil || target == modality
        if shown {
            if let a = agent, !a.ended { agentControl("stop") }
            withAnimation(Self.motion) {
                agent = nil
                agentWriting = ""
                agentThinking = ""
            }
        }
        if let target, target != modality,
           let kept = agentTargets.removeValue(forKey: target), let core {
            for t in kept.tabs {
                if let s = t.session, !s.ended {
                    _ = core.agentControl(s.agent, "stop")
                }
            }
        }
    }

    /// Procedural and the Agent each keep their own TABS -- their
    /// sessions, words being written -- the one shown live in `agentTabs`,
    /// the other's kept here as the target changes. The box's words go by
    /// Prompt History, as for every target.
    struct AgentTarget {
        var tabs: [AgentTab]
        var index: Int
    }

    func swapAgentTarget(from: Modality, to: Modality) {
        if from.isAgentic {
            stashAgentTab()
            agentTargets[from] = AgentTarget(tabs: agentTabs,
                                             index: agentTabIndex)
        }
        guard to.isAgentic else { return }
        let next = agentTargets[to] ?? AgentTarget(
            tabs: [AgentTab(skills: to == .procedural ? "procedural"
                                                       : "full")],
            index: 0)
        agentTabs = next.tabs
        agentTabIndex = min(next.index, next.tabs.count - 1)
        let t = agentTabs[agentTabIndex]
        agent = t.session
        agentWriting = t.writing
        agentThinking = ""
        if agent != nil { reloadAgent() }
    }

    // ---- Settings › Agentic Helper › Agent

    func setAgentSettings(_ s: [String: Any]) {
        guard let core else { return }
        let r = core.setAgentSettings(s)
        if !r.ok { flash(r.message, level: .error) }
        agentSettings = DTO.decode(AgentSettings.self,
                                   core.agentSettingsJSON())
        // The helpers' contexts are counted in the agent's Memory, and
        // beside its expert cache.
        if s["model"] != nil || s["memory_gb"] != nil
            || s["expert_cache_gb"] != nil {
            helpers = DTO.decode(HelperList.self, core.assistantsJSON())
        }
    }

    /// The key into the Keychain ("" removes it); never kept here.
    func setAgentKey(_ provider: String, _ key: String) {
        guard let core else { return }
        let r = core.setAgentKey(provider, key)
        if !r.ok { flash(r.message, level: .error) }
        agentSettings = DTO.decode(AgentSettings.self,
                                   core.agentSettingsJSON())
    }

    // ---- words

    /// What the session is doing, as the card says it.
    var agentStateLabel: String {
        guard let a = agent else { return "" }
        switch a.state {
        case "starting", "thinking": return String(localized: "Thinking…")
        case "review": return String(localized: "Waiting for your word")
        case "acting": return String(localized: "Working…")
        case "waiting": return String(localized: "Waiting for generations…")
        case "compacting":
            return String(localized: "Compacting the conversation…")
        case "paused": return String(localized: "Paused")
        case "asking": return String(localized: "It asks you")
        case "done": return String(localized: "Done")
        case "failed": return String(localized: "Stopped by an error")
        case "stopped": return String(localized: "Stopped")
        default: return a.state
        }
    }

    /// Where its model thinks, in words.
    var agentBackendLabel: String {
        guard let b = agent?.backend else {
            // Nothing asked yet: the model a session would think with.
            if agentSettings?.backend == "cloud" {
                let m = agentSettings?.cloud.model ?? ""
                return m.isEmpty ? String(localized: "the cloud") : m
            }
            if let name = agentSettings?.plan?.name, !name.isEmpty {
                return String(localized: "\(name) on this Mac")
            }
            return String(localized: "this Mac's helper")
        }
        let model = b.model ?? ""
        switch b.kind {
        case "cloud": return "\(model) · \(b.where ?? "")"
        case "fleet":
            return String(localized: "\(model) on \(b.where ?? "")")
        default: return String(localized: "\(model) on this Mac")
        }
    }

    /// A tool's name as a step is titled, in the UI's language.
    static func agentToolTitle(_ tool: String) -> String {
        switch tool {
        case "get_project": String(localized: "Look at the Project")
        case "list_models": String(localized: "Look at the Models")
        case "model_options": String(localized: "Look at a Model's Options")
        case "get_composition": String(localized: "Look at a Composition")
        case "view_page": String(localized: "Look at a Page")
        case "view_asset": String(localized: "Look at an Asset")
        case "get_exif": String(localized: "Read a Photo's EXIF")
        case "get_recipe": String(localized: "Look at What Made It")
        case "find_objects": String(localized: "Find Texts and Shapes")
        case "create_composition": String(localized: "Make a Composition")
        case "add_pages": String(localized: "Add Pages")
        case "remove_page": String(localized: "Remove Page")
        case "update_composition": String(localized: "Change a Composition")
        case "add_text": String(localized: "Add Text")
        case "add_shape": String(localized: "Add Shape")
        case "update_object": String(localized: "Change Text or Shape")
        case "move_objects": String(localized: "Move Texts and Shapes")
        case "remove_object": String(localized: "Remove Text or Shape")
        case "arrange_objects": String(localized: "Arrange Texts and Shapes")
        case "draw_strokes": String(localized: "Draw with the Brush")
        case "flow_text": String(localized: "Lay Out Text")
        case "add_page_progress": String(localized: "Add Page Progress")
        case "place_asset": String(localized: "Place Asset")
        case "set_layer_box": String(localized: "Move Layer")
        case "upscale_layer": String(localized: "Upscale Layer")
        case "set_layer_pages": String(localized: "Layer Pages")
        case "arrange_layer": String(localized: "Arrange Layer")
        case "remove_layer": String(localized: "Remove Layer")
        case "rename_layer": String(localized: "Rename Layer")
        case "set_layer_visible": String(localized: "Show or Hide Layer")
        case "adjust_layer": String(localized: "Adjust Layer")
        case "key_layer": String(localized: "Key Layer over Time")
        case "add_mask": String(localized: "Add a Mask")
        case "set_layer_mask": String(localized: "Use Layer as a Mask")
        case "group_layers": String(localized: "Group Layers")
        case "ungroup_layers": String(localized: "Ungroup Layers")
        case "duplicate_layer": String(localized: "Duplicate Layer")
        case "merge_layers": String(localized: "Merge Layers")
        case "set_layer_source": String(localized: "Change What a Layer Shows")
        case "lock_layer": String(localized: "Lock Layer")
        case "flatten_layer": String(localized: "Flatten Layer")
        case "decompose_layer": String(localized: "Decompose Layer")
        case "rename_asset": String(localized: "Rename Asset")
        case "file_assets": String(localized: "File Assets")
        case "remove_asset": String(localized: "Remove Asset")
        case "grab_frame": String(localized: "Grab a Frame")
        case "make_inpaint_mask": String(localized: "Make an Inpaint Mask")
        case "create_prompt": String(localized: "Save Prompt")
        case "save_text": String(localized: "Keep a Text")
        case "enhance_prompt": String(localized: "Enhance Prompt")
        case "generate_image": String(localized: "Generate Picture")
        case "wait_for_generations":
            String(localized: "Wait for Generations")
        case "ask_user": String(localized: "Ask You")
        case "describe_clip": String(localized: "Watch a Clip")
        case "transcribe": String(localized: "Listen to a Sound")
        case "separate_sound": String(localized: "Separate a Song")
        case "view_frames": String(localized: "Look at Frames")
        case "add_clip": String(localized: "Add Clip")
        case "add_sound": String(localized: "Add Sound")
        case "set_layer_time": String(localized: "Trim Layer")
        case "set_layer_sound": String(localized: "Layer Sound")
        case "set_transition": String(localized: "Transition")
        case "set_timeline_length": String(localized: "Timeline Length")
        case "generate_music": String(localized: "Generate Music")
        case "generate_sound_effect": String(localized: "Generate a Sound Effect")
        case "generate_voiceover": String(localized: "Generate Voice-Over")
        case "generate_video": String(localized: "Generate a Shot")
        case "make_refmod": String(localized: "Make a RefMod")
        default: tool
        }
    }

    /// A step's glyph by its state.
    static func agentStepSymbol(_ state: String) -> String {
        switch state {
        case "proposed": "hand.raised"
        case "running": "arrow.triangle.2.circlepath"
        case "waiting": "hourglass"
        case "done": "checkmark.circle"
        case "failed": "exclamationmark.triangle"
        case "skipped": "arrow.uturn.right.circle"
        default: "circle"
        }
    }
}

/// A SKILL staged in the agent's row (AppModel.agentSkillFiles): its
/// file or folder, and its name and description as the core read them.
struct StagedSkill: Identifiable, Hashable, Sendable {
    let id = UUID()
    let url: URL
    let name: String
    let description: String
}
