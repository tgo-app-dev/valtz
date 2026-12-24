import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run's helpers on the App: summaries of the markup and
// its text editor, the markup toolbar's scripted steps.

extension ValtzApp {
    /// The selection's drawings, for the hook's "dsel": the one selected
    /// on the raster (its box), the lifted ones (theirs), the core's
    /// drawing at a point ("x,y").
    @MainActor
    static func drawingSummary(_ m: AppModel, _ arg: String) -> String {
        let mk = m.markup
        func box(_ r: CGRect?) -> String {
            guard let r else { return "-" }
            let x = Int(r.minX), y = Int(r.minY)
            let w = Int(r.width), h = Int(r.height)
            return "\(x),\(y),\(w)x\(h)"
        }
        let lifted: [String] = mk.selection.filter { $0.kind == .drawing }
            .map { box(MarkupRender.box($0)) }
        var at = "-"
        let n: [Double] = arg.split(separator: ",").compactMap { Double($0) }
        let layer: String? = mk.selectionLayer ?? m.markupTargetPreview?.id
        if n.count == 2, let layer, let core = m.core,
           let pid = m.projectId, let pic = m.markupAsset {
            let r = core.layerOp(project: pid,
                                 asset: m.composedTarget(pic.id),
                                 "drawing-at", layer: layer,
                                 extra: ["x": n[0], "y": n[1], "reach": 4])
            let v: [Int] = ["x", "y", "w", "h"].map {
                (r[$0] as? NSNumber)?.intValue ?? -1
            }
            at = "\(v[0]),\(v[1]),\(v[2])x\(v[3])"
        }
        let drawing: String = mk.drawing ? box(mk.drawingBox) : "-"
        let liftedText: String = lifted.isEmpty ? "-"
            : lifted.joined(separator: "+")
        let undo: String = m.document.undo ?? "-"
        let redo: String = m.document.redo ?? "-"
        return "drawing=\(drawing) lifted=\(liftedText) objects=\(mk.selection.count) at=\(at) undo=\(undo) redo=\(redo)"
    }

    /// A suggestion applied, for the hooks: the box's prompt -- enhanced
    /// or not -- the words before it kept (its upstream), the prompts in
    /// Assets, the project's undo.
    @MainActor
    static func appliedSummary(_ m: AppModel) -> String {
        let id: String = m.promptAssetId ?? "-"
        let a: AssetDTO? = m.asset(id: id)
        let up: AssetDTO? = a.flatMap { m.promptUpstream(of: $0) }
        let enhanced: Bool = a?.isEnhancedPrompt ?? false
        let before: String = String((up?.text ?? "-").prefix(60))
        let prompts: Int = m.assets.filter(\.isPrompt).count
        let undo: String = m.document.undo ?? "-"
        return "prompt=\(id) enhanced=\(enhanced) upstream=\(up?.id ?? "-") before=\(before) prompts=\(prompts) undo=\(undo)"
    }

    /// The in-place text editor, as the hooks print it: open, what it
    /// edits, where its words and its object's box are in the window
    /// (points from its top left), the zoom, its first responder.
    @MainActor
    static func editorLine(_ m: AppModel) -> String {
        let e = m.markup.textEditor
        func box(_ r: CGRect?) -> String {
            guard let r else { return "-" }
            return "\(Int(r.minX)),\(Int(r.minY)),\(Int(r.width))x\(Int(r.height))"
        }
        let fr = e.editor.map { $0.window?.firstResponder === $0 } ?? false
        let o = m.markup.selectedWords
        // The object's box as the overlay draws its outline, in the window.
        var drawn: CGRect?
        if let o, let h = m.markupTextHost, let w = h.window {
            let r = h.convert(MarkupRender.bounds(o).applying(h.toView),
                              to: nil)
            drawn = CGRect(x: r.minX, y: w.frame.height - r.maxY,
                           width: r.width, height: r.height)
        }
        return "open=\(e.isOpen) object=\(o.map { "\($0.id):\($0.kind.rawValue)" } ?? "-") "
            + "editor=\(box(e.frameInWindow)) box=\(box(e.boxInWindow)) "
            + "outline=\(box(drawn)) "
            + "keyboard=\(fr) live=\(m.markup.live) "
            + "text=\((e.editor?.string ?? "-").debugDescription)"
    }

    /// Every markup object on the stage with connectors or anchors: its
    /// connectors where they are, its points anchored (`0>o1:c2`), a
    /// line's ends; the connector a point would take now.
    @MainActor
    static func connectorLine(_ m: AppModel) -> String {
        var parts: [String] = []
        for l in m.markupAsset?.layerStack ?? [] {
            for o in l.markup?.objects ?? []
            where !o.connectors.isEmpty || !o.anchors.isEmpty {
                let cs = MarkupRender.connectorPoints(o).map {
                    "\($0.id)@\(Int($0.at.x.rounded())),\(Int($0.at.y.rounded()))"
                }.joined(separator: "+")
                let an = o.anchors.map { "\($0.point)>\($0.to):\($0.connector)" }
                    .joined(separator: "+")
                var ends = ""
                if o.kind == .line {
                    ends = "@\(Int(o.x0.rounded())),\(Int(o.y0.rounded()))-\(Int(o.x1.rounded())),\(Int(o.y1.rounded()))"
                } else if o.kind == .polygon {
                    ends = "@" + MarkupRender.shownPoints(o).map {
                        "\(Int($0.x.rounded())),\(Int($0.y.rounded()))"
                    }.joined(separator: ";")
                }
                parts.append("\(o.id):\(o.kind.rawValue)"
                             + (cs.isEmpty ? "" : ":\(cs)")
                             + (an.isEmpty ? "" : ":\(an)") + ends)
            }
        }
        let hot = m.markup.hotConnector.map { "\($0.object):\($0.connector)" }
            ?? "-"
        let all = (m.markupAsset?.layerStack ?? []).flatMap {
            $0.markup?.objects ?? []
        }
        let words = all.filter { !$0.text.isEmpty }
            .map { "\($0.kind.rawValue):\($0.text.debugDescription)" }
            .joined(separator: ",")
        return "count=\(all.count) words=\(words.isEmpty ? "-" : words) "
            + "objects=\(parts.isEmpty ? "-" : parts.joined(separator: ","))"
            + " hot=\(hot) shown=\(m.markupOverlay.connectors.count)"
            + " undo=\(m.document.undo ?? "-")"
    }

