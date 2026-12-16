import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: The Atlas; a new anonymous session, a download, Start.

extension AppDelegate {
    @MainActor
    func snapshotAtlas(_ m: AppModel, env: [String: String],
                       path: String, delay: Double) async {
        // The ATLAS (DESIGN §10a Atlas), in turn: "open" (the ☰
        // column's Atlas), "select:<asset>" (by id or name; a
        // layer's "select:<comp>/<layer>"), "expand:<asset>",
        // "collapse", "play:<asset>", "stop", "disconnect:<comp>/
        // <layer>" ("0" layer 0), "place:<asset>@<comp>",
        // "remove:<asset>", "zoom:in|out|fit|<scale>",
        // "editor:<asset>" (Open in Editor), "wait:<s>",
        // "shot:<file.png>" (the window as the screen shows it),
        // "draw:<file.png>" (as AppKit draws it: no players) -- each
        // printing `snapshot: atlas <step> ...` (Self.atlasSummary).
        if let spec = env["VALTZ_SNAPSHOT_ATLAS"] {
            // The generate node made or duplicated last ("newest").
            var newest: String?
            for step in spec.split(separator: ";").map(String.init) {
                let kv = step.split(separator: ":", maxSplits: 1)
                    .map(String.init)
                let arg = kv.count > 1 ? kv[1] : ""
                let named = { (s: String) -> String? in
                    (m.assets.first { $0.id == s }
                        ?? m.assets.first { $0.name == s })?.id
                }
                // "<comp>/<layer>": that layer's node.
                let layerNode = { (s: String) -> AtlasNodeDTO? in
                    let p = s.split(separator: "/").map(String.init)
                    guard p.count == 2, let c = named(p[0]) else {
                        return nil
                    }
                    // ("<comp>/<layer>:look": that step of its chain;
                    // else the node that places it)
                    let q = p[1].split(separator: ":").map(String.init)
                    let l = q[0] == "0" ? "" : q[0]
                    if q.count > 1 {
                        return m.atlas?.graph.nodes.first {
                            $0.type == "layer" && $0.into == c
                                && $0.layer == l && $0.step == q[1]
                        }
                    }
                    let id = "l:\(c):\(l)"
                    return m.atlas?.graph.nodes.first { $0.id == id }
                }
                switch kv[0] {
                case "open": m.show(.atlas)
                case "wait":
                    try? await Task.sleep(for: .seconds(
                        Double(arg) ?? 1))
                case "select":
                    if arg.contains("/"), let n = layerNode(arg) {
                        m.atlasSelected = n.id
                    } else if let id = named(arg),
                              let i = m.atlas?.assetNode[id] {
                        m.atlasSelected = m.atlas?.graph.nodes[i].id
                    }
                case "expand": m.atlasExpanded = named(arg)
                case "collapse": m.atlasExpanded = nil
                case "arrange": m.atlasArrange()
                // "move:<asset name or node id>@dx,dy" a node dragged
                // so far (screen points) and let go; "dragto:<asset>@
                // <destination>" let go over another -- each printing
                // `snapshot: atlas-move <step> frame= placed= layers=`.
                case "move", "dragto":
                    let parts = arg.split(separator: "@").map(String.init)
                    let node = { (x: String) -> String? in
                        if let id = named(x), let i = m.atlas?.assetNode[id] {
                            return m.atlas?.graph.nodes[i].id
                        }
                        return m.atlas?.index[x] != nil ? x : nil
                    }
                    if parts.count == 2, let id = node(parts[0]),
                       let g = m.atlas, let i = g.index[id] {
                        let f = g.frames[i]
                        if kv[0] == "move" {
                            let d = parts[1].split(separator: ",")
                                .compactMap { Double($0) }
                            if d.count == 2 {
                                let by = CGSize(width: d[0], height: d[1])
                                let z = m.atlasZoom
                                m.atlasNodeMoved(id, by: by, pointer: CGPoint(
                                    x: f.midX + by.width / z,
                                    y: f.midY + by.height / z))
                            }
                        } else if let to = node(parts[1]),
                                  let j = g.index[to] {
                            let t = g.frames[j]
                            let z = m.atlasZoom
                            m.atlasNodeMoved(id, by: CGSize(
                                width: (t.midX - f.midX) * z,
                                height: (t.midY - f.midY) * z),
                                pointer: CGPoint(x: t.midX, y: t.midY))
                        }
                    }
                    try? await Task.sleep(for: .seconds(1))
                    let id = parts.first.flatMap(node)
                    let f = id.flatMap { m.atlas?.index[$0] }
                        .map { m.atlas!.frames[$0] }
                    let comp = parts.count == 2
                        ? named(parts[1]).flatMap { m.asset(id: $0) } : nil
                    print("snapshot: atlas-move \(step) frame=\(f.map { "\(Int($0.minX)),\(Int($0.minY))" } ?? "-") placed=\(m.atlasPlaced.count) layers=\(comp.map { String(($0.layers ?? []).count) } ?? "-")")
                // The title bar's and the ground's (DESIGN §10a Atlas):
                // "new:prompt|timeline|still|sound[@x,y]" made from
                // nothing (at a graph point, else the middle in
                // sight); "words:<text>" typed into the prompt opened
                // large; "dup" its Duplicate; "find:<words>" the
                // search through the nodes, "findnext"; "export:
                // <file>" the selected asset exported as its own file
                // or the first export of its kind -- each printing
                // `snapshot: atlas-title <step> selected= expanded=
                // placed= text= uses= found= current= export=`.
                // The prompt's toolbar: "tb:bold", "tb:insert:img:2",
                // "tb:template:<model id>" (printed as words= after).
                case "tb":
                    let t = arg.split(separator: ":").map(String.init)
                    let c = AtlasTextControl.shown
                    switch t.first {
                    case "bold": c?.style(.bold)
                    case "italic": c?.style(.italic)
                    case "insert" where t.count > 2:
                        c?.insert("<valtz_ref_\(t[1])_\((Int(t[2]) ?? 1) - 1)>")
                    case "template" where t.count > 1:
                        if let core = m.core {
                            c?.replaceAll(core.promptOutline(model: t[1],
                                                             row: []))
                        }
                    default: break
                    }
                    try? await Task.sleep(for: .seconds(1.2))
                    let e = m.atlasExpanded.flatMap { m.asset(id: $0) }
                    print("snapshot: atlas-tb \(step) view=\((c?.view?.string ?? "-").prefix(120).replacingOccurrences(of: "\n", with: "\\n")) kept=\((e?.text ?? "-").prefix(120).replacingOccurrences(of: "\n", with: "\\n")) editable=\(c?.view?.isEditable ?? false)")
                case "new", "words", "dup", "find", "findnext",
                     "export":
                    switch kv[0] {
                    case "new":
                        let parts = arg.split(separator: "@")
                        let k: AppModel.AtlasNewKind =
                            switch parts.first.map(String.init) {
                            case "timeline": .timeline
                            case "still": .still
                            case "sound": .sound
                            default: .prompt
                            }
                        let xy = parts.count > 1
                            ? parts[1].split(separator: ",")
                                .compactMap { Double($0) } : []
                        m.atlasNew(k, at: xy.count == 2
                            ? CGPoint(x: xy[0], y: xy[1]) : nil)
                    case "words":
                        if let e = m.atlasExpanded {
                            m.atlasSetPromptText(
                                e, arg)
                        }
                    case "dup":
                        if let e = m.atlasExpanded,
                           let core = m.core, let pid = m.projectId {
                            let r = core.duplicatePrompt(project: pid,
                                                         asset: e)
                            if let id = r["asset"] as? String {
                                m.reloadAssets()
                                m.reloadAtlas(force: true) { mm in
                                    mm.atlasExpanded = id
                                }
                            }
                        }
                    case "find":
                        m.searchText = arg
                    case "findnext": m.stepSearch(1)
                    default:
                        if let a = m.atlasSelectedAsset {
                            let url = URL(fileURLWithPath: arg)
                            let own = a.url != nil && !a.isComposition
                            if own, let src = a.url {
                                try? FileManager.default.removeItem(
                                    at: url)
                                try? FileManager.default.copyItem(
                                    at: src, to: url)
                            } else if let c = ExportChoice.allCases
                                .first(where: {
                                    $0 != .original && $0.kind == a.kind
                                }) {
                                m.export(a, to: url, as: c)
                            }
                        }
                    }
                    try? await Task.sleep(for: .seconds(1))
                    let e = m.atlasExpanded.flatMap { m.asset(id: $0) }
                    let sel = m.atlasSelectedAsset?.name ?? "-"
                    let placed = m.atlasPlaced.compactMap { k, v in
                        m.asset(id: k).map {
                            "\($0.name)@\(Int(v.x)),\(Int(v.y))"
                        }
                    }.sorted().joined(separator: "|")
                    let cur = m.searchCurrentId.flatMap { id in
                        m.atlas?.index[id].flatMap {
                            m.atlas?.graph.nodes[$0].asset
                        }.flatMap { m.asset(id: $0)?.name } ?? id
                    } ?? "-"
                    print("snapshot: atlas-title \(step) selected=\(sel.replacingOccurrences(of: " ", with: "_")) expanded=\((e?.name ?? "-").replacingOccurrences(of: " ", with: "_")) placed=\(placed.replacingOccurrences(of: " ", with: "_")) text=\((e?.text ?? "-").replacingOccurrences(of: " ", with: "_")) uses=\(e?.uses ?? 0) found=\(m.searchMatches.count) current=\(cur.replacingOccurrences(of: " ", with: "_")) export=\(m.canExportAtlasSelection) target=\(m.searchTarget.rawValue) groups=\(m.titleBarGroups.map { "\($0)" }.joined(separator: ","))")
                case "play": if let id = named(arg) { m.atlasPlay(id) }
                case "stop": m.atlasStop()
                case "disconnect":
                    if let n = layerNode(arg) { m.atlasDisconnect(n) }
                // "trim:<comp>/<layer>": its placement node opened
                // out (AtlasPlacementPanel); "trimset:<comp>/<layer>@
                // in=12,out=40,speed=2,start=24,length=48" its values
                // set as the panel sets them (marks in the source's
                // frames, -1 none; start and length the timeline's) --
                // each printing `snapshot: atlas-trim <step> open=
                // editable= time=in/out/offset/duration speed=`.
                // "chain:<comp>/<layer>": the layer's chain, step by
                // step (`snapshot: atlas-chain steps=look>place>time
                // columns= addable=`); "step:<comp>/<layer>:<step>"
                // [@<step to add>] that step set in the editor's
                // card (`snapshot: atlas-step screen= panel= layer=`).
                // "cutstep:<comp>/<layer>:<step>": that adjustment's
                // node cut (its scissors), printing the chain after.
                case "cutstep":
                    if let n = layerNode(arg) {
                        m.atlasRemoveStep(n)
                        try? await Task.sleep(for: .milliseconds(900))
                        let chain = (m.atlas?.graph.nodes ?? []).filter {
                            $0.type == "layer" && $0.into == n.into
                                && $0.layer == n.layer
                        }.sorted { $0.column < $1.column }
                        FileHandle.standardError.write(Data(
                            "snapshot: atlas-cutstep steps=\(chain.map { $0.step ?? "-" }.joined(separator: ">")) undo=\(m.document.undo ?? "-")\n".utf8))
                    }
                case "chain", "step":
                    let p = arg.split(separator: "@").map(String.init)
                    if let n = layerNode(p[0]), let g = m.atlas {
                        if kv[0] == "step" {
                            m.atlasOpenStep(n, as: p.count > 1 ? p[1]
                                                               : nil)
                            try? await Task.sleep(for: .milliseconds(900))
                            FileHandle.standardError.write(Data(
                                "snapshot: atlas-step screen=\(m.screen.rawValue) panel=\(m.openPanel.map { "\($0)" } ?? "-") layer=\(m.selectedLayer.isEmpty ? "0" : m.selectedLayer)\n".utf8))
                        } else {
                            let chain = g.graph.nodes.filter {
                                $0.type == "layer" && $0.into == n.into
                                    && $0.layer == n.layer
                            }.sorted { $0.column < $1.column }
                            FileHandle.standardError.write(Data(
                                "snapshot: atlas-chain steps=\(chain.map { $0.step ?? "-" }.joined(separator: ">")) columns=\(chain.map { String($0.column) }.joined(separator: ",")) kinds=\((g.graph.columnKinds ?? []).joined(separator: ",")) addable=\(m.atlasAddable(n).joined(separator: ","))\n".utf8))
                        }
                    }
                case "trim", "trimset":
                    let p = arg.split(separator: "@", maxSplits: 1)
                        .map(String.init)
                    if let n = layerNode(p.first ?? "") {
                        if kv[0] == "trim" {
                            m.atlasSelected = n.id
                            m.atlasNodeOpen = n.id
                        } else if p.count == 2 {
                            var v: [String: Double] = [:]
                            for e in p[1].split(separator: ",") {
                                let x = e.split(separator: "=")
                                if x.count == 2, let d = Double(x[1]) {
                                    v[String(x[0])] = d
                                }
                            }
                            if v["in"] != nil || v["out"] != nil {
                                m.atlasSetPlacement(
                                    n, markIn: v["in"].map { Int($0) },
                                    markOut: v["out"].map { Int($0) })
                            }
                            if let o = v["start"] {
                                m.atlasSetPlacement(n, offset: Int(o))
                            }
                            if let d = v["length"] {
                                m.atlasSetPlacement(n, duration: Int(d))
                            }
                            if let r = v["speed"] {
                                m.atlasSetPlacementSpeed(n, r)
                            }
                        }
                        try? await Task.sleep(for: .milliseconds(600))
                        let t = m.atlasPlacement(n).map {
                            $0.comp.time(of: $0.layer.id)
                        } ?? LayerTimeDTO()
                        let sp = m.atlasPlacement(n).map {
                            $0.comp.speedKeys(layer: $0.layer.id).keys
                                .map { String(format: "%g@%d",
                                              $0.value.rate, $0.frame) }
                                .joined(separator: "/")
                        } ?? "-"
                        FileHandle.standardError.write(Data(
                            "snapshot: atlas-trim \(kv[0]) open=\(m.atlasNodeOpen == n.id) editable=\(m.atlasPlacementEditable(n)) time=\(t.in)/\(t.out)/\(t.offset)/\(t.duration) speed=\(sp.isEmpty ? "-" : sp)\n".utf8))
                    }
                case "place":
                    let p = arg.split(separator: "@").map(String.init)
                    if p.count == 2, let a = named(p[0]),
                       let c = named(p[1]) {
                        m.atlasPlace(a, onto: c)
                    }
                case "remove":
                    if let id = named(arg) { m.atlasRemove(id) }
                case "zoom":
                    switch arg {
                    case "in": m.atlasZoom(by: 1.25)
                    case "out": m.atlasZoom(by: 1 / 1.25)
                    case "fit": m.atlasFit()
                    default:
                        if let z = Double(arg) { m.setAtlasZoom(z) }
                    }
                // "zoomat:1.5@300,200": as a pinch there (the scroll
                // view's points, from the window's top left), the
                // graph's point under it kept.
                case "zoomat":
                    let p = arg.split(separator: "@").map(String.init)
                    let xy = p.count == 2
                        ? p[1].split(separator: ",").compactMap {
                            Double($0) } : []
                    if let z = Double(p[0]), xy.count == 2 {
                        let at = m.atlasViewportPoint(
                            CGPoint(x: xy[0], y: xy[1]))
                        let before = m.atlasGraphPoint(at: at)
                        m.setAtlasZoom(z, at: at)
                        try? await Task.sleep(for: .milliseconds(800))
                        let after = m.atlasGraphPoint(at: at)
                        FileHandle.standardError.write(Data(String(
                            format: "snapshot: atlas-zoomat before=%.1f,%.1f after=%.1f,%.1f\n",
                            before.x, before.y, after.x, after.y).utf8))
                    }
                // "wheel:<dx>,<dy>@<x>,<y>[+cmd][+line]": a scroll
                // posted there (window points from its top left), as
                // TASKS' "scroll:" -- as Settings' Pointing Device
                // says; "pan:<x0>,<y0>><x1>,<y1>" a drag posted from
                // one to the other (on the ground, it moves the
                // graph). Each printing `snapshot: atlas-wheel|
                // atlas-pan event= at=<the graph's point under the
                // pointer, before>after> ns=` before the line.
                case "wheel", "pan":
                    let bits = arg.split(separator: "+")
                    let pts = (bits.first ?? "")
                        .split(whereSeparator: { "@>".contains($0) })
                        .map { $0.split(separator: ",")
                            .compactMap { Double($0) } }
                    guard pts.count == 2, pts[0].count == 2,
                          pts[1].count == 2 else { break }
                    let under = kv[0] == "wheel" ? pts[1] : pts[0]
                    let g0 = Self.atlasPointUnder(m, x: under[0],
                                                  y: under[1])
                    var event = "-"
                    if kv[0] == "wheel" {
                        event = Self.postScroll(
                            dx: pts[0][0], dy: pts[0][1],
                            x: pts[1][0], y: pts[1][1],
                            lines: bits.contains("line"),
                            command: bits.contains("cmd"))
                    } else {
                        event = "chain=\(Self.hitChain(x: pts[0][0], y: pts[0][1]).split(separator: "<").prefix(2).joined(separator: "<"))"
                        await Self.postDrag(from: (pts[0][0], pts[0][1]),
                                            to: (pts[1][0], pts[1][1]))
                    }
                    try? await Task.sleep(for: .milliseconds(400))
                    let g1 = Self.atlasPointUnder(
                        m, x: kv[0] == "wheel" ? under[0] : pts[1][0],
                        y: kv[0] == "wheel" ? under[1] : pts[1][1])
                    FileHandle.standardError.write(Data(String(
                        format: "snapshot: atlas-%@ %@ device=%@ event=%@ at=%.1f,%.1f>%.1f,%.1f\n",
                        kv[0], arg, StageScroll.device.rawValue, event,
                        g0.x, g0.y, g1.x, g1.y).utf8))
                // "scroll:x,y": scrolled there (ScrollPosition's
                // points: from the top, past the title bar).
                case "scroll":
                    let xy = arg.split(separator: ",").compactMap {
                        Double($0) }
                    if xy.count == 2 {
                        m.atlasPosition.scrollTo(
                            point: CGPoint(x: xy[0], y: xy[1]))
                    }
                // The player opened large, as its controls drive it.
                case "pplay": m.atlasPlayback?.play(rate: 1)
                case "ppause": m.atlasPlayback?.play(rate: 0)
                case "pstep": m.atlasPlayback?.step(Int(arg) ?? 1)
                case "pseek": m.atlasPlayback?.seek(to: Int(arg) ?? 0)
                case "pstart": m.atlasPlayback?.toEnd(false)
                case "pend": m.atlasPlayback?.toEnd(true)
                case "pff": m.atlasPlayback?.fastForward()
                case "pmute": m.atlasPlayback?.toggleMute()
                case "ploop": m.atlasPlayback?.loops.toggle()
                case "markdown": m.promptMarkdown = arg != "off"
                // A key posted through the app's event path:
                // space, left, right, home, end -- "c" ⌘, "s" ⇧
                // ("space" itself, before: its "s" is no ⇧).
                case "key" where arg == "space":
                    Self.postSpace(m)
                case "key":
                    let name = arg.drop(while: { "cs".contains($0) })
                    let pre = arg.prefix(arg.count - name.count)
                    let keys: [Substring: (UInt16, String)] = [
                        "left": (123, "\u{F702}"),
                        "right": (124, "\u{F703}"),
                        "home": (115, "\u{F729}"),
                        "end": (119, "\u{F72B}"),
                    ]
                    var mods: NSEvent.ModifierFlags = [.function]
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
                           characters: ch,
                           charactersIgnoringModifiers: ch,
                           isARepeat: false, keyCode: code) {
                        NSApp.postEvent(ev, atStart: false)
                    }
                case "editor":
                    if let id = named(arg) { m.atlasOpenInEditor(id) }
                // GENERATE NODES (AtlasGenerate): "gen:<asset>@image"
                // (video, audio) a node made from it, as its (+) makes
                // one; "link:<asset>@<node>", "unlink:<asset>@<node>";
                // "order:<node>@<asset>,<asset>" its row;
                // "nodeset:<node>@model=<id>,width=512,seed=7";
                // "nodestart:", "nodedup:", "noderm:", "nodeopen:"
                // <node>; "nodeclose"; "nodetune" its Custom panel;
                // "plus:<asset>" what its (+) menu offers -- <node>
                // "newest", or its id's end.
                // "nodeextra:<node>@keep_latents=true,regenerate=
                // false|null" what its settings do not say; "nodecont:
                // <node>@<clip>/through|cleaned|latents/<s>|
                // reference/<s>|none" a clip continued, as its
                // Continues menu does -- each printing `snapshot:
                // atlas-nodex <node> model= extra= offers=`.
                case "gen", "link", "unlink", "order", "nodeset",
                     "nodestart", "nodedup", "noderm", "nodeopen",
                     "plus", "nodetype", "nodemem", "nodeextra",
                     "nodecont":
                    let p = arg.split(separator: "@", maxSplits: 1)
                        .map(String.init)
                    let node = { (s: String) -> String? in
                        if s == "newest" { return newest }
                        return m.atlas?.graph.nodes.compactMap(\.generate)
                            .first { $0.id == s || $0.id.hasSuffix(s) }?.id
                    }
                    switch kv[0] {
                    case "gen":
                        if p.count == 2, let a = named(p[0]) {
                            m.atlasNewGeneration(p[1], from: a)
                            newest = m.atlasNodeOpen
                        }
                    case "link", "unlink":
                        if p.count == 2, let a = named(p[0]),
                           let n = node(p[1]) {
                            if kv[0] == "link" { m.atlasLink(a, to: n) }
                            else { m.atlasUnlink(a, from: n) }
                        }
                    case "order":
                        if p.count == 2, let n = node(p[0]) {
                            m.atlasOrder(n, p[1].split(separator: ",")
                                .compactMap { named(String($0)) })
                        }
                    case "nodeset":
                        if p.count == 2, let n = node(p[0]) {
                            var set: [String: Any] = [:]
                            for kv in p[1].split(separator: ",") {
                                let x = kv.split(separator: "=",
                                                 maxSplits: 1)
                                    .map(String.init)
                                guard x.count == 2 else { continue }
                                if let i = Int64(x[1]) { set[x[0]] = i }
                                else if let d = Double(x[1]) {
                                    set[x[0]] = d
                                } else if x[1] == "true"
                                            || x[1] == "false" {
                                    set[x[0]] = x[1] == "true"
                                } else { set[x[0]] = x[1] }
                            }
                            m.atlasSetNode(n, set)
                        }
                    case "nodeextra", "nodecont":
                        guard p.count == 2, let n = node(p[0]) else {
                            break
                        }
                        if kv[0] == "nodeextra" {
                            var x: [String: Any] = [:]
                            for e in p[1].split(separator: ",") {
                                let f = e.split(separator: "=",
                                                maxSplits: 1)
                                    .map(String.init)
                                guard f.count == 2 else { continue }
                                x[f[0]] = f[1] == "null" ? NSNull()
                                    : f[1] == "true" ? true
                                    : f[1] == "false" ? false
                                    : Double(f[1]).map { $0 as Any }
                                        ?? f[1]
                            }
                            m.atlasSetNodeExtra(n, x)
                        } else {
                            let c = p[1].split(separator: "/")
                                .map(String.init)
                            let clip = c.first.flatMap(named)
                                .flatMap { m.asset(id: $0) }
                            let s = c.count > 2 ? Int(c[2]) ?? 0 : 0
                            let how: AppModel.NodeCarry? =
                                c.count < 2 ? nil
                                : c[1] == "through"
                                ? .through(cleaned: false)
                                : c[1] == "cleaned"
                                ? .through(cleaned: true)
                                : c[1] == "latents" ? .latents(s)
                                : c[1] == "reference" ? .reference(s)
                                : nil
                            m.atlasContinueNode(n, clip: how == nil
                                                ? nil : clip, how: how)
                        }
                        m.reloadAtlas(force: true)
                        if let g = m.atlasGenerateNode(n) {
                            let x = g.extra
                            let short = { (id: String?) -> String in
                                guard let id, let a = m.asset(id: id)
                                else { return "-" }
                                return a.name.prefix(16)
                                    .replacingOccurrences(of: " ",
                                                          with: "_")
                            }
                            let lens = { (l: [AppModel.GuideLength])
                                -> String in
                                l.map { String($0.asked) }
                                    .joined(separator: "/")
                            }
                            let offers = g.refs.compactMap {
                                m.asset(id: $0)
                            }.filter { $0.kind == "video" }.map { a in
                                let o = m.atlasContinuation(
                                    of: a, nodeModel: g.model)
                                let t = (o.through?.model ?? "-")
                                    + (o.through?.cleans == true
                                       ? "+clean" : "")
                                return short(a.id) + ":through=" + t
                                    + ":latents=" + lens(o.latentGuides)
                                    + ":ref=" + lens(o.guides)
                            }.joined(separator: ",")
                            let extra = [
                                "keep:\(x?.keepLatents == true)",
                                "regen:" + (x?.regenerate
                                    .map(String.init) ?? "-"),
                                "cont:" + short(x?.continueFrom),
                                "lat:\(x?.continueLatents == true)",
                                "thr:\(x?.continueThrough == true)",
                                "clean:\(x?.cleanGuide == true)",
                                "tail:" + (x?.tailSeconds
                                    .map { String($0) } ?? "-"),
                            ].joined(separator: ",")
                            let model = g.model.isEmpty ? "auto"
                                                        : g.model
                            FileHandle.standardError.write(Data(
                                ("snapshot: atlas-nodex \(kv[0]) "
                                 + "model=\(model) extra=\(extra) "
                                 + "offers=\(offers)\n").utf8))
                        }
                    case "nodestart":
                        if let n = node(arg) { m.atlasStartNode(n) }
                    case "nodedup":
                        if let n = node(arg) {
                            m.atlasDuplicateNode(n)
                            newest = m.atlasNodeOpen
                        }
                    case "noderm":
                        if let n = node(arg) { m.atlasRemoveNode(n) }
                    // Typed into its panel's fields, no Return:
                    // "nodetype:<node>@width=1920,height=1088".
                    case "nodetype":
                        if p.count == 2, let n = node(p[0]) {
                            for kv in p[1].split(separator: ",") {
                                let x = kv.split(separator: "=",
                                                 maxSplits: 1)
                                    .map(String.init)
                                m.atlasNodeFields[n, default: [:]][x[0]] =
                                    x.count > 1 ? x[1] : ""
                            }
                        }
                    // The card's memory on a node: "nodemem:<node>@
                    // store:1" (M, then 1) or "@recall:1" (1).
                    case "nodemem":
                        let op = p.count == 2
                            ? p[1].split(separator: ":").map(String.init)
                            : []
                        if op.count == 2, let n = node(p[0]),
                           let g = m.atlasGenerateNode(n),
                           let k = Int(op[1]) {
                            if op[0] == "store" {
                                m.storeNodeMemory(g, k)
                            } else if op[0] == "clear",
                                      let t = Modality(rawValue: g.target) {
                                m.clearGenerationMemory(t, k)
                            } else {
                                m.recallNodeMemory(g, k)
                            }
                            let h = m.atlasGenerateNode(n) ?? g
                            FileHandle.standardError.write(Data(
                                "snapshot: atlas-nodemem \(p[1]) model=\(h.model.isEmpty ? "auto" : h.model) favor=\(h.custom ? "custom" : h.preference) size=\(h.width)x\(h.height) seconds=\(h.seconds) seed=\(h.seed)\n".utf8))
                        }
                    case "nodeopen": m.atlasNodeOpen = node(arg)
                    default:
                        if let a = named(arg).flatMap(m.asset(id:)) {
                            let into = m.atlasDrafts.filter {
                                m.atlasCanLink(a, to: $0)
                            }.map { String($0.id.suffix(6)) }
                            FileHandle.standardError.write(Data(
                                "snapshot: atlas-plus \(a.name.replacingOccurrences(of: " ", with: "_")) new=\(AppModel.atlasTargets(for: a.kind).joined(separator: "+")) link=\(into.joined(separator: "+"))\n".utf8))
                        }
                    }
                case "nodeclose": m.atlasNodeOpen = nil
                case "nodetune": m.atlasNodeTuneOpen.toggle()
                case "shot": await Self.shootWindow(to: arg)
                case "draw": Self.drawWindow(to: arg)
                default: break
                }
                try? await Task.sleep(for: .milliseconds(1200))
                FileHandle.standardError.write(Data(
                    "snapshot: atlas \(step) \(Self.atlasSummary(m))\n".utf8))
            }
        }
        // File › New Anonymous Project.
        if env["VALTZ_SNAPSHOT_NEW_ANONYMOUS"] != nil {
            m.newAnonymousProject()
            try? await Task.sleep(for: .milliseconds(800))
            FileHandle.standardError.write(Data(
                "snapshot: new-anonymous anonymous=\(m.isAnonymous) project=\(m.projectName.replacingOccurrences(of: " ", with: "_")) assets=\(m.assets.count)\n".utf8))
        }
        // A model downloaded at once (DESIGN §3a): it runs beside
        // the work; the task steps print how far it is.
        if let id = env["VALTZ_SNAPSHOT_DOWNLOAD"] {
            m.download(model: id)
            try? await Task.sleep(for: .milliseconds(1500))
            FileHandle.standardError.write(Data(
                "snapshot: download \(id) downloads=\(Self.downloadSummary(m)) options=\(m.modelOptions(for: m.activeModality).map(ModelPicker.label).joined(separator: "|").replacingOccurrences(of: " ", with: "_"))\n".utf8))
        }
        if env["VALTZ_SNAPSHOT_START"] != nil { m.start() }
    }
}
