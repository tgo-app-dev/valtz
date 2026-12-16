import AppKit
import SwiftUI

/// Start's menu -- "Start | v" -- where a BATCH is offered (the Gen
/// screen, a picture): "Batch: - [ n ] +" (1-9), its Seeds and its Mode,
/// a row each; then Start On's places -- This Mac Only always, a fleet's
/// members and split as Edit's menu has them -- each starting the batch
/// there. A batch of more than one runs on this Mac alone. An AppKit
/// menu: a SwiftUI one takes no row of controls.
@MainActor
enum StartMenu {
    /// Start's arrow, where the menu opens (a snapshot run opens it).
    static weak var anchorView: NSView?
    /// The menu open under Start: `view` its arrow, `lead` how far Start's
    /// left edge lies left of it.
    static func pop(_ model: AppModel, from view: NSView,
                    lead: CGFloat = 0) {
        let menu = NSMenu()
        menu.autoenablesItems = false
        // The places, each starting the batch there: elsewhere only one
        // picture at a time.
        var places = model.startDestinations
        if places.isEmpty {
            places = [AppModel.StartDestination(kind: .here)]
        }
        var away: [(NSMenuItem, AppModel.StartDestination)] = []
        let refresh = {
            for (it, d) in away {
                let batch = model.batchCount > 1
                it.isEnabled = d.ready && !batch
                it.attributedTitle = place(d, enabled: it.isEnabled)
                it.toolTip = batch
                    ? String(localized: "A batch runs on this Mac: This Mac Only")
                    : d.ready ? nil : d.why
            }
        }
        let row = NSMenuItem()
        row.view = BatchRow(model: model, changed: refresh)
        menu.addItem(row)
        // Its seeds and its mode, a row each.
        let seeds = NSMenuItem()
        seeds.view = ChoiceRow(
            label: String(localized: "Seeds:"),
            choices: [("increment", String(localized: "Step")),
                      ("random", String(localized: "Random"))],
            chosen: model.batchSeeds,
            help: String(localized: "Step: each picture at the next seed, so any can be made again. Random: each drawn anew")
        ) { model.setBatchSeeds($0) }
        menu.addItem(seeds)
        let mode = NSMenuItem()
        mode.view = ChoiceRow(
            label: String(localized: "Mode:"),
            choices: [("serial", String(localized: "Serial")),
                      ("parallel", String(localized: "Parallel"))],
            chosen: model.batchMode,
            help: String(localized: "Serial: one picture after another, each done as soon as it is. Parallel: all stepped together, every preview moving at once")
        ) { model.setBatchMode($0) }
        menu.addItem(mode)
        menu.addItem(.separator())
        let start = NSMenuItem(title: String(localized: "Start On"),
                               action: nil, keyEquivalent: "")
        start.isEnabled = false
        menu.addItem(start)
        for d in places {
            let title: String
            switch d.kind {
            case .here: title = String(localized: "This Mac Only")
            case .member: title = String(localized: "\(d.name) Only")
            case .split: title = String(localized: "Split with \(d.name)")
            }
            let it = ClosureMenuItem(title: title) {
                // After the menu has gone.
                DispatchQueue.main.async { model.startBatch(on: d) }
            }
            if d.kind == .here {
                it.isEnabled = d.ready
                it.attributedTitle = place(d, enabled: it.isEnabled)
            } else {
                away.append((it, d))
            }
            menu.addItem(it)
        }
        refresh()
        model.startMenuOpen = menu
        // Under the button, centred on it -- Start's whole width, the
        // arrow its last 30 points (`lead` left of the arrow's edge) --
        // or, where the screen has no room for it below (the prompt box
        // at a window's foot), over it: a menu is the screen's, not the
        // window's, but at the screen's edge AppKit scrolls it.
        let centre = -lead + (lead + view.bounds.width) / 2
        let x = centre - menu.size.width / 2
        let h = menu.size.height
        let above = Self.opensAbove(view, height: h + 6)
        let origin: NSPoint
        switch (view.isFlipped, above) {
        case (true, false): origin = NSPoint(x: x, y: view.bounds.height + 6)
        case (false, false): origin = NSPoint(x: x, y: -6)
        case (true, true): origin = NSPoint(x: x, y: -6 - h)
        case (false, true):
            origin = NSPoint(x: x, y: view.bounds.height + 6 + h)
        }
        menu.popUp(positioning: nil, at: origin, in: view)
        model.startMenuOpen = nil
    }
}

