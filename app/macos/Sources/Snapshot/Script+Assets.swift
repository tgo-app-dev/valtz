import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: The prompt cleared, the inspector, the asset list, Canvas Size.

extension AppDelegate {
    @MainActor
    func snapshotAssets(_ m: AppModel, env: [String: String],
                        path: String, delay: Double) async {
        // The prompt's Clear button ("1"), or steps in turn:
        // "clear;undo;redo;type:<text>;set:<text>" -- undo and
        // redo as the Edit menu's ⌘Z / ⇧⌘Z (undoAny), type as
        // keys at the text's end, set the words put in from
        // outside (as Use in Prompt); the project changed under
        // the box -- "open:<pkg>" another opened (as a drop opens
        // one), "new" a new anonymous one -- "timeline:open|close"
        // View › Timeline (the box out of the window, and back),
        // "focus" the keyboard to the box -- each printing
        // `snapshot: clear-prompt <step> prompt= refs= mentions=
        // undo= redo= focus= project=`.
        if let spec = env["VALTZ_SNAPSHOT_CLEAR_PROMPT"] {
            let steps = spec == "1" ? ["clear"]
                : spec.split(separator: ";").map(String.init)
            // The box's own text view: the one last focused, else the
            // editor window's.
            let box: () -> PromptTextView? = {
                (m.promptTextView as? PromptTextView)
                    ?? m.editorWindow?.contentView?
                    .superview.flatMap {
                        Self.find(PromptTextView.self, in: $0)
                    }
            }
            for step in steps {
                try? await Task.sleep(for: .milliseconds(600))
                switch step {
                case "undo": m.undoAny()
                case "redo": m.redoAny()
                case "new": m.newAnonymousProject()
                // The box's own text (promptTextView may be the
                // suggestion's, last focused).
                case "focus":
                    if let root = m.editorWindow?.contentView?
                        .superview,
                       let tv = Self.find(PromptTextView.self,
                                          in: root) {
                        tv.window?.makeFirstResponder(tv)
                    }
                case let s where s.hasPrefix("open:"):
                    m.openDropped(URL(fileURLWithPath:
                        String(s.dropFirst(5))))
                    try? await Task.sleep(for: .milliseconds(1500))
                case let s where s.hasPrefix("timeline:"):
                    m.showTimeline(s.hasSuffix(":open"))
                case let s where s.hasPrefix("set:"):
                    m.setPrompt(String(s.dropFirst(4)))
                // The "@" list's keys, as the text view hands them on
                // (down, up, return, tab, esc); the model field
                // ("model:<id>", "auto").
                case let s where s.hasPrefix("cmd:"):
                    let sel: Selector? = switch s.dropFirst(4) {
                    case "down": #selector(NSResponder.moveDown(_:))
                    case "up": #selector(NSResponder.moveUp(_:))
                    case "return":
                        #selector(NSResponder.insertNewline(_:))
                    case "tab": #selector(NSResponder.insertTab(_:))
                    case "esc":
                        #selector(NSResponder.cancelOperation(_:))
                    default: nil
                    }
                    if let sel, let tv = box() {
                        tv.doCommand(by: sel)
                    }
                case let s where s.hasPrefix("model:"):
                    m.modelChoice = String(s.dropFirst(6))
                // The box's target: "target:agent" (its words by
                // Settings' Prompt history).
                case let s where s.hasPrefix("target:"):
                    if let t = Modality(rawValue: String(s.dropFirst(7))) {
                        m.setModality(t)
                    }
                case let s where s.hasPrefix("type:"):
                    if let tv = box() {
                        tv.window?.makeFirstResponder(tv)
                        tv.setSelectedRange(NSRange(
                            location: tv.string.utf16.count,
                            length: 0))
                        for ch in s.dropFirst(5) {
                            tv.insertText(String(ch),
                                replacementRange: tv.selectedRange())
                            try? await Task.sleep(
                                for: .milliseconds(30))
                        }
                    }
                default: m.clearPrompt()
                }
                // An event through the app: the undo group the
                // step opened ends with it, as with a click or a
                // key (AppKit ends groups after each event).
                if let ev = NSEvent.otherEvent(
                    with: .applicationDefined, location: .zero,
                    modifierFlags: [], timestamp: 0,
                    windowNumber: 0, context: nil, subtype: 0,
                    data1: 0, data2: 0) {
                    NSApp.postEvent(ev, atStart: false)
                }
                try? await Task.sleep(for: .milliseconds(600))
                m.refreshTextUndo()
                let w = m.promptTextView?.window
                let w2 = w ?? m.editorWindow
                let focus = w2?.firstResponder is PromptTextView
                    ? "prompt"
                    : w2?.firstResponder is SuggestionTextView
                        ? "suggestion"
                        : (w2?.firstResponder is NSTextView ? "text"
                           : "none")
                // The "@" list as shown: its labels, the lit one
                // starred; and the text as the core reads it, tags
                // as their text.
                let atList: String = {
                    guard let tv = box(),
                          let c = tv.delegate as? PromptEditor.Coordinator,
                          c.atPicker?.isShown == true, let v = c.atView
                    else { return "-" }
                    return v.choices.enumerated().map {
                        ($0.offset == v.lit ? "*" : "") + $0.element.short
                            + ":" + $0.element.name
                    }.joined(separator: ",")
                }()
                let chips: String = {
                    guard let st = box()?.textStorage else {
                        return "-"
                    }
                    var out: [String] = []
                    st.enumerateAttribute(.attachment, in: NSRange(
                        location: 0, length: st.length)) { v, _, _ in
                        if let a = v as? RefTagAttachment {
                            out.append(a.tag + "=" + (m.promptAttachments
                                .first { m.refNames()[$0.id].map {
                                    $0.kind == a.kind && $0.index == a.index
                                } ?? false }
                                .flatMap { m.refNames()[$0.id]?.long }
                                ?? "unbound"))
                        }
                    }
                    return out.joined(separator: ",")
                }()
                FileHandle.standardError.write(Data(
                    "snapshot: at \(step) at=\(atList.replacingOccurrences(of: " ", with: "_")) marked=\(m.promptMarked.debugDescription) chips=\(chips.replacingOccurrences(of: " ", with: "_")) model=\(m.modelChoice)\n".utf8))
                FileHandle.standardError.write(Data(
                    "snapshot: clear-prompt \(step) prompt=\(m.prompt.debugDescription) refs=\(m.promptAttachments.count) mentions=\(m.promptMentions.count) undo=\(m.undoMenuTitle.replacingOccurrences(of: " ", with: "_")) redo=\(m.redoMenuTitle.replacingOccurrences(of: " ", with: "_")) focus=\(focus) project=\(m.windowTitle.replacingOccurrences(of: " ", with: "_")):\(m.assets.count)\n".utf8))
            }
        }
        // The inspector stacked ("1") -- before the asset list's
        // actions, so they play in it -- its sections folded
        // ("info,assets"; neither saved by a snapshot run).
        if let m = model, env["VALTZ_SNAPSHOT_INSPECTOR_STACKED"] == "1" {
            m.inspectorStacked = true
            m.inspectorFolded = Set(
                (env["VALTZ_SNAPSHOT_INSPECTOR_FOLD"] ?? "")
                    .split(separator: ",")
                    .compactMap { InspectorTab(rawValue: String($0)) })
            // Their shares ("layers:2,assets:1"; none: even).
            m.inspectorWeights = Dictionary(uniqueKeysWithValues:
                (env["VALTZ_SNAPSHOT_INSPECTOR_WEIGHTS"] ?? "")
                    .split(separator: ",").compactMap { kv in
                        let p = kv.split(separator: ":")
                        guard p.count == 2,
                              let t = InspectorTab(rawValue: String(p[0])),
                              let w = Double(p[1]) else { return nil }
                        return (t, w)
                    })
        }
        // The asset list's actions, in turn: "prompt:<id>" (into
        // the prompt's row), "stage:<id>" (dropped on the stage),
        // "capture:all|selected", "folder:<name>" (a new one),
        // "move:<id>:<folder name>", "remove:<id>", "remove-stale".
        if let spec = env["VALTZ_SNAPSHOT_ASSETS"] {
            for step in spec.split(separator: ";") {
                try? await Task.sleep(for: .milliseconds(600))
                let p = step.split(separator: ":").map(String.init)
                var arg = p.count > 1 ? p[1] : ""
                // "newest-capture": the last capture made.
                if arg == "newest-capture",
                   let c = m.assets.filter(\.isCapture)
                       .max(by: { $0.created < $1.created }) {
                    arg = c.id
                }
                switch p[0] {
                case "prompt": m.addAssetReferences([arg])
                // RENDER AGAIN (DESIGN §4t), as its sheet sends it:
                // "renderagain:<id|newest>:WxH:seconds[:new]" -- the
                // newest program's drawing at that size and length
                // (":new" another seed), waited for.
                case "renderagain":
                    await ValtzApp.snapshotRenderAgain(m, p)
                // An enhanced prompt's (the newest's) words before
                // it, put back in the box: Use Original in Prompt.
                case "original":
                    let e: AssetDTO? = arg == "newest"
                        ? m.assets.last(where: \.isEnhancedPrompt)
                        : m.asset(id: arg)
                    if let e, let up = m.promptUpstream(of: e) {
                        m.usePrompt(up)
                    }
                    print("snapshot: original box=\(m.prompt.prefix(60)) "
                          + ValtzApp.appliedSummary(m))
                case "active":
                    if let a = m.asset(id: arg) {
                        m.setActive(a)
                    }
                case "stage": m.dropAssetOnStage(arg)
                // WRITE PLAN FROM VIDEO (DESIGN §4ab): "planvideo:<id|
                // newest-video>[:tray]" -- the menu's item (":tray" Gen's
                // tool, the plan to the Scratch Tray), waited for until
                // the plan opens or fails (`snapshot: planvideo run=
                // plan= planner= tracks= segments= notice=`).
                case "planvideo":
                    var id = arg
                    if id == "newest-video",
                       let v = m.assets.filter({ $0.kind == "video" })
                           .max(by: { $0.created < $1.created }) {
                        id = v.id
                    }
                    let offered = m.asset(id: id).map {
                        m.operations(for: $0).contains { $0.name == "shots" }
                    } ?? false
                    m.writePlanFromVideo(id, scratch: p.count > 2
                                         && p[2] == "tray")
                    let asked = !m.videoPlanRuns.isEmpty
                    // Each DRAFT as it lands (`snapshot: planvideo-draft
                    // at=<s> writing= waiting= tracks=`), the first drawn
                    // to <snapshot>-draft.png.
                    var lastSeen = ""
                    let began = Date()
                    for _ in 0..<3000 where !m.videoPlanRuns.isEmpty {
                        try? await Task.sleep(for: .milliseconds(100))
                        guard let d = m.planner.doc, d.writing else { continue }
                        let t = "act\(d.actions.count)+cam\(d.camera.count)+dlg\(d.sound[.dialogue]?.count ?? 0)+subj\(d.subjects.count)+light\(d.lighting.count)"
                        let now = t + m.videoPlanWaiting.joined(separator: ",")
                        if now != lastSeen {
                            if lastSeen.isEmpty,
                               let out = ProcessInfo.processInfo
                                   .environment["VALTZ_SNAPSHOT"] {
                                try? await Task.sleep(for: .milliseconds(600))
                                AppDelegate.drawWindow(to: out.replacingOccurrences(of: ".png", with: "-draft.png"))
                            }
                            lastSeen = now
                            print("snapshot: planvideo-draft at=\(String(format: "%.1f", Date().timeIntervalSince(began))) writing=\(d.writing) planner=\(m.isPlanner) immersive=\(m.promptImmersive) waiting=\(m.videoPlanWaiting.joined(separator: ",")) tracks=\(t)")
                        }
                    }
                    try? await Task.sleep(for: .milliseconds(800))
                    let d = m.planner.doc
                    let tracks = d.map { d in
                        "act\(d.actions.count)+cam\(d.camera.count)+dlg\(d.sound[.dialogue]?.count ?? 0)+subj\(d.subjects.count)+light\(d.lighting.count)"
                    } ?? "-"
                    print("snapshot: planvideo offered=\(offered) asked=\(asked) left=\(m.videoPlanRuns.count) plan=\(d?.name.replacingOccurrences(of: " ", with: "_") ?? "-") scratch=\(d?.scratch ?? false) planner=\(m.isPlanner) immersive=\(m.promptImmersive) tracks=\(tracks) segments=\(d?.segments.count ?? 0) size=\(d.map { "\($0.width)x\($0.height)" } ?? "-") notice=\(m.banner ?? "-")")
                // An ASSET OPERATION from the row's menu (DESIGN
                // §4j): "transcribe:<id>", "summarize:<id>",
                // "separate:<id>", "separate-lead:<id>", "beats:<id>"
                // -- the request, then, its task done, what it made:
                // a transcript's or a summary's words; a separation's
                // sounds; the beats found and what they are attached
                // to.
                case "transcribe", "summarize", "separate",
                     "separate-lead", "beats":
                    guard let a = m.asset(id: arg),
                          let op = m.operation(p[0]) else {
                        print("snapshot: \(p[0]) offered=\(m.operation(p[0]) != nil) asset=\(arg) -")
                        break
                    }
                    let ready = op.take(a.kind)?.ready == true
                    let items = m.operations(for: a).map(\.name)
                        .joined(separator: ",")
                    let made = m.perform(op, on: a)
                    print("snapshot: operation \(op.name) on=\(a.kind) ready=\(ready) menu=\(items) made=\(made.count) tasks=\(made.map { m.task(of: $0)?.badge ?? "-" }.joined(separator: ","))")
                    let limit = p[0] == "transcribe" ? 1200 : 3000
                    for _ in 0..<limit where !made.isEmpty {
                        try? await Task.sleep(for: .milliseconds(100))
                        m.reloadAssets()
                        let done = made.compactMap { id in
                            m.assets.first { $0.id == id && $0.head > 0 }
                        }
                        guard done.count == made.count else { continue }
                        if op.name.hasPrefix("separate") {
                            let list = done.map { d in
                                "\(d.id):\(d.name):\(String(format: "%.2f", d.info?.seconds ?? 0))s"
                            }.joined(separator: ",")
                            print("snapshot: separated from=\(a.id) made=\(list) folder=\(done.map { $0.folder ?? "" }.joined(separator: ","))")
                            break
                        }
                        if op.name == "beats" {
                            let b = done[0]
                            let f = b.beatsFound.map {
                                String(format: "%.1f/%d", $0.tempo, $0.count)
                            } ?? "-"
                            let on = m.asset(id: a.id)?.beats ?? "-"
                            print("snapshot: beats asset=\(b.id) name=\(b.name) found=\(f) attached=\(on == b.id) timeline=\(AppDelegate.timelineSummary(m))")
                            break
                        }
                        let t = done[0]
                        let words = (t.text ?? "")
                            .replacingOccurrences(of: "\n", with: " | ")
                        if op.name == "transcribe" {
                            print("snapshot: transcribed asset=\(t.id) name=\(t.name) text=\(words)")
                        } else {
                            let from = t.recipe?.inputs?.first {
                                $0.role == "source" }?.asset ?? "-"
                            print("snapshot: summarized asset=\(t.id) name=\(t.name) from=\(from) text=\(words)")
                        }
                        break
                    }
                // A single click on a row: the asset VIEWED on
                // the stage ("view:<id>") -- what is viewed, the
                // notice it raised (a RefMod's); "unview" the list
                // losing focus -- the active one back.
                case "view":
                    if let a = m.asset(id: arg) {
                        m.viewAsset(a)
                        let n = m.notice.map {
                            "\($0.level):\($0.text)" } ?? "-"
                        print("snapshot: assets view \(a.kind) viewed=\(m.viewedAsset ?? "-") notice=\(n)")
                    }
                case "unview": m.endViewing()
                // Beats attached ("attach:<beats>@<sound|clip>") or
                // taken off ("detach:<sound|clip>") as the row's menu
                // does (DESIGN §4v).
                case "attach", "detach":
                    let parts = arg.split(separator: "@").map(String.init)
                    let media = p[0] == "attach" ? parts.last ?? ""
                                                 : arg
                    m.attachBeats(p[0] == "attach" ? parts.first : nil,
                                  to: media)
                    try? await Task.sleep(for: .seconds(1))
                    print("snapshot: beats-\(p[0]) media=\(media) attached=\(m.asset(id: media)?.beats ?? "-") timeline=\(AppDelegate.timelineSummary(m))")
                // Bookmarks: a transcript or a summary attached
                // ("marks:<text>@<sound|clip>") or taken off
                // ("unmarks:<text>@<sound|clip>") as the row's menu
                // does (DESIGN §4w); "marks:newest-transcript@<id>",
                // "newest-summary" the newest made.
                case "marks", "unmarks":
                    let parts = arg.split(separator: "@").map(String.init)
                    let media = parts.last ?? ""
                    var text = parts.first ?? ""
                    if text.hasPrefix("newest-") {
                        let want = text == "newest-summary"
                        text = m.assets.filter {
                            want ? $0.isVideoSummary : $0.isTranscript
                        }.max { $0.created < $1.created }?.id ?? ""
                    }
                    m.attachBookmarks(text, to: media, p[0] == "marks")
                    try? await Task.sleep(for: .seconds(1))
                    let on = (m.asset(id: media)?.bookmarks ?? [])
                        .joined(separator: "+")
                    let offered = m.asset(id: media).map {
                        m.bookmarkTexts(of: $0).map(\.name)
                            .joined(separator: "+") } ?? "-"
                    print("snapshot: bookmarks-\(p[0]) media=\(media) text=\(text) attached=\(on.isEmpty ? "-" : on) offered=\(offered) timeline=\(AppDelegate.timelineSummary(m))")
                // A blank asset of the New menu ("new:timeline",
                // "new:still", "new:sound"), made active.
                case "new":
                    m.newBlankAsset(arg == "still" ? .still
                                    : arg == "sound" ? .sound
                                    : .timeline)
                // Sound recorded into the blank sound on the stage
                // ("record:system", "record:mic" -- the first
                // microphone -- or a source's id), "stop".
                case "record":
                    m.refreshCaptureSources()
                    let want = p.dropFirst().joined(separator: ":")
                    if let s = m.captureSources.first(where: {
                        $0.id == want
                            || (want == "mic" && $0.kind == "microphone")
                    }) {
                        m.captureSource = s.id
                    }
                    m.startCapture()
                    FileHandle.standardError.write(Data(
                        "snapshot: record source=\(m.captureSource)\n".utf8))
                case "wait":
                    try? await Task.sleep(
                        for: .seconds(Double(arg) ?? 1))
                    FileHandle.standardError.write(Data(
                        "snapshot: capture recording=\(m.capture.recording) seconds=\(String(format: "%.1f", m.capture.seconds)) level=\(String(format: "%.2f", m.capture.level))\n".utf8))
                case "stop": m.stopCapture()
                case "capture":
                    m.captureStage(selectedOnly: arg == "selected")
                // "flatten:<id>|project": Assets' Flatten on it,
                // waited for (its new asset in the list).
                case "flatten":
                    let id = arg == "project"
                        ? (m.projectViews.first?.id ?? "") : arg
                    if let a = m.assets.first(where: { $0.id == id }) {
                        let n = m.assets.count
                        m.flattenAsset(a)
                        for _ in 0..<600 where m.assets.count == n {
                            try? await Task.sleep(for: .milliseconds(100))
                        }
                    }
                // "listall": what the panel shows -- the project's
                // compositions pinned, then the list -- and every
                // asset the project holds, each `name:kind:op`.
                case "listall":
                    func tag(_ a: AssetDTO) -> String {
                        let p = a.isProject ? ":P" : ""
                        let h = a.isHidden ? ":H" : ""
                        return "\(a.name):\(a.kind):\(a.op ?? "-")\(p)\(h)"
                    }
                    func tags(_ l: [AssetDTO]) -> String {
                        l.map(tag).joined(separator: ",")
                    }
                    let views = tags(m.projectViews)
                    let listed = tags(m.listedAssets)
                    let all = tags(m.assets)
                    FileHandle.standardError.write(Data(
                        ("snapshot: assets-all views=\(views) "
                         + "listed=\(listed) all=\(all)\n").utf8))
                case "folder":
                    if let id = m.createFolder() {
                        m.renameFolder(id, arg)
                    }
                case "move" where p.count > 2:
                    let f = m.assetFolders.first { $0.name == p[2] }
                    m.moveAsset(arg, to: f?.id ?? "")
                // "movename:<asset name>:<folder name>": by its name.
                case "movename" where p.count > 2:
                    let f = m.assetFolders.first { $0.name == p[2] }
                    if let a = m.assets.first(where: { $0.name == arg }) {
                        m.moveAsset(a.id, to: f?.id ?? "")
                    }
                // The prompt's row emptied; a FOLDER dropped on it
                // ("rowfolder:<folder name>", through the row's own
                // drop), printing the row and what was said.
                case "clearrow":
                    m.promptAttachments = []
                case "rowfolder":
                    let f = m.assetFolders.first { $0.name == arg }
                    let pb = NSPasteboard(name: .init(
                        "valtz-snapshot-\(UUID().uuidString)"))
                    pb.clearContents()
                    pb.setString(AppModel.folderPrefix + (f?.id ?? ""),
                                 forType: .string)
                    print("snapshot: rowfolder-holds " + m.assets
                        .filter { $0.folder == f?.id }
                        .map { "\($0.name):\($0.kind):\($0.isHidden):\($0.op ?? "-")" }
                        .joined(separator: ",")
                        .replacingOccurrences(of: " ", with: "_"))
                    let took = PromptRowDrop(model: m).take(pb)
                    pb.releaseGlobally()
                    try? await Task.sleep(for: .milliseconds(400))
                    let row = m.promptAttachments.map {
                        m.rowItemName($0) + ":" + $0.kind
                    }.joined(separator: ",")
                    print("snapshot: rowfolder \(arg) took=\(took) modality=\(m.activeModality.rawValue) edit=\(m.editModel) refs=\(m.videoReferenceModel) row=\(row.replacingOccurrences(of: " ", with: "_")) notice=\((m.banner ?? "-").replacingOccurrences(of: " ", with: "_"))")
                // "rename:<id>:<name>"; "renaming:<id>" its field
                // open, as the row's Rename opens it.
                case "rename" where p.count > 2:
                    m.renameAsset(arg, p[2...].joined(separator: ":"))
                case "renaming": m.renamingAsset = arg
                // "fold:<folder name>" -- folded, or open again.
                case "fold":
                    if let f = m.assetFolders.first(where: {
                        $0.name == arg }) {
                        m.toggleFolder(f.id)
                    }
                // "grid:on|off" the panel's thumbnails or list;
                // "open:<folder name>" a folder opened in the
                // thumbnails, "root" the path bar's Assets.
                case "grid": m.assetsGrid = arg == "on"
                // "tileplay:<asset name>" a thumbnail's play / pause,
                // as its button; "tileclick:x,y" a click posted to
                // the window (points from its top left), "tileclick:
                // in" one in the playing tile's middle; "tilestate"
                // -- each printing the tile player's state.
                case "tileplay", "tileclick", "tilestate":
                    let tp = m.tilePlayer
                    // The thumbnails in sight first: this hook runs
                    // before the inspector's own.
                    if !m.inspectorOpen || m.inspectorTab != .assets {
                        m.inspectorOpen = true
                        m.revealInspector(.assets)
                        try? await Task.sleep(for: .seconds(1))
                    }
                    if p[0] == "tileplay",
                       let a = m.listedAssets.first(where: {
                           $0.name == arg }), let url = a.url {
                        tp.toggle(a.id, url: url)
                    } else if p[0] == "tileclick" {
                        let xy = arg == "in"
                            ? tp.tileFrame().map { [$0.midX, $0.midY] }
                            : arg.split(separator: ",")
                                .compactMap { Double($0) }
                        if let xy, xy.count == 2 {
                            Self.postClick(x: xy[0], y: xy[1])
                        }
                    }
                    try? await Task.sleep(for: .milliseconds(700))
                    let name = tp.asset.flatMap { m.asset(id: $0)?.name }
                    let at = tp.player.map {
                        String(format: "%.2f", $0.currentTime().seconds)
                    } ?? "-"
                    let f = tp.tileFrame().map {
                        "\(Int($0.minX)),\(Int($0.minY)),\(Int($0.width))x\(Int($0.height))"
                    } ?? "-"
                    print("snapshot: tile-play \(step) asset=\((name ?? "-").replacingOccurrences(of: " ", with: "_")) playing=\(tp.playing) at=\(at) progress=\(String(format: "%.2f", tp.progress)) tile=\(f)")
                case "open":
                    m.assetsGridFolder = m.assetFolders.first {
                        $0.name == arg }?.id
                case "root": m.assetsGridFolder = nil
                // "sort:<made|name|kind>[:asc|desc]", "folders:top|
                // mixed" the panel's sort menu -- each printing the
                // order shown.
                case "sort", "folders":
                    var n = m.assetSort
                    if p[0] == "sort" {
                        n.key = AssetSort.Key(rawValue: arg) ?? n.key
                        if p.count > 2 { n.ascending = p[2] == "asc" }
                    } else {
                        n.foldersFirst = arg == "top"
                    }
                    m.setAssetSort(n)
                    let s = m.assetSort
                    let names = m.shownAssetOrder().map { id in
                        m.asset(id: id)?.name ?? ("[" + (m.assetFolders
                            .first { $0.id == id }?.name ?? id) + "]")
                    }
                    print("snapshot: assets-order \(step) sort=\(s.key.rawValue):\(s.ascending ? "asc" : "desc") folders=\(s.foldersFirst ? "top" : "mixed") order=\(names.joined(separator: "|").replacingOccurrences(of: " ", with: "_"))")
                case "remove": m.removeAsset(arg)
                case "remove-stale": m.removeStaleAssets()
                // "filter:<words>" the list's filter field (none:
                // cleared), printing the rows it keeps -- and the
                // folders, `+` held open by it.
                case "filter":
                    m.assetFilter = p.count > 1
                        ? p[1...].joined(separator: ":") : ""
                    try? await Task.sleep(for: .milliseconds(400))
                    let w = AppModel.filterWords(m.assetFilter)
                    let kept = m.listedAssets.filter {
                        w.isEmpty || m.passesAssetFilter($0, words: w)
                    }
                    let folders = m.assetFolders.filter { f in
                        kept.contains { $0.folder == f.id }
                    }.map { $0.name + (m.closedFolders.contains($0.id)
                                       && !w.isEmpty ? "+" : "") }
                    FileHandle.standardError.write(Data(
                        "snapshot: assets-filter query=\(m.assetFilter.replacingOccurrences(of: " ", with: "_")) kept=\(kept.count)/\(m.listedAssets.count) rows=\(kept.map(\.name).joined(separator: "|").replacingOccurrences(of: " ", with: "_")) folders=\(folders.joined(separator: "|").replacingOccurrences(of: " ", with: "_"))\n".utf8))
                default: break
                }
            }
            try? await Task.sleep(for: .milliseconds(800))
        }
        // The inspector's section ("info", "layers"), and layer work on
        // the picture on the stage: "add;source=<asset>;hide=<layer>;
        // select=<layer>;move=<layer>:<by>" ("0" is layer 0).
        if let m = model, let t = env["VALTZ_SNAPSHOT_INSPECTOR_TAB"],
           let tab = InspectorTab(rawValue: t == "history" ? "assets" : t) {
            m.revealInspector(tab)
        }
        // The inspector's left edge's cursor: the REAL pointer warped
        // onto it, then 40 points into the editor, then put back --
        // each printing `snapshot: inspector-edge <step> over= cursor=`.
        if env["VALTZ_SNAPSHOT_INSPECTOR_EDGE"] != nil {
            try? await Task.sleep(for: .seconds(1))
            if let g = EdgeGrip.GripView.shown,
               let w = g.window {
                let saved = CGEvent(source: nil)?.location
                let top = NSScreen.screens.first?.frame.maxY ?? 0
                let r = w.convertToScreen(g.convert(g.bounds, to: nil))
                func say(_ step: String) {
                    let c = NSCursor.current
                    let n = c == .columnResize ? "resize"
                        : c == .arrow ? "arrow" : "other"
                    print("snapshot: inspector-edge \(step) over=\(g.pointerOver) cursor=\(n)")
                }
                for (step, dx) in [("on", 0.0), ("off", -40.0),
                                   ("back", 0.0)] {
                    CGWarpMouseCursorPosition(CGPoint(
                        x: r.midX + dx, y: top - r.midY))
                    try? await Task.sleep(for: .milliseconds(50))
                    if let e = NSEvent.mouseEvent(
                        with: .mouseMoved, location: w.convertPoint(
                            fromScreen: NSPoint(x: r.midX + dx,
                                                y: r.midY)),
                        modifierFlags: [], timestamp: 0,
                        windowNumber: w.windowNumber, context: nil,
                        eventNumber: 0, clickCount: 0, pressure: 0) {
                        NSApp.postEvent(e, atStart: false)
                    }
                    // Onto it: as its area's entry settles it (the
                    // window server's, which a warp does not make);
                    // off it, its watch on the posted move does.
                    if dx == 0 { g.settle() }
                    try? await Task.sleep(for: .milliseconds(300))
                    say(step)
                }
                if let saved { CGWarpMouseCursorPosition(saved) }
            } else {
                print("snapshot: inspector-edge none")
            }
        }
        // Canvas Size applied ("1200x700:tl"; the anchor tl, t,
        // tr, l, c, r, bl, b, br; "own": Own Size) and a clip's
        // Length (frames; 0 its own) -- as the popover and the
        // field set them.
        if let m = model, let spec = env["VALTZ_SNAPSHOT_CANVAS"],
           let a = m.stageStack {
            let p = spec.split(separator: ":").map(String.init)
            let wh = p[0].split(separator: "x").compactMap { Int($0) }
            let anchors = ["tl": (0.0, 0.0), "t": (0.5, 0.0),
                           "tr": (1.0, 0.0), "l": (0.0, 0.5),
                           "c": (0.5, 0.5), "r": (1.0, 0.5),
                           "bl": (0.0, 1.0), "b": (0.5, 1.0),
                           "br": (1.0, 1.0)]
            let (ax, ay) = anchors[p.count > 1 ? p[1] : "c"]
                ?? (0.5, 0.5)
            if spec == "own" {
                m.resetCanvas(a)
            } else if p[0] == "x2" {
                // Canvas Size's ×2: twice the canvas as it is.
                let s = m.canvasSize(of: a)
                m.setCanvas(a, width: s.width * 2, height: s.height * 2,
                            anchorX: ax, anchorY: ay)
            } else if wh.count == 2 {
                m.setCanvas(a, width: wh[0], height: wh[1],
                            anchorX: ax, anchorY: ay)
            }
            try? await Task.sleep(for: .seconds(1.5))
        }
        if let m = model, let f = env["VALTZ_SNAPSHOT_TIMELINE"]
            .flatMap({ Int($0) }), let a = m.stageStack {
            m.setTimeline(a, frames: f)
            try? await Task.sleep(for: .seconds(1.5))
        }
        // Information's popovers: Canvas Size (a timeline's with its
        // frame rate), "audio" the sound's, "intermediate" the format,
        // "color" the colour space.
        if let m = model, let which = env["VALTZ_SNAPSHOT_CANVAS_SIZE"] {
            m.revealInspector(.info)
            try? await Task.sleep(for: .milliseconds(500))
            switch which {
            case "audio": m.showsAudioFormat = true
            case "intermediate": m.showsIntermediate = true
            case "color": m.showsColorSpace = true
            default: m.showsCanvasSize = true
            }
        }
    }
}
