import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run's helpers: events posted to the window, drawings
// and captures, the summaries its lines print.

extension AppDelegate {
    /// A layer as a hook names it: "0" is layer 0, whose id is "" ("bg"
    /// too, as it was once called).
    nonisolated static func layerId(_ s: String) -> String {
        s == "0" || s == "bg" ? "" : s
    }

    /// A closed project's tasks being stopped, as a task step prints it:
    /// `closing=<reason>:<left>/<total> project=<name>`.
    @MainActor
    static func closingSummary(_ m: AppModel) -> String {
        let closing = m.closingTasks.map {
            "\($0.reason):\($0.left.count)/\($0.total)"
        } ?? "-"
        let name = (m.projectName.isEmpty ? "-" : m.projectName)
            .replacingOccurrences(of: " ", with: "_")
        return "closing=\(closing) project=\(name)"
    }

    /// What the landings did, as a task step prints it:
    /// `landing=open:<timeline open>,auto:<n>,flash:<n>,results:<n>,
    /// assets:<inspector on Assets>` -- the timeline opened by itself, the
    /// switch flashed, Assets shown for a second result (AppModel.landed).
    @MainActor
    static func landingSummary(_ m: AppModel) -> String {
        let c = m.landingCounts
        let assets = m.inspectorOpen && (m.inspectorStacked
            ? !m.inspectorFolded.contains(.assets)
            : m.inspectorTab == .assets)
        return "open:\(m.timelineOpen),auto:\(c.timeline),"
            + "flash:\(c.flash),results:\(c.results),assets:\(assets)"
    }

    /// RAM's popover opened (as a click on its meter opens it), read for
    /// `seconds`, what it shows printed -- each model by use, each share,
    /// the engine's own figures -- and drawn to `file` (a popover is a
    /// window of its own: the capture does not hold it). The MEMORY hook,
    /// and TASKS' `memory:<s>` while a task runs.
    /// The Fleet meter's popover opened, its figures printed and drawn
    /// (the FLEET_POPOVER hook).
    @MainActor
    static func snapshotFleet(_ m: AppModel, seconds: Double,
                              to file: String) async {
        for _ in 0..<120 where m.monitor.load.fleet == nil {
            try? await Task.sleep(for: .milliseconds(500))
        }
        m.fleetPopoverOpen = true
        try? await Task.sleep(for: .seconds(seconds))
        let f = m.monitor.load.fleet
        func t(_ v: Double?) -> String {
            v.map { String(format: "%.2f", $0) } ?? "-"
        }
        let members = (f?.members ?? []).map {
            "\($0.name.replacingOccurrences(of: " ", with: "_"))"
                + ($0.isSelf ? "*" : "") + "=\(t($0.gpu))+\(t($0.ane))"
        }.joined(separator: ",")
        var pair = "-"
        if let p = f?.pair {
            let how = p.rdma ? "rdma" : "tcp"
            let cap: Double? = p.capacity.map { $0 / 1e9 }
            let state = p.active ? "active" : "idle"
            pair = "\(p.name):links\(p.links):\(how):out\(t(p.sent / 1e9))"
            pair += "/in\(t(p.received / 1e9))/of\(t(cap))GBps:\(state)"
        }
        FileHandle.standardError.write(Data(
            "snapshot: fleet-popover open=\(m.fleetPopoverOpen) fleet=\(t(f?.total))/\(t(f?.peak)) members=\(members.isEmpty ? "-" : members) pair=\(pair)\n".utf8))
        let r = ImageRenderer(content: FleetPopover(model: m)
            .background(Color(nsColor: .windowBackgroundColor)))
        r.scale = 2
        if let img = r.nsImage, let tiff = img.tiffRepresentation,
           let rep = NSBitmapImageRep(data: tiff),
           let png = rep.representation(using: .png, properties: [:]) {
            try? png.write(to: URL(fileURLWithPath: file))
        }
    }

    @MainActor
    static func snapshotMemory(_ m: AppModel, seconds: Double,
                               to file: String) async {
        m.memoryPopoverOpen = true
        try? await Task.sleep(for: .seconds(seconds))
        let parts = MemoryPopover.parts(load: m.monitor.load,
                                        memory: m.monitor.memory)
        func mb(_ v: Double?) -> String {
            v.map { "\(Int($0 / 1_048_576))" } ?? "-"
        }
        let shares = parts.map {
            "\($0.title.replacingOccurrences(of: " ", with: "_"))=\(mb($0.bytes))"
                + ($0.about ? "~" : "")
        }.joined(separator: ",")
        let items = (m.monitor.memory?.items ?? []).map {
            "\($0.part):\($0.model):\(mb($0.bytes))+kv\(mb($0.kvBytes))"
                + ($0.seconds.map { "@\(Int($0))s" } ?? "")
        }.joined(separator: ",")
        // Each model once, by use: "MiniMax_H3=15761[blocks:12495+
        // weights:1704+scratch:1562]".
        let held = (m.monitor.memory?.models ?? []).map {
            "\($0.name.replacingOccurrences(of: " ", with: "_"))=\(mb($0.bytes))["
                + $0.uses.sorted { $0.value > $1.value }
                    .map { "\($0.key):\(mb($0.value))" }
                    .joined(separator: "+") + "]"
        }.joined(separator: ",")
        FileHandle.standardError.write(Data(
            "snapshot: memory open=\(m.memoryPopoverOpen) read=\(m.monitor.memory != nil) models=\(held.isEmpty ? "-" : held) items=\(items.isEmpty ? "-" : items) shares=\(shares) footprint=\(mb(m.monitor.load.footprint)) gpu=\(mb(m.monitor.memory?.gpuAllocated)) total=\(mb(m.monitor.load.total))\n".utf8))
        let r = ImageRenderer(content: MemoryPopover(model: m)
            .background(Color(nsColor: .windowBackgroundColor)))
        r.scale = 2
        if let img = r.nsImage, let tiff = img.tiffRepresentation,
           let rep = NSBitmapImageRep(data: tiff),
           let png = rep.representation(using: .png, properties: [:]) {
            try? png.write(to: URL(fileURLWithPath: file))
        }
    }

    /// The main window drawn by AppKit (cacheDisplay) to a PNG: a second
    /// picture in one snapshot run.
    @MainActor
    static func drawWindow(to path: String) {
        guard let win = NSApp.windows.first(where: {
                  $0.isVisible && !$0.className.contains("Popover")
                      && !($0 is ShortcutHintWindow) }),
              let content = win.contentView else { return }
        let v = content.superview ?? content
        guard let rep = v.bitmapImageRepForCachingDisplay(in: v.bounds)
        else { return }
        v.cacheDisplay(in: v.bounds, to: rep)
        try? rep.representation(using: .png, properties: [:])?
            .write(to: URL(fileURLWithPath: path))
    }

    /// The main window as the screen shows it (ScreenCaptureKit, glass
    /// and AppKit's own animations included) to a PNG, now: TASKS'
    /// `shot:<file>`, several in a run -- a bar's look over time.
    @MainActor
    /// The editor's window and the menu open over it, as the screen
    /// shows them, cut to the window -- taken while the menu tracks, when
    /// nothing queued on the main thread runs: ScreenCaptureKit's
    /// completion handlers, waited for here.
    static func shootWithMenu(_ number: Int, to path: String) {
        let done = DispatchSemaphore(value: 0)
        SCShareableContent.getCurrentProcessShareableContent { content, _ in
            guard let content,
                  let win = content.windows.first(where: {
                      $0.windowID == CGWindowID(number) }),
                  let display = content.displays.first(where: {
                      $0.frame.intersects(win.frame) })
                    ?? content.displays.first
            else { done.signal(); return }
            let menus = content.windows.filter {
                $0.isOnScreen && $0.windowLayer > 0
                    && $0.frame.intersects(win.frame.insetBy(dx: -400,
                                                             dy: -400))
            }
            let filter = SCContentFilter(display: display,
                                         including: [win] + menus)
            let cfg = SCStreamConfiguration()
            let scale = CGFloat(filter.pointPixelScale)
            // The window, and the menu where it hangs past it.
            let r = menus.reduce(win.frame) { $0.union($1.frame) }
                .offsetBy(dx: -display.frame.minX, dy: -display.frame.minY)
            cfg.sourceRect = r
            cfg.width = Int(r.width * scale)
            cfg.height = Int(r.height * scale)
            cfg.showsCursor = false
            SCScreenshotManager.captureImage(contentFilter: filter,
                                             configuration: cfg) { img, _ in
                if let img, let dst = CGImageDestinationCreateWithURL(
                    URL(fileURLWithPath: path) as CFURL,
                    UTType.png.identifier as CFString, 1, nil) {
                    CGImageDestinationAddImage(dst, img, nil)
                    CGImageDestinationFinalize(dst)
                }
                done.signal()
            }
        }
        _ = done.wait(timeout: .now() + 5)
    }

