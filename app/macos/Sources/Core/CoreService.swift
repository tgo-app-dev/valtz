import AppKit
import CoreGraphics
import Foundation
import ValtzBridge

/// One event from the controller: its JSON payload, plus a live preview
/// frame when the event carries one -- or, for a video, the preview CLIP:
/// every frame, played at the payload's "fps" (`image` is then its last).
struct CoreEvent: @unchecked Sendable {
    let kind: String
    let job: String?
    let payload: [String: Any]
    let image: CGImage?
    var clip: [CGImage] = []
}

/// A request's immediate answer: `{"ok": true, ...}` or an error.
/// What a generation was made from, as an export writes it (the core's
/// media::MadeFrom): its prompt as the model read it, its seed.
struct MadeFrom: Equatable, Sendable {
    let prompt: String
    let seed: Int64?
}

struct CoreReply: @unchecked Sendable {
    let ok: Bool
    let payload: [String: Any]

    /// The reply's message in the user's language (L10n.coreMessage).
    var message: String { L10n.coreMessage(payload) }
    var job: String? { payload["job"] as? String }
    subscript(key: String) -> Any? { payload[key] }
}

/// The C++ controller as the app sees it. One per process.
///
/// Commands go in as method calls that return promptly; everything that
/// happens afterwards arrives as a `CoreEvent` on the pump started by
/// `startEvents`. The underlying object is an immortal C++ reference whose
/// methods are all thread-safe.
final class CoreService: @unchecked Sendable {
    private let core: valtz.bridge.Core
    private var pump: Thread?

    /// `configJSON` defaults to the UI language (L10n.uiLanguage), which
    /// the core passes on to the engine.
    init?(configJSON: String = CoreService.defaultConfig) {
        guard let c = valtz.bridge.Core.create(std.string(configJSON)) else {
            return nil
        }
        core = c
        // The color mixer's kernel, as the core defines it: compiled once,
        // for every chain drawn here.
        ColorMixKernel.install(colorMix())
        ColorGradeKernel.install(colorGrade())
    }

