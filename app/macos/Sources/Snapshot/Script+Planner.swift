import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: After the delay: Custom's panel, the planner, Tune's rows, a
// notice, drop views.

extension AppDelegate {
    @MainActor
    func snapshotPlanner(env: [String: String], path: String,
                         delay: Double) async {
        // Custom's panel once every hook has run (the size, the model):
        // whether it scrolls -- the panel's size, its scroll view's
        // visible part and whole content ("snapshot: custom-scroll
        // panel=WxH clip=WxH doc=WxH") -- drawn again as it is now,
        // <snapshot>-custom-final.png, and with
        // VALTZ_SNAPSHOT_TUNE_SCROLL=end scrolled to its end:
        // <snapshot>-custom-end.png.
        if env["VALTZ_SNAPSHOT_FAVOR"] == "custom",
           let shot = env["VALTZ_SNAPSHOT"],
           let pop = NSApp.windows.first(where: {
               $0.isVisible && $0.className.contains("Popover")
           }), let v = pop.contentView {
            try? await Task.sleep(for: .milliseconds(600))
            func scrollViews(_ v: NSView) -> [NSScrollView] {
                ((v as? NSScrollView).map { [$0] } ?? [])
                    + v.subviews.flatMap(scrollViews)
            }
            func draw(_ suffix: String) {
                guard let rep = v.bitmapImageRepForCachingDisplay(
                    in: v.bounds) else { return }
                v.cacheDisplay(in: v.bounds, to: rep)
                try? rep.representation(using: .png, properties: [:])?
                    .write(to: URL(fileURLWithPath: shot
                        .replacingOccurrences(of: ".png", with: suffix)))
            }
            let sv = scrollViews(v).first
            let clip = sv?.contentView.bounds.size ?? .zero
            let doc = sv?.documentView?.frame.size ?? .zero
            FileHandle.standardError.write(Data(
                "snapshot: custom-scroll panel=\(Int(pop.frame.width))x\(Int(pop.frame.height)) clip=\(Int(clip.width))x\(Int(clip.height)) doc=\(Int(doc.width))x\(Int(doc.height))\n".utf8))
            draw("-custom-final.png")
            if env["VALTZ_SNAPSHOT_TUNE_SCROLL"] == "end",
               let sv, let docView = sv.documentView {
                let y = docView.isFlipped
                    ? max(0, doc.height - clip.height) : 0
                sv.contentView.scroll(to: NSPoint(x: 0, y: y))
                sv.reflectScrolledClipView(sv.contentView)
                try? await Task.sleep(for: .milliseconds(400))
                draw("-custom-end.png")
            }
        }
        // VALTZ_SNAPSHOT_TUNE_ROWS="rows;parts:pi_h3;pick:pi_h3:2-dwd;
        // pick:i8_gemm:token" (with VALTZ_SNAPSHOT_FAVOR=custom): Custom's
        // capsule rows as the panel plans them -- `snapshot: tune-rows
        // <group-less list> id:sel=<segment>[/<segments, ! blocked>]` --
        // a method's parts (`snapshot: tune-parts <key> status= parts=
        // <id>:<role>[:<mode>]:<state>,... preselect=`, its popover drawn
        // to <snapshot>-parts-<key>.png by ImageRenderer), and a segment
        // picked as its button picks it (`snapshot: tune-pick <key>:<seg>
        // flags= choices= sel=`).
        // VALTZ_SNAPSHOT_PLANNER="open;op:<json op or [ops]>;
        // select:segment:1|block:<id>|guide:<id>|shot:0|none;build:1;
        // enhance:1;generate:1[:here|member:<id>|split];mode:1:preview|full;
        // stopseg:1;select:camera:1|lighting:1;click:x,y;start;rate:25;wait:<s>;close;
        // words:<text>;fromprompt;untilplan:<s>;gen;openplan:<id>;
        // take:<seg>:<n>; pin:<row place>:<frame>; select:pin:<n>;
        // zoom:fit|<points a frame>;drag:x,y>x2,y2;
        // draw:<file.png>" -- the MULTI-SHOT PLANNER (DESIGN §4aa) driven
        // as its page drives it: the Video card's Multi-shot Planner and
        // its Edit, ops as its timeline sends them, a selection, a
        // segment's buttons, Start; each printing `snapshot: planner
        // <step> on= immersive= plan= length= fps= subjects=<id>:<n blocks>
        // actions=<start>-<end>[+] shots= segments=<id>:<start>-<end>:
        // <runs on>:<p>/<g>/<c>[:<method>][:held] guides= selection=
        // models= error=` (`p` prompt none|built|stale, `g`/`c` a take's;
        // `:preview@672x384` a segment's mode Preview and its size, `:m`
        // its latest take being made -- Stop shown -- `:t3p1` its takes,
        // previews among them).
        if let spec = env["VALTZ_SNAPSHOT_PLANNER"], let m = model {
            let pl = m.planner
            func n(_ s: String) -> Int { Int(s) ?? 0 }
            func seg(_ s: String) -> String? {
                guard let d = pl.doc, let i = Int(s), i >= 1,
                      i <= d.segments.count else { return nil }
                return d.segments[i - 1].id
            }
            for step in spec.split(separator: ";").map(String.init) {
                let a = step.split(separator: ":", maxSplits: 2)
                    .map(String.init)
                if m.planMaking == nil { m.banner = nil }
                switch a.first {
                case "open":
                    m.openPlannerSide()
                    m.editPlan()
                // "pick" the planner chosen in the model menu alone,
                // "shrink" / "expand" the editor, "size:<w>x<h>" and
                // "rate:<n>" as the Resolution rows set them, "compact"
                // the box's size toggle, "card" the generation card.
                case "pick":
                    m.openPlannerSide()
                    m.syncPlannerSide()
                case "shrink":
                    withAnimation(AppModel.motion) { m.exitImmersivePrompt() }
                    try? await Task.sleep(for: .milliseconds(900))
                case "expand":
                    withAnimation(AppModel.motion) { m.enterImmersivePrompt() }
                    try? await Task.sleep(for: .milliseconds(900))
                case "size" where a.count > 1:
                    _ = m.setCustomSize(String(a[1]))
                case "compact": m.togglePromptCompact()
                case "undo":
                    m.undoProject()
                    try? await Task.sleep(for: .milliseconds(500))
                case "attach" where a.count > 1:
                    _ = m.addAssetReferences([m.assets.first {
                        $0.kind == a[1] }?.id].compactMap { $0 })
                    try? await Task.sleep(for: .milliseconds(700))
                case "card":
                    withAnimation(AppModel.motion) {
                        m.openPanel = m.openPanel == .generate ? nil : .generate
                    }
                    try? await Task.sleep(for: .milliseconds(900))
                case "resolution":
                    FileHandle.standardError.write(Data(
                        "snapshot: planner-resolution card=\(m.dimensions.width)x\(m.dimensions.height) custom=\(m.customSize != nil) plan=\(pl.doc.map { "\($0.width)x\($0.height)@\($0.fpsNum)/\($0.fpsDen)" } ?? "-") rate=\(pl.rate) row=\(m.promptAttachments.count)/\(pl.doc?.refs.count ?? -1) compact=\(m.promptCompact) immersive=\(m.promptImmersive) room=\(Int(m.pictureRoom))/\(Int(m.editorRoom))\n".utf8))
                case "op" where a.count > 1:
                    let raw = step.dropFirst(3)
                    let j = try? JSONSerialization.jsonObject(
                        with: Data(raw.utf8))
                    if let one = j as? [String: Any] {
                        pl.edit([one])
                    } else if let many = j as? [[String: Any]] {
                        pl.edit(many)
                    }
                // "pin:<n>:<frame>": the row's n-th picture pinned there,
                // as the track's + pins it.
                case "pin" where a.count > 2:
                    if let d = pl.doc, let i = Int(a[1]), i >= 1,
                       i <= d.refs.count {
                        pl.pin(d.refs[i - 1].asset, at: n(a[2]))
                        try? await Task.sleep(for: .milliseconds(800))
                    }
                // A segment's ATTENTION MAP as its section sets it:
                // "attn:<n>:chunks=3,by=shots,guide=24,opening=16,
                // pins=chunk" (its preset; "attn:<n>:off" dense),
                // "attncell:<n>:<row>,<col>" a cell clicked,
                // "attnedge:<n>:<group>,<frame>" an edge dragged there --
                // each printing `snapshot: planner-attn`.
                case "attn" where a.count > 2,
                     "attncell" where a.count > 2,
                     "attnedge" where a.count > 2:
                    guard let id = seg(a[1]) else { break }
                    let cur = pl.doc?.segments.first { $0.id == id }?
                        .attention
                    if a[0] == "attn" {
                        if a[2] == "off" {
                            pl.edit(["op": "set_segment", "segment": id,
                                     "attention": NSNull()])
                        } else {
                            var op: [String: Any] = [
                                "op": "attention_preset", "segment": id]
                            for kv in a[2].split(separator: ",") {
                                let p = kv.split(separator: "=")
                                    .map(String.init)
                                guard p.count == 2 else { continue }
                                op[p[0]] = Int(p[1]) ?? p[1] as Any
                            }
                            pl.edit(op)
                        }
                    } else if var e = cur {
                        let n = a[2].split(separator: ",")
                            .compactMap { Int($0) }
                        if n.count == 2, a[0] == "attncell",
                           n[0] < e.map.count, n[1] < e.map.count {
                            e.map[n[0]][n[1]].toggle()
                        } else if n.count == 2, a[0] == "attnedge",
                                  n[0] > 0, n[0] < e.groups.count {
                            e.groups[n[0]].start = n[1]
                        }
                        e.edited = true
                        pl.edit(["op": "set_segment", "segment": id,
                                 "attention": e.json])
                    }
                    let now = pl.doc?.segments.first { $0.id == id }?
                        .attention
                    let groups = now.map { at in
                        at.groups.indices.map {
                            "\(at.label($0))@\(at.groups[$0].start)"
                        }.joined(separator: ",")
                    } ?? "-"
                    let map = now.map {
                        $0.map.map { $0.map { $0 ? "1" : "0" }.joined() }
                            .joined(separator: "/")
                    } ?? "-"
                    FileHandle.standardError.write(Data(
                        "snapshot: planner-attn \(step) groups=\(groups) map=\(map) pins=\(now?.pinsFollow == true ? "chunk" : "all") edited=\(now?.edited ?? false) available=\(pl.doc.map { _ in pl.mapsAttention(of: pl.doc!.segments.first { $0.id == id }!) } ?? false) banner=\(m.banner ?? "-")\n".utf8))
                case "select" where a.count > 1:
                    let v = a.count > 2 ? a[2] : ""
                    switch a[1] {
                    case "segment": pl.selection = seg(v).map {
                        .segment($0) }
                    case "block": pl.selection = .block(v)
                    case "action":
                        if let d = pl.doc, let i = Int(v), i >= 1,
                           i <= d.actions.count {
                            pl.selection = .block(d.actions[i - 1].id)
                        }
                    case "camera":
                        if let d = pl.doc, let i = Int(v), i >= 1,
                           i <= d.camera.count {
                            pl.selection = .block(d.camera[i - 1].id)
                        }
                    case "lighting":
                        if let d = pl.doc, let i = Int(v), i >= 1,
                           i <= d.lighting.count {
                            pl.selection = .block(d.lighting[i - 1].id)
                        }
                    case let t where PlanSoundTrack(rawValue: t) != nil:
                        let bs = PlanSoundTrack(rawValue: t)
                            .flatMap { pl.doc?.sound[$0] } ?? []
                        if let i = Int(v), i >= 1, i <= bs.count {
                            pl.selection = .block(bs[i - 1].id)
                        }
                    case "guide": pl.selection = .guide(v)
                    case "pin":
                        if let d = pl.doc, let i = Int(v), i >= 1,
                           i <= d.pins.count {
                            pl.selection = .pin(d.pins[i - 1].id)
                        }
                    case "track": pl.selection = .track(v)
                    case "shot": pl.selection = .shot(n(v))
                    default: pl.selection = nil
                    }
                case "build" where a.count > 1:
                    if let id = seg(a[1]) { pl.buildPrompt(id) }
                case "enhance" where a.count > 1:
                    if let id = seg(a[1]) { pl.enhancePrompt(id) }
                case "generate" where a.count > 1:
                    if let id = seg(a[1]) {
                        pl.generate(id, runOn: a.count > 2 ? a[2] : nil)
                    }
                case "mode" where a.count > 2:
                    if let id = seg(a[1]) {
                        pl.edit(["op": "set_segment", "segment": id,
                                 "mode": a[2]])
                    }
                case "stopseg" where a.count > 1:
                    if let id = seg(a[1]) { pl.stop(id) }
                case "click" where a.count > 1:
                    // A click posted to the window, points from its top
                    // left (a camera preset's chip).
                    let xy = a[1].split(separator: ",").compactMap {
                        Double($0) }
                    if xy.count == 2 { Self.postClick(x: xy[0], y: xy[1]) }
                    try? await Task.sleep(for: .milliseconds(900))
                    pl.reload()
                case "zoom" where a.count > 1:
                    // The timeline's: Fit, with its content's width.
                    if a[1] == "fit" {
                        pl.fitTimeline(width: pl.timelineWidth)
                    } else {
                        pl.zoom = CGFloat(Double(a[1]) ?? 3)
                    }
                case "drag" where a.count > 1:
                    // A drag posted to the window, points from its top left
                    // (the editor's left edge).
                    let p = a[1].split(whereSeparator: { ">,".contains($0) })
                        .compactMap { Double($0) }
                    if p.count == 4 {
                        await Self.postDrag(from: (p[0], p[1]),
                                            to: (p[2], p[3]))
                    }
                    try? await Task.sleep(for: .milliseconds(900))
                case "start":
                    m.start()
                // The Prompt Editor's To Multi-shot Plan (a video prompt,
                // the planner off): pressed -- `snapshot: plan-from-prompt
                // offered= can= making= words=` -- and its agent waited
                // for, at most <s> seconds, the Planner opened on its plan.
                // Gen's screen, and a plan opened by id (its Prompt
                // Editor with it); `take:<seg>:<n>` a take clicked in the
                // Takes row -- `snapshot: planner-gen stage= previewing=
                // players=` after each.
                case "gen":
                    m.showGen()
                case "edit":
                    // Edit's screen, the editor kept.
                    m.leaveGen()
                // "winsize:<w>x<h>": the window resized (the stage column
                // and the card keep their proportion) -- printing
                // `snapshot: editor-size window= stage= card=`.
                case "winsize" where a.count > 1:
                    let z = a[1].split(separator: "x").compactMap {
                        Double($0) }
                    if z.count == 2, let w = m.editorWindow {
                        var f = w.frame
                        f.size = NSSize(width: z[0], height: z[1])
                        w.setFrame(f, display: true)
                    }
                    try? await Task.sleep(for: .milliseconds(900))
                    print("snapshot: editor-size window=\(a[1]) edge=\(EdgeGrip.GripView.editorShown.map { String(Int($0.convert($0.bounds, to: nil).midX)) } ?? "-")")
                // "seamhover:<dx>": the pointer handed to the seam's
                // hairline `dx` points right of the seam (negative: the
                // stage's side) -- `snapshot: seam-hint near=`.
                case "seamhover" where a.count > 1:
                    if let h = SeamHint.HintView.shown, let w = h.window,
                       let dx = Double(a[1]),
                       let ev = NSEvent.mouseEvent(
                           with: .mouseMoved,
                           location: h.convert(NSPoint(
                               x: h.seam + dx, y: h.bounds.midY), to: nil),
                           modifierFlags: [], timestamp: 0,
                           windowNumber: w.windowNumber, context: nil,
                           eventNumber: 0, clickCount: 0, pressure: 0) {
                        h.mouseMoved(with: ev)
                    }
                    try? await Task.sleep(for: .milliseconds(300))
                    print("snapshot: seam-hint near=\(SeamHint.HintView.shown.map { String(format: "%.2f", $0.nearness) } ?? "-")")
                case "editoredge" where a.count > 1:
                    // The editor's left edge dragged `dx` points (right:
                    // a wider stage), or `reset` as its double-click --
                    // `snapshot: editor-edge mode= widths= cursor=`.
                    if let g = EdgeGrip.GripView.editorShown {
                        if a[1] == "reset" {
                            g.reset()
                        } else {
                            g.scriptedDrag(CGFloat(Double(a[1]) ?? 0))
                        }
                    }
                    try? await Task.sleep(for: .milliseconds(500))
                    print("snapshot: editor-edge mode=\(m.genMode ? "gen" : "edit") widths=\(m.editorStageWidths.sorted { $0.key < $1.key }.map { "\($0.key):\($0.value <= 1 ? String(format: "%.3f", $0.value) : String(Int($0.value)))" }.joined(separator: ",")) grip=\(EdgeGrip.GripView.editorShown != nil)")
                // "savelib" / "newplan": the buttons by the plan's name --
                // `snapshot: planner-keep plan= scratch= canSave= empty=
                // tray= library=` (plans alone, `*` scratch).
                case "savelib", "newplan", "keep":
                    if a[0] == "savelib" { pl.saveToLibrary() }
                    if a[0] == "newplan" { pl.startNew() }
                    let names = { (l: [AssetDTO]) in
                        l.filter(m.isPlanAsset).map {
                            "\($0.name)\($0.isScratch ? "*" : ""):\($0.plan?.segments ?? -1)"
                        }.joined(separator: ",")
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: planner-keep plan=\(pl.doc?.name ?? "-") scratch=\(pl.doc?.scratch ?? false) canSave=\(pl.canSaveToLibrary) empty=\(pl.isEmptyPlan) tray=\(names(m.trayItems)) library=\(names(m.libraryItems)) clips=\(m.trayItems.filter { $0.kind == "video" }.count)/\(m.libraryItems.filter { $0.kind == "video" }.count)\n".utf8))
                case "openplan" where a.count > 1:
                    m.openPlan(a[1])
                case "take" where a.count > 2:
                    if let id = seg(a[1]),
                       let s = pl.doc?.segment(id),
                       s.takes.indices.contains(n(a[2]) - 1) {
                        pl.showTake(s.takes[n(a[2]) - 1].asset)
                    }
                    try? await Task.sleep(for: .milliseconds(600))
                case "words" where a.count > 1:
                    // The box's words, put in as from outside.
                    m.setPrompt(String(step.dropFirst(6)))
                    m.promptChanged()
                case "fromprompt":
                    FileHandle.standardError.write(Data(
                        "snapshot: plan-from-prompt offered=\(m.planFromPromptOffered) can=\(m.canPlanFromPrompt) words=\(m.promptWithTags.prefix(60).replacingOccurrences(of: "\n", with: " "))\n".utf8))
                    m.planFromPromptPressed()
                case "untilplan" where a.count > 1:
                    let end = Date().addingTimeInterval(
                        Double(a[1]) ?? 300)
                    while m.planMaking != nil, Date() < end {
                        try? await Task.sleep(for: .milliseconds(500))
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: plan-from-prompt done making=\(m.planMaking ?? "-") tabs=\(m.agentTabs.map(\.skills).joined(separator: ",")) banner=\(m.banner ?? "-")\n".utf8))
                case "rate" where a.count > 1:
                    if let r = PlannerModel.rates.first(where: {
                        $0.label == a[1] }) {
                        pl.rate = r.fps
                        if pl.doc != nil {
                            pl.edit(["op": "set", "fields": ["fps": r.fps]])
                        }
                    }
                case "wait" where a.count > 1:
                    try? await Task.sleep(for: .seconds(Double(a[1]) ?? 1))
                    pl.reload()
                // The playback row: the playhead put, played, paused,
                // stepped, sent to an event (`snapshot: planner ... at=
                // <playhead>@<rate> shown=<take on the stage>:<frame>`).
                case "seek" where a.count > 1:
                    pl.seek(n(a[1]))
                case "play" where a.count > 1:
                    pl.play(Float(a[1]) ?? 1)
                case "pause":
                    pl.pause()
                // "space": Space posted through the app's event path, the
                // keyboard first taken from the timeline (as after a click
                // on the playback row) -- `snapshot: planner-space plan=
                // <rate> stage=<rate>` 0.6 s later.
                // "source:on|off": the playback row's Source switch -- the
                // clip the plan was written from in its takes' place.
                case "source" where a.count > 1:
                    pl.setShowSource(a[1] == "on")
                    try? await Task.sleep(for: .milliseconds(1500))
                    print("snapshot: planner-source on=\(pl.showSource) url=\(pl.sourceURL?.lastPathComponent ?? "-") reel=\(m.planReelShown) parts=\(pl.reel.cut?.parts.map { $0.url.lastPathComponent }.joined(separator: ",") ?? "-") ready=\(pl.reel.ready) at=\(pl.playhead) item=\(String(format: "%.2f", pl.reel.player.currentTime().seconds)) subtitles=\(pl.doc?.subtitles.count ?? 0)")
                case "space":
                    m.editorWindow?.makeFirstResponder(nil)
                    AppDelegate.postSpace(m)
                    try? await Task.sleep(for: .milliseconds(600))
                    print("snapshot: planner-space plan=\(pl.playRate) stage=\(m.videoRate) gen=\(m.genPlayback.playing) reel=\(m.planReelShown ? pl.reel.player.rate : -1)")
                // "edgeheld:<action n>:<start|end>:<frame>:<file.png>": an
                // action's edge held mid-drag at that frame, the timeline
                // drawn, then let go unmoved -- `snapshot: planner-edge
                // line=<frames> snapped=`.
                case "edgeheld" where a.count > 2:
                    let q = step.split(separator: ":").map(String.init)
                    guard q.count == 5, let d = pl.doc, let i = Int(q[1]),
                          i >= 1, i <= d.actions.count,
                          let f = Int(q[3]) else { break }
                    func find(_ v: NSView) -> PlannerTimelineView? {
                        if let t = v as? PlannerTimelineView,
                           t.window != nil, !t.isHidden { return t }
                        for c in v.subviews {
                            if let t = find(c) { return t }
                        }
                        return nil
                    }
                    let b = d.actions[i - 1]
                    let edge = q[2] == "start" ? -1 : 1
                    for w in NSApp.windows {
                        guard let root = w.contentView,
                              let t = find(root) else { continue }
                        t.dragging = PlannerTimelineView.Drag(
                            kind: .actions, id: b.id, edge: edge,
                            start: edge < 0 ? f : b.start,
                            end: edge > 0 ? f : b.end, grab: f,
                            origStart: b.start, origEnd: b.end, moved: true)
                        t.needsDisplay = true
                        try? await Task.sleep(for: .milliseconds(400))
                        AppDelegate.drawWindow(to: q[4])
                        print("snapshot: planner-edge line=\(f) snapped=\(d.segments.contains { $0.start == f || $0.end == f })")
                        t.dragging = nil
                        t.needsDisplay = true
                        break
                    }
                // "reelcheck:<frame>:<seconds>[:<file>]": how smoothly the
                // plan's movie plays (`snapshot: reel frames= passed=
                // longest=<ms>@<frame>`), its frames drawn.
                case "reelcheck" where a.count > 1:
                    pl.seek(n(a[1]))
                    try? await Task.sleep(for: .milliseconds(600))
                    let rest = step.split(separator: ":", maxSplits: 3)
                        .map(String.init)
                    let said = await pl.reel.measure(
                        from: n(a[1]),
                        seconds: rest.count > 2 ? Double(rest[2]) ?? 3 : 3,
                        file: rest.count > 3 ? rest[3] : nil)
                    print("snapshot: reel \(said)")
                // "tab:<i>" a tab of the rail clicked (from 0),
                // "closetab:<i>" its (x), "newtab" the +.
                case "tab" where a.count > 1:
                    withAnimation(AppModel.motion) {
                        m.selectPromptTab(n(a[1]))
                    }
                    try? await Task.sleep(for: .milliseconds(600))
                case "closetab" where a.count > 1:
                    m.requestClosePromptTab(n(a[1]))
                    try? await Task.sleep(for: .milliseconds(600))
                // "capture:sound|camera|off": the References section's
                // recorder or camera as it shows one (no device);
                // "pickref" its (+)'s asset picker.
                case "capture" where a.count > 1:
                    if a[1] == "camera" {
                        m.camera = CameraStateDTO(
                            on: true, name: "MacBook Pro Camera",
                            width: 1920, height: 1080)
                    } else {
                        m.capture = CaptureStateDTO(
                            recording: true, name: "System Audio",
                            seconds: 7.4, level: 0.6)
                    }
                    m.attachCapture = a[1] == "sound" ? .sound
                        : a[1] == "camera" ? .camera : nil
                    try? await Task.sleep(for: .milliseconds(500))
                case "pickref":
                    m.pickingReference = true
                    try? await Task.sleep(for: .milliseconds(1500))
                    // Its popover is a window of its own.
                    for w in NSApp.windows where w.isVisible
                        && String(describing: type(of: w))
                            .contains("Popover") {
                        if let v = w.contentView,
                           let rep = v.bitmapImageRepForCachingDisplay(
                               in: v.bounds) {
                            v.cacheDisplay(in: v.bounds, to: rep)
                            let to = (env["VALTZ_SNAPSHOT"] ?? "/tmp/s.png")
                                .replacingOccurrences(of: ".png",
                                                      with: "-pick.png")
                            try? rep.representation(using: .png,
                                                    properties: [:])?
                                .write(to: URL(fileURLWithPath: to))
                        }
                    }
                    let c = m.referenceChoices("")
                    print("snapshot: pickref tray=\(c.tray.count) library=\(c.library.map(\.name).joined(separator: ",")) found=\(m.referenceChoices("ref1").library.count)")
                // "toggleref:<name>": that asset clicked in the picker.
                case "pickdone": m.pickingReference = false
                case "toggleref" where a.count > 1:
                    if let x = m.assets.first(where: { $0.name == a[1] }) {
                        m.toggleReference(x)
                    }
                    try? await Task.sleep(for: .milliseconds(600))
                case "newtab":
                    m.newPromptTab()
                    try? await Task.sleep(for: .milliseconds(600))
                case "modality" where a.count > 1:
                    if let t = Modality(rawValue: a[1]) { m.setModality(t) }
                    try? await Task.sleep(for: .milliseconds(600))
                case "model" where a.count > 1:
                    m.plannerOn = false
                    m.syncPlannerSide()
                    m.modelChoice = a[1] == "auto" ? "" : a[1]
                    try? await Task.sleep(for: .milliseconds(600))
                // "keep:<seg>:<slot>" / "recall:<seg>:<slot>" the segment's
                // Memory, "set:<seg>:<key>=<number>" a Custom value as its
                // panel sets it: `snapshot: plan-memory plan=<the plan's
                // steps> panel=<the panel's> preference=`.
                case "keepmem" where a.count > 2,
                     "recall" where a.count > 2,
                     "set" where a.count > 2:
                    if let id = seg(a[1]), let s = pl.doc?.segment(id) {
                        if a[0] == "keepmem" { pl.keepMemory(of: s, in: n(a[2])) }
                        if a[0] == "recall" { pl.recallMemory(n(a[2]), into: s) }
                        if a[0] == "set" {
                            let kv = a[2].split(separator: "=").map(String.init)
                            PlanSegmentTuning.shown?.setTuning(
                                kv[0], number: Double(kv.last ?? ""))
                        }
                        try? await Task.sleep(for: .milliseconds(500))
                        let c = pl.doc?.segment(id)?.config
                        print("snapshot: plan-memory \(step) custom=\(c?.custom ?? false) preference=\(c?.preference ?? "-") plan=\(c?.tuning["steps"] ?? "-") panel=\(PlanSegmentTuning.shown?.tuningInfo?.tuning.numbers["steps"] ?? -1)")
                    }
                case "step" where a.count > 1:
                    AudioScrubber.lastFrames = 0
                    pl.step(n(a[1]))
                    try? await Task.sleep(for: .milliseconds(500))
                    print("snapshot: planner-step at=\(pl.playhead) heard=\(AudioScrubber.lastFrames)@\(String(format: "%.3f", AudioScrubber.lastPeak))")
                // "genstage[:<asset>]": the plan's clip (or that asset) put
                // on Gen's stage beneath it
                // (as Write Plan from Gen leaves it), Gen shown.
                case "genstage":
                    m.showGen()
                    if let id = a.count > 1 ? a[1] : pl.doc?.source,
                       !id.isEmpty {
                        m.sendToGenStage(id)
                    }
                    try? await Task.sleep(for: .milliseconds(800))
                    print("snapshot: planner-genstage gen=\(m.genMode) items=\(m.genPlayback.isEmpty ? 0 : 1)")
                case "event" where a.count > 1:
                    pl.event(next: a[1] == "next")
                case "tune" where a.count > 1:
                    // A segment's Custom options open (its Favor Tune).
                    if a[1] == "open", case .segment(let id) = pl.selection {
                        pl.edit(["op": "set_segment", "segment": id,
                                 "custom": true])
                    }
                case "scroll" where a.count > 1:
                    // The planner's page scrolled: "bottom", or points.
                    func find(_ v: NSView) -> PlannerTimelineView? {
                        if let t = v as? PlannerTimelineView { return t }
                        for c in v.subviews {
                            if let t = find(c) { return t }
                        }
                        return nil
                    }
                    for w in NSApp.windows {
                        guard let root = w.contentView,
                              let t = find(root),
                              let sv = t.enclosingScrollView,
                              let doc = sv.documentView else { continue }
                        let room = max(0, doc.frame.height
                                       - sv.contentView.bounds.height)
                        let y = a[1] == "bottom" ? room
                            : min(room, CGFloat(Double(a[1]) ?? 0))
                        sv.contentView.scroll(to: NSPoint(
                            x: 0, y: doc.isFlipped ? y : room - y))
                        sv.reflectScrolledClipView(sv.contentView)
                    }
                case "close":
                    if m.promptImmersive { m.toggleImmersivePrompt() }
                case "draw" where a.count > 1:
                    try? await Task.sleep(for: .milliseconds(500))
                    AppDelegate.drawWindow(to: step.dropFirst(5)
                                               .description)
                default: break
                }
                try? await Task.sleep(for: .milliseconds(300))
                let d = pl.doc
                let subj = (d?.subjects ?? []).map {
                    "\($0.id):\($0.blocks.count)" }.joined(separator: ",")
                let acts = (d?.actions ?? []).map {
                    "\($0.start)-\($0.end)\($0.shot == "append" ? "+" : "")"
                }.joined(separator: ",")
                let shots = (d?.shots ?? []).map { "\($0.start)-\($0.end)" }
                    .joined(separator: ",")
                let segs = (d?.segments ?? []).map { s in
                    "\(s.id):\(s.start)-\(s.end):\(s.runsOn.isEmpty ? "-" : s.runsOn):"
                        + "\(s.promptState)/\(s.generationState)/"
                        + "\(s.continuationState)"
                        + (s.method.isEmpty ? "" : ":\(s.method)")
                        + (s.held ? ":held" : "")
                        + (s.isPreview ? ":preview@\(s.previewWidth)x\(s.previewHeight)" : "")
                        + (s.makingJob != nil ? ":m" : "")
                        + ":t\(s.takes.count)"
                        + "p\(s.takes.filter(\.preview).count)"
                }.joined(separator: ",")
                let guides = (d?.guides ?? []).map {
                    "\($0.id):\($0.kind)@\($0.start)-\($0.end)"
                }.joined(separator: ",")
                let camera = (d?.camera ?? []).map {
                    "\($0.start)-\($0.end):\($0.text.replacingOccurrences(of: " ", with: "_"))"
                }.joined(separator: ",")
                let lighting = (d?.lighting ?? []).map {
                    "\($0.start)-\($0.end):\($0.text.replacingOccurrences(of: " ", with: "_"))"
                }.joined(separator: ",")
                let sound = PlanSoundTrack.allCases.map { t in
                    "\(t.rawValue)=" + (d?.sound[t] ?? []).map {
                        "\($0.start)-\($0.end):\($0.text.replacingOccurrences(of: " ", with: "_"))"
                    }.joined(separator: ",")
                }.joined(separator: " ")
                let sel: String = {
                    switch pl.selection {
                    case .segment(let x): return "segment:\(x)"
                    case .block(let x): return "block:\(x)"
                    case .guide(let x): return "guide:\(x)"
                    case .pin(let x): return "pin:\(x)"
                    case .track(let x): return "track:\(x)"
                    case .shot(let x): return "shot:\(x)"
                    case nil: return "-"
                    }
                }()
                let models = (d?.models ?? []).map {
                    $0.id + ($0.ready ? "" : "!") }.joined(separator: ",")
                if m.genMode {
                    FileHandle.standardError.write(Data(
                        "snapshot: planner-gen stage=\(m.genStageAssets.map { String($0.id.suffix(6)) }.joined(separator: ",")) previewing=\(m.genPlanPreviewing) take=\(m.genPlanTake.map { String($0.suffix(6)) } ?? "-") players=\(m.genPlayback.players.count) time=\(String(format: "%.2f", m.genPlayback.time)) playing=\(m.genPlayback.playing) real=\(m.genPlayback.players.values.map { String(format: "%.2f@%.1f", $0.currentTime().seconds, $0.rate) }.joined(separator: ","))\n".utf8))
                }
                FileHandle.standardError.write(Data(
                    "snapshot: planner \(step.prefix(40)) on=\(m.isPlanner) immersive=\(m.promptImmersive) plan=\(d?.plan ?? "-") length=\(d?.length ?? 0) fps=\(pl.rateLabel) subjects=\(subj.isEmpty ? "-" : subj) actions=\(acts.isEmpty ? "-" : acts) shots=\(shots.isEmpty ? "-" : shots) segments=\(segs.isEmpty ? "-" : segs) guides=\(guides.isEmpty ? "-" : guides) pins=\((d?.pins ?? []).map { "\($0.start):\($0.steps)\($0.reference ? "r" : "")" }.joined(separator: ",")) camera=\(camera.isEmpty ? "-" : camera) lighting=\(lighting.isEmpty ? "-" : lighting) \(sound) selection=\(sel) models=\(models.isEmpty ? "-" : models) at=\(pl.playhead)@\(pl.playRate) shown=\(m.planReelShown ? "reel" : m.viewedAsset.map { String($0.suffix(6)) } ?? "-"):\(m.planReelShown ? String(format: "%.2f", pl.reel.player.currentTime().seconds) : "\(m.videoFrame)")@\(m.planReelShown ? pl.reel.player.rate : m.videoRate) tabs=\(m.promptTabs.enumerated().map { i, t in (i == m.activePromptTab ? "*" : "") + (t.plan != nil ? "plan" : "words") }.joined(separator: ",")) row=\(m.promptAttachments.count) lang=\(m.promptLanguage) zoom=\(String(format: "%.3f", pl.zoom))/\(Int(pl.timelineWidth)) edge=\(EdgeGrip.GripView.editorShown.map { let r = $0.convert($0.bounds, to: nil); return "\(Int(r.midX)),\(Int(($0.window?.contentView?.bounds.height ?? 0) - r.midY))" } ?? "-") stageWidth=\(m.editorStageWidths.map { "\($0.key):\(Int($0.value))" }.joined(separator: ",")) making=\(d?.segments.compactMap(\.makingJob).map { j in "\(m.jobs[j]?.state ?? "-"):\(PlanTakeProgress.fraction(m, j).map { String(format: "%.2f", $0) } ?? "-"):\(m.jobs[j]?.phase?.phase ?? "-")" }.joined(separator: ",") ?? "-") watching=\(m.generationJob.map { m.taskContexts[$0]?.plan == true ? "take" : "other" } ?? "-"):\(m.liveStep)/\(m.liveSteps) clip=\(m.stage.clip?.frames.count ?? 0)f genTake=\(m.genPlanTake.map { String($0.suffix(6)) } ?? "-") clips=\(m.taskClips.values.map { "\($0.frames.count)f@\($0.step)" }.joined(separator: ",")) refused=\(pl.refused.count) notice=\(m.notice?.text ?? "-") error=\(m.banner ?? "-")\n".utf8))
            }
        }
        if let spec = env["VALTZ_SNAPSHOT_TUNE_ROWS"], let m = model {
            func rows() -> [TuneRow] {
                guard let info = m.tuningInfo else { return [] }
                return TuneRows.plan(info.options, info,
                                     past: m.tuningPast != nil)
            }
            func combo(_ k: String) -> TuneCombo? {
                rows().compactMap { r -> TuneCombo? in
                    if case .combo(let c) = r { return c }
                    return nil
                }.first { $0.id == k }
            }
            for step in spec.split(separator: ";").map(String.init) {
                let a = step.split(separator: ":").map(String.init)
                switch a.first {
                case "rows":
                    let line = rows().map { r -> String in
                        switch r {
                        case .option(let o): return o.key
                        case .refiner: return "refiner"
                        case .size(let z):
                            let t = m.tuningInfo?.tuning
                            let d = t.flatMap { t in m.tuningSize.map {
                                t.draftSize(of: $0, align: 32) } }
                            return "size:\(t?.choices[z.by.key] ?? "-")="
                                + "\(d?.width ?? 0)x\(d?.height ?? 0)"
                        case .menu(let w):
                            let items = w.items.map {
                                $0.value + ($0.disabled ? "!" : "")
                            }.joined(separator: "/")
                            let n = w.number.map { "@\($0.key)" } ?? ""
                            return "\(w.id):[\(items)]\(n)"
                        case .combo(let c):
                            let segs = c.segments.map {
                                $0.id + ($0.blocked == nil ? "" : "!")
                            }.joined(separator: "/")
                            return "\(c.id):sel=\(c.selected)[\(segs)]"
                                + (c.parts.isEmpty ? "" : "+parts")
                        }
                    }.joined(separator: " ")
                    FileHandle.standardError.write(Data(
                        "snapshot: tune-rows \(line)\n".utf8))
                case "parts" where a.count > 1:
                    guard let info = m.tuningInfo,
                          let o = info.options.first(where: { $0.key == a[1] })
                    else { continue }
                    let rec = combo(a[1])?.recommended ?? []
                    let st = TuneRows.status(o.parts)
                    let list = o.parts.map {
                        "\($0.id):\($0.role)"
                            + ($0.mode.isEmpty ? "" : ":\($0.mode)")
                            + ":\($0.state)"
                    }.joined(separator: ",")
                    let pre = TuneRows.preselect(o.parts, recommended: rec)
                        .sorted().joined(separator: ",")
                    FileHandle.standardError.write(Data(
                        "snapshot: tune-parts \(a[1]) status=\(st) parts=\(list) preselect=\(pre.isEmpty ? "-" : pre)\n".utf8))
                    if let shot = env["VALTZ_SNAPSHOT"] {
                        let r = ImageRenderer(content: MethodPartsView(
                            title: TuningPanel.title(o), parts: o.parts,
                            recommended: rec, host: m)
                            .background(Color(nsColor: .windowBackgroundColor)))
                        r.scale = 2
                        if let img = r.nsImage,
                           let tiff = img.tiffRepresentation,
                           let rep = NSBitmapImageRep(data: tiff) {
                            try? rep.representation(using: .png,
                                                    properties: [:])?
                                .write(to: URL(fileURLWithPath: shot
                                    .replacingOccurrences(
                                        of: ".png",
                                        with: "-parts-\(a[1]).png")))
                        }
                    }
                // A choice by its value, as a menu row picks it.
                case "menu" where a.count > 2:
                    m.setTuning(a[1], choice: a[2])
                    FileHandle.standardError.write(Data(
                        "snapshot: tune-menu \(a[1]):\(a[2]) now=\(m.tuningInfo?.tuning.choices[a[1]] ?? "-")\n".utf8))
                case "pick" where a.count > 2:
                    guard let c = combo(a[1]),
                          let seg = c.segments.first(where: { $0.id == a[2] })
                    else { continue }
                    if seg.id == "off", seg.flags.isEmpty {
                        m.setTuning(c.master.key, flag: false)
                    } else {
                        m.setTunings(flags: seg.flags, choices: seg.choices,
                                     resets: seg.resets)
                    }
                    let t = m.tuningInfo?.tuning
                    let fl = c.keys.compactMap { k in
                        t?.flags[k].map { "\(k)=\($0)" }
                    }.joined(separator: ",")
                    let ch = c.keys.compactMap { k in
                        t?.choices[k].map { "\(k)=\($0)" }
                    }.joined(separator: ",")
                    FileHandle.standardError.write(Data(
                        "snapshot: tune-pick \(a[1]):\(a[2]) flags=\(fl) choices=\(ch) numbers=\(c.hidden.compactMap { k in t?.numbers[k].map { "\(k)=\($0)" } }.joined(separator: ",")) sel=\(combo(a[1])?.selected ?? "-")\n".utf8))
                default: break
                }
            }
        }
        // VALTZ_SNAPSHOT_NOTICE="error:<words>" (info, warning, error): a
        // notice floated over the composer just before the capture, as
        // AppModel.flash shows one; its frame printed.
        if let spec = env["VALTZ_SNAPSHOT_NOTICE"], let m = model {
            let parts = spec.split(separator: ":", maxSplits: 1)
                .map(String.init)
            let level: Notice.Level = switch parts.first {
            case "error": .error
            case "warning": .warning
            default: .info
            }
            m.flash(parts.count > 1 ? parts[1] : spec, level: level)
            try? await Task.sleep(for: .seconds(3))
            FileHandle.standardError.write(Data(
                "snapshot: notice level=\(parts.first ?? "-") text=\(m.banner ?? "-")\n".utf8))
        }
        // VALTZ_SNAPSHOT_DROP_VIEWS=1: every AppKit view registered
        // for drops, its frame in the window (points from the top
        // left), its types -- beside the Assets list's frame: what
        // AppKit may hand a Finder drag to instead of SwiftUI's view.
        // (=assets: the inspector's Assets shown first.)
        if env["VALTZ_SNAPSHOT_DROP_VIEWS"] == "assets", let m = model {
            m.revealInspector(.assets)
            try? await Task.sleep(for: .seconds(1))
        }
        if env["VALTZ_SNAPSHOT_DROP_VIEWS"] != nil,
           let w = NSApp.windows.first(where: { $0.isVisible }),
           let root = w.contentView?.superview ?? w.contentView {
            let h = root.bounds.height
            func walk(_ v: NSView, _ depth: Int) {
                if !v.registeredDraggedTypes.isEmpty {
                    let r = v.convert(v.bounds, to: nil)
                    let vis = v.convert(v.visibleRect, to: nil)
                    let f = { (r: NSRect) in
                        "\(Int(r.minX)),\(Int(h - r.maxY)) \(Int(r.width))x\(Int(r.height))"
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: drop-view depth=\(depth) \(type(of: v)) frame=\(f(r)) visible=\(f(vis)) hidden=\(v.isHiddenOrHasHiddenAncestor) types=\(v.registeredDraggedTypes.map(\.rawValue).sorted().joined(separator: ","))\n".utf8))
                }
                for sub in v.subviews { walk(sub, depth + 1) }
            }
            walk(root, 0)
            if let host = w.contentView {
                var names: [String] = []
                var k: AnyClass? = object_getClass(host)
                while let c = k, c != NSView.self {
                    var n: UInt32 = 0
                    if let ms = class_copyMethodList(c, &n) {
                        for j in 0..<Int(n) {
                            let m = NSStringFromSelector(
                                method_getName(ms[j]))
                            let l = m.lowercased()
                            if l.contains("drag") || l.contains("hittest") {
                                names.append(m)
                            }
                        }
                        free(ms)
                    }
                    k = class_getSuperclass(c)
                }
                FileHandle.standardError.write(Data(
                    "snapshot: drop-host \(type(of: host)) methods=\(names.joined(separator: ","))\n".utf8))
            }
            let a = model?.assetListFrame ?? .zero
            FileHandle.standardError.write(Data(
                "snapshot: drop-views assetList=\(Int(a.minX)),\(Int(a.minY)) \(Int(a.width))x\(Int(a.height))\n".utf8))
            // VALTZ_SNAPSHOT_FAKE_DROP="<file>@x,y;...": a Finder-like
            // drag of the file (a file URL on its own pasteboard)
            // handed, as AppKit hands one, to the frontmost view
            // registered for drops at that point -- entered, updated,
            // performed -- printing what it said.
            if let spec = env["VALTZ_SNAPSHOT_FAKE_DROP"] {
                for one in spec.split(separator: ";").map(String.init) {
                    // "hover:<file>@x,y": entered and moved, never
                    // dropped -- the capture shows what a drag over
                    // there shows.
                    // "win:...": handed to the view AppKit's own search
                    // finds (the window's), not the one found here.
                    let viaWindow = one.hasPrefix("win:")
                    let spec = viaWindow ? String(one.dropFirst(4)) : one
                    let hover = spec.hasPrefix("hover:")
                    let parts = (hover ? String(spec.dropFirst(6)) : spec)
                        .split(separator: "@").map(String.init)
                    guard parts.count == 2 else { continue }
                    // "x,y<x0,y0": the drag comes in at x0,y0 first.
                    let at = parts[1].split(separator: "<")
                        .map(String.init)
                    let xy = at[0].split(separator: ",")
                        .compactMap { Double($0) }
                    guard xy.count == 2 else { continue }
                    let p = NSPoint(x: xy[0], y: h - xy[1])
                    let from = at.count > 1
                        ? at[1].split(separator: ",").compactMap {
                            Double($0) } : []
                    var hit: NSView?
                    func front(_ v: NSView) {
                        if !v.registeredDraggedTypes.isEmpty,
                           !v.isHiddenOrHasHiddenAncestor,
                           v.convert(v.bounds, to: nil).contains(p) {
                            hit = v
                        }
                        for sub in v.subviews { front(sub) }
                    }
                    front(root)
                    // As AppKit's own search goes: into a view only
                    // where the point is inside it.
                    var inside: NSView?
                    func within(_ v: NSView) {
                        guard !v.isHidden,
                              v.convert(v.bounds, to: nil).contains(p)
                        else { return }
                        if !v.registeredDraggedTypes.isEmpty {
                            inside = v
                        }
                        for sub in v.subviews { within(sub) }
                    }
                    within(root)
                    let before = model?.assets.count ?? 0
                    // What this drop says, alone: `banner=`.
                    model?.banner = nil
                    // "row:<asset name>": a row of the list dragged,
                    // as its drag carries it (text, "valtz-asset:id").
                    let row = parts[0].hasPrefix("row:")
                        ? model?.assets.first(where: {
                            $0.name == String(parts[0].dropFirst(4))
                        }) : nil
                    // "ref:<n>": the prompt row's n-th medium, as its
                    // thumbnail's drag carries it.
                    let ref = parts[0].hasPrefix("ref:")
                        ? Int(parts[0].dropFirst(4)).flatMap { n in
                            model?.promptAttachments.indices
                                .contains(n) == true
                                ? model?.promptAttachments[n].id : nil
                        } : nil
                    // From outside, as a browser or an app drags it:
                    // "data:<file>" its bytes under its type, with a link
                    // naming it (a browser's picture, its promise left
                    // out -- AppKit receives one only in a real drop);
                    // "link:<url>" a link alone; "text:<words>" words.
                    let outside = ["data:", "link:", "text:"].first {
                        parts[0].hasPrefix($0)
                    }
                    // "dock:<file>+<stale>": a Dock stack's drag -- the
                    // file on a pasteboard of its own, the named drag
                    // pasteboard still holding the stale file.
                    let dock = parts[0].hasPrefix("dock:")
                        ? parts[0].dropFirst(5).split(separator: "+")
                            .map { URL(fileURLWithPath: String($0)) }
                        : []
                    let info = dock.count == 2
                        ? FakeDrag(dock: dock[0], stale: dock[1], at: p,
                                   window: w)
                        : ref.map {
                        FakeDrag(text: PromptTextView.referencePrefix
                                     + $0.uuidString,
                                 at: p, window: w)
                    } ?? row.map {
                        FakeDrag(text: AppModel.assetPrefix + $0.id,
                                 at: p, window: w)
                    } ?? outside.map {
                        FakeDrag(outside: $0,
                                 String(parts[0].dropFirst($0.count)),
                                 at: p, window: w)
                    } ?? FakeDrag(
                        file: URL(fileURLWithPath: parts[0]),
                        at: p, window: w)
                    let took = model?.assets.map(\.name) ?? []
                    // Where AppKit itself would hand this drag.
                    let find = NSSelectorFromString("_findDragTargetFrom:")
                    // Coming in elsewhere first, as a real drag crosses
                    // the window to where it is let go: entered there,
                    // moved, and gone on (its exit) -- `crossed=`.
                    var crossed = "-"
                    if from.count == 2, w.responds(to: find) {
                        info.location = NSPoint(x: from[0], y: h - from[1])
                        if let first = w.perform(find, with: info)?
                            .takeUnretainedValue() as? NSView {
                            let d = first as NSDraggingDestination
                            let e = d.draggingEntered?(info) ?? []
                            let u = d.draggingUpdated?(info) ?? []
                            try? await Task.sleep(for: .milliseconds(300))
                            info.location = p
                            d.draggingExited?(info)
                            crossed = "\(type(of: first)):\(e.rawValue)/\(u.rawValue)"
                        }
                        info.location = p
                    }
                    let appkit = w.responds(to: find)
                        ? w.perform(find, with: info)?
                            .takeUnretainedValue() as? NSView
                        : nil
                    if viaWindow { hit = appkit }
                    let entered = hit.map {
                        ($0 as NSDraggingDestination)
                            .draggingEntered?(info) ?? []
                    } ?? []
                    let updated = hit.map {
                        ($0 as NSDraggingDestination)
                            .draggingUpdated?(info) ?? []
                    } ?? []
                    let prepared = !hover && (hit.map {
                        ($0 as NSDraggingDestination)
                            .prepareForDragOperation?(info) ?? true
                    } ?? false)
                    let performed = prepared && (hit.map {
                        ($0 as NSDraggingDestination)
                            .performDragOperation?(info) ?? false
                    } ?? false)
                    if let hit, !hover {
                        (hit as NSDraggingDestination)
                            .concludeDragOperation?(info)
                    }
                    try? await Task.sleep(for: .seconds(3))
                    var rowFolder = "-"
                    if let r = row, let m = model,
                       let now = m.asset(id: r.id) {
                        let fid = now.folder ?? ""
                        rowFolder = fid.isEmpty ? "top"
                            : (m.assetFolders.first { $0.id == fid }?
                                .name ?? fid)
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: fake-drop at=\(parts[1]) crossed=\(crossed) view=\(hit.map { "\(type(of: $0))@\(Int($0.convert($0.bounds, to: nil).minX)),\(Int(h - $0.convert($0.bounds, to: nil).maxY))" } ?? "-") entered=\(entered.rawValue) updated=\(updated.rawValue) performed=\(performed) assets=\(before)>\(model?.assets.count ?? 0) rowFolder=\(rowFolder) came=\((model?.assets.map(\.name) ?? []).filter { !took.contains($0) }.map { $0.replacingOccurrences(of: " ", with: "_") }.joined(separator: "+")) row=\(model?.promptAttachments.map { $0.url.lastPathComponent }.joined(separator: "+") ?? "-") inside=\(inside.map { "\(type(of: $0))" } ?? "-") appkit=\(appkit.map { "\(type(of: $0))@\(Int($0.convert($0.bounds, to: nil).minX)),\(Int(h - $0.convert($0.bounds, to: nil).maxY))" } ?? "-") mentions=\(model?.promptMentions.count ?? 0) genStage=\(model?.genStageAssets.map { $0.name.replacingOccurrences(of: " ", with: "_") }.joined(separator: "+") ?? "-") genTray=\(model?.trayItems.count ?? 0) banner=\(model?.banner ?? "-")\n".utf8))
                }
            }
        }
    }
}