    /// One VALTZ_SNAPSHOT_MARKUP_OPS step, as the toolbar and the
    /// stage's pointer would do it.
    @MainActor
    /// Information's box "X", "Y", "W", "H", "R" (the rotation): its
    /// AppKit field, by the identifier PixelField gives it.
    static func infoField(_ axis: String, in win: NSWindow?,
                          prefix: String = "info-") -> NSTextField? {
        guard let win, let content = win.contentView,
              let root = content.superview,
              let r = InfoFieldFrames.frames[prefix + axis] else {
            return nil
        }
        // Its middle, from the content's top left to the window's points.
        let p = content.convert(NSPoint(x: r.midX,
                                        y: content.isFlipped ? r.midY
                                            : content.bounds.height - r.midY),
                                to: nil)
        var v = root.hitTest(p)
        while let x = v {
            if let f = x as? NSTextField { return f }
            // A field being edited: its field editor's field.
            if let t = x as? NSTextView, let f = t.delegate as? NSTextField {
                return f
            }
            v = x.superview
        }
        return nil
    }

    static func markupStep(_ m: AppModel, _ step: String) async {
        let kv = step.split(separator: "=", maxSplits: 1).map(String.init)
        let arg = kv.count > 1 ? kv[1] : ""
        let mk = m.markup
        func points(_ s: String) -> [CGPoint] {
            s.split(separator: ";").compactMap { p in
                let xy = p.split(separator: ",").compactMap {
                    Double($0.trimmingCharacters(in: .whitespaces))
                }
                return xy.count == 2 ? CGPoint(x: xy[0], y: xy[1]) : nil
            }
        }
        func rgba(_ s: String) -> RGBA? {
            let h = s.hasPrefix("#") ? String(s.dropFirst()) : s
            guard h.count == 8, let v = UInt32(h, radix: 16) else { return nil }
            return RGBA(r: Double(v >> 24 & 0xff) / 255,
                        g: Double(v >> 16 & 0xff) / 255,
                        b: Double(v >> 8 & 0xff) / 255,
                        a: Double(v & 0xff) / 255)
        }
        func pointer(_ phase: MarkupPointer.Phase, _ p: CGPoint,
                     clicks: Int = 1, shift: Bool = false,
                     option: Bool = false) {
            m.markupPointer(MarkupPointer(phase: phase, point: p,
                                          shift: shift, option: option,
                                          clickCount: clicks,
                                          pixelsPerPoint: 1))
        }
        // A colour as the hooks print it: #rrggbbaa.
        func hex(_ c: RGBA?) -> String {
            guard let c else { return "-" }
            return "#" + [c.r, c.g, c.b, c.a].map {
                String(format: "%02x", Int(($0 * 255).rounded()))
            }.joined()
        }
        switch kv[0] {
        // The PATH selected -- or the one the pen is drawing: its points
        // (canvas pixels, `~` smooth), open or closed, and the undo
        // step: "path".
        case "path":
            let o = mk.selection.first { $0.kind == .polygon }
            let pts = o.map(MarkupRender.shownPoints) ?? mk.pen
            let pointsText = pts.enumerated().map { i, p in
                let smooth = o.map { $0.isSmooth(i) }
                    ?? (i < mk.penSmooth.count && mk.penSmooth[i])
                return (smooth ? "~" : "")
                    + String(format: "%.0f,%.0f", p.x, p.y)
            }.joined(separator: ";")
            let b = o.map { MarkupRender.bounds($0) }.map {
                String(format: "%.0f,%.0f,%.0fx%.0f", $0.minX, $0.minY,
                       $0.width, $0.height)
            } ?? "-"
            print("snapshot: path drawing=\(mk.pen.count) selected=\(o?.id ?? "-") open=\(o?.open ?? true) points=\(pointsText.isEmpty ? "-" : pointsText) bounds=\(b) fill=\(hex(o?.fill)) tool=\(mk.tool.rawValue) undo=\(m.document.undo ?? "-")")
        // The pointer leaving the picture -- a real exited event handed to
        // the stage (or a clip's markup view), as its tracking area sends
        // one: "exit". (Its click count read once aborted Valtz.)
        case "exit":
            let target: NSView? = m.markupOnClip
                ? ClipMarkupNSView.shown : CompareCanvas.shown
            if let v = target, let w = v.window,
               let e = NSEvent.enterExitEvent(
                   with: .mouseExited, location: .zero, modifierFlags: [],
                   timestamp: 0, windowNumber: w.windowNumber, context: nil,
                   eventNumber: 0, trackingNumber: 0, userData: nil) {
                v.mouseExited(with: e)
            }
            print("snapshot: exit view=\(target.map { "\(type(of: $0))" } ?? "-") sample=\(mk.sampleAt == nil ? "-" : "shown")")
        // The colours: the toolbar's Color and Fill, the selection's, the
        // eyedropper's sample where it is: "colors".
        case "colors":
            let sel = mk.selection.map {
                "\($0.id):\(hex($0.stroke))/\(hex($0.fill))"
            }.joined(separator: ",")
            print("snapshot: colors edge=\(hex(mk.edge)) fill=\(hex(mk.fill)) selection=\(sel.isEmpty ? "-" : sel) sample=\(hex(mk.sampleColor)) at=\(mk.sampleAt.map { String(format: "%.0f,%.0f", $0.x, $0.y) } ?? "-") tool=\(mk.tool.rawValue)")
        // The magnet (Snap to Guides): "magnet=on|off".
        case "magnet":
            m.snapsToGuides = arg != "off"
            print("snapshot: magnet on=\(m.snapsToGuides)")
        // The selection's DRAWINGS: "dsel" prints the drawing selected on
        // the raster (its box), the lifted ones among the objects (their
        // boxes), and the core's drawing at a point ("dsel=200,400").
        case "dsel":
            print("snapshot: dsel \(arg) " + drawingSummary(m, arg))
        // Information's position and size typed: "frame=x,y,w,h" (the
        // stage's pixels); "where" prints the selection's frame.
        // Information's frame typed ("frame=x,y,w,h"), its signed size
        // ("wh=-600," flips across, ",-300" down) and its rotation
        // ("turn=30"); each printing the frame as Information shows it,
        // signed, with the turn, and the outline's corners on the canvas.
        case "frame", "where", "wh", "turn":
            let n = arg.split(separator: ",").compactMap { Double($0) }
            if kv[0] == "frame", n.count == 4 {
                m.setSelectionFrame(CGRect(x: n[0], y: n[1], width: n[2],
                                           height: n[3]))
            }
            if kv[0] == "wh" {
                let p = arg.split(separator: ",", omittingEmptySubsequences:
                                    false).map { Double($0) }
                m.setSelectionSize(width: p.first ?? nil,
                                   height: p.count > 1 ? p[1] : nil)
            }
            if kv[0] == "turn", let d = Double(arg) {
                m.setSelectionRotation(d)
            }
            let fl = m.selectionFlipped
            let f = m.selectionFrame.map {
                String(format: "%.1f,%.1f,%.1fx%.1f", $0.minX, $0.minY,
                       $0.width * (fl.x ? -1 : 1),
                       $0.height * (fl.y ? -1 : 1))
            } ?? "-"
            let turn = m.selectionRotation.map { String(format: "%.1f", $0) }
                ?? "mixed"
            let shown = mk.selection.map { o in
                MarkupRender.handles(o).map {
                    String(format: "%.0f,%.0f", $0.x, $0.y)
                }.joined(separator: ";")
            }.joined(separator: "|")
            print("snapshot: \(kv[0]) \(arg) selection=\(f) turn=\(turn) handles=\(shown) objects=\(mk.selection.count) undo=\(m.document.undo ?? "-")")
        // Information's boxes and wheels as a hand works them: "ifield=W"
        // (X, Y, W, H, R the rotation) its box clicked into -- focused,
        // its words selected -- "itype=300" typed there, "ienter" Return,
        // "iundo" ⌘Z (the Edit menu's), "iblur" a click away; "jog=w:40"
        // a wheel (x, y, w, h, r) dragged 40 points, then let go;
        // "aspect=on|off" the lock -- each printing the selection's frame
        // and turn, each box's words, the focus, the undo's next.
        case "ifield", "itype", "ienter", "iundo", "iblur", "jog", "aspect":
            let win = m.editorWindow ?? NSApp.windows.first { $0.isVisible }
            switch kv[0] {
            case "ifield":
                if let f = Self.infoField(arg, in: win) {
                    win?.makeFirstResponder(f)
                    f.currentEditor()?.selectAll(nil)
                }
            case "itype":
                (win?.firstResponder as? NSTextView)?.insertText(
                    arg, replacementRange: NSRange(location: NSNotFound,
                                                   length: 0))
            case "ienter":
                (win?.firstResponder as? NSTextView)?.insertNewline(nil)
            case "iundo":
                m.refreshTextUndo()
                m.undoAny()
            case "iblur":
                win?.makeFirstResponder(nil)
            case "aspect":
                m.selectionAspectLocked = arg != "off"
            default:
                let p = arg.split(separator: ":")
                let jog: AppModel.SelectionJog? = switch p.first ?? "" {
                case "x": .x
                case "y": .y
                case "w": .width
                case "h": .height
                case "r": .rotation
                default: nil
                }
                if let jog, p.count > 1, let n = Int(p[1]) {
                    for _ in 0..<abs(n) {
                        m.jogSelection(jog, by: n < 0 ? -1 : 1)
                    }
                    m.endSelectionJog()
                }
            }
            let fl = m.selectionFlipped
            let f = m.selectionFrame.map {
                String(format: "%.1f,%.1f,%.1fx%.1f", $0.minX, $0.minY,
                       $0.width * (fl.x ? -1 : 1),
                       $0.height * (fl.y ? -1 : 1))
            } ?? "-"
            let boxes = ["X", "Y", "W", "H", "R"].map {
                "\($0)=\(Self.infoField($0, in: win)?.stringValue ?? "?")"
            }.joined(separator: ",")
            let focus = (win?.firstResponder as? NSTextView).flatMap {
                ($0.delegate as? NSTextField)?.accessibilityIdentifier()
            } ?? "-"
            print("snapshot: info \(kv[0]) \(arg) selection=\(f) turn=\(m.selectionRotation.map { String(format: "%.1f", $0) } ?? "mixed") boxes=\(boxes) focus=\(focus) aspect=\(m.selectionAspectLocked) live=\(mk.live) undo=\(m.document.undo ?? "-")")
        case "tool":
            if let t = MarkupTool(rawValue: arg) {
                mk.tool = t
                m.markupToolChanged()
            }
        case "size": mk.radius = Double(arg) ?? mk.radius
        case "soft": mk.softness = Double(arg) ?? mk.softness
        case "width":
            let w = Double(arg) ?? mk.width
            mk.width = w
            m.editSelection { if $0.kind != .text { $0.width = w } }
        case "color":
            if let c = rgba(arg) {
                mk.edge = c
                m.editSelection { $0.stroke = c }
            }
        case "fill":
            if let c = rgba(arg) {
                mk.fill = c
                m.editSelection {
                    if $0.kind == .rect || $0.kind == .ellipse { $0.fill = c }
                }
            }
        case "font":
            // "Family,48,bold,italic,underline"
            let p = arg.split(separator: ",").map(String.init)
            var f = mk.font
            if let fam = p.first, !fam.isEmpty { f.family = fam }
            if p.count > 1, let s = Double(p[1]) { f.size = s }
            f.bold = p.contains("bold")
            f.italic = p.contains("italic")
            f.underline = p.contains("underline")
            mk.font = f
            m.editSelection { if $0.kind == .text { $0.font = f } }
        // A text box's alignment and line spacing, as the toolbar sets
        // them: "align=center", "spacing=1.5".
        case "align":
            mk.align = arg
            m.editSelection {
                if $0.kind == .text { $0.align = arg == "left" ? nil : arg }
            }
        case "spacing":
            let v = min(3, max(1, Double(arg) ?? 1))
            mk.lineSpacing = v
            m.editSelection {
                if $0.kind == .text { $0.lineSpacing = v == 1 ? nil : v }
            }
        // The selection's line style and arrowheads, as Information's
        // pop-ups set them: "dash=dashed|dotted|solid",
        // "arrows=start|end|both|none".
        case "dash":
            m.setSelectionDash(arg == "solid" ? nil : arg)
        case "arrows":
            m.setSelectionArrows(arg == "none" ? nil : arg)
        // Effects, as the Effects panel sets them: "shadow=off",
        // "shadow=#rrggbbaa,blur,dx,dy", "glow=off", "glow=#rrggbbaa,radius".
        // The Effects panel opened, as its button opens it.
        case "effects":
            mk.effectsOpen = arg != "close"
        // ARRANGE, as its panel does: "arrange=to-top" (up, down,
        // to-bottom, left, center, right, top, middle, bottom,
        // distribute-h, distribute-v), or "open" / "close" the panel;
        // prints what it could do, the layer's order and where the
        // selected objects are.
        case "arrange":
            if arg == "open" || arg == "close" {
                mk.arrangeOpen = arg == "open"
                return
            }
            guard let how = MarkupArrange(rawValue: arg) else { return }
            let can = MarkupArrange.allCases.filter { m.markupCanArrange($0) }
            m.arrangeSelection(how)
            let layer = mk.selectionLayer
            let objects = m.markupAsset?.layerStack
                .first { $0.id == layer }?.markup?.objects ?? []
            let at = mk.selection.map { o in
                let b = MarkupRender.bounds(o)
                return String(format: "%@@%.0f,%.0f", o.id, b.minX, b.minY)
            }
            print("snapshot: arrange \(arg) can=\(can.map(\.rawValue).joined(separator: ",")) order=\(objects.map(\.id).joined(separator: ",")) selected=\(at.joined(separator: ";")) undo=\(m.undoMenuTitle.replacingOccurrences(of: " ", with: "_"))")
        // A GRADIENT, as its editor sets it: "gradient=linear|radial|none"
        // (or "open" / "close" the editor); "stops=#rrggbbaa@0;#..@1" its
        // colours; "stop=add:0.5", "stop=move:1:0.3", "stop=remove:1",
        // "stop=color:1:#rrggbbaa"; "gradfrom=u,v" / "gradto=u,v" its
        // ends in the box's units (as dragged on the picture).
        case "gradient":
            switch arg {
            case "open": mk.gradientOpen = true
            case "close": mk.gradientOpen = false
            default:
                let kind = MarkupGradient.Kind(rawValue: arg)
                m.setMarkupGradient(kind.map { k in
                    m.markupGradient.map {
                        MarkupGradient(kind: k, stops: $0.stops)
                    } ?? AppModel.newGradient(k, from: m.markupGradientBase)
                })
            }
        case "stops":
            guard var g = m.markupGradient else { return }
            g.stops = arg.split(separator: ";").compactMap { st in
                let p = st.split(separator: "@").map(String.init)
                guard p.count == 2, let c = rgba(p[0]),
                      let at = Double(p[1]) else { return nil }
                return MarkupGradient.Stop(at: at, color: c)
            }
            if g.stops.count >= 2 { m.setMarkupGradient(g) }
        case "stop":
            guard var g = m.markupGradient else { return }
            let p = arg.split(separator: ":").map(String.init)
            let i = p.count > 1 ? Int(p[1]) ?? 0 : 0
            switch p.first ?? "" {
            case "add":
                let t = Double(p.count > 1 ? p[1] : "0.5") ?? 0.5
                g.stops.append(.init(at: t, color: g.color(at: t)))
            case "move" where i < g.stops.count && p.count > 2:
                g.stops[i].at = min(1, max(0, Double(p[2]) ?? 0))
            case "remove" where i < g.stops.count && g.stops.count > 2:
                g.stops.remove(at: i)
            case "color" where i < g.stops.count && p.count > 2:
                if let c = rgba(p[2]) { g.stops[i].color = c }
            default: return
            }
            m.setMarkupGradient(g)
        case "gradfrom", "gradto":
            let v = arg.split(separator: ",").compactMap { Double($0) }
            guard var g = m.markupGradient, v.count == 2 else { return }
            if kv[0] == "gradfrom" {
                g.from = CGPoint(x: v[0], y: v[1])
            } else {
                g.to = CGPoint(x: v[0], y: v[1])
            }
            m.setMarkupGradient(g)
        case "shadow", "glow":
            let kind: MarkupEffect.Kind = kv[0] == "glow" ? .glow : .shadow
            let p = arg.split(separator: ",").map(String.init)
            var fx = (mk.selection.first?.effects ?? mk.effects)
                .filter { $0.kind != kind }
            if arg != "off", let c = p.first.flatMap(rgba) {
                let n = p.dropFirst().compactMap { Double($0) }
                fx.append(kind == .glow
                    ? MarkupEffect(kind: .glow, color: c,
                                   radius: n.first ?? 12)
                    : MarkupEffect(kind: .shadow, color: c,
                                   blur: n.first ?? 8,
                                   dx: n.count > 1 ? n[1] : 4,
                                   dy: n.count > 2 ? n[2] : 4))
            }
            fx = fx.filter { $0.kind == .glow } + fx.filter { $0.kind != .glow }
            mk.effects = fx
            m.editSelection { $0.effects = fx }
        // A long stroke as a hand draws it: "scribble=W,H,N" -- N points
        // zigzagging over W x H canvas pixels, one every 8 ms (120 Hz);
        // prints the overlay's draws, how late the stroke ran, and what
        // its release took until the picture painted with it was shown.
        case "scribble":
            let a = arg.split(separator: ",").compactMap { Double($0) }
            guard a.count == 3 else { return }
            let (w, h, n) = (a[0], a[1], Int(a[2]))
            func at(_ i: Int) -> CGPoint {
                let t = Double(i) / Double(max(1, n - 1))
                let rows = 8.0
                let y = h * 0.1 + h * 0.8 * t
                let x = w * 0.1 + w * 0.8 *
                    abs((t * rows).truncatingRemainder(dividingBy: 2) - 1)
                return CGPoint(x: x, y: y)
            }
            MarkupOverlayView.drawn = (0, 0, 0)
            let start = CFAbsoluteTimeGetCurrent()
            pointer(.down, at(0))
            var late = 0.0
            for i in 1..<n {
                let due = start + Double(i) * 0.008
                let now = CFAbsoluteTimeGetCurrent()
                late = max(late, now - due)
                if due > now {
                    try? await Task.sleep(for: .seconds(due - now))
                }
                pointer(.drag, at(i))
            }
            let drawing = CFAbsoluteTimeGetCurrent() - start
            let d = MarkupOverlayView.drawn
            let up0 = CFAbsoluteTimeGetCurrent()
            pointer(.up, at(n - 1))
            let upSync = CFAbsoluteTimeGetCurrent() - up0
            for _ in 0..<600 where !mk.stroke.isEmpty || !mk.pending.isEmpty {
                try? await Task.sleep(for: .milliseconds(10))
            }
            let shown = CFAbsoluteTimeGetCurrent() - up0
            print(String(format: "snapshot: scribble points=%d took=%.2fs "
                         + "(ideal %.2fs) late=%.0fms draws=%d "
                         + "drawMean=%.1fms drawMax=%.1fms upSync=%.0fms "
                         + "shown=%.0fms", n, drawing,
                         Double(n - 1) * 0.008, late * 1000, d.count,
                         d.count > 0 ? d.total / Double(d.count) * 1000 : 0,
                         d.longest * 1000, upSync * 1000, shown * 1000))
        case "drag", "sdrag":
            let ps = points(arg)
            guard let first = ps.first else { return }
            pointer(.down, first)
            for p in ps.dropFirst() {
                pointer(.drag, p, shift: kv[0] == "sdrag")
            }
            pointer(.up, ps.last!)
            // Refused (a locked layer): the banner says why.
            if let b = m.banner { print("snapshot: drag banner=\(b)") }
        case "click", "dclick", "sclick", "aclick":
            // aclick: with ⌥ (the pen's corner, the eyedropper's Fill).
            if let p = points(arg).first {
                let n = kv[0] == "dclick" ? 2 : 1
                pointer(.down, p, clicks: n, shift: kv[0] == "sclick",
                        option: kv[0] == "aclick")
                pointer(.up, p, clicks: n, shift: kv[0] == "sclick",
                        option: kv[0] == "aclick")
            }
        case "key":
            m.markupKey(arg == "delete" ? .delete
                        : arg == "enter" ? .enter : .escape)
        // The pointer moved with no button down (a polygon's next edge).
        case "hover":
            if let p = points(arg).first { pointer(.hover, p) }
        // A key pressed as the keyboard would -- through the app's event
        // path, its monitors included: "[" "]" "{" (⇧[) "}" (⇧]).
        case "press":
            // "⌘]" (⌘[ ⌘} ⌘{): with ⌘, as the Arrange menu's keys.
            let command = arg.hasPrefix("⌘")
            let key = command ? String(arg.dropFirst()) : arg
            let shift = key == "{" || key == "}"
            // A tool's letter (v b e l r c) at its own key; [ ] { } theirs.
            let tool = MarkupTool.allCases.first {
                $0.key.map { String($0) } == key }
            let code: UInt16 = tool?.keyCode
                ?? (key == "d" ? 2 : key == "x" ? MarkupTool.swapKeyCode
                    : key == "[" || key == "{" ? 33 : 30)
            var flags: NSEvent.ModifierFlags = shift ? [.shift] : []
            if command { flags.insert(.command) }
            var viaMenu = "-"
            // The menu items with that key: their titles, enabled or not.
            func items(_ menu: NSMenu?) -> [NSMenuItem] {
                (menu?.items ?? []).flatMap { [$0] + items($0.submenu) }
            }
            let matching = command ? items(NSApp.mainMenu).filter {
                $0.keyEquivalent == key
                    && $0.keyEquivalentModifierMask.contains(.command)
            }.map { "\($0.title):\($0.isEnabled ? "on" : "off")" }
                .joined(separator: ",") : "-"
            if let w = m.editorWindow,
               let e = NSEvent.keyEvent(
                   with: .keyDown, location: .zero,
                   modifierFlags: flags, timestamp: 0,
                   windowNumber: w.windowNumber, context: nil,
                   characters: key, charactersIgnoringModifiers: key,
                   isARepeat: false, keyCode: code) {
                // ⌘D is posted all the same: the window's key monitor
                // takes it before any menu, as a real key's.
                if command && !NSApp.isActive && key != "d" {
                    // An app not in front has no key window: its menu's
                    // keys are matched as AppKit would match them.
                    viaMenu = "\(NSApp.mainMenu?.performKeyEquivalent(with: e) ?? false)"
                } else {
                    NSApp.postEvent(e, atStart: false)
                }
            }
            try? await Task.sleep(for: .milliseconds(150))
            let fr = m.editorWindow?.firstResponder.map {
                String(describing: type(of: $0))
            } ?? "-"
            let layer = mk.selectionLayer
            let order = (m.markupAsset?.layerStack.first { $0.id == layer }?
                .markup?.objects ?? []).map(\.id).joined(separator: ",")
            print("snapshot: press \(arg) tool=\(mk.tool.rawValue) radius=\(mk.radius) softness=\(mk.softness) focus=\(fr) order=\(order.isEmpty ? "-" : order) active=\(NSApp.isActive) menu=\(viaMenu) items=\(matching.isEmpty ? "-" : matching.replacingOccurrences(of: " ", with: "_")) selected=\(mk.selection.count)\(mk.drawing ? "+drawing" : "")")
        // The project's undo and redo (the text window's are "undo",
        // "redo"): printing what stays selected.
        case "pundo", "predo":
            let before = mk.selection.count
            if kv[0] == "pundo" { m.undoProject() } else { m.redoProject() }
            try? await Task.sleep(for: .milliseconds(300))
            print("snapshot: \(kv[0]) layers=\(m.markupAsset?.layerStack.map { "\($0.id.isEmpty ? "0" : $0.id)\($0.visible ? "" : "-hidden")" }.joined(separator: ",") ?? "-") selected=\(before)>\(mk.selection.count)\(mk.drawing ? "+drawing" : "")")
        // The toolbar's Deselect, beside Select (what ⌘D does).
        case "deselect":
            let can = m.markupCanDeselect
            m.deselectMarkup()
            print("snapshot: deselect can=\(can) selected=\(mk.selection.count)\(mk.drawing ? "+drawing" : "") canNow=\(m.markupCanDeselect)")
        // A layer LOCKED ("lock=1"; "0", "sel" as hide's), as its lock
        // does -- "unlock=1" unlocked: its state, the selection, and what
        // the banner says.
        case "lock", "unlock":
            let id = arg == "sel" ? mk.selectionLayer ?? ""
                : arg == "0" ? "" : arg
            let before: Int = mk.selection.count
            m.setLayerLocked(id, kv[0] == "lock")
            try? await Task.sleep(for: .milliseconds(300))
            let locked: Bool = m.isLayerLocked(id)
            let banner: String = m.banner ?? "-"
            print("snapshot: \(kv[0]) layer=\(arg) locked=\(locked) selected=\(before)>\(mk.selection.count) undo=\(m.document.undo ?? "-") banner=\(banner)")
        // A layer hidden ("hide=1"; layer 0 "0"; "sel" the selection's),
        // as its eye does -- "show=1" shown again.
        case "hide", "show":
            let id = arg == "sel" ? mk.selectionLayer ?? ""
                : arg == "0" ? "" : arg
            let before = mk.selection.count
            m.setLayerVisible(id, kv[0] == "show")
            try? await Task.sleep(for: .milliseconds(300))
            let l = m.markupAsset?.layerStack.first { $0.id == id }
            print("snapshot: \(kv[0]) layer=\(arg) visible=\(l?.visible ?? false) selected=\(before)>\(mk.selection.count)\(mk.drawing ? "+drawing" : "") selectionLayer=\(mk.selectionLayer.map { $0.isEmpty ? "0" : $0 } ?? "-")")
        // The pointer over a canvas pixel, its outline drawn; "zoom=2"
        // the stage zoomed by as much first. Prints the outline's radius
        // in points against the brush's in pixels.
        case "zoom":
            if m.markupOnClip {
                ClipZoomView.shown?.zoom(by: CGFloat(Double(arg) ?? 1))
            } else {
                CompareCanvas.shown?.zoom(by: CGFloat(Double(arg) ?? 1))
            }
        // (Named apart from "hover" -- the model's pointer -- above, which
        // took both: the canvas's own hover never ran.)
        case "outline":
            if let p = points(arg).first, m.markupOnClip,
               let c = ClipMarkupNSView.shown {
                let r = c.hover(atCanvas: p)
                print("snapshot: brush-outline \(arg) brush=\(mk.radius) ring=\(r)")
            } else if let p = points(arg).first, let c = CompareCanvas.shown {
                let r = c.hover(atCanvas: p)
                print("snapshot: brush-outline \(arg) brush=\(mk.radius) ring=\(r) "
                      + "band=\(m.stageDragReady)")
            }
        // The stage's drag band armed (on) or not, as its hover leaves it
        // -- "band=on" then a hover= inside the picture: the canvas lets
        // it go (CompareCanvas.onPointerOver).
        case "band":
            m.stageDragReady = arg != "off"
            print("snapshot: band \(arg) ready=\(m.stageDragReady) "
                  + "canDrag=\(m.canDragStage)")
        // A clip's player put at a frame: markup is drawn there.
        case "seek":
            m.timelineSeek(Int(arg) ?? 0)
            try? await Task.sleep(for: .milliseconds(500))
            print("snapshot: markup-seek frame=\(m.videoFrame) "
                  + "onClip=\(m.markupOnClip) ready=\(m.markupReady)")
        // The timeline in the prompt's place, or the prompt back
        // ("timeline=open|close"): markup drawn with it open.
        case "timeline":
            m.showTimeline(arg != "close")
            try? await Task.sleep(for: .milliseconds(900))
            print("snapshot: markup-timeline open=\(m.timelineOpen) "
                  + "view=\(ClipMarkupNSView.shown != nil) "
                  + "onClip=\(m.markupOnClip) ready=\(m.markupReady)")
        // A drag posted to the window over a clip's markup view, from
        // canvas pixels through its own mapping ("vdrag=10,10;200,120").
        case "vdrag":
            let ps = points(arg)
            if ps.count >= 2, let v = ClipMarkupNSView.shown,
               let a = v.windowPoint(canvas: ps[0]),
               let b = v.windowPoint(canvas: ps[ps.count - 1]) {
                await AppDelegate.postDrag(from: (a.x, a.y), to: (b.x, b.y))
            }
            print("snapshot: markup-vdrag \(arg) view=\(ClipMarkupNSView.shown != nil) "
                  + "selected=\(mk.selection.map { "\($0.kind.rawValue)@\(Int($0.x0)),\(Int($0.y0))-\(Int($0.x1)),\(Int($0.y1))" })")
        case "text":
            m.editSelection { if $0.kind == .text { $0.text = arg } }
        // Markup objects cut, copied and pasted, as the Edit menu does on
        // the stage.
        case "ocut", "ocopy", "opaste":
            let k: MarkupKey = kv[0] == "ocut" ? .cut
                : kv[0] == "ocopy" ? .copy : .paste
            let can = m.markupCan(k)
            m.markupKey(k)
            print("snapshot: objects \(kv[0]) can=\(can) "
                  + "selected=\(mk.selection.map(\.kind.rawValue)) "
                  + "at=\(mk.selection.map { "\(Int($0.x0)),\(Int($0.y0))" })")
        // The words typed IN PLACE: the editor opened on the selected
        // text or shape, typed into ("\n" a line), a range selected, the
        // Edit menu's commands -- as the menu sends them, to the key
        // window's text -- and the window drawn to <snapshot>-text.png.
        case "edit":
            m.editMarkupText()
            try? await Task.sleep(for: .milliseconds(300))
            print("snapshot: text-editor edit \(Self.editorLine(m))")
        // The editor as it is now; Escape pressed in it, as the keyboard
        // sends it (the editing ended, its words kept).
        case "editor":
            print("snapshot: text-editor now \(Self.editorLine(m))")
        case "esc":
            if let tv = mk.textEditor.editor, let w = tv.window,
               let e = NSEvent.keyEvent(
                   with: .keyDown, location: .zero, modifierFlags: [],
                   timestamp: 0, windowNumber: w.windowNumber, context: nil,
                   characters: "\u{1b}", charactersIgnoringModifiers: "\u{1b}",
                   isARepeat: false, keyCode: 53) {
                tv.keyDown(with: e)
            }
            try? await Task.sleep(for: .milliseconds(100))
            print("snapshot: text-editor esc \(Self.editorLine(m)) "
                  + "words=\(mk.selection.map { $0.text.debugDescription })")
        // CONNECTORS: the selection's defaults added or taken off (the
        // toolbar's), and each object's connectors and anchors printed.
        case "connectors":
            m.setSelectionConnectors(add: arg != "remove")
            print("snapshot: connectors \(arg) \(Self.connectorLine(m))")
        case "conn":
            print("snapshot: conn \(Self.connectorLine(m))")
        // A colour well clicked through the app's event queue -- the
        // toolbar's Color or Fill, by place ("colorwell=0") -- and where
        // the colour panel then is beside it.
        case "colorwell":
            guard let w = m.editorWindow, let root = w.contentView else { break }
            func wells(_ v: NSView) -> [NSColorWell] {
                (v as? NSColorWell).map { [$0] } ?? v.subviews.flatMap(wells)
            }
            let all = wells(root).filter { !$0.isHiddenOrHasHiddenAncestor }
                .sorted { $0.convert($0.bounds, to: nil).minX
                          < $1.convert($1.bounds, to: nil).minX }
            guard let i = Int(arg), all.indices.contains(i) else {
                print("snapshot: colorwell \(arg) wells=\(all.count) none")
                break
            }
            let well = all[i]
            let at = well.convert(NSPoint(x: well.bounds.midX,
                                          y: well.bounds.midY), to: nil)
            for type in [NSEvent.EventType.leftMouseDown, .leftMouseUp] {
                if let e = NSEvent.mouseEvent(
                    with: type, location: at, modifierFlags: [],
                    timestamp: ProcessInfo.processInfo.systemUptime,
                    windowNumber: w.windowNumber, context: nil,
                    eventNumber: 0, clickCount: 1, pressure: 1) {
                    NSApp.postEvent(e, atStart: false)
                }
            }
            try? await Task.sleep(for: .milliseconds(600))
            let panel = NSColorPanel.shared
            let wf = w.convertToScreen(well.convert(well.bounds, to: nil))
            let pf = panel.frame
            let gap = pf.maxY <= wf.minY ? wf.minY - pf.maxY
                : pf.minY >= wf.maxY ? pf.minY - wf.maxY : -1
            func box(_ r: CGRect) -> String {
                "\(Int(r.minX)),\(Int(r.minY)),\(Int(r.width))x\(Int(r.height))"
            }
            print("snapshot: colorwell \(i) class=\(type(of: well)) "
                  + "active=\(well.isActive) visible=\(panel.isVisible) "
                  + "well=\(box(wf)) panel=\(box(pf)) gap=\(Int(gap)) "
                  + "placed=\(ColorPanelPlacer.last != nil)")
        case "type", "sel", "cut", "copy", "paste", "undo", "redo",
             "selall", "panel":
            let tp = mk.textEditor
            guard let tv = tp.editor, tp.isOpen else {
                print("snapshot: text-editor closed for \(kv[0]) "
                      + "active=\(NSApp.isActive)")
                return
            }
            let key = NSApp.keyWindow === tv.window
            switch kv[0] {
            case "type":
                tv.insertText(arg.replacingOccurrences(of: "\\n", with: "\n"),
                              replacementRange: tv.selectedRange())
            case "sel":
                let r = arg.split(separator: ",").compactMap { Int($0) }
                if r.count == 2 {
                    tv.setSelectedRange(NSRange(location: r[0], length: r[1]))
                }
            case "selall": tv.selectAll(nil)
            case "cut", "copy", "paste":
                let sel = Selector(kv[0] + ":")
                if !(key && NSApp.sendAction(sel, to: nil, from: nil)) {
                    tv.perform(sel, with: nil)
                }
            case "undo":
                if key { m.undoAny() } else { tv.undoManager?.undo() }
            case "redo":
                if key { m.redoAny() } else { tv.undoManager?.redo() }
            default:
                if let w = tv.window, let v = w.contentView?.superview,
                   let rep = v.bitmapImageRepForCachingDisplay(in: v.bounds) {
                    v.cacheDisplay(in: v.bounds, to: rep)
                    let out = ProcessInfo.processInfo
                        .environment["VALTZ_SNAPSHOT"].map {
                            ($0 as NSString).deletingPathExtension + "-text.png"
                        } ?? arg
                    try? rep.representation(using: .png, properties: [:])?
                        .write(to: URL(fileURLWithPath: out))
                }
            }
            // An event through the app: the undo group a step opened ends
            // with it, as with each key typed.
            if let ev = NSEvent.otherEvent(
                with: .applicationDefined, location: .zero, modifierFlags: [],
                timestamp: 0, windowNumber: 0, context: nil, subtype: 0,
                data1: 0, data2: 0) {
                NSApp.postEvent(ev, atStart: false)
            }
            try? await Task.sleep(for: .milliseconds(50))
            let words = m.markup.selectedWords?.text ?? "-"
            print("snapshot: text-editor \(kv[0]) key=\(key) "
                  + "undoLevel=\(tv.undoManager?.groupingLevel ?? -1) "
                  + "editor=\(tv.string.debugDescription) "
                  + "object=\(words.debugDescription) "
                  + "selection=\(NSStringFromRange(tv.selectedRange())) "
                  + "pasteboard=\((NSPasteboard.general.string(forType: .string) ?? "-").debugDescription)")
        case "pixels":
            m.materializeSelection()
        case "layers":
            let ids = arg.split(separator: ",", omittingEmptySubsequences: false)
                .map { AppDelegate.layerId(String($0)) }
            if let first = ids.first { m.selectLayer(first) }
            for id in ids.dropFirst() { m.toggleLayerSelection(id) }
        case "merge":
            m.mergeSelectedLayers()
        case "mask", "unmask":
            m.setLayerMask(AppDelegate.layerId(arg), kv[0] == "mask")
        case "add":
            m.addLayer()
        case "close":
            m.markupOpen = false
        default:
            break
        }
    }