    @MainActor
    static func shootWindow(to path: String) async {
        do {
            let number = NSApp.windows.first(where: {
                $0.isVisible && !$0.className.contains("Popover")
                    && !($0 is ShortcutHintWindow) })?.windowNumber
            let content = try await SCShareableContent.currentProcess
            guard let win = content.windows.first(where: {
                $0.isOnScreen && $0.windowLayer == 0
                    && (number == nil || $0.windowID == CGWindowID(number!))
            }) else { throw CocoaError(.fileNoSuchFile) }
            let filter = SCContentFilter(desktopIndependentWindow: win)
            let cfg = SCStreamConfiguration()
            let scale = CGFloat(filter.pointPixelScale)
            cfg.width = Int(filter.contentRect.width * scale)
            cfg.height = Int(filter.contentRect.height * scale)
            cfg.showsCursor = false
            let img = try await SCScreenshotManager.captureImage(
                contentFilter: filter, configuration: cfg)
            guard let dst = CGImageDestinationCreateWithURL(
                URL(fileURLWithPath: path) as CFURL,
                UTType.png.identifier as CFString, 1, nil) else { return }
            CGImageDestinationAddImage(dst, img, nil)
            CGImageDestinationFinalize(dst)
        } catch {
            print("snapshot: shot \(path) failed: \(error.localizedDescription)")
        }
    }

    /// "exposure=0.4,saturation=0.3" as adjustments.
    static func adjustments(_ spec: String) -> ImageAdjustments {
        var a = ImageAdjustments()
        for pair in spec.split(separator: ",") {
            let kv = pair.split(separator: "=")
            if kv.count == 2,
               let key = ImageAdjustments.Key(rawValue: String(kv[0])),
               let v = Double(kv[1]) { a[key] = v }
        }
        return a
    }

    /// A drag posted to the window, from one point to another (points
    /// from its top left), in eight steps.
    @MainActor
    static func postDrag(from a: (Double, Double),
                                 to b: (Double, Double),
                                 flags: NSEvent.ModifierFlags = [],
                                 release: Bool = true,
                                 up: Bool = false) async {
        // The editor's window first (another visible one -- a helper's,
        // the ⌘? labels' -- took the drag before).
        guard let win = NSApp.windows.first(where: {
            $0.isVisible && EditorWindows.shared.isEditor($0)
        }) ?? NSApp.windows.first(where: { $0.isVisible }) else {
            return
        }
        func post(_ type: NSEvent.EventType, _ x: Double, _ y: Double) {
            if let ev = NSEvent.mouseEvent(
                with: type, location: NSPoint(x: x, y: win.frame.height - y),
                modifierFlags: flags, timestamp: ProcessInfo.processInfo
                    .systemUptime,
                windowNumber: win.windowNumber, context: nil,
                eventNumber: 0, clickCount: 1, pressure: 1) {
                win.sendEvent(ev)
            }
        }
        // Only the button let go (a drag held, then released).
        if up {
            post(.leftMouseUp, b.0, b.1)
            return
        }
        // The pointer arrives first, as a person's would: SwiftUI places
        // its views' AppKit hit areas on the first event it sees.
        post(.mouseMoved, a.0, a.1)
        try? await Task.sleep(for: .milliseconds(100))
        post(.leftMouseDown, a.0, a.1)
        try? await Task.sleep(for: .milliseconds(60))
        for i in 1...8 {
            let t = Double(i) / 8
            post(.leftMouseDragged, a.0 + (b.0 - a.0) * t,
                 a.1 + (b.1 - a.1) * t)
            try? await Task.sleep(for: .milliseconds(30))
        }
        postedClickAt = CACurrentMediaTime()
        // Held: the drag as it is for the capture.
        if release { post(.leftMouseUp, b.0, b.1) }
    }

    /// Events posted to a Color panel disk (ColorMixer.swift), at
    /// fractions of its view from its top left, `flags` held: a press at
    /// `a` -- `clicks` of them -- dragged to `b` in eight steps, or let go
    /// there.
    @MainActor
    static func postDisk(_ c: MixChannel, _ a: CGPoint, _ b: CGPoint?,
                         clicks: Int,
                         flags: NSEvent.ModifierFlags = []) async {
        guard let v = MixDiskNSView.view(c) else {
            print("snapshot: disk \(c.rawValue) not shown")
            return
        }
        await postInView(v, a, b, clicks: clicks, flags: flags)
    }

    /// Events posted through the window to an AppKit view -- a Color
    /// panel plane, a Grade panel wheel -- at fractions of it from its
    /// top left, `flags` held: a press at `a` -- `clicks` of them --
    /// dragged to `b` in eight steps, or let go there.
    @MainActor
    static func postInView(_ v: NSView, _ a: CGPoint, _ b: CGPoint?,
                           clicks: Int,
                           flags: NSEvent.ModifierFlags = []) async {
        guard let win = v.window else { return }
        func at(_ f: CGPoint) -> NSPoint {
            v.convert(NSPoint(x: f.x * v.bounds.width,
                              y: f.y * v.bounds.height), to: nil)
        }
        func post(_ type: NSEvent.EventType, _ p: NSPoint, _ n: Int) {
            if let ev = NSEvent.mouseEvent(
                with: type, location: p, modifierFlags: flags,
                timestamp: ProcessInfo.processInfo.systemUptime,
                windowNumber: win.windowNumber, context: nil,
                eventNumber: 0, clickCount: n, pressure: 1) {
                win.sendEvent(ev)
            }
        }
        let pa = at(a)
        post(.mouseMoved, pa, 0)
        try? await Task.sleep(for: .milliseconds(60))
        for n in 1...max(1, clicks) {
            post(.leftMouseDown, pa, n)
            if n == clicks, let b {
                let pb = at(b)
                for i in 1...8 {
                    let t = CGFloat(i) / 8
                    post(.leftMouseDragged,
                         NSPoint(x: pa.x + (pb.x - pa.x) * t,
                                 y: pa.y + (pb.y - pa.y) * t), n)
                    try? await Task.sleep(for: .milliseconds(30))
                }
                post(.leftMouseUp, pb, n)
            } else {
                try? await Task.sleep(for: .milliseconds(40))
                post(.leftMouseUp, pa, n)
            }
            try? await Task.sleep(for: .milliseconds(60))
        }
    }

    /// The mixer's curves, point by point: "hue:0.0@+0.50,60.0@+0.00|
    /// sat:-|lum:-" (a slope given: "~").
    static func mixSummary(_ m: ColorMix) -> String {
        MixChannel.allCases.map { c in
            let pts = m[c].points
            return "\(c.key):" + (pts.isEmpty ? "-" : pts.map {
                String(format: "%.1f@%+.2f", $0.hue, $0.value)
                    + ($0.slope == nil ? "" : "~")
            }.joined(separator: ","))
        }.joined(separator: "|")
    }

    /// The grade, part by part: "sh:240@0.50|mid:-|hi:30@0.40|bal:+0.20|
    /// w:0.40|bl:0.70".
    static func gradeSummary(_ g: ColorGrade) -> String {
        let tints = [("sh", GradeRange.shadows), ("mid", .midtones),
                     ("hi", .highlights)].map { name, r in
            "\(name):" + (g[r].saturation > 0
                ? String(format: "%.0f@%.2f", g[r].hue, g[r].saturation)
                : "-")
        }
        return (tints + [String(format: "bal:%+.2f", g.balance),
                         String(format: "w:%.2f", g.width),
                         String(format: "bl:%.2f", g.blend)])
            .joined(separator: "|")
    }

