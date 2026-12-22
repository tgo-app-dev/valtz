import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: The window's size, the prompt, the card's rows and Custom, the
// title, a base and attachments.

extension AppDelegate {
    @MainActor
    func snapshotSetup(_ m: AppModel, env: [String: String],
                       path: String, delay: Double) async {
        // The window's size, "1600x900" (points).
        if let sz = env["VALTZ_SNAPSHOT_SIZE"],
           let win = NSApp.windows.first(where: { $0.isVisible }) {
            let wh = sz.split(separator: "x").compactMap { Double($0) }
            if wh.count == 2 {
                var f = win.frame
                f.origin.y += f.height - wh[1]
                f.size = CGSize(width: wh[0], height: wh[1])
                win.setFrame(f, display: true)
            }
        }
        if let p = env["VALTZ_SNAPSHOT_PROMPT"] { m.setPrompt(p) }
        // A captured prompt into the box: its id, or "newest".
        if let v = env["VALTZ_SNAPSHOT_USE_PROMPT"],
           let a = v == "newest"
               ? m.assets.last(where: \.isPrompt)
               : m.asset(id: v) {
            m.usePrompt(a)
        }
        // Settings › Experimental's switches, for the run:
        // "procedural", "trainer" -- a comma's list ("agent", once
        // one, is taken and ignored: the Agent is always there).
        let experimental = (env["VALTZ_SNAPSHOT_EXPERIMENTAL"] ?? "")
            .split(separator: ",").map(String.init)
        if experimental.contains("procedural") {
            m.setProceduralEnabled(true)
        }
        if experimental.contains("trainer") {
            m.setTrainerEnabled(true)
        }
        // Settings › Agentic Helper › Show Speed, for the run.
        if env["VALTZ_SNAPSHOT_AGENT_SPEED"] == "1" {
            m.setAgentShowsSpeed(true)
        }
        // The generation card's Create row, then its model field
        // (a model id; unset is Auto).
        if let v = env["VALTZ_SNAPSHOT_MODALITY"],
           let v = Modality(rawValue: v) { m.setModality(v) }
        // Procedural's card: "1280x720" a still, "960x540:4" a clip
        // of 4 s (DESIGN §4t); ":scene" after either, a 3-D scene
        // ("960x540:4:scene", "960x540:0:scene").
        if let v = env["VALTZ_SNAPSHOT_PROCEDURAL"] {
            let parts = v.split(separator: ":").map(String.init)
            let wh = (parts.first ?? "").split(separator: "x")
                .compactMap { Int($0) }
            if wh.count == 2 { m.setProceduralSize(wh[0], wh[1]) }
            m.proceduralSeconds = parts.count > 1
                ? Double(parts[1]) ?? 0 : 0
            m.proceduralScene = parts.count > 2 && parts[2] == "scene"
        }
        if let id = env["VALTZ_SNAPSHOT_MODEL"] { m.modelChoice = id }
        // The card's Latents row: a clip's kept with it ("1").
        if let v = env["VALTZ_SNAPSHOT_KEEP_LATENTS"] {
            m.keepLatents = v == "1"
        }
        // The card's Background row: a picture on a transparent
        // background ("1"), where the model makes one.
        if let v = env["VALTZ_SNAPSHOT_TRANSPARENT"] {
            m.transparentBackground = v == "1"
        }
        // The card's High-res pass row past 768P: drafted and
        // regenerated ("on", the default) or one pass ("off").
        if let v = env["VALTZ_SNAPSHOT_HIGHRES"] {
            m.regenerateHighRes = v != "off"
        }
        // Favor ("speed", ..., "custom": its panel opens), and
        // Custom's values ("sol_attn=true,steps=8"), as the panel
        // sets them.
        if let v = env["VALTZ_SNAPSHOT_FAVOR"],
           let p = Preference(rawValue: v) {
            // Favor lives in the generation card: open, as a
            // person choosing it has it.
            m.openPanel = .generate
            try? await Task.sleep(for: .milliseconds(400))
            m.choosePreference(p)
        }
        // Weights (LoRAs, DiT / VAE checkpoints), as if dropped
        // on Custom's panel: each filed by what it is.
        if let spec = env["VALTZ_SNAPSHOT_WEIGHTS"] {
            m.addWeights(spec.split(separator: ",").map {
                URL(fileURLWithPath: String($0))
            })
        }
        // A DIAL's value (after WEIGHTS dropped it), as its panel
        // sets it: "<n>=1.5" its constant strength, "<n>@0:0,0.5:1.5,
        // 1:-1" its schedule (n from 0, the list's order), "<n>=off";
        // printing `snapshot: dials <n>:<name>:on:<strength>|<x:s,..>
        // job=` -- the rows a job would send.
        if let spec = env["VALTZ_SNAPSHOT_DIALS"] {
            for item in spec.split(separator: ";").map(String.init) {
                let sched = item.split(separator: "@", maxSplits: 1)
                    .map(String.init)
                let kv = item.split(separator: "=", maxSplits: 1)
                    .map(String.init)
                let n = Int((sched.count == 2 ? sched[0] : kv[0])) ?? 0
                let all = m.tuningInfo?.tuning.dials ?? []
                guard all.indices.contains(n) else { continue }
                let d = all[n]
                if sched.count == 2 {
                    let pts = sched[1].split(separator: ",").compactMap {
                        p -> [Double]? in
                        let xy = p.split(separator: ":").compactMap {
                            Double($0)
                        }
                        return xy.count == 2 ? xy : nil
                    }
                    m.setDial(d.path) { $0.points = pts }
                } else if kv.count == 2, kv[1] == "off" {
                    m.setDial(d.path) { $0.on = false }
                } else if kv.count == 2, let v = Double(kv[1]) {
                    m.setDial(d.path) { $0.strength = v; $0.points = [] }
                }
            }
            let list = (m.tuningInfo?.tuning.dials ?? []).enumerated()
                .map { i, d in
                    "\(i):\(d.name):\(d.on ? "on" : "off"):"
                        + (d.scheduled
                           ? d.points.map { "\($0[0]):\($0[1])" }
                               .joined(separator: ",")
                           : String(d.strength))
                }
            FileHandle.standardError.write(Data(
                "snapshot: dials \(list.joined(separator: " ")) sent=\((m.tuningInfo?.tuning.json["dials"] as? [[String: Any]] ?? []).count)\n".utf8))
        }
        // Weights Custom lists, ON, whose files are not there --
        // "lora:<path>,vae:<path>,dit:<path>" -- as a list kept from
        // before they were moved or deleted.
        if let spec = env["VALTZ_SNAPSHOT_WEIGHTS_GONE"],
           var t = m.tuningInfo?.tuning {
            for item in spec.split(separator: ",").map(String.init) {
                let kv = item.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                guard kv.count == 2 else { continue }
                if kv[0] == "lora" {
                    t.loras.append(TuningLoRA(path: kv[1], on: true))
                } else {
                    t.checkpoints[kv[0] + "s", default: []]
                        .append(TuningCheckpoint(path: kv[1], on: true))
                }
            }
            m.settleTuning(t)
            print("snapshot: weights-gone left=\(m.leftOutWeights(m.tuningInfo)) rows=\(m.tuningInfo.map { i in (i.tuning.loras.map { "\(i.name($0)):\($0.on ? "on" : "off")\($0.missing ? "!" : "")" } + (i.tuning.checkpoints["vaes"] ?? []).map { "\($0.name):\($0.on ? "on" : "off")\($0.missing ? "!" : "")" }).joined(separator: ",") } ?? "-")")
        }
        if let spec = env["VALTZ_SNAPSHOT_TUNE"] {
            // A number after a number's own comma continues it, a
            // SCHEDULE: "regenerate_sol_tau=1,1.5,1.75".
            var parts: [String] = []
            for part in spec.split(separator: ",").map(String.init) {
                if !part.contains("="), Double(part) != nil,
                   let last = parts.last,
                   let v = last.split(separator: "=").last,
                   Double(v.split(separator: ",").last ?? "") != nil {
                    parts[parts.count - 1] += "," + part
                } else {
                    parts.append(part)
                }
            }
            for part in parts {
                let kv = part.split(separator: "=").map(String.init)
                guard kv.count == 2 else { continue }
                // "turbo=off": the Turbo LoRA unchecked in the list.
                if kv[0] == "turbo" {
                    if let p = m.tuningInfo?.turboLoRA, !p.isEmpty {
                        m.setLoRA(p, on: !["off", "false", "none"]
                                      .contains(kv[1]))
                    }
                    continue
                }
                // "turbo_pass=2": the pass of two it runs in (0 both).
                if kv[0] == "turbo_pass" {
                    if let p = m.tuningInfo?.turboLoRA, !p.isEmpty {
                        m.setLoRA(p, pass: Int(kv[1]) ?? 0)
                    }
                    continue
                }
                // "fast=<catalog id>" (or none): the Acceleration
                // pick.
                if kv[0] == "fast" {
                    m.setFastLoRA(kv[1] == "none" ? nil : kv[1])
                    continue
                }
                switch kv[1] {
                case "true", "on": m.setTuning(kv[0], flag: true)
                case "false", "off": m.setTuning(kv[0], flag: false)
                default:
                    // A number, a schedule, else a choice's value
                    // ("i8_gemm_tier=token").
                    if kv[1].contains(",") {
                        m.setTuning(kv[0], schedule: kv[1])
                    } else if let d = Double(kv[1]) {
                        m.setTuning(kv[0], number: d)
                    } else {
                        m.setTuning(kv[0], choice: kv[1])
                    }
                }
            }
        }
        // Custom's panel drawn by AppKit beside the snapshot (a
        // popover is a window of its own): <snapshot>-custom.png.
        if env["VALTZ_SNAPSHOT_FAVOR"] == "custom",
           let shot = env["VALTZ_SNAPSHOT"] {
            try? await Task.sleep(for: .milliseconds(800))
            let pops = NSApp.windows.filter {
                $0.isVisible && $0.className.contains("Popover")
            }
            if let v = pops.first?.contentView,
               let rep = v.bitmapImageRepForCachingDisplay(
                   in: v.bounds) {
                v.cacheDisplay(in: v.bounds, to: rep)
                try? rep.representation(using: .png, properties: [:])?
                    .write(to: URL(fileURLWithPath: shot
                        .replacingOccurrences(of: ".png",
                                              with: "-custom.png")))
            }
            FileHandle.standardError.write(Data(
                "snapshot: custom panel=\(pops.isEmpty ? "-" : "drawn")\n".utf8))
        }
        // Favor's Custom clicked again, `n` times ("2"): clicks
        // posted to the window just under the tip of the panel's
        // arrow, which points at the Custom segment -- each one
        // prints whether the panel is open after it.
        if let n = Int(env["VALTZ_SNAPSHOT_TUNE_CLICKS"] ?? ""),
           let win = NSApp.windows.first(where: {
               $0.isVisible && !$0.className.contains("Popover") }) {
            var at: NSPoint?
            for i in 0..<n {
                if let pop = NSApp.windows.first(where: {
                    $0.isVisible && $0.className.contains("Popover")
                }) {
                    // The panel opens above the segment (there is
                    // no room below the card), its arrow's tip at
                    // the panel's foot: the click goes just under
                    // it, on the segment.
                    at = NSPoint(x: pop.frame.midX - win.frame.minX,
                                 y: win.frame.maxY - pop.frame.minY
                                    + 10)
                }
                guard let p = at else { break }
                Self.postClick(x: p.x, y: p.y)
                try? await Task.sleep(for: .milliseconds(900))
                FileHandle.standardError.write(Data(
                    "snapshot: tune-click \(i + 1) at \(Int(p.x)),\(Int(p.y)) open=\(m.showsTuning)\n".utf8))
            }
        }
        // A song's plan ("full", "melody", "off") and the most it
        // may run, in seconds ("auto": as long as the model makes
        // it).
        if let v = env["VALTZ_SNAPSHOT_SONG_PLAN"],
           let p = SongPlan(rawValue: v) { m.songPlan = p }
        if let v = env["VALTZ_SNAPSHOT_SONG_LENGTH"] {
            m.songSeconds = Int(v)
        }
        // A clip's length: a preset's seconds ("5"), or what the
        // Length field takes ("100 frames", "7.5 s").
        if let v = env["VALTZ_SNAPSHOT_LENGTH"] {
            if let n = Int(v), AppModel.clipLengths.contains(n) {
                m.clipSeconds = n
            } else {
                m.setClipLength(v)
            }
        }
        if env["VALTZ_SNAPSHOT_WIPE_LINE"] == "0" {
            m.stage.wipeLine = false
        }
        if env["VALTZ_SNAPSHOT_COMPACT"] != nil {
            m.promptCompact = true
        }
        if env["VALTZ_SNAPSHOT_LAUNCH_APPEARANCE"] != nil {
            // What the launch set (AppModel.applyLaunchAppearance).
            let set = NSApp.appearance.map {
                $0.name == .darkAqua ? "dark" : "light"
            } ?? "system"
            FileHandle.standardError.write(Data(
                "snapshot: launch-appearance setting=\(m.launchAppearance.rawValue) set=\(set) dark=\(m.appearsDark)\n".utf8))
        }
        if let a = env["VALTZ_SNAPSHOT_APPEARANCE"] {
            m.setAppearance(dark: a == "dark")
        }
        // Open by default; =0 shuts it.
        if let i = env["VALTZ_SNAPSHOT_INSPECTOR"] {
            m.inspectorOpen = i != "0"
        }
        if env["VALTZ_SNAPSHOT_STATUS_BAR"] != nil {
            m.showsStatusBar = true
        }
        // A member's offer, asked ("Ask Each Time"), answered as
        // its alert's button would, two seconds after it comes
        // (VALTZ_SNAPSHOT_FLEET_ANSWER=accept|decline).
        if let answer = env["VALTZ_SNAPSHOT_FLEET_ANSWER"] {
            Task { @MainActor in
                var done = Set<String>()
                while true {
                    try? await Task.sleep(for: .milliseconds(500))
                    guard let a = m.fleetAsks.first,
                          !done.contains(a.job) else { continue }
                    done.insert(a.job)
                    try? await Task.sleep(for: .seconds(2))
                    print("snapshot: fleet-ask from=\(a.from) "
                          + "title=\(a.title.replacingOccurrences(of: " ", with: "_")) "
                          + "answer=\(answer)")
                    m.answerFleet(a, accept: answer == "accept")
                }
            }
        }
        if env["VALTZ_SNAPSHOT_MARKUP"] != nil { m.markupOpen = true }
        if let n = env["VALTZ_SNAPSHOT_RENAME"] { m.renameSession(n) }
        if env["VALTZ_SNAPSHOT_TITLE_EDIT"] != nil {
            // After the prompt has taken the focus, as a click on
            // the name would come.
            try? await Task.sleep(for: .milliseconds(500))
            m.renamingTitle = true
            // Clicks posted to the window ("x,y" in points from
            // its top left; ";" between), as a pointer's would
            // come (the pointer itself does not move).
            if let spec = env["VALTZ_SNAPSHOT_TITLE_CLICK"] {
                try? await Task.sleep(for: .milliseconds(700))
                for c in spec.split(separator: ";") {
                    let xy = c.split(separator: ",")
                        .compactMap { Double($0) }
                    guard xy.count == 2 else { continue }
                    Self.postClick(x: xy[0], y: xy[1])
                    try? await Task.sleep(for: .milliseconds(500))
                    FileHandle.standardError.write(Data(
                        "snapshot: title-click \(Int(xy[0])),\(Int(xy[1])) renaming=\(m.renamingTitle)\n".utf8))
                }
            }
        }
        if env["VALTZ_SNAPSHOT_TITLEBAR_HOVER"] != nil {
            m.titlebarHover = true
        }
        // A picture attached as the paperclip would, then time
        // for its import to land (Start needs the asset).
        // A picture dropped on the stage: the base to edit.
        if let f = env["VALTZ_SNAPSHOT_BASE"] {
            let url = URL(fileURLWithPath: f)
            m.setBase(from: url)
            for _ in 0..<100 where m.asset(forFile: url) == nil
                || m.baseAttachment == nil {
                try? await Task.sleep(for: .milliseconds(100))
            }
        }
        // Comma-separated: each staged in turn.
        if let f = env["VALTZ_SNAPSHOT_ATTACH"] {
            let urls = f.split(separator: ",").map {
                URL(fileURLWithPath: String($0))
            }
            m.addReferences(urls)
            for url in urls {
                for _ in 0..<100 where m.asset(forFile: url) == nil {
                    try? await Task.sleep(for: .milliseconds(100))
                }
            }
        }
    }
}