    static var defaultConfig: String {
        var cfg: [String: Any] = ["language": L10n.uiLanguage,
                                  "fleet": true]
        // Valtz as a server (Settings › Valtz Server), as its settings say
        // -- never in a scripted run, which leaves the person's port alone.
        // (VALTZ_SNAPSHOT_SERVE=1: one that listens -- a scratch HOME's
        // settings, its own port -- an MCP client's calls seen on screen.)
        let scripted = ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] != nil
        cfg["serve"] = !scripted
            || ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT_SERVE"] != nil
        // A scripted run keeps a fleet of its own, unless one is named:
        // the person's is left alone.
        let env = ProcessInfo.processInfo.environment
        if env["VALTZ_SNAPSHOT"] != nil, env["VALTZ_FLEET_CONFIG"] == nil {
            cfg["fleet_config"] = FileManager.default.temporaryDirectory
                .appendingPathComponent("valtz-snapshot-fleet.json").path
        }
        guard let d = try? JSONSerialization.data(withJSONObject: cfg),
              let s = String(data: d, encoding: .utf8) else { return "{}" }
        return s
    }

    static var createError: String {
        String(valtz.bridge.Core.create_error())
    }

    // MARK: - Queries (JSON documents)

    var version: String { String(core.version()) }
    var engine: String { String(core.engine()) }
    var defaultProjectPath: String { String(core.default_project_path()) }

    func hardwareJSON() -> Data { Data(String(core.hardware_json()).utf8) }
    /// Settings › Capabilities: families, features, resources.
    func capabilityTreeJSON() -> Data {
        Data(String(core.capability_tree_json()).utf8)
    }
    /// Settings › Storage. Walks folders: off the main thread.
    func storageReportJSON() -> Data {
        Data(String(core.storage_report_json()).utf8)
    }
    /// A model used from a file or folder anywhere, or no longer. Its
    /// files are checked first: the reply's "check", refused or not.
    func linkModel(_ id: String, path: String) -> CoreReply {
        send(core.link_model, ["model": id, "path": path])
    }
    /// A model's files checked as a link's are: where it is installed.
    func checkModel(_ id: String) -> CoreReply {
        send(core.check_model, ["model": id])
    }
    /// How fast its files come off where it is, past the memory cache
    /// (Settings › Capabilities' Test Read Speed): reads for up to
    /// `seconds` -- call it off the main thread.
    func measureReadSpeed(_ id: String, seconds: Double = 10) -> CoreReply {
        send(core.measure_read_speed, ["model": id, "seconds": seconds])
    }
    /// Its download replaced by a copy quantized to `bits` (8, 4) -- or,
    /// `keepOriginal`, the copy in use beside it, to be tried first.
    func compressModel(_ id: String, bits: Int,
                       keepOriginal: Bool = false) -> CoreReply {
        send(core.compress_model, ["model": id, "bits": bits,
                                   "keep_original": keepOriginal])
    }
    // LoRA TRAINING (core Controller::train_lora).
    func trainerInfo() -> CoreReply { send(core.trainer_info, [:]) }
    func trainLoRA(_ request: [String: Any]) -> CoreReply {
        send(core.train_lora, request)
    }
    func trainedLoRAs() -> CoreReply { send(core.trained_loras, [:]) }
    func removeTrained(_ name: String) -> CoreReply {
        send(core.remove_trained, ["name": name])
    }
    func finishTrained(_ name: String) -> CoreReply {
        send(core.finish_trained, ["name": name])
    }
    func trainCommand(_ job: String, _ name: String,
                      _ args: [String: Any] = [:]) -> CoreReply {
        send(core.train_command, ["job": job, "name": name, "args": args])
    }
    /// A training sample captioned by the agent's model (blocking).
    func captionTrainingSample(_ path: String, trigger: String,
                               meaning: String) -> CoreReply {
        send(core.caption_training_sample,
             ["path": path, "trigger": trigger, "meaning": meaning])
    }
    /// A copy and its original both kept: which one runs.
    func useCompressed(_ id: String, _ compressed: Bool) -> CoreReply {
        send(core.use_compressed, ["model": id, "compressed": compressed])
    }
    /// ...and one kept, the other deleted ("freed").
    func keepCompressed(_ id: String, _ compressed: Bool) -> CoreReply {
        send(core.keep_compressed, ["model": id, "compressed": compressed])
    }
    /// `parts`: its parts' links alone (Draw Things checkpoints).
    func unlinkModel(_ id: String, parts: Bool = false) -> CoreReply {
        send(core.unlink_model, ["model": id, "parts": parts])
    }
    /// Settings › Agentic Helper: the helpers, the one chosen and the one
    /// in use; choosing one ("" Auto) is kept for later runs.
    // MARK: - The fleet (DESIGN §11)

    func fleetStatusJSON() -> Data { Data(String(core.fleet_status()).utf8) }

    func fleetConfigure(_ request: [String: Any]) -> CoreReply {
        send(core.fleet_configure, request)
    }

    func fleetBrowse(_ on: Bool) {
        _ = send(core.fleet_browse, ["on": on])
    }

    func fleetAnswer(job: String, accept: Bool) {
        _ = send(core.fleet_answer, ["job": job, "accept": accept])
    }

    func assistantsJSON() -> Data {
        Data(String(core.assistants_json()).utf8)
    }
    // ---- the agent (DESIGN §9b)
    func agentStart(_ request: [String: Any]) -> CoreReply {
        send(core.agent_start, request)
    }
    /// A program drawn (DESIGN §4t): {"project", "program"?, "code"?,
    /// "drawing"?, "width", "height", "seconds", "seed"?, "assets"?} ->
    /// {"job", "program", "asset"}.
    func renderProcedural(_ request: [String: Any]) -> CoreReply {
        send(core.render_procedural, request)
    }
    /// The person's next words, and the assets attached to them -- a
    /// procedural session's card as it is now with them.
    func agentSay(_ agent: String, _ text: String,
                  stage: [String: Any] = [:],
                  row: [String] = [],
                  render: [String: Any]? = nil,
                  skillFiles: [String] = []) -> CoreReply {
        var req: [String: Any] = ["agent": agent, "text": text,
                                  "stage": stage, "row": row]
        if let render { req["render"] = render }
        if !skillFiles.isEmpty { req["skill_files"] = skillFiles }
        return send(core.agent_say, req)
    }
    /// A file or folder as a skill: {"name", "description", "files"}, or
    /// why it is none.
    func agentSkillInfo(_ path: String) -> CoreReply {
        send(core.agent_skill_info, ["path": path])
    }
    func agentReview(_ agent: String, step: Int, decision: String,
                     note: String = "") -> CoreReply {
        send(core.agent_review, ["agent": agent, "step": step,
                                 "decision": decision, "note": note])
    }
    /// pause | resume | stop | review | auto
    func agentControl(_ agent: String, _ action: String) -> CoreReply {
        send(core.agent_control, ["agent": agent, "action": action])
    }
    func agentState(_ agent: String) -> CoreReply {
        send(core.agent_state, ["agent": agent])
    }
    /// The project's sessions of this run, newest first.
    func agents(project: String) -> CoreReply {
        send(core.agents, ["project": project])
    }
    func agentSettingsJSON() -> Data {
        Data(String(core.agent_settings()).utf8)
    }

    // MARK: Valtz as a server (DESIGN §9e)

    /// {"settings", "state"}: Settings › Valtz Server.
    func serverJSON() -> Data {
        Data(String(core.serve_settings()).utf8)
    }
    /// Any of the settings' keys but "token"; the reply carries the
    /// settings and the state, an error too where it could not listen.
    func setServer(_ changes: [String: Any]) -> CoreReply {
        send(core.set_serve_settings, changes)
    }
    func serverStateJSON() -> Data {
        Data(String(core.serve_state()).utf8)
    }
    func newServerToken() -> CoreReply {
        reply(core.serve_new_token())
    }
    /// The project of the window in front: what an MCP client works on.
    func serveFrontProject(_ project: String) {
        _ = send(core.serve_front_project, ["project": project])
    }
    func setAgentSettings(_ settings: [String: Any]) -> CoreReply {
        send(core.set_agent_settings, settings)
    }
    func setAgentKey(_ provider: String, _ key: String) -> CoreReply {
        send(core.set_agent_key, ["provider": provider, "key": key])
    }

    func chooseAssistant(_ id: String) -> CoreReply {
        send(core.choose_assistant, ["model": id])
    }
    /// The micro agent's settings (DESIGN §9c): any of "model" ("" Auto,
    /// "off", an id), "names", "refine", "enhance".
    func setMicro(_ changes: [String: Any]) -> CoreReply {
        send(core.choose_assistant, ["micro": changes])
    }
    /// Plan writing's parts (DESIGN §4ab): any of "people", "summary",
    /// "transcript", "tempo", "subtitles", "text".
    func setPlanWriting(_ changes: [String: Any]) -> CoreReply {
        send(core.choose_assistant, ["plan_writing": changes])
    }
    func setAssistantKeepLoaded(_ seconds: Double) -> CoreReply {
        send(core.choose_assistant, ["keep_loaded": seconds])
    }
    /// The helper's context at most, tokens; 0: Auto.
    func setAssistantContext(_ tokens: Int) -> CoreReply {
        send(core.choose_assistant, ["context": tokens])
    }
    func setAssistantDrafter(_ kind: String, bits: Int) -> CoreReply {
        send(core.choose_assistant, ["drafter": kind, "drafter_bits": bits])
    }
    /// A helper's thinking: "off", "on", "low", "medium" or "high".
    func setHelperThinking(_ model: String, level: String) -> CoreReply {
        send(core.choose_assistant,
             ["thinking": level, "thinking_model": model])
    }
    /// A video summary's seconds a frame; 0: Auto.
    func setVideoEvery(_ seconds: Double) -> CoreReply {
        send(core.choose_assistant, ["video_every": seconds])
    }
    /// A video summary's frame size: "standard", "high" or "highest".
    func setVideoSize(_ level: String) -> CoreReply {
        send(core.choose_assistant, ["video_size": level])
    }
    /// The Log view's rows after `seq` (any thread):
    /// {"rows", "next", "first"}.
    func logSinceJSON(_ seq: UInt64, max: Int = 4096) -> Data {
        Data(String(core.log_since(std.string(
            "{\"seq\":\(seq),\"max\":\(max)}"))).utf8)
    }
    func clearLog() { core.clear_log() }

    /// A line of the app's in the Log (the intro's steps): never a
    /// credential or a project's content.
    func noteLog(_ category: String, _ text: String) {
        guard let data = try? JSONSerialization.data(withJSONObject: [
            "category": category, "text": text]) else { return }
        core.note_log(std.string(String(decoding: data, as: UTF8.self)))
    }

    /// THE INTRO's SETUP (bridge onboarding_plan): what the uses chosen
    /// need downloaded, and where it goes.
    func onboardingPlan(_ uses: [String]) -> Data {
        let data = (try? JSONSerialization.data(withJSONObject: [
            "uses": uses])) ?? Data()
        return Data(String(core.onboarding_plan(
            std.string(String(decoding: data, as: UTF8.self)))).utf8)
    }

    /// The machine's live load (the status bar's; any thread).
    func machineStatusJSON() -> Data {
        Data(String(core.machine_status_json()).utf8)
    }
    /// What the engine holds in memory, by what holds it (bridge
    /// memory_held_json): the RAM popover's.
    func memoryHeldJSON() -> Data {
        Data(String(core.memory_held_json()).utf8)
    }
    /// Settings › General › Memory's wired limit (bridge
    /// wired_limit_json).
    func wiredLimitJSON() -> Data {
        Data(String(core.wired_limit_json()).utf8)
    }
    /// A wired limit set, in bytes -- 0 Automatic (bridge set_wired_limit).
    func setWiredLimit(_ bytes: Int64) -> CoreReply {
        reply(core.set_wired_limit(UInt64(Swift.max(0, bytes))))
    }
    /// Settings › General › Reproducibility (bridge
    /// reproducibility_json): its two switches, this Mac's locked share.
    func reproducibilityJSON() -> Data {
        Data(String(core.reproducibility_json()).utf8)
    }
    /// Either switch set ("skip_autotune", "lock_ane_split": Bool).
    func setReproducibility(_ changes: [String: Any]) -> CoreReply {
        send(core.set_reproducibility, changes)
    }

    /// Settings › General › Generations' names of generated assets
    /// (bridge asset_naming_json): by type or by summary, and who sums up.
    func assetNamingJSON() -> Data {
        Data(String(core.asset_naming_json()).utf8)
    }

    func setAssetNaming(_ changes: [String: Any]) -> CoreReply {
        send(core.set_asset_naming, changes)
    }
    /// Whether the GPU is held back: blocks for `windowMs`, so never on
    /// the main thread.
    func gpuThermalJSON(windowMs: Int) -> Data {
        Data(String(core.gpu_thermal_json(Int32(windowMs))).utf8)
    }
    func capabilitiesJSON() -> Data {
        Data(String(core.capabilities_json()).utf8)
    }
    func catalogJSON() -> Data { Data(String(core.catalog_json()).utf8) }
    /// {"image": {"generate": AutoChoice, "edit": ...}, "video": ...}
    func autoJSON() -> Data { Data(String(core.auto_json()).utf8) }

    func pathsJSON() -> Data { Data(String(core.paths_json()).utf8) }
    /// Where the projects, models and cache are kept (bridge
    /// locations_json).
    func locationsJSON() -> Data { Data(String(core.locations_json()).utf8) }
    /// One of them put elsewhere (bridge set_location): `how` move / keep
    /// / drop; a move's job, none when it is done already.
    func setLocation(_ what: String, path: String, how: String)
        -> CoreReply {
        send(core.set_location, ["what": what, "path": path, "how": how])
    }

    func rescanModels() { core.rescan_models() }

    /// A cached JPEG thumbnail (made on first request). Blocking on a
    /// cache miss -- call off the main thread.
    /// As it looks; `plain`: its own file alone.
    func thumbnail(project: String, asset: String, maxPixels: Int,
                   plain: Bool = false) -> URL? {
        let r = reply(core.thumbnail(std.string(project), std.string(asset),
                                     Int32(maxPixels), plain))
        guard r.ok, let path = r["path"] as? String else { return nil }
        return URL(fileURLWithPath: path)
    }

    // MARK: - Commands

    func createProject(path: String, name: String) -> CoreReply {
        reply(core.create_project(std.string(path), std.string(name)))
    }

    func openProject(path: String) -> CoreReply {
        reply(core.open_project(std.string(path)))
    }

    func closeProject(_ id: String) -> CoreReply {
        reply(core.close_project(std.string(id)))
    }

    /// Closed with its unsaved changes thrown away (its working copy
    /// goes).
    func discardProject(_ id: String) -> CoreReply {
        reply(core.discard_project(std.string(id)))
    }

    /// An untitled project -- the anonymous session: a working copy at
    /// `dir`, no package until Save As (DESIGN §5b).
    func createUntitled(dir: String, name: String) -> CoreReply {
        reply(core.create_untitled(std.string(dir), std.string(name)))
    }

    func saveProject(_ id: String) -> CoreReply {
        reply(core.save_project(std.string(id)))
    }

    /// How the project was last looked at (its window's size), saved with
    /// it: {"view": {"window": {"width", "height"}}}.
    func viewState(_ id: String) -> CoreReply {
        reply(core.view_state(std.string(id)))
    }

    func setViewState(_ id: String, _ view: [String: Any]) -> CoreReply {
        send(core.set_view_state, ["project": id, "view": view])
    }

    func saveProjectAs(_ id: String, path: String) -> CoreReply {
        reply(core.save_project_as(std.string(id), std.string(path)))
    }

    func revertProject(_ id: String) -> CoreReply {
        reply(core.revert_project(std.string(id)))
    }

    func undo(project: String) -> CoreReply {
        reply(core.undo(std.string(project)))
    }

    func redo(project: String) -> CoreReply {
        reply(core.redo(std.string(project)))
    }

    /// {"state": {"dirty", "untitled", "package", "name", "busy", "undo",
    /// "redo"}}.
    func projectState(_ id: String) -> CoreReply {
        reply(core.project_state(std.string(id)))
    }

    /// Keep everything of the project inside its package (anonymous
    /// sessions).
    func setEphemeral(project: String, _ on: Bool) -> CoreReply {
        reply(core.set_project_ephemeral(std.string(project), on))
    }

    /// What the project has written now: the revision of an asset list
    /// read since nothing was (bridge assets_revision).
    func assetsRevision(project: String) -> String? {
        reply(core.assets_revision(std.string(project)))["revision"]
            as? String
    }

    /// The project's assets and folders, decoded straight from the core's
    /// reply: a list of 16 000 went through Foundation's objects and back
    /// -- three passes over its 11 MB at every edit (2026-10-23). Not
    /// read: the reply, for its message.
    func assets(project: String) -> (list: AssetListDTO?, reply: CoreReply) {
        let data = Data(String(core.assets_json(std.string(project))).utf8)
        if let l = DTO.decode(AssetListDTO.self, data), l.ok {
            return (l, CoreReply(ok: true, payload: [:]))
        }
        let obj = (try? JSONSerialization.jsonObject(with: data)
            as? [String: Any]) ?? [:]
        return (nil, CoreReply(ok: obj["ok"] as? Bool ?? false,
                               payload: obj))
    }

    /// The ATLAS (bridge atlas_json): the project's graph as the core
    /// laid it out; else why not.
    func atlas(project: String) -> (graph: AtlasDTO?, message: String?) {
        let data = Data(String(core.atlas_json(std.string(project))).utf8)
        if let g = DTO.decode(AtlasDTO.self, data) { return (g, nil) }
        let obj = (try? JSONSerialization.jsonObject(with: data)
            as? [String: Any]) ?? [:]
        return (nil, obj["message"] as? String ?? obj["error"] as? String)
    }

    /// Canvas Size: the picture or clip on a `width` x `height` canvas,
    /// anchored (0, 0.5, 1 across and down).
    func setCanvas(project: String, asset: String, width: Int, height: Int,
                   anchorX: Double, anchorY: Double) -> CoreReply {
        send(core.set_canvas, ["project": project, "asset": asset,
                               "width": width, "height": height,
                               "anchor_x": anchorX, "anchor_y": anchorY])
    }

    /// A clip's stack, ready for the player: `live` is the layer being
    /// edited, its tracks as the panels hold them (keyframe JSON);
    /// `hidden` the markup objects being edited (drawn by the app).
    func stackPlan(project: String, asset: String,
                   live: (layer: String, adjust: Any, crop: Any)?,
                   liveSound: (layer: String, sound: Any)? = nil,
                   hidden: Set<String> = [])
        -> StackPlayback? {
        var req: [String: Any] = ["project": project, "asset": asset]
        var l: [String: Any] = [:]
        if let live {
            l = ["layer": live.layer, "adjust": live.adjust,
                 "crop": live.crop]
        }
        // A layer's sound as the Audio panel holds it: its volume played
        // live (its pitch and bands once written).
        if let liveSound, live == nil || live?.layer == liveSound.layer {
            l["layer"] = liveSound.layer
            l["sound"] = liveSound.sound
        }
        if !l.isEmpty { req["live"] = l }
        if !hidden.isEmpty { req["hidden"] = Array(hidden) }
        let r = send(core.stack_plan, req)
        let planValue = r["plan"] as? NSNumber
        guard r.ok, let plan = planValue?.uint64Value,
              let w = r["width"] as? Int, let h = r["height"] as? Int,
              let frames = r["frames"] as? Int,
              let num = r["rate_num"] as? Int,
              let den = r["rate_den"] as? Int else { return nil }
        let clips = (r["clips"] as? [String] ?? []).map {
            URL(fileURLWithPath: $0)
        }
        func numbers(_ v: Any?) -> [[Double]] {
            (v as? [[Any]] ?? []).map { row in
                row.compactMap { ($0 as? NSNumber)?.doubleValue }
            }
        }
        let segments = (r["segments"] as? [Any] ?? []).map(numbers)
        let audio: [StackAudio] = (r["audio"] as? [[String: Any]] ?? [])
            .compactMap { a in
                guard let f = a["file"] as? String else { return nil }
                return StackAudio(file: URL(fileURLWithPath: f),
                                  segments: numbers(a["segments"]),
                                  volume: numbers(a["volume"]))
            }
        let mix = (r["mix"] as? String).flatMap {
            $0.isEmpty ? nil : URL(fileURLWithPath: $0)
        }
        let spans: [StackSpan] = (r["layers"] as? [[String: Any]] ?? [])
            .map { l in
                func value(_ k: String) -> Double? {
                    (l[k] as? NSNumber)?.doubleValue
                }
                func finite(_ k: String) -> Double? {
                    value(k).flatMap { $0 < 0 ? nil : $0 }
                }
                let file = (l["file"] as? String) ?? ""
                return StackSpan(
                    id: l["id"] as? String ?? "",
                    start: value("start") ?? 0, length: finite("length"),
                    from: value("in") ?? 0, until: finite("out"),
                    timed: l["timed"] as? Bool ?? false,
                    video: l["video"] as? Bool ?? false,
                    audioOnly: l["audio_only"] as? Bool ?? false,
                    file: file.isEmpty ? nil : URL(fileURLWithPath: file),
                    beats: (l["beats"] as? [Any] ?? []).compactMap {
                        ($0 as? NSNumber)?.doubleValue
                    },
                    bookmarks: (l["bookmarks"] as? [[String: Any]] ?? [])
                        .compactMap { m in
                            guard let at = (m["at"] as? NSNumber)?
                                .doubleValue else { return nil }
                            return StackBookmark(
                                kind: m["kind"] as? String ?? "speech",
                                at: at,
                                end: (m["end"] as? NSNumber)?.doubleValue
                                    ?? at,
                                text: m["text"] as? String ?? "")
                        },
                    contentIn: value("content_in"),
                    contentOut: value("content_out"),
                    speed: finite("speed"))
            }
        return StackPlayback(plan: plan, width: w, height: h, frames: frames,
                             rate: FrameRate(num: num, den: den),
                             clips: clips, segments: segments, audio: audio,
                             mix: mix,
                             seconds: (r["seconds"] as? NSNumber)?
                                 .doubleValue ?? 0,
                             layers: spans).keyed()
    }

    func releaseStackPlan(_ plan: UInt64) {
        _ = send(core.release_stack_plan, ["plan": plan])
    }

    /// Frame `frame` of a stack drawn into `out` on the GPU, from the
    /// clips' frames (nil where a clip has none). Any thread.
    func renderStack(plan: UInt64, frame: Int, clips: [CVPixelBuffer?],
                     into out: CVPixelBuffer) -> Bool {
        let items: [AnyObject] = clips.map { pb -> AnyObject in
            if let pb { return pb }
            return kCFNull
        }
        return valtz.bridge.stack_render(core, plan, Int64(frame),
                                         items as CFArray, out)
    }

    /// Frame `frame` of a stack as a picture (a poster).
    func stackStill(plan: UInt64, frame: Int) -> CGImage? {
        valtz.bridge.stack_still(core, plan, Int64(frame))?
            .takeRetainedValue()
    }

    /// Back to its own frame, at its own place.
    func resetCanvas(project: String, asset: String) -> CoreReply {
        send(core.set_canvas, ["project": project, "asset": asset,
                               "reset": true])
    }

    /// A clip's timeline length, in its frames; 0 is its own.
    func setTimeline(project: String, asset: String, frames: Int)
        -> CoreReply {
        send(core.set_timeline, ["project": project, "asset": asset,
                                 "frames": frames])
    }

    /// A timeline's frame rate (num / den): its layers and keys kept
    /// where they play, in seconds.
    func setCompositionRate(project: String, asset: String, num: Int64,
                            den: Int64) -> CoreReply {
        send(core.set_timeline, ["project": project, "asset": asset,
                                 "rate_num": num, "rate_den": den])
    }

    /// The generation history, oldest first ("entries").
    func history(project: String) -> CoreReply {
        reply(core.history_json(std.string(project)))
    }

    /// A prompt as an asset (bridge capture_prompt): {"project",
    /// "prompt", "inline"?, "row"?, "prompt_asset"?} -> {"asset"}.
    func capturePrompt(_ req: [String: Any]) -> CoreReply {
        send(core.capture_prompt, req)
    }

    /// A new empty prompt (bridge new_prompt) -> {"asset"}.
    func newPrompt(project: String) -> CoreReply {
        send(core.new_prompt, ["project": project])
    }

    /// A prompt's copy, its words its own (bridge duplicate_prompt).
    func duplicatePrompt(project: String, asset: String) -> CoreReply {
        send(core.duplicate_prompt, ["project": project, "asset": asset])
    }

    /// A prompt's words changed in place -- refused once something was
    /// made from it (bridge set_prompt_text).
    func setPromptText(project: String, asset: String,
                       text: String) -> CoreReply {
        send(core.set_prompt_text,
             ["project": project, "asset": asset, "text": text])
    }

    /// The task queue (generations, upscales, exports), in the order they
    /// run.
    func tasks() -> CoreReply {
        reply(core.tasks_json())
    }

    func versions(project: String, asset: String) -> CoreReply {
        reply(core.versions_json(std.string(project), std.string(asset)))
    }

    func importFiles(project: String, paths: [String]) -> CoreReply {
        importFiles(["project": project, "paths": paths])
    }

    /// {"project", "paths", "placement"?: "auto" | "copy" | "link"}.
    func importFiles(_ request: [String: Any]) -> CoreReply {
        send(core.import_files, request)
    }

    func generateImage(_ request: [String: Any]) -> CoreReply {
        send(core.generate_image, request)
    }

    /// A clip with its soundtrack (MiniMax H3); see valtz-bridge.h.
    func generateVideo(_ request: [String: Any]) -> CoreReply {
        send(core.generate_video, request)
    }

    /// What a clip's references are called, as the model reads them --
    /// asset id to "<Picture 1>" -- for the prompt row's badges; empty
    /// when they cannot be read (too many, a kind it does not take).
    func videoReferenceTags(project: String, model: String,
                            references: [String],
                            continueFrom: String?,
                            latentsOnly: [String] = []) -> [String: String] {
        var req: [String: Any] = ["project": project, "model": model,
                                  "references": references,
                                  "latents_only": latentsOnly]
        if let c = continueFrom { req["continue"] = c }
        let r = send(core.video_reference_tags, req)
        return r["tags"] as? [String: String] ?? [:]
    }

    /// `model`'s prompt outline written for a row holding `row` ("image",
    /// "video", "audio", in order); "" without one.
    /// `first` / `last`: a clip's keyframes by their places in `row`
    /// (-1: as the model takes them, -2: none); `seconds` its length.
    func promptOutline(model: String, row: [String], first: Int = -1,
                       last: Int = -1, seconds: Double = 0) -> String {
        let r = send(core.prompt_outline, [
            "model": model, "row": row, "first": first, "last": last,
            "seconds": seconds,
        ])
        return r["text"] as? String ?? ""
    }

    /// A song (YuE2); see valtz-bridge.h.
    func generateAudio(_ request: [String: Any]) -> CoreReply {
        send(core.generate_audio, request)
    }

    /// An ASSET OPERATION (DESIGN §4j; core
    /// Controller::run_asset_operation): {"project", "operation", "asset",
    /// "layer"?, "model"?, "options"?} -> {"assets", "asset", "job"}.
    func runAssetOperation(_ request: [String: Any]) -> CoreReply {
        send(core.run_asset_operation, request)
    }

    /// Every asset operation as this Mac can run it (core
    /// Controller::asset_operations_json).
    func assetOperations() -> [AssetOperationDTO] {
        let r = reply(core.asset_operations())
        return DTO.decode([AssetOperationDTO].self, r["operations"]) ?? []
    }

    /// The prompt as a song's words, as generate_audio reads it: its
    /// style, and its lyrics under section headers (core
    /// assist::split_song) -- the style kept in its lines for a model
    /// that reads a description so (`caption`: MiniMax-Music3).
    func songText(_ text: String, caption: Bool = false) -> SongWords {
        let req: [String: Any] = ["text": text, "caption": caption]
        guard let d = try? JSONSerialization.data(withJSONObject: req),
              let s = String(data: d, encoding: .utf8) else { return .none }
        let r = reply(core.song_text(std.string(s)))
        return SongWords(style: r["style"] as? String ?? "",
                         lyrics: r["lyrics"] as? String ?? "",
                         sections: r["sections"] as? Int ?? 0,
                         lines: r["lines"] as? Int ?? 0)
    }

    /// Record `a` on the asset as its adjust modifier (an identity removes
    /// it): applied when a file is made from it, not to its bytes.
    @discardableResult
    func setAdjustments(project: String, asset: String,
                        _ a: ImageAdjustments) -> CoreReply {
        send(core.set_adjustments,
             ["project": project, "asset": asset, "adjust": a.json])
    }

    /// The Crop panel's values recorded on a picture (its "crop"
    /// modifier); the identity removes it.
    func setCrop(project: String, asset: String,
                 _ c: CropSpec) -> CoreReply {
        send(core.set_crop, ["project": project, "asset": asset,
                             "crop": c.json])
    }

    /// A layer's adjustments or crop: as above, for one layer of a
    /// picture's stack ("" is the bottom one).
    func setAdjustments(project: String, asset: String, layer: String,
                        _ a: ImageAdjustments) -> CoreReply {
        send(core.set_adjustments, ["project": project, "asset": asset,
                                    "layer": layer, "adjust": a.json])
    }

    func setCrop(project: String, asset: String, layer: String,
                 _ c: CropSpec) -> CoreReply {
        send(core.set_crop, ["project": project, "asset": asset,
                             "layer": layer, "crop": c.json])
    }

    /// A picture's layer stack (core project::Layer): "add" (`above`),
    /// The asset list (valtz-bridge.h asset_op): "create-folder",
    /// "rename-folder", "delete-folder", "move", "remove", "modify",
    /// "capture", "unfreeze".
    /// An Atlas GENERATE NODE changed (core generate_node_op): `action`
    /// add | link | unlink | order | set | start | duplicate | remove |
    /// get, with its `node`, `asset`, `target`, `assets`, `refs`,
    /// `settings`. The node comes back as "node".
    func generateNode(project: String, _ action: String,
                      _ extra: [String: Any] = [:]) -> CoreReply {
        var req = extra
        req["action"] = action
        return assetOp(project: project, "generate-node", req)
    }

    /// THE MULTI-SHOT PLANNER (core plan_op, DESIGN §4aa): `action`
    /// create | list | read | edit | build_prompt | enhance_prompt |
    /// generate | start | assemble, with its `plan`, `segment`, `ops`.
    func planOp(project: String, _ action: String,
                _ extra: [String: Any] = [:]) -> CoreReply {
        var req = extra
        req["action"] = action
        return assetOp(project: project, "plan", req)
    }

    func assetOp(project: String, _ op: String,
                 _ extra: [String: Any] = [:]) -> CoreReply {
        var req: [String: Any] = ["project": project, "op": op]
        req.merge(extra) { $1 }
        return send(core.asset_op, req)
    }

    /// "move" (`by`), "show", "hide", "rename" (`name`), "source"
    /// (`source`), "remove". An added layer's id comes back as "layer".
    func layerOp(project: String, asset: String, _ op: String,
                 layer: String = "", extra: [String: Any] = [:]) -> CoreReply {
        var req: [String: Any] = ["project": project, "asset": asset,
                                  "op": op, "layer": layer]
        req.merge(extra) { $1 }
        return send(core.layer_op, req)
    }

    /// The picture's stack flattened into a 16-bit PNG at `path` -- with
    /// one layer's values as the panels hold them (`look`), or that layer
    /// alone (`only`).
    /// `hidden`: markup objects the app is drawing itself, left out.
    func flatten(project: String, asset: String, to path: String,
                 look: (layer: String, adjust: ImageAdjustments,
                        crop: CropSpec)? = nil,
                 only: String? = nil,
                 hidden: Set<String> = [], page: Int = 0) -> CoreReply {
        var req: [String: Any] = ["project": project, "asset": asset,
                                  "path": path, "page": page]
        if let look {
            req["look"] = ["layer": look.layer, "adjust": look.adjust.json,
                           "crop": look.crop.json]
        }
        if let only { req["only"] = only }
        if !hidden.isEmpty { req["hidden"] = Array(hidden) }
        return send(core.flatten, req)
    }

    /// A file handed out -- a picture shared or dragged from the stage --
    /// named as written by this Valtz and vpipe (bridge stamp_file): as a
    /// picture of `asset`, with the one model it was made with, or none.
    /// A failure is no reason to withhold the file: the log says why.
    /// `promptAndSeed`: the asset's one generation's prompt and seed
    /// written beside it (an export's Prompt and Seed, on a file as it is).
    @discardableResult
    func stampFile(_ path: String, project: String? = nil,
                   asset: String? = nil,
                   promptAndSeed: Bool = false) -> CoreReply {
        var req: [String: Any] = ["path": path]
        if let project, let asset {
            req["project"] = project
            req["asset"] = asset
            if promptAndSeed { req["prompt_and_seed"] = true }
        }
        return send(core.stamp_file, req)
    }

    /// The words and the seed of the ONE generation an asset shows (bridge
    /// made_from) -- what an export's Prompt and Seed writes -- or nil: it
    /// shows none, or several.
    func madeFrom(project: String, asset: String) -> MadeFrom? {
        let r = send(core.made_from, ["project": project, "asset": asset])
        guard r.ok else { return nil }
        let prompt = r["prompt"] as? String
        let seed = (r["seed"] as? NSNumber)?.int64Value
        guard prompt != nil || seed != nil else { return nil }
        return MadeFrom(prompt: prompt ?? "", seed: seed)
    }

    /// The stack drawn for the screen, by the GPU into a surface a layer
    /// shows as it is (bridge flatten_surface): no PNG made and read back.
    /// nil on a failure (the log says why).
    func flattenSurface(project: String, asset: String,
                        look: (layer: String, adjust: ImageAdjustments,
                               crop: CropSpec)? = nil,
                        hidden: Set<String> = [],
                        page: Int = 0,
                        scale: Double = 1) -> IOSurface? {
        // `page`: a still's page (DESIGN §6a); `scale` < 1: drawn that
        // much smaller (the viewport's size while a slider moves).
        var req: [String: Any] = ["project": project, "asset": asset,
                                  "page": page]
        if scale < 1 { req["scale"] = scale }
        if let look {
            req["look"] = ["layer": look.layer, "adjust": look.adjust.json,
                           "crop": look.crop.json]
        }
        if !hidden.isEmpty { req["hidden"] = Array(hidden) }
        guard let data = try? JSONSerialization.data(withJSONObject: req),
              let json = String(data: data, encoding: .utf8) else {
            return nil
        }
        return valtz.bridge.flatten_surface(core, std.string(json))?
            .takeRetainedValue()
    }

    /// A clip's adjustment or crop track (its "adjust" / "crop"
    /// modifier; core media/keyframes.h); none removes it.
    func setKeys(project: String, asset: String, kind: String,
                 layer: String = "", _ track: [String: Any]) -> CoreReply {
        send(core.set_keys, ["project": project, "asset": asset,
                             "kind": kind, "layer": layer, "keys": track])
    }

    /// A composition layer's place in time: its marks in its source,
    /// where it starts, how long it runs (LayerTimeDTO.json).
    func setLayerTime(project: String, asset: String, layer: String,
                      _ t: [String: Int]) -> CoreReply {
        send(core.set_layer_time, ["project": project, "asset": asset,
                                   "layer": layer, "time": t])
    }

    /// The file an asset is drawn from: a composition's or a markup's
    /// rendering, made and kept in the cache as needed (a sound
    /// composition's mix). Blocking; off the main thread.
    func renderedPath(project: String, asset: String) -> URL? {
        let r = send(core.rendered_path, ["project": project, "asset": asset])
        return (r["path"] as? String).map { URL(fileURLWithPath: $0) }
    }

    /// Where `c` puts a picture of `width` x `height` on its canvas, as
    /// the core says (media/crop.h); nil if it cannot.
    func cropPlacement(_ c: CropSpec, width: Int,
                       height: Int) -> CropPlacement? {
        var spec = c
        if spec.contentWidth == 0 {
            spec.contentWidth = width
            spec.contentHeight = height
        }
        let req: [String: Any] = [
            "crop": spec.json.isEmpty ? Self.identity(spec) : spec.json,
            "width": width, "height": height,
        ]
        guard let d = try? JSONSerialization.data(withJSONObject: req),
              let s = String(data: d, encoding: .utf8) else { return nil }
        let r = reply(core.crop_placement(std.string(s)))
        guard r.ok, let canvas = r["canvas"] as? [Double], canvas.count == 2,
              let t = r["transform"] as? [Double], t.count == 6 else {
            return nil
        }
        let clip = (r["clip"] as? [Double]).flatMap { k in
            k.count == 4 ? CGRect(x: k[0], y: k[1], width: k[2], height: k[3])
                         : nil
        }
        return CropPlacement(
            canvas: CGSize(width: canvas[0], height: canvas[1]),
            transform: CGAffineTransform(a: t[0], b: t[1], c: t[2], d: t[3],
                                         tx: t[4], ty: t[5]),
            pad: spec.padColor, clip: clip)
    }

    /// An identity crop spelled out, so the core places the content on
    /// its own canvas (its JSON form is empty).
    private static func identity(_ c: CropSpec) -> [String: Double] {
        ["content_w": Double(c.contentWidth),
         "content_h": Double(c.contentHeight)]
    }

    /// The Core Image filters `a` is (core media/adjust.h): the preview is
    /// built from the same chain the engine lays on a base before the
    /// model sees it.
    /// Favor's options for `model` at `preference` with Custom's values
    /// laid on, settled by the core (models/tuning.h).
    func tuning(model: String, preference: String, edit: Bool,
                continues: Bool = false, controls: Bool = false,
                size: PixelSize? = nil, regenerate: Bool = true,
                overrides: [String: Any]) -> TuningInfo? {
        var req: [String: Any] = ["model": model, "preference": preference,
                                  "edit": edit, "continues": continues,
                                  "controls": controls,
                                  "tuning": overrides]
        // A clip's size: past the one its model was trained at, it is made
        // in two passes by its refiner -- unless one pass was asked.
        if let size {
            req["width"] = size.width
            req["height"] = size.height
            req["regenerate"] = regenerate
        }
        guard let d = try? JSONSerialization.data(withJSONObject: req),
              let s = String(data: d, encoding: .utf8) else { return nil }
        let r = reply(core.tuning(std.string(s)))
        guard r.ok, let values = r["values"] as? [String: Any],
              let opts = r["options"] as? [[String: Any]] else { return nil }
        let options = opts.map(TuningOption.init)
        return TuningInfo(family: r["family"] as? String ?? "",
                          tuning: Tuning(values, options), options: options,
                          setBy: r["set_by"] as? [String: String] ?? [:])
    }

    /// Settings › Upscaling: each upscaler and its options, and which one
    /// each kind runs.
    func upscaleSettings() -> (upscalers: [UpscalerSettings],
                               kinds: [UpscalerKind]) {
        let r = reply(core.upscale_settings())
        return ((r["upscalers"] as? [[String: Any]] ?? [])
                    .compactMap(UpscalerSettings.init),
                (r["kinds"] as? [[String: Any]] ?? [])
                    .compactMap(UpscalerKind.init))
    }

    /// The upscaler Render Upscaled runs for `kind` ("" Auto).
    func useUpscaler(kind: String, _ model: String) -> CoreReply {
        send(core.use_upscaler, ["kind": kind, "model": model])
    }

    /// `values` laid on what an upscaler keeps ("reset": on its defaults).
    func setUpscaleTuning(_ model: String, _ values: [String: Any],
                          reset: Bool = false) -> CoreReply {
        send(core.set_upscale_tuning,
             ["model": model, "values": values, "reset": reset])
    }

    /// Settings › Temporal Resampling: the frame interpolators and their
    /// options, and which one Render Interpolated runs.
    func interpolateSettings() -> (interpolators: [UpscalerSettings],
                                   pick: InterpolatorPick) {
        let r = reply(core.interpolate_settings())
        return ((r["interpolators"] as? [[String: Any]] ?? [])
                    .compactMap(UpscalerSettings.init),
                InterpolatorPick(r.payload))
    }

    /// The interpolator Render Interpolated runs ("" Auto).
    func useInterpolator(_ model: String) -> CoreReply {
        send(core.use_interpolator, ["model": model])
    }

    /// `values` laid on what an interpolator keeps ("reset": defaults).
    func setInterpolateTuning(_ model: String, _ values: [String: Any],
                              reset: Bool = false) -> CoreReply {
        send(core.set_interpolate_tuning,
             ["model": model, "values": values, "reset": reset])
    }

    /// What a dropped weight file or folder is: "lora", "dit", "vae", or
    /// "" (core models::checkpoint_kind).
    func checkpointKind(_ url: URL) -> String {
        let req: [String: Any] = ["path": url.path]
        guard let d = try? JSONSerialization.data(withJSONObject: req),
              let s = String(data: d, encoding: .utf8) else { return "" }
        let r = reply(core.checkpoint_kind(std.string(s)))
        return r["kind"] as? String ?? ""
    }

    /// The color mixer as the core defines it (media/adjust.h): its
    /// kernel's source, its step's name, its curves' samples, the hues
    /// named, how far a hue turns and a luminance goes.
    func colorMix() -> CoreReply { reply(core.color_mix()) }

    /// The color grade as the core defines it (media/adjust.h): its
    /// kernel's source, its step's name, how far the balance moves the
    /// midtones.
    func colorGrade() -> CoreReply { reply(core.color_grade()) }

    /// A colour's hue as the mixer reads it (sRGB as encoded, straight,
    /// 0...1), degrees, and its saturation: the target tool's colour
    /// pressed on -- nil for a grey.
    func colorMixHue(r: Double, g: Double,
                     b: Double) -> (hue: Double, saturation: Double)? {
        let p = reply(core.color_mix_hue(r, g, b))
        guard p.ok, p["grey"] as? Bool != true,
              let h = p["hue"] as? Double, let s = p["saturation"] as? Double
        else { return nil }
        return (h, s)
    }

    func adjustmentChain(_ a: ImageAdjustments) -> [ImageAdjustments.Step] {
        guard let d = try? JSONSerialization.data(withJSONObject: a.json),
              let s = String(data: d, encoding: .utf8) else { return [] }
        let r = reply(core.adjustment_chain(std.string(s)))
        guard r.ok, let chain = r["chain"] as? [[String: Any]] else {
            return []
        }
        return chain.compactMap { step in
            guard let name = step["filter"] as? String,
                  let params = step["params"] as? [String: Any] else {
                return nil
            }
            var p: [String: [Double]] = [:]
            for (k, v) in params {
                if let n = v as? Double {
                    p[k] = [n]
                } else if let a = v as? [Double] {
                    p[k] = a
                }
            }
            return ImageAdjustments.Step(filter: name, params: p)
        }
    }

    func enhancePrompt(_ request: [String: Any]) -> CoreReply {
        send(core.enhance_prompt, request)
    }

    func exportAsset(_ request: [String: Any]) -> CoreReply {
        send(core.export_asset, request)
    }

    func detectIntent(_ request: [String: Any]) -> CoreReply {
        send(core.detect_intent, request)
    }

    /// `token`: a gated model's Hugging Face access token, "" none --
    /// handed through for this download, kept nowhere. `source`: where
    /// from, a download source's name ("" the one chosen).
    /// `storage`: "slow" into the slow models folder, "" the models
    /// folder.
    func downloadModel(_ id: String, token: String = "",
                       source: String = "", storage: String = "")
        -> CoreReply {
        reply(core.download_model(std.string(id), std.string(token),
                                  std.string(source), std.string(storage)))
    }

    /// A model moved between the models folder and the slow one (bridge
    /// move_model): `to` "fast" | "slow"; the move's job.
    func moveModel(_ id: String, to: String) -> CoreReply {
        reply(core.move_model(std.string(id), std.string(to)))
    }

    /// The source every download comes from after (bridge
    /// set_download_source): Settings › Capabilities' Download From.
    func setDownloadSource(_ name: String) -> CoreReply {
        reply(core.set_download_source(std.string(name)))
    }

    /// The version a line of versions runs (bridge set_model_version):
    /// Settings › Capabilities' version pop-up; "" Automatic.
    func setModelVersion(_ line: String, _ version: String) -> CoreReply {
        reply(core.set_model_version(std.string(line), std.string(version)))
    }

    /// A model's download stopped (bridge stop_download): PAUSED, what
    /// came down kept for the next download to go on from; CANCELLED
    /// (`discard`), deleted -- as it stops, or at once when paused before.
    func stopDownload(_ id: String, discard: Bool) -> CoreReply {
        reply(core.stop_download(std.string(id), discard))
    }

    /// A quantized variant made from its source (bridge quantize_model).
    func quantizeModel(_ id: String) -> CoreReply {
        reply(core.quantize_model(std.string(id)))
    }

    /// The capture sources there now, and the microphone's permission.
    func captureSources() -> CoreReply {
        reply(core.capture_sources_json())
    }

    /// A recording started, polled, stopped or cancelled (bridge
    /// capture_op).
    func captureOp(_ req: [String: Any]) -> CoreReply {
        send(core.capture_op, req)
    }

    /// The camera (bridge camera_op): sources, start, state, snap, record,
    /// stop-recording, stop.
    func cameraOp(_ req: [String: Any]) -> CoreReply {
        send(core.camera_op, req)
    }

    /// The camera's newest frame, the surface it came into (bridge
    /// camera_frame); nil with the camera off.
    func cameraFrame() -> IOSurface? {
        valtz.bridge.camera_frame(core)?.takeRetainedValue()
    }

    func cancel(job: String) -> CoreReply {
        reply(core.cancel(std.string(job)))
    }

    func shutdown() {
        pump?.cancel()
        core.shutdown()
    }

    // MARK: - Events

    /// Start the event pump: a dedicated thread blocks on the controller's
    /// event stream and hands each event to `handler` (on that thread).
    func startEvents(_ handler: @escaping @Sendable (CoreEvent) -> Void) {
        let thread = Thread { [self] in
            while !Thread.current.isCancelled {
                let ev = core.next_event(250)
                if !ev.valid { continue }
                let json = String(ev.json)
                guard
                    let obj = try? JSONSerialization.jsonObject(
                        with: Data(json.utf8)) as? [String: Any]
                else { continue }
                var image: CGImage?
                var clip: [CGImage] = []
                if ev.image_token != 0 {
                    // CF_RETURNS_RETAINED on a C++ function still comes
                    // through as Unmanaged; take the +1 we were given.
                    if (obj["frames"] as? Int ?? 0) > 0 {
                        // A video's preview: the whole clip, converted
                        // here, off the main thread.
                        let arr = valtz.bridge.take_preview_clip(
                            core, ev.image_token)?.takeRetainedValue()
                        clip = (arr as? [CGImage]) ?? []
                        image = clip.last
                    } else {
                        image = valtz.bridge.take_preview(
                            core, ev.image_token)?.takeRetainedValue()
                    }
                }
                handler(CoreEvent(
                    kind: obj["kind"] as? String ?? "",
                    job: obj["job"] as? String,
                    payload: obj,
                    image: image,
                    clip: clip))
            }
        }
        thread.name = "valtz.events"
        thread.qualityOfService = QualityOfService.userInitiated
        pump = thread
        thread.start()
    }

    // MARK: - Plumbing

    private func send(
        _ fn: (std.string) -> std.string, _ request: [String: Any]
    ) -> CoreReply {
        guard
            let data = try? JSONSerialization.data(withJSONObject: request),
            let text = String(data: data, encoding: .utf8)
        else {
            return CoreReply(ok: false, payload: ["message": "bad request"])
        }
        return reply(fn(std.string(text)))
    }

    private func reply(_ s: std.string) -> CoreReply {
        let text = String(s)
        let obj = (try? JSONSerialization.jsonObject(
            with: Data(text.utf8)) as? [String: Any]) ?? [:]
        let r = CoreReply(ok: obj["ok"] as? Bool ?? false, payload: obj)
        // A change refused for its project's file being locked: the
        // window in front asks to unlock it (AppModel.projectLockedRefused).
        if !r.ok, obj["key"] as? String == "core.project_locked" {
            let words = r.message
            let ask: @MainActor () -> Void = {
                EditorWindows.shared.owner(of: NSApp.keyWindow
                                           ?? NSApp.mainWindow)?
                    .projectLockedRefused(words)
            }
            // At once on the main thread (where the person's changes are
            // asked): its caller's flash of the same words comes after,
            // and is not shown.
            if Thread.isMainThread {
                MainActor.assumeIsolated { ask() }
            } else {
                Task { @MainActor in ask() }
            }
        }
        return r
    }

    /// The project's FILE (its title bar's panel): {"op": "info" | "move"
    /// (path) | "tags" (tags) | "lock" (locked)} -> {"file": ...}.
    func projectFile(_ id: String, _ request: [String: Any]) -> CoreReply {
        send({ core.project_file(std.string(id), $0) }, request)
    }
}