extension StartMenu {
    /// Whether a menu `height` tall fits under the view on its screen;
    /// if not, and there is more room over it, it opens over it.
    static func opensAbove(_ view: NSView, height: CGFloat) -> Bool {
        guard let window = view.window,
              let screen = window.screen ?? NSScreen.main else {
            return false
        }
        let r = window.convertToScreen(view.convert(view.bounds, to: nil))
        let room = screen.visibleFrame
        let below = r.minY - room.minY
        let over = room.maxY - r.maxY
        return below < height && over > below
    }

    /// A place's words: the split over Thunderbolt after its glyph, the
    /// others set in as far -- a blank as wide before them. (The menu
    /// draws no item image here: the glyph is in the title.) Coloured as
    /// enabled or not: an attributed title is not greyed by AppKit.
    static func place(_ d: AppModel.StartDestination,
                      enabled: Bool) -> NSAttributedString {
        let title: String
        switch d.kind {
        case .here: title = String(localized: "This Mac Only")
        case .member: title = String(localized: "\(d.name) Only")
        case .split: title = String(localized: "Split with \(d.name)")
        }
        let font = NSFont.menuFont(ofSize: 0)
        let colour: NSColor = enabled ? .labelColor : .disabledControlTextColor
        let cfg = NSImage.SymbolConfiguration(pointSize: font.pointSize,
                                              weight: .regular)
        let glyph = NSImage(systemSymbolName: "bolt.fill",
                            accessibilityDescription: String(
                                localized: "Thunderbolt"))?
            .withSymbolConfiguration(cfg)
        let size = glyph?.size ?? NSSize(width: 10, height: 12)
        let mark = NSTextAttachment()
        if d.kind == .split, let glyph {
            let tinted = NSImage(size: size, flipped: false) { r in
                glyph.draw(in: r)
                colour.set()
                r.fill(using: .sourceAtop)
                return true
            }
            mark.image = tinted
        } else {
            mark.image = NSImage(size: size)
        }
        mark.bounds = NSRect(x: 0, y: font.descender / 2,
                             width: size.width, height: size.height)
        let out = NSMutableAttributedString(attachment: mark)
        out.append(NSAttributedString(
            string: "  " + title,
            attributes: [.font: font, .foregroundColor: colour]))
        return out
    }
}

/// A menu item that runs a closure.
final class ClosureMenuItem: NSMenuItem {
    private let run: () -> Void
    init(title: String, run: @escaping () -> Void) {
        self.run = run
        super.init(title: title, action: #selector(fire), keyEquivalent: "")
        target = self
    }
    required init(coder: NSCoder) { fatalError() }
    @objc private func fire() { run() }
}

/// "Batch: - [ n ] +": how many pictures the next Start makes, 1-9 --
/// stepped or typed (↑ ↓ too).
final class BatchRow: NSView, NSTextFieldDelegate {
    private let model: AppModel
    private let changed: () -> Void
    private let field = NSTextField()
    private let minus = NSButton()
    private let plus = NSButton()