    /// A control dragged as a hand drags it -- `n` steps 16 ms apart --
    /// then let rest, and how the stage kept up: "steps= took= draws=
    /// <small>+<full during>/<small>+<full in all> settled=" (a still's
    /// look: when its own-size draw showed after the last step) "plans=
    /// <during>/<in all> planMs=" (a clip's stack plans, the last one's
    /// making) "planAt= rebuilds=<during>/<in all> rebuiltAt=" (the
    /// player made again) -- times in ms from the last step; it waits
    /// until nothing has happened for 1.5 s (30 s at most).
    @MainActor
    static func sweep(_ m: AppModel, _ n: Int,
                      _ step: (Int) -> Void) async -> String {
        m.lookDraws = (0, 0, 0)
        let plans0 = m.stackPlanStats.made
        let rebuilds0 = StackStats.rebuilds
        let relaid0 = StackStats.relaid
        // The main thread meanwhile: a tick asked for every 4 ms, how late
        // each came -- its longest stall, and how many passed 20 ms.
        let stalls = StallWatch()
        let watcher = Task { @MainActor in
            var last = CACurrentMediaTime()
            while !Task.isCancelled {
                try? await Task.sleep(for: .milliseconds(4))
                let now = CACurrentMediaTime()
                stalls.note(now - last - 0.004)
                last = now
            }
        }
        let t0 = CACurrentMediaTime()
        for i in 0..<n {
            step(i)
            try? await Task.sleep(for: .milliseconds(16))
        }
        let moved = CACurrentMediaTime()
        watcher.cancel()
        let during = m.lookDraws
        let plansDuring = m.stackPlanStats.made - plans0
        let rebuildsDuring = StackStats.rebuilds - rebuilds0
        for _ in 0..<600 {
            try? await Task.sleep(for: .milliseconds(50))
            let last = max(m.stackPlanStats.appliedAt, StackStats.attachedAt,
                           m.lookDraws.shownAt, moved)
            if m.lookResting && !m.stackPlanning
                && CACurrentMediaTime() - last > 1.5 { break }
        }
        let ms = { (t: CFTimeInterval) -> Int in
            t > moved ? Int(((t - moved) * 1000).rounded()) : 0
        }
        return "steps=\(n) took=\(Int(((moved - t0) * 1000).rounded()))ms "
            + "draws=\(during.small)+\(during.full)/"
            + "\(m.lookDraws.small)+\(m.lookDraws.full) "
            + "settled=\(ms(m.lookDraws.shownAt))ms "
            + "plans=\(plansDuring)/\(m.stackPlanStats.made - plans0) "
            + "planMs=\(Int(m.stackPlanStats.lastMs.rounded())) "
            + "planAt=\(ms(m.stackPlanStats.appliedAt))ms "
            + "rebuilds=\(rebuildsDuring)/\(StackStats.rebuilds - rebuilds0) "
            + "rebuiltAt=\(ms(StackStats.attachedAt))ms "
            + "relaid=\(StackStats.relaid - relaid0) "
            + "stall=\(Int((stalls.longest * 1000).rounded()))ms/\(stalls.over20) "
            + "composed=\(m.stageComposed) clip=\(m.clipOnStage)"
    }

    /// A sound's values: "v0.50,p+2,eq:0,0,0,0,0,+6,0,0,0,0,rv:m0.25/
    /// d1.50/dp0.50".
    @MainActor static func soundSummary(_ s: LayerSound) -> String {
        String(format: "v%.2f,p%@,eq:", s.volume,
               AudioPanel.pitchText(s.pitch))
            + s.eq.map { AudioPanel.decibels($0) }.joined(separator: ",")
            + String(format: ",rv:m%.2f/d%.2f/dp%.2f,sp:p%+.2f/w%.2f/d%.2f",
                     s.reverbMix, s.reverbDecay, s.reverbDamping, s.pan,
                     s.width, s.distance)
    }

    /// A field: "120Hz/0.30" (bass mono, crossfeed).
    static func fieldSummary(_ f: SoundField) -> String {
        String(format: "%.0fHz/%.2f", f.bassMono, f.crossfeed)
    }

    /// A space's number by the hooks' names: "pan", "width", "distance",
    /// "bassmono", "crossfeed".
    static func spaceParam(_ name: String) -> SpaceParam? {
        switch name {
        case "pan": .pan
        case "width": .width
        case "distance": .distance
        case "bassmono", "bass_mono", "bassMono": .bassMono
        case "crossfeed": .crossfeed
        default: nil
        }
    }

    /// One of the panel's numbers turned by its wheel so many points
    /// (`rjog`) or typed (`rtype`); false when it took nothing.
    @MainActor
    static func turn<P: SoundNumber>(_ m: AppModel, _ p: P, _ how: String,
                                     _ arg: String) -> Bool {
        if how == "rjog", let pts = Double(arg) {
            m.nudgeSound(p, by: pts * p.perPoint)
            return true
        }
        if how == "rtype", let v = p.parse(arg) {
            p.set(m, v)
            return true
        }
        return false
    }

    /// A room: "0.020s/0.50".
    static func roomSummary(_ r: ReverbRoom) -> String {
        String(format: "%.3fs/%.2f", r.preDelay, r.size)
    }

    /// A reverb number by the hooks' names: "decay", "predelay", "mix",
    /// "damping", "size".
    static func reverbParam(_ name: String) -> ReverbParam? {
        switch name {
        case "decay": .decay
        case "predelay", "pre_delay", "preDelay": .preDelay
        case "mix", "wet": .mix
        case "damping": .damping
        case "size": .size
        default: nil
        }
    }

    /// The Audio panel's faders in the window, points from its top left:
    /// "gain@40,600,58x116,...".
    @MainActor
    static func fadersSummary() -> String {
        let ids = ["gain", "pitch"] + (0..<10).map { "eq\($0)" }
        let shown = ids.compactMap { id -> String? in
            guard let v = FaderNSView.view(id), let w = v.window,
                  !v.isHiddenOrHasHiddenAncestor else { return nil }
            let f = v.convert(v.bounds, to: nil)
            let top = w.frame.height - f.maxY
            return "\(id)@\(Int(f.minX)),\(Int(top)),\(Int(f.width))x\(Int(f.height))"
        }
        return shown.isEmpty ? "-" : shown.joined(separator: ",")
    }

    /// The wheels in the window, points from its top left:
    /// "shadows@40,600,132x132,...".
    @MainActor
    static func wheelsSummary() -> String {
        let shown = GradeRange.allCases.compactMap { r -> String? in
            guard let v = GradeWheelNSView.view(r), let w = v.window,
                  !v.isHiddenOrHasHiddenAncestor else { return nil }
            let f = v.convert(v.bounds, to: nil)
            let top = w.frame.height - f.maxY
            return "\(r.rawValue)@\(Int(f.minX)),\(Int(top)),\(Int(f.width))x\(Int(f.height))"
        }
        return shown.isEmpty ? "-" : shown.joined(separator: ",")
    }

    /// The disks in the window, points from its top left:
    /// "hue@40,600,168x168,...".
    @MainActor
    static func disksSummary() -> String {
        let shown = MixChannel.allCases.compactMap { c -> String? in
            guard let v = MixDiskNSView.view(c), let w = v.window,
                  !v.isHiddenOrHasHiddenAncestor else { return nil }
            let r = v.convert(v.bounds, to: nil)
            let top = w.frame.height - r.maxY
            return "\(c.rawValue)@\(Int(r.minX)),\(Int(top)),\(Int(r.width))x\(Int(r.height))"
        }
        return shown.isEmpty ? "-" : shown.joined(separator: ",")
    }

    /// The guides as they are: "set=h:120,240|v:213.3 byHand=true
    /// canvas=640x360 rect=0,0,800x450 marks=h0@150,v0@266 editing=h0
    /// dirty=true" -- their pixels, the stage's, where what they measure
    /// lies on the card, the marks shown (each at its point on the card's
    /// edge) and the number typed over.
    /// The stage's card (its size and place in the window, from its top
    /// left), what the zoom lays out, and where the picture -- or the
    /// zoomed clip -- lies in it: "card=1200x640@40,60 content=1800x960
    /// shown=-300,-160,1800x960".
    /// What the stage holds after a landing: Information's asset (`-`:
    /// none found), the player's file, the stack plan, the picture's
    /// size, shown or not -- `stageShow=info:Name,video:x.mov,plan:3,
    /// a:832x480,visible`.
    @MainActor
    static func stageShowSummary(_ m: AppModel) -> String {
        let info = m.currentAsset?.name
            .replacingOccurrences(of: " ", with: "_") ?? "-"
        let video = m.stage.video?.lastPathComponent ?? "-"
        let plan = m.stackPlayback.map { String($0.plan) } ?? "-"
        let a = m.stage.a.map { "\($0.width)x\($0.height)" } ?? "-"
        return "stageShow=info:\(info),video:\(video),plan:\(plan),"
            + "a:\(a),\(m.stageVisible ? "visible" : "hidden")"
    }

