import Foundation
import SwiftUI

/// TO MULTI-SHOT PLAN (DESIGN §4aa): a video prompt in the Prompt Editor
/// handed to the agent -- a session of the planner's tools ("plan": the
/// plan made, read and edited, nothing generated) -- which sets it up as
/// a multi-shot plan at the Video card's size, rate, length and model;
/// the Planner opens on it once the agent is done. The session is a tab
/// of the Agent's chat (not shown), so what it did can be read there and
/// it can be asked for changes.
extension AppModel {
    /// The button is offered: a video prompt, not the planner's page,
    /// in the Prompt Editor -- the person's own words in it.
    var planFromPromptOffered: Bool {
        promptImmersive && activeModality == .video && !plannerOn
    }

    /// It can start: words to plan, and a model for the agent to think
    /// with.
    var canPlanFromPrompt: Bool {
        planMaking == nil && agentTabOffered
            && !prompt.trimmingCharacters(in: .whitespacesAndNewlines)
                .isEmpty
    }

    var planFromPromptHelp: String {
        if planMaking != nil {
            return String(localized: "The agent is setting up a multi-shot plan from this prompt: click to stop it")
        }
        if !agentTabOffered {
            return String(localized: "To Multi-shot Plan: the agent sets up a plan from this prompt -- it needs a model to think with (Settings › Agentic Helper)")
        }
        return String(localized: "To Multi-shot Plan: the agent sets up a plan from this prompt -- its subjects, actions, camera, lighting, sound and segments -- at the card's size, rate and length; nothing is made until you start it")
    }

    /// The button: the agent asked, or -- at work -- stopped.
    func planFromPromptPressed() {
        if let id = planMaking {
            _ = core?.agentControl(id, "stop")
            endPlanMaking()
            return
        }
        guard canPlanFromPrompt, let core, let projectId else { return }
        flushPanels()
        let words = promptWithTags
        var card: [String: Any] = [
            "width": dimensions.width, "height": dimensions.height,
            "fps": clipFPS,
            "seconds": Double(clipFrames) / clipFPS,
            // On Gen the plan it makes is the scratch tray's.
            "scratch": genMode,
        ]
        if !modelChoice.isEmpty {
            card["model"] = modelChoice
            card["model_name"] = modelName(modelChoice)
        }
        let req: [String: Any] = [
            "project": projectId,
            "prompt": words,
            "row": rowAssetIds,
            // It edits a plan alone, made for it: nothing to ask about.
            "review": false,
            "skills": "plan",
            "render": card,
        ]
        let r = core.agentStart(req)
        guard r.ok, let id = r["agent"] as? String else {
            flash(r.message, level: .error)
            return
        }
        planMaking = id
        // A tab of the Agent's chat, not shown: its conversation there.
        let session = AgentSession(
            agent: id, project: projectId, state: "starting",
            review: false, skills: "plan", prompt: words, steps: [])
        withAnimation(Self.motion) {
            agentTabs.append(AgentTab(skills: "plan", session: session))
        }
        // On the screen until the agent is done (restingNotice).
        flash(Self.planMakingText, level: .info)
    }

    private static var planMakingText: String {
        String(localized: "The agent is setting up a multi-shot plan from this prompt…")
    }

    /// What stays on the screen between notices: while the agent sets up
    /// a plan, that it does.
    var restingNotice: Notice? {
        if planMaking != nil {
            return Notice(text: Self.planMakingText, level: .info)
        }
        // A long import: its progress stays until it ends.
        return importNotice.map { Notice(text: $0.text, level: .info) }
    }

    /// The agent done with it, or stopped: its notice goes.
    private func endPlanMaking() {
        planMaking = nil
        if notice?.text == Self.planMakingText { dismissNotice() }
    }

    /// The planning session changed: done -- its plan opened in the
    /// Planner -- failed or stopped, said.
    func planMakingChanged(_ id: String) {
        guard id == planMaking, let core else { return }
        let r = core.agentState(id)
        guard r.ok, let s = DTO.decode(AgentSession.self, r["session"])
        else { return }
        guard s.listening || s.ended else { return }
        endPlanMaking()
        let plan = s.plan ?? ""
        if s.state == "failed" {
            flash(s.errorText
                  ?? String(localized: "The agent could not set up the plan"),
                  level: .error)
        } else if s.ended {
            return
        } else if plan.isEmpty {
            flash(String(localized: "The agent made no plan: its chat says why"),
                  level: .warning)
            return
        } else {
            flash(String(localized: "The multi-shot plan is set up: look it over, then make it"),
                  level: .info)
        }
        if !plan.isEmpty { openPlan(plan) }
    }

    /// The prompt as the agent reads it: each thumbnail mentioned in the
    /// words written as the tag of its place in the row
    /// ("<valtz_ref_img_0>"), as typed tags are.
    var promptWithTags: String {
        let marker: Character = "\u{FFFC}"
        guard !promptMentions.isEmpty, promptMarked.contains(marker) else {
            return prompt
        }
        var out = ""
        var k = 0
        for ch in promptMarked {
            guard ch == marker else {
                out.append(ch)
                continue
            }
            defer { k += 1 }
            guard k < promptMentions.count,
                  let att = promptAttachments.first(where: {
                      $0.id == promptMentions[k] }),
                  let kind = Self.refKind(att.namedAs) else { continue }
            let place = promptAttachments
                .prefix { $0.id != att.id }
                .filter { Self.refKind($0.namedAs) == kind }.count
            out += "<valtz_ref_\(kind)_\(place)>"
        }
        return out
    }
}