    init(model: AppModel, changed: @escaping () -> Void) {
        self.model = model
        self.changed = changed
        super.init(frame: NSRect(x: 0, y: 0, width: 210, height: 32))
        let name = NSTextField(labelWithString: String(localized: "Batch:"))
        name.font = .menuFont(ofSize: 0)
        name.textColor = .secondaryLabelColor
        name.frame = NSRect(x: 14, y: 8, width: 58, height: 16)
        addSubview(name)
        for (b, symbol, help, sel) in [
            (minus, "minus", String(localized: "One picture fewer"),
             #selector(less)),
            (plus, "plus", String(localized: "One picture more"),
             #selector(more)),
        ] {
            b.bezelStyle = .circular
            b.controlSize = .small
            b.image = NSImage(systemSymbolName: symbol,
                              accessibilityDescription: help)
            b.imagePosition = .imageOnly
            b.toolTip = help
            b.target = self
            b.action = sel
            addSubview(b)
        }
        field.alignment = .center
        field.isBezeled = true
        field.bezelStyle = .roundedBezel
        capsuleShaped(field)
        field.textColor = .labelColor
        field.drawsBackground = true
        field.backgroundColor = .textBackgroundColor
        field.font = .monospacedDigitSystemFont(ofSize: 13, weight: .medium)
        field.delegate = self
        field.toolTip = String(localized: "Pictures in the batch: 1 to 9")
        field.setAccessibilityLabel(String(localized: "Batch size"))
        addSubview(field)
        // Laid by hand, the choices' column of the rows under it.
        minus.frame = NSRect(x: 76, y: 5, width: 24, height: 22)
        field.frame = NSRect(x: 104, y: 5, width: 40, height: 22)
        plus.frame = NSRect(x: 148, y: 5, width: 24, height: 22)
        show()
    }

    required init?(coder: NSCoder) { nil }

    private func show() {
        field.stringValue = String(model.batchCount)
        minus.isEnabled = model.batchCount > 1
        plus.isEnabled = model.batchCount < 9
        changed()
    }

    @objc private func less() {
        model.setBatchCount(model.batchCount - 1)
        show()
    }

    @objc private func more() {
        model.setBatchCount(model.batchCount + 1)
        show()
    }

    func controlTextDidChange(_ obj: Notification) {
        let digits = field.stringValue.filter(\.isNumber)
        if let last = digits.last, let n = Int(String(last)), n >= 1 {
            model.setBatchCount(n)
        }
        show()
    }

    func control(_ control: NSControl, textView: NSTextView,
                 doCommandBy sel: Selector) -> Bool {
        if sel == #selector(NSResponder.moveUp(_:)) {
            more()
            return true
        }
        if sel == #selector(NSResponder.moveDown(_:)) {
            less()
            return true
        }
        return false
    }
}

/// A batch setting's row: its name, then its choices side by side.
final class ChoiceRow: NSView {
    private let values: [String]
    private let picked: (String) -> Void
    private let control: NSSegmentedControl

    init(label: String, choices: [(String, String)], chosen: String,
         help: String, picked: @escaping (String) -> Void) {
        values = choices.map(\.0)
        self.picked = picked
        control = NSSegmentedControl(labels: choices.map(\.1),
                                     trackingMode: .selectOne, target: nil,
                                     action: nil)
        super.init(frame: NSRect(x: 0, y: 0, width: 210, height: 30))
        let name = NSTextField(labelWithString: label)
        name.font = .menuFont(ofSize: 0)
        name.textColor = .secondaryLabelColor
        name.frame = NSRect(x: 14, y: 7, width: 58, height: 16)
        addSubview(name)
        control.controlSize = .small
        capsuleShaped(control)
        control.segmentDistribution = .fillEqually
        control.selectedSegment = values.firstIndex(of: chosen) ?? 0
        control.target = self
        control.action = #selector(changed)
        control.toolTip = help
        control.frame = NSRect(x: 76, y: 4, width: 122, height: 22)
        addSubview(control)
        setAccessibilityLabel(label)
    }

    required init?(coder: NSCoder) { nil }

    @objc private func changed() {
        let i = control.selectedSegment
        if i >= 0 && i < values.count { picked(values[i]) }
    }
}

/// Over Start's arrow: a press opens StartMenu, under the button -- as a
/// menu button's arrow does.
struct StartArrow: NSViewRepresentable {
    let model: AppModel
    /// How far Start's left edge lies left of the arrow's.
    var lead: CGFloat = 0

    final class Catcher: NSView {
        var model: AppModel?
        var lead: CGFloat = 0
        override func hitTest(_ point: NSPoint) -> NSView? {
            frame.contains(point) && model?.canStart == true ? self : nil
        }
        override func mouseDown(with event: NSEvent) {
            guard let model else { return }
            StartMenu.pop(model, from: self, lead: lead)
        }
        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            if window != nil { StartMenu.anchorView = self }
        }
    }

    func makeNSView(context: Context) -> Catcher {
        let v = Catcher()
        v.model = model
        v.lead = lead
        return v
    }

    func updateNSView(_ v: Catcher, context: Context) {
        v.model = model
        v.lead = lead
    }
}
