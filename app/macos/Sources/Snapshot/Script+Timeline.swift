import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: Marks, the timeline, keys, upscale, playback, a look's frames,
// capture into the prompt's row.

extension AppDelegate {
    @MainActor
    func snapshotTimeline(_ m: AppModel, env: [String: String],
                          path: String, delay: Double) async {
        // The Trim panel's marks set where the player is, and its
        // transport: "seek:2500;in;play;wait:1;pause;out", each
        // printing where the player is on the timeline and in
        // the clip.
        if let spec = env["VALTZ_SNAPSHOT_MARKS"] {
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":").map(String.init)
                AudioScrubber.lastFrames = 0
                switch kv[0] {
                case "seek":
                    m.seekVideo(to: Int(kv.last ?? "") ?? 0)
                case "step":
                    m.stepVideo(Int(kv.last ?? "") ?? 1)
                case "begin", "end":
                    m.seekClipEdge(end: kv[0] == "end")
                // An arrow key as the keyboard sends it (⇧ with
                // "sleft" / "sright").
                case "key" where kv.last == "space":
                    Self.postSpace(m)
                case "key":
                    let a = kv.last ?? ""
                    let left = a.hasSuffix("left")
                    if let w = m.editorWindow,
                       let ev = NSEvent.keyEvent(
                           with: .keyDown, location: .zero,
                           modifierFlags: a.hasPrefix("s")
                               ? [.shift, .numericPad, .function]
                               : [.numericPad, .function],
                           timestamp: 0,
                           windowNumber: w.windowNumber,
                           context: nil,
                           characters: left ? "\u{F702}" : "\u{F703}",
                           charactersIgnoringModifiers:
                               left ? "\u{F702}" : "\u{F703}",
                           isARepeat: false,
                           keyCode: left ? 123 : 124) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                case "in", "out":
                    m.setMark(in: kv[0] == "in")
                case "play": m.playVideo(rate: 1)
                case "pause": m.playVideo(rate: 0)
                default: break
                }
                let wait = kv[0] == "wait"
                    ? Double(kv.last ?? "") ?? 1 : 0.8
                try? await Task.sleep(for: .seconds(wait))
                // One interpolation: a chain of + took the type
                // checker past its time limit.
                let markIn = m.trim.markIn ?? -1
                let markOut = m.trim.markOut ?? -1
                let stage = m.currentClip?.name ?? "-"
                let heard = "\(AudioScrubber.lastFrames)@\(String(format: "%.3f", AudioScrubber.lastPeak))"
                print("snapshot: mark \(step) frame=\(m.videoFrame) clip=\(m.sourceFrameAtPlayhead) in=\(markIn) out=\(markOut) rate=\(m.videoRate) heard=\(heard) stage=\(stage)")
            }
        }
        // The TIMELINE in the prompt's place, in turn: "open",
        // "close", "rows=+1", "zoom=in|out|fit|4", "seek=48",
        // "next", "prev", "step=-1", "key=left", "play", "pause",
        // "scissors=on", "cut=1@60" (layer 0 is "0"),
        // "slide=1:24", "drop=newest-audio@1:30" (a row's layer, or
        // "top"; "newest-composition" New's last), and the pointer
        // through the view itself --
        // "click=60@0" (a frame on a row, from the top),
        // "drag=0:12>40" (a row's clip by its frame 12, to 40),
        // "undo", "redo", "panel=trim" (a card under it; "none"),
        // "continue=2" (the clip's Continue from its last 2 s),
        // "editor" (the Prompt Editor in or out),
        // "eye=1" (a row's eye clicked), "fold=0" (a folder's
        // fold), "hdrag=0>2" (a header dragged to the gap above
        // row 2; "hdrag=3>1.5" onto row 1's middle),
        // TRANSITIONS: "cmd=down|up" (⌘ through the app's event
        // path: the selected layer's overlaps highlighted),
        // "cmdclick=96@1" (a click with ⌘ held), "tmenu=0" (a
        // transition's menu, its items printed; "tmenu=0:dip-black"
        // one picked, "remove" its last), "thit=0" (what a click on
        // its arrow's badge finds),
        // KEYS: "kdrag=0:30>40" (a key's dot dragged from its frame
        // to another, through the view; "khold=" the same left
        // held, for the capture), "ktip=0:30" (its bar's tooltip,
        // zoomed out), "mtip=0:30" (a bookmark's flag's),
        // "wait=2" -- each printing the timeline as it is.
        if let spec = env["VALTZ_SNAPSHOT_TIMELINE_VIEW"] {
            func layerArg(_ s: Substring) -> String {
                s == "0" ? "" : String(s)
            }
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: "=", maxSplits: 1)
                let key = kv.first.map(String.init) ?? ""
                let arg = kv.count > 1 ? String(kv[1]) : ""
                var wait = 0.8
                switch key {
                case "open", "close":
                    m.showTimeline(key == "open")
                case "rows":
                    if arg.hasPrefix("+") || arg.hasPrefix("-") {
                        m.timelineRows(by: Int(arg) ?? 0)
                    } else if let n = Int(arg) {
                        m.timelineRows(by: n - m.timelineRows)
                    }
                case "zoom":
                    m.zoomTimeline(to: arg == "in"
                        ? m.timelineZoom * 1.6
                        : arg == "out" ? m.timelineZoom / 1.6
                        : arg == "fit" ? 1 : Double(arg) ?? 1)
                case "seek": m.timelineSeek(Int(arg) ?? 0)
                case "next", "prev": m.timelineEvent(next: key == "next")
                case "step": m.timelineStep(Int(arg) ?? 1)
                case "play": m.playVideo(rate: 1)
                case "pause": m.playVideo(rate: 0)
                case "scissors": m.timelineCutting = arg != "off"
                case "key" where arg == "space":
                    Self.postSpace(m)
                // "s" / "esc": the scissors' keys, posted through the
                // app's event path as a real key's.
                // "draw=<file.png>": the window drawn (AppKit's).
                case "draw": Self.drawWindow(to: arg)
                // "cd": ⌘D, Edit › Deselect -- the layer let go (no
                // markup selected): `selected=-`, `clipEdge=`.
                case "key" where arg == "cd":
                    if let w = m.editorWindow,
                       let ev = NSEvent.keyEvent(
                           with: .keyDown, location: .zero,
                           modifierFlags: [.command], timestamp: 0,
                           windowNumber: w.windowNumber, context: nil,
                           characters: "d",
                           charactersIgnoringModifiers: "d",
                           isARepeat: false, keyCode: 2) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                // "back": Backspace -- the selected layer taken off,
                // asked (VALTZ_SNAPSHOT_REMOVE_ANSWER=remove|cancel).
                case "key" where arg == "back":
                    if let w = m.editorWindow,
                       let ev = NSEvent.keyEvent(
                           with: .keyDown, location: .zero,
                           modifierFlags: [], timestamp: 0,
                           windowNumber: w.windowNumber, context: nil,
                           characters: "\u{7F}",
                           charactersIgnoringModifiers: "\u{7F}",
                           isARepeat: false, keyCode: 51) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                case "key" where arg == "s" || arg == "esc":
                    let esc = arg == "esc"
                    if let w = m.editorWindow,
                       let ev = NSEvent.keyEvent(
                           with: .keyDown, location: .zero,
                           modifierFlags: [], timestamp: 0,
                           windowNumber: w.windowNumber, context: nil,
                           characters: esc ? "\u{1B}" : "s",
                           charactersIgnoringModifiers:
                               esc ? "\u{1B}" : "s",
                           isARepeat: false, keyCode: esc ? 53 : 1) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                case "key":
                    // "cleft" / "cright": with ⌘ (the previous / next
                    // event); "sleft" / "sright" with ⇧ (ten).
                    let left = arg.hasSuffix("left")
                    var mods: NSEvent.ModifierFlags = [.numericPad,
                                                       .function]
                    if arg.hasPrefix("c") { mods.insert(.command) }
                    if arg.hasPrefix("s") { mods.insert(.shift) }
                    if let w = m.editorWindow,
                       let ev = NSEvent.keyEvent(
                           with: .keyDown, location: .zero,
                           modifierFlags: mods,
                           timestamp: 0,
                           windowNumber: w.windowNumber,
                           context: nil,
                           characters: left ? "\u{F702}" : "\u{F703}",
                           charactersIgnoringModifiers:
                               left ? "\u{F702}" : "\u{F703}",
                           isARepeat: false,
                           keyCode: left ? 123 : 124) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                case "cut", "slide":
                    let p = arg.split(separator: key == "cut" ? "@"
                                                              : ":")
                    if p.count == 2, let f = Int(p[1]) {
                        if key == "cut" {
                            m.cutTimelineLayer(layerArg(p[0]), at: f)
                        } else {
                            m.slideTimelineLayer(layerArg(p[0]),
                                                 to: f)
                        }
                    }
                    wait = 1.5
                case "drop", "vdrop":
                    let p = arg.split(separator: "@")
                    let made = m.assets.filter {
                        $0.head > 0 && !$0.isDrawn
                    }
                    let a: AssetDTO? = switch p.first ?? "" {
                    case "newest-video":
                        made.last { $0.kind == "video" }
                    case "newest-image":
                        made.last { $0.kind == "image" }
                    case "newest-audio":
                        made.last { $0.kind == "audio" }
                    // The composition made last (New's).
                    case "newest-composition":
                        m.assets.filter(\.isComposition)
                            .max { $0.created < $1.created }
                    default:
                        m.asset(id: String(p.first ?? ""))
                    }
                    let at = p.count > 1
                        ? p[1].split(separator: ":") : []
                    // `vdrop=<asset>@<row>:<frame>`: through the
                    // view's own placing (the track view's: above
                    // the track's top layer).
                    if key == "vdrop", let a, at.count == 2,
                       let r = Int(at[0]), let f = Int(at[1]) {
                        _ = TimelineNSView.shown?.drop(asset: a.id,
                                                       row: r, frame: f)
                    } else if let a, at.count == 2, let f = Int(at[1]) {
                        m.dropOnTimeline(
                            asset: a.id,
                            above: at[0] == "top" ? nil
                                : layerArg(at[0]),
                            at: f)
                    }
                    wait = 1.5
                // A row's eye clicked ("eye=1"), its header
                // dragged to the gap above another ("hdrag=0>2";
                // rows from the top, the gap under the last is
                // their count).
                // A header's name: "hname=<row>" double-clicked
                // through the view, "type=<text>" typed into what
                // has the keyboard, "enter" / "esc".
                // "x,y>x2,y2": a drag posted to the window, points
                // from its top left -- the headers' column's edge.
                case "wdrag":
                    let ends = arg.split(separator: ">").map {
                        $0.split(separator: ",").compactMap { Double($0) }
                    }
                    if ends.count == 2, ends[0].count == 2,
                       ends[1].count == 2 {
                        await Self.postDrag(from: (ends[0][0], ends[0][1]),
                                            to: (ends[1][0], ends[1][1]))
                    }
                    FileHandle.standardError.write(Data(
                        "snapshot: timeline-wdrag nameWidth=\(Int(m.timelineNameWidth))\n".utf8))
                case "hname":
                    if let r = Int(arg),
                       let pt = TimelineNSView.shown?
                           .windowPoint(header: r) {
                        await Self.postDoubleClick(x: pt.x, y: pt.y)
                    }
                case "type", "enter", "esc":
                    Self.sendKeys(m, key == "enter" ? "\r"
                                  : key == "esc" ? "\u{1b}" : arg)
                // The player's line dragged past the tracks' edge
                // and held there: "scrubpast=60:left:1.5" -- pressed
                // on the ruler at frame 60 ("here": the player's), 30
                // points past the left
                // edge (right: past the right), 1.5 s, let go --
                // printing `snapshot: timeline-scrub scroll=x/max
                // frame= inSight=`: the line in the tracks shown.
                case "scrubpast":
                    let q = arg.split(separator: ":").map(String.init)
                    // "here": where the player is.
                    let start = q.first == "here" ? m.videoFrame
                        : q.first.flatMap { Int($0) }
                    if q.count == 3, let f = start,
                       let hold = Double(q[2]),
                       let v = TimelineNSView.shown,
                       let a = v.windowPoint(ruler: f),
                       let b = v.windowPoint(pastSide: q[1] == "right",
                                             by: 30) {
                        await Self.postDrag(from: (a.x, a.y),
                                            to: (b.x, b.y),
                                            release: false)
                        try? await Task.sleep(for: .seconds(hold))
                        let at = m.videoFrame
                        let seen = v.windowPoint(ruler: at).map {
                            p -> Bool in
                            let l = v.windowPoint(pastSide: false,
                                                  by: 0)?.x ?? 0
                            let r = v.windowPoint(pastSide: true,
                                                  by: 0)?.x ?? 0
                            return p.x >= l && p.x <= r
                        } ?? false
                        FileHandle.standardError.write(Data(
                            "snapshot: timeline-scrub scroll=\(v.scrollXSummary) frame=\(at) inSight=\(seen)\n".utf8))
                        await Self.postDrag(from: (b.x, b.y),
                                            to: (b.x, b.y), up: true)
                    }
                    wait = 1.5
                // The top edge's cursor, step by step, the REAL
                // pointer warped (no event: the window server's
                // tracking moves nothing): "edgecursor" -- onto the
                // handle and entered; 20 points above it and, as a
                // slow crossing upward ordered them, its exit then a
                // late cursorUpdate; then a move posted there (its
                // watch). Each printing `snapshot: timeline-edge
                // <step> over= cursor=updown|arrow|other watching=`.
                case "edgecursor":
                    try? await Task.sleep(for: .seconds(1))
                    if let h = TimelineHeightHandle.HandleView.shown,
                       let w = h.window {
                        let saved = CGEvent(source: nil)?.location
                        let top = NSScreen.screens.first?.frame.maxY ?? 0
                        let r = w.convertToScreen(
                            h.convert(h.bounds, to: nil))
                        func warp(_ up: CGFloat) -> NSPoint {
                            CGWarpMouseCursorPosition(CGPoint(
                                x: r.midX, y: top - (r.midY + up)))
                            return w.convertPoint(fromScreen: NSPoint(
                                x: r.midX, y: r.midY + up))
                        }
                        func ev(_ t: NSEvent.EventType,
                                _ at: NSPoint) -> NSEvent? {
                            t == .mouseMoved
                                ? NSEvent.mouseEvent(
                                    with: t, location: at,
                                    modifierFlags: [], timestamp: 0,
                                    windowNumber: w.windowNumber,
                                    context: nil, eventNumber: 0,
                                    clickCount: 0, pressure: 0)
                                : NSEvent.enterExitEvent(
                                    with: t, location: at,
                                    modifierFlags: [], timestamp: 0,
                                    windowNumber: w.windowNumber,
                                    context: nil, eventNumber: 0,
                                    trackingNumber: 0, userData: nil)
                        }
                        func say(_ step: String) {
                            let c = NSCursor.current
                            let n = c == .resizeUpDown ? "updown"
                                : c == .arrow ? "arrow" : "other"
                            FileHandle.standardError.write(Data(
                                "snapshot: timeline-edge \(step) over=\(h.pointerOver) cursor=\(n) watching=\(h.watching) mouse=\(NSEvent.mouseLocation)\n".utf8))
                        }
                        var chain = ""
                        var sv: NSView? = h
                        while let x = sv {
                            chain += " \(type(of: x))@\(x.frame)"
                            sv = x.superview
                        }
                        let areas = h.trackingAreas.map { "\($0.rect)" }
                        let tl = TimelineNSView.shown
                        FileHandle.standardError.write(Data(
                            "snapshot: timeline-edge views bounds=\(h.bounds) visible=\(h.visibleRect) areas=\(areas) timeline=\(tl.map { "\($0.bounds)/\($0.visibleRect)" } ?? "-") chain=\(chain)\n".utf8))
                        let on = warp(0)
                        if let e = ev(.mouseEntered, on) {
                            h.mouseEntered(with: e)
                        }
                        say("entered")
                        let off = warp(20)
                        if let e = ev(.mouseExited, off) {
                            h.mouseExited(with: e)
                            h.cursorUpdate(with: e)
                        }
                        say("exit+late-update")
                        try? await Task.sleep(for: .milliseconds(100))
                        say("next-turn")
                        _ = warp(0)
                        h.settle()
                        say("back-on")
                        let off2 = warp(20)
                        if let e = ev(.mouseMoved, off2) {
                            NSApp.postEvent(e, atStart: false)
                        }
                        try? await Task.sleep(for: .milliseconds(200))
                        say("moved-off")
                        // And its drag, through the window's own path:
                        // pressed on it, 40 points up, let go.
                        let rows0 = m.timelineRows
                        let mid = w.convertPoint(fromScreen: NSPoint(
                            x: r.midX, y: r.midY))
                        for (t, dy) in [(NSEvent.EventType.leftMouseDown,
                                         0.0),
                                        (.leftMouseDragged, 20.0),
                                        (.leftMouseDragged, 40.0),
                                        (.leftMouseUp, 40.0)] {
                            if let e = NSEvent.mouseEvent(
                                with: t,
                                location: NSPoint(x: mid.x,
                                                  y: mid.y + dy),
                                modifierFlags: [], timestamp: 0,
                                windowNumber: w.windowNumber,
                                context: nil, eventNumber: 0,
                                clickCount: 1, pressure: 1) {
                                NSApp.postEvent(e, atStart: false)
                            }
                            try? await Task.sleep(for: .milliseconds(80))
                        }
                        FileHandle.standardError.write(Data(
                            "snapshot: timeline-edge dragged rows=\(rows0)>\(m.timelineRows)\n".utf8))
                        if let saved { CGWarpMouseCursorPosition(saved) }
                    }
                // A header dragged past the rows' edge and held
                // there: "hdragpast=0:bottom:2" -- row 0's, 20
                // points below the rows, 2 s, then let go.
                case "hdragpast":
                    let q = arg.split(separator: ":").map(String.init)
                    if q.count == 3, let i = Int(q[0]),
                       let hold = Double(q[2]),
                       let v = TimelineNSView.shown,
                       let a = v.windowPoint(header: i),
                       let b = v.windowPoint(past: q[1] == "bottom",
                                             by: 20) {
                        await Self.postDrag(from: (a.x, a.y),
                                            to: (b.x, b.y),
                                            release: false)
                        try? await Task.sleep(for: .seconds(hold))
                        FileHandle.standardError.write(Data(
                            "snapshot: timeline-held scroll=\(v.scrollSummary)\n".utf8))
                        await Self.postDrag(from: (b.x, b.y),
                                            to: (b.x, b.y), up: true)
                    }
                    wait = 1.5
                case "eye", "hdrag", "fold", "lock":
                    let v = TimelineNSView.shown
                    let p = arg.split(separator: ">")
                        .compactMap { Int($0) }
                    if key == "lock", let r = p.first,
                       let pt = v?.windowPoint(header: r, lock: true) {
                        await Self.postDrag(from: (pt.x, pt.y),
                                            to: (pt.x, pt.y))
                    } else if key == "fold", let r = p.first,
                       let pt = v?.windowPoint(header: r, fold: true) {
                        await Self.postDrag(from: (pt.x, pt.y),
                                            to: (pt.x, pt.y))
                    } else if key == "eye", let r = p.first,
                       let pt = v?.windowPoint(header: r, eye: true) {
                        await Self.postDrag(from: (pt.x, pt.y),
                                            to: (pt.x, pt.y))
                    } else if let i = p.first,
                              let g = arg.split(separator: ">")
                                  .last.flatMap({ Double($0) }),
                              let a = v?.windowPoint(header: i),
                              let b = v?.windowPoint(header: i,
                                                     gap: g) {
                        await Self.postDrag(from: (a.x, a.y),
                                            to: (b.x, b.y))
                    }
                    wait = 1.5
                case "cmd":
                    if let w = m.editorWindow,
                       let ev = NSEvent.keyEvent(
                           with: .flagsChanged, location: .zero,
                           modifierFlags: arg == "up" ? []
                               : [.command],
                           timestamp: ProcessInfo.processInfo
                               .systemUptime,
                           windowNumber: w.windowNumber,
                           context: nil, characters: "",
                           charactersIgnoringModifiers: "",
                           isARepeat: false, keyCode: 55) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                case "cmdclick":
                    let p = arg.split(separator: "@")
                    if p.count == 2, let f = Int(p[0]),
                       let r = Int(p[1]),
                       let pt = TimelineNSView.shown?.windowPoint(
                           frame: f, row: r) {
                        await Self.postDrag(from: (pt.x, pt.y),
                                            to: (pt.x, pt.y),
                                            flags: [.command])
                    }
                    wait = 1.5
                case "tmenu":
                    let p = arg.split(separator: ":")
                    if let n = Int(p.first ?? ""),
                       let menu = TimelineNSView.shown?
                           .transitionMenu(n) {
                        let items = menu.items.filter {
                            !$0.isSeparatorItem
                        }.map {
                            ($0.identifier?.rawValue ?? "?")
                                + ($0.state == .on ? "+" : "")
                        }
                        print("snapshot: timeline-tmenu \(n) items=\(items.joined(separator: ","))")
                        if p.count == 2, let at = menu.items
                            .firstIndex(where: {
                                $0.identifier?.rawValue == String(p[1])
                            }) {
                            menu.performActionForItem(at: at)
                        }
                    }
                    wait = 1.5
                // TRACK VIEW: on or off; a layer's (a row's, top
                // first) track separator set or not; a row's menu
                // -- its header's, `bmenu` its block's -- printed
                // ("+" checked), an item picked by its title or
                // "separator".
                case "tracks":
                    m.timelineTracks = arg != "off"
                case "separator":
                    let p = arg.split(separator: ":")
                    let rows = m.timelineModel.rows
                    if let i = Int(p.first ?? ""),
                       rows.indices.contains(i) {
                        m.setLayerSeparator(rows[i].id,
                                            p.count < 2 || p[1] != "off")
                    }
                    wait = 1.5
                case "hmenu", "bmenu":
                    let p = arg.split(separator: ":", maxSplits: 1)
                    if let i = Int(p.first ?? ""),
                       let menu = TimelineNSView.shown?.layerMenu(
                           row: i, header: key == "hmenu") {
                        let items = menu.items.filter {
                            !$0.isSeparatorItem
                        }.map {
                            $0.title.replacingOccurrences(of: " ",
                                                          with: "_")
                                + ($0.state == .on ? "+" : "")
                        }
                        print("snapshot: timeline-\(key) \(i) items=\(items.joined(separator: ","))")
                        if p.count == 2, let at = menu.items
                            .firstIndex(where: {
                                $0.identifier?.rawValue == String(p[1])
                                    || $0.title == String(p[1])
                            }) {
                            menu.performActionForItem(at: at)
                        }
                    }
                    wait = 1.5
                case "thit":
                    let n = Int(arg) ?? 0
                    let v = TimelineNSView.shown
                    let at = v?.windowPoint(transition: n)
                    print("snapshot: timeline-thit \(n) at=\(at.map { "\(Int($0.x)),\(Int($0.y))" } ?? "-") found=\(v?.transitionHit(n).map(String.init) ?? "-")")
                case "click", "drag":
                    // Through the view's own handling: points
                    // where it draws that frame on that row.
                    let v = TimelineNSView.shown
                    if key == "click" {
                        let p = arg.split(separator: "@")
                        if p.count == 2, let f = Int(p[0]),
                           let r = Int(p[1]),
                           let pt = v?.windowPoint(frame: f, row: r) {
                            await Self.postDrag(
                                from: (pt.x, pt.y), to: (pt.x, pt.y))
                        }
                    } else {
                        let p = arg.split(separator: ":")
                        let fs = p.count == 2
                            ? p[1].split(separator: ">")
                                .compactMap { Int($0) } : []
                        if let r = Int(p.first ?? ""), fs.count == 2,
                           let a = v?.windowPoint(frame: fs[0], row: r),
                           let b = v?.windowPoint(frame: fs[1], row: r) {
                            await Self.postDrag(from: (a.x, a.y),
                                                to: (b.x, b.y))
                        }
                    }
                    wait = 1.5
                // A still's block's end dragged to a frame
                // ("stretch=2>60", rows from the top), through
                // the view; "length=<layer>:<frames>" the model's.
                case "stretch":
                    let v = TimelineNSView.shown
                    let p = arg.split(separator: ">")
                        .compactMap { Int($0) }
                    if p.count == 2,
                       let a = v?.windowPoint(endOf: p[0]),
                       let b = v?.windowPoint(frame: p[1], row: p[0]) {
                        await Self.postDrag(from: (a.x, a.y),
                                            to: (b.x, b.y))
                    }
                    wait = 1.5
                // A key's dot dragged through the view from its
                // frame to another ("kdrag=1:30>36", rows from the
                // top, timeline frames); "ktip=1:30" the tooltip
                // its bar has, zoomed out ("-" none).
                case "kdrag", "khold":
                    let v = TimelineNSView.shown
                    let p = arg.split(separator: ":")
                    let fs = p.count == 2
                        ? p[1].split(separator: ">")
                            .compactMap { Int($0) } : []
                    if let r = Int(p.first ?? ""), fs.count == 2,
                       let a = v?.windowPoint(key: fs[0], row: r),
                       let b = v?.windowPoint(key: fs[1], row: r) {
                        await Self.postDrag(from: (a.x, a.y),
                                            to: (b.x, b.y),
                                            release: key == "kdrag")
                    }
                    wait = 1.5
                case "ktip":
                    let p = arg.split(separator: ":")
                        .compactMap { Int($0) }
                    if p.count == 2,
                       let t = TimelineNSView.shown?
                           .keyTip(frame: p[1], row: p[0]) {
                        print("snapshot: timeline-ktip \(arg) bars=\(t.bars) tip=\(t.tip)")
                    }
                // A bookmark's flag's tooltip ("mtip=1:30": row 1,
                // frame 30; "-" none), its lines joined by " | ".
                case "mtip":
                    let p = arg.split(separator: ":")
                        .compactMap { Int($0) }
                    if p.count == 2,
                       let t = TimelineNSView.shown?
                           .markTip(frame: p[1], row: p[0]) {
                        let tip = t.tip.replacingOccurrences(
                            of: "\n", with: " | ")
                        print("snapshot: timeline-mtip \(arg) flags=\(t.flags) tip=\(tip)")
                    }
                case "length":
                    let p = arg.split(separator: ":")
                    if p.count == 2, let n = Int(p[1]) {
                        m.stretchTimelineLayer(layerArg(p[0]),
                                               length: n)
                    }
                    wait = 1.5
                // A layer selected with the panels left as they were
                // ("stale=1"): what a selection the stage's stack did
                // not list yet left them.
                case "stale":
                    m.selectedLayer = arg == "0" ? "" : arg
                    m.selectedLayers = [m.selectedLayer]
                case "undo": m.undoProject()
                case "redo": m.redoProject()
                // File › Save, where the player is: "save", then
                // "seek=20" -- the project stays clean.
                case "save":
                    m.saveDocument()
                    print("snapshot: timeline-save dirty=\(m.document.dirty) frame=\(m.videoFrame)")
                // Into the Prompt Editor, or back out of it.
                case "editor":
                    withAnimation(AppModel.motion) {
                        m.toggleImmersivePrompt()
                    }
                // A card under it opened: "panel=trim" (none: shut).
                case "panel":
                    withAnimation(AppModel.motion) {
                        m.openPanel = arg == "adjust" ? .adjust
                            : arg == "crop" ? .crop
                            : arg == "trim" ? .trim
                            : arg == "generate" ? .generate : nil
                    }
                // The clip carried on from its last N seconds
                // ("continue=1": as it is) -- the prompt back.
                case "continue":
                    print("snapshot: timeline-continue can=\(m.canContinueClip)")
                    Self.continueScripted(m, arg)
                // Grab Frame where the player is, the timeline open
                // or not: the row's count before and after.
                case "grab":
                    let before = m.promptAttachments.count
                    m.grabFrame()
                    print("snapshot: timeline-grab open=\(m.timelineOpen) refs=\(before)>\(m.promptAttachments.count) assets=\(m.assets.count)")
                case "wait": wait = Double(arg) ?? 1
                default: break
                }
                try? await Task.sleep(for: .seconds(wait))
                print("snapshot: timeline \(step) \(Self.timelineSummary(m)) edge=\(m.clipEdge?.rawValue ?? "-") offStage=\(m.layerOffStage?.rawValue ?? "-") layersLit=\(m.stageStack?.layerStack.filter { m.isSelectedLayer($0.id) }.count ?? 0) naming=\(TimelineNSView.shown?.isNaming ?? false) titles=\(m.timelineModel.rows.map(\.title).joined(separator: "|").replacingOccurrences(of: " ", with: "_"))")
            }
        }
        // A clip's keys: "adjust:55:exposure=1.5;crop:55:scale=0.6;
        // rotate:55:rotate=20".
        if let spec = env["VALTZ_SNAPSHOT_KEYS"] {
            for part in spec.split(separator: ";") {
                let f = part.split(separator: ":", maxSplits: 2)
                guard f.count == 3, let frame = Int(f[1]) else {
                    continue
                }
                var kv: [String: Double] = [:]
                for item in f[2].split(separator: ",") {
                    let p = item.split(separator: "=")
                    if p.count == 2, let v = Double(p[1]) {
                        kv[String(p[0])] = v
                    }
                }
                m.setKey(f[0] == "crop" ? .place
                             : f[0] == "rotate" ? .turn
                             : f[0] == "clip" ? .clip : .adjust,
                         at: frame, kv)
            }
        }
        // How a key goes on, as the key bar's pop-up sets it:
        // "adjust@0:spline;crop@10:hold" (a key's frame, from the
        // layer's start; none: where the player is). Prints the
        // keys and the track's curve as the panels have it --
        // exposure, scale X, degrees -- every few frames.
        if let spec = env["VALTZ_SNAPSHOT_KEY_INTERP"] {
            for part in spec.split(separator: ";") {
                let f = part.split(separator: ":")
                let what = f.first?.split(separator: "@") ?? []
                guard f.count == 2, let name = what.first,
                      let how = KeyInterp(rawValue: String(f[1]))
                else { continue }
                let track: KeyTrack = name == "crop" ? .place
                    : name == "rotate" ? .turn
                    : name == "clip" ? .clip : .adjust
                m.setKeyInterp(track, how,
                               at: what.count > 1 ? Int(what[1]) : nil)
                func curve<T>(_ k: Keyframes<T>,
                              _ v: (T) -> Double) -> String {
                    guard let a = k.keys.first?.frame,
                          let b = k.keys.last?.frame, b > a else {
                        return "-"
                    }
                    let step = max(1, (b - a) / 12)
                    return stride(from: a, through: b, by: step)
                        .map { f in
                            String(format: "%d:%.3f", f,
                                   k.value(at: f).map(v) ?? 0)
                        }.joined(separator: ",")
                }
                func keys<T>(_ k: Keyframes<T>) -> String {
                    k.keys.map { "\($0.frame):\($0.interp.rawValue)" }
                        .joined(separator: ",")
                }
                let (ks, c) = switch track {
                case .adjust:
                    (keys(m.clipAdjustKeys),
                     curve(m.clipAdjustKeys) { $0.exposure })
                case .place:
                    (keys(m.clipCropKeys.place),
                     curve(m.clipCropKeys.place) { $0.scaleX })
                case .turn:
                    (keys(m.clipCropKeys.turn),
                     curve(m.clipCropKeys.turn) { $0.degrees })
                case .clip:
                    (keys(m.clipCropKeys.edge),
                     curve(m.clipCropKeys.edge) { $0.edges[0] })
                case .sound:
                    (keys(m.layerSound),
                     curve(m.layerSound) { $0.volume })
                }
                let shown = m.keyInterp(track).map {
                    "\($0.frame):\($0.interp.rawValue)" } ?? "-"
                print("snapshot: key-interp \(part) keys=\(ks) popup=\(shown) curve=\(c)")
            }
            try? await Task.sleep(for: .milliseconds(600))
        }
        // Render Upscaled (the Crop panel's), once the stage's layer
        // is scaled up: whether it is offered, its size, the job.
        let upscale = env["VALTZ_SNAPSHOT_UPSCALE"]
        if upscale == "1" || upscale == "wait" {
            try? await Task.sleep(for: .milliseconds(400))
            // A composition: Flatten First, then upscale.
            if m.upscaleNeedsFlatten {
                m.flattenLayerForUpscale()
                for _ in 0..<600 where m.flatteningLayer {
                    try? await Task.sleep(for: .milliseconds(100))
                }
                try? await Task.sleep(for: .milliseconds(400))
                print("snapshot: upscale flattened source=\(m.activeLayerSourceName)")
            }
            let can = m.canUpscaleLayer
            let size = m.upscaleTarget.map { "\($0.width)x\($0.height)" }
                ?? "-"
            if can { m.upscaleLayer() }
            print("snapshot: upscale can=\(can) size=\(size) job=\(m.upscaleJob ?? "-")")
            // "wait": until it has landed, then the layer's look as
            // the project has it and as the panel does -- the hooks
            // after (an export) see it done.
            if upscale == "wait" {
                for _ in 0..<6000 where m.upscaleJob != nil {
                    try? await Task.sleep(for: .milliseconds(100))
                }
                try? await Task.sleep(for: .milliseconds(800))
                let rec = m.currentClip?.cropKeys(layer: m.activeLayer)
                print("snapshot: upscale landed source=\(m.activeLayerSourceName) "
                      + "recordCrop=\(rec.map { $0.isEmpty || $0.isIdentity ? "identity" : "keyed" } ?? "-") "
                      + "panelIdentity=\(m.clipCropKeys.isIdentity)")
            }
        }
        if let s = env["VALTZ_SNAPSHOT_SEEK"], let n = Int(s) {
            m.seekVideo(to: n)
            try? await Task.sleep(for: .milliseconds(400))
        }
        // The Trim panel's transport: a rate ("-1", "2"; 0 is
        // pause), or a step ("-1", "3").
        if let s = env["VALTZ_SNAPSHOT_PLAY"], let r = Float(s) {
            m.playVideo(rate: r)
        }
        if let s = env["VALTZ_SNAPSHOT_STEP"], let n = Int(s) {
            m.stepVideo(n)
        }
        // The player's floating play button: the player played
        // directly, as the button does (not the Trim panel's
        // transport); where it is 0.4 s later is printed.
        if env["VALTZ_SNAPSHOT_PLAYER_PLAY"] != nil,
           let win = NSApp.windows.first(where: { $0.isVisible }),
           let root = win.contentView?.superview,
           let pv = Self.find(AVPlayerView.self, in: root) {
            let from = m.videoFrame
            pv.player?.play()
            try? await Task.sleep(for: .milliseconds(400))
            FileHandle.standardError.write(Data(
                "snapshot: player-play from=\(from) now=\(m.videoFrame) rate=\(m.videoRate)\n".utf8))
        }
        // Frame N of the clip as its player draws it, with its
        // look: "30:/tmp/frame.png" -- several, "20,30:/tmp/f.png",
        // each to its own file (f-20.png, f-30.png).
        if let spec = env["VALTZ_SNAPSHOT_LOOK_FRAME"],
           let colon = spec.firstIndex(of: ":"), let core = m.core {
            let frames = spec[..<colon].split(separator: ",")
                .compactMap { Int($0) }
            let path = String(spec[spec.index(after: colon)...])
            for n in frames {
                var out = URL(fileURLWithPath: path)
                if frames.count > 1 {
                    let ext = out.pathExtension
                    out = out.deletingPathExtension()
                    out = out.deletingLastPathComponent()
                        .appendingPathComponent(
                            "\(out.lastPathComponent)-\(n)")
                        .appendingPathExtension(ext)
                }
                // A composition's frame as its plan draws it; a
                // clip's through its look.
                if let plan = m.stackPlayback, !plan.soundOnly,
                   let img = core.stackStill(plan: plan.plan,
                                             frame: n) {
                    _ = AppModel.writePNG(img, to: out)
                } else if let url = m.stage.video,
                          let look = m.stageClipLook,
                          let img = await VideoPlayerView.frame(
                              url, n, look: look, core: core) {
                    _ = AppModel.writePNG(img, to: out)
                }
            }
        }
        // The attach menu's captures, in turn: "mic" / "system"
        // (a sound recorded), "camera", "card:sound|camera" (the
        // card shown alone), "wait:<s>", "stop" (the
        // sound attached), "snap", "record", "stop-video",
        // "cancel" -- each printing `snapshot: attach <step>
        // capture= recording= seconds= frames= refs=`.
        if let spec = env["VALTZ_SNAPSHOT_ATTACH_CAPTURE"] {
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":").map(String.init)
                switch kv[0] {
                case "mic", "system":
                    m.attachSound(system: kv[0] == "system")
                case "camera": m.attachCamera()
                // "card:sound" / "card:camera": the card alone, as
                // a recording or the camera shows it (no device:
                // what it looks like).
                case "card":
                    if kv.count > 1 && kv[1] == "voiceover" {
                        // As a take shows it, nothing recorded.
                        m.capture = CaptureStateDTO(
                            recording: true, name: "MacBook Pro Microphone",
                            seconds: 3.2, level: 0.5)
                        m.voiceOverComposition = m.voiceOverTarget?.id
                        m.attachCapture = .voiceOver
                        m.voiceOverFrom = m.videoFrame
                    } else if kv.count > 1 && kv[1] == "camera" {
                        m.camera = CameraStateDTO(
                            on: true, name: "MacBook Pro Camera",
                            width: 1920, height: 1080)
                        m.attachCapture = .camera
                    } else {
                        m.capture = CaptureStateDTO(
                            recording: true, name: "System Audio",
                            seconds: 7.4, level: 0.6)
                        m.attachCapture = .sound
                    }
                case "wait":
                    try? await Task.sleep(for: .seconds(
                        Double(kv.count > 1 ? kv[1] : "1") ?? 1))
                // "land:<asset id>": that asset as if just
                // captured -- the card turning into its thumbnail.
                case "land" where kv.count > 1:
                    m.capture = CaptureStateDTO()
                    m.camera = CameraStateDTO()
                    m.landCapture(kv[1])
                // The VOICE-OVER: its mode ("voiceover:system" the
                // system's audio its source), a take, its stop, its
                // (x).
                case "voiceover":
                    m.openVoiceOver()
                    if kv.count > 1, kv[1] == "system" {
                        m.voiceOverSource = "system"
                    }
                case "vorecord": m.voiceOverRecord()
                // The player's cued start alone (no recording):
                // "vocue" played so, muted; "vocue:0" paused, heard.
                case "vocue":
                    let asked = CACurrentMediaTime()
                    m.lastCue = nil
                    m.sendVideo(.cued(kv.count > 1 ? 0 : 1,
                                      muted: kv.count == 1))
                    try? await Task.sleep(for: .milliseconds(900))
                    FileHandle.standardError.write(Data(
                        "snapshot: vocue asked=\(String(format: "%.3f", asked)) cue=\(m.lastCue.map { String(format: "%.3f", $0) } ?? "-") ahead=\(m.lastCue.map { String(format: "%.3f", $0 - asked) } ?? "-") frame=\(m.videoFrame) rate=\(m.videoRate) muted=\(m.videoMuted)\n".utf8))
                case "vostop": m.voiceOverStop()
                case "voclose": m.abortAttachCapture()
                case "stop": m.finishAttachSound()
                case "snap": m.cameraSnap()
                case "record": m.cameraRecord()
                case "stop-video": m.cameraStopRecording()
                case "cancel":
                    if m.attachCapture == .camera {
                        m.closeCamera()
                    } else {
                        m.cancelAttachSound()
                    }
                default: break
                }
                try? await Task.sleep(for: .milliseconds(1200))
                if m.attachCapture == .voiceOver
                    || step.hasPrefix("vo") || step.hasPrefix("voice") {
                    FileHandle.standardError.write(Data(
                        "snapshot: voiceover \(step) \(Self.voiceOverSummary(m))\n".utf8))
                }
                FileHandle.standardError.write(Data(
                    "snapshot: attach \(step) capture=\(m.attachCapture.map { "\($0)" } ?? "-") recording=\(m.capture.recording || m.camera.recording) seconds=\(String(format: "%.1f", max(m.capture.seconds, m.camera.seconds))) frames=\(m.camera.frames) refs=\(m.promptAttachments.map { $0.kind + ":" + $0.url.lastPathComponent }.joined(separator: ",").replacingOccurrences(of: " ", with: "_"))\n".utf8))
            }
        }
    }
}