    /// The stage's scrubber in the window (points from its top left) and
    /// its knob's x there: "scrubber=420,671,560x18@knob=700"; "-" while
    /// it is not shown.
    @MainActor
    static func scrubberSummary() -> String {
        guard let v = ScrubberNSView.shown, let w = v.window,
              !v.isHiddenOrHasHiddenAncestor,
              let host = w.contentView else { return "scrubber=-" }
        let r = v.convert(v.bounds, to: host)
        let y = host.isFlipped ? r.minY : host.bounds.height - r.maxY
        return "scrubber=\(Int(r.minX.rounded())),\(Int(y.rounded())),"
            + "\(Int(r.width.rounded()))x\(Int(r.height.rounded()))"
            + "@knob=\(Int((r.minX + v.knobX).rounded()))"
    }

    @MainActor
    static func cardSummary(_ m: AppModel) -> String {
        let c = m.stageCardFrame
        let content = m.currentViewer.content.map {
            "\(Int($0.width.rounded()))x\(Int($0.height.rounded()))"
        } ?? "-"
        func text(_ r: CGRect) -> String {
            "\(Int(r.minX.rounded())),\(Int(r.minY.rounded())),"
                + "\(Int(r.width.rounded()))x\(Int(r.height.rounded()))"
        }
        let shown = m.stage.video != nil
            ? (m.stageVideoRect.map(text) ?? "fitted")
            : (m.stageCanvasRect.map(text) ?? "-")
        return "card=\(Int(c.width.rounded()))x\(Int(c.height.rounded()))"
            + "@\(Int(c.minX.rounded())),\(Int(c.minY.rounded())) "
            + "content=\(content) shown=\(shown)"
    }

    @MainActor
    static func guideSummary(_ m: AppModel) -> String {
        let g = m.stageGuides
        let set = g.map {
            "h:" + $0.h.map(GuideMarks.label).joined(separator: ",")
                + "|v:" + $0.v.map(GuideMarks.label).joined(separator: ",")
        } ?? "-"
        let card = m.stageCardFrame.size
        let rect = m.stage.video != nil ? CGRect(origin: .zero, size: card)
                                        : m.stageCanvasRect
        var marks: [String] = []
        if let g, let c = m.guideCanvas, let r = rect, m.showsGuides {
            for (i, px) in g.h.enumerated() {
                let y = r.minY + px / c.height * r.height
                if y >= -0.5, y <= card.height + 0.5 {
                    marks.append("h\(i)@\(Int(y.rounded()))")
                }
            }
            for (i, px) in g.v.enumerated() {
                let x = r.minX + px / c.width * r.width
                if x >= -0.5, x <= card.width + 0.5 {
                    marks.append("v\(i)@\(Int(x.rounded()))")
                }
            }
        }
        let c = m.guideCanvas.map { "\(Int($0.width))x\(Int($0.height))" }
            ?? "-"
        let r = rect.map {
            "\(Int($0.minX)),\(Int($0.minY)),\(Int($0.width))x\(Int($0.height))"
        } ?? "-"
        let ed = m.guideEditing.map {
            "\($0.horizontal ? "h" : "v")\($0.index)"
        } ?? "-"
        return "set=\(set) byHand=\(m.guidesSetByHand) canvas=\(c) rect=\(r) "
            + "marks=\(marks.isEmpty ? "-" : marks.joined(separator: ",")) "
            + "editing=\(ed) dirty=\(m.document.dirty)"
    }

    /// Where a guide's number is in the window (points from its top
    /// left) -- or its "−", or its triangle -- as GuideMarks lays them
    /// out.
    @MainActor
    static func guideMarkPoint(_ m: AppModel, _ ref: GuideRef,
                               part: String) -> CGPoint? {
        let minus = part == "minus"
        let f = m.stageCardFrame
        guard let g = m.stageGuides, let c = m.guideCanvas,
              let r = m.stage.video != nil
                  ? CGRect(origin: .zero, size: f.size)
                  : m.stageCanvasRect else { return nil }
        if ref.horizontal, g.h.indices.contains(ref.index) {
            let y = f.minY + r.minY + g.h[ref.index] / c.height * r.height
            if part == "triangle" { return CGPoint(x: f.maxX + 5.5, y: y) }
            return minus ? CGPoint(x: f.maxX + 5.5, y: y + 13)
                         : CGPoint(x: f.maxX + 16, y: y)
        }
        if !ref.horizontal, g.v.indices.contains(ref.index) {
            let x = f.minX + r.minX + g.v[ref.index] / c.width * r.width
            if part == "triangle" { return CGPoint(x: x, y: f.maxY + 5.5) }
            return minus ? CGPoint(x: x + 13, y: f.maxY + 5.5)
                         : CGPoint(x: x, y: f.maxY + 17)
        }
        return nil
    }

    /// The voice-over as a step leaves it: the mode, the take under way,
    /// the takes landed; the player (frame, rate, mute), whether the
    /// scrubber and transport take a hand, the box (Start, typing), and
    /// the composition's layers -- each id:start+mark-in.
    @MainActor
    static func voiceOverSummary(_ m: AppModel) -> String {
        let a = "on=\(m.inVoiceOver) can=\(m.canVoiceOver) source=\(m.voiceOverSource) recording=\(m.voiceOverRecording) captured=\(m.capture.recording) from=\(m.voiceOverFrom.map(String.init) ?? "-") takes=\(m.voiceOverTakes)"
        let b = "frame=\(m.videoFrame) rate=\(m.videoRate) muted=\(m.videoMuted) held=\(m.voiceOverRecording) timeline=\(m.timelineAvailable)"
        let c = "canStart=\(m.canStart) assistant=\(m.assistantEnabled) hint=\(m.promptHint.prefix(24).replacingOccurrences(of: " ", with: "_"))"
        let ls = (m.stageStack?.layerStack ?? []).map { l -> String in
            let t = l.time ?? LayerTimeDTO()
            return "\(l.id.isEmpty ? "0" : l.id):\(t.offset)+\(t.in)"
        }.joined(separator: ",")
        let d = "banner=\((m.banner ?? "-").replacingOccurrences(of: " ", with: "_"))"
        return [a, b, c, "layers=\(ls)", d].joined(separator: " ")
    }

