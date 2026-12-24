import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: The core's events heard, results landing; notices.

/// WORK UNDER WAY held off App Nap: while any window has a task queued
/// or running, the process asks macOS for user-initiated work -- or,
/// switched to another app (and in a scripted run, never in front), its
/// CPU work was throttled: a clip's shots read in 87 s against 37
/// (2026-12-19). Idle sleep is not held off; only the throttling.
@MainActor
final class WorkActivity {
    static let shared = WorkActivity()
    private var busy: Set<ObjectIdentifier> = []
    private var token: NSObjectProtocol?

    func note(_ who: AnyObject, busy on: Bool) {
        let id = ObjectIdentifier(who)
        if on { busy.insert(id) } else { busy.remove(id) }
        if !busy.isEmpty, token == nil {
            token = ProcessInfo.processInfo.beginActivity(
                options: .userInitiatedAllowingIdleSystemSleep,
                reason: "Valtz is generating or reading media")
        } else if busy.isEmpty, let t = token {
            ProcessInfo.processInfo.endActivity(t)
            token = nil
        }
    }
}

extension AppModel {
    /// A task queued or running here: App Nap held off (WorkActivity).
    func noteWork() {
        WorkActivity.shared.note(self, busy: jobs.values.contains {
            $0.state == "queued" || $0.state == "running"
        })
    }
}

extension AppModel {
    // MARK: - Events

