import SwiftUI

// WRITE PLAN FROM VIDEO (DESIGN §4ab): a multi-shot plan written from a
// clip -- its shots and their camera (Detect Shots), what is said and
// heard (Transcribe), what each shot shows (Summarize Video cut at the
// shots) -- each read by the core as a task of its own, then laid on a
// plan. From Gen's tools (the plan and the readings to the Scratch Tray)
// and Assets' menu (to the library); opened in the planner once made.

extension AppModel {
    /// Asked of `clip` (a clip, or a timeline with a picture).
    func writePlanFromVideo(_ clip: String, scratch: Bool) {
        guard let core, let projectId else { return }
        var req: [String: Any] = ["asset": clip]
        if scratch { req["scratch"] = true }
        let r = core.assetOp(project: projectId, "plan-from-video", req)
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        if let run = r["run"] as? String { videoPlanRuns.insert(run) }
        reloadAssets()
        reloadTasks()
        // The planner at once, on the plan's first draft: it fills in as
        // each reading lands.
        if let plan = r["plan"] as? String, !plan.isEmpty {
            videoPlanWaiting = ["shots"]
            openPlan(plan)
        } else if r["written"] as? Bool != true {
            let name = asset(id: clip)?.name ?? ""
            flash(String(localized: "Reading \(name): its shots first, then what is said and what each shot shows -- the plan opens as soon as its shots are in, and fills in."),
                  level: .info)
        }
    }

    /// Gen's tool: the clip on the stage.
    func genWritePlan() {
        guard let a = genToolAsset, a.kind == "video" else { return }
        writePlanFromVideo(a.id, scratch: true)
    }

    /// The core's word on one: made -- opened, what could not be read
    /// said -- or failed.
    func heardVideoPlan(_ kind: String, _ p: [String: Any]) {
        guard p["project"] as? String == projectId,
              let run = p["run"] as? String else { return }
        switch kind {
        // A DRAFT as each part lands: the planner opened on it from the
        // first, filling in.
        case "video-plan.progress":
            guard videoPlanRuns.contains(run),
                  let plan = p["plan"] as? String else { return }
            let waiting = p["waiting"] as? [String: Any] ?? [:]
            videoPlanWaiting = ["shots", "transcript", "summary", "people", "tempo"]
                .filter { waiting[$0] as? Bool == true }
            reloadAssets()
            if planner.planId == plan && promptImmersive && isPlanner {
                withAnimation(Self.motion) { planner.reload() }
            } else {
                openPlan(plan)
            }
        case "video-plan.made":
            videoPlanWaiting = []
            reloadAssets()
            guard videoPlanRuns.remove(run) != nil,
                  let plan = p["plan"] as? String else { return }
            let notes = p["notes"] as? [String] ?? []
            if planner.planId == plan && promptImmersive && isPlanner {
                withAnimation(Self.motion) { planner.reload() }
            } else {
                openPlan(plan)
            }
            if notes.isEmpty {
                flash(String(localized: "The plan is written from the clip's shots."),
                      level: .info)
            } else {
                flash(String(localized: "The plan is written, with less to go on: \(notes.joined(separator: " "))"),
                      level: .warning)
            }
        case "video-plan.failed":
            guard videoPlanRuns.remove(run) != nil else { return }
            videoPlanWaiting = []
            if let e = p["refused"] as? [String: Any] {
                flash(L10n.coreMessage(e), level: .error)
            } else {
                flash(p["message"] as? String ?? "", level: .error)
            }
        default:
            break
        }
    }
}