    /// RENDER AGAIN (DESIGN §4t) as its sheet sends it -- ["renderagain",
    /// "<id|newest>", "WxH", "<seconds>", "new"?] -- waited for, said.
    @MainActor
    static func snapshotRenderAgain(_ m: AppModel, _ p: [String]) async {
        let arg = p.count > 1 ? p[1] : "newest"
        let a = arg == "newest"
            ? m.assets.filter(\.isProgramDrawing)
                .max(by: { $0.created < $1.created })
            : m.asset(id: arg)
        guard let a else {
            print("snapshot: render-again none")
            return
        }
        m.openRenderAgain(a)
        guard var f = m.renderAgain else { return }
        let wh = (p.count > 2 ? p[2] : "").split(separator: "x")
            .compactMap { Int($0) }
        if wh.count == 2 { f.width = wh[0]; f.height = wh[1] }
        if p.count > 3 { f.seconds = Double(p[3]) ?? 0 }
        f.sameSeed = !(p.count > 4 && p[4] == "new")
        m.renderAgain(f)
        let job = m.generationJob ?? "-"
        for _ in 0..<240 {
            try? await Task.sleep(for: .milliseconds(250))
            if m.jobs[job]?.live != true { break }
        }
        try? await Task.sleep(for: .milliseconds(600))
        let again = m.asset(id: a.id)
        print("snapshot: render-again \(a.name.replacingOccurrences(of: " ", with: "_")) job=\(job) state=\(m.jobs[job]?.state ?? "-") head=\(again?.head ?? 0) size=\(again?.recipe?.params?.width ?? 0)x\(again?.recipe?.params?.height ?? 0) frames=\(again?.recipe?.params?.frames ?? 0) viewed=\(m.viewedAsset.flatMap { m.asset(id: $0)?.name.replacingOccurrences(of: " ", with: "_") } ?? "-")")
    }