    func handle(_ ev: CoreEvent) {
        defer {
            if ev.kind.hasPrefix("job.") { noteWork() }
        }
        let p = ev.payload
        // Another window's project's job: its own (a job in no project --
        // a download -- is every window's).
        if ev.kind.hasPrefix("job."), let pid = p["project"] as? String,
           !pid.isEmpty, pid != projectId {
            return
        }
        if ev.kind.hasPrefix("job."), trainer.training {
            trainer.handle(ev)
        }
        if ev.kind.hasPrefix("fleet.") || ev.kind == "job.runner" {
            handleFleet(ev)
            return
        }
        if ev.kind.hasPrefix("video-plan.") {
            heardVideoPlan(ev.kind, p)
            return
        }
        if ev.kind.hasPrefix("plan.") || ev.kind == "job.finished"
            || ev.kind == "job.failed" || ev.kind == "job.cancelled"
            || ev.kind == "job.queued" {
            planner.heard(ev.kind, p)
        }
        switch ev.kind {
        case "log":
            note(p["level"] as? String ?? "info",
                 "\(p["category"] as? String ?? ""): "
                     + "\(p["message"] as? String ?? "")")
        case "assets.changed":
            reloadAssets()
            if p["reason"] as? String == "imported" { remuxedThumbs() }
            // Beats or bookmarks attached, taken off, or made (DESIGN
            // §4v, §4w): the timeline's layers have them through the
            // stack's plan.
            let reason = p["reason"] as? String ?? ""
            let built = reason == "built"
                ? asset(id: p["asset"] as? String ?? "") : nil
            if clipOnStage, reason == "beats" || reason == "bookmarks"
                || built?.isBeats == true
                || built?.givesBookmarks == true {
                refreshStackPlan()
            }
        case "project.changed":
            documentChanged(p)
        case "project.renamed":
            if p["project"] as? String == projectId {
                projectName = p["name"] as? String ?? projectName
                projectPath = p["path"] as? String ?? projectPath
            }
        case "history.changed":
            reloadHistory()
        case "models.changed":
            refreshMachine()
            modelsRevision &+= 1
        case "locations.changed":
            if let core {
                paths = DTO.decode(PathsInfo.self, core.pathsJSON())
            }
            refreshLocations()
        case "job.queued":
            if let job = ev.job {
                jobs[job] = JobInfo(title: p["title"] as? String ?? "",
                                    purpose: p["purpose"] as? String ?? "",
                                    state: "queued", progress: 0,
                                    model: p["model"] as? String ?? "",
                                    project: p["project"] as? String ?? "")
            }
            if p["purpose"] as? String == "build"
                || p["purpose"] as? String == "export" {
                reloadTasks()
            }
            // A model on its way: the model field offers it (a job asked
            // of it waits for the download), Auto may pick it.
            if p["purpose"] as? String == "download" {
                refreshRunnable()
                modelsRevision &+= 1
            }
            // A generation's prompt, captured: the box's words are it now
            // (the next Start keeps it for the same words).
            if ev.job == lastBegun, let id = p["asset"] as? String {
                reloadAssets()
                // Begun from the enhanced prompt, the original is still
                // the box's (startEnhanced).
                if !begunEnhanced, let pa = asset(id: id)?
                    .promptInput {
                    promptAssetId = pa
                }
            }
        case "job.started":
            if let job = ev.job {
                jobs[job]?.state = "running"
                jobs[job]?.started = .now
                // A task's clock starts as it leaves the queue.
                if taskContexts[job] != nil {
                    taskContexts[job]?.started = .now
                    if job == generationJob { generationStarted = .now }
                }
                if !tasks.isEmpty { reloadTasks() }
                // Following the queue: the next generation as it begins,
                // the one before it done.
                if followsQueue, job != generationJob,
                   taskContexts[job].map({ !$0.agents && !$0.plan }) == true,
                   generationJob.map({ jobs[$0]?.state != "running" })
                       ?? true {
                    watchTask(job)
                }
                // Following the agent: its shot as it begins.
                if agent != nil { followAgentShots() }
                // The plan's take, as it begins.
                planner.followTakes()
            }
        case "job.progress":
            guard let job = ev.job else { break }
            if let prog = p["progress"] as? Double, prog >= 0 {
                jobs[job]?.progress = prog
            }
            // A big file being imported: its name and how far, every two
            // seconds (the core tells only those that take that long).
            if let file = p["file"] as? String,
               let part = p["file_progress"] as? Double {
                let pct = String(Int((part * 100).rounded(.down)))
                let text = String(localized: "Importing \(file) · \(pct)%")
                flash(text)
                importNotice = (job, text)
            }
            if let phase = JobPhase(p), jobs[job]?.phase != phase {
                jobs[job]?.phase = phase
                // Refining after the preview: the preview's last frames
                // stay on the stage, said to be refined, step by step.
                if job == generationJob, phase.phase == "refine",
                   phase.steps > 0, stage.clip != nil || stage.a != nil,
                   stage.clip?.draft != true {
                    let d = String(phase.step), n = String(phase.steps)
                    stage.aLabel = String(localized: "Refining · step \(d) of \(n)")
                }
                if let left = phase.left { estimateEnd(job, in: left) }
                if job == exportShow?.job, let left = phase.left {
                    exportShow?.ends = Date.now.addingTimeInterval(left)
                }
            }
        case "job.preview":
            guard let job = ev.job else { break }
            // A regenerated clip's decoded draft holds the stage until the
            // result: a TAE step arriving after it is older.
            let draft = p["draft"] as? Bool ?? false
            if !draft, taskContexts[job]?.clip?.draft == true { break }
            if let prog = p["progress"] as? Double, prog >= 0 {
                jobs[job]?.progress = prog
            }
            if job == exportShow?.job, let img = ev.image {
                exportShow?.preview = img
            }
            // A batch's mosaic: kept whole, cut into its pictures' tiles.
            if let m = p["mosaic"] as? [String: Any], let img = ev.image {
                batchPreviews[job, default: BatchPreview()]
                    .take(mosaic: img, m)
            } else if let i = p["batch_index"] as? Int, let img = ev.image {
                // A serial batch's: the picture being made, its own.
                batchPreviews[job, default: BatchPreview()].pictures[i] = img
            }
            // A task's latest frame, kept for when it is watched (the
            // last only: a clip's is the whole clip, every step).
            if taskContexts[job] != nil, let img = ev.image {
                let step = p["step"] as? Int ?? 0
                if let a = tasks.first(where: { $0.job == job })?.asset,
                   !a.isEmpty {
                    taskThumbs[a] = img
                    taskClips[a] = ev.clip.isEmpty ? nil : PreviewClip(
                        frames: ev.clip, fps: p["fps"] as? Double ?? 24,
                        step: step, draft: draft)
                }
                taskContexts[job]?.step = step
                taskContexts[job]?.steps = p["steps"] as? Int ?? 0
                taskContexts[job]?.refineSteps =
                    p["refine_steps"] as? Int ?? 0
                if ev.clip.isEmpty {
                    taskContexts[job]?.preview = img
                    taskContexts[job]?.clip = nil
                } else {
                    taskContexts[job]?.clip = PreviewClip(
                        frames: ev.clip, fps: p["fps"] as? Double ?? 24,
                        step: step, draft: draft)
                }
            }
            if job == generationJob, let ctx = taskContexts[job] {
                liveStep = ctx.step
                liveSteps = ctx.steps
                liveRefineSteps = ctx.refineSteps
                if let clip = ctx.clip {
                    showLiveClip(clip)
                } else if let img = ctx.preview {
                    showLive(img)
                }
            }
        // An MCP client at work on this window's project: said on the
        // screen, for a person looking at Valtz (DESIGN §9e).
        case "mcp.connected", "mcp.call":
            guard (p["project"] as? String) == projectId else { break }
            let client = p["client"] as? String
                ?? String(localized: "An agent")
            let title = p["title"] as? String ?? ""
            if ev.kind == "mcp.connected" {
                flash(String(localized: "\(client) connected over MCP"),
                      level: .info)
            } else if p["asks"] as? Bool == true {
                flash(String(localized: "\(client) asks to \(title): answer in the Agent chat"),
                      level: .warning)
            } else {
                flash(String(localized: "\(client): \(title)…"),
                      level: .info)
            }
        case "agent.changed":
            if let id = p["agent"] as? String, id == planMaking {
                planMakingChanged(id)
            }
            if (p["agent"] as? String) == agent?.agent {
                reloadAgent()
            } else if let id = p["agent"] as? String {
                reloadAgentTab(session: id)
            }
        case "agent.speed":
            if let id = p["agent"] as? String,
               let sp = DTO.decode(AgentLiveSpeed.self, p["speed"]) {
                agentLiveSpeed[id] = sp
            }
        case "agent.thinking":
            if (p["agent"] as? String) == agent?.agent {
                agentThinking += p["text"] as? String ?? ""
            }
        case "agent.text":
            if (p["agent"] as? String) == agent?.agent {
                agentWriting += p["text"] as? String ?? ""
            } else if let id = p["agent"] as? String {
                agentTabWrote(session: id, p["text"] as? String ?? "")
            }
        case "assist.partial":
            if ev.job == enhanceJob {
                enhanceDraft = p["prompt"] as? String ?? enhanceDraft
            }
        case "assist.enhanced":
            if ev.job == enhanceJob {
                var e = EnhancedPrompt(
                    prompt: p["prompt"] as? String ?? "",
                    negative: p["negative"] as? String ?? "",
                    title: p["title"] as? String ?? "",
                    aspect: p["aspect"] as? String ?? "",
                    follow: p["follow"] as? String ?? "",
                    model: enhanceFor,
                    stats: DTO.decode(AgentTurnStats.self, p["stats"]))
                e.from = enhanceFrom
                enhancedBefore = nil
                if enhanceHere {
                    withAnimation(Self.motion) {
                        enhanced = e
                        // In the editor it is the one Start uses, until
                        // the person says otherwise -- and the shape it
                        // was written for the output's.
                        if promptImmersive {
                            promptUsesEnhanced = true
                            applySuggestedShape(aspect: e.aspect,
                                                follow: e.follow)
                        }
                    }
                } else if let i = promptTabs.firstIndex(where: {
                    $0.id == enhanceTab }) {
                    // Written for a tab not open now: it waits there.
                    promptTabs[i].enhanced = e
                    promptTabs[i].usesEnhanced = true
                }
            }
        case "assist.intent":
            // Asked as the prompt is typed: the window in front's.
            guard EditorWindows.shared.owner(of: nil) === self else { break }
            intent = IntentInfo(
                intent: p["intent"] as? String ?? "unknown",
                confidence: p["confidence"] as? Double ?? 0,
                fromModel: p["from_model"] as? Bool ?? false)
        case "job.finished", "job.failed", "job.cancelled":
            let wasDownload = ev.job.flatMap { jobs[$0]?.purpose }
                == "download"
            // Its import's progress no longer stands in the notice.
            if let shown = importNotice, shown.job == ev.job {
                importNotice = nil
                if notice?.text == shown.text { dismissNotice() }
            }
            finish(ev)
            if wasDownload { modelsRevision &+= 1 }
        default:
            break
        }
    }

