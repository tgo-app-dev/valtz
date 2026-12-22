import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: Layer work, memory, the fleet, clicks, the title bar, drags,
// document edits, guides, markup, the tray's panels, crop.

extension AppDelegate {
    @MainActor
    func snapshotLayers(_ m: AppModel, env: [String: String],
                        path: String, delay: Double) async {
        if let m = model, let spec = env["VALTZ_SNAPSHOT_LAYER_OPS"] {
            for step in spec.split(separator: ";") {
                let kv = step.split(separator: "=", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                switch kv[0] {
                case "add": m.addLayer()
                case "source":
                    if let core = m.core, let pid = m.projectId,
                       let pic = m.stageStack {
                        _ = core.layerOp(project: pid, asset: pic.id,
                                         "source", layer: m.activeLayer,
                                         extra: ["source": arg])
                        m.layersChanged()
                    }
                // A file dropped on the selected layer's row.
                case "drop":
                    m.setLayerSource(
                        m.activeLayer,
                        from: URL(fileURLWithPath: arg))
                    try? await Task.sleep(for: .seconds(2))
                // The minus button on that layer ("0": layer 0).
                case "remove": m.removeLayer(Self.layerId(arg))
                case "hide": m.setLayerVisible(Self.layerId(arg), false)
                case "show": m.setLayerVisible(Self.layerId(arg), true)
                case "select": m.selectLayer(Self.layerId(arg))
                case "move":
                    let p = arg.split(separator: ":").map(String.init)
                    if p.count == 2, let by = Int(p[1]) {
                        m.moveLayer(Self.layerId(p[0]), by: by)
                    }
                // Its layers in its place (a layer showing a
                // composition).
                case "decompose":
                    m.decomposeLayer(Self.layerId(arg))
                // Its row's menu's Duplicate Layer.
                case "dup":
                    m.duplicateLayer(Self.layerId(arg))
                // The section's find: "find" its magnifier (opened;
                // "find=<words>" those put in), "ftype=<words>" typed
                // into it, "fkey=down|up|enter|esc" a key posted to
                // it, "fgo=<n>" the n-th match clicked -- each printing
                // what it lists, the mark, the layer selected and
                // whether its row is in sight in the list.
                // "sleep=<s>": held so long (for screencapture -l).
                case "sleep":
                    try? await Task.sleep(
                        for: .seconds(Double(arg) ?? 1))
                // "fold=<folder name>": a layer folder folded or
                // opened, as its chevron does.
                case "fold":
                    if let f = m.stageLayerFolders.first(where: {
                        $0.name == arg }) {
                        m.toggleFolderFolded(f.id)
                    }
                case "find", "ftype", "fkey", "fgo":
                    let pop = {
                        NSApp.windows.first {
                            $0.isVisible && String(describing: type(of: $0))
                                .contains("Popover")
                        }
                    }
                    func post(_ ch: String, _ code: UInt16) {
                        guard let w = pop(), let e = NSEvent.keyEvent(
                            with: .keyDown, location: .zero,
                            modifierFlags: [], timestamp: 0,
                            windowNumber: w.windowNumber, context: nil,
                            characters: ch,
                            charactersIgnoringModifiers: ch,
                            isARepeat: false, keyCode: code) else {
                            return
                        }
                        w.sendEvent(e)
                    }
                    switch kv[0] {
                    case "find":
                        m.layerFind = ""
                        m.layerFindOpen = true
                        try? await Task.sleep(for: .milliseconds(500))
                        if !arg.isEmpty { m.layerFind = arg }
                    case "ftype":
                        for ch in arg {
                            post(String(ch), 0)
                            try? await Task.sleep(for: .milliseconds(40))
                        }
                    case "fkey":
                        let k: (String, UInt16) = switch arg {
                        case "down": ("\u{F701}", 125)
                        case "up": ("\u{F700}", 126)
                        case "esc": ("\u{1b}", 53)
                        default: ("\r", 36)
                        }
                        post(k.0, k.1)
                    default:
                        let found = m.layerFindMatches
                        if let n = Int(arg), found.indices.contains(n) {
                            m.goToLayer(found[n].id)
                        }
                    }
                    try? await Task.sleep(for: .milliseconds(900))
                    let list = m.layerListFrame
                    let row = m.activeLayerRowFrame
                    func r(_ f: CGRect) -> String {
                        "\(Int(f.minX)),\(Int(f.minY)) \(Int(f.width))x\(Int(f.height))"
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: layer-find \(step) open=\(m.layerFindOpen) popover=\(pop() != nil) query=\(m.layerFind.replacingOccurrences(of: " ", with: "_")) matches=\(m.layerFindMatches.map { ($0.id.isEmpty ? "0" : $0.id) + ":" + $0.title.replacingOccurrences(of: " ", with: "_") }.joined(separator: ",")) mark=\(m.layerFindMark) selected=\(m.activeLayer.isEmpty ? "0" : m.activeLayer) inSight=\(list.insetBy(dx: -1, dy: -1).contains(row)) row=\(r(row)) list=\(r(list))\n".utf8))
                // A still's pages (DESIGN §6a): one added after
                // the page shown, that page removed, the stage at
                // a page ("page=2", from 1), the selected layer's
                // pages ("pages=this|from|every").
                case "page-add": m.addPage()
                case "page-remove": m.removePage()
                case "page":
                    if let n = Int(arg) { m.goToPage(n - 1) }
                case "pages":
                    m.setLayerPages(m.activeLayer,
                                    arg == "every" ? .every
                                    : arg == "from" ? .fromHere
                                    : .thisPage)
                // A key toggled on the selected layer's track at
                // the page or frame shown ("key=place").
                case "key":
                    m.toggleKey(arg == "adjust" ? .adjust
                                : arg == "turn" ? .turn : .place)
                // The Crop panel's values ("crop=offset_x:0.3").
                case "crop":
                    let p = arg.split(separator: ":")
                    if p.count == 2, let v = Double(p[1]) {
                        m.setCropValues([String(p[0]): v])
                    }
                case "adjust":
                    let p = arg.split(separator: ":")
                    if p.count == 2, let v = Double(p[1]),
                       let k = ImageAdjustments.Key(
                           rawValue: String(p[0])) {
                        m.setAdjustment(k, v)
                    }
                // An asset of the list put on the stage: a new
                // layer ("newest-image", or an id).
                case "place":
                    let id = arg == "newest-image"
                        ? m.assets.filter {
                            $0.kind == "image" && !$0.isDrawn
                        }.max { $0.created < $1.created }?.id
                        : arg
                    if let id { m.dropAssetOnStage(id) }
                default: break
                }
                try? await Task.sleep(for: .milliseconds(400))
            }
        }
        // Clicks posted to the window ("x,y" in points from its top
        // left; ";" between), as the pointer's would come: each
        // prints what has the focus after it.
        // VALTZ_SNAPSHOT_MEMORY=1|<s>: RAM's popover opened (as a
        // click on its meter opens it), read for s seconds (3), what
        // it shows printed -- each share, the engine's own figures --
        // and drawn to <snapshot>-memory.png (a popover is a window
        // of its own: the capture does not hold it).
        if let m = model, let spec = env["VALTZ_SNAPSHOT_MEMORY"] {
            await Self.snapshotMemory(m, seconds: Double(spec) ?? 3,
                                      to: (path as NSString)
                                          .deletingPathExtension
                                          + "-memory.png")
        }
        // VALTZ_SNAPSHOT_FLEET_SERVING=<member>: the window given
        // over to a fleet job for that member, as one running here
        // shows it -- the mark in sea water -- with no job (its look
        // judged without a member's work). Held 3 s for the light.
        if let m = model, let from = env["VALTZ_SNAPSHOT_FLEET_SERVING"] {
            withAnimation(AppModel.motion) {
                m.fleetServing = FleetServing(
                    job: "snapshot", from: from,
                    title: "A red fox trotting through fresh snow",
                    op: "generate-video", progress: 0.42)
            }
            try? await Task.sleep(for: .seconds(3))
            FileHandle.standardError.write(Data(
                "snapshot: fleet-serving from=\(from)\n".utf8))
        }
        // VALTZ_SNAPSHOT_FLEET_POPOVER=1|<s>: the Fleet meter's
        // popover opened (as a click on it opens it) once a member
        // is connected (60 s at most), read for s seconds (3), each
        // member's TFLOP/s and the paired link printed, drawn to
        // <snapshot>-fleet.png.
        if let m = model, let spec = env["VALTZ_SNAPSHOT_FLEET_POPOVER"] {
            await Self.snapshotFleet(m, seconds: Double(spec) ?? 3,
                                     to: (path as NSString)
                                         .deletingPathExtension
                                         + "-fleet.png")
        }
        // The status bar's context menu, opened by a right-click
        // posted on the bar: its items printed (+ checked), then
        // the one named picked ("-": only looked at).
        if let m = model,
           let spec = env["VALTZ_SNAPSHOT_STATUS_MENU"] {
            try? await Task.sleep(for: .seconds(1))
            for pick in spec.split(separator: ";").map(String.init) {
                let items = await Self.statusMenu(
                    pick: pick == "-" ? nil : pick)
                try? await Task.sleep(for: .milliseconds(400))
                FileHandle.standardError.write(Data(
                    "snapshot: status-menu pick=\(pick) items=\(items) shown=\(Self.statusItems(m))\n".utf8))
            }
        }
        if let m = model, let spec = env["VALTZ_SNAPSHOT_CLICKS"] {
            for c in spec.split(separator: ";") {
                // "hint": the edit-base suggestion waited for.
                if c == "hint" {
                    for _ in 0..<50 where m.baseHint == nil {
                        try? await Task.sleep(for: .milliseconds(100))
                    }
                    try? await Task.sleep(for: .milliseconds(400))
                    FileHandle.standardError.write(Data(
                        "snapshot: hint shown=\(m.baseHint != nil)\n".utf8))
                    continue
                }
                let xy = c.split(separator: ",").compactMap {
                    Double($0)
                }
                guard xy.count == 2 else { continue }
                Self.postClick(x: xy[0], y: xy[1])
                try? await Task.sleep(for: .milliseconds(500))
                m.refreshTextUndo()
                let fr = NSApp.windows.first { $0.isVisible }?
                    .firstResponder
                FileHandle.standardError.write(Data(
                    "snapshot: click \(Int(xy[0])),\(Int(xy[1])) focus=\(fr.map { String(describing: type(of: $0)) } ?? "-") undo=\(m.undoMenuTitle.replacingOccurrences(of: " ", with: "_")) frame=\(m.videoFrame) rate=\(m.videoRate) headers=\(m.trayHeaders) panel=\(m.openPanel.map { "\($0)" } ?? "-") sweep=\(m.markSweep) zoom=\(m.currentViewer.zoomText) fit=\(m.currentViewer.fitting) \(Self.cardSummary(m)) temporary=\(m.temporaryPreviewOnStage) liveImage=\(m.stage.a.map { "\($0.width)x\($0.height)" } ?? "-")\n".utf8))
            }
        }
        // The TITLE's panel (ProjectFile.swift), in turn: "open",
        // "close", "name:<n>", "tags:a,b", "lock:on|off", "edit" (a
        // layer added, as a change refused while locked is) -- each
        // printing `snapshot: title-panel <step> open= name= path=
        // tags= locked= autosave= icon= last= dirty= windows=` --
        // `autosave:<off|generation|5m|1m>` its Auto Save, `wait:<s>`, `draw:<png>`
        // the panel drawn (VALTZ_SNAPSHOT_LOCK_ANSWER
        // answers the lock's alert: unlock | duplicate | cancel).
        if let m = model, let spec = env["VALTZ_SNAPSHOT_TITLE_PANEL"] {
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                switch kv[0] {
                case "open":
                    m.titlePanelOpen = true
                    m.refreshProjectFile()
                case "close": m.titlePanelOpen = false
                case "name": m.renameProjectFile(arg)
                case "tags":
                    m.setProjectTags(arg.split(separator: ",")
                        .map(String.init))
                case "lock": m.setProjectLocked(arg != "off")
                case "autosave": m.setProjectAutoSave(arg)
                case "wait":
                    try? await Task.sleep(for: .seconds(Double(arg) ?? 1))
                case "draw":
                    // The panel drawn (a popover: its own window).
                    if let w = NSApp.windows.first(where: {
                        $0.className.contains("Popover") && $0.isVisible
                    }), let v = w.contentView {
                        let rep = v.bitmapImageRepForCachingDisplay(
                            in: v.bounds)
                        if let rep {
                            v.cacheDisplay(in: v.bounds, to: rep)
                            try? rep.representation(using: .png,
                                                    properties: [:])?
                                .write(to: URL(fileURLWithPath: arg))
                        }
                    }
                case "edit":
                    if let c = m.assets.first(where: \.isComposition) {
                        let r = m.core?.layerOp(project: m.projectId ?? "",
                                                asset: c.id, "add",
                                                layer: "")
                        if r?.ok == false { m.flash(r?.message ?? "",
                                                    level: .error) }
                    }
                default: break
                }
                try? await Task.sleep(for: .milliseconds(900))
                m.refreshProjectFile()
                let f = m.projectFile
                FileHandle.standardError.write(Data(
                    "snapshot: title-panel \(step) open=\(m.titlePanelOpen) name=\(m.windowTitle) path=\(f?.path ?? "-") tags=\((f?.tags ?? []).joined(separator: ",")) locked=\(m.document.locked) autosave=\(m.document.autosave) icon=\(m.document.autosave != "off" && !m.titlePanelOpen) last=\(m.lastAutoSave.map { "\(Int($0.timeIntervalSinceNow))s" } ?? "-") dirty=\(m.document.dirty) windows=\(EditorWindows.shared.models.count) notice=\(m.notice?.text ?? "-")\n".utf8))
            }
        }
        // The title bar's groups at this window's width
        // (VALTZ_SNAPSHOT_TITLE_MORE=1: its ">>" panel opened):
        // `snapshot: title-bar width= name= more=`.
        if let m = model, env["VALTZ_SNAPSHOT_TITLE_MORE"] != nil {
            try? await Task.sleep(for: .milliseconds(600))
            m.titleMoreOpen = true
            try? await Task.sleep(for: .milliseconds(600))
        }
        if let m = model, env["VALTZ_SNAPSHOT_TITLE_BAR"] != nil {
            FileHandle.standardError.write(Data(
                "snapshot: title-bar width=\(Int(m.titleBarWidth)) name=\(Int(m.titleFieldWidth)) more=\(m.titleMoreOpen) fit=\(m.titleBarFit.map { "\($0)" }.joined(separator: ",")) shown=\(m.titleFitShown.map { "\($0)" }.joined(separator: ",")) groups=\(m.titleGroupWidths.map { "\($0.key):\(Int($0.value))" }.sorted().joined(separator: ",")) \(TitleBarZoom.items(m.editorWindow))\n".utf8))
        }
        // Double-clicks on the TITLE BAR through the app's event
        // queue, as a hand's come ("x,y;..." points from the window's
        // top left): each printing `snapshot: title-double x,y
        // frame=x,y,wxh visible=x,y,wxh` (TitleBarZoom).
        if let spec = env["VALTZ_SNAPSHOT_TITLE_DOUBLE"] {
            for d in spec.split(separator: ";") {
                let xy = d.split(separator: ",").compactMap {
                    Double($0)
                }
                guard xy.count == 2, let win = model?.editorWindow
                else { continue }
                let p = NSPoint(x: xy[0], y: win.frame.height - xy[1])
                for (type, n) in [(NSEvent.EventType.leftMouseDown, 1),
                                  (.leftMouseUp, 1),
                                  (.leftMouseDown, 2), (.leftMouseUp, 2)] {
                    if let ev = NSEvent.mouseEvent(
                        with: type, location: p, modifierFlags: [],
                        timestamp: ProcessInfo.processInfo.systemUptime,
                        windowNumber: win.windowNumber, context: nil,
                        eventNumber: 0, clickCount: n, pressure: 1) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                    try? await Task.sleep(for: .milliseconds(60))
                }
                try? await Task.sleep(for: .milliseconds(900))
                func box(_ r: NSRect?) -> String {
                    guard let r else { return "-" }
                    return "\(Int(r.minX)),\(Int(r.minY)),\(Int(r.width))x\(Int(r.height))"
                }
                FileHandle.standardError.write(Data(
                    "snapshot: title-double \(d) frame=\(box(win.frame)) visible=\(box(win.screen?.visibleFrame))\n".utf8))
            }
        }
        // Drags posted to the window ("x,y>x2,y2" in points from
        // its top left; ";" between), as the pointer's would come:
        // each prints the stacked inspector's shares after it.
        if let m = model, let spec = env["VALTZ_SNAPSHOT_DRAGS"] {
            for d in spec.split(separator: ";") {
                // "x,y*2": a double-click there.
                if d.hasSuffix("*2") {
                    let xy = d.dropLast(2).split(separator: ",")
                        .compactMap { Double($0) }
                    if xy.count == 2 {
                        await Self.postDoubleClick(x: xy[0], y: xy[1])
                        try? await Task.sleep(for: .milliseconds(600))
                        FileHandle.standardError.write(Data(
                            "snapshot: double-click \(d)\n".utf8))
                    }
                    continue
                }
                let ends = d.split(separator: ">").map {
                    $0.split(separator: ",").compactMap { Double($0) }
                }
                guard ends.count == 2, ends[0].count == 2,
                      ends[1].count == 2 else { continue }
                await Self.postDrag(from: (ends[0][0], ends[0][1]),
                                    to: (ends[1][0], ends[1][1]))
                try? await Task.sleep(for: .milliseconds(500))
                FileHandle.standardError.write(Data(
                    "snapshot: drag \(d) panels=\(Self.panelSummary(m)) inspectorWidth=\(Int(m.inspectorShownWidth))/\(Int(m.inspectorWidth))@\(Int(m.rootWidth)) frame=\(m.videoFrame) rate=\(m.videoRate) timelineRows=\(m.timelineRows) timeline=\(m.timelineOpen)\n".utf8))
            }
        }
        // The project as a document (DESIGN §5b), in turn: "undo",
        // "redo", "save", "saveas:<path>", "revert" -- each prints
        // `snapshot: edit <step> dirty= undo= redo=`.
        if let m = model, let spec = env["VALTZ_SNAPSHOT_EDIT"] {
            for step in spec.split(separator: ";").map(String.init) {
                try? await Task.sleep(for: .milliseconds(600))
                if step == "undo" {
                    m.undoProject()
                } else if step == "redo" {
                    m.redoProject()
                } else if step == "save" {
                    // Untitled, Save is Save As: its panel would
                    // wait for a person.
                    if !m.document.untitled && !m.isAnonymous {
                        m.saveDocument()
                    }
                } else if step.hasPrefix("saveas:") {
                    m.save(as: URL(fileURLWithPath: String(
                        step.dropFirst("saveas:".count))))
                } else if step == "revert" {
                    m.revertDocument(confirm: false)
                }
                try? await Task.sleep(for: .milliseconds(400))
                FileHandle.standardError.write(Data(
                    "snapshot: edit \(step) dirty=\(m.document.dirty) undo=\(m.document.undo ?? "-") redo=\(m.document.redo ?? "-") title=\(m.windowTitle.replacingOccurrences(of: " ", with: "_"))\n".utf8))
            }
        }
        // A file dropped on the stage: instantiated at the
        // selected layer.
        if let m = model, let f = env["VALTZ_SNAPSHOT_STAGE_DROP"] {
            _ = m.dropFilesOnStage([URL(fileURLWithPath: f)])
            try? await Task.sleep(for: .seconds(2))
        }
        // The GUIDES (their marks beside the stage): "show" (View
        // › Show Guides), "add:h@120" / "add:v@300" (the "+"'s,
        // at a pixel), "move:h1@200", "remove:v0", "reset" (View ›
        // Reset Guides), "edit:h0" (its number typed over),
        // "click:h0" (its number clicked through the window),
        // "type:150" / "enter" / "esc" (keys to what has the
        // keyboard), "key:up|down|sup|sdown" (an arrow, ⇧),
        // "minus:h0" (its "−" clicked), "tdrag:h0:40" (its
        // triangle dragged 40 points down -- right for a
        // vertical one's), "zoom:in|out|fit", "wait:1" --
        // each printing `snapshot: guides <step> set= byHand=
        // canvas= rect= marks= editing= dirty=`.
        if let m = model, let spec = env["VALTZ_SNAPSHOT_GUIDE_OPS"] {
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                func ref(_ s: String) -> GuideRef? {
                    guard let k = s.first, k == "h" || k == "v",
                          let i = Int(s.dropFirst()) else {
                        return nil
                    }
                    return GuideRef(horizontal: k == "h", index: i)
                }
                let at = arg.split(separator: "@").map(String.init)
                var wait = 0.6
                switch kv[0] {
                case "show": m.showsGuides = arg != "off"
                case "add":
                    if at.count == 2, let px = Double(at[1]) {
                        m.addGuide(horizontal: at[0] == "h", at: px)
                    }
                case "move":
                    if at.count == 2, let r = ref(at[0]),
                       let px = Double(at[1]) {
                        m.moveGuide(r, to: px)
                    }
                case "remove":
                    if let r = ref(arg) { m.removeGuide(r) }
                case "reset": m.resetGuides()
                case "edit": m.guideEditing = ref(arg)
                // The stage zoomed as the title bar's buttons
                // zoom it: "zoom:in", "zoom:out", "zoom:fit".
                case "zoom":
                    m.zoom(arg == "in" ? .zoomIn
                           : arg == "out" ? .zoomOut : .fit)
                case "click", "minus":
                    if let r = ref(arg),
                       let p = Self.guideMarkPoint(m, r,
                                                   part: kv[0]) {
                        await Self.postDrag(from: (p.x, p.y),
                                            to: (p.x, p.y))
                    }
                // Its triangle dragged so many points along its
                // edge ("tdrag:h0:40", down or right), through
                // the window.
                case "tdrag":
                    let p = arg.split(separator: ":")
                    if p.count == 2, let r = ref(String(p[0])),
                       let d = Double(p[1]),
                       let a = Self.guideMarkPoint(m, r,
                                                   part: "triangle") {
                        let (x, y) = (Double(a.x), Double(a.y))
                        let b: (Double, Double) = r.horizontal
                            ? (x, y + d) : (x + d, y)
                        await Self.postDrag(from: (x, y), to: b)
                    }
                // An arrow to what has the keyboard: "key:up",
                // "down", "sup" / "sdown" with ⇧.
                case "key":
                    let up = arg.hasSuffix("up")
                    if let w = m.editorWindow,
                       let ev = NSEvent.keyEvent(
                           with: .keyDown, location: .zero,
                           modifierFlags: arg.hasPrefix("s")
                               ? [.numericPad, .function, .shift]
                               : [.numericPad, .function],
                           timestamp: 0,
                           windowNumber: w.windowNumber,
                           context: nil,
                           characters: up ? "\u{F700}" : "\u{F701}",
                           charactersIgnoringModifiers:
                               up ? "\u{F700}" : "\u{F701}",
                           isARepeat: false,
                           keyCode: up ? 126 : 125) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                case "type": Self.sendKeys(m, arg)
                case "enter": Self.sendKeys(m, "\r")
                case "esc": Self.sendKeys(m, "\u{1b}")
                case "wait": wait = Double(arg) ?? 1
                default: break
                }
                try? await Task.sleep(for: .seconds(wait))
                print("snapshot: guides \(step) \(Self.guideSummary(m))")
            }
        }
        // Markup, through the pointer as the stage sends it
        // (canvas pixels): "tool=rect|color=#ff0000ff|drag=10,10;
        // 200,120|click=50,50|key=delete|text=Hi|pixels|..."
        if let m = model, let spec = env["VALTZ_SNAPSHOT_MARKUP_OPS"] {
            m.markupOpen = true
            try? await Task.sleep(for: .milliseconds(300))
            for step in spec.split(separator: "|") {
                await ValtzApp.markupStep(m, String(step))
                try? await Task.sleep(for: .milliseconds(450))
            }
        }
        if let panel = env["VALTZ_SNAPSHOT_PANEL"] {
            withAnimation(AppModel.motion) {
                m.openPanel = ComposerPanel.allCases.first {
                    "\($0)" == panel
                } ?? .generate
            }
        }
        // The navigation bar: shown, as a first launch shows it;
        // `0` hidden (window points as before it was there).
        if let v = env["VALTZ_SNAPSHOT_NAV"] { m.navOpen = v != "0" }
        // Adjustments on the picture to edit, before Start
        // ("exposure=0.4,vibrance=0.3"): the model gets them.
        if let spec = env["VALTZ_SNAPSHOT_BASE_ADJUST"] {
            for _ in 0..<40 where !m.adjustsBase {
                try? await Task.sleep(for: .milliseconds(100))
            }
            m.adjustments = Self.adjustments(spec)
            withAnimation(AppModel.motion) { m.openPanel = .adjust }
            try? await Task.sleep(for: .seconds(1))
        }
        // The Crop panel: values on the picture on the stage
        // ("scale=0.7,rotate=10,pad_a=0"), editing, the guides; a
        // clip's marks ("12,35") and where its player is.
        if let spec = env["VALTZ_SNAPSHOT_CROP"] {
            for _ in 0..<40 where !m.canAdjust {
                try? await Task.sleep(for: .milliseconds(100))
            }
            var kv: [String: Double] = [:]
            for (k, v) in Self.adjustments(spec).json { kv[k] = v }
            for part in spec.split(separator: ",") {
                let p = part.split(separator: "=")
                if p.count == 2, let v = Double(p[1]) {
                    kv[String(p[0])] = v
                }
            }
            m.setCropValues(kv)
        }
        // The Crop card's wheels turned, as a drag of so many
        // points does ("offx:40;zoomx:50;lock:off;zoomy:-30"),
        // each printing the placement.
        if let spec = env["VALTZ_SNAPSHOT_CROP_JOG"] {
            for step in spec.split(separator: ";") {
                let kv = step.split(separator: ":")
                guard kv.count == 2 else { continue }
                if kv[0] == "lock" {
                    m.cropZoomLocked = kv[1] != "off"
                } else if let e = ["clipt": CropEdge.top,
                                   "clipr": .right, "clipb": .bottom,
                                   "clipl": .left][String(kv[0])],
                          let pts = Double(kv[1]) {
                    // A clipped edge's wheel ("clipt:40").
                    m.nudgeCropClip(e, by: pts * CropEdge.jogPerPoint)
                } else if let pts = Double(kv[1]) {
                    let f: CropField = switch kv[0] {
                    case "offx": .offsetX
                    case "offy": .offsetY
                    case "zoomy": .scaleY
                    default: .scaleX
                    }
                    m.nudgeCropPlacement(f, by: pts * f.jogPerPoint)
                }
                try? await Task.sleep(for: .milliseconds(300))
                let c = m.crop
                let v = [c.offsetX, c.offsetY, c.scaleX, c.scaleY]
                    .map { String(format: "%.3f", $0) }
                    .joined(separator: ",")
                let clip = c.clip.map { String(format: "%.4f", $0) }
                    .joined(separator: ",")
                print("snapshot: crop-jog \(step) crop=\(v) clip=\(clip) locked=\(m.cropZoomLocked) clipKeys=\(m.keyFrames(.clip))")
            }
        }
    }
}