    /// The atlas as it is: its nodes and edges, the asset nodes by name
    /// column:row (destinations "[timeline]", leaves "~", removable "-"),
    /// the ops "op>into" and the layers "layer>into:look", what is
    /// selected, opened, played.
    @MainActor
    static func atlasSummary(_ m: AppModel) -> String {
        let name = { (id: String?) -> String in
            (id.flatMap { m.asset(id: $0)?.name } ?? "-")
                .replacingOccurrences(of: " ", with: "_")
        }
        guard let g = m.atlas else {
            return "screen=\(m.screen.rawValue) atlas=- banner=\((m.banner ?? "-").replacingOccurrences(of: " ", with: "_"))"
        }
        var assets: [String] = []
        var ops: [String] = []
        for n in g.graph.nodes {
            let at = "\(n.column):\(String(format: "%.2f", n.row))"
            if n.isAsset {
                var s = "\(name(n.asset))@\(at)"
                if let d = n.destination { s += "[\(d)]" }
                if n.leaf == true { s += "~" }
                if m.atlasRemovable(n) { s += "-" }
                assets.append(s)
            } else if n.type == "layer" {
                let look = (n.look ?? []).joined(separator: "+")
                ops.append("L\(n.layer.map { $0.isEmpty ? "0" : $0 } ?? "?")>\(name(n.into)):\(look.isEmpty ? "-" : look)@\(at)\(m.atlasCanDisconnect(n) ? "" : "!")")
            } else {
                ops.append("\(n.op ?? "?")>\(name(n.into))@\(at)")
            }
        }
        let sel = m.atlasSelected.map { s -> String in
            guard let i = g.index[s] else { return s }
            let n = g.graph.nodes[i]
            return n.isAsset ? name(n.asset) : "\(n.type):\(name(n.into))/\(n.layer ?? n.op ?? "")"
        } ?? "-"
        let a = "screen=\(m.screen.rawValue) nodes=\(g.graph.nodes.count) edges=\(g.graph.edges.count) columns=\(g.graph.columns) size=\(Int(g.size.width))x\(Int(g.size.height)) zoom=\(String(format: "%.2f", m.atlasZoom))"
        let b = "selected=\(sel) expanded=\(name(m.atlasExpanded)) playing=\(name(m.atlasPlaying)) preparing=\(m.atlasPreparing) player=\(m.atlasPlayer.map { String(format: "%.2f@%.1f", $0.currentTime().seconds, $0.rate) } ?? "-")"
        // What is in sight, and the graph's point at its middle: a zoom
        // keeps it where it was.
        let v = m.atlasVisible
        let mid = m.atlasGraphPoint(at: CGPoint(x: m.atlasViewport.width / 2,
                                                y: m.atlasViewport.height / 2))
        let view = String(format: "view=%.0f,%.0f,%.0fx%.0f mid=%.1f,%.1f",
                          v.minX, v.minY, v.width, v.height, mid.x, mid.y)
        let pop = m.atlasPlayback.map {
            "popup=\($0.frame)/\($0.length)@\(String(format: "%.1f", $0.rate))\($0.muted ? ":muted" : "")\($0.loops ? ":loop" : "") at=\(String(format: "%.3f", $0.player.currentTime().seconds))"
        } ?? "popup=-"
        // The scroll view's own offset, as AppKit has it: what a zoom
        // asked for, done or not.
        var ns = "-"
        var area: CGFloat = 0
        func walk(_ v: NSView) {
            if let sv = v as? NSScrollView, let d = sv.documentView,
               d.frame.width * d.frame.height > area {
                area = d.frame.width * d.frame.height
                let o = sv.contentView.bounds.origin
                ns = String(format: "%.0f,%.0f/%.0fx%.0f", o.x, o.y,
                            d.frame.width, d.frame.height)
            }
            v.subviews.forEach(walk)
        }
        if let root = m.editorWindow?.contentView { walk(root) }
        let b2 = "\(view) ns=\(ns) \(pop) markdown=\(m.promptMarkdown)"
        let c = "assets=\(assets.joined(separator: ",")) ops=\(ops.joined(separator: ","))"
        let d = "stage=\(name(m.stageAssetId)) banner=\((m.banner ?? "-").replacingOccurrences(of: " ", with: "_"))"
        // Generate nodes: <id's end>:<target>:<state>:<model>:p<prompt>:
        // r<row>:s<seed>@<column>, the one opened out, its ⓧ links.
        var gens: [String] = []
        for n in g.graph.nodes {
            guard let x = n.generate else { continue }
            let state: String = switch m.atlasRun(x) {
            case .draft: "draft"
            case .working(let t): t.running ? "running" : "queued"
            case .made: "made"
            case .failed: "failed"
            case .gone: "gone"
            case .enhancing: "writing"
            }
            let seed = x.started.map { "\($0.seed)" + ($0.seedGiven == true ? "!" : "") }
                ?? (x.seed < 0 ? "random" : String(x.seed))
            let row = x.refs.map { name($0) }.joined(separator: "+")
            gens.append("\(x.recorded == true ? "rec:" : "")\(x.id.suffix(6)):\(x.target):\(state):\(x.started?.model ?? (x.model.isEmpty ? "auto" : x.model)):\(x.preference)\(x.custom ? "+custom" : ""):\(x.width)x\(x.height):p\(name(x.prompt)):r\(row.isEmpty ? "-" : row):s\(seed)@\(n.type == "generate" ? "g" : "op>\(name(n.into))")\(n.column)")
        }
        let cutCount = g.ends.indices.filter {
            let to = g.graph.nodes[g.ends[$0].1]
            return to.type == "generate" && to.generate?.started == nil
        }.count
        // What is typed and not taken, by node; the open node's draft
        // size (regenerated past 768P) and its Custom's refine group.
        let typed = m.atlasNodeFields.map { n, f in
            "\(n.suffix(6)):" + f.keys.sorted().map { "\($0)=\(f[$0] ?? "")" }
                .joined(separator: "+")
        }.joined(separator: ",")
        let openGen = m.atlasNodeOpen.flatMap(m.atlasGenerateNode)
        let regen = openGen.flatMap { x in
            m.regenerateDraft(model: x.started?.model ?? m.atlasNodeModel(x),
                              width: x.width, height: x.height)
        }.map { "\($0.width)x\($0.height)" } ?? "-"
        let e0 = "typed=\(typed.isEmpty ? "-" : typed) regen=\(regen) tuneRegen=\(m.atlasNodeTuning?.tuningInfo?.tuning.twoPassBy ?? "-")"
        let e = "\(e0) gen=\(gens.isEmpty ? "-" : gens.joined(separator: ",")) open=\(m.atlasNodeOpen.map { String($0.suffix(6)) } ?? "-") tune=\(m.atlasNodeTuneOpen && m.atlasNodeTuning != nil ? (m.atlasNodeTuning?.tuningInfo?.tuning.numbers["steps"]).map { "steps\(Int($0))" } ?? "on" : "-") cuts=\(cutCount)"
        // The graph moving (AtlasMotion): how far as last drawn, nodes
        // moved, come and gone, edges come and gone.
        let mo = m.atlasMotion
        let moved = g.graph.nodes.indices.filter { i in
            mo.from[g.graph.nodes[i].id].map { $0 != g.frames[i] } ?? false
        }.count
        let came = g.graph.nodes.filter { mo.isNew($0.id) }.count
        let f = "motion=\(String(format: "%.2f", mo.progress(m.atlasShownPhase))):\(moved)moved+\(came)new+\(mo.goneNodes.count)gone+\(mo.fresh.count)edges-new+\(mo.gone.count)edges-gone"
        return [a, b, b2, c, d, e, f].joined(separator: " ")
    }

    /// A scripted Continue: "N" (2 and up) its last N seconds as a
    /// reference, "latent:N" from the latents it kept, "through" through
    /// its end (FL2VA, by them), "cleaned" so with its guide cleaned,
    /// anything else the clip as it is.
    @MainActor
    static func continueScripted(_ m: AppModel, _ how: String) {
        if how == "through" {
            m.continueClip(method: .through)
        } else if how == "cleaned" {
            m.continueClip(method: .cleaned)
        } else if how.hasPrefix("latent:"), let s = Int(how.dropFirst(7)) {
            m.continueClip(seconds: s, method: .latents)
        } else if let s = Int(how), s >= 2 {
            m.continueClip(seconds: s)
        } else {
            m.continueClip()
        }
    }

