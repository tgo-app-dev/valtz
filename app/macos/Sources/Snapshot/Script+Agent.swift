import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: The agent; Stop after, edits once landed, adjustments, a key.

extension AppDelegate {
    @MainActor
    func snapshotAgent(_ m: AppModel, env: [String: String],
                       path: String, delay: Double) async {
        // THE AGENT (DESIGN §9b), driven as its card drives it:
        // "ask:<words>" (the Agent tab, the words, Start),
        // "say:<words>", "wait:<state>@<s>" (until the session is
        // in that state, at most <s> seconds), "approve",
        // "skip:<note>", "all", "pause", "resume", "stop",
        // "close", "sleep:<s>", "editor" (the Prompt Editor).
        // While it holds the project (AppModel.agentHolds): "try:<edit>"
        // a change asked as the person would -- rename, undo, layer,
        // markup, prompt (another target), import:<file> -- printing
        // `snapshot: agent-try <edit> holds= took= banner=`; "nav:view:
        // newest-image|<id>", "nav:page:<n>", "nav:seek:<frame>",
        // "nav:active:<id>" the person looking elsewhere, and "follow"
        // the card's Follow (each step's line: holds=, follows=).
        // The CHAT (the editor's Agent tab): "paste:<file>" a picture
        // pasted into the box, "drop:<file>" dropped on the chat (each
        // printing `snapshot: agent-paste|drop took= row= assets=`),
        // "pastetext:<words>" words that stay words, "askfile:<file>" /
        // "sayfile:<file>" a message's words read from a file (a
        // document pasted), "chatscroll:top|bottom|<0...1>" its
        // conversation scrolled as a wheel scrolls it -- each step's
        // `snapshot: agent-scroll y= of= in= past=` (past > 0: scrolled
        // past its end, white) -- "target" the Agent
        // tab with nothing asked, "transcript" its
        // transcript opened, "newchat" the session put away, "shot:" /
        // "draw:<file.png>" the window captured / drawn; its TABS:
        // "tab:new" one more, "tab:<n>" the n-th shown (from 1),
        // "tabclose:<n>" closed (the last: the chat left too),
        // "skills:full|chat|none" the shown tab's tools (before its
        // first words), "leave" the chat's (x), "clearinput" its
        // input's Clear, "startover" Start Over, "context:<tokens>"
        // the helper's Context, "memory" what the engine keeps warm
        // (`snapshot: agent-memory warm=`); each
        // step's `snapshot: agent-chat chat= chatRect= ctx=used/limit@
        // compact transcript= row= said=<words>:<attached>s<shown>
        // tabs=<n>:<skills>:<state>:<steps>[*shown],...`.
        if let spec = env["VALTZ_SNAPSHOT_AGENT"] {
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                let proposed = m.agent?.proposed
                switch kv[0] {
                // To the Agent -- or to Procedural, its target
                // chosen first ("target:procedural").
                case "ask":
                    if !m.modality.isAgentic { m.setModality(.agent) }
                    m.setPrompt(arg)
                    m.start()
                case "say":
                    m.setPrompt(arg)
                    m.start()
                // The words from a file: a long message, pasted.
                case "askfile", "sayfile":
                    if kv[0] == "askfile", !m.modality.isAgentic {
                        m.setModality(.agent)
                    }
                    m.setPrompt((try? String(
                        contentsOfFile: arg, encoding: .utf8)) ?? "")
                    m.start()
                // The chat's conversation scrolled as a person's
                // wheel scrolls it: to its top, its bottom (as laid
                // out now), or a share of the way.
                case "chatscroll":
                    if let sv = Self.chatScroller(m),
                       let doc = sv.documentView {
                        let room = max(0, doc.frame.height
                                       - sv.contentView.bounds.height)
                        let y: CGFloat = arg == "top" ? 0
                            : arg == "bottom" ? room
                            : room * CGFloat(Double(arg) ?? 0)
                        sv.contentView.setBoundsOrigin(
                            CGPoint(x: 0, y: doc.isFlipped ? y
                                    : room - y))
                        sv.reflectScrolledClipView(sv.contentView)
                    }
                // The Agent tab, nothing asked yet -- or
                // "target:procedural", Procedural's.
                case "target":
                    m.setModality(arg == "procedural" ? .procedural
                                                      : .agent)
                // Words typed into the box as the keyboard types
                // them, then Start pressed: the text view holds
                // them, as a person's do.
                case "type":
                    if let win = NSApp.windows.first(where: { $0.isVisible }),
                       let root = win.contentView?.superview,
                       let tv = Self.find(PromptTextView.self, in: root) {
                        win.makeFirstResponder(tv)
                        tv.setSelectedRange(NSRange(
                            location: tv.string.utf16.count, length: 0))
                        for ch in arg {
                            tv.insertText(String(ch),
                                          replacementRange: tv.selectedRange())
                        }
                    }
                case "start": m.start()
                // Render Again, as ASSETS' (DESIGN §4t).
                case "renderagain":
                    await ValtzApp.snapshotRenderAgain(
                        m, step.split(separator: ":").map(String.init))
                case "wait":
                    let w = arg.split(separator: "@").map(String.init)
                    let want = w.first ?? "done"
                    let limit = Double(w.count > 1 ? w[1] : "") ?? 120
                    for _ in 0..<Int(limit * 4) {
                        let st = m.agent?.state ?? ""
                        if st == want || st == "stopped"
                            || (st == "failed" && want != "failed") {
                            break
                        }
                        try? await Task.sleep(for: .milliseconds(250))
                    }
                case "approve": if let p = proposed { m.agentApprove(p) }
                case "skip":
                    if let p = proposed {
                        m.agentNote = arg
                        m.agentSkip(p)
                    }
                case "all": if let p = proposed { m.agentApproveAll(p) }
                case "pause", "resume", "stop": m.agentControl(kv[0])
                case "close": m.agentDismiss()
                case "editor": m.enterImmersivePrompt()
                // A screen of the navigation bar's: "agent" -- the
                // Agent's page -- "editor", "atlas", "log".
                // A transcript of Assets reopened as Assets' double-click
                // does on the Agent's screen: "newest" the newest.
                case "openchat":
                    m.reloadAssets()
                    let t = m.assets.filter(\.isAgentTranscript)
                        .sorted { $0.created > $1.created }
                    if let a = arg == "newest" ? t.first
                        : t.first(where: { $0.id == arg }) {
                        m.openAgentChat(transcript: a)
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: agent-openchat tabs=\(m.agentTabs.count) shown=\(m.agentTabIndex + 1) transcripts=\(t.count) notice=\(m.notice?.text ?? "-")\n".utf8))
                case "screen":
                    if let sc = AppScreen(rawValue: arg) { m.show(sc) }
                    // What "this page", "this layer" mean to it now.
                    let st = m.agentStage.map { "\($0.key):\($0.value)" }
                        .sorted().joined(separator: ",")
                    FileHandle.standardError.write(Data(
                        "snapshot: agent-screen \(arg) screen=\(m.screen.rawValue) target=\(m.modality.rawValue) offered=\(m.agentTabOffered) tabs=\(m.agentTabs.count) stage=\(st.isEmpty ? "-" : st)\n".utf8))
                case "sleep":
                    try? await Task.sleep(for: .seconds(Double(arg) ?? 1))
                case "try":
                    // What changed, read back: the stage's layers, the
                    // assets, the names, the box's target, the markup.
                    let shape = {
                        "\(m.stageStack?.layerStack.count ?? 0)L/\(m.assets.count)A/\(m.assets.map(\.name).sorted().joined().hashValue)/\(m.modality.rawValue)/\(m.markupOpen)"
                    }
                    let before = shape()
                    switch arg.split(separator: ":").first.map(String.init) {
                    case "rename":
                        if let a = m.assets.first(where: { !$0.isPrompt }) {
                            m.renameAsset(a.id, "Renamed by the person")
                        }
                    case "undo": m.undoProject()
                    case "layer": m.addLayer()
                    case "markup":
                        // As its button: off while the agent holds.
                        if !m.agentHolds { m.markupOpen = true }
                    case "prompt": m.setModality(.image)
                    case "import":
                        let f = String(arg.dropFirst("import:".count))
                        m.importFiles([URL(fileURLWithPath: f)])
                    default: break
                    }
                    try? await Task.sleep(for: .milliseconds(600))
                    m.reloadAssets()
                    FileHandle.standardError.write(Data(
                        "snapshot: agent-try \(arg) holds=\(m.agentHolds) took=\(before != shape()) banner=\(m.banner?.replacingOccurrences(of: " ", with: "_") ?? "-")\n".utf8))
                case "nav":
                    let nv = arg.split(separator: ":", maxSplits: 1)
                        .map(String.init)
                    let what = nv.count > 1 ? nv[1] : ""
                    switch nv.first ?? "" {
                    case "view":
                        let a = what == "newest-image"
                            ? m.assets.last { $0.kind == "image"
                                              && !$0.isComposition }
                            : m.asset(id: what)
                        if let a { m.viewAsset(a) }
                    case "page": m.goToPage((Int(what) ?? 1) - 1)
                    case "seek": m.seekVideo(to: Int(what) ?? 0)
                    case "active":
                        if let a = m.asset(id: what) { m.setActive(a) }
                    default: break
                    }
                case "follow": m.followAgent()
                // Its Following button pressed: the stage stays.
                case "unfollow": m.unfollowAgent()
                // "play": Space, the stage's play / pause; then
                // "measure:<s>" what the stack player drew meanwhile,
                // as TASKS' replan prints it -- does the picture move
                // on with the sound while the agent works.
                case "play": Self.postSpace(m)
                case "measure":
                    let box = StackBox.shown
                    let c0 = box?.counts ?? (drawn: 0, skipped: 0)
                    let at0 = box?.lastDrawnAt ?? -1
                    let f0 = m.videoFrame
                    try? await Task.sleep(
                        for: .seconds(Double(arg) ?? 5))
                    let c1 = box?.counts ?? (drawn: 0, skipped: 0)
                    FileHandle.standardError.write(Data(String(
                        format: "snapshot: agent-measure drawn=%d skipped=%d at=%.2f>%.2f frame=%d>%d rate=%.1f state=%@\n",
                        c1.drawn - c0.drawn, c1.skipped - c0.skipped,
                        at0, box?.lastDrawnAt ?? -1, f0, m.videoFrame,
                        VideoPlayerView.shownPlayer?.rate ?? -1,
                        m.agent?.state ?? "-").utf8))
                // A picture PASTED into the box, as ⌘V pastes one --
                // its bytes on a pasteboard of the run's own (the
                // person's clipboard left alone) -- or DROPPED on the
                // chat as a browser's picture drops; `pastetext:`
                // words pasted, which stay words.
                case "paste", "drop", "pastetext":
                    let pb = NSPasteboard(name: NSPasteboard.Name(
                        "com.tgous.valtz.snapshot-paste"))
                    pb.clearContents()
                    if kv[0] == "pastetext" {
                        pb.setString(arg, forType: .string)
                    } else {
                        let url = URL(fileURLWithPath: arg)
                        let t = UTType(filenameExtension:
                                           url.pathExtension)
                            .map { NSPasteboard.PasteboardType($0.identifier) }
                            ?? .png
                        if let d = try? Data(contentsOf: url) {
                            pb.setData(d, forType: t)
                        }
                    }
                    let before = m.rowAssetIds.count
                    let tv = NSApp.windows.first(where: { $0.isVisible })?
                        .contentView?.superview
                        .flatMap { Self.find(PromptTextView.self, in: $0) }
                    let took = kv[0] == "drop"
                        ? PromptRowDrop(model: m).take(pb)
                        : tv?.pasteMedia(from: pb) ?? false
                    // Imported, then staged as its asset.
                    for _ in 0..<40 where took
                        && m.rowAssetIds.count <= before {
                        try? await Task.sleep(for: .milliseconds(250))
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: agent-\(kv[0]) took=\(took) row=\(m.promptAttachments.map(\.kind).joined(separator: ",")) assets=\(m.rowAssetIds.count) prompt=\(m.prompt.count) offered=\(DroppedMedia.pastes(pb))\n".utf8))
                // A SKILL dragged onto the chat as the Finder drags a
                // file or folder ("skill:<path>"): staged to load with
                // the next words -- or, no skill, as any file.
                case "skill":
                    let pb = NSPasteboard(name: NSPasteboard.Name(
                        "com.tgous.valtz.snapshot-skill"))
                    pb.clearContents()
                    pb.writeObjects([URL(fileURLWithPath: arg) as NSURL])
                    let took = PromptRowDrop(model: m).take(pb)
                    try? await Task.sleep(for: .milliseconds(300))
                    let sent = (m.agent?.messages ?? []).compactMap {
                        $0.skills?.joined(separator: "+")
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: agent-skill took=\(took) staged=\(m.agentSkillFiles.map(\.name).joined(separator: ",").replacingOccurrences(of: " ", with: "_")) row=\(m.promptAttachments.count) canStart=\(m.canStart) sent=\(sent.joined(separator: ",").replacingOccurrences(of: " ", with: "_")) banner=\((m.banner ?? "-").replacingOccurrences(of: " ", with: "_"))\n".utf8))
                // Its transcript opened from the status row.
                case "transcript": m.openAgentTranscript()
                // A new chat: the session put away.
                case "newchat": m.agentDismiss()
                // The tabs: another, one shown, one closed, the shown
                // one's tools.
                case "tab":
                    if arg == "new" {
                        m.newAgentTab()
                    } else if let n = Int(arg) {
                        m.selectAgentTab(n - 1)
                    }
                case "tabclose":
                    if let n = Int(arg) { m.closeAgentTab(n - 1) }
                case "skills": m.setAgentSkills(arg)
                // The chat's (x), and its input's Clear.
                case "leave": m.leaveAgentChat()
                case "clearinput": m.clearPrompt()
                // Start Over between chats; the helper's Context as
                // Settings sets it; what the engine keeps warm now:
                // `snapshot: agent-memory warm=<folder>:<MB>+<kvMB>
                // @<s left>,...` (each a model loaded and held).
                case "startover": m.startOver()
                case "context":
                    if let n = Int(arg) { m.setHelperContext(n) }
                case "memory":
                    let held = (try? JSONSerialization.jsonObject(
                        with: m.core?.memoryHeldJSON() ?? Data()))
                        as? [String: Any] ?? [:]
                    let warm = (held["warm"] as? [[String: Any]] ?? [])
                        .map { w -> String in
                            let dir = (w["dir"] as? String ?? "")
                                .split(separator: "/").last
                                .map(String.init) ?? "-"
                            let mb = ((w["bytes"] as? NSNumber)?
                                .int64Value ?? 0) >> 20
                            let kv = ((w["kv_bytes"] as? NSNumber)?
                                .int64Value ?? 0) >> 20
                            let left = (w["left"] as? NSNumber)?
                                .intValue ?? -1
                            return "\(dir):\(mb)+\(kv)@\(left)"
                        }
                    FileHandle.standardError.write(Data(
                        "snapshot: agent-memory warm=\(warm.isEmpty ? "-" : warm.joined(separator: ","))\n".utf8))
                // The window as the screen shows it, now -- or as
                // AppKit draws it (`draw:`), where the screen cannot
                // be captured (a locked display).
                case "shot": await Self.shootWindow(to: arg)
                case "draw": Self.drawWindow(to: arg)
                default: break
                }
                try? await Task.sleep(for: .milliseconds(400))
                let a = m.agent
                // What the box's text view shows, and whether the
                // empty box's hint is drawn over it.
                let box = NSApp.windows.first(where: { $0.isVisible })?
                    .contentView?.superview
                    .flatMap { Self.find(PromptTextView.self, in: $0) }?
                    .string.count ?? -1
                let hint = m.prompt.isEmpty && m.promptAttachments.isEmpty
                FileHandle.standardError.write(Data(
                    "snapshot: agent-box box=\(box) prompt=\(m.prompt.count) hint=\(hint) immersive=\(m.promptImmersive) boxRect=\(Self.promptBoxRect())\n".utf8))
                // The chat: on or not, where it lies, its ring, its
                // transcript, what is attached in the input, and the
                // person's messages (words:attachments).
                let cf = m.agentChatFrame
                let ctx = m.agentContext
                let said = (a?.messages ?? []).filter {
                    $0.role == "user" && $0.said != nil
                }.map { "\($0.said?.count ?? 0):\($0.attached?.count ?? 0)\($0.shown.map { "s\($0)" } ?? "")\(($0.skills ?? []).isEmpty ? "" : "k" + ($0.skills ?? []).joined(separator: "+").replacingOccurrences(of: " ", with: "_"))" }
                FileHandle.standardError.write(Data(
                    "snapshot: agent-scroll \(Self.chatScrollSummary(m))\n".utf8))
                FileHandle.standardError.write(Data(
                    "snapshot: agent-chat chat=\(m.agentChat) chatRect=\(Int(cf.minX)),\(Int(cf.minY)),\(Int(cf.width))x\(Int(cf.height)) ctx=\(ctx?.used ?? -1)/\(ctx?.limit ?? -1)@\(ctx?.compactAt ?? -1) transcript=\(a?.transcript.flatMap { m.asset(id: $0)?.name.replacingOccurrences(of: " ", with: "_") } ?? "-") row=\(m.promptAttachments.count) said=\(said.joined(separator: ",")) tab=\(m.activePromptTab) look=\(m.activeTabDoNotApply) tabs=\(m.agentTabs.indices.map { i in let t = m.agentTabSession(i); return "\(i + 1):\(m.agentTabs[i].skills):\(t?.state ?? "-"):\(t?.steps.count ?? 0)\(i == m.agentTabIndex ? "*" : "")" }.joined(separator: ",")) meter=\(m.agentMeterText)\n".utf8))
                FileHandle.standardError.write(Data(
                    "snapshot: agent \(step.replacingOccurrences(of: " ", with: "_").prefix(40)) state=\(a?.state ?? "-") steps=\(a?.steps.count ?? 0) proposed=\(a?.proposed?.tool ?? "-") last=\(a?.steps.last.map { "\($0.tool):\($0.state)" } ?? "-") review=\(a?.review ?? false) backend=\(a?.backend?.kind ?? "-") composition=\(m.activeComposition?.name.replacingOccurrences(of: " ", with: "_") ?? "-") pages=\(m.activeComposition?.pages ?? 0) writing=\(m.agentWriting.count) holds=\(m.agentHolds) follows=\(m.agentFollows) watching=\(m.watchingAgentShot ? "shot" : m.isGenerating ? "task" : "-") preview=\(m.stage.clip.map { "\($0.frames.count)f@\($0.step)" } ?? "-") viewed=\(m.viewedAsset.flatMap { m.asset(id: $0)?.name.replacingOccurrences(of: " ", with: "_") } ?? "-") page=\(m.stagePage + 1) error=\(a?.errorText?.replacingOccurrences(of: " ", with: "_").prefix(60) ?? "-") speed=\(a?.stats.flatMap { $0.isEmpty ? nil : $0.line.replacingOccurrences(of: " ", with: "_") } ?? "-")\n".utf8))
            }
        }
        // Stop the generation after some seconds, as the Stop
        // button would; then, with VALTZ_SNAPSHOT_RESTART, Start
        // again once it has stopped.
        if let s = env["VALTZ_SNAPSHOT_STOP_AFTER"].flatMap(Double.init) {
            try? await Task.sleep(for: .seconds(s))
            m.stop()
            for _ in 0..<80 where m.isGenerating {
                try? await Task.sleep(for: .milliseconds(250))
            }
            if env["VALTZ_SNAPSHOT_RESTART"] != nil {
                try? await Task.sleep(for: .milliseconds(500))
                m.start()
                FileHandle.standardError.write(Data(
                    "snapshot: restart generating=\(m.isGenerating) banner=\(m.banner ?? "-") base=\(m.baseAttachment?.url.lastPathComponent ?? "-")\n".utf8))
            }
        }
        // Document steps once the generation started above has
        // landed (VALTZ_SNAPSHOT_EDIT's, "undo;redo"): it is
        // undone as one command, placed result and all.
        if let spec = env["VALTZ_SNAPSHOT_EDIT_AFTER"] {
            for _ in 0..<Int(delay * 4) where m.isGenerating {
                try? await Task.sleep(for: .milliseconds(250))
            }
            for step in spec.split(separator: ";").map(String.init) {
                try? await Task.sleep(for: .milliseconds(800))
                if step == "undo" { m.undoProject() }
                if step == "redo" { m.redoProject() }
                try? await Task.sleep(for: .milliseconds(400))
                FileHandle.standardError.write(Data(
                    "snapshot: edit-after \(step) dirty=\(m.document.dirty) undo=\(m.document.undo ?? "-") redo=\(m.document.redo ?? "-") stage=\(m.stageAssetId ?? "-") layers=\(m.stageStack?.layerStack.map { $0.id.isEmpty ? "0" : $0.id }.joined(separator: ",") ?? "-") assets=\(m.assets.count)\n".utf8))
            }
        }
        // Adjustments ("exposure=0.4,saturation=0.3"), once the
        // generation started above has a result to adjust.
        if let spec = env["VALTZ_SNAPSHOT_ADJUST"] {
            for _ in 0..<Int(delay * 4) where !m.canAdjust {
                try? await Task.sleep(for: .milliseconds(250))
            }
            // As the panel sets them (a clip's go to its keys).
            let a = Self.adjustments(spec)
            for key in ImageAdjustments.Key.allCases
            where a[key] != key.rest {
                m.setAdjustment(key, a[key])
            }
            withAnimation(AppModel.motion) { m.openPanel = .adjust }
            try? await Task.sleep(for: .seconds(1.5))
        }
        // The key button, here: "adjust" or "crop".
        if let t = env["VALTZ_SNAPSHOT_KEY_TOGGLE"] {
            m.toggleKey(t == "crop" ? .place
                            : t == "rotate" ? .turn : .adjust)
        }
    }
}
