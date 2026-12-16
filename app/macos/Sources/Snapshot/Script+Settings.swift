import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: Settings: its pages, models, folders, navigation, clicks, steps;
// its page scrolled after the delay.

extension AppDelegate {
    @MainActor
    func snapshotSettings(env: [String: String], path: String,
                          delay: Double) async {
        let settings = env["VALTZ_SNAPSHOT_SETTINGS"] != nil
        if settings,
           let app = NSApp.mainMenu?.items.first?.submenu,
           let i = app.items.firstIndex(where: {
               $0.keyEquivalent == "," }) {
            // The app menu's Settings…, as a person would choose it.
            app.performActionForItem(at: i)
        }
        // The download prompt's Open Capabilities: Settings on that
        // page, the family opened ("minimax-h3").
        // The app menu's items, as they stand (Check for Updates…
        // there only with Sparkle built in).
        if settings, let app = NSApp.mainMenu?.items.first?.submenu {
            let items = app.items.filter { !$0.isSeparatorItem }
                .map(\.title).joined(separator: "|")
            FileHandle.standardError.write(Data(
                "snapshot: app-menu \(items)\n".utf8))
        }
        if settings, let fam = env["VALTZ_SNAPSHOT_OPEN_CAPS"],
           let m = model {
            try? await Task.sleep(for: .milliseconds(1200))
            m.openCapabilities(family: fam)
            try? await Task.sleep(for: .milliseconds(800))
        }
        // Capabilities' models (DESIGN §8b), in turn (";" between):
        // "link:<id>=<path>" (the link menu's file or folder chosen),
        // "check:<id>" (Check Files), "speed:<id>" (Test Read Speed, waited
        // for: the line's speed=GB/s@read/total+cachedN:busy=:drives and
        // speedNote=), "unlink:<id>", "ask:<id>:<bits>"
        // (a width of the compress menu: its alert open),
        // "answer:compress|compress-keep|cancel" (its buttons -- keep: the
        // original kept beside the copy), "compress:<id>:<bits>"
        // (unasked), "wait:<s>" (until no compress runs, s at most),
        // "use:<id>:compressed|original" (a copy beside its original:
        // which runs), "keep:<id>:compressed|original" (one kept: its
        // alert open, "answer:delete|cancel"),
        // "sleep:<s>" (held, for a capture by window id);
        // DOWNLOADS: "download:<id>", "pause:<id>" (its pause button),
        // "cancel:<id>" (its cancel button: the alert open),
        // "answer:delete|pause|keep" (that alert's buttons),
        // "discard:<id>" (cancelled unasked); "wait:<s>" waits for
        // them too; "download:<id>@<source>" from that source (the row's
        // menu), "source:<name>" Download From -- each printing
        // `snapshot: models <step> row=state/source/bits/why bytes=
        // check=<notes> compress=<note> job=<phase> stopping= ask=
        // source=<chosen> sources=<the row's: name, or name:path there>
        // fleet=<the members to copy it from: name:cables:Gb/s>`;
        // "download:<id>@fleet:<member>" its Copy from <member>.
        // "move:<id>:fast|slow" the row's drive button (the move a task:
        // "wait:" waits for it), "slow:<id>" Download to Slow Storage --
        // the line's `storage=fast|slow`.
        if settings, let spec = env["VALTZ_SNAPSHOT_MODELS"],
           let m = model {
            try? await Task.sleep(for: .milliseconds(1200))
            var last = ""
            @MainActor
            func member(_ id: String) -> CapabilityTree.Member? {
                m.capabilityTree?.families.flatMap(\.members)
                    .first { $0.model == id }
            }
            @MainActor
            func running() -> JobInfo? {
                m.jobs.values.first {
                    ($0.purpose == "compress" || $0.purpose == "download"
                     || $0.purpose == "relocate")
                        && ($0.state == "queued" || $0.state == "running")
                }
            }
            for step in spec.split(separator: ";").map(String.init) {
                let parts = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let verb = parts.first ?? ""
                let arg = parts.count > 1 ? parts[1] : ""
                let idBits = arg.split(separator: ":").map(String.init)
                switch verb {
                case "link":
                    let lp = arg.split(separator: "=", maxSplits: 1)
                        .map(String.init)
                    if lp.count == 2 {
                        last = lp[0]
                        m.linkModel(lp[0], to: URL(fileURLWithPath: lp[1]))
                    }
                case "check":
                    last = arg
                    m.checkModel(arg)
                case "speed":
                    // Test Read Speed, waited for (a minute at most).
                    last = arg
                    m.testReadSpeed(arg)
                    for _ in 0..<600 where m.readSpeedTesting != nil {
                        try? await Task.sleep(for: .milliseconds(100))
                    }
                case "unlink":
                    last = arg
                    m.unlinkModel(arg)
                case "ask":
                    if idBits.count == 2, let mm = member(idBits[0]) {
                        last = idBits[0]
                        m.compressAsk = (mm, Int(idBits[1]) ?? 8)
                    }
                case "answer":
                    if arg.hasPrefix("compress"), let ask = m.compressAsk {
                        last = ask.member.model
                        m.compress(model: ask.member.model,
                                   bits: ask.bits,
                                   keepOriginal: arg == "compress-keep")
                    }
                    m.compressAsk = nil
                    if let ask = m.compressKeepAsk {
                        last = ask.member.model
                        if arg == "delete" {
                            m.keepCompressed(model: ask.member.model,
                                             ask.compressed)
                        }
                        m.compressKeepAsk = nil
                    }
                    // The cancel alert's: as its buttons do.
                    if let ask = m.downloadCancelAsk {
                        last = ask.model
                        if arg == "delete" {
                            m.cancelDownload(model: ask.model)
                        } else if arg == "pause" {
                            m.pauseDownload(model: ask.model)
                        }
                    }
                    m.downloadCancelAsk = nil
                case "download":
                    // `<id>@<source>`: from that source, as the row's
                    // menu picks it; else the one chosen, as a click.
                    let at = arg.split(separator: "@", maxSplits: 1)
                        .map(String.init)
                    last = at[0]
                    if let mm = member(at[0]) {
                        m.startDownload(mm, from: at.count == 2
                            ? at[1]
                            : (m.capabilityTree?.downloadSource
                               ?? "huggingface"))
                    } else {
                        m.download(model: at[0])
                    }
                case "slow":
                    // `<id>`: the menu's Download to Slow Storage.
                    last = arg
                    if let mm = member(arg) {
                        m.startDownload(mm, from: m.capabilityTree?
                            .downloadSource ?? "huggingface",
                            storage: "slow")
                    }
                case "move":
                    // `<id>:fast|slow`: the row's drive button.
                    last = idBits[0]
                    if idBits.count == 2, let mm = member(idBits[0]) {
                        m.moveModel(mm, to: idBits[1])
                    }
                case "source":
                    // Download From, as its pop-up sets it.
                    m.setDownloadSource(arg)
                case "pause":
                    last = arg
                    m.pauseDownload(model: arg)
                case "cancel":
                    last = arg
                    m.downloadCancelAsk = member(arg)
                case "discard":
                    last = arg
                    m.cancelDownload(model: arg)
                case "compress":
                    if idBits.count == 2 {
                        last = idBits[0]
                        m.compress(model: idBits[0],
                                   bits: Int(idBits[1]) ?? 8)
                    }
                case "use":
                    if idBits.count == 2 {
                        last = idBits[0]
                        m.useCompressed(model: idBits[0],
                                        idBits[1] == "compressed")
                    }
                case "keep":
                    if idBits.count == 2, let mm = member(idBits[0]) {
                        last = idBits[0]
                        m.compressKeepAsk = (mm,
                                             idBits[1] == "compressed")
                    }
                case "sleep":
                    try? await Task.sleep(
                        for: .seconds(Double(arg) ?? 1))
                case "wait":
                    let until = Date().addingTimeInterval(
                        Double(arg) ?? 60)
                    try? await Task.sleep(for: .milliseconds(500))
                    while running() != nil, Date() < until {
                        try? await Task.sleep(for: .milliseconds(500))
                    }
                default:
                    break
                }
                try? await Task.sleep(for: .milliseconds(700))
                let r = member(last)
                // A copy's width; beside its original, which runs
                // ("8:copy+orig", "8:orig+copy").
                let row = r.map { mm -> String in
                    let c: String = mm.compressed.map {
                        !$0.besideOriginal ? String($0.bits)
                            : "\($0.bits):"
                              + ($0.copyInUse ? "copy+orig" : "orig+copy")
                    } ?? "-"
                    return "\(mm.state)/\(mm.source)/\(c)/"
                        + "\(mm.compress?.why ?? "none")"
                } ?? "-"
                let check = m.modelChecks[last]?.notes
                    .map { "\($0.level):\($0.text)" }
                    .joined(separator: " | ") ?? "-"
                let note = m.compressNotes[last]
                    .map { "\($0.level):\($0.text)" } ?? "-"
                var job = "-"
                if let j = running() {
                    let what: String = j.phase?.caption(kind: .image)
                        ?? j.state
                    let count: String = j.phase
                        .map { " \($0.done)/\($0.total)" } ?? ""
                    job = what + count
                }
                var stopping = "-"
                if let s = m.downloadStopping[last] {
                    stopping = s ? "cancel" : "pause"
                }
                let bytes: String = r.map { String($0.bytes) } ?? "-"
                let ask = m.compressAsk != nil
                let cancelAsk = m.downloadCancelAsk != nil
                var line = "snapshot: models \(step) row=\(row) "
                line += "path=\(r?.path ?? "-") "
                line += "storage=\(r?.storage ?? "-") "
                line += "keepAsk=\(m.compressKeepAsk != nil) "
                line += "bytes=\(bytes) ask=\(ask) "
                line += "cancelAsk=\(cancelAsk) check=\(check) "
                line += "compress=\(note) job=\(job) "
                line += "stopping=\(stopping) "
                // Its last read-speed test: GB/s, bytes read of all, in
                // memory (not read), work beside it, each drive.
                if let s = r?.readSpeed {
                    let drives = s.places.map {
                        "\($0.volume.name):\($0.volume.isInternal ? "int" : "ext")"
                            + ":\($0.volume.link):\(String(format: "%.2f", $0.gbps))"
                    }.joined(separator: ",")
                    line += "speed=\(String(format: "%.2f", s.gbps))@"
                        + "\(s.read)/\(s.total)+cached\(s.cached)"
                        + ":busy=\(s.busy):\(drives) "
                } else {
                    line += "speed=- "
                }
                line += "speedNote=\(m.readSpeedNotes[last].map { "\($0.level):\($0.text)" } ?? "-") "
                // Download From, and where the row says it comes from.
                let from = (r?.sources ?? []).map { s in
                    s.path == r?.hfPath ? s.name : "\(s.name):\(s.path)"
                }
                line += "source=\(m.capabilityTree?.downloadSource ?? "-") "
                line += "sources=\(from.isEmpty ? "-" : from.joined(separator: ",")) "
                // The members it can be copied from (DESIGN §11d):
                // name:cables:Gb/s[:<bits>bit], `-` none.
                let copies = (r?.fleet ?? []).map {
                    "\($0.name):\($0.cables):\($0.gbps)"
                        + ($0.bits.map { ":\($0)bit" } ?? "")
                }
                line += "fleet=\(copies.isEmpty ? "-" : copies.joined(separator: ","))\n"
                FileHandle.standardError.write(Data(line.utf8))
            }
        }
        // A gated model's Download (Capabilities): its sheet opened,
        // a token typed if given (never downloaded here), the sheet
        // drawn to <snapshot>-gated.png.
        if settings, let id = env["VALTZ_SNAPSHOT_GATED"], let m = model {
            try? await Task.sleep(for: .milliseconds(1200))
            let member = m.capabilityTree?.families
                .flatMap(\.members).first { $0.model == id }
            m.snapshotGatedToken = env["VALTZ_SNAPSHOT_GATED_TOKEN"]
            m.gatedDownload = member
            try? await Task.sleep(for: .milliseconds(1200))
            let sheet = NSApp.windows.first { $0.isSheet && $0.isVisible }
            if let w = sheet, let v = w.contentView?.superview,
               let rep = v.bitmapImageRepForCachingDisplay(in: v.bounds),
               let snap = env["VALTZ_SNAPSHOT"] {
                v.cacheDisplay(in: v.bounds, to: rep)
                let out = (snap as NSString).deletingPathExtension
                    + "-gated.png"
                try? rep.representation(using: .png, properties: [:])?
                    .write(to: URL(fileURLWithPath: out))
            }
            FileHandle.standardError.write(Data(
                ("snapshot: gated model=\(id) found=\(member != nil) "
                 + "gated=\(member?.isGated ?? false) "
                 + "sheet=\(sheet.map { "\(Int($0.frame.width))x\(Int($0.frame.height))" } ?? "-")\n").utf8))
            // Closed again, as Cancel does: an open sheet holds the
            // quit.
            m.gatedDownload = nil
            try? await Task.sleep(for: .milliseconds(600))
        }
        // Settings › General › Storage's folders (";" between):
        // "<projects|models|cache>:<path>[:move|keep|drop]" a folder
        // chosen, its alerts answered so (`asked=` the questions it would
        // ask: external, how), "default:<what>[:<how>]" Use the Default
        // Folder, "stop:<what>" a move's Stop, "wait:<s>" -- each printing
        // `snapshot: locations <step> asked= error= projects= models=
        // kept= cache= moving=<what>:<phase>:<done>/<total>`. Run with
        // HOME at a scratch folder: the folders chosen are kept.
        if let m = model, let spec = env["VALTZ_SNAPSHOT_LOCATIONS"] {
            try? await Task.sleep(for: .milliseconds(800))
            for step in spec.split(separator: ";").map(String.init) {
                let parts = step.split(separator: ":",
                                       maxSplits: 2).map(String.init)
                var asked: [String] = []
                switch parts.first ?? "" {
                case "wait":
                    let s = Double(parts.count > 1 ? parts[1] : "1") ?? 1
                    try? await Task.sleep(for: .seconds(s))
                case "stop" where parts.count > 1:
                    m.stopRelocation(parts[1])
                case "default" where parts.count > 1:
                    if let d = m.place(parts[1])?.defaultPath {
                        let url = URL(fileURLWithPath: d)
                        asked = m.locationQuestions(parts[1], url)
                        m.applyLocation(parts[1], url,
                                        how: parts.count > 2 ? parts[2]
                                                             : "move")
                    }
                case let what where parts.count > 1:
                    // "<what>:<path>:<how>", the path may hold no colon.
                    let rest = parts.count > 2
                        ? parts[1] + ":" + parts[2] : parts[1]
                    var path = rest, how = "move"
                    if let c = rest.lastIndex(of: ":"),
                       ["move", "keep", "drop"].contains(
                           String(rest[rest.index(after: c)...])) {
                        path = String(rest[..<c])
                        how = String(rest[rest.index(after: c)...])
                    }
                    let url = URL(fileURLWithPath: path)
                    asked = m.locationQuestions(what, url)
                    m.applyLocation(what, url, how: how)
                default:
                    break
                }
                try? await Task.sleep(for: .milliseconds(400))
                let l = m.locations
                let moving = l?.moving.map { mv in
                    let ph = m.jobs[mv.job]?.phase
                    return "\(mv.what):\(ph?.phase ?? "-"):"
                        + "\(ph?.done ?? 0)/\(ph?.total ?? 0)"
                } ?? "-"
                FileHandle.standardError.write(Data(
                    "snapshot: locations \(step) asked=\(asked.isEmpty ? "-" : asked.joined(separator: "+")) error=\(m.locationError ?? "-") projects=\(l?.projects.path ?? "-") models=\(l?.models.path ?? "-") kept=\((l?.models.kept ?? []).map(\.path).joined(separator: ",")) cache=\(l?.cache.path ?? "-")@\(l?.cache.inUse ?? "-") moving=\(moving)\n".utf8))
                m.locationError = nil
            }
        }
        // Settings' navigation (";" between): "go:<place>" (fleet,
        // fleet-offload, fleet-sharing, ...), "back", "forward",
        // "key:back" / "key:forward" (⌘[ / ⌘] posted to its window),
        // "search:<text>", "clear", "pick:<n>" (the n-th row the
        // sidebar lists, as its click does), "offload:<task|model>=
        // <policy|default>", "share:<task|model>=on|off", "wired:<GB>|
        // auto" (General › Memory's wired limit), "agent-model:<id>|same"
        // "agent-memory:<GB>|none" and "agent-cache:<GB>|auto"
        // (Agentic Helper › Agent's Model, Memory and Expert Cache),
        // "draw:<file.png>" the window drawn -- each
        // printing `snapshot: settings-nav <step> at=
        // history= back= forward= search= rows= title= policies=
        // wired=chosen/inForce/used` (GB, `+pending` a lower one waiting)
        // `agent=model>using@GB` and `cache=asked:here/auto,context=here/
        // fits/model` (the plan's GB and tokens, where its experts
        // stream).
        if settings, let spec = env["VALTZ_SNAPSHOT_SETTINGS_NAV"],
           let m = model {
            try? await Task.sleep(for: .milliseconds(1500))
            let win = NSApp.windows.first(where: {
                $0.isVisible && $0.identifier?.rawValue
                    .contains("Settings") == true
            })
            @MainActor func rows() -> [SettingsResult] {
                m.settingsSearch.isEmpty
                    ? SettingsPage.listed.map { SettingsResult(.page($0)) }
                    : SettingsPlace.results(m.settingsSearch, m)
            }
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                switch kv[0] {
                case "go":
                    if let p = SettingsPlace(raw: arg) {
                        m.settingsHistory.go(p)
                    }
                case "back": m.settingsHistory.back()
                case "forward": m.settingsHistory.forward()
                // The buttons' keys shown (⌘? held) over Settings too:
                // "snapshot: settings-hints windows= hints=".
                case "hints":
                    ShortcutHints.shared.show()
                    try? await Task.sleep(for: .milliseconds(300))
                    FileHandle.standardError.write(Data(
                        "snapshot: settings-hints settings=\(win?.windowNumber ?? 0) hints=\(ShortcutHints.shared.summary.replacingOccurrences(of: " ", with: "|"))\n".utf8))
                    try? await Task.sleep(for: .seconds(Double(arg) ?? 1))
                    ShortcutHints.shared.hide()
                case "key":
                    let fwd = arg == "forward"
                    if let w = win, let ev = NSEvent.keyEvent(
                        with: .keyDown, location: .zero,
                        modifierFlags: .command, timestamp: 0,
                        windowNumber: w.windowNumber, context: nil,
                        characters: fwd ? "]" : "[",
                        charactersIgnoringModifiers: fwd ? "]" : "[",
                        isARepeat: false, keyCode: fwd ? 30 : 33) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                case "search": m.settingsSearch = arg
                case "clear": m.settingsSearch = ""
                // Escape posted to Settings (it closes it); the window
                // left elsewhere ("move:x,y", the screen's points); the
                // app menu's Settings… again (centred on the editor).
                case "esc":
                    if let w = NSApp.windows.first(where: {
                           $0.identifier?.rawValue.contains("Settings")
                               == true }),
                       let ev = NSEvent.keyEvent(
                        with: .keyDown, location: .zero, modifierFlags: [],
                        timestamp: 0, windowNumber: w.windowNumber,
                        context: nil, characters: "\u{1b}",
                        charactersIgnoringModifiers: "\u{1b}",
                        isARepeat: false, keyCode: 53) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                case "move":
                    let xy = arg.split(separator: ",").compactMap {
                        Double($0)
                    }
                    if xy.count == 2, let w = NSApp.windows.first(where: {
                        $0.isVisible && $0.identifier?.rawValue
                            .contains("Settings") == true }) {
                        w.setFrameOrigin(NSPoint(x: xy[0], y: xy[1]))
                    }
                case "reopen":
                    if let app = NSApp.mainMenu?.items.first?.submenu,
                       let i = app.items.firstIndex(where: {
                           $0.keyEquivalent == "," }) {
                        app.performActionForItem(at: i)
                    }
                // A listed row clicked: its place -- a setting found on
                // it scrolled to and pulsing.
                // "draw:<file.png>": Settings' window drawn as it is now
                // (AppKit's: its sidebar's vibrancy drawn empty).
                case "draw":
                    if let v = win?.contentView?.superview
                        ?? win?.contentView,
                       let rep = v.bitmapImageRepForCachingDisplay(
                           in: v.bounds) {
                        v.cacheDisplay(in: v.bounds, to: rep)
                        try? rep.representation(using: .png, properties: [:])?
                            .write(to: URL(fileURLWithPath: arg))
                    }
                case "pick":
                    let r = rows()
                    if let i = Int(arg), r.indices.contains(i) {
                        m.settingsHistory.go(r[i].place)
                        m.settingsReveal = r[i].setting.map {
                            SettingsReveal(name: $0, serial:
                                (m.settingsReveal?.serial ?? 0) + 1)
                        }
                    }
                case "wired":
                    let gb = Double(arg) ?? 0
                    m.setWiredLimit(arg == "auto" ? 0
                                    : Int64(gb * Double(1 << 30)))
                // The Agent's Model and Memory (Agentic Helper › Agent).
                case "agent-model":
                    m.setAgentSettings(["model": arg == "same" ? "" : arg])
                case "agent-memory":
                    m.setAgentSettings(["memory_gb":
                                        arg == "none" ? 0 : Int(arg) ?? 0])
                case "agent-cache":
                    m.setAgentSettings(["expert_cache_gb":
                                        arg == "auto" ? 0 : Int(arg) ?? 0])
                // Its Int8 Prefill: auto | on | off.
                case "agent-i8":
                    m.setAgentSettings(["i8_prefill": arg])
                // Its N-gram Table in Memory: on | off.
                case "agent-ngram":
                    m.setAgentSettings(["ngram_resident": arg == "on"])
                case "offload", "share":
                    let kv2 = arg.split(separator: "=").map(String.init)
                    guard kv2.count == 2 else { break }
                    let task = FleetTaskLabel.all.contains {
                        $0.op == kv2[0]
                    }
                    if kv[0] == "offload" {
                        let v = kv2[1] == "default" ? "" : kv2[1]
                        if task {
                            m.setFleetOffload(task: kv2[0], v)
                        } else {
                            m.setFleetOffload(model: kv2[0], v)
                        }
                    } else if task {
                        m.setFleetShared(task: kv2[0], kv2[1] == "on")
                    } else {
                        m.setFleetShared(model: kv2[0], kv2[1] == "on")
                    }
                default: break
                }
                try? await Task.sleep(for: .milliseconds(700))
                let h = m.settingsHistory
                let hist = h.places.enumerated().map {
                    $0.offset == h.at ? "*" + $0.element.raw
                                      : $0.element.raw
                }.joined(separator: ",")
                let p = m.fleet?.policies ?? FleetPolicies()
                var pairs: [String] = []
                for (k, v) in p.tasks.sorted(by: { $0.key < $1.key }) {
                    pairs.append("\(k)=\(v)")
                }
                for (k, v) in p.models.sorted(by: { $0.key < $1.key }) {
                    pairs.append("\(k)=\(v)")
                }
                let pol = pairs.isEmpty ? "-"
                    : pairs.joined(separator: ",")
                let heldList: [String] = p.withheldTasks.sorted()
                    + p.withheldModels.sorted()
                let held = heldList.isEmpty ? "-"
                    : heldList.joined(separator: ",")
                let listed = rows().map(\.raw).joined(separator: ",")
                let title = win?.title ?? "-"
                var line = "snapshot: settings-nav \(step)"
                line += " at=\(h.current.raw) history=\(hist)"
                line += " back=\(h.canGoBack) forward=\(h.canGoForward)"
                line += " search=\(m.settingsSearch) rows=\(listed)"
                // The page's settings the search lights, and the one
                // picked from its results.
                let lit = SettingsMarksShown.shared.lit(m.settingsSearch)
                line += " lit=\(lit.isEmpty ? "-" : lit.joined(separator: "|"))"
                line += " picked=\(m.settingsReveal?.name ?? "-")"
                // Where the page's scroll views stand (y of the visible
                // top, of the whole height): a pick's scroll.
                if let content = win?.contentView {
                    var ys: [String] = []
                    func walk(_ v: NSView) {
                        if let sv = v as? NSScrollView,
                           let doc = sv.documentView,
                           doc.frame.height > sv.contentSize.height + 1 {
                            ys.append("\(Int(sv.documentVisibleRect.minY))/\(Int(doc.frame.height))")
                        }
                        v.subviews.forEach(walk)
                    }
                    walk(content)
                    line += " scroll=\(ys.isEmpty ? "-" : ys.joined(separator: ","))"
                }
                line += " title=\(title) policies=\(pol) withheld=\(held)"
                m.refreshWiredLimit()
                if let w = m.wiredLimit {
                    func g(_ b: Int64) -> String {
                        String(format: "%.1f", Double(b) / Double(1 << 30))
                    }
                    line += " wired=\(g(w.chosen))/\(g(w.inForce))/\(g(w.used))"
                    line += w.pending ? "+pending" : ""
                }
                if let a = m.agentSettings {
                    let chosen = (a.model ?? "").isEmpty ? "same" : a.model!
                    line += " agent=\(chosen)>\(a.using ?? "-")"
                    line += "@\(a.memoryGb ?? 0)"
                    if let p = a.plan, p.streams {
                        line += " cache=\(a.expertCacheGb ?? 0):"
                        line += String(format: "%.1f/%.1f", p.cacheGb ?? 0,
                                       p.cacheAutoGb ?? 0)
                        line += ",context=\(p.context.here)/"
                        line += "\(p.context.fits ?? 0)/\(p.context.model)"
                    }
                    // Its Int8 Prefill: chosen:the model's own:cores.
                    line += " i8=\(a.i8Prefill ?? "auto"):"
                    line += (a.i8PrefillModel == true ? "on" : "off")
                    line += a.matrixCores == false ? ":nocores" : ""
                    // Its N-gram Table: asked:where it is (off | held |
                    // disk[/why]) of its GB, what the model then holds.
                    if let p = a.plan, let t = p.ngramGb, t > 0 {
                        line += " ngram=\(a.ngramResident == true ? "on" : "off")"
                        line += ":\(p.ngram ?? "-")"
                        line += p.ngramWhy.map { "/\($0)" } ?? ""
                        line += String(format: ":%.1f,holds=%.1f", t,
                                       p.holdsGb ?? 0)
                    }
                }
                // Where it is: open, its frame and the editor's (the
                // screen's points), and whether it is centred on it.
                let sw = NSApp.windows.first(where: {
                    $0.identifier?.rawValue.contains("Settings") == true
                })
                func box(_ r: CGRect?) -> String {
                    guard let r else { return "-" }
                    return "\(Int(r.minX)),\(Int(r.minY)),\(Int(r.width))x\(Int(r.height))"
                }
                let ef = m.editorWindow?.frame
                let open = sw?.isVisible == true
                let centred = open && ef.map { e in
                    let f = sw!.frame
                    return abs(f.midX - e.midX) < 2 && abs(f.midY - e.midY) < 2
                } == true
                line += " open=\(open) frame=\(box(open ? sw?.frame : nil))"
                line += " editor=\(box(ef)) centred=\(centred)"
                FileHandle.standardError.write(Data((line + "\n").utf8))
            }
        }
        // Clicks posted to the Settings window ("x,y" points from its
        // top left; ";" between) once it is open.
        if settings, let spec = env["VALTZ_SNAPSHOT_SETTINGS_CLICKS"] {
            try? await Task.sleep(for: .milliseconds(1500))
            let win = NSApp.windows.first(where: {
                $0.isVisible && $0.identifier?.rawValue
                    .contains("Settings") == true
            }) ?? NSApp.keyWindow
            for c in spec.split(separator: ";") {
                let xy = c.split(separator: ",").compactMap {
                    Double($0)
                }
                guard xy.count == 2, let win else { continue }
                Self.postClick(x: xy[0], y: xy[1], in: win)
                try? await Task.sleep(for: .milliseconds(800))
                FileHandle.standardError.write(Data(
                    "snapshot: settings-click \(Int(xy[0])),\(Int(xy[1]))\n".utf8))
            }
        }
        // Settings STEPS, in turn ("scroll:bottom|<points>;click:x,y;
        // wait:<s>"): each printing `snapshot: settings-step <step>
        // scroll=<y> of <room> doc=<height>` -- where the page lies after
        // it (a family opened near the end of Capabilities jumped).
        if settings, let spec = env["VALTZ_SNAPSHOT_SETTINGS_STEPS"] {
            try? await Task.sleep(for: .milliseconds(1500))
            let win = NSApp.windows.first(where: {
                $0.isVisible && $0.identifier?.rawValue
                    .contains("Settings") == true
            }) ?? NSApp.keyWindow
            func scrolls(_ v: NSView) -> [NSScrollView] {
                (v as? NSScrollView).map { [$0] } ?? []
                    + v.subviews.flatMap(scrolls)
            }
            func page() -> NSScrollView? {
                scrolls(win?.contentView ?? NSView()).max(by: {
                    ($0.documentView?.frame.height ?? 0)
                        < ($1.documentView?.frame.height ?? 0)
                })
            }
            func at() -> String {
                guard let sv = page(), let doc = sv.documentView else {
                    return "-"
                }
                let room = max(0, doc.frame.height
                               - sv.contentView.bounds.height)
                let y = doc.isFlipped ? sv.contentView.bounds.minY
                    : room - sv.contentView.bounds.minY
                return "\(Int(y)) of \(Int(room)) doc=\(Int(doc.frame.height))"
            }
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                switch kv[0] {
                case "scroll":
                    if let sv = page(), let doc = sv.documentView {
                        let room = max(0, doc.frame.height
                                       - sv.contentView.bounds.height)
                        let y = arg == "bottom" ? room
                            : min(room, Double(arg) ?? 0)
                        sv.contentView.scroll(to: NSPoint(
                            x: 0, y: doc.isFlipped ? y : room - y))
                        sv.reflectScrolledClipView(sv.contentView)
                    }
                case "click":
                    let xy = arg.split(separator: ",").compactMap {
                        Double($0)
                    }
                    if xy.count == 2, let win {
                        Self.postClick(x: xy[0], y: xy[1], in: win)
                    }
                case "wait":
                    try? await Task.sleep(for: .seconds(Double(arg) ?? 1))
                default: break
                }
                try? await Task.sleep(for: .milliseconds(1000))
                FileHandle.standardError.write(Data(
                    "snapshot: settings-step \(step) scroll=\(at())\n".utf8))
            }
        }
    }

    @MainActor
    func snapshotSettingsScroll(env: [String: String], path: String,
                                delay: Double) async {
        let settings = env["VALTZ_SNAPSHOT_SETTINGS"] != nil
        // The Settings page scrolled down before it is drawn
        // ("<points>", or "bottom"): what lies below its first screen.
        if settings, let spec = env["VALTZ_SNAPSHOT_SETTINGS_SCROLL"],
           let win = NSApp.windows.first(where: {
               $0.isVisible && $0.identifier?.rawValue
                   .contains("Settings") == true
           }) ?? NSApp.keyWindow {
            func scrolls(_ v: NSView) -> [NSScrollView] {
                (v as? NSScrollView).map { [$0] } ?? []
                    + v.subviews.flatMap(scrolls)
            }
            if let sv = scrolls(win.contentView ?? NSView())
                .max(by: {
                    ($0.documentView?.frame.height ?? 0)
                        < ($1.documentView?.frame.height ?? 0)
                }), let doc = sv.documentView {
                let room = max(0, doc.frame.height
                               - sv.contentView.bounds.height)
                let y = spec == "bottom" ? room
                    : min(room, Double(spec) ?? 0)
                sv.contentView.scroll(to: NSPoint(
                    x: 0, y: doc.isFlipped ? y : room - y))
                sv.reflectScrolledClipView(sv.contentView)
                FileHandle.standardError.write(Data(
                    "snapshot: settings-scroll \(Int(y)) of \(Int(room))\n".utf8))
            }
            try? await Task.sleep(for: .milliseconds(600))
        }
        // A popover open now (a window of its own) drawn beside the
        // snapshot: <snapshot>-popover.png (VALTZ_SNAPSHOT_POPOVER=1).
        if env["VALTZ_SNAPSHOT_POPOVER"] != nil,
           let shot = env["VALTZ_SNAPSHOT"] {
            let pops = NSApp.windows.filter {
                $0.isVisible && $0.className.contains("Popover")
            }
            if let v = pops.first?.contentView,
               let rep = v.bitmapImageRepForCachingDisplay(in: v.bounds) {
                v.cacheDisplay(in: v.bounds, to: rep)
                try? rep.representation(using: .png, properties: [:])?
                    .write(to: URL(fileURLWithPath: shot
                        .replacingOccurrences(of: ".png",
                                              with: "-popover.png")))
            }
            FileHandle.standardError.write(Data(
                "snapshot: popover \(pops.isEmpty ? "-" : "drawn") at=\(pops.first.map { "\(Int($0.frame.minX)),\(Int($0.frame.minY))" } ?? "-") windows=\(NSApp.windows.map { "\($0.className)\($0.isVisible ? "+" : "")" }.joined(separator: ","))\n".utf8))
        }
        // The window to capture: Settings when it was asked for, else
        // the main one.
    }
}