    /// The timeline as it is: "open=true rows=3 zoom=1.00 frame=48/120
    /// selected=1 layers=1:30-54:clip:k30,0:12-30:clip events=0,12,30"
    /// -- each row top first, its id ("0" layer 0), start, end, kind,
    /// keys, a waveform, hidden.
    @MainActor
    static func timelineSummary(_ m: AppModel) -> String {
        let t = m.timelineModel
        let rows = t.rows.map { r -> String in
            let id = r.id.isEmpty ? "0" : r.id
            let end = r.end.map(String.init) ?? "on"
            // Between two keys how the values go on: ">" moving, "|"
            // held to the next, "/" nothing changing.
            let keys = r.keys.isEmpty ? ""
                : ":k" + r.keys.enumerated().map { i, k in
                    let way = i + 1 == r.keys.count ? ""
                        : r.ways[k] == .moves ? ">"
                        : r.ways[k] == .jumps ? "|" : "/"
                    return "\(k)\(way)"
                }.joined()
            let wave = r.wave != nil ? ":wave" : ""
            // Its beats (DESIGN §4v): how many, the first few frames.
            let beats = r.beats.isEmpty ? ""
                : ":b\(r.beats.count)@"
                    + r.beats.prefix(4).map(String.init).joined(separator: "/")
            // Its bookmarks (DESIGN §4w): how many, the first few -- each
            // its frame and kind's letter (s speech, n sound, c scene).
            let marks = r.bookmarks.isEmpty ? ""
                : ":m\(r.bookmarks.count)@"
                    + r.bookmarks.prefix(4).map { b in
                        "\(b.frame)\(b.kind == .speech ? "s" : b.kind == .sound ? "n" : "c")"
                    }.joined(separator: "/")
            let shown = (r.visible ? "" : ":hidden")
                + (r.locked ? ":locked" : "")
                + (r.separator ? ":sep" : "")
            // A folder's header: its id and its layers' spans together;
            // a layer in one set in by ">".
            if r.isFolder {
                let spans = r.union.map { "\($0.lowerBound)-\($0.upperBound)" }
                    .joined(separator: "+")
                return "[\(r.folder ?? "")\(r.folded ? ":folded" : ""):\(spans)\(shown)]"
            }
            let inset = r.depth > 0 ? ">" : ""
            return "\(inset)\(id):\(r.start)-\(end):\(r.kind)\(keys)\(wave)\(beats)\(marks)\(shown)"
        }.joined(separator: ",")
        let sel = t.selected == TimelineModel.noLayer ? "-"
            : t.selected.isEmpty ? "0" : t.selected
        let zoom = String(format: "%.2f", t.zoom)
        let events = t.events.map(String.init).joined(separator: ",")
        // In parts: one chain of + took the type checker past its limit.
        let layers = rows.isEmpty ? "-" : rows
        let panel = m.openPanel.map { "\($0)" } ?? "-"
        let a = "open=\(m.timelineOpen) available=\(m.timelineAvailable)"
        let b = "rows=\(m.timelineRows) zoom=\(zoom) scroll=\(TimelineNSView.shown?.scrollSummary ?? "-")"
        let c = "frame=\(t.playhead)/\(t.frames) cutting=\(t.cutting)"
        let d = "selected=\(sel) layers=\(layers) events=\(events)"
        let e = "panel=\(panel) assets=\(m.assets.count)"
        // The playhead off the selected layer: before or after it.
        let f = "off=\(m.layerOffStage?.rawValue ?? "-")"
        // Its transitions, from>to:kind; what ⌘ highlights.
        let tr = t.transitions.map {
            "\($0.from.isEmpty ? "0" : $0.from)>\($0.to.isEmpty ? "0" : $0.to):\($0.kind)"
        }.joined(separator: ",")
        let g = "transitions=\(tr.isEmpty ? "-" : tr) highlights=\(TimelineNSView.shown?.overlapSummary ?? "-")"
        // The track view's tracks, top first, each its rows' ids -- a
        // folder's header "[f1]" -- joined by "+"; "-" in the layer view.
        let lanes = t.lanes.map { ls in
            ls.map { l in
                l.map { i -> String in
                    let r = t.rows[i]
                    return r.isFolder ? "[\(r.folder ?? "")]"
                        : r.id.isEmpty ? "0" : r.id
                }.joined(separator: "+")
            }.joined(separator: "|")
        } ?? "-"
        let h = "tracks=\(m.timelineTracks) lanes=\(lanes)"
        return [a, b, c, d, e, f, g, h].joined(separator: " ")
    }

    /// The downloads: "z-image-turbo:running:0.42" -- each one's model,
    /// state and progress.
    /// "12.30+0.00/31.20" (GPU + ANE / the highest), or "-"; a fleet's
    /// with its members after a colon ("Studio=12.30,Mini=-").
    static func flopsSummary(_ f: MachineMonitor.Flops?) -> String {
        guard let f else { return "-" }
        var s = String(format: "%.2f+%.2f/%.2f", f.gpu, f.ane, f.peak)
        if !f.members.isEmpty {
            s += ":" + f.members.map { m in
                m.name.replacingOccurrences(of: " ", with: "_") + "="
                    + (m.gpu.map { String(format: "%.2f", $0 + (m.ane ?? 0)) }
                       ?? "-")
            }.joined(separator: ",")
        }
        return s
    }

    @MainActor
    static func downloadSummary(_ m: AppModel) -> String {
        let d = m.jobs.values.filter { $0.purpose == "download" }
        return d.isEmpty ? "-" : d.map {
            "\($0.model):\($0.state):\(String(format: "%.3f", $0.progress))"
        }.sorted().joined(separator: ",")
    }

    /// The task queue: "T0:running:generate,T1:queued:export" -- one
    /// waiting for a download "D:waiting:generate".
    @MainActor
    static func taskSummary(_ m: AppModel) -> String {
        m.tasks.isEmpty ? "-" : m.tasks.map {
            $0.waits ? "D:waiting:\($0.kind)"
                : "\($0.badge):\($0.state):\($0.kind)"
        }.joined(separator: ",")
    }

    /// The stacked inspector's open sections: "layers:1.00@312" -- each
    /// one's share and height.
    @MainActor
    static func panelSummary(_ m: AppModel) -> String {
        InspectorTab.allCases.filter { !m.inspectorFolded.contains($0) }
            .map { t in
                "\(t.rawValue):\(String(format: "%.2f", m.inspectorWeight(t)))@\(Int(m.inspectorHeights[t] ?? 0))"
            }.joined(separator: ",")
    }

    /// Characters typed into what has the window's keyboard -- "\r"
    /// Return, "\u{1b}" Escape -- as key events sent to the window.
    @MainActor
    static func sendKeys(_ m: AppModel, _ text: String) {
        guard let w = m.editorWindow else { return }
        for ch in text {
            let code: UInt16 = ch == "\r" ? 36 : ch == "\u{1b}" ? 53 : 0
            if let e = NSEvent.keyEvent(
                with: .keyDown, location: .zero, modifierFlags: [],
                timestamp: 0, windowNumber: w.windowNumber, context: nil,
                characters: String(ch),
                charactersIgnoringModifiers: String(ch),
                isARepeat: false, keyCode: code) {
                w.sendEvent(e)
            }
        }
    }

    /// Space, as the keyboard sends it, through the app's event path (its
    /// monitors included).
    @MainActor
    static func postSpace(_ m: AppModel) {
        guard let w = m.editorWindow,
              let ev = NSEvent.keyEvent(
                  with: .keyDown, location: .zero, modifierFlags: [],
                  timestamp: 0, windowNumber: w.windowNumber, context: nil,
                  characters: " ", charactersIgnoringModifiers: " ",
                  isARepeat: false, keyCode: 49) else { return }
        NSApp.postEvent(ev, atStart: false)
    }

    /// A double-click posted to the window at (x, y) points from its top
    /// left: the pointer there first, then two clicks 180 ms apart.
    @MainActor
    static func postDoubleClick(x: Double, y: Double) async {
        guard let win = NSApp.windows.first(where: { $0.isVisible }) else {
            return
        }
        let p = NSPoint(x: x, y: win.frame.height - y)
        func post(_ type: NSEvent.EventType, _ clicks: Int) {
            if let ev = NSEvent.mouseEvent(
                with: type, location: p, modifierFlags: [],
                timestamp: ProcessInfo.processInfo.systemUptime,
                windowNumber: win.windowNumber, context: nil,
                eventNumber: 0, clickCount: clicks, pressure: 1) {
                win.sendEvent(ev)
            }
        }
        // At a hand's pace: the pointer resting first, each press held a
        // moment -- SwiftUI's taps missed the second click of a faster one
        // in a scroll view (the prompt tabs).
        post(.mouseMoved, 0)
        try? await Task.sleep(for: .milliseconds(600))
        post(.leftMouseDown, 1)
        try? await Task.sleep(for: .milliseconds(60))
        post(.leftMouseUp, 1)
        try? await Task.sleep(for: .milliseconds(180))
        post(.leftMouseDown, 2)
        try? await Task.sleep(for: .milliseconds(60))
        post(.leftMouseUp, 2)
    }

    /// The status bar's items shown, "gpu,ram,..." ("-": none).
    @MainActor
    static func statusItems(_ m: AppModel) -> String {
        let shown = StatusBarItem.allCases.filter { m.showsStatusItem($0) }
        return shown.isEmpty ? "-" : shown.map(\.rawValue)
            .joined(separator: ",")
    }