    func showLive(_ img: CGImage) {
        // The live frame takes the stage from the picture to edit (and
        // from any render of its adjustments still on its way).
        adjustTask?.cancel()
        stage.a = img
        stage.video = nil
        stage.clip = nil
        stage.aLabel = liveStepLabel
        stageBaseURL = nil
        stageBaseOriginal = nil
        stageBeforeBase = nil
        if !stageVisible {
            // The first frame: the icon gives way to the result card.
            liveFitPending = false
            stage.fitRequest += 1
            withAnimation(Self.motion) { stageVisible = true }
        } else {
            fitLiveOnce()
        }
    }

    /// The watched task's first frame on a stage already showing
    /// something: fitted, as a preview opened is.
    func fitLiveOnce() {
        guard liveFitPending else { return }
        liveFitPending = false
        stage.fitRequest += 1
    }

    /// A video's live preview: the whole clip as the model has it at this
    /// step, looped on the stage; the next step replaces it. After the
    /// last step the real decoders run (picture and sound): the progress
    /// caption says so.
    func showLiveClip(_ clip: PreviewClip) {
        adjustTask?.cancel()
        stage.a = clip.frames.first   // the layout's shape, and a poster
        stage.clip = clip
        stage.video = nil
        stage.b = nil
        stage.bLabel = ""
        stage.mode = .a
        stage.aLabel = clip.draft
            ? String(localized: "Low resolution pass")
            : liveStepLabel
        stageBaseURL = nil
        stageBaseOriginal = nil
        stageBeforeBase = nil
        stageOriginal = nil
        if !stageVisible {
            liveFitPending = false
            stage.fitRequest += 1
            withAnimation(Self.motion) { stageVisible = true }
        } else {
            fitLiveOnce()
        }
    }

