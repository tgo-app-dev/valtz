import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: Bypass, steppers, Tab, the intro, shortcuts, Start Over, windows,
// Save…, Share, the compare, zoom, search, the Log, the trainer.

extension AppDelegate {
    @MainActor
    func snapshotWindows(env: [String: String], path: String,
                         delay: Double) async {
        // Start Over, straight through (no confirmation).
        // Bypass held ("adjust", "place", "turn"; comma-separated), as
        // its button does while pressed.
        if let m = model, let spec = env["VALTZ_SNAPSHOT_BYPASS"] {
            for part in spec.split(separator: ",") {
                switch part {
                case "adjust": m.setBypass(.adjust, true)
                case "place": m.setBypass(.place, true)
                case "turn": m.setBypass(.turn, true)
                default: break
                }
            }
            try? await Task.sleep(for: .seconds(1))
        }
        // Focus the field `name` names (its placeholder, in any
        // window -- Custom's panel is a popover) and click the
        // stepper beside it: "Steps:up:2" (events sent to the window,
        // not the pointer). The summary's `tuning=` says what took.
        if let spec = env["VALTZ_SNAPSHOT_STEPPER"] {
            let p = spec.split(separator: ":").map(String.init)
            if p.count >= 2 {
                try? await Task.sleep(for: .milliseconds(600))
                await Self.clickStepper(field: p[0], up: p[1] == "up",
                                        times: p.count > 2
                                            ? Int(p[2]) ?? 1 : 1)
                try? await Task.sleep(for: .milliseconds(600))
            }
        }
        // Tab through the text fields from the one `start` names (its
        // placeholder), as the key does: the order focus takes.
        if let spec = env["VALTZ_SNAPSHOT_TABS"] {
            let parts = spec.split(separator: ",").map(String.init)
            let n = parts.count > 1 ? Int(parts[1]) ?? 8 : 8
            try? await Task.sleep(for: .milliseconds(500))
            let order = await Self.tabOrder(from: parts.first ?? "",
                                            count: n)
            FileHandle.standardError.write(Data(
                "snapshot: tabs=\(order.joined(separator: " > "))\n"
                    .utf8))
        }
        // THE INTRO (DESIGN §10e), driven: "begin" (as Replay Intro),
        // "continue", "use:<image|video|voice|music|agent>", "tour"
        // (Continue to Tour), "skipsetup", "skip" (the bubble's Skip
        // Step), "chapter" (its Skip Chapter), "key:right|sright" (→ ⇧→
        // posted), "target" (a click posted at the current target), "off"
        // (a click posted elsewhere in its window: held back), "esc",
        // "until:<step id>@<s>", "wait:<s>", "dismiss" -- each printing
        // `snapshot: intro <step> open= screen= uses= todo= tour=
        // target= skipped= chip= windows=`.
        if let spec = env["VALTZ_SNAPSHOT_INTRO"] {
            let intro = Onboarding.shared
            for raw in spec.split(separator: ";").map(String.init) {
                let kv = raw.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                switch kv[0] {
                case "begin": intro.begin(replay: true)
                case "continue": intro.continueFromWelcome()
                case "use":
                    if let u = Onboarding.UseCase(rawValue: arg) {
                        intro.toggle(u)
                    }
                case "tour": intro.continueToTour(skipped: false)
                case "skipsetup": intro.continueToTour(skipped: true)
                case "skip": TourEngine.active?.skip()
                case "chapter": TourEngine.active?.skipChapter()
                // "nav": the tour window's navigation bar hidden (or
                // shown), as ☰ does.
                case "nav": intro.demo?.toggleNav()
                // "key:right" / "key:sright": → / ⇧→ posted, as typed.
                case "key":
                    if let w = intro.demo?.editorWindow ?? NSApp.keyWindow
                        ?? NSApp.windows.first(where: { $0.isVisible }),
                       let ev = NSEvent.keyEvent(
                           with: .keyDown, location: .zero,
                           modifierFlags: arg == "sright" ? [.shift] : [],
                           timestamp: 0, windowNumber: w.windowNumber,
                           context: nil, characters: "\u{F703}",
                           charactersIgnoringModifiers: "\u{F703}",
                           isARepeat: false, keyCode: 124) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                    try? await Task.sleep(for: .milliseconds(300))
                case "download": intro.downloadRequired()
                case "around": intro.showAround()
                case "cancelall": intro.cancelBatch()
                case "dismiss": intro.dismiss()
                case "target", "off":
                    intro.hookClick(onTarget: kv[0] == "target")
                    try? await Task.sleep(for: .milliseconds(600))
                case "esc":
                    // A scripted run is never active: no key window.
                    if let w = intro.demo?.editorWindow ?? NSApp.keyWindow
                        ?? NSApp.windows.first(where: { $0.isVisible }),
                       let ev = NSEvent.keyEvent(
                           with: .keyDown, location: .zero,
                           modifierFlags: [], timestamp: 0,
                           windowNumber: w.windowNumber, context: nil,
                           characters: "\u{1b}",
                           charactersIgnoringModifiers: "\u{1b}",
                           isARepeat: false, keyCode: 53) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                    try? await Task.sleep(for: .milliseconds(300))
                case "until":
                    let p2 = arg.split(separator: "@").map(String.init)
                    let secs = p2.count > 1 ? Double(p2[1]) ?? 10 : 10
                    for _ in 0..<Int(secs * 10) {
                        if TourEngine.active?.current?.id == p2[0] { break }
                        try? await Task.sleep(for: .milliseconds(100))
                    }
                case "wait":
                    try? await Task.sleep(for: .seconds(Double(arg) ?? 1))
                // "draw:<file.png>": the intro's window if open, else the
                // tour's target's window -- its child windows (the
                // tour's layer and bubble) drawn over it, as on screen.
                case "draw": intro.hookDraw(arg)
                default: break
                }
                try? await Task.sleep(for: .milliseconds(400))
                print(intro.hookSummary(raw))
            }
        }
        // ⌘? held ("hold:<s>": its key let go after s seconds;
        // "holdcmd:<s>": ⌘ let go; "menu:<s>": Help › Keyboard
        // Shortcuts, then a key) -- posted through the app's event
        // path: "snapshot: shortcuts held shown= windows= hints=", then
        // "released shown=". The labels are a window of their own:
        // capture it by its number (`windows=` parent:labels) while
        // held.
        if let spec = env["VALTZ_SNAPSHOT_SHORTCUTS"],
           let w = model?.editorWindow {
            let p = spec.split(separator: ":").map(String.init)
            let hold = p.count > 1 ? Double(p[1]) ?? 2 : 2
            func post(_ type: NSEvent.EventType,
                      _ flags: NSEvent.ModifierFlags,
                      _ chars: String, _ code: UInt16) {
                if let e = NSEvent.keyEvent(
                    with: type, location: .zero, modifierFlags: flags,
                    timestamp: ProcessInfo.processInfo.systemUptime,
                    windowNumber: w.windowNumber, context: nil,
                    characters: chars,
                    charactersIgnoringModifiers: type == .flagsChanged
                        ? "" : "/",
                    isARepeat: false, keyCode: code) {
                    NSApp.postEvent(e, atStart: false)
                }
            }
            try? await Task.sleep(for: .milliseconds(500))
            if p[0] == "menu" {
                ShortcutHints.shared.showLatched()
            } else {
                post(.keyDown, [.command, .shift], "?", 44)
            }
            try? await Task.sleep(for: .milliseconds(500))
            let overlays = NSApp.windows.filter {
                $0 is ShortcutHintWindow && $0.isVisible
            }
            FileHandle.standardError.write(Data(
                "snapshot: shortcuts held shown=\(ShortcutHints.shared.shown) windows=\(overlays.map { "\($0.parent?.windowNumber ?? 0):\($0.windowNumber)" }.joined(separator: ",")) hints=\(ShortcutHints.shared.summary.replacingOccurrences(of: " ", with: "|"))\n".utf8))
            try? await Task.sleep(for: .seconds(hold))
            switch p[0] {
            case "holdcmd": post(.flagsChanged, [.shift], "", 55)
            case "menu": post(.keyDown, [], "a", 0)
            default:
                // As fingers let go: the key, then ⇧ and ⌘.
                post(.keyUp, [.command, .shift], "?", 44)
                post(.flagsChanged, [.command], "", 56)
            }
            try? await Task.sleep(for: .milliseconds(400))
            FileHandle.standardError.write(Data(
                "snapshot: shortcuts released shown=\(ShortcutHints.shared.shown)\n".utf8))
        }
        // busy= the button greyed; went= a new session begun;
        // downloads= what runs on through it.
        if let m = model, env["VALTZ_SNAPSHOT_START_OVER"] != nil {
            let old = m.projectPath
            let busy = m.isBusy
            let modeBefore = m.projectMode ?? m.screen.rawValue
            m.startOver()
            let gone = !FileManager.default.fileExists(atPath: old)
            let modeAfter = m.projectMode ?? m.screen.rawValue
            FileHandle.standardError.write(Data(
                "snapshot: startOver busy=\(busy) went=\(m.projectPath != old) oldPackageGone=\(gone) mode=\(modeBefore)>\(modeAfter) downloads=\(Self.downloadSummary(m))\n".utf8))
        }
        // The editor's window closed as ⌘W closes it: asked about
        // first (VALTZ_SNAPSHOT_CLOSE answers), Cancel keeping it.
        // "cancel" | "discard" | "save:<path>": that close's answer
        // (the run's own quit takes VALTZ_SNAPSHOT_CLOSE's).
        // Several editor WINDOWS (EditorWindows), in turn: "new" another
        // window (File › New Window), "open:<pkg>" / "create:<pkg>" as
        // Open… and New Project… place one, "front:<i>" window i in front,
        // "cmdw" File › Close's ⌘W, "close:<i>" window i's close button,
        // "prompt:<words>" words in the front one's box, "attach:<file>"
        // a file staged in its row (an asset: it holds work), "stage" its
        // newest picture on its stage, "markup:<ops>" its markup toolbar's
        // MARKUP_OPS steps ("|" between), "cmdv" ⌘V posted to its window,
        // "menupaste" Edit › Paste down its responder chain (printing
        // `snapshot: windows-paste target=`), "unfocus" no view with its
        // keyboard, "focusprompt" the keyboard in its prompt, "markups"
        // what its stage holds of markup (`snapshot: windows-markups
        // open= ready= stage= canvas= selected= banner= layers=<id>:
        // <kind@x,y+...>`), "wait:<s>" -- each printing `snapshot: windows
        // <step> count= visible= front= menu= item= active= sessions=
        // list=<i>:<title>:<anon|named>:<shown>:<assets>` (item: File ›
        // Close's title).
        if let spec = env["VALTZ_SNAPSHOT_WINDOWS"] {
            let ws = EditorWindows.shared
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                let at = Int(arg).flatMap {
                    ws.models.indices.contains($0) ? ws.models[$0] : nil
                }
                switch kv[0] {
                case "new": ws.newWindow(.anonymous)
                case "open": ws.open(URL(fileURLWithPath: arg))
                case "create": ws.create(URL(fileURLWithPath: arg))
                case "front": at?.bringToFront()
                case "cmdw": ws.closeWindowOrProject()
                case "close": at?.editorWindow?.performClose(nil)
                case "prompt": ws.menuModel.setPrompt(arg)
                case "attach":
                    ws.menuModel.addReferences([URL(fileURLWithPath: arg)])
                case "cmdv":
                    // ⌘V posted to the front one's window, as typed.
                    let m = ws.menuModel
                    if let w = m.editorWindow,
                       let ev = NSEvent.keyEvent(
                           with: .keyDown, location: .zero,
                           modifierFlags: [.command], timestamp: 0,
                           windowNumber: w.windowNumber, context: nil,
                           characters: "v", charactersIgnoringModifiers: "v",
                           isARepeat: false, keyCode: 9) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                case "menupaste":
                    // Edit › Paste as the menu sends it: down the front
                    // window's responder chain, to whatever takes it.
                    let m = ws.menuModel
                    let sel = #selector(NSText.paste(_:))
                    var target = "-"
                    var r: NSResponder? = m.editorWindow?.firstResponder
                    while let x = r, !x.responds(to: sel) { r = x.nextResponder }
                    if let x = r {
                        target = String(describing: type(of: x))
                        _ = NSApp.sendAction(sel, to: x, from: nil)
                    } else if let d = m.editorWindow?.delegate,
                              d.responds(to: sel) {
                        target = String(describing: type(of: d))
                        let item = NSMenuItem(title: "Paste", action: sel,
                                              keyEquivalent: "v")
                        let ok = (d as? NSMenuItemValidation)?
                            .validateMenuItem(item) ?? false
                        target += ok ? ":enabled" : ":disabled"
                        if ok { _ = NSApp.sendAction(sel, to: d, from: nil) }
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: windows-paste target=\(target)\n".utf8))
                case "unfocus":
                    ws.menuModel.editorWindow?.makeFirstResponder(nil)
                case "focusprompt":
                    let m = ws.menuModel
                    m.focusPrompt(m.modality)
                case "markups":
                    // What the front one's stage holds of markup.
                    let m = ws.menuModel
                    let st = m.stageStack
                    let f = st?.canvas.flatMap { c in
                        c.fw.map { "\($0)x\(c.fh ?? 0)" } } ?? "-"
                    var layers: [String] = []
                    for l in st?.layerStack ?? [] {
                        guard let mk = l.markup else { continue }
                        let objs = mk.objects.map {
                            "\($0.kind.rawValue)@\(Int($0.x0)),\(Int($0.y0))"
                        }.joined(separator: "+")
                        let raster = mk.raster.isEmpty ? "" : "+raster"
                        layers.append("\(l.id):\(objs.isEmpty ? "-" : objs)\(raster)")
                    }
                    let sel = m.markup.selection.map(\.kind.rawValue)
                        .joined(separator: "+")
                    let line: String = "snapshot: windows-markups "
                        + "open=\(m.markupOpen) ready=\(m.markupReady) "
                        + "stage=\(st?.name ?? "-"):\(st?.kind ?? "-") "
                        + "canvas=\(f) projects=\(m.projectViews.count) "
                        + "selected=\(sel.isEmpty ? "-" : sel) "
                        + "banner=\(m.banner ?? "-") "
                        + "layers=\(layers.joined(separator: ","))\n"
                    FileHandle.standardError.write(Data(line.utf8))
                case "stage":
                    // The front one's newest picture on its stage.
                    let m = ws.menuModel
                    if let a = m.assets.last(where: {
                        $0.head > 0 && !$0.isDrawn && $0.kind == "image"
                    }) {
                        m.putOnStage(a)
                    }
                case "markup":
                    // Its markup toolbar's steps, as MARKUP_OPS's ("|").
                    let m = ws.menuModel
                    m.markupOpen = true
                    try? await Task.sleep(for: .milliseconds(300))
                    for op in arg.split(separator: "|") {
                        await ValtzApp.markupStep(m, String(op))
                        try? await Task.sleep(for: .milliseconds(450))
                    }
                case "wait":
                    try? await Task.sleep(for: .seconds(Double(arg) ?? 1))
                default: break
                }
                try? await Task.sleep(for: .seconds(1.5))
                let front = ws.models.firstIndex { $0 === ws.front }
                    .map(String.init) ?? "-"
                let list = ws.models.enumerated().map { i, m in
                    let w = m.editorWindow
                    let shown = w == nil ? "-"
                        : w!.isMiniaturized ? "mini"
                        : w!.isVisible ? "shown" : "hidden"
                    let title: String = m.windowTitle
                        .replacingOccurrences(of: " ", with: "_")
                    let kind: String = m.isAnonymous ? "anon" : "named"
                    let mode: String = m.projectMode ?? m.screen.rawValue
                    return "\(i):\(title):\(kind):\(shown):\(m.assets.count):\(mode)"
                }.joined(separator: ",")
                let sessions = ((try? FileManager.default
                    .contentsOfDirectory(atPath: AppModel.sessionRoot.path))
                    ?? []).filter { !$0.hasSuffix(".lock") }.count
                let editors = NSApp.windows.filter {
                    ws.isEditor($0) && $0.isVisible
                }.count
                // File › Close's title as the menu has it now.
                var item = "-"
                for top in NSApp.mainMenu?.items ?? [] {
                    // As it opens: SwiftUI brings a menu up to date then.
                    if let sm = top.submenu {
                        sm.delegate?.menuNeedsUpdate?(sm)
                        sm.update()
                    }
                    for i in top.submenu?.items ?? []
                    where i.keyEquivalent == "w"
                        && i.keyEquivalentModifierMask == .command {
                        item = i.title.replacingOccurrences(of: " ",
                                                            with: "_")
                    }
                }
                let menu: String = ws.several ? "Close_Window"
                    : "Close_Project"
                let active: Bool = NSApp.isActive
                let count: Int = ws.models.count
                let line: String = "snapshot: windows \(step) count=\(count) "
                    + "visible=\(editors) front=\(front) menu=\(menu) "
                    + "item=\(item) active=\(active) sessions=\(sessions) "
                    + "list=\(list)\n"
                FileHandle.standardError.write(Data(line.utf8))
            }
        }
        if let m = model, let a = env["VALTZ_SNAPSHOT_CLOSE_WINDOW"],
           let w = m.editorWindow {
            let guarded = w.delegate is WindowCloseGuard
            m.snapshotCloseAnswer = a
            w.performClose(nil)
            m.snapshotCloseAnswer = nil
            try? await Task.sleep(for: .seconds(1))
            FileHandle.standardError.write(Data(
                "snapshot: close-window answer=\(a) guarded=\(guarded) open=\(m.editorWindow?.isVisible == true) confirmed=\(m.closeConfirmed)\n".utf8))
        }
        // The stage's compare mode ("difference"), once a result
        // has landed to compare.
        if let m = model, let name = env["VALTZ_SNAPSHOT_STAGE_MODE"],
           let mode = CompareMode(rawValue: name) {
            for _ in 0..<Int(delay * 4) where !m.canAdjust {
                try? await Task.sleep(for: .milliseconds(250))
            }
            m.setStageMode(mode)
        }
        // Once a result has landed: attach a picture, then click
        // badges ("0,0") -- the base toggle against a result.
        if let m = model, env["VALTZ_SNAPSHOT_THEN_ATTACH"] != nil
            || env["VALTZ_SNAPSHOT_THEN_CLICK_BADGE"] != nil {
            for _ in 0..<Int(delay * 4) where !m.canAdjust {
                try? await Task.sleep(for: .milliseconds(250))
            }
            if let f = env["VALTZ_SNAPSHOT_THEN_ATTACH"] {
                let url = URL(fileURLWithPath: f)
                m.addReferences([url])
                for _ in 0..<100 where m.asset(forFile: url) == nil {
                    try? await Task.sleep(for: .milliseconds(100))
                }
            }
            for n in (env["VALTZ_SNAPSHOT_THEN_CLICK_BADGE"] ?? "")
                .split(separator: ",").compactMap({ Int($0) }) {
                try? await Task.sleep(for: .milliseconds(400))
                m.toggleBase(picture: n)
            }
            try? await Task.sleep(for: .milliseconds(400))
        }
        // Save… as an export ("exr:/tmp/out.exr"), as the save
        // panel's format menu would, of the asset on the stage (the
        // newest picture or video put there when the stage has
        // another kind).
        if let m = model, let spec = env["VALTZ_SNAPSHOT_EXPORT"],
           let colon = spec.firstIndex(of: ":") {
            let choice = ExportChoice(rawValue: String(spec[..<colon]))
                ?? .original
            let dest = URL(fileURLWithPath:
                String(spec[spec.index(after: colon)...]))
            let kind = choice.video ? "video" : "image"
            if m.currentAsset?.kind != kind,
               let last = m.assets.last(where: {
                   $0.kind == kind && $0.head > 0
               }) {
                m.putOnStage(last)
            }
            try? FileManager.default.removeItem(at: dest)
            m.save(to: dest, as: choice,
                   promptAndSeed: env["VALTZ_SNAPSHOT_SAVE_PROMPT"] == "on")
            // VALTZ_SNAPSHOT_EXPORT_WAIT=<s>: the snapshot that long
            // after it starts, while it runs (a clip's export on the
            // stage), not once it is saved.
            if let wait = env["VALTZ_SNAPSHOT_EXPORT_WAIT"]
                .flatMap(Double.init) {
                try? await Task.sleep(for: .seconds(wait))
                let size = m.exportShow?.preview.map {
                    "\($0.width)x\($0.height)" } ?? "-"
                FileHandle.standardError.write(Data(
                    "snapshot: exporting caption=\(m.exportCaption) preview=\(size)\n".utf8))
                if env["VALTZ_SNAPSHOT_EXPORT_STOP"] != nil {
                    m.stopExport()
                    try? await Task.sleep(for: .seconds(1.5))
                    FileHandle.standardError.write(Data(
                        "snapshot: export-stopped showing=\(m.exportShow != nil) exists=\(FileManager.default.fileExists(atPath: dest.path))\n".utf8))
                }
            }
            for _ in 0..<Int(delay * 4) where
                env["VALTZ_SNAPSHOT_EXPORT_WAIT"] == nil &&
                !FileManager.default.fileExists(atPath: dest.path) {
                try? await Task.sleep(for: .milliseconds(250))
            }
            try? await Task.sleep(for: .milliseconds(500))
            FileHandle.standardError.write(Data(
                "snapshot: export \(choice.rawValue) -> \(dest.path) exists=\(FileManager.default.fileExists(atPath: dest.path)) choices=\(m.exportChoices.map(\.rawValue))\n".utf8))
        }
        // Save… through its panel: "jpeg:60:/tmp/out.jpg" (the
        // format, its quality -- a JPEG's 1...100, PNG's or TIFF's
        // depth 8 or 16 -- and the file), chosen in the panel as a
        // person would, then Save pressed. With VALTZ_SNAPSHOT_SHARE
        // the share menu opens first (captured a moment) and its
        // Save… item runs it.
        let saveSpec = (env["VALTZ_SNAPSHOT_SAVE"] ?? "")
            .split(separator: ":", maxSplits: 2).map(String.init)
        if saveSpec.count == 3 {
            let dest = URL(fileURLWithPath: saveSpec[2])
            try? FileManager.default.removeItem(at: dest)
            try? FileManager.default.createDirectory(
                at: dest.deletingLastPathComponent(),
                withIntermediateDirectories: true)
            ShareButton.scriptedDestination = dest
            ShareButton.script = { panel, options in
                // A click on the Format menu, as a pointer makes it:
                // does its menu open?
                FileHandle.standardError.write(Data(
                    "snapshot: panel sheetParent=\(panel.sheetParent.map { String(describing: type(of: $0)) } ?? "-") visible=\(panel.isVisible) accessoryWindow=\(panel.accessoryView?.window.map { "\(type(of: $0))#\($0.windowNumber)" } ?? "-") panel#\(panel.windowNumber)\n".utf8))
                if env["VALTZ_SNAPSHOT_SAVE_CLICK"] != nil,
                   let acc = panel.accessoryView,
                   let w = acc.window {
                    ValtzApp.clickFirstControl(in: acc, window: w)
                }
                let f = ExportChoice(rawValue: saveSpec[0]) ?? .original
                options.setFormat(f)
                if f.hasDepth { options.setDeep(saveSpec[1] == "16") }
                if let q = Double(saveSpec[1]), f == .jpeg {
                    options.setQuality(q)
                }
                // VALTZ_SNAPSHOT_SAVE_PROMPT=on|off: its Prompt and Seed.
                if let on = env["VALTZ_SNAPSHOT_SAVE_PROMPT"] {
                    options.setPromptAndSeed(on == "on")
                }
                // A movie's encoding, as its rows set it:
                // "rate=bitrate,bitrate=8,peak=12,keyframes=2,bframes=0,
                // profile=main,level=4.1,entropy=cavlc,prores=422lt,
                // hevc=main,quality=60"; the accessory drawn to
                // <snapshot>-save.png.
                if let spec = env["VALTZ_SNAPSHOT_SAVE_VIDEO"],
                   let rows = options.video {
                    var v = rows.settings
                    for part in spec.split(separator: ",") {
                        let kv = part.split(separator: "=").map(String.init)
                        guard kv.count == 2 else { continue }
                        let n = Double(kv[1]) ?? 0
                        switch kv[0] {
                        case "rate":
                            v.rate = VideoEncodingSettings.Rate(
                                rawValue: kv[1]) ?? v.rate
                        case "bitrate": v.bitrate = n
                        case "peak": v.peak = n
                        case "quality": v.quality = n
                        case "keyframes": v.keyframes = n
                        case "bframes": v.bFrames = n != 0
                        case "profile": v.profile = kv[1]
                        case "level": v.level = kv[1]
                        case "entropy": v.entropy = kv[1]
                        case "hevc": v.hevcProfile = kv[1]
                        case "prores":
                            if f == .prores4444 { v.prores4444 = kv[1] }
                            else { v.prores422 = kv[1] }
                        default: break
                        }
                    }
                    rows.set(v)
                    options.apply()
                }
                Task { @MainActor in
                    // Long enough to capture the panel.
                    try? await Task.sleep(for: .seconds(3))
                    if let acc = panel.accessoryView,
                       let snap = env["VALTZ_SNAPSHOT"],
                       let rep = acc.bitmapImageRepForCachingDisplay(
                           in: acc.bounds) {
                        acc.cacheDisplay(in: acc.bounds, to: rep)
                        let out = (snap as NSString).deletingPathExtension
                            + "-save.png"
                        try? rep.representation(using: .png,
                                                properties: [:])?
                            .write(to: URL(fileURLWithPath: out))
                    }
                    let video = options.videoEncoding.map { j in
                        j.keys.sorted().map { k in "\(k)=\(j[k]!)" }
                            .joined(separator: ",")
                    } ?? "-"
                    FileHandle.standardError.write(Data(
                        "snapshot: save video=\(video) levels=\(options.video?.levelChoices ?? "-")\n".utf8))
                    FileHandle.standardError.write(Data(
                        "snapshot: save panel \(type(of: panel)) choice=\(options.choice.rawValue) quality=\(options.jpegQuality.map(String.init) ?? "-") estimate=\(options.estimate.map(String.init) ?? "-") name=\(panel.nameFieldStringValue) promptSeed=\(options.writesPromptAndSeed ? "on" : options.promptAndSeed ? "greyed" : "off") seed=\(options.madeFrom.map { $0.seed.map(String.init) ?? "none" } ?? "-") promptNote=\(options.promptNoteText.replacingOccurrences(of: " ", with: "_"))\n".utf8))
                    // As Save would: NSSavePanel.ok(_:) throws when
                    // not sent by its button.
                    if let parent = panel.sheetParent {
                        parent.endSheet(panel, returnCode: .OK)
                    } else {
                        NSApp.stopModal(withCode: .OK)
                    }
                }
            }
        }
        if let m = model, env["VALTZ_SNAPSHOT_SHARE"] != nil {
            m.shareRequest += 1
            try? await Task.sleep(for: .milliseconds(2500))
            let menu = ShareButton.openedMenu
            let file = NSApp.mainMenu?.items.dropFirst().first?.submenu
            // As it is about to open: SwiftUI brings its items up to
            // date then, not before.
            if let file { file.delegate?.menuNeedsUpdate?(file) }
            FileHandle.standardError.write(Data(
                "snapshot: share menu \(menu?.items.map(\.title) ?? []) file=\(file?.items.map { $0.title + ($0.keyEquivalent.isEmpty ? "" : "⌘" + $0.keyEquivalent) } ?? [])\n".utf8))
            menu?.cancelTracking()
            // "sheet": its Share… then -- the system's sheet.
            if env["VALTZ_SNAPSHOT_SHARE"] == "sheet",
               let i = menu?.items.lastIndex(where: { !$0.isSeparatorItem }) {
                try? await Task.sleep(for: .milliseconds(300))
                ValtzApp.fromRunLoop { menu?.performActionForItem(at: i) }
            } else if saveSpec.count == 3 {
                try? await Task.sleep(for: .milliseconds(300))
                // From the run loop, as a click is: run from this
                // task, the panel's modal loop would hold the main
                // queue -- and every main-actor task -- until it
                // closed.
                ValtzApp.fromRunLoop { menu?.performActionForItem(at: 0) }
            }
        } else if let m = model, saveSpec.count == 3 {
            ValtzApp.fromRunLoop { ShareButton.save(m) }
        }
        if saveSpec.count == 3 {
            let dest = URL(fileURLWithPath: saveSpec[2])
            for _ in 0..<Int(delay * 4) where
                !FileManager.default.fileExists(atPath: dest.path) {
                try? await Task.sleep(for: .milliseconds(250))
            }
            try? await Task.sleep(for: .milliseconds(500))
            let size = (try? FileManager.default.attributesOfItem(
                atPath: dest.path)[.size] as? Int) ?? -1
            FileHandle.standardError.write(Data(
                "snapshot: saved \(dest.path) bytes=\(size)\n".utf8))
        }
        // Pictures onto the compare's sides, as a drop on A or B makes
        // it (the asset list's rows, and their bases): "b:<asset>"
        // compares an asset as B, "a:base:<asset>" the picture it was
        // made from as A ("newest" the newest generated picture,
        // "newest-edit" the newest with a base); "stage:<asset>" a
        // made clip's or song's Show on Stage ("newest-video",
        // "newest-audio"); "return" puts the current state back in A.
        if let m = model, let spec = env["VALTZ_SNAPSHOT_COMPARE"] {
            let made = m.assets.filter(\.isGeneration)
                .sorted { $0.created > $1.created }
            @MainActor func pick(_ arg: String) -> AssetDTO? {
                switch arg {
                case "newest": made.first { $0.kind == "image" }
                case "newest-video": made.first { $0.kind == "video" }
                case "newest-audio": made.first { $0.kind == "audio" }
                case "newest-edit": made.first { m.baseEntry(of: $0) != nil }
                default: m.asset(id: arg)
                }
            }
            for step in spec.split(separator: ";") {
                try? await Task.sleep(for: .milliseconds(600))
                if step == "return" {
                    m.returnToCurrent()
                    continue
                }
                // "draw:<file.png>": the window drawn (AppKit's).
                if step.hasPrefix("draw:") {
                    Self.drawWindow(to: String(step.dropFirst(5)))
                    continue
                }
                let p = step.split(separator: ":").map(String.init)
                guard p.count >= 2, let a = pick(p.last ?? "") else {
                    continue
                }
                if p[0] == "stage" {
                    m.showMadeOnStage(a)
                    continue
                }
                // The list's click while comparing ("view:<id>": not
                // viewed but one of the sides, said), and a composition
                // made active from it ("listactive:<id>": the compare
                // ended) -- printing `compareOn= stage= viewed= banner=`.
                if p[0] == "view" || p[0] == "listactive" {
                    if p[0] == "view" {
                        if !m.refusedForCompare(a) { m.viewAsset(a) }
                    } else {
                        m.activateFromList(a)
                    }
                    try? await Task.sleep(for: .milliseconds(900))
                    let stage = m.stageAssetId.flatMap { m.asset(id: $0)?.name }
                        ?? "-"
                    let viewed = m.viewedAsset.flatMap { m.asset(id: $0)?.name }
                        ?? "-"
                    FileHandle.standardError.write(Data(
                        "snapshot: compare \(step) compareOn=\(m.compareOn) b=\(m.stage.b != nil) stage=\(stage.replacingOccurrences(of: " ", with: "_")) viewed=\(viewed) banner=\((m.banner ?? "-").replacingOccurrences(of: " ", with: "_"))\n".utf8))
                    continue
                }
                let slot: StageSlot = p[0] == "a" ? .a : .b
                let took: Bool
                if p.count == 3 && p[1] == "base" {
                    took = m.baseEntry(of: a).map {
                        m.dropOnCompare($0.url, in: slot)
                    } ?? false
                } else {
                    took = m.dropOnCompare(URL(string: AppModel
                        .assetPrefix + a.id)!, in: slot)
                }
                FileHandle.standardError.write(Data(
                    "snapshot: compare \(step) took=\(took)\n".utf8))
            }
            try? await Task.sleep(for: .milliseconds(600))
        }
        // Toggles in turn, animated as their buttons are --
        // "inspector:2,generate:3": the inspector 2 s after this
        // point, then the generation card's drawer 3 s after that
        // (inspector | editor | compare | generate | adjust | crop | trim). Each prints
        // its time, to find it in a filmed run.
        if let m = model, let steps = env["VALTZ_SNAPSHOT_TOGGLES"] {
            for step in steps.split(separator: ",") {
                let p = step.split(separator: ":").map(String.init)
                guard p.count == 2, let w = Double(p[1]) else { continue }
                try? await Task.sleep(for: .seconds(w))
                FileHandle.standardError.write(Data(
                    "snapshot: toggle \(p[0]) at \(Date().timeIntervalSince1970)\n".utf8))
                withAnimation(AppModel.motion) {
                    if p[0] == "inspector" {
                        m.inspectorOpen.toggle()
                    } else if p[0] == "editor" {
                        m.toggleImmersivePrompt()
                    } else if p[0] == "compare" {
                        m.toggleCompare()
                        FileHandle.standardError.write(Data(
                            "snapshot: compare on=\(m.compareOn) b=\(m.stage.b.map { "\($0.width)x\($0.height)" } ?? "-") mode=\(m.stage.mode)\n".utf8))
                    } else if p[0] == "appearance" {
                        // The bulb: light <-> dark, faded.
                        m.setAppearance(dark: !m.appearsDark,
                                        animated: true)
                        // A transition is kept under kCATransition.
                        let fades = NSApp.windows.filter(\.isVisible)
                            .compactMap { w in
                                (w.contentView?.superview?.layer
                                    ?? w.contentView?.layer)?
                                    .animation(forKey: kCATransition)
                                    .map { "\($0.duration)s" }
                            }
                        FileHandle.standardError.write(Data(
                            "snapshot: appearance dark=\(m.appearsDark) fades=\(fades.joined(separator: ","))\n".utf8))
                    } else if let panel = ComposerPanel.allCases.first(
                        where: { "\($0)" == p[0] }) {
                        m.openPanel = m.openPanel == panel ? nil : panel
                    }
                }
            }
        }
        if let m = model, env["VALTZ_SNAPSHOT_DRAG_READY"] != nil {
            m.stageDragReady = true
        }
        // The search's target first (VALTZ_SNAPSHOT_SEARCH_TARGET=ui|
        // layers|assets, its magnifier's menu), then its words; then
        // VALTZ_SNAPSHOT_SEARCH_STEPS="next;next;prev" its ‹ › -- each
        // printing `snapshot: search <step> target= matches= current=
        // timeline= inspector=`.
        if let m = model, let t = env["VALTZ_SNAPSHOT_SEARCH_TARGET"],
           let target = SearchTarget(rawValue: t) {
            m.setSearchTarget(target)
        }
        if let m = model, let q = env["VALTZ_SNAPSHOT_SEARCH"] {
            m.searchText = q
            // Found as the field's change finds them (RootView's onChange),
            // a pass later.
            try? await Task.sleep(for: .milliseconds(400))
            let say = { (step: String) in
                let cur = m.searchCurrentId.map { id in
                    m.asset(id: id)?.name ?? m.stageStack?.layerStack
                        .first { l in l.id == id }?.title ?? id
                } ?? "-"
                FileHandle.standardError.write(Data(
                    "snapshot: search \(step) target=\(m.searchTarget.rawValue) matches=\(m.searchMatches.count) current=\(m.searchIndex + 1):\(cur.replacingOccurrences(of: " ", with: "_")) timeline=\(m.timelineOpen) inspector=\(m.inspectorOpen ? m.inspectorTab.rawValue : "-")\n".utf8))
            }
            say("query")
            for step in (env["VALTZ_SNAPSHOT_SEARCH_STEPS"] ?? "")
                .split(separator: ";").map(String.init) {
                switch step {
                case "next": m.stepSearch(1)
                case "prev": m.stepSearch(-1)
                default: break
                }
                try? await Task.sleep(for: .milliseconds(300))
                say(step)
            }
        }
        // The title bar's zoom group: "in,in,out,fit,actual" -- each
        // step printed with the card it leaves (`snapshot: zoom-step`).
        if let m = model, let z = env["VALTZ_SNAPSHOT_ZOOM"] {
            for step in z.split(separator: ",") {
                switch step {
                case "in": m.zoom(.zoomIn)
                case "out": m.zoom(.zoomOut)
                case "fit": m.zoom(.fit)
                case "actual": m.zoom(.actualSize)
                case "unfit": m.toggleFit()
                default: break
                }
                try? await Task.sleep(for: .milliseconds(200))
                let v = m.currentViewer
                FileHandle.standardError.write(Data(
                    "snapshot: zoom-step \(step) zoom=\(v.zoomText) fit=\(v.fitting) \(Self.cardSummary(m))\n".utf8))
            }
        }
        // A pan of the stage ("-4000,2500": points, as a drag or a
        // trackpad moves it -- through the canvas's own pan, in 20
        // steps), then where the picture is in the view. Not mouse
        // events: a test window is never active, and its first click
        // would only activate it.
        if let spec = env["VALTZ_SNAPSHOT_PAN"],
           let win = NSApp.windows.first(where: {
               $0.isVisible && Self.find(CompareCanvas.self,
                                         in: $0.contentView ?? NSView()) != nil
           }),
           let canvas = Self.find(CompareCanvas.self,
                                  in: win.contentView ?? NSView()) {
            let d = spec.split(separator: ",").compactMap { Double($0) }
            if d.count == 2 {
                for _ in 0..<20 {
                    canvas.panBy(dx: d[0] / 20, dy: d[1] / 20)
                }
                try? await Task.sleep(for: .milliseconds(300))
                let shown = canvas.shownRectA
                let seen = shown.intersection(canvas.bounds)
                FileHandle.standardError.write(Data(
                    "snapshot: shown=\(Int(shown.minX)),\(Int(shown.minY)) \(Int(shown.width))x\(Int(shown.height)) in \(Int(canvas.bounds.width))x\(Int(canvas.bounds.height)), visible \(Int(seen.width))x\(Int(seen.height)) pt\n".utf8))
            }
        } else if let spec = env["VALTZ_SNAPSHOT_PAN"],
                  let clip = ClipZoomView.shown, clip.window != nil {
            // A clip on the stage: its zoom view's pan.
            let d = spec.split(separator: ",").compactMap { Double($0) }
            if d.count == 2 {
                for _ in 0..<20 {
                    clip.panBy(dx: d[0] / 20, dy: d[1] / 20)
                }
                try? await Task.sleep(for: .milliseconds(300))
                let shown = clip.frameRect
                let seen = shown.intersection(clip.bounds)
                FileHandle.standardError.write(Data(
                    "snapshot: shown=\(Int(shown.minX)),\(Int(shown.minY)) \(Int(shown.width))x\(Int(shown.height)) in \(Int(clip.bounds.width))x\(Int(clip.bounds.height)), visible \(Int(seen.width))x\(Int(seen.height)) pt clip\n".utf8))
            }
        }
        // A screen ("log"), or Settings on a page ("capabilities",
        // "storage", "general") -- then the snapshot is of that window.
        if let m = model, let s = env["VALTZ_SNAPSHOT_SCREEN"],
           let screen = AppScreen(rawValue: s) {
            m.show(screen)
            // Its animated switch done before anything after it -- and the
            // capture, which caught the bar and the page apart.
            try? await Task.sleep(for: .seconds(0.8 * AppModel.animationScale))
        }
        // The LOG searched (with VALTZ_SNAPSHOT_SCREEN=log): "wait:<s>;
        // query:<words>;next;prev" -- the title bar's field, ‹ › -- each
        // printing `snapshot: log-search <step> rows= query= matches=
        // current=`.
        if let m = model, let spec = env["VALTZ_SNAPSHOT_LOG_SEARCH"] {
            let log = m.logState
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count == 2 ? kv[1] : ""
                switch kv[0] {
                case "wait":
                    try? await Task.sleep(for: .seconds(Double(arg) ?? 1))
                case "query": log.query = arg
                case "next": log.nextMatch()
                case "prev": log.previousMatch()
                default: break
                }
                // The text view finds them a pass later.
                try? await Task.sleep(for: .milliseconds(400))
                FileHandle.standardError.write(Data(
                    "snapshot: log-search \(step) rows=\(log.rows.count) query=\(log.query) matches=\(log.matches) current=\(log.current.map { String($0 + 1) } ?? "-")\n".utf8))
            }
        }
        // The LoRA TRAINER driven (VALTZ_SNAPSHOT_EXPERIMENTAL=trainer,
        // _SCREEN=trainer): "add:<file|folder>;name:N;trigger:T;steps:N;
        // res:512;select:<n>;caption:<words>;preview:<n>;start;
        // until:train|done@<s>;wait:<s>;save;previewnow;stop;load:<run>;
        // nav;draw:<file.png>" -- each printing `snapshot: trainer <step>
        // items= selected= phase= done= total= loss= checkpoints=
        // previews= job= runs= blocker= shown=`.
        if let m = model, let spec = env["VALTZ_SNAPSHOT_TRAINER"] {
            let t = m.trainer
            t.reload()
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count == 2 ? kv[1] : ""
                switch kv[0] {
                case "model": t.choose(arg)
                case "meaning": t.triggerMeaning = arg
                case "autocaption": t.autoCaption = arg != "off"
                case "captionmissing": t.captionMissing()
                case "answer": t.answerMeaning(arg)
                case "add": t.add([URL(fileURLWithPath: arg)])
                case "name": t.name = arg
                case "frames": t.frames = Int(arg) ?? t.frames
                case "windows": t.windows = Int(arg) ?? t.windows
                case "trigger": t.trigger = arg
                case "steps":
                    t.length = .steps
                    t.steps = Int(arg) ?? 30
                case "save-every": t.saveEvery = Int(arg) ?? 0
                case "res":
                    t.resolutions = Set(arg.split(separator: ",")
                        .compactMap { Int($0) })
                case "select":
                    if let n = Int(arg), t.items.indices.contains(n) {
                        t.showSample(t.items[n].id)
                    }
                case "caption":
                    if let id = t.selected { t.setCaption(id, arg) }
                case "preview":
                    if let n = Int(arg), t.previews.indices.contains(n) {
                        t.showPreview(t.previews[n])
                    }
                case "start": t.start()
                case "save": t.command("save")
                case "previewnow": t.command("preview")
                case "stop": t.stop()
                case "pause": t.pause()
                case "end": t.endRun()
                case "drag":
                    // "x,y>x2,y2": posted to the window, points from its
                    // top left -- an island's edge dragged.
                    let ends = arg.split(separator: ">").map {
                        $0.split(separator: ",").compactMap { Double($0) }
                    }
                    if ends.count == 2, ends[0].count == 2, ends[1].count == 2 {
                        await Self.postDrag(from: (ends[0][0], ends[0][1]),
                                            to: (ends[1][0], ends[1][1]))
                    }
                case "tab": t.tab = arg == "samples" ? .samples : .settings
                case "zoom":
                    t.zoom(arg == "in" ? .zoomIn : arg == "out" ? .zoomOut
                           : arg == "actual" ? .actualSize : .fit)
                case "search": t.query = arg
                case "scroll": t.scrollTo = arg
                case "stage":
                    t.stageShows = arg == "preview" ? .preview : .sample
                case "range":
                    let r = arg.split(separator: "-").compactMap { Double($0) }
                    t.lossRange = r.count == 2 ? r[0]...r[1] : nil
                case "load":
                    if let r = t.runs.first(where: { $0.name == arg }) {
                        t.load(r)
                    }
                case "nav": m.toggleNav()
                case "wait":
                    try? await Task.sleep(for: .seconds(Double(arg) ?? 1))
                case "until":
                    let w = arg.split(separator: "@").map(String.init)
                    let limit = Date().addingTimeInterval(
                        Double(w.count > 1 ? w[1] : "120") ?? 120)
                    while Date() < limit {
                        if w[0] == "captioned" ? !t.captioning
                            : w[0] == "asked" ? t.askingMeaning
                            : w[0] == "done" ? !t.training
                            : t.phase == w[0] { break }
                        try? await Task.sleep(for: .milliseconds(250))
                    }
                case "draw":
                    try? await Task.sleep(for: .milliseconds(400))
                    Self.drawWindow(to: arg)
                default: break
                }
                try? await Task.sleep(for: .milliseconds(200))
                FileHandle.standardError.write(Data("""
                    snapshot: trainer \(step) items=\(t.items.count) \
                    selected=\(t.selectedItem?.name ?? "-") phase=\(t.phase) \
                    done=\(t.done) total=\(t.total) \
                    loss=\(t.losses.last.map { String(format: "%.4f", $0) } ?? "-") \
                    checkpoints=\(t.checkpoints.count) \
                    previews=\(t.previews.count) job=\(t.job ?? "-") \
                    runs=\(t.runs.map(\.name).joined(separator: ",")) \
                    blocker=\(t.blocker ?? "-") \
                    shown=\(t.stagePath.map { URL(fileURLWithPath: $0).lastPathComponent } ?? "-") \
                    stage=\(t.stageShows == .sample ? "sample" : "preview") \
                    island=\(Int(t.islandWidth)) progress=\(Int(t.progressHeight)) \
                    asking=\(t.askingMeaning) captioning=\(t.captionQueue.count + (t.captioningNow == nil ? 0 : 1)) captioner=\(t.captioner) uncaptioned=\(t.uncaptioned.count) captions=\(t.items.prefix(3).map { $0.captionedBy.isEmpty ? "-" : $0.caption }.joined(separator: " | ")) \
                    lr=\(t.learningRate) model=\(t.modelId) rank=\(t.rank) clips=\(t.items.filter(\.isClip).count) refs=\(t.items.map(\.references.count).reduce(0, +)) \
                    query=\(t.query) found=\(t.shownItems.map(\.name).joined(separator: ",")) tab=\(t.tab == .samples ? "samples" : "settings") \
                    zoom=\(t.stageZoom.map { String(format: "%.2f", $0) } ?? "fit")@\(String(format: "%.3f", t.stageScale)) \
                    outcome=\(t.outcome ?? "-") screen=\(m.screen.rawValue) \
                    flops=\(Self.flopsSummary(m.monitor.load.flops))

                    """.utf8))
            }
        }
    }
}