    /// A right-click posted on the status bar, at its left edge: the menu
    /// it opens read as it tracks -- "+GPU,-ANE,...,Hide_Status_Bar" --
    /// then shut, the item titled `pick` performed. "no-menu" when none
    /// opened in three seconds.
    @MainActor
    static func statusMenu(pick: String?) async -> String {
        guard let win = NSApp.windows.first(where: { $0.isVisible }) else {
            return "no-window"
        }
        // What the closures share: the observer, the menu once it opened
        // (AppKit's, used on the main thread alone), whether it is over.
        final class Watch: @unchecked Sendable {
            var token: NSObjectProtocol?
            var menu: NSMenu?
            var done = false
        }
        let watch = Watch()
        return await withCheckedContinuation { cont in
            // A closure, not a local func: the observer's and the timer's
            // Sendable closures call it (Watch is shared by contract).
            let finish: @MainActor @Sendable (String) -> Void = { s in
                guard !watch.done else { return }
                watch.done = true
                if let t = watch.token {
                    NotificationCenter.default.removeObserver(t)
                }
                cont.resume(returning: s)
            }
            watch.token = NotificationCenter.default.addObserver(
                forName: NSMenu.didBeginTrackingNotification, object: nil,
                queue: .main) { note in
                watch.menu = note.object as? NSMenu
                MainActor.assumeIsolated {
                    guard let menu = watch.menu else { return }
                    let items = menu.items.map { i in
                        i.isSeparatorItem ? "|" :
                            (i.state == .on ? "+" : i.action == nil ? ""
                                : "-") + i.title
                            .replacingOccurrences(of: " ", with: "_")
                    }.joined(separator: ",")
                    Task { @MainActor in
                        try? await Task.sleep(for: .milliseconds(300))
                        guard let menu = watch.menu else { return }
                        menu.cancelTrackingWithoutAnimation()
                        if let pick, let i = menu.items.firstIndex(
                            where: { $0.title == pick }) {
                            menu.performActionForItem(at: i)
                        }
                        finish(items)
                    }
                }
            }
            // In the bar's left padding: the bar's own, no meter's.
            let p = NSPoint(x: 6, y: StatusBar.height / 2)
            for type in [NSEvent.EventType.rightMouseDown, .rightMouseUp] {
                if let ev = NSEvent.mouseEvent(
                    with: type, location: p, modifierFlags: [],
                    timestamp: 0, windowNumber: win.windowNumber,
                    context: nil, eventNumber: 0, clickCount: 1,
                    pressure: 1) {
                    NSApp.postEvent(ev, atStart: false)
                }
            }
            DispatchQueue.main.asyncAfter(deadline: .now() + 3) {
                MainActor.assumeIsolated { finish("no-menu") }
            }
        }
    }

    /// The pointer moved to (x, y) points from the window's top left:
    /// posted to the app's event queue (its monitors see it), or handed to
    /// the window's SwiftUI itself (`toHost`), as the pointer's moves over
    /// its own views are.
    @MainActor
    static func postMove(x: Double, y: Double, toHost: Bool) {
        guard let win = NSApp.windows.first(where: { $0.isVisible }),
              let ev = NSEvent.mouseEvent(
                  with: .mouseMoved,
                  location: NSPoint(x: x, y: win.frame.height - y),
                  modifierFlags: [],
                  timestamp: ProcessInfo.processInfo.systemUptime,
                  windowNumber: win.windowNumber, context: nil,
                  eventNumber: 0, clickCount: 0, pressure: 0)
        else { return }
        if toHost {
            win.contentView?.mouseMoved(with: ev)
        } else {
            NSApp.postEvent(ev, atStart: false)
        }
    }

    /// The Atlas graph's own point under (x, y), points from the window's
    /// top left: through its scroll view (the largest's document), as
    /// AtlasBackdrop reads a scroll's.
    @MainActor
    static func atlasPointUnder(_ m: AppModel, x: Double,
                                        y: Double) -> CGPoint {
        guard let w = m.editorWindow, let root = w.contentView
        else { return .zero }
        var best: NSScrollView?
        var area: CGFloat = 0
        func walk(_ v: NSView) {
            if let sv = v as? NSScrollView, let d = sv.documentView,
               d.frame.width * d.frame.height > area {
                area = d.frame.width * d.frame.height
                best = sv
            }
            v.subviews.forEach(walk)
        }
        walk(root)
        guard let sv = best else { return .zero }
        let p = sv.convert(NSPoint(x: x, y: w.frame.height - y), from: nil)
        let top = CGPoint(x: p.x,
                          y: sv.isFlipped ? p.y : sv.bounds.height - p.y)
        return m.atlasGraphPoint(at: m.atlasViewportPoint(top))
    }

    /// A scroll posted to the window at (x, y) points from its top left,
    /// backed by a CGEvent as the window server's are -- continuous (a
    /// trackpad's points) or a wheel's lines: how AppKit reads it, the
    /// window it names ("win" this one), its precision and deltas. Made
    /// from a mouse move's CGEvent, which names the window (a scroll
    /// made alone names none, and goes nowhere).
    @MainActor
    static func postScroll(dx: Double, dy: Double, x: Double,
                                   y: Double, lines: Bool,
                                   command: Bool) -> String {
        guard let win = NSApp.windows.first(where: { $0.isVisible }),
              let move = NSEvent.mouseEvent(
                  with: .mouseMoved,
                  location: NSPoint(x: x, y: win.frame.height - y),
                  modifierFlags: [], timestamp: 0,
                  windowNumber: win.windowNumber, context: nil,
                  eventNumber: 0, clickCount: 0, pressure: 0),
              let cg = move.cgEvent
        else { return "-" }
        cg.type = .scrollWheel
        cg.setIntegerValueField(.scrollWheelEventIsContinuous,
                                value: lines ? 0 : 1)
        cg.setIntegerValueField(lines ? .scrollWheelEventDeltaAxis1
                                      : .scrollWheelEventPointDeltaAxis1,
                                value: Int64(dy))
        cg.setIntegerValueField(lines ? .scrollWheelEventDeltaAxis2
                                      : .scrollWheelEventPointDeltaAxis2,
                                value: Int64(dx))
        cg.setDoubleValueField(.scrollWheelEventFixedPtDeltaAxis1, value: dy)
        cg.setDoubleValueField(.scrollWheelEventFixedPtDeltaAxis2, value: dx)
        cg.flags = command ? .maskCommand : []
        guard let e = NSEvent(cgEvent: cg) else { return "-" }
        NSApp.postEvent(e, atStart: false)
        let p = e.locationInWindow
        return "\(e.window === win ? "win" : "none")@\(Int(p.x)),\(Int(win.frame.height - p.y)):\(e.hasPreciseScrollingDeltas ? "precise" : "lines"):\(e.scrollingDeltaX),\(e.scrollingDeltaY)\(e.modifierFlags.contains(.command) ? ":cmd" : "")"
    }

    /// The AppKit view a click at (x, y) points from the window's top
    /// left goes to, then its ancestors: "AVPlayerView<AppKitPlatform...".
    @MainActor
    static func hitChain(x: Double, y: Double) -> String {
        guard let w = NSApp.windows.first(where: { $0.isVisible }),
              let root = w.contentView?.superview else { return "-" }
        var chain: [String] = []
        var v = root.hitTest(NSPoint(x: x, y: w.frame.height - y))
        while let view = v, chain.count < 8 {
            chain.append(String(describing: type(of: view)))
            v = view.superview
        }
        return chain.joined(separator: "<")
    }

    /// The cursor by name, as far as AppKit's own are told apart.
    @MainActor
    static func cursorName(_ c: NSCursor) -> String {
        let known: [(NSCursor, String)] = [
            (.arrow, "arrow"), (.openHand, "openHand"),
            (.closedHand, "closedHand"), (.pointingHand, "pointingHand"),
            (.iBeam, "iBeam"), (.crosshair, "crosshair"),
        ]
        return known.first { $0.0 == c }?.1 ?? "other"
    }

    /// A click -- down, then up -- posted to the window at (x, y) points
    /// from its top left, through the app's own event queue.
    @MainActor
    static func postClick(x: Double, y: Double,
                                  in window: NSWindow? = nil) {
        guard let win = window
                ?? NSApp.windows.first(where: { $0.isVisible }) else {
            return
        }
        postedClickAt = CACurrentMediaTime()
        let p = NSPoint(x: x, y: win.frame.height - y)
        for type in [NSEvent.EventType.leftMouseDown, .leftMouseUp] {
            if let ev = NSEvent.mouseEvent(
                with: type, location: p, modifierFlags: [], timestamp: 0,
                windowNumber: win.windowNumber, context: nil,
                eventNumber: 0, clickCount: 1, pressure: 1) {
                NSApp.postEvent(ev, atStart: false)
            }
        }
    }

    /// A click held `ms` between its press and its release.
    @MainActor
    static func postClick(x: Double, y: Double,
                                  holding ms: Int) async {
        guard let win = NSApp.windows.first(where: { $0.isVisible }) else {
            return
        }
        postedClickAt = CACurrentMediaTime()
        let p = NSPoint(x: x, y: win.frame.height - y)
        for type in [NSEvent.EventType.leftMouseDown, .leftMouseUp] {
            if type == .leftMouseUp {
                try? await Task.sleep(for: .milliseconds(ms))
            }
            if let ev = NSEvent.mouseEvent(
                with: type, location: p, modifierFlags: [], timestamp: 0,
                windowNumber: win.windowNumber, context: nil,
                eventNumber: 0, clickCount: 1, pressure: 1) {
                NSApp.postEvent(ev, atStart: false)
            }
        }
    }