    func finish(_ ev: CoreEvent) {
        guard let job = ev.job else { return }
        let state = String(ev.kind.dropFirst(4))
        jobs[job]?.state = state
        jobs[job]?.phase = nil
        if !tasks.isEmpty || taskContexts[job] != nil { reloadTasks() }
        if state == "finished" { jobs[job]?.progress = 1 }
        // A generation landed in this project: saved, where it says so.
        if state == "finished", let j = jobs[job], j.purpose == "build",
           j.project == projectId, document.autosave == "generation" {
            autoSaveSoon()
        }
        // Links checked: an original found missing writes nothing.
        if jobs[job]?.purpose == "refresh-links" { reloadAssets(force: true) }
        // A download ended -- stopped as asked, or not: its row is itself
        // again.
        if let j = jobs[job], j.purpose == "download", !j.model.isEmpty {
            downloadStopping[j.model] = nil
        }
        // A folder moved (Settings › General › Storage): where things are
        // now; a failure said in Settings, where it was asked.
        if jobs[job]?.purpose == "relocate" { relocationEnded(ev) }
        // A compress done: what it freed, under its row.
        if state == "finished", let j = jobs[job], j.purpose == "compress",
           !j.model.isEmpty {
            let bits = ev.payload["bits"] as? Int ?? 0
            let freed = Int64(ev.payload["freed"] as? Int ?? 0)
                .formatted(.byteCount(style: .file))
            compressNotes[j.model] = .init(
                level: "info",
                text: ev.payload["kept_original"] as? Bool == true
                    ? String(localized: "Compressed to \(String(bits))-bit, the original kept beside it: the copy is in use. Choose which to keep in the compress menu.")
                    : String(localized: "Compressed to \(String(bits))-bit: \(freed) freed."))
        }
        if ev.kind == "job.failed" {
            let msg = L10n.coreMessage(ev.payload)
            note("error", msg)
            // A download's failure stays under its row in Capabilities,
            // and a compress's.
            if let j = jobs[job], j.purpose == "download", !j.model.isEmpty {
                downloadFailures[j.model] = msg
            }
            if let j = jobs[job], j.purpose == "compress", !j.model.isEmpty {
                compressNotes[j.model] = .init(level: "error", text: msg)
            }
            // An import some files of which could not be read: which, and
            // why, in either mode (Gen's tray said nothing).
            if jobs[job]?.purpose == "import" {
                flash(Self.importFailureText(msg, ev.payload),
                      level: .error)
            }
            // Refused for memory: its numbers and what to change stay over
            // the prompt, rather than a line that goes in six seconds.
            let task = taskContexts[job] != nil
            if taskContexts[job]?.agents == true
                || (taskContexts[job]?.program == true
                    && taskContexts[job]?.asked == false) {
                // The agent's shot, a session's program: the agent's to
                // tell, its step says it.
            } else if taskContexts[job]?.plan == true {
                // A plan's take: said, and kept by its segment.
                planner.takeFailed(job, msg)
                flash(msg, level: .error)
            } else if job == generationJob || job == upscaleJob,
               let f = MemoryFailure(ev.payload, message: msg) {
                withAnimation(Self.motion) { memoryFailure = f }
            } else if task && job != generationJob {
                // A task not watched: whose it was, and why.
                let title = jobs[job]?.title ?? ""
                flash(title.isEmpty ? msg
                      : String(localized: "\(title): \(msg)"), level: .error)
            } else if job == generationJob || job == enhanceJob
                || job == upscaleJob || job == interpolateJob
                || exportJobs[job] != nil {
                flash(msg, level: .error)
            }
        }
        // An interpolation ended: its layer shows the clip at its new
        // rate (the core swapped it; its look as it was).
        if job == interpolateJob {
            withAnimation(Self.motion) { interpolateJob = nil }
            if ev.kind == "job.finished" {
                syncAfterHistory()
                flash(String(localized: "Interpolated: the layer shows its clip with the frames in between made"))
            }
        }
        // An upscale ended: its layer shows the result (the core swapped
        // it), its scale divided by as much.
        if job == upscaleJob {
            withAnimation(Self.motion) { upscaleJob = nil }
            if ev.kind == "job.finished" {
                // The core swapped the layer's source and divided its
                // scale: the panels take the layer as it now is, writing
                // nothing back. Saved first (selectLayer did), the panel's
                // old scale went back over the new clip -- shown right on
                // the stage, exported twice its size from a corner.
                syncAfterHistory()
                flash(String(localized: "Upscaled: the layer shows the result at its own pixels"))
            } else if ev.kind == "job.cancelled" {
                flash(String(localized: "Upscale stopped"))
            }
        }
        if let dest = exportJobs.removeValue(forKey: job),
           ev.kind == "job.finished" {
            // A still's pages: a file each, numbered beside the name.
            if let paths = ev.payload["paths"] as? [String],
               paths.count > 1 {
                let n = String(paths.count)
                let first = (paths.first as NSString?)?.lastPathComponent
                    ?? dest.lastPathComponent
                flash(String(localized: "Saved \(n) pages, from \(first)"))
            } else {
                flash(String(localized: "Saved \(dest.lastPathComponent)"))
            }
        }
        if job == exportShow?.job {
            withAnimation(Self.motion) { exportShow = nil }
            if ev.kind == "job.cancelled" {
                flash(String(localized: "Export stopped"))
            }
        }
        if job == enhanceJob {
            withAnimation(Self.motion) {
                // Not written: the one it would have replaced stays.
                if let b = enhancedBefore, promptImmersive {
                    if enhanceHere {
                        if enhanced == nil { enhanced = b }
                    } else if let i = promptTabs.firstIndex(where: {
                        $0.id == enhanceTab }),
                              promptTabs[i].enhanced == nil {
                        promptTabs[i].enhanced = b
                    }
                }
                enhancedBefore = nil
                enhanceJob = nil
                enhanceTab = nil
                enhanceDraft = ""
            }
        }
        // A PROGRAM drawn (DESIGN §4t): in Assets already, viewed as it
        // lands -- watched, or the Procedural tab shown; failed or
        // stopped, the stage back as it was.
        if let ctx = taskContexts[job], ctx.program {
            let watched = job == generationJob
            if !Self.keepsViewState {
                print("snapshot: program-landed job=\(job) \(ev.kind) watched=\(watched) previews=\(ctx.step)/\(ctx.steps) preview=\(ctx.preview.map { "\($0.width)x\($0.height)" } ?? "-")")
            }
            let back = watchReturn.flatMap { asset(id: $0) }
            taskContexts[job] = nil
            if let a = ev.payload["asset"] as? String {
                taskThumbs[a] = nil
                taskClips[a] = nil
            }
            if watched { unwatchTask() }
            reloadAssets()
            if ev.kind == "job.finished",
               watched || activeModality == .procedural,
               let id = ev.payload["asset"] as? String,
               let a = asset(id: id) {
                if viewedAsset == a.id {
                    putOnStage(a)
                    askAutoplay(a.id)
                } else {
                    steerForAgent { viewAsset(a) }
                }
            } else if watched {
                if let back { putOnStage(back) } else { clearStage() }
            }
            return
        }
        // A task Start began: its result placed, watched or not.
        // The agent's shot: laid on its timeline by the core, the stage
        // back there -- or on its next shot, running.
        if taskContexts[job]?.agents == true {
            if job == generationJob { leaveAgentShot() }
            taskContexts[job] = nil
            if let a = ev.payload["asset"] as? String {
                taskThumbs[a] = nil
                taskClips[a] = nil
            }
            followAgentShots()
            return
        }
        // A plan's take: its segment's, landed nowhere -- watched, it is
        // what the stage shows next.
        if taskContexts[job]?.plan == true {
            let watched = job == generationJob
            let back = watchReturn.flatMap { asset(id: $0) }
            let made = ev.payload["asset"] as? String
            taskContexts[job] = nil
            if let made {
                taskThumbs[made] = nil
                taskClips[made] = nil
            }
            if watched { unwatchTask() }
            reloadAssets()
            reloadTasks()
            planner.takeLanded(made ?? "", made: ev.kind == "job.finished",
                               watched: watched, back: back)
            return
        }
        guard let ctx = taskContexts.removeValue(forKey: job) else {
            // Watched, whatever it was: the stage lets it go (Stop stayed,
            // its arc going round, a click doing nothing).
            if job == generationJob { unwatchTask() }
            return
        }
        if let a = ev.payload["asset"] as? String {
                taskThumbs[a] = nil
                taskClips[a] = nil
            }
        // Gen's: in the scratch tray already -- nothing lands. Watched by
        // the editor's stage (Start on Gen watches it too), the stage lets
        // it go and shows what it showed before: left watched, Stop stayed
        // after the job ended, its arc going round, and the editor's stage
        // held its last preview under a bar going to and fro.
        if ctx.scratch {
            if job == generationJob {
                let back = watchReturn.flatMap { asset(id: $0) }
                unwatchTask()
                if let back { putOnStage(back) } else { clearStage() }
            }
            batchPreviews[job] = nil
            reloadAssets()
            reloadTasks()
            batchStopped = batchStopped.filter { asset(id: $0) != nil }
            genStage = genStage.filter { asset(id: $0) != nil }
            // Failed or stopped: a tile left being made, its task gone,
            // goes -- nothing will replace it.
            if ev.kind != "job.finished" {
                withAnimation(Self.motion) {
                    genStage.removeAll { id in
                        asset(id: id).map {
                            !$0.isMade && genTask(of: $0.id) == nil
                        } ?? true
                    }
                    if !canGenCompare { genCompare = false }
                }
                genStagePlaceholderSource = genStagePlaceholderSource
                    .filter { genStage.contains($0.key) }
            }
            // A continuation made: on its timeline, and that onto the
            // stage too.
            if ev.kind == "job.finished", let onto = ctx.onto,
               let made = ev.payload["asset"] as? String {
                genContinuationLanded(made, job: job, onto: onto,
                                      offset: ctx.offset)
            }
            // A clip or a sound made: its player, in step with the rest.
            syncGenPlayback()
            return
        }
        let watched = job == generationJob
        if watched {
            withAnimation(Self.motion) { generationJob = nil }
        }
        reloadAssets()
        let asset = (ev.payload["asset"] as? String).flatMap { id in
            asset(id: id)
        }
        // A generation is an asset, raw; it LANDS as a new layer of the
        // composition active at Start -- else in a composition of its own
        // (the project's when there is none) -- one command with it, and
        // that composition is what the stage shows.
        var placed: (doc: AssetDTO, layer: String)?
        // An agent at work holds the project: the result stays in Assets,
        // laid nowhere (Use it once the agent is done).
        if state == "finished", let asset, asset.kind == "refmod" {
            // A RefMod is a reference, not a picture to lay anywhere.
            flash(String(localized: "RefMod “\(asset.name)” made, in Assets: drag it into the prompt's row to use it."))
        } else if state == "finished", let asset, agentHolds {
            flash(String(localized: "“\(asset.name)” is in Assets: the agent is working on this project, so it was not laid on the stage."))
        } else if state == "finished", let asset, let core, let projectId,
           asset.kind == "image" || asset.kind == "video"
               || asset.kind == "audio" {
            var req: [String: Any] = ["asset": asset.id, "join": job]
            if landingFit != .center { req["fit"] = landingFit.rawValue }
            if let onto = ctx.onto {
                req["onto"] = onto
                if let at = ctx.at { req["at"] = at }
                req["offset"] = ctx.offset
                if placesAtEnd(asset.kind) { req["at_end"] = true }
                if asset.kind == "image", picturesOnNewPage {
                    req["new_page"] = true
                }
            } else if ctx.intoProject, let project = projectViews.first {
                // On top of what an earlier result of the queue made the
                // project's (a kind it cannot show: one of its own).
                req["onto"] = project.id
                if placesAtEnd(asset.kind) { req["at_end"] = true }
                if asset.kind == "image", picturesOnNewPage {
                    req["new_page"] = true
                }
            }
            let r = core.assetOp(project: projectId, "place-result", req)
            if r.ok, let view = r["asset"] as? String {
                reloadAssets()
                if let doc = self.asset(id: view) {
                    placed = (doc, r["layer"] as? String ?? "")
                }
            } else if !r.ok {
                note("error", r.message)
            }
        }
        // The second result made: Assets shown, where both are
        // (Settings › General › Generations).
        if state == "finished", revealsResults, let asset,
           asset.isGeneration {
            let made = assets.filter { $0.isGeneration && $0.head > 0 }
                .count
            if made == 2 {
                landingCounts.results += 1
                revealTasks()
            }
        }
        guard watched else {
            // Not watched: the stage stays with what is being done there
            // -- drawn again when that is what the result went into.
            guard let placed else { return }
            if placed.doc.id == stageAssetId, generationJob == nil {
                layersChanged()
                showLandedPage(placed)
                landed(on: placed.doc, layer: placed.layer)
            } else if viewedAsset != nil, viewReturn == nil {
                // An asset viewed while nothing was active -- an empty
                // project's first result on its way: the composition it
                // landed in is what the viewing gives way to. It went back
                // to nothing, and the stage stayed empty (2026-11-01).
                viewReturn = placed.doc.id
            } else if stageBare {
                // Nothing there to stay with -- the viewing ended before it
                // landed: the result takes the stage, as one watched does.
                showLanded(placed, result: asset, state: state, task: ctx)
            }
            return
        }
        if let placed {
            showLanded(placed, result: asset, state: state, task: ctx)
        } else {
            // A clip made, not placed: it plays as Settings say.
            if state == "finished", asset?.kind == "video" {
                landedClip = asset?.id
                askLandedAutoplay(asset?.id)
            }
            finishStage(state: state, asset: asset, task: ctx)
        }
        // Following the queue: the next generation, if it began before
        // this one's end was heard. (Its preview follows as it comes; the
        // result just landed shows till then.)
        if followsQueue, let next = runningGeneration { watchTask(next) }
    }

