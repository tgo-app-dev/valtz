import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: The task queue's steps (VALTZ_SNAPSHOT_TASKS).

extension AppDelegate {
    @MainActor
    func snapshotTasks(_ m: AppModel, env: [String: String],
                       path: String, delay: Double) async {
        // The TASK QUEUE (DESIGN §3a), in turn: "prompt:<text>",
        // "start", "wait:<s>", "watch:<n>" (the task at T<n>, as a
        // click on its row), "view:<asset id>|newest-image",
        // "active:project", "cancel:<n>", "undo", "compare" (its
        // button), "export:<format>:<file>", "idle:<s>" (until
        // no task is left, at most s), "model:<id>" (the model
        // field; empty: Auto) -- each printing `snapshot: task
        // <step> tasks= watched= stage= downloads=`.
        if let spec = env["VALTZ_SNAPSHOT_TASKS"] {
            var memoryShots = 0
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                switch kv[0] {
                // "prompt:<text>" the box's words; "prompt:video|image|
                // audio|agent" that target's box with the keyboard in
                // it, as View › Video Prompt ... does (⌘1 to ⌘4: a
                // background run's menu items take no key) -- the
                // line's `target=`, `fr=`. One case: a second "prompt"
                // below was never reached.
                case "prompt":
                    if let t = Modality(rawValue: arg) {
                        m.focusPrompt(t)
                    } else {
                        m.setPrompt(arg)
                    }
                case "start": m.start()
                // The project closed while tasks run -- asked
                // (VALTZ_SNAPSHOT_STOP_TASKS), stopped, waited
                // for: "close:open:<pkg>" another opened (as a
                // drop opens one), "close:new" a new anonymous
                // one.
                case "close":
                    if arg.hasPrefix("open:") {
                        m.openDropped(URL(fileURLWithPath:
                            String(arg.dropFirst(5))))
                    } else if arg == "new" {
                        m.newAnonymousProject()
                    }
                // The window drawn now -- the veil while it waits:
                // "draw:<file.png>".
                case "draw":
                    Self.drawWindow(to: arg)
                // The window as the screen shows it, now.
                case "shot":
                    await Self.shootWindow(to: arg)
                case "model": m.modelChoice = arg
                // The generation card's rows, as the env hooks
                // set them before Start: "size:1920x1088",
                // "length:10" (or "100 frames"), "modality:video".
                case "size": m.setCustomSize(arg)
                // Keys typed into what has the keyboard (a field
                // clicked first): "type:1344x768", no Return.
                case "type": Self.sendKeys(m, arg)
                // ⌘A in what has the keyboard (a field clicked).
                case "selectall":
                    (m.editorWindow?.firstResponder as? NSText)?
                        .selectAll(nil)
                case "length":
                    if let n = Int(arg),
                       AppModel.clipLengths.contains(n) {
                        m.clipSeconds = n
                    } else {
                        m.setClipLength(arg)
                    }
                case "modality":
                    if let v = Modality(rawValue: arg) {
                        m.setModality(v)
                    }
                case "wait":
                    try? await Task.sleep(
                        for: .seconds(Double(arg) ?? 1))
                case "watch":
                    if let t = m.tasks.first(where: {
                        $0.position == Int(arg) }) {
                        m.showTask(t.job)
                    }
                case "view":
                    let a = arg == "newest-image"
                        ? m.assets.filter { $0.kind == "image"
                            && $0.head > 0 && $0.op != "project" }
                            .max { $0.created < $1.created }
                        : m.asset(id: arg)
                    if let a { m.viewAsset(a) }
                case "active":
                    if let a = m.projectViews.first { m.setActive(a) }
                // The viewing ended, as Escape or a click away ends
                // it: the active composition back.
                case "unview":
                    m.endViewing()
                // A temporary preview's ⓧ (a viewed asset, a task's
                // preview over the stage); the timeline moved to a
                // frame, as a click on it moves it.
                case "closepreview":
                    m.endTemporaryPreview()
                // "pdrag:x,y>x2,y2": a drag posted to the window (an
                // AppKit view's own handling sees it: the timeline's
                // top edge), printing `snapshot: pdrag ... rows=`.
                case "pdrag":
                    let ends = arg.split(separator: ">").map {
                        $0.split(separator: ",").compactMap { Double($0) }
                    }
                    if ends.count == 2, ends[0].count == 2,
                       ends[1].count == 2 {
                        await Self.postDrag(from: (ends[0][0], ends[0][1]),
                                            to: (ends[1][0], ends[1][1]))
                        try? await Task.sleep(for: .milliseconds(500))
                        FileHandle.standardError.write(Data(
                            "snapshot: pdrag \(arg) rows=\(m.timelineRows)\n".utf8))
                    }
                case "tlseek":
                    m.timelineSeek(Int(arg) ?? 0)
                case "cancel":
                    if let t = m.tasks.first(where: {
                        $0.position == Int(arg) }) {
                        m.cancel(job: t.job)
                    }
                // File › Insert Valtz Mark, as its menu item; waited
                // for, then printed: what the stage holds, the layers,
                // the assets listed (the mark's hidden).
                case "insertmark":
                    m.insertValtzMark()
                    for _ in 0..<200 where m.insertingMark {
                        try? await Task.sleep(for: .milliseconds(50))
                    }
                    let stage = m.stageStack
                    print("snapshot: insertmark stage="
                          + "\(stage?.name ?? "-"):\(stage?.assetClass ?? "-")"
                          + " layers=\(stage?.layers?.count ?? 0)"
                          + " listed=\(m.listedAssets.count)"
                          + " hidden=\(m.assets.filter(\.isHidden).count)"
                          + " selected=\(m.activeLayer)"
                          + " banner=\(m.banner ?? "-")")
                case "undo": m.undoProject()
                // "click:x,y": a click posted to the window, points
                // from its top left (a card's button, say);
                // "click:x,y@150" held 150 ms, as a hand's is --
                // what the press starts has run by the release.
                // "panel:<card>" a tray card opened as its header
                // opens it (adjust, color, grade, crop, trim, audio,
                // generate; none: shut) -- the headers scrolled to it.
                case "panel":
                    withAnimation(AppModel.motion) {
                        m.openPanel = ComposerPanel.allCases.first {
                            "\($0)" == arg
                        }
                    }
                case "click":
                    let held = arg.split(separator: "@")
                    let xy = (held.first ?? "").split(separator: ",")
                        .compactMap { Double($0) }
                    if xy.count == 2, held.count == 2,
                       let ms = Int(held[1]) {
                        await Self.postClick(x: xy[0], y: xy[1],
                                             holding: ms)
                    } else if xy.count == 2 {
                        Self.postClick(x: xy[0], y: xy[1])
                    }
                // "replan:<n>@<ms>": the stage's stack plan made
                // again n times, ms apart, as an agent's steps made
                // it -- the player playing, or not -- printed as
                // `snapshot: replan plans= drawn= skipped= at=<the
                // newest frame drawn, before>after, s> frame=<the
                // player's, before>after> rate=`: whether the picture
                // moved on with the sound.
                case "replan":
                    let nm = arg.split(separator: "@")
                    let n = Int(nm.first ?? "") ?? 10
                    let ms = nm.count > 1 ? Int(nm[1]) ?? 500 : 500
                    let box = StackBox.shown
                    let c0 = box?.counts ?? (drawn: 0, skipped: 0)
                    let at0 = box?.lastDrawnAt ?? -1
                    let f0 = m.videoFrame
                    let made0 = m.stackPlanStats.made
                    for _ in 0..<n {
                        m.refreshStackPlan()
                        try? await Task.sleep(for: .milliseconds(ms))
                    }
                    let c1 = box?.counts ?? (drawn: 0, skipped: 0)
                    let at1 = box?.lastDrawnAt ?? -1
                    FileHandle.standardError.write(Data(String(
                        format: "snapshot: replan plans=%d drawn=%d skipped=%d at=%.2f>%.2f frame=%d>%d rate=%.1f\n",
                        m.stackPlanStats.made - made0,
                        c1.drawn - c0.drawn, c1.skipped - c0.skipped,
                        at0, at1, f0, m.videoFrame,
                        VideoPlayerView.shownPlayer?.rate ?? -1)
                        .utf8))
                // "hintclick:<key>": a click held 150 ms on the
                // button whose ⌘? label is <key> ("Space", "⌘←"),
                // wherever it lies -- printed as `snapshot:
                // hintclick key= at=`, "-" when none shows.
                case "hintclick":
                    let r = ShortcutHints.shared.place(of: arg)
                    if let r {
                        await Self.postClick(x: r.midX, y: r.midY,
                                             holding: 150)
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: hintclick key=\(arg) at=\(r.map { "\(Int($0.midX)),\(Int($0.midY))" } ?? "-") chain=\(r.map { Self.hitChain(x: $0.midX, y: $0.midY) } ?? "-")\n".utf8))
                // "scrub:<0...1>": a click held 150 ms on the stage's
                // scrubber, that far along its track -- printed as
                // `snapshot: scrub at= chain=`.
                case "scrub":
                    var at = "-"
                    if let v = ScrubberNSView.shown, let w = v.window,
                       let host = w.contentView,
                       let f = Double(arg) {
                        let r = v.convert(v.bounds, to: host)
                        let y = host.isFlipped ? r.midY
                            : host.bounds.height - r.midY
                        let x = r.minX + 4.5 + (r.width - 9) * f
                        at = "\(Int(x)),\(Int(y)) chain=\(Self.hitChain(x: x, y: y))"
                        await Self.postClick(x: x, y: y, holding: 150)
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: scrub \(arg) at=\(at)\n".utf8))
                // "key:left|right|cleft|cright|sleft|sright|home|
                // end|space": a key posted through the app's event
                // path (⌘ "c", ⇧ "s") -- the stage's transport keys.
                case "key" where arg == "space":
                    Self.postSpace(m)
                case "key":
                    let name = arg.drop(while: { "cs".contains($0) })
                    let pre = arg.prefix(arg.count - name.count)
                    let keys: [Substring: (UInt16, Unicode.Scalar)] = [
                        "left": (123, "\u{F702}"),
                        "right": (124, "\u{F703}"),
                        "home": (115, "\u{F729}"),
                        "end": (119, "\u{F72B}"),
                        "tab": (48, "\t"),
                        "p": (35, "P"),
                        "t": (17, "T"),
                        "return": (36, "\r"),
                    ]
                    // "tab" (⇧ "stab"): view only toggled where
                    // nothing takes keys (AppModel.viewOnlyKey).
                    // "csp" ⇧⌘P, the prompt (back from the timeline,
                    // the keyboard in it; the Agent's while it is on);
                    // "cst" ⇧⌘T, View › Timeline (a menu's: taken only
                    // in front); "creturn" ⌘↩, Start (the line's
                    // `startFlash=` counting it).
                    var mods: NSEvent.ModifierFlags =
                        ["tab", "p", "t", "return"].contains(name)
                            ? [] : [.function]
                    if name == "left" || name == "right" {
                        mods.insert(.numericPad)
                    }
                    if pre.contains("c") { mods.insert(.command) }
                    if pre.contains("s") { mods.insert(.shift) }
                    if let (code, ch) = keys[name],
                       let w = m.editorWindow,
                       let ev = NSEvent.keyEvent(
                           with: .keyDown, location: .zero,
                           modifierFlags: mods, timestamp: 0,
                           windowNumber: w.windowNumber, context: nil,
                           characters: String(ch),
                           charactersIgnoringModifiers: String(ch),
                           isARepeat: false, keyCode: code) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                // "viewonly:on|off|toggle|eye": VIEW ONLY, as View ›
                // View Only sets it -- "eye" the ☰ column's (the
                // editor shown so).
                // "menukey:<title>": the menu item so titled -- its
                // key, whether it is on and checked.
                case "menukey":
                    func find(_ menu: NSMenu?) -> NSMenuItem? {
                        for it in menu?.items ?? [] {
                            if it.title == arg { return it }
                            if let f = find(it.submenu) { return f }
                        }
                        return nil
                    }
                    let it = find(NSApp.mainMenu)
                    let mk = it.map { i -> String in
                        var k = ""
                        if i.keyEquivalentModifierMask.contains(.shift) {
                            k += "⇧"
                        }
                        if i.keyEquivalentModifierMask.contains(.command) {
                            k += "⌘"
                        }
                        return k + i.keyEquivalent.uppercased()
                    } ?? "-"
                    FileHandle.standardError.write(Data(
                        "snapshot: menukey \(arg) key=\(mk) enabled=\(it?.isEnabled ?? false) on=\(it?.state == .on)\n".utf8))
                // "navhover:<tab id>|settings|none": the navigation
                // bar's tab drawn as under the pointer (a scripted
                // run's moves reach no SwiftUI hover).
                case "navhover":
                    m.navHoverProbe = arg == "none" ? nil : arg
                    FileHandle.standardError.write(Data(
                        "snapshot: navhover \(arg)\n".utf8))
                // "screen:log|atlas|editor": the ☰ column's Log, Atlas
                // or Editor.
                case "screen":
                    if arg == "gen" {
                        m.showGen()
                    } else if let s = AppScreen(rawValue: arg) {
                        m.show(s)
                    }
                // THE GEN SCREEN (DESIGN §10a Gen): "gen:stage:<n>"
                // the tray's n-th tile (from 0) to the stage --
                // "lib:<n>" the library's -- "gen:ref:<n>" to the row,
                // "gen:accept:<n>", "gen:clear" the tray, "gen:shelf:
                // tray|library", "gen:hover:<n>" its capsule shown,
                // "gen:cmd:on|off" ⌘ held, "gen:compare",
                // "gen:mode:<compare mode>", "gen:markup", "gen:play",
                // "gen:clearstage" -- each
                // printing `snapshot: gen <step> tray= library=
                // stage= shelf= compare= markup= offersCompare=
                // tools= making=<tool|gen,...>`.
                case "gen":
                    let parts = arg.split(separator: ":").map(String.init)
                    let n = parts.count > 1 ? Int(parts[1]) ?? 0 : 0
                    let tray = m.trayItems, lib = m.libraryItems
                    let pick = { (l: [AssetDTO]) in
                        n < l.count ? l[n].id : nil }
                    switch parts.first ?? "" {
                    case "stage": pick(tray).map(m.sendToGenStage)
                    case "lib": pick(lib).map(m.sendToGenStage)
                    case "ref": pick(tray).map(m.sendToGenRow)
                    case "libref": pick(lib).map(m.sendToGenRow)
                    case "accept": pick(tray).map(m.acceptScratch)
                    // "gen:drop:<n>": the tray tile's trash;
                    // "gen:reject:<n>" the stage's n-th item's trash.
                    case "drop": pick(tray).map(m.dropScratch)
                    // "gen:take:<file>": a file dropped on the tray.
                    case "take":
                        let i = DroppedMedia.Intake()
                        i.files = [URL(fileURLWithPath: String(
                            arg.dropFirst("take:".count)))]
                        m.takeIntoTray(i)
                    case "reject":
                        let st = m.genStage
                        if n < st.count { m.dropScratch(st[n]) }
                    // "gen:prompts:on|off": the tray's prompts;
                    // "gen:loadprompt:<n>" the n-th one into the box,
                    // "gen:loadoriginal:<n>" the words before it.
                    case "prompts":
                        m.genTrayPrompts = parts.count < 2
                            || parts[1] != "off"
                    case "loadprompt", "loadoriginal":
                        let l = m.trayPrompts
                        if n < l.count {
                            if parts[0] == "loadprompt" {
                                m.usePrompt(l[n].prompt)
                            } else if let o = l[n].original {
                                m.usePrompt(o)
                            }
                        }
                    case "clear": m.clearScratchTray()
                    // "gen:save": File › Save; "gen:files" each tray
                    // item's file and whether it is there.
                    case "save": m.saveDocument()
                    case "saveas":
                        m.save(as: URL(fileURLWithPath: String(
                            arg.dropFirst("saveas:".count))))
                    case "files":
                        let fm = FileManager.default
                        let l = m.trayItems.map { a -> String in
                            let p = a.path ?? "-"
                            return "\(a.name)=\(fm.fileExists(atPath: p) ? "ok" : "GONE"):\(a.missing ?? "-")"
                        }
                        print("snapshot: gen-files \(l.joined(separator: ","))")
                    case "shelf":
                        m.setGenShelf(parts.count > 1
                                      && parts[1] == "library"
                                      ? .library : .tray)
                    case "hover": m.genHoverShown = pick(
                        m.genShelf == .tray ? tray : lib)
                    case "compare": m.toggleGenCompare()
                    // "gen:mode:<a|b|sideBySide|stacked|wipe|
                    // wipeHorizontal|difference>": the compare's bar;
                    // "gen:mode:parallel|serial": Start's menu's Mode
                    // (one case: a second "mode" below was never
                    // reached).
                    case "mode":
                        if parts.count > 1,
                           let md = CompareMode(rawValue: parts[1]) {
                            m.setGenCompareMode(md)
                        } else {
                            m.setBatchMode(parts.count > 1 ? parts[1] : "")
                        }
                    // "gen:grab", "gen:interp", "gen:sr:<model|auto>:
                    // <scale>", "gen:srpanel": the stage's one item's
                    // tools -- Super Resolution's popover opened.
                    case "grab": m.genGrabFrame()
                    case "interp": m.genInterpolate()
                    // "gen:writeplan": its Write Plan (DESIGN §4ab) --
                    // asked; ASSETS' "planvideo:" waits for one.
                    case "writeplan":
                        let offered = m.genToolAsset?.kind == "video"
                        m.genWritePlan()
                        FileHandle.standardError.write(Data(
                            "snapshot: gen-writeplan offered=\(offered) asked=\(!m.videoPlanRuns.isEmpty) clip=\(m.genToolAsset?.name.replacingOccurrences(of: " ", with: "_") ?? "-")\n".utf8))
                    // "gen:continue:through|cleaned|latent:<s>|ref:
                    // <s>": Continue's menu item; "gen:continuemenu"
                    // its items printed (`snapshot: gen-continue`).
                    case "continue":
                        let how = parts.count > 1 ? parts[1] : "ref"
                        let secs = parts.count > 2
                            ? Int(parts[2]) ?? 0 : 0
                        let method: AppModel.ContinueMethod =
                            switch how {
                            case "through": .through
                            case "cleaned": .cleaned
                            case "latent": .latents
                            default: .reference
                            }
                        m.genContinue(seconds: secs, method: method)
                    case "continuemenu":
                        let o = m.genContinueOptions
                        FileHandle.standardError.write(Data(
                            "snapshot: gen-continue offered=\(m.genContinuable?.name.replacingOccurrences(of: " ", with: "_") ?? "-") through=\(o.through.map { "\($0.frames)@\($0.model.replacingOccurrences(of: " ", with: "_"))\($0.cleans ? "+clean" : "")" } ?? "-") latent=\(o.latentGuides.map { String($0.asked) }.joined(separator: ",")) ref=\(o.guides.map { "\($0.asked):\($0.frames)" }.joined(separator: ",")) tray=\(m.trayItems.map { "\($0.isComposition ? "T" : String($0.kind.prefix(1))):\($0.name.prefix(24).replacingOccurrences(of: " ", with: "_"))" }.joined(separator: ","))\n".utf8))
                    // "gen:sep" / "gen:sep:lead": a sound's
                    // separations.
                    case "sep":
                        m.genSeparate(parts.count > 1
                                      && parts[1] == "lead"
                                      ? "separate-lead" : "separate")
                    case "sr":
                        let a = m.genToolAsset?.kind ?? "image"
                        let id = parts.count > 1 && parts[1] != "auto"
                            ? parts[1]
                            : m.genDefaultUpscaler(for: a) ?? ""
                        m.genSuperResolution(
                            model: id,
                            scale: parts.count > 2
                                ? Double(parts[2]) ?? 2 : 2)
                    case "srpanel": m.genResolveOpen = true
                    // GUIDE EXTRACTION (DESIGN §4e Guides):
                    // "gen:guidepanel[:depth|pose|edges]" its popover
                    // opened on that kind, printing `snapshot:
                    // gen-guide kind= models= runs=`;
                    // "gen:guide:<depth|pose>:<model|auto>[:k=v,...]"
                    // Extract as its panel sends it.
                    case "guidepanel":
                        if parts.count > 1,
                           let k = GuideKind(rawValue: parts[1]) {
                            m.genGuideKind = k
                        }
                        m.genGuideOpen = true
                        let k = m.genGuideKind
                        FileHandle.standardError.write(Data(
                            "snapshot: gen-guide kind=\(k.rawValue) models=\(m.genGuideModels(k).map(\.model).joined(separator: ",")) runs=\(m.genGuideRuns(k)) tool=\(m.genToolAsset?.name.replacingOccurrences(of: " ", with: "_") ?? "-")\n".utf8))
                        // Drawn by ImageRenderer to <snapshot>-guide-
                        // <kind>.png: a popover is a window of its own.
                        if let snap = ProcessInfo.processInfo
                            .environment["VALTZ_SNAPSHOT"],
                           let a = m.genToolAsset {
                            let r = ImageRenderer(content:
                                GuideExtractionPanel(model: m, asset: a)
                                {}
                                .background(Color(nsColor:
                                    .windowBackgroundColor)))
                            r.scale = 2
                            if let img = r.nsImage,
                               let tiff = img.tiffRepresentation,
                               let rep = NSBitmapImageRep(data: tiff),
                               let png = rep.representation(
                                   using: .png, properties: [:]) {
                                try? png.write(to: URL(fileURLWithPath:
                                    snap.replacingOccurrences(
                                        of: ".png", with: "")
                                    + "-guide-\(k.rawValue).png"))
                            }
                        }
                    case "guide":
                        let k = parts.count > 1
                            ? GuideKind(rawValue: parts[1]) ?? .depth
                            : .depth
                        let id = parts.count > 2 && parts[2] != "auto"
                            ? parts[2]
                            : m.genGuideModels(k).first?.model ?? ""
                        var o: [String: Any] = [:]
                        if parts.count > 3 {
                            for kv in parts[3].split(separator: ",") {
                                let p = kv.split(separator: "=",
                                                 maxSplits: 1)
                                guard p.count == 2 else { continue }
                                let v = String(p[1])
                                let any: Any = if let i = Int(v) { i }
                                    else if let d = Double(v) { d }
                                    else if v == "true" { true }
                                    else if v == "false" { false }
                                    else { v }
                                o[String(p[0])] = any
                            }
                        }
                        m.genExtractGuide(k, model: id, options: o)
                    // THE CROP: "gen:crop" its row's Crop;
                    // "gen:cropratio:<free|original|43|32|169>",
                    // "gen:croporient:<landscape|portrait>",
                    // "gen:croprect:x,y,w,h" (pixels),
                    // "gen:cropdrag:x0,y0>x1,y1" a drag in pixels as
                    // the pointer's (its grip by where it starts),
                    // "gen:cropok" the tick, "gen:cropcancel" the (x),
                    // "gen:cropfit" Fit.
                    case "crop": m.beginGenCrop()
                    case "cropratio":
                        if parts.count > 1,
                           let r = GenCropRatio(hook: parts[1]) {
                            m.setGenCropRatio(r)
                        }
                    case "croporient":
                        m.turnGenCrop(parts.count > 1
                                      && parts[1] == "portrait"
                                      ? .portrait : .landscape)
                    case "croprect":
                        let v = (parts.count > 1 ? parts[1] : "")
                            .split(separator: ",")
                            .compactMap { Double($0) }
                        if v.count == 4 {
                            m.genCrop?.rect = CGRect(
                                x: v[0], y: v[1], width: v[2],
                                height: v[3])
                        }
                    case "cropdrag":
                        let ends = (parts.count > 1 ? parts[1] : "")
                            .split(separator: ">").map {
                                $0.split(separator: ",")
                                    .compactMap { Double($0) }
                            }
                        if ends.count == 2, ends[0].count == 2,
                           ends[1].count == 2 {
                            m.dragGenCrop(
                                from: CGPoint(x: ends[0][0],
                                              y: ends[0][1]),
                                to: CGPoint(x: ends[1][0],
                                            y: ends[1][1]))
                        }
                    case "cropok":
                        m.genCommitCrop()
                        for _ in 0..<600 where m.genCropBusy {
                            try? await Task.sleep(for: .milliseconds(100))
                        }
                    case "cropcancel": m.endGenCrop()
                    case "cropfit": m.fitGenCrop()
                    // THE TRIM: "gen:trim" its row's Trim;
                    // "gen:seek:<seconds>" the clock there;
                    // "gen:markin", "gen:markout", "gen:prev" |<,
                    // "gen:next" >|, "gen:step:<n>" ◁| |▷ n times,
                    // "gen:trimrate:<fps>" a sound's step rate,
                    // "gen:trimok" the tick, "gen:trimcancel".
                    case "trim": m.beginGenTrim()
                    case "seek":
                        m.genPlayback.seek(parts.count > 1
                                           ? Double(parts[1]) ?? 0 : 0)
                    case "markin": m.markGenTrim(in: true)
                    case "markout": m.markGenTrim(in: false)
                    case "prev": m.genPrevious()
                    case "next": m.genNext()
                    case "step": m.genStep(n)
                    case "trimrate": m.genTrimAudioRate = max(1, n)
                    case "trimok":
                        m.genCommitTrim()
                        for _ in 0..<600 where m.genTrimBusy {
                            try? await Task.sleep(for: .milliseconds(100))
                        }
                    case "trimcancel": m.endGenTrim()
                    // "gen:sizes": each stage item's size and file.
                    case "sizes":
                        let l = m.genStageAssets.map { a in
                            "\(a.info?.frame.w ?? 0)x\(a.info?.frame.h ?? 0)@\(a.url?.path ?? "-")"
                        }.joined(separator: " ")
                        FileHandle.standardError.write(Data(
                            "snapshot: gen-sizes \(l)\n".utf8))
                    // "gen:edit", "gen:asref", "gen:begin", "gen:end":
                    // the stage's picture into the prompt's row;
                    // "gen:row" prints the row and the model chosen.
                    case "edit": m.genEditImage()
                    case "asref": m.genUseAsReference()
                    case "begin": m.genUseAsKeyframe(.first)
                    case "end": m.genUseAsKeyframe(.last)
                    // "gen:audio": the stage's sound the clip is made
                    // to (Use as Audio).
                    case "audio": m.genUseAsAudio()
                    // "gen:charsheet": Character Reference -- the stage's
                    // pictures and a reference sheet's words into the box
                    // (`snapshot: gen-charsheet offered= refs= prompt=`).
                    case "charsheet":
                        let offered = m.genOffersCharacterSheet
                        m.genCharacterSheet()
                        FileHandle.standardError.write(Data(
                            "snapshot: gen-charsheet offered=\(offered) refs=\(m.promptAttachments.count) model=\(m.modelChoice.isEmpty ? "auto" : m.modelChoice) prompt=\(m.prompt.prefix(90).replacingOccurrences(of: "\n", with: " "))\n".utf8))
                    case "row":
                        let row = m.promptAttachments.map { a in
                            "\(m.asset(id: a.asset ?? "")?.name.prefix(12) ?? "?"):\(a.kind)\(a.isBase ? "*" : "")\(m.keyframeRole(a).map { ":" + $0.rawValue } ?? "")\(m.referenceBadge(a).map { "#" + $0 } ?? "")"
                        }.joined(separator: ",")
                        FileHandle.standardError.write(Data(
                            "snapshot: gen-row target=\(m.activeModality.rawValue) model=\(m.modelChoice.isEmpty ? "auto" : m.modelChoice) row=\(row.replacingOccurrences(of: " ", with: "_")) picture=\(m.genStagePicture != nil) markup=\(m.genMarkupOffered)/\(m.genMarkupOnClip) notice=\((m.banner ?? "").prefix(70).replacingOccurrences(of: " ", with: "_"))\n".utf8))
                    case "markup": m.toggleGenMarkup()
                    // "gen:draw:<ops>": the markup toolbar's steps on
                    // the copy, as MARKUP_OPS's ("|"; "~" for the
                    // ";" the task list splits on).
                    case "draw":
                        let ops = arg.dropFirst("draw:".count)
                        for op in ops.split(separator: "|") {
                            await ValtzApp.markupStep(m, String(op)
                                .replacingOccurrences(of: "~",
                                                      with: ";"))
                            try? await Task.sleep(for: .milliseconds(450))
                        }
                    case "play": m.genPlayback.toggle()
                    // "gen:hear:<n|none>": the n-th clip or sound on the
                    // stage heard (the mute popover's numbers), or none.
                    case "hear":
                        let pb = m.genPlayback
                        let sounding = m.genStageAssets.filter {
                            pb.players[$0.id] != nil
                        }
                        let n = parts.count > 1 ? Int(parts[1]) ?? 0 : 0
                        pb.heard = n >= 1 && n <= sounding.count
                            ? sounding[n - 1].id : nil
                    // "gen:soundmenu[:<file.png>|close]": the mute
                    // button's popover opened (or shut), its content
                    // drawn to the file by ImageRenderer -- a popover is
                    // a window of its own.
                    case "soundmenu":
                        let arg2 = parts.count > 1
                            ? parts[1...].joined(separator: ":") : ""
                        m.genPlayback.soundMenuOpen = arg2 != "close"
                        if !arg2.isEmpty, arg2 != "close" {
                            try? await Task.sleep(for: .milliseconds(300))
                            let r = ImageRenderer(content: GenSoundChooser(
                                model: m, playback: m.genPlayback)
                                .background(Color(
                                    nsColor: .windowBackgroundColor)))
                            r.scale = 2
                            if let img = r.nsImage,
                               let tiff = img.tiffRepresentation,
                               let rep = NSBitmapImageRep(data: tiff),
                               let png = rep.representation(
                                   using: .png, properties: [:]) {
                                try? png.write(to: URL(
                                    fileURLWithPath: arg2))
                            }
                        }
                    // "gen:popovers": the popover windows on screen and
                    // the sound menu's flag, sampled six times 0.4 s apart
                    // (a menu that closed itself, or two of them).
                    case "popovers":
                        var seen: [String] = []
                        for _ in 0..<6 {
                            let n = NSApp.windows.filter {
                                $0.isVisible && String(describing:
                                    type(of: $0)).contains("Popover")
                            }.count
                            seen.append("\(n)/\(m.genPlayback.soundMenuOpen ? "open" : "shut")")
                            try? await Task.sleep(for: .milliseconds(400))
                        }
                        print("snapshot: gen-popovers \(seen.joined(separator: " "))")
                    case "clearstage": m.clearGenStage()
                    // "gen:pick:<n>[:cmd|shift|double]": a click on
                    // the front panel's n-th tile, as with that key.
                    case "pick":
                        let l = m.genShelf == .tray ? tray : lib
                        if let id = pick(l) {
                            let how = parts.count > 2 ? parts[2] : ""
                            m.clickGenTile(id, in: l, flags:
                                how == "cmd" ? .command
                                    : how == "shift" ? .shift : [],
                                clicks: how == "double" ? 2 : 1)
                        }
                    // "gen:dragids:<n>": what a drag from that tile
                    // carries (printed).
                    case "dragids":
                        let l = m.genShelf == .tray ? tray : lib
                        if let id = pick(l) {
                            let ids = m.genDragIds(from: id, in: l)
                            FileHandle.standardError.write(Data(
                                "snapshot: gen-drag \(AppModel.assetDrag(ids))\n".utf8))
                        }
                    case "projectmode":
                        FileHandle.standardError.write(Data(
                            "snapshot: gen-mode \(m.projectMode ?? "-")\n".utf8))
                    // A BATCH: "gen:batch:<n>" Start's menu's row at n
                    // and its Batch; "gen:batchstop:<i>" the stage's
                    // i-th picture stopped; "gen:menu" Start's menu
                    // open (its arrow), "gen:menuclose" shut;
                    // "gen:screen:<file>" the screen round the window
                    // captured (a menu is a window of its own).
                    case "count": m.setBatchCount(n)
                    case "seeds": m.setBatchSeeds(parts.count > 1
                                                  ? parts[1] : "")
                    case "batch":
                        m.setBatchCount(n)
                        m.startBatch(on: .init(kind: .here))
                    // "gen:startsplit": Start On › Split (the
                    // paired Mac's half, or refused).
                    case "startsplit":
                        m.startBatch(on: .init(kind: .split))
                    case "batchstop":
                        if n < m.genStage.count {
                            m.stopBatchPicture(m.genStage[n])
                        }
                    // "gen:menushot:<file>": Start's menu opened, the
                    // screen round the window captured a moment later
                    // and the menu shut -- from a timer of the menu's
                    // own run loop mode: nothing else runs while a menu
                    // tracks.
                    case "menushot":
                        let f = String(arg.dropFirst("menushot:".count))
                        if let v = StartMenu.anchorView,
                           let w = m.editorWindow {
                            let t = Timer(timeInterval: 1.2,
                                          repeats: false) { _ in
                                MainActor.assumeIsolated {
                                    AppDelegate.shootWithMenu(
                                        w.windowNumber, to: f)
                                    m.startMenuOpen?.cancelTracking()
                                }
                            }
                            RunLoop.main.add(t, forMode: .common)
                            let lead = (v as? StartArrow.Catcher)?
                                .lead ?? 0
                            StartMenu.pop(m, from: v, lead: lead)
                        }
                    default: break
                    }
                    try? await Task.sleep(for: .milliseconds(400))
                    FileHandle.standardError.write(Data(
                        "snapshot: gen \(arg) tray=\(m.trayItems.map { "\($0.kind.prefix(1))\($0.isScratch ? "" : "+")" }.joined(separator: ",")) library=\(m.libraryItems.count) stage=\(m.genStage.count)/\(m.genStageAssets.count) picked=\(m.genSelection.count) running=\(m.runningBatchAssets.count) shelf=\(m.genShelf.rawValue) compare=\(m.genCompare) markup=\(m.genMarkupCopy != nil) playing=\(m.genPlayback.playing) clipsMuted=\(m.genPlayback.clipsMuted) heard=\(m.genPlayback.heard.map { h in m.genStageAssets.filter { m.genPlayback.players[$0.id] != nil }.firstIndex { $0.id == h }.map { String($0 + 1) } ?? "?" } ?? "-") silent=\(m.genPlayback.silent) muted=\(m.genStageAssets.compactMap { a in m.genPlayback.players[a.id].map { $0.isMuted ? "m" : "S" } }.joined()) menu=\(m.genPlayback.soundMenuOpen) at=\(String(format: "%.2f", m.genPlayback.time))/\(String(format: "%.2f", m.genPlayback.duration)) zoom=\(m.genZoomable ? (m.genZoom.map { String(format: "%.2f", $0) } ?? "fit") + "@" + String(format: "%.2f", m.genFitZoom) + "+" + String(format: "%.0f,%.0f", m.genPan.width, m.genPan.height) : "-") batch=\(m.batchCount)/\(m.batchSeeds)/\(m.batchMode) previews=\(m.batchPreviews.count) clips=\(m.taskClips.values.map { "\($0.frames.count)f@\($0.step)" }.joined(separator: ",")) prompts=\(m.trayPrompts.map { "\($0.original != nil ? "e" : "p")\($0.made)" }.joined(separator: ",")) box=\(m.prompt.prefix(40).replacingOccurrences(of: " ", with: "_")) tasks=\(m.tasks.map { "\($0.badge):\($0.state)" }.joined(separator: ",")) notice=\((m.banner ?? "").prefix(60).replacingOccurrences(of: " ", with: "_")) stopped=\(m.batchStopped.count) offersCompare=\(m.genOffersCompare) tools=\(m.genToolAsset != nil) trim=\(m.genTrimShown.map { t in "\(t.markIn.map(String.init) ?? "-")-\(t.markOut.map(String.init) ?? "-")/\(t.length)@\(t.rate.num)/\(t.rate.den):\(m.genTrimAudioRate)" } ?? "-") crop=\(m.genCropShown.map { c in let o = c.output; return "\(Int(c.rect.minX)),\(Int(c.rect.minY)),\(Int(c.rect.width))x\(Int(c.rect.height)):\(c.ratio.rawValue):\(c.shownOrientation.rawValue):\(Int(o.width))x\(Int(o.height))" } ?? "-") stageKinds=\(m.genStageAssets.map { $0.isComposition ? "T" : String($0.kind.prefix(1)) }.joined()) played=\(m.genPlayback.players.count) row=\(m.promptAttachments.map { "\($0.kind.prefix(1))\($0.continues ? ">" : "")\($0.through ? "T" : $0.fromLatents ? "L" : "")" }.joined(separator: ",")) model=\(m.modelChoice) making=\(m.genStageAssets.filter { !$0.isMade }.map { m.genStagePlaceholderSource[$0.id] != nil ? "tool" : "gen" }.joined(separator: ",")) mode=\(m.genMode) targets=\(m.modalities.map(\.rawValue).joined(separator: ","))\n".utf8))
                case "viewonly":
                    switch arg {
                    case "eye": m.showViewOnly()
                    case "toggle": m.toggleViewOnly()
                    default: m.setViewOnly(arg == "on")
                    }
                // Valtz hidden (Hide Valtz, ⌘H) and shown again,
                // the keyboard left where it is: a task landing
                // while its window is out of sight.
                // "audiotrack:<n>|cancel|state": the import's audio-track
                // card answered (n from 0), or only read -- printing
                // `snapshot: audio-track asked=<file> tracks= answered=`.
                case "audiotrack":
                    let asked = m.audioTrackAsk
                    let tracks = asked?.tracks.map {
                        AudioTrackChooser.name($0) + "/"
                            + AudioTrackChooser.detail($0)
                    }.joined(separator: "|") ?? "-"
                    if asked != nil, arg != "state" {
                        m.answerAudioTrack(arg == "cancel" ? nil : Int(arg))
                    }
                    print("snapshot: audio-track asked=\(asked?.file.lastPathComponent ?? "-") tracks=\(tracks) answered=\(arg == "state" ? "-" : arg)")
                case "hide": NSApp.hide(nil)
                case "unhide": NSApp.unhideWithoutActivation()
                // "memory:<s>": RAM's popover opened while the task
                // runs, read for s seconds, printed and drawn to
                // <snapshot>-memory-<n>.png -- what each model holds
                // by use as it works.
                case "memory":
                    memoryShots += 1
                    await Self.snapshotMemory(
                        m, seconds: Double(arg) ?? 3,
                        to: (path as NSString).deletingPathExtension
                            + "-memory-\(memoryShots).png")
                    m.memoryPopoverOpen = false
                // "timeline:open|close": View › Timeline, between
                // the other steps.
                case "timeline": m.showTimeline(arg == "open")
                // "editor": into the Prompt Editor, or back out of it
                // (its small stage a player of its own).
                case "editor":
                    withAnimation(AppModel.motion) {
                        m.toggleImmersivePrompt()
                    }
                // "reffocus:<n>": the row's n-th item clicked, as its
                // thumbnail is -- the stage previews it (or lets it go).
                case "reffocus":
                    let n = Int(arg) ?? 0
                    if n < m.promptAttachments.count {
                        m.toggleReferenceFocus(m.promptAttachments[n].id)
                    }
                    print("snapshot: reffocus \(n) focused=\(m.focusedReference.map { _ in "on" } ?? "-") genMode=\(m.genMode) stageVisible=\(m.stageVisible) genStage=\(m.genStageShown)")
                // "land:<asset id>|newest-video|newest-image": that
                // asset landing as a result does, not watched -- a
                // new layer of the active composition, then what
                // a landing does (AppModel.landed; each step's
                // `landing=`).
                case "land":
                    let a = arg.hasPrefix("newest-")
                        ? m.assets.filter {
                            $0.kind == arg.dropFirst(7)
                                && $0.head > 0 && !$0.isComposition
                          }.max { $0.created < $1.created }?.id
                        : arg
                    if let a { m.snapshotLand(a) }
                // The model field's pop-up (the generation card's,
                // open): its items, `+` the one shown -- `snapshot:
                // modelmenu items=Auto_(…)+|-|…|Add_Model…` -- and
                // `modelmenu:add` its Add Model… picked as a click
                // picks it (Settings › Capabilities then, the field
                // still on its model).
                case "modelmenu":
                    var found: NSPopUpButton?
                    for w in NSApp.windows where w.isVisible {
                        guard let root = w.contentView else { continue }
                        var queue: [NSView] = [root]
                        while !queue.isEmpty, found == nil {
                            let v = queue.removeFirst()
                            if let b = v as? NSPopUpButton,
                               b.menu?.items.contains(where: {
                                   ($0.representedObject as? String)
                                       == ModelPicker.addModelTag
                               }) == true {
                                found = b
                            }
                            queue += v.subviews
                        }
                    }
                    let list = { (b: NSPopUpButton) -> String in
                        (b.menu?.items ?? []).enumerated().map {
                            $1.isSeparatorItem ? "-"
                                : $1.title.replacingOccurrences(
                                    of: " ", with: "_")
                                  + ($0 == b.indexOfSelectedItem
                                     ? "+" : "")
                        }.joined(separator: "|")
                    }
                    guard let b = found else {
                        FileHandle.standardError.write(Data(
                            "snapshot: modelmenu none\n".utf8))
                        break
                    }
                    if arg == "add", let i = b.menu?.items.firstIndex(
                        where: { ($0.representedObject as? String)
                                 == ModelPicker.addModelTag }) {
                        b.menu?.performActionForItem(at: i)
                        try? await Task.sleep(for: .seconds(1.5))
                    }
                    let settings = NSApp.windows.contains {
                        $0.isVisible
                            && $0.identifier?.rawValue.contains(
                                "Settings") == true
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: modelmenu \(arg) items=\(list(b)) choice=\(m.modelChoice.isEmpty ? "auto" : m.modelChoice) settings=\(settings) page=\(m.settingsPageRequest ?? "-")\n".utf8))
                // The AppKit views SwiftUI hosts in the window --
                // a player, a preview, the canvas -- each with its
                // frame and alpha: one left behind shows here.
                case "hosts":
                    if let w = NSApp.windows.first(where: {
                        $0.isVisible }),
                       let root = w.contentView {
                        var out: [String] = []
                        var queue = [root]
                        while !queue.isEmpty {
                            let v = queue.removeFirst()
                            let t = String(describing: type(of: v))
                            if t.hasPrefix("AppKitPlatformViewHost"),
                               let inner = v.subviews.first {
                                let f = v.convert(v.bounds, to: nil)
                                // Seen: the alphas and layer
                                // opacities above it, multiplied;
                                // "h" hidden itself or above.
                                var a = 1.0
                                var up: NSView? = v
                                while let u = up {
                                    a *= Double(u.alphaValue)
                                    a *= Double(u.layer?.opacity ?? 1)
                                    up = u.superview
                                }
                                out.append("\(type(of: inner))@\(Int(f.minX)),\(Int(w.frame.height - f.maxY)),\(Int(f.width))x\(Int(f.height))a\(String(format: "%.2f", a))\(v.isHiddenOrHasHiddenAncestor ? "h" : "")")
                            }
                            queue += v.subviews
                        }
                        FileHandle.standardError.write(Data(
                            "snapshot: hosts \(out.joined(separator: " "))\n".utf8))
                    }
                // Every progress bar in the windows -- `snapshot:
                // bars <kind>:<indeterminate|value>@x,y,w ...` and
                // the stage's caption: one bouncing while the
                // caption counts shows here.
                case "bars":
                    var out: [String] = []
                    for w in NSApp.windows where w.isVisible {
                        guard let root = w.contentView else { continue }
                        var queue: [NSView] = [root]
                        while !queue.isEmpty {
                            let v = queue.removeFirst()
                            if let p = v as? NSProgressIndicator,
                               !p.isHiddenOrHasHiddenAncestor {
                                let f = p.convert(p.bounds, to: nil)
                                let k = p.style == .bar ? "bar" : "spin"
                                let s = p.isIndeterminate ? "indeterminate"
                                    : String(format: "%.3f", p.doubleValue
                                             / max(p.maxValue, 1e-9))
                                // Seen: the alphas and opacities
                                // above it, multiplied.
                                var a = 1.0
                                var up: NSView? = p
                                while let u = up {
                                    a *= Double(u.alphaValue)
                                    a *= Double(u.layer?.opacity ?? 1)
                                    up = u.superview
                                }
                                // The animations its layers run:
                                // a bar counting under a running
                                // to-and-fro draws the to-and-fro.
                                var keys: [String] = []
                                var layers = p.layer.map { [$0] } ?? []
                                while let l = layers.popLast() {
                                    keys += l.animationKeys() ?? []
                                    layers += l.sublayers ?? []
                                }
                                out.append("\(k):\(s)@\(Int(f.minX)),\(Int(w.frame.height - f.maxY)),\(Int(f.width))a\(String(format: "%.2f", a))\(keys.isEmpty ? "" : "~" + keys.joined(separator: "+"))")
                            }
                            queue += v.subviews
                        }
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: bars \(out.isEmpty ? "-" : out.joined(separator: " ")) fraction=\(m.generationPhase?.fraction.map { String(format: "%.3f", $0) } ?? "-") caption=\(m.generationCaption)\n".utf8))
                // The stage player's own views, as AVKit has them:
                // each one's class, frame (points from the window's
                // top left), alpha and hidden -- `snapshot: avtree`.
                // `avhover` first hands its tracking areas' owners an
                // enter and moves at the player's middle, the events
                // a pointer over it brings (posted ones never reach
                // a tracking area): what a hover shows, without one.
                case "avtree", "avhover":
                    guard let w = NSApp.windows.first(where: {
                        $0.isVisible }),
                          let root = w.contentView,
                          let pv = Self.find(AVPlayerView.self, in: root)
                    else {
                        FileHandle.standardError.write(Data(
                            "snapshot: \(kv[0]) player=-\n".utf8))
                        break
                    }
                    if kv[0] == "avhover" {
                        let mid = pv.convert(
                            NSPoint(x: pv.bounds.midX,
                                    y: pv.bounds.midY), to: nil)
                        var views: [NSView] = [pv]
                        var all: [NSView] = []
                        while let v = views.popLast() {
                            all.append(v)
                            views += v.subviews
                        }
                        for v in all {
                            for area in v.trackingAreas {
                                guard let owner = area.owner
                                    as? NSResponder else { continue }
                                if let e = NSEvent.enterExitEvent(
                                    with: .mouseEntered, location: mid,
                                    modifierFlags: [],
                                    timestamp: ProcessInfo.processInfo
                                        .systemUptime,
                                    windowNumber: w.windowNumber,
                                    context: nil, eventNumber: 0,
                                    trackingNumber: 0, userData: nil) {
                                    owner.mouseEntered(with: e)
                                }
                                for dx in [0.0, 6, 12] {
                                    if let e = NSEvent.mouseEvent(
                                        with: .mouseMoved,
                                        location: NSPoint(
                                            x: mid.x + dx, y: mid.y),
                                        modifierFlags: [],
                                        timestamp: ProcessInfo
                                            .processInfo.systemUptime,
                                        windowNumber: w.windowNumber,
                                        context: nil, eventNumber: 0,
                                        clickCount: 0, pressure: 0) {
                                        owner.mouseMoved(with: e)
                                    }
                                }
                            }
                        }
                        try? await Task.sleep(for: .seconds(1))
                    }
                    var out: [String] = []
                    var stack: [(NSView, Int)] = [(pv, 0)]
                    while let (v, depth) = stack.popLast() {
                        let f = v.convert(v.bounds, to: nil)
                        if f.width > 0 && f.height > 0 {
                            out.append("\(depth):\(type(of: v))@\(Int(f.minX)),\(Int(w.frame.height - f.maxY)),\(Int(f.width))x\(Int(f.height))a\(String(format: "%.2f", v.alphaValue * CGFloat(v.layer?.opacity ?? 1)))\(v.isHidden ? "h" : "")")
                        }
                        stack += v.subviews.reversed().map {
                            ($0, depth + 1)
                        }
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: \(kv[0]) style=\(pv.controlsStyle.rawValue) \(out.joined(separator: " "))\n".utf8))
                // "winsize:WxH": the editor's window that size
                // now, its top left kept (VALTZ_SNAPSHOT_SIZE is
                // applied once, early: a project opened after it
                // puts back the size it was saved at).
                // The generation card's MEMORY: "genmem:store:1"
                // (M, then 1), "genmem:recall:1" (1) -- printed as
                // `snapshot: genmem`, the card after it.
                // Favor and a Custom number between steps:
                // "favor:speed|balanced|quality|custom",
                // "tune:steps=8" (Custom's panel's, as it settles).
                // "titlebar": the title bar's fold now -- worked out and
                // as settled (shown), the toolbar's items.
                case "titlebar":
                    FileHandle.standardError.write(Data(
                        "snapshot: task-titlebar width=\(Int(m.titleBarWidth)) fit=\(m.titleBarFit.count) shown=\(m.titleFitShown.map { "\($0)" }.joined(separator: ",")) \(TitleBarZoom.items(m.editorWindow))\n".utf8))
                case "favor":
                    if let p = Preference(rawValue: arg) {
                        m.choosePreference(p)
                        m.showsTuning = false
                    }
                case "tune":
                    let x = arg.split(separator: "=").map(String.init)
                    if x.count == 2, let v = Double(x[1]),
                       var t = m.tuningInfo?.tuning {
                        t.numbers[x[0]] = v
                        m.settleTuning(t, stepsFollow: false)
                    }
                // Procedural's card: "procedural:1920x1080:4" its
                // size and seconds (0 a still).
                case "procedural":
                    let x = arg.split(separator: ":").map(String.init)
                    let wh = (x.first ?? "").split(separator: "x")
                        .compactMap { Int($0) }
                    if wh.count == 2 { m.setProceduralSize(wh[0], wh[1]) }
                    if x.count > 1, let sec = Double(x[1]) {
                        m.proceduralSeconds = sec
                    }
                // "planner:on|off": the Video card's model field on the
                // Multi-shot Planner, or back to its model.
                case "planner":
                    withAnimation(AppModel.motion) {
                        if arg == "on" {
                            m.openPlannerSide()
                        } else {
                            m.plannerOn = false
                        }
                        m.syncPlannerSide()
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: planner-pick planner=\(m.isPlanner)\n".utf8))
                case "genmem":
                    let op = arg.split(separator: ":").map(String.init)
                    if op.count == 2, let k = Int(op[1]) {
                        if op[0] == "store" {
                            m.storeGenerationMemory(k)
                        } else if op[0] == "clear" {
                            m.clearGenerationMemory(m.activeModality, k)
                        } else {
                            m.recallGenerationMemory(k)
                        }
                    }
                    let d = m.dimensions
                    let tu = m.tuningInfo?.tuning
                    let steps = tu?.numbers["steps"].map { String(Int($0)) } ?? "-"
                    let slots = (1...3).map {
                        m.generationMemorySlot(m.activeModality, $0) == nil
                            ? "-" : String($0)
                    }.joined()
                    FileHandle.standardError.write(Data(
                        "snapshot: genmem \(arg) target=\(m.activeModality.rawValue) model=\(m.modelChoice.isEmpty ? "auto" : m.modelChoice) favor=\(m.preference.rawValue) base=\(m.customBase.rawValue) size=\(d.width)x\(d.height) frames=\(m.clipFrames) seed=\(m.seedText.isEmpty ? "random" : m.seedText) steps=\(steps) procedural=\(m.proceduralWidth)x\(m.proceduralHeight)@\(m.proceduralSeconds) planner=\(m.isPlanner) slots=\(slots)\n".utf8))
                case "winsize":
                    let wh = arg.split(separator: "x").compactMap {
                        Double($0)
                    }
                    if wh.count == 2, let win = m.editorWindow {
                        var f = win.frame
                        f.origin.y += f.height - wh[1]
                        f.size = CGSize(width: wh[0], height: wh[1])
                        win.setFrame(f, display: true)
                    }
                    try? await Task.sleep(for: .milliseconds(600))
                    FileHandle.standardError.write(Data(
                        "snapshot: winsize \(arg) window=\(m.editorWindow.map { "\(Int($0.frame.width))x\(Int($0.frame.height))" } ?? "-") bar=\(Self.rectText(m.stageBarFrame)) \(Self.scrubberSummary())\n".utf8))
                // "hit:x,y": the AppKit view a click there goes
                // to, and its ancestors (points from the window's
                // top left) -- printed as `snapshot: hit`.
                case "hit":
                    let xy = arg.split(separator: ",").compactMap {
                        Double($0)
                    }
                    if xy.count == 2 {
                        FileHandle.standardError.write(Data(
                            "snapshot: hit \(arg) dragReady=\(m.stageDragReady) chain=\(Self.hitChain(x: xy[0], y: xy[1]))\n".utf8))
                    }
                // "move:x,y>x,y>...": the pointer moved through
                // the window, a mouse-moved event at each point
                // (from its top left), 80 ms apart, through the
                // app's event queue -- its monitors see it; the
                // tracking areas do not, the window server's --
                // or, "hmove:", handed to the window's SwiftUI as
                // over its own views: the drag band armed and let
                // go, the cursor, where a click would go -- each
                // printed as `snapshot: move`.
                case "move", "hmove":
                    for pt in arg.split(separator: ">") {
                        let xy = pt.split(separator: ",")
                            .compactMap { Double($0) }
                        guard xy.count == 2 else { continue }
                        Self.postMove(x: xy[0], y: xy[1],
                                      toHost: kv[0] == "hmove")
                        try? await Task.sleep(for: .milliseconds(80))
                        let c = m.stageCardFrame
                        FileHandle.standardError.write(Data(
                            "snapshot: \(kv[0]) \(pt) dragReady=\(m.stageDragReady) canDrag=\(m.canDragStage) cursor=\(Self.cursorName(NSCursor.current)) card=\(Int(c.minX)),\(Int(c.minY)),\(Int(c.width))x\(Int(c.height)) chain=\(Self.hitChain(x: xy[0], y: xy[1]))\n".utf8))
                    }
                // The title bar's compare button.
                case "compare": m.toggleCompare()
                // "zoom:in|out|fit|actual|unfit": the title bar's
                // zoom group, mid-script (a clip's too), printed as
                // `snapshot: zoom`.
                case "zoom":
                    switch arg {
                    case "in": m.zoom(.zoomIn)
                    case "out": m.zoom(.zoomOut)
                    case "fit": m.zoom(.fit)
                    case "actual": m.zoom(.actualSize)
                    case "unfit": m.toggleFit()
                    default: break
                    }
                    try? await Task.sleep(for: .milliseconds(300))
                    let v = m.currentViewer
                    let r = m.stageVideoRect.map {
                        "\(Int($0.minX)),\(Int($0.minY)),"
                            + "\(Int($0.width))x\(Int($0.height))"
                    } ?? "-"
                    FileHandle.standardError.write(Data(
                        "snapshot: zoom \(arg) zoom=\(v.zoomText) fit=\(v.fitting) canZoom=\(m.canZoom) videoShown=\(r) \(Self.cardSummary(m))\n".utf8))
                // "scroll:<dx>,<dy>@<x>,<y>[+cmd][+line]": a scroll
                // posted to the window there (points from its top
                // left), in points -- a trackpad's, a Magic Mouse's
                // -- or, "+line", a wheel's lines, ⌘ held with
                // "+cmd": what it does as Settings' Pointing Device
                // says (VALTZ_SNAPSHOT_POINTER for the run), printed
                // as `snapshot: scroll device= event= zoom= fit=`.
                case "scroll":
                    let bits = arg.split(separator: "+")
                    let at = (bits.first ?? "").split(separator: "@")
                        .map { $0.split(separator: ",")
                            .compactMap { Double($0) } }
                    var event = "-"
                    if at.count == 2, at[0].count == 2, at[1].count == 2 {
                        event = Self.postScroll(
                            dx: at[0][0], dy: at[0][1],
                            x: at[1][0], y: at[1][1],
                            lines: bits.contains("line"),
                            command: bits.contains("cmd"))
                    }
                    try? await Task.sleep(for: .milliseconds(300))
                    let v = m.currentViewer
                    FileHandle.standardError.write(Data(
                        "snapshot: scroll \(arg) device=\(StageScroll.device.rawValue) event=\(event) zoom=\(v.zoomText) fit=\(v.fitting) \(Self.cardSummary(m))\n".utf8))
                // "export:<format>:<file>": what the stage shows,
                // saved as Save… would.
                case "export":
                    let fp = arg.split(separator: ":", maxSplits: 1)
                        .map(String.init)
                    if fp.count == 2,
                       let c = ExportChoice(rawValue: fp[0]) {
                        m.save(to: URL(fileURLWithPath: fp[1]), as: c)
                    }
                case "idle":
                    for _ in 0..<Int((Double(arg) ?? 60) * 4)
                    where !m.tasks.isEmpty {
                        try? await Task.sleep(for: .milliseconds(250))
                    }
                default: break
                }
                try? await Task.sleep(for: .milliseconds(400))
                FileHandle.standardError.write(Data(
                    "snapshot: task \(step.replacingOccurrences(of: " ", with: "_")) tasks=\(Self.taskSummary(m)) compareOn=\(m.compareOn) canCompare=\(m.canToggleCompare) activeComp=\(m.activeComposition.map { "\($0.name.replacingOccurrences(of: " ", with: "_")):\($0.layerStack.count)layers" } ?? "-") watched=\(m.tasks.first { $0.job == m.generationJob }?.badge ?? (m.generationJob == nil ? "-" : "done")) live=\(m.generationJob == nil ? "-" : "\(m.liveStep)/\(m.liveSteps)") stage=\(m.stageAssetId.flatMap { id in m.asset(id: id)?.name }?.replacingOccurrences(of: " ", with: "_") ?? "-") caption=\(m.generationCaption.replacingOccurrences(of: " ", with: "_")) downloads=\(Self.downloadSummary(m)) generating=\(m.isGenerating) memoryFailure=\(m.memoryFailure != nil) landing=\(Self.landingSummary(m)) \(Self.closingSummary(m)) frame=\(m.videoFrame) rate=\(m.videoRate) muted=\(m.videoMuted) \(Self.keyboardSummary(m)) bar=\(Self.rectText(m.stageBarFrame)) \(Self.scrubberSummary()) \(Self.stageShowSummary(m)) notice=\(m.notice.map { "\($0.level):" + $0.text.replacingOccurrences(of: " ", with: "_") } ?? "-") headers=\(m.trayHeaders) panel=\(m.openPanel.map { "\($0)" } ?? "-") sweep=\(m.markSweep) zoom=\(m.currentViewer.zoomText) fit=\(m.currentViewer.fitting) \(Self.cardSummary(m)) temporary=\(m.temporaryPreviewOnStage) liveImage=\(m.stage.a.map { "\($0.width)x\($0.height)" } ?? "-")\n".utf8))
            }
        }
    }
}