    /// The fields focus visits from `start`, pressing Tab `count` times.
    @MainActor
    static func tabOrder(from start: String,
                                 count: Int) async -> [String] {
        guard let win = NSApp.windows.first(where: { $0.isVisible }),
              let root = win.contentView?.superview,
              let field = fields(in: root).first(where: {
                  $0.placeholderString == start })
        else { return ["no field \(start)"] }
        win.makeKeyAndOrderFront(nil)
        win.makeFirstResponder(field)
        var out = [focusName(win.firstResponder)]
        for _ in 0..<count {
            guard let ev = NSEvent.keyEvent(
                with: .keyDown, location: .zero, modifierFlags: [],
                timestamp: 0, windowNumber: win.windowNumber, context: nil,
                characters: "\t", charactersIgnoringModifiers: "\t",
                isARepeat: false, keyCode: 48) else { break }
            win.sendEvent(ev)
            try? await Task.sleep(for: .milliseconds(150))
            out.append(focusName(win.firstResponder))
        }
        return out
    }

    @MainActor
    static func clickStepper(field: String, up: Bool,
                                     times: Int) async {
        for win in NSApp.windows where win.isVisible {
            guard let root = win.contentView?.superview,
                  let f = fields(in: root).first(where: {
                      $0.placeholderString == field }) else { continue }
            win.makeFirstResponder(f)
            let fr = f.convert(f.bounds, to: nil)
            // The stepper beside it: the nearest one to its right, on
            // its row.
            let steppers = views(NSStepper.self, in: root).map {
                ($0, $0.convert($0.bounds, to: nil))
            }.filter { abs($0.1.midY - fr.midY) < 8 && $0.1.minX >= fr.maxX }
            guard let (_, sr) = steppers.min(by: { $0.1.minX < $1.1.minX })
            else { return }
            let pt = NSPoint(x: sr.midX,
                             y: up ? sr.maxY - sr.height / 4
                                   : sr.minY + sr.height / 4)
            func event(_ type: NSEvent.EventType) -> NSEvent? {
                NSEvent.mouseEvent(
                    with: type, location: pt, modifierFlags: [],
                    timestamp: ProcessInfo.processInfo.systemUptime,
                    windowNumber: win.windowNumber, context: nil,
                    eventNumber: 0, clickCount: 1, pressure: 1)
            }
            for _ in 0..<times {
                // The stepper tracks the press in its own loop: the
                // release waits in the queue for it.
                guard let down = event(.leftMouseDown),
                      let upEv = event(.leftMouseUp) else { break }
                NSApp.postEvent(upEv, atStart: false)
                win.sendEvent(down)
                try? await Task.sleep(for: .milliseconds(250))
            }
            let still = (win.firstResponder as? NSTextView)?.delegate === f
            FileHandle.standardError.write(Data(
                "snapshot: stepper field=\(field) stillFocused=\(still) text=\(f.stringValue)\n"
                    .utf8))
            return
        }
    }

    @MainActor
    static func views<V: NSView>(_ type: V.Type,
                                         in v: NSView) -> [V] {
        var out: [V] = []
        if let hit = v as? V { out.append(hit) }
        for sub in v.subviews { out += views(type, in: sub) }
        return out
    }

    @MainActor
    static func fields(in v: NSView) -> [NSTextField] {
        var out: [NSTextField] = []
        if let f = v as? NSTextField, f.isEditable { out.append(f) }
        for sub in v.subviews { out += fields(in: sub) }
        return out
    }

    /// "x,y,wxh" in points, rounded; "-" for none.
    static func rectText(_ r: CGRect) -> String {
        r.isNull || r.isInfinite ? "-"
            : "\(Int(r.minX.rounded())),\(Int(r.minY.rounded())),"
                + "\(Int(r.width.rounded()))x\(Int(r.height.rounded()))"
    }

    /// Where the keyboard is, and the prompt's caret: "fr=<the editor
    /// window's first responder> key=<that window key> caret=<the
    /// prompt's text view first responder or not>/<drawn or not>:<each
    /// insertion indicator in the window -- its owner, display mode (0
    /// automatic, 1 hidden, 2 visible), h hidden>".
    @MainActor
    static func keyboardSummary(_ m: AppModel) -> String {
        guard let w = m.editorWindow
                ?? NSApp.windows.first(where: { $0.isVisible }) else {
            return "fr=- key=- caret=-"
        }
        let tv = m.promptTextView
        var marks: [String] = []
        var queue: [NSView] = w.contentView.map { [$0] } ?? []
        while let v = queue.popLast() {
            if let i = v as? NSTextInsertionIndicator {
                let owner = i.superview.map {
                    String(describing: type(of: $0)) } ?? "-"
                marks.append("\(owner)/\(i.displayMode.rawValue)"
                             + (i.isHiddenOrHasHiddenAncestor ? "h" : ""))
                continue
            }
            queue += v.subviews
        }
        let mine = tv.map {
            (w.firstResponder === $0 ? "fr" : "nofr")
                + ($0.shouldDrawInsertionPoint ? "/draws" : "/off")
        } ?? "-"
        return "fr=\(focusName(w.firstResponder)) key=\(w.isKeyWindow) "
            + "caret=\(mine):\(marks.isEmpty ? "-" : marks.joined(separator: ","))"
            + " viewOnly=\(m.viewOnly) appScreen=\(m.screen.rawValue)"
            + " target=\(m.modality.rawValue) startFlash=\(m.startFlash)"
            + " timeline=\(m.timelineOpen)"
            + " markup=\(m.markupOpen) immersive=\(m.promptImmersive)"
            + " page=\(m.stagePage + 1)/\(m.stagePages)"
    }

    @MainActor
    static func focusName(_ r: NSResponder?) -> String {
        if let tv = r as? NSTextView, let f = tv.delegate as? NSTextField {
            return f.placeholderString ?? f.stringValue
        }
        return r.map { String(describing: type(of: $0)) } ?? "-"
    }

    /// The prompt's text view -- its scroll view -- in the window, for the
    /// hooks: "x,y,wxh" in points from the window's top left; "-" when
    /// none shows.
    @MainActor
    static func promptBoxRect() -> String {
        guard let win = NSApp.windows.first(where: { $0.isVisible }),
              let root = win.contentView?.superview,
              let tv = find(PromptTextView.self, in: root) else { return "-" }
        let v: NSView = tv.enclosingScrollView ?? tv
        let r: NSRect = v.convert(v.bounds, to: nil)
        let h: CGFloat = win.contentView?.frame.height ?? 0
        return "\(Int(r.minX)),\(Int(h - r.maxY)),\(Int(r.width))x\(Int(r.height))"
    }

    /// The agent chat's conversation as AppKit scrolls it: the tallest
    /// scroll view inside the chat's frame.
    @MainActor
    static func chatScroller(_ m: AppModel) -> NSScrollView? {
        guard let win = m.editorWindow
                ?? NSApp.windows.first(where: { $0.isVisible }),
              let content = win.contentView else { return nil }
        let chat = m.agentChatFrame
        let h = content.frame.height
        var best: NSScrollView?
        var queue: [NSView] = [content]
        while let v = queue.popLast() {
            if let sv = v as? NSScrollView, sv.documentView != nil {
                let r = sv.convert(sv.bounds, to: nil)
                let top = CGRect(x: r.minX, y: h - r.maxY,
                                 width: r.width, height: r.height)
                if chat.insetBy(dx: -2, dy: -2).contains(top),
                   top.height > (best?.frame.height ?? 0) {
                    best = sv
                }
            }
            queue += v.subviews
        }
        return best
    }

    /// "y=<scrolled from the top> of=<content height> in=<the visible
    /// height> past=<how far the visible part runs past the content's
    /// end>": a chat scrolled past its end shows nothing.
    @MainActor
    static func chatScrollSummary(_ m: AppModel) -> String {
        guard let sv = chatScroller(m), let doc = sv.documentView else {
            return "-"
        }
        let clip = sv.contentView.bounds
        let of = doc.frame.height
        let y = doc.isFlipped ? clip.minY : of - clip.maxY
        return "y=\(Int(y)) of=\(Int(of)) in=\(Int(clip.height)) "
            + "past=\(Int(y + clip.height - of))"
    }

    @MainActor
    static func find<V: NSView>(_ type: V.Type, in v: NSView) -> V? {
        if let hit = v as? V { return hit }
        for sub in v.subviews {
            if let hit = find(type, in: sub) { return hit }
        }
        return nil
    }
}