    /// A result placed as `placed`'s layer, on the stage: the composition
    /// it landed in shown, that layer selected, the timeline opened onto
    /// it as Settings say; a clip played as they say.
    func showLanded(_ placed: (doc: AssetDTO, layer: String),
                            result: AssetDTO?, state: String,
                            task: TaskContext) {
        if state == "finished", result?.kind == "video" {
            landedClip = placed.doc.id
            askLandedAutoplay(placed.doc.id)
        }
        finishStage(state: "finished", asset: placed.doc, result: result,
                    layer: placed.layer, task: task)
        selectLayer(placed.layer)
        showLandedPage(placed)
        landed(on: placed.doc, layer: placed.layer)
    }

    /// The page a result landed on, on the stage -- a picture given a
    /// page of its own (Settings' On a New Page) is not on the page shown.
    func showLandedPage(_ placed: (doc: AssetDTO, layer: String)) {
        guard placed.doc.id == stageAssetId, let pic = stagePicture,
              pic.isPaged,
              let l = placed.doc.layerStack.first(where: {
                  $0.id == placed.layer }),
              let span = pic.pageSpan(of: l), !span.contains(stagePage)
        else { return }
        goToPage(span.lowerBound)
    }

    /// Nothing on the stage of its own: no asset shown or viewed, no
    /// picture to edit, no task watched -- the mark.
    var stageBare: Bool {
        stageAssetId == nil && viewedAsset == nil && stageBaseURL == nil
            && generationJob == nil && exportShow == nil
    }

