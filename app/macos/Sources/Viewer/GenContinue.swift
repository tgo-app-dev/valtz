import AppKit
import SwiftUI

/// The Gen stage's CONTINUE (DESIGN §10a Gen): the one clip alone on the
/// stage, the box on clips, carried on as the editor's Continue carries
/// a clip on -- its menu the same (ContinueMenu: from the latents it kept,
/// through its end or its last seconds; from its picture and sound). It
/// needs a TIMELINE to hold the clip with its continuation: a scratch one
/// is made holding the clip -- a timeline continued holds its own -- and
/// it is that timeline that is continued (AppModel.continueClip: its
/// guide in the prompt's row, the continuation landing on it after its
/// last frame). Started, the timeline goes into the Scratch Tray and the
/// continuation onto the stage being made; made, it lands on the timeline
/// (Gen's task end, `place-result`) and the timeline joins the stage:
/// the clip, its continuation, the two joined.

extension AppModel {
    /// The one clip alone on the Gen stage, the box on clips.
    var genContinuable: AssetDTO? {
        guard activeModality == .video, !agentHolds, let a = genToolAsset,
              a.kind == "video" else { return nil }
        return a
    }

    /// What Continue offers it -- none: no button.
    var genContinueOptions: ContinueOptions {
        genContinuable.map { continueOptions(for: $0) } ?? ContinueOptions()
    }

    /// A method of the menu chosen: the timeline that holds the clip --
    /// made, else the timeline continued itself -- continued so.
    func genContinue(seconds: Int, method: ContinueMethod) {
        guard let src = genContinuable, let core, let projectId else {
            return
        }
        var holder: AssetDTO? = src.isTimeline ? src : nil
        if holder == nil {
            let f = ownFrame(of: src)
            var req: [String: Any] = [
                "still": false, "claim": false,
                "name": String(localized: "\(src.name), continued"),
                "width": f.width > 0 ? f.width : 832,
                "height": f.height > 0 ? f.height : 480,
            ]
            if let r = src.info?.frameRate {
                req["rate_num"] = r.num
                req["rate_den"] = r.den
            }
            let r = core.assetOp(project: projectId, "new-composition", req)
            guard r.ok, let tl = r["asset"] as? String else {
                flash(r.message, level: .error)
                return
            }
            // Scratch from the first -- into the tray once the
            // continuation is started (left unstarted, it goes with the
            // tray's other scratch).
            _ = core.assetOp(project: projectId, "mark-scratch",
                             ["asset": tl])
            let i = core.assetOp(project: projectId, "instantiate",
                                 ["asset": src.id, "onto": tl,
                                  "offset": 0])
            guard i.ok else {
                flash(i.message, level: .error)
                return
            }
            reloadAssets()
            holder = asset(id: tl)
        }
        guard let holder else { return }
        // A guide an earlier Continue left in the row goes: read beside
        // the new one, it would be a reference of the clip.
        if promptAttachments.contains(where: \.continues) {
            withAnimation(Self.motion) {
                promptAttachments.removeAll(where: \.continues)
            }
        }
        guard let guide = continueClip(seconds: seconds, method: method,
                                       clip: holder, maker: src)
        else { return }
        // Its guide, scratch too: no part of the library.
        _ = core.assetOp(project: projectId, "mark-scratch",
                         ["asset": guide])
        genLog.info("continue \(src.id, privacy: .public) on \(holder.id, privacy: .public) by \(guide, privacy: .public)")
        reloadAssets()
    }

    /// Started: where it lands -- the timeline holding the clip -- into
    /// the Scratch Tray now, when Continue made it; the continuation onto
    /// the stage, as any generation of Gen's. A timeline of the library
    /// -- the project's own composition, say -- stays the project's: made
    /// scratch it was hidden from Assets, cleared with the tray and left
    /// out of every save.
    func genContinuationBegan(guide: String?) -> (onto: String, offset: Int)? {
        guard let guide, let land = continuationLandings[guide],
              let onto = asset(id: land.onto), onto.isTimeline
        else { return nil }
        if onto.isScratch { putInTray([land.onto]) }
        return (land.onto, land.offset)
    }

    /// Made: it lands on the timeline after the clip (its guided head
    /// marked out by the core), and the timeline joins the stage.
    func genContinuationLanded(_ result: String, job: String, onto: String,
                               offset: Int) {
        guard let core, let projectId else { return }
        let r = core.assetOp(project: projectId, "place-result",
                             ["asset": result, "join": job, "onto": onto,
                              "offset": offset])
        if !r.ok {
            flash(r.message, level: .error)
            return
        }
        reloadAssets()
        genRedraw(onto)
        if !genStage.contains(onto) {
            withAnimation(Self.motion) { genStage.append(onto) }
        }
    }

    /// What plays for `a` on the Gen stage: its file -- a timeline's
    /// movie, drawn by the core (asked for here, played once made).
    func genMediaURL(_ a: AssetDTO) -> URL? {
        guard a.isComposition else { return a.url }
        if let u = genRendered[a.id] { return u }
        renderForGen(a.id)
        return nil
    }

    /// A timeline changed: drawn again.
    func genRedraw(_ id: String) {
        genRendered[id] = nil
        genRenderEpoch[id, default: 0] += 1
        genRendering.remove(id)
        renderForGen(id)
    }

    private func renderForGen(_ id: String) {
        guard let core, let projectId, !genRendering.contains(id) else {
            return
        }
        genRendering.insert(id)
        let epoch = genRenderEpoch[id, default: 0]
        Task { @MainActor [weak self] in
            let url = await Task.detached(priority: .userInitiated) {
                core.renderedPath(project: projectId, asset: id)
            }.value
            guard let self, self.projectId == projectId,
                  self.genRenderEpoch[id, default: 0] == epoch else { return }
            self.genRendering.remove(id)
            guard let url else { return }
            self.genRendered[id] = url
            self.syncGenPlayback()
        }
    }
}

/// Gen's Continue button: its menu, ContinueMenu, under it.
struct GenContinueButton: View {
    @Bindable var model: AppModel
    @State private var anchor = MenuAnchor()

    var body: some View {
        TitleBarButton(symbol: "arrow.right.to.line", title: "Continue",
                       help: "Continue the clip from its end — its picture and sound, or the latents it kept — into a timeline in the Scratch Tray holding the clip and what carries it on",
                       labeled: true, action: open)
            .background(MenuAnchorView(anchor: anchor))
            .titleBarCapsule()
    }

    private func open() { Self.popUp(model: model, from: anchor) }

    /// Continue's menu, under the view `anchor` holds (its button, or a
    /// ">>" it folded into).
    static func popUp(model: AppModel, from anchor: MenuAnchor) {
        let o = model.genContinueOptions
        guard !o.isEmpty else { return }
        let menu = ContinueMenu.make(
            o, referenceModel: model.modelName(model.videoReferenceModel),
            continueClip: { [model] in
                model.genContinue(seconds: $0, method: $1)
            })
        ClipBarMenu.opened = menu
        if let v = anchor.view, v.window != nil {
            menu.popUp(positioning: nil,
                       at: NSPoint(x: 0, y: v.isFlipped ? v.bounds.maxY + 6
                                                        : -6),
                       in: v)
        }
    }
}