    /// Dev aid: a mouse click, sent to `window`, on the first control in
    /// `root` that takes one -- and whether a menu began tracking.
    @MainActor
    static func clickFirstControl(in root: NSView, window: NSWindow) {
        func find(_ v: NSView) -> NSView? {
            if v is NSPopUpButton || v is NSButton
                || String(describing: type(of: v)) == "_FocusRingView" {
                return v
            }
            for s in v.subviews { if let hit = find(s) { return hit } }
            return nil
        }
        func tree(_ v: NSView, _ d: Int) -> String {
            String(repeating: " ", count: d) + String(describing: type(of: v))
                + " \(v.frame)\n" + v.subviews.map { tree($0, d + 1) }.joined()
        }
        FileHandle.standardError.write(Data("snapshot: accessory\n\(tree(root, 1))".utf8))
        // Where to click: a control found, else the accessory's left
        // third, where the menu is.
        let target = find(root)
        let local = target.map { NSPoint(x: $0.bounds.midX, y: $0.bounds.midY) }
            ?? NSPoint(x: root.bounds.width * 0.55, y: root.bounds.maxY - 22)
        let inWindow = (target ?? root).convert(local, to: nil)
        final class Seen: @unchecked Sendable { var menu: NSMenu? }
        let seen = Seen()
        let obs = NotificationCenter.default.addObserver(
            forName: NSMenu.didBeginTrackingNotification, object: nil,
            queue: nil) { note in
            seen.menu = note.object as? NSMenu
            // Closed again a moment later, from the run loop.
            let t = Timer(timeInterval: 0.5, repeats: false) { _ in
                seen.menu?.cancelTracking()
            }
            RunLoop.main.add(t, forMode: .common)
        }
        for type in [NSEvent.EventType.leftMouseDown, .leftMouseUp] {
            if let e = NSEvent.mouseEvent(
                with: type, location: inWindow, modifierFlags: [],
                timestamp: ProcessInfo.processInfo.systemUptime,
                windowNumber: window.windowNumber, context: nil,
                eventNumber: 0, clickCount: 1, pressure: 1) {
                window.sendEvent(e)
            }
        }
        NotificationCenter.default.removeObserver(obs)
        FileHandle.standardError.write(Data(
            "snapshot: clicked \(target.map { String(describing: type(of: $0)) } ?? "the accessory") at \(inWindow): menu \(seen.menu != nil ? "opened" : "did NOT open")\n".utf8))
    }

    /// `body` run by the main run loop itself, not from a task: a modal
    /// panel opened from a task holds the main queue until it closes.
    static func fromRunLoop(_ body: @escaping @MainActor () -> Void) {
        CFRunLoopPerformBlock(CFRunLoopGetMain(),
                              CFRunLoopMode.commonModes.rawValue) {
            MainActor.assumeIsolated { body() }
        }
        CFRunLoopWakeUp(CFRunLoopGetMain())
    }
}