    /// What is on the stage now, as it is: `asset`, showing `result` --
    /// the generation -- on `layer` (nil: it is the result itself). The
    /// compare opens by itself for an image EDIT only: A the new picture,
    /// B what it was edited from, as the model got it and fitted as the
    /// engine fitted it, so a wipe lines up (editB). Any other result is
    /// shown alone, what was there before set aside for the title bar's
    /// compare button.
    func finishStage(state: String, asset: AssetDTO?,
                             result: AssetDTO? = nil,
                             layer: String? = nil,
                             task: TaskContext? = nil) {
        unwatchTask()
        if state == "finished", let asset,
           asset.kind == "video" || asset.kind == "audio",
           let url = clipURL(asset) {
            finishClip(asset, url)
            return
        }
        let atStart = task?.stageAtStart
        guard state == "finished", let asset,
              let img = stageImage(asset) else {
            if let atStart, state != "finished" {
                // A stopped or failed edit: the stage as it was at Start,
                // the original the picture to edit again; the caption
                // says what happened.
                generationBase = nil
                stageBaseURL = atStart.baseURL
                stageBaseOriginal = atStart.baseOriginal
                stageBeforeBase = atStart.beforeBase
                stageOriginal = atStart.original
                stageAssetId = atStart.assetId
                currentSlot = atStart.currentSlot
                currentAside = atStart.currentAside
                withAnimation(Self.motion) {
                    stage = atStart.stage
                    stageVisible = atStart.visible
                }
                flash(Self.endLabel(state), level: state == "cancelled"
                      ? .info : state == "finished" ? .warning : .error)
                return
            }
            // Its file is missing (a project copied without it, an
            // original's drive not connected): said as that, not as a
            // result that could not be shown.
            if state == "finished", let asset, let missing = asset.missing {
                if stageVisible {
                    stage.aLabel = String(localized: "File missing")
                }
                flash(String(localized: "The file of “\(asset.name)” is missing: \(missing)"),
                      level: .warning)
                return
            }
            if stageVisible {
                // Keep the last frame; say what happened.
                stage.aLabel = Self.endLabel(state)
            }
            if state == "finished" { reportUnshown() }
            return
        }
        let base = task?.base
        stageBaseURL = nil
        stageBaseOriginal = nil
        stageBeforeBase = nil
        parkedB = nil
        // The size the stage shows: a stack's canvas (drawn below), else
        // the picture's. B's place is in its pixels -- not the first
        // image's: a composition's is its stand-in, its bottom picture,
        // and an edit landing on a square canvas had B laid from the
        // corner at the result's size, off to the top right (2026-10-23).
        let shown: (Int, Int) = {
            guard !(asset.layers ?? []).isEmpty || asset.canvas != nil
            else { return (img.width, img.height) }
            if let c = asset.canvas, c.resized { return (c.w, c.h) }
            let o = ownFrame(of: asset)
            return o.width > 0 && o.height > 0 ? (o.width, o.height)
                                               : (img.width, img.height)
        }()
        let edited = base.flatMap { b in
            b.fitted ? editB(b, result: result ?? asset, shown: asset,
                             layer: layer,
                             canvas: CGSize(width: shown.0,
                                            height: shown.1))
                     : nil
        }
        withAnimation(Self.motion) {
            // B: what an edit was made from, lined up with the result --
            // else, set aside, a picture given to a model that does not
            // edit, or the previous result.
            if let edited {
                stage.b = edited.image
                stage.bFit = edited.fit
                stage.bLabel = edited.label
            } else if let base {
                stage.b = base.image
                stage.bLabel = base.label
            } else if let last = lastStageResult {
                stage.b = last.image
                stage.bLabel = last.label
            } else {
                stage.b = nil
                stage.bLabel = ""
            }
            stage.a = img
            stage.video = nil
            stage.clip = nil
            // A finished single image needs no caption; a comparison does.
            stage.aLabel = stage.b == nil ? "" : String(localized: "New")
            stageVisible = true
            // Compared only after an edit: else B is set aside, and the
            // compare is off.
            if edited == nil {
                parkB()
            }
        }
        // Its look, as recorded (a new take has none): shown, and what the
        // panels change from -- never reset to nothing and written back.
        stageOriginal = img
        // Another still: from its first page.
        if stageAssetId != asset.id { stagePage = 0 }
        stagePage = min(stagePage, asset.pageCount - 1)
        stageAssetId = asset.id
        currentSlot = .a
        currentAside = nil
        adjustTask?.cancel()
        adjustments = asset.adjustments(layer: "")
        crop = asset.crop(layer: "")
        if !adjustments.isIdentity && (asset.layers ?? []).isEmpty
            && asset.canvas == nil {
            redrawAdjusted()
        }
        // A picture with a stack (or on a canvas of its own) shows it,
        // layer 0 selected (or the bottom one, when layer 0 was removed).
        if !(asset.layers ?? []).isEmpty || asset.canvas != nil {
            let l0 = asset.layerStack.contains { $0.id.isEmpty }
                ? "" : asset.layerStack.first?.id ?? ""
            selectedLayer = l0
            adjustments = asset.adjustments(layer: l0)
            crop = asset.crop(layer: l0)
            // Pages: its tracks, at the page shown.
            if asset.isPaged { loadClipTracks(asset, layer: l0) }
            recomposite()
        }
        if stage.mode == .a, let b = stage.b, stage.bFit != .identity
            || (b.width == shown.0 && b.height == shown.1) {
            // Lined up: the new take lands in a wipe against the last, or
            // against what it was edited from.
            setStageMode(.wipe)
        }
        lastStageResult = (img, String(localized: "Previous"))
    }

    /// An edit's B: its base AS THE MODEL GOT IT -- the history's base as
    /// sent (adjusted, cropped, developed), else the picture at Start --
    /// fitted as the engine fitted it for the VAE (filled and
    /// centre-cropped to the result's size: vpipe's image-resample
    /// "crop"), then placed where the result lies on the stage's canvas:
    /// centred at its own size, as a new take or a layer without a crop
    /// lies. Nil where that place is not known (a layer placed by its
    /// crop) or the result's size is not.
    func editB(_ base: (image: CGImage, label: String, fitted: Bool),
                       result: AssetDTO, shown: AssetDTO, layer: String?,
                       canvas: CGSize)
        -> (image: CGImage, fit: CanvasFit, label: String)? {
        if let layer, !shown.crop(layer: layer).isIdentity { return nil }
        let size: CGSize? = {
            if let f = result.info?.frame, f.w > 0, f.h > 0 {
                return CGSize(width: f.w, height: f.h)
            }
            // The result is what the stage shows.
            return layer == nil ? canvas : nil
        }()
        guard let size else { return nil }
        let sent = baseEntry(of: result).flatMap { Self.loadImage($0.url) }
            ?? base.image
        var (image, fit) = CanvasFit.centreCrop(sent, onto: size)
        fit.origin.x += (canvas.width - size.width) / 2
        fit.origin.y += (canvas.height - size.height) / 2
        return (image, fit, base.label)
    }

