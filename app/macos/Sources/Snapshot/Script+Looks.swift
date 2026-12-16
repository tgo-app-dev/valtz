import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: The Color, Grade and Audio panels; guides and trim.

extension AppDelegate {
    @MainActor
    func snapshotLooks(_ m: AppModel, env: [String: String],
                       path: String, delay: Double) async {
        // The COLOR panel (ColorMixer.swift), opened: "set:hue@0=0.5,
        // hue@60=0,sat@240=-1" its curves' points (each curve named
        // given those points alone; "set:none" none -- at the frame
        // shown, on a clip), "target:on|off", "tdrag:x,y>x,y" a target-
        // tool drag in canvas pixels (pressed, eight steps, let go) and
        // "ctdrag:" the same with ⌘ held; on the DISKS, posted through
        // the window as a hand's would be -- "pdrag:hue:0.5,0.3>0.8,0.3"
        // a drag, at fractions of the disk's view from its top left
        // (24 points past its rim: off it), "pclick:hue:0.5,0.3" a
        // click, "pdclick:" a double-click, "podrag:" a drag with ⌥
        // held; "bypass:on|off", "reset", "frame:<n>" the player there,
        // "sweep:hue@0=0>1@60" a point's value dragged (60 values 16 ms
        // apart, then rest: printing `snapshot: color-sweep steps= took=
        // during=<small>small+<full>full lastDuring= after= settled=
        // surface= image=` -- the live draws, how far the last trailed
        // the drag, when the draw at the picture's size came), "key" a
        // key of the look toggled there (a clip), "curves" the curves
        // as this draws them against the kernel's table from the core
        // (`snapshot: color-curves worst=`); away from the picture, as a
        // person goes -- refused while the target tool is on --
        // "view:<id>|newest-image", "active:<id>", "layer:<n>" (its
        // place, bottom first), "page:<n>" (from 0), "compare",
        // "start" -- each printing `snapshot: color <step> target=
        // ready= hue=<the target's> mix=hue:0.0@+0.50,...|sat:-|lum:-
        // tone= bypass= canBypass= keys=` (the look's keys) `viewed=
        // active= layer= page= banner= disks=hue@x,y,wxh,...`.
        if let spec = env["VALTZ_SNAPSHOT_COLOR"] {
            withAnimation(AppModel.motion) { m.openPanel = .color }
            try? await Task.sleep(for: .milliseconds(500))
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                switch kv[0] {
                case "set":
                    if arg == "none" {
                        m.setMix(ColorMix())
                        break
                    }
                    // "hue@30=0.5": the curves named, those points.
                    var given: [String: Double] = [:]
                    for part in arg.split(separator: ",") {
                        let p = part.split(separator: "=")
                        if p.count == 2, let v = Double(p[1]) {
                            given[String(p[0])] = v
                        }
                    }
                    let read = ColorMix(given)
                    var mix = m.adjustments.mix
                    for c in MixChannel.allCases
                    where given.keys.contains(where: {
                        $0.hasPrefix(c.key + "@") }) {
                        mix[c] = read[c]
                    }
                    m.setMix(mix)
                case "target": m.colorTargeting = arg != "off"
                // "thover:x,y": the pointer over canvas pixel x,y
                // with the target tool on -- its loupe: `snapshot:
                // color-loupe at= cells=<read>/<all> mid=#rrggbb`
                // (a clip's frame drawn first).
                case "thover":
                    let xy = arg.split(separator: ",").compactMap {
                        Double($0) }
                    guard xy.count == 2 else { break }
                    let at = CGPoint(x: xy[0], y: xy[1])
                    m.colorTargetPointer(MarkupPointer(phase: .hover,
                                                       point: at))
                    try? await Task.sleep(for: .milliseconds(600))
                    let cells = m.markup.loupe
                    let mid = cells.count == AppModel.loupeSide
                        * AppModel.loupeSide ? cells[cells.count / 2]
                        : nil
                    let hex = mid.map { String(format: "#%02x%02x%02x",
                        Int($0.r * 255), Int($0.g * 255),
                        Int($0.b * 255)) } ?? "-"
                    print("snapshot: color-loupe at=\(m.markup.loupeAt.map { "\(Int($0.x)),\(Int($0.y))" } ?? "-") cells=\(cells.compactMap { $0 }.count)/\(cells.count) mid=\(hex) shown=\(m.markupOverlay.loupeAt != nil)")
                case "draw": Self.drawWindow(to: arg)
                case "tdrag", "ctdrag":
                    let ends = arg.split(separator: ">").map {
                        $0.split(separator: ",").compactMap {
                            Double($0) }
                    }
                    guard ends.count == 2, ends[0].count == 2,
                          ends[1].count == 2 else { break }
                    let a = CGPoint(x: ends[0][0], y: ends[0][1])
                    let b = CGPoint(x: ends[1][0], y: ends[1][1])
                    let cmd = kv[0] == "ctdrag"
                    m.colorTargetPointer(MarkupPointer(
                        phase: .down, point: a, command: cmd))
                    // A clip's frame read first.
                    try? await Task.sleep(for: .milliseconds(600))
                    for i in 1...8 {
                        let t = Double(i) / 8
                        // The hue it read, before it is let go.
                        if i == 8 {
                            print("snapshot: color-target read=\(m.colorTargetHue.map { String(format: "%.1f", $0) } ?? "-") unmixed=\(m.colorTargetDrag?.unmixed ?? false)")
                        }
                        m.colorTargetPointer(MarkupPointer(
                            phase: i == 8 ? .up : .drag,
                            point: CGPoint(x: a.x + (b.x - a.x) * t,
                                           y: a.y + (b.y - a.y) * t),
                            command: cmd))
                        try? await Task.sleep(for: .milliseconds(40))
                    }
                case "pdrag", "podrag", "pclick", "pdclick":
                    // "hue:0.5,0.3>0.8,0.3": the disk, then where.
                    let pp = arg.split(separator: ":", maxSplits: 1)
                    guard pp.count == 2,
                          let c = MixChannel.allCases.first(where: {
                              $0.rawValue.hasPrefix(String(pp[0])) })
                    else { break }
                    let at = pp[1].split(separator: ">").map {
                        $0.split(separator: ",").compactMap { Double($0) }
                    }.filter { $0.count == 2 }
                        .map { CGPoint(x: $0[0], y: $0[1]) }
                    guard let a = at.first else { break }
                    let drag = kv[0] == "pdrag" || kv[0] == "podrag"
                    await Self.postDisk(
                        c, a, drag ? at.last : nil,
                        clicks: kv[0] == "pdclick" ? 2 : 1,
                        flags: kv[0] == "podrag" ? .option : [])
                // A point's value dragged as a hand drags it:
                // "hue@0=0>1@60" -- 60 values from 0 to 1, one every
                // 16 ms -- then the look let rest; how its draws kept up.
                case "sweep":
                    let kv = arg.split(separator: "=")
                    let spec = kv.count == 2 ? kv[1] : ""
                    let parts = spec.split(separator: "@")
                    let ends = (parts.first ?? "").split(separator: ">")
                        .compactMap { Double($0) }
                    let n = parts.count > 1 ? Int(parts[1]) ?? 60 : 60
                    let at = kv.first?.split(separator: "@") ?? []
                    guard kv.count == 2, ends.count == 2, n > 1,
                          at.count == 2, let hue = Double(at[1]),
                          let ch = MixChannel.allCases.first(where: {
                              $0.key == String(at[0]) })
                    else { break }
                    m.lookDraws = (0, 0, 0)
                    let t0 = CACurrentMediaTime()
                    for i in 0..<n {
                        var c = m.adjustments.mix[ch].placed()
                        c.points.removeAll {
                            MixCurve.distance($0.hue, hue) < 1e-6 }
                        c.points.append(MixPoint(
                            hue: hue, value: ends[0] + (ends[1] - ends[0])
                                * Double(i) / Double(n - 1)))
                        c.tidy()
                        m.setMix(ch, c)
                        try? await Task.sleep(for: .milliseconds(16))
                    }
                    let moved = CACurrentMediaTime()
                    let during = m.lookDraws
                    var waited = 0
                    while !m.lookResting && waited < 400 {
                        try? await Task.sleep(for: .milliseconds(5))
                        waited += 1
                    }
                    let ms = { (t: CFTimeInterval) in
                        Int(((t - moved) * 1000).rounded()) }
                    print("snapshot: color-sweep steps=\(n) "
                          + "took=\(Int(((moved - t0) * 1000).rounded()))ms "
                          + "during=\(during.small)small+\(during.full)full "
                          + "lastDuring=\(during.shownAt > 0 ? ms(during.shownAt) : 0)ms "
                          + "after=\(m.lookDraws.small)small+\(m.lookDraws.full)full "
                          + "settled=\(ms(m.lookDraws.shownAt))ms "
                          + "surface=\(m.stage.aSurface.map { "\($0.width)x\($0.height)" } ?? "-") "
                          + "image=\(m.stage.a.map { "\($0.width)x\($0.height)" } ?? "-") "
                          + "composed=\(m.stageComposed)")
                case "curves":
                    // What this draws against the core's table.
                    let chain = m.core?.adjustmentChain(m.adjustments) ?? []
                    let step = chain.first { $0.filter == ColorMixKernel.filter }
                    var worst = 0.0
                    for (c, name) in zip(MixChannel.allCases,
                                         ["inputHue", "inputSaturation",
                                          "inputLuminance"]) {
                        let table = step?.params[name] ?? []
                        for (i, v) in table.enumerated() {
                            let mine = min(1, max(-1, m.adjustments.mix[c]
                                .value(at: Double(i))))
                            worst = max(worst, abs(mine - v))
                        }
                    }
                    print("snapshot: color-curves step=\(step != nil) worst=\(String(format: "%.2e", worst))")
                case "bypass": m.setMixBypass(arg != "off")
                case "reset": m.resetColorMix()
                // A key of the look here (a clip), as the key bar's.
                case "key": m.toggleKey(.adjust)
                case "frame":
                    m.seekVideo(to: Int(arg) ?? 0)
                    try? await Task.sleep(for: .milliseconds(600))
                // Away from the picture, as a person would go: each
                // refused while the target tool is on (`banner=`).
                case "view":
                    let a = arg == "newest-image"
                        ? m.assets.filter { $0.kind == "image"
                            && $0.head > 0 && $0.op != "project" }
                            .max { $0.created < $1.created }
                        : m.asset(id: arg)
                    if let a { m.viewAsset(a) }
                case "active":
                    if let a = m.asset(id: arg) { m.setActive(a) }
                case "layer":
                    // Its place in the stack, bottom first.
                    if let n = Int(arg), let st = m.stageStack,
                       st.layerStack.indices.contains(n) {
                        m.goToLayer(st.layerStack[n].id)
                    }
                case "page": m.goToPage(Int(arg) ?? 1)
                case "compare": m.toggleCompare()
                case "start": m.start()
                default: break
                }
                try? await Task.sleep(for: .milliseconds(500))
                print("snapshot: color \(step) stack=\(m.stackPlayback != nil) target=\(m.colorTargeting) ready=\(m.colorTargetReady) hue=\(m.colorTargetHue.map { String(format: "%.1f", $0) } ?? "-") mix=\(Self.mixSummary(m.adjustments.mix)) tone=\(m.adjustments.toneIsIdentity ? "-" : "set") bypass=\(m.mixBypassed) canBypass=\(m.canBypassMix) keys=\(m.keyedStage ? "\(m.clipAdjustKeys.keys.count)" : "-") panel=\(m.openPanel.map { "\($0)" } ?? "-") viewed=\(m.viewedAsset ?? "-") active=\(m.stageStack?.id ?? "-") layer=\(m.activeLayer.isEmpty ? "0" : m.activeLayer) page=\(m.stagePage) banner=\(m.banner ?? "-") disks=\(Self.disksSummary())")
            }
        }
        // The GRADE panel (ColorGrading.swift), opened: "set:shadows=
        // 240@0.5,highlights=30@0.4,balance=0.2,width=0.4,blend=0.7"
        // (the parts named, the rest kept; "set:none" all at rest -- at
        // the frame shown, on a clip); on the WHEELS, posted through the
        // window as a hand's would be -- "wclick:shadows:0.8,0.5" a
        // click at fractions of the wheel's view from its top left,
        // "wdrag:shadows:0.5,0.5>0.9,0.2" a drag, "wsdrag:" one with ⇧
        // held, "wdclick:" a double-click; "num:balance=0.3" a slider as
        // its binding sets it; "bypass:on|off", "reset" ("reset:shadows"
        // a wheel's menu's), "key" a key of the look there (a clip),
        // "frame:<n>" the player there, "params" the ranges as this
        // works them out against the core's step (`snapshot:
        // grade-params step= worst= tones=`), "active:<id>" another
        // asset active, "sweep:shadows=0>1@60" a tint's strength
        // dragged and how the stage kept up (`snapshot: grade-sweep
        // ...`, Self.sweep), "profile:6:<file>" the system's sampler
        // on this process meanwhile, "pixel:x,y" a still
        // drawn as the stage draws it, read at that pixel (`snapshot:
        // grade-pixel x,y composed= rgb=`, 0...255) -- each printing
        // `snapshot: grade <step>
        // grade=sh:240@0.50|mid:-|hi:30@0.40|bal:+0.20|w:0.40|bl:0.70
        // tone= mix= bypass= canBypass= keys= panel= banner=
        // wheels=shadows@x,y,wxh,...` (points from the window's top
        // left).
        if let spec = env["VALTZ_SNAPSHOT_GRADE"] {
            withAnimation(AppModel.motion) { m.openPanel = .grade }
            try? await Task.sleep(for: .milliseconds(500))
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                switch kv[0] {
                case "set":
                    if arg == "none" {
                        m.setGrade(ColorGrade())
                        break
                    }
                    var g = m.adjustments.grade
                    for part in arg.split(separator: ",") {
                        let p = part.split(separator: "=")
                            .map(String.init)
                        guard p.count == 2 else { continue }
                        if let r = GradeRange(rawValue: p[0]) {
                            let hs = p[1].split(separator: "@")
                                .compactMap { Double($0) }
                            if hs.count == 2 {
                                g[r] = GradeTint(hue: hs[0],
                                                 saturation: hs[1])
                            }
                        } else if let n = ColorGrade.Number(
                                    rawValue: p[0]),
                                  let v = Double(p[1]) {
                            g[n] = v
                        }
                    }
                    m.setGrade(g)
                case "num":
                    let p = arg.split(separator: "=").map(String.init)
                    if p.count == 2,
                       let n = ColorGrade.Number(rawValue: p[0]),
                       let v = Double(p[1]) {
                        m.setGradeNumber(n, v)
                    }
                case "wclick", "wdrag", "wsdrag", "wdclick":
                    // "shadows:0.5,0.5>0.9,0.2": the wheel, then where.
                    let pp = arg.split(separator: ":", maxSplits: 1)
                    guard pp.count == 2,
                          let r = GradeRange.allCases.first(where: {
                              $0.rawValue.hasPrefix(String(pp[0])) }),
                          let v = GradeWheelNSView.view(r) else {
                        print("snapshot: wheel \(arg) not shown")
                        break
                    }
                    let at = pp[1].split(separator: ">").map {
                        $0.split(separator: ",").compactMap { Double($0) }
                    }.filter { $0.count == 2 }
                        .map { CGPoint(x: $0[0], y: $0[1]) }
                    guard let a = at.first else { break }
                    let drag = kv[0] == "wdrag" || kv[0] == "wsdrag"
                    await Self.postInView(
                        v, a, drag ? at.last : nil,
                        clicks: kv[0] == "wdclick" ? 2 : 1,
                        flags: kv[0] == "wsdrag" ? .shift : [])
                case "bypass": m.setGradeBypass(arg != "off")
                case "reset": m.resetColorGrade(GradeRange(rawValue: arg))
                // "6:/tmp/s.txt": the system's sampler on this
                // process for 6 s, its call trees into that file --
                // started, not waited for (the steps after it run in
                // it).
                case "profile":
                    let pp = arg.split(separator: ":", maxSplits: 1)
                    guard pp.count == 2 else { break }
                    let pr = Process()
                    pr.executableURL = URL(fileURLWithPath: "/usr/bin/sample")
                    pr.arguments = [
                        String(ProcessInfo.processInfo.processIdentifier),
                        String(pp[0]), "1", "-file", String(pp[1])]
                    try? pr.run()
                    try? await Task.sleep(for: .milliseconds(400))
                // Another asset active (as Assets' Set Active), let
                // settle: a picture, a clip.
                case "active":
                    if let a = m.asset(id: arg) { m.setActive(a) }
                    try? await Task.sleep(for: .milliseconds(2500))
                // A tint's strength dragged as a hand drags a wheel:
                // "shadows=0>1@60" -- 60 values 16 ms apart, its hue
                // kept (220 while untinted) -- then rest; how the
                // stage kept up (Self.sweep).
                case "sweep":
                    let sv = arg.split(separator: "=")
                    let parts = (sv.count == 2 ? sv[1] : "")
                        .split(separator: "@")
                    let ends = (parts.first ?? "").split(separator: ">")
                        .compactMap { Double($0) }
                    let n = parts.count > 1 ? Int(parts[1]) ?? 60 : 60
                    guard sv.count == 2, ends.count == 2, n > 1,
                          let r = GradeRange(rawValue: String(sv[0]))
                    else { break }
                    let t = m.adjustments.grade[r]
                    let hue = t.saturation > 0 ? t.hue : 220
                    let line = await Self.sweep(m, n) { i in
                        m.setGradeTint(r, GradeTint(
                            hue: hue, saturation: ends[0]
                                + (ends[1] - ends[0]) * Double(i)
                                / Double(n - 1)))
                    }
                    print("snapshot: grade-sweep \(line)")
                // A key of the look here (a clip), as the key bar's.
                case "key": m.toggleKey(.adjust)
                case "frame":
                    m.seekVideo(to: Int(arg) ?? 0)
                    try? await Task.sleep(for: .milliseconds(600))
                case "params":
                    // What this works out against the core's step.
                    let chain = m.core?.adjustmentChain(m.adjustments)
                        ?? []
                    let st = chain.first {
                        $0.filter == ColorGradeKernel.filter }
                    let k = m.adjustments.grade.tones
                    let theirs = st?.params["inputTones"] ?? []
                    var worst = theirs.count == 4 ? 0.0 : Double.infinity
                    for (a, b) in zip([k.s, k.sReach, k.u, k.uReach],
                                      theirs) {
                        worst = max(worst, abs(a - b))
                    }
                    print("snapshot: grade-params step=\(st != nil) worst=\(String(format: "%.2e", worst)) tones=\(theirs.map { String(format: "%.4f", $0) }.joined(separator: ","))")
                case "pixel":
                    // The still drawn as the stage draws it (its
                    // Bypass held or not), read at that pixel of it.
                    let xy = arg.split(separator: ",")
                        .compactMap { Double($0) }
                    let img = await m.drawnStill(
                        m.shownAdjustments(m.adjustments))
                    let c = xy.count == 2 ? img.flatMap {
                        CompareCanvas.pixel($0, at: CGPoint(
                            x: xy[0], y: xy[1])) } : nil
                    print("snapshot: grade-pixel \(arg) composed=\(m.stageComposed) rgb=\(c.map { String(format: "%.0f,%.0f,%.0f", $0.r * 255, $0.g * 255, $0.b * 255) } ?? "-")")
                default: break
                }
                try? await Task.sleep(for: .milliseconds(500))
                print("snapshot: grade \(step) grade=\(Self.gradeSummary(m.adjustments.grade)) tone=\(m.adjustments.toneIsIdentity ? "-" : "set") mix=\(m.adjustments.mix.isEmpty ? "-" : "set") bypass=\(m.gradeBypassed) canBypass=\(m.canBypassGrade) keys=\(m.keyedStage ? "\(m.clipAdjustKeys.keys.count)" : "-") panel=\(m.openPanel.map { "\($0)" } ?? "-") banner=\(m.banner ?? "-") wheels=\(Self.wheelsSummary())")
            }
        }
        // The AUDIO panel (AudioPanel.swift), opened: "set:volume=0.5,
        // pitch=2,eq5=6" the selected layer's sound at the frame shown
        // (the model's setters); on the FADERS, posted through the
        // window as a hand's would be -- "fdrag:eq5:0.5,0.5>0.5,0.2"
        // a drag at fractions of the fader's view from its top left
        // ("gain", "pitch", "eq0" ... "eq9"), "fodrag:" one with ⌥
        // held, "fclick:" a click, "fdclick:" a double-click; "key" a
        // key of the sound here, "frame:<n>" the player there, "flat",
        // "reset", "follow:on|off" (the Trim panel's), "panel:trim"
        // (any card by name) open, "draw:<file.png>" the window drawn,
        // "persist" the values written and the plan made again
        // (waited for) --
        // each printing `snapshot: audio <step> here=v1.00,p+0,eq:0,..
        // keys=0:v1.00/p+0/eq-,40:... follow= frozen= tab= panel=
        // mix=<the plan's mixer file|-> audio=<its spans> faders=
        // gain@x,y,wxh,...` (points from the window's top left).
        if let spec = env["VALTZ_SNAPSHOT_AUDIO"] {
            withAnimation(AppModel.motion) { m.openPanel = .audio }
            try? await Task.sleep(for: .milliseconds(500))
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                switch kv[0] {
                case "set":
                    for part in arg.split(separator: ",") {
                        let p = part.split(separator: "=")
                            .map(String.init)
                        guard p.count == 2, let v = Double(p[1]) else {
                            continue
                        }
                        if p[0] == "volume" {
                            m.setLayerVolume(v)
                        } else if p[0] == "pitch" {
                            m.setLayerPitch(v)
                        } else if p[0].hasPrefix("eq"),
                                  let i = Int(p[0].dropFirst(2)) {
                            m.setLayerEq(i, v)
                        } else if let r = Self.reverbParam(p[0]) {
                            m.setLayerReverb(r, v)
                        } else if let q = Self.spaceParam(p[0]) {
                            m.setLayerSpace(q, v)
                        }
                    }
                // A reverb's or a space's number: its jog wheel turned
                // so many points ("decay:40", "pan:-30"), or its field
                // typed ("predelay:35 ms", "pan:L 40").
                case "rjog", "rtype":
                    let pp = arg.split(separator: ":", maxSplits: 1)
                        .map(String.init)
                    guard pp.count == 2 else { break }
                    var took = false
                    if let r = Self.reverbParam(pp[0]) {
                        took = Self.turn(m, r, kv[0], pp[1])
                    } else if let q = Self.spaceParam(pp[0]) {
                        took = Self.turn(m, q, kv[0], pp[1])
                    }
                    if !took { print("snapshot: audio \(arg) not taken") }
                case "dry": m.dryLayerReverb()
                case "centre": m.centreLayerSound()
                case "fdrag", "fodrag", "fclick", "fdclick":
                    // "eq5:0.5,0.5>0.5,0.2": the fader, then where.
                    let pp = arg.split(separator: ":", maxSplits: 1)
                    guard pp.count == 2,
                          let v = FaderNSView.view(String(pp[0])) else {
                        print("snapshot: fader \(arg) not shown")
                        break
                    }
                    let at = pp[1].split(separator: ">").map {
                        $0.split(separator: ",").compactMap { Double($0) }
                    }.filter { $0.count == 2 }
                        .map { CGPoint(x: $0[0], y: $0[1]) }
                    guard let a = at.first else { break }
                    let drag = kv[0] == "fdrag" || kv[0] == "fodrag"
                    await Self.postInView(
                        v, a, drag ? at.last : nil,
                        clicks: kv[0] == "fdclick" ? 2 : 1,
                        flags: kv[0] == "fodrag" ? .option : [])
                case "key": m.toggleKey(.sound)
                case "frame":
                    m.seekVideo(to: Int(arg) ?? 0)
                    try? await Task.sleep(for: .milliseconds(600))
                case "flat": m.flattenLayerEq()
                case "reset": m.resetLayerSound()
                case "active":
                    if let a = m.asset(id: arg) { m.setActive(a) }
                    try? await Task.sleep(for: .milliseconds(2500))
                // A fader dragged as a hand drags it: "gain=0>-12@30"
                // (dB), "pitch=0>4@30", "eq5=0>6@30" -- n values 16 ms
                // apart -- then rest; how the player kept up.
                case "sweep":
                    let sv = arg.split(separator: "=")
                    let parts = (sv.count == 2 ? sv[1] : "")
                        .split(separator: "@")
                    let ends = (parts.first ?? "").split(separator: ">")
                        .compactMap { Double($0) }
                    let n = parts.count > 1 ? Int(parts[1]) ?? 30 : 30
                    guard sv.count == 2, ends.count == 2, n > 1 else {
                        break
                    }
                    let what = String(sv[0])
                    let line = await Self.sweep(m, n) { i in
                        let v = ends[0] + (ends[1] - ends[0]) * Double(i)
                            / Double(n - 1)
                        if what == "gain" {
                            m.setLayerVolume(AudioPanel.gain(atPosition: v))
                        } else if what == "pitch" {
                            m.setLayerPitch(v)
                        } else if what.hasPrefix("eq"),
                                  let b = Int(what.dropFirst(2)) {
                            m.setLayerEq(b, v)
                        } else if let r = Self.reverbParam(what) {
                            m.setLayerReverb(r, v)
                        } else if let q = Self.spaceParam(what) {
                            m.setLayerSpace(q, v)
                        }
                    }
                    print("snapshot: audio-sweep \(what) \(line)")
                case "follow": m.pitchFollowsSpeed = arg != "off"
                // Another card open ("trim", "adjust" ...), and the
                // window drawn.
                case "panel":
                    let named = ComposerPanel.allCases.first {
                        "\($0)" == arg }
                    withAnimation(AppModel.motion) {
                        m.openPanel = named ?? .audio
                    }
                    try? await Task.sleep(for: .milliseconds(600))
                case "draw": Self.drawWindow(to: arg)
                case "persist":
                    let began = Date()
                    m.persistTrim()
                    // The plan made again -- its mix rendered.
                    var waited = 0
                    repeat {
                        try? await Task.sleep(for: .milliseconds(20))
                        waited += 1
                    } while m.stackPlanning && waited < 1500
                    print("snapshot: audio-persist took=\(Int(Date().timeIntervalSince(began) * 1000))ms")
                    try? await Task.sleep(for: .milliseconds(300))
                default: break
                }
                try? await Task.sleep(for: .milliseconds(500))
                print("snapshot: audio \(step) here=\(Self.soundSummary(m.layerSoundHere)) keys=\(m.layerSound.keys.map { "\($0.frame):\(Self.soundSummary($0.value))" }.joined(separator: ";")) follow=\(m.pitchFollowsSpeed) room=\(Self.roomSummary(m.layerRoom)) field=\(Self.fieldSummary(m.layerField)) alpha=\(String(format: "%.3f", m.adjustments.alpha)) frozen=\(m.layerFrozen) tab=\(m.showsAudio) panel=\(m.openPanel.map { "\($0)" } ?? "-") mix=\(m.stackPlayback?.mix?.path ?? "-") audio=\(m.stackPlayback?.audio.count ?? 0) faders=\(Self.fadersSummary())")
            }
        }
        if let g = env["VALTZ_SNAPSHOT_GUIDES"] {
            m.showsGuides = g != "0"
        }
        // A sound's marks typed as times ("1.25,0:03.5"), as its
        // Trim panel's fields take them.
        if let t = env["VALTZ_SNAPSHOT_TRIM_TIMES"] {
            let parts = t.split(separator: ",").map(String.init)
            if parts.count == 2 {
                m.setMark(in: true, typed: parts[0])
                m.setMark(in: false, typed: parts[1])
            }
        }
        // The selected layer's start on the timeline, a frame.
        if let t = env["VALTZ_SNAPSHOT_TRIM_START"], let f = Int(t) {
            m.trimOffset = f
            m.persistTrim()
            try? await Task.sleep(for: .milliseconds(600))
        }
        // ... or typed as its field takes it ("00:00:01:12", "#36",
        // "1.5").
        if let t = env["VALTZ_SNAPSHOT_TRIM_START_TEXT"] {
            let took = m.setStart(typed: t)
            m.persistTrim()
            FileHandle.standardError.write(Data(
                "snapshot: start typed=\(t) took=\(took) offset=\(m.trimOffset)\n".utf8))
            try? await Task.sleep(for: .milliseconds(600))
        }
        // Its speed and sound, as the Trim panel's rows set them:
        // "2", "50%"; "volume=0.5,pitch=-2,follow=1".
        if let t = env["VALTZ_SNAPSHOT_SPEED"],
           let v = SpeedRow.parse(t) {
            m.setLayerSpeed(v)
            m.persistTrim()
            try? await Task.sleep(for: .milliseconds(600))
        }
        if let spec = env["VALTZ_SNAPSHOT_SOUND"] {
            for part in spec.split(separator: ",") {
                let p = part.split(separator: "=")
                guard p.count == 2, let v = Double(p[1]) else {
                    continue
                }
                switch p[0] {
                case "volume": m.setLayerVolume(v)
                case "pitch": m.setLayerPitch(v)
                case "follow": m.pitchFollowsSpeed = v != 0
                default: break
                }
            }
            m.persistTrim()
            try? await Task.sleep(for: .milliseconds(600))
        }
        if let t = env["VALTZ_SNAPSHOT_TRIM"] {
            let f = t.split(separator: ",").compactMap { Int($0) }
            if f.count == 2 {
                m.seekVideo(to: f[0])
                try? await Task.sleep(for: .milliseconds(600))
                m.videoFrame = f[0]
                m.setMark(in: true)
                // The mark-in moved the clip on the timeline.
                try? await Task.sleep(for: .milliseconds(600))
                let out = m.timelineFrame(ofSource: f[1])
                m.seekVideo(to: out)
                try? await Task.sleep(for: .milliseconds(600))
                m.videoFrame = out
                m.setMark(in: false)
            }
        }
    }
}