    /// A finished clip takes the stage from its preview: the player, its
    /// sound on. There is nothing to compare it with or adjust; its
    /// poster frame (for the layout and a drag) is the preview's until
    /// the clip's own first frame is read.
    func finishClip(_ asset: AssetDTO, _ url: URL) {
        unwatchTask()
        forgetVideoCommand()
        generationBase = nil
        stageBaseURL = nil
        stageBaseOriginal = nil
        stageBeforeBase = nil
        withAnimation(Self.motion) {
            stage.video = url
            stage.clip = nil
            stage.b = nil
            stage.bLabel = ""
            stage.mode = .a
            stage.aLabel = ""
            stageVisible = true
        }
        stageOriginal = nil
        stageAssetId = asset.id
        currentSlot = .a
        currentAside = nil
        adjustTask?.cancel()
        adjustments = ImageAdjustments()
        crop = CropSpec()
        videoFrame = 0
        // Its look: the tracks it carries, or one key at its first frame.
        if !asset.layerStack.contains(where: { $0.id == selectedLayer }) {
            selectedLayer = ""
            selectedLayers = []
        }
        loadClipTracks(asset, layer: activeLayer)
        // Its selected layer's marks and start.
        loadTrim(asset)
        dropStackPlan()
        refreshStackPlan()
        // The next picture does not compare with a clip.
        lastStageResult = nil
        parkedB = nil
        compareEngaged = false
        let sound = asset.kind == "audio"
        Task { [weak self] in
            // A sound's is its waveform.
            let made = sound
                ? await AudioWaveform.image(url, width: 1600, height: 400)
                : await Self.posterFrame(url)
            guard let poster = made else { return }
            // A stack's poster is its own first frame (stackPoster).
            guard let self, self.stage.video == url,
                  self.stackPlayback == nil else { return }
            self.stage.a = poster
        }
    }

    /// A clip's first frame, upright, as a still.
    nonisolated static func posterFrame(_ url: URL) async -> CGImage? {
        let gen = AVAssetImageGenerator(asset: AVURLAsset(url: url))
        gen.appliesPreferredTrackTransform = true
        return try? await gen.image(at: .zero).image
    }

    /// Dev and snapshot aid: `asset` on the stage, as if it had just been
    /// made (a clip in the player, a picture on the canvas).
    /// A generated clip -- or song -- on the stage as it was made (Show on
    /// Stage, in the asset list): the compare takes pictures only.
    func showMadeOnStage(_ a: AssetDTO) {
        guard a.kind == "video" || a.kind == "audio", let url = a.url else {
            return
        }
        guard !refusedForColorTarget() else { return }

        finishClip(a, url)
        // Previewed: it plays.
        askAutoplay(a.id)
    }

    /// A generated clip landing on the stage, `id` what shows it: played
    /// as Settings › General › Generations say -- where the editor is in
    /// sight. One that lands while the Log or the Atlas is up waits for
    /// the person, still, as anything else put on the stage does.
    func askLandedAutoplay(_ id: String?) {
        askAutoplay(autoplaysNewClips && screen == .editor ? id : nil)
    }

    func putOnStage(_ asset: AssetDTO) {
        landedClip = nil
        // Put there, not landed or previewed: still (DESIGN §10a).
        askAutoplay(nil)
        // Picked: the stage leaves the task it watched, which runs on --
        // and stays with this as the queue goes on.
        followsQueue = false
        unwatchTask()
        // A 3-D composition, a mesh or a cloud: the viewport.
        if isSceneAsset(asset) {
            putSceneOnStage(asset)
            return
        }
        scene3D.close()
        if asset.kind == "video" || asset.kind == "audio",
           let url = clipURL(asset) {
            finishClip(asset, url)
        } else {
            finishStage(state: "finished", asset: asset)
        }
    }

    /// What the player plays a clip or a sound as: its file -- a
    /// composition's stand-in -- or, a timeline with none, a name of its
    /// own (its frames and its sound come from its plan).
    func clipURL(_ a: AssetDTO) -> URL? {
        if let u = a.url { return u }
        guard a.isTimeline else { return nil }
        return URL(string: "valtz-composition:\(a.id)")
    }

    /// A picture-like asset as the stage first shows it: its file (a
    /// composition's stand-in) -- or, a composition with none, a clear
    /// frame of its size, which the core then draws over.
    func stageImage(_ a: AssetDTO) -> CGImage? {
        if let u = a.url, let img = Self.loadImage(u) { return img }
        guard a.isComposition || a.isMarkupAsset else { return nil }
        let size = a.isComposition ? ownFrame(of: a)
            : (width: a.markup?.w ?? 0, height: a.markup?.h ?? 0)
        let w = size.width, h = size.height
        guard w > 0, h > 0, let ctx = CGContext(
            data: nil, width: w, height: h, bitsPerComponent: 8,
            bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
        else { return nil }
        return ctx.makeImage()
    }

    /// What the stage shows when it is not the project's composition,
    /// named over its top left ("Viewing <name>"); nil while it shows the
    /// project, nothing, or a generation in flight.
    var stageViewingName: String? {
        guard stageVisible, !isGenerating else { return nil }
        if adjustsBase, let url = stageBaseURL {
            return asset(forFile: url)?.name ?? url.lastPathComponent
        }
        guard let id = stageAssetId, !isProjectView(id),
              let a = asset(id: id) else {
            return nil
        }
        return a.name
    }

    /// Dev and snapshot aid: a key of a clip's track at `frame`, with
    /// values by the core's names (adjustment keys; "offset_x",
    /// "offset_y", "scale_x", "scale_y" -- or "scale", both -- for the
    /// placement; "rotate" for the turn).
    func setKey(_ track: KeyTrack, at frame: Int, _ kv: [String: Double]) {
        switch track {
        case .adjust:
            var v = clipAdjustKeys.value(at: frame) ?? ImageAdjustments()
            for k in ImageAdjustments.Key.allCases {
                if let x = kv[k.rawValue] { v[k] = x }
            }
            clipAdjustKeys.set(v, at: frame)
        case .place:
            var c = clipCropKeys.place.value(at: frame) ?? CropSpec()
            if c.contentWidth == 0, let a = stage.a {
                c.contentWidth = a.width
                c.contentHeight = a.height
            }
            for (k, x) in kv {
                switch k {
                case "scale":
                    c.scaleX = x
                    c.scaleY = x
                case "scale_x": c.scaleX = x
                case "scale_y": c.scaleY = x
                case "offset_x": c.offsetX = x
                case "offset_y": c.offsetY = x
                default: break
                }
            }
            clipCropKeys.place.set(c, at: frame)
        case .turn:
            clipCropKeys.turn.set(Turn(degrees: kv["rotate"] ?? 0), at: frame)
        case .clip:
            var e = clipCropKeys.edge.value(at: frame) ?? EdgeClip()
            for (i, edge) in CropEdge.allCases.enumerated() {
                if let x = kv[edge.key] { e.edges[i] = x }
            }
            clipCropKeys.edge.set(e, at: frame)
        case .sound:
            // "volume", "pitch", "eq_0" ... by the core's names.
            var v = layerSound.value(at: frame) ?? LayerSound()
            var p = v.json
            for (k, x) in kv { p[k] = x }
            v = LayerSound(p)
            var k = layerSound.isEmpty ? Keyframes(start: LayerSound())
                                       : layerSound
            k.set(v, at: frame)
            layerSound = k
            return
        }
        clipTracksChanged()
    }

    /// Dev and snapshot aid: crop values by the core's names
    /// ("scale", "rotate", "offset_x", "pad_a", ...).
    func setCropValues(_ kv: [String: Double]) {
        changeCrop { c in
            for (k, v) in kv {
                switch k {
                case "scale":
                    c.scaleX = v
                    c.scaleY = v
                case "scale_x": c.scaleX = v
                case "scale_y": c.scaleY = v
                case "rotate": c.rotate = v
                case "offset_x": c.offsetX = v
                case "offset_y": c.offsetY = v
                case "pad_r": c.pad[0] = v
                case "pad_g": c.pad[1] = v
                case "pad_b": c.pad[2] = v
                case "pad_a": c.pad[3] = v
                default:
                    if let e = CropEdge.allCases.first(where: { $0.key == k }) {
                        c.clip[e.rawValue] = v
                    }
                }
            }
        }
        // A clip's turn, clip and background are its own, not the
        // placement's.
        guard keyedStage else { return }
        if let r = kv["rotate"] { setCropRotate(r) }
        for e in CropEdge.allCases {
            if let v = kv[e.key] { setCropClip(e, v) }
        }
        let pads = ["pad_r", "pad_g", "pad_b", "pad_a"]
        if pads.contains(where: { kv[$0] != nil }) {
            var rgba = clipCropKeys.pad
            for (i, k) in pads.enumerated() {
                if let v = kv[k] { rgba[i] = v }
            }
            clipCropKeys.pad = rgba
            clipTracksChanged()
        }
    }

    /// The caption for a job that ended without a result to show. A job
    /// that FINISHED made its image -- it is in the project -- even when
    /// it cannot be shown; that is not a failure.
    static func endLabel(_ state: String) -> String {
        switch state {
        case "cancelled": String(localized: "Cancelled")
        case "finished": String(localized: "Made, but not shown")
        default: String(localized: "Failed")
        }
    }

    func reportUnshown() {
        let why = log.last { $0.level == "error" }?.text
            ?? String(localized: "its asset was not found")
        flash(String(localized: "The image was made and is in the project, but could not be shown: \(why)"), level: .error)
    }

    // MARK: - Messages

    /// A short-lived NOTICE over the composer -- an error's and a
    /// warning's tinted, and longer: the eye has to find them first.
    func flash(_ text: String, level: Notice.Level = .info) {
        // A change refused for the file being locked: the alert says it.
        if level == .error, let t = lockRefusedText, t == text { return }
        bannerTask?.cancel()
        withAnimation(Self.motion) { notice = Notice(text: text, level: level) }
        let seconds: Double = switch level {
        case .info: 6
        case .warning: 8
        case .error: 10
        }
        bannerTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(seconds))
            guard !Task.isCancelled else { return }
            withAnimation(AppModel.motion) {
                self?.notice = self?.restingNotice
            }
        }
    }

    /// The notice clicked away before its time: back to the one that
    /// stays, where there is one.
    func dismissNotice() {
        bannerTask?.cancel()
        withAnimation(Self.motion) { notice = restingNotice }
    }

    /// "1 of 2 files could not be imported: clip.mkv (unsupported
    /// media), …" -- the files by name, each its reason, three at most.
    static func importFailureText(_ msg: String,
                                  _ payload: [String: Any]) -> String {
        let failed = payload["failed"] as? [[String: Any]] ?? []
        guard !failed.isEmpty else { return msg }
        let named = failed.prefix(3).map { f -> String in
            let name = URL(fileURLWithPath: f["file"] as? String ?? "")
                .lastPathComponent
            let why = (f["message"] as? String ?? "")
                .replacingOccurrences(of: ": " + name, with: "")
            return why.isEmpty ? name : "\(name) (\(why))"
        }
        let more = failed.count > 3 ? ", …" : ""
        let head = msg.hasSuffix(".") ? String(msg.dropLast()) : msg
        return "\(head): " + named.joined(separator: ", ") + more
    }

    func note(_ level: String, _ text: String) {
        log.append(LogLine(level: level, text: text))
        if log.count > 200 { log.removeFirst(log.count - 200) }
    }
}
