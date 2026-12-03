import AppKit
import SwiftUI

/// The Log view's rows: what the engine (vpipe) and Valtz report, read
/// from the core's log (Controller::log_since) while the view is on
/// screen, the newest 16 384 kept -- a log that runs on does not grow
/// without end, nor slow the window.
@MainActor @Observable
final class LogState {
    static let capacity = 16_384

    private(set) var rows: [LogRow] = []
    /// The text's size, in points (11 by default), kept between launches
    /// -- except by a scripted snapshot run.
    var fontSize: Double = LogState.storedFontSize {
        didSet {
            if Self.keeps {
                UserDefaults.standard.set(fontSize, forKey: Self.fontKey)
            }
        }
    }
    @ObservationIgnored private var next: UInt64 = 0
    @ObservationIgnored private var pulling = false

    /// The title bar's search (LogTitleControls): what is looked for in
    /// the rows as shown, any case; every match highlighted, one CURRENT
    /// -- scrolled to, ‹ › and Return / ⇧Return moving among them.
    var query = "" {
        didSet {
            guard query != oldValue else { return }
            current = nil
            matches = 0
        }
    }
    /// How many matches the text holds, as its view found them.
    private(set) var matches = 0
    /// The current one, by place among them (nil: none yet).
    private(set) var current: Int?
    /// A step asked for: the view scrolls to the current match again.
    private(set) var jump = 0

    /// The text view's count, the current match carried to its place
    /// after rows came or went (nil: none was current). A new search's
    /// current is the newest match: the log sits at its end.
    func found(_ count: Int, current now: Int?) {
        matches = count
        if count == 0 {
            current = nil
        } else if let now {
            current = min(now, count - 1)
        } else if current == nil {
            current = count - 1
            jump += 1
        }
    }

    /// The next match (down the log), past the last back to the first.
    func nextMatch() {
        guard matches > 0 else { return }
        current = ((current ?? -1) + 1) % matches
        jump += 1
    }

    /// The previous one (up the log), before the first to the last.
    func previousMatch() {
        guard matches > 0 else { return }
        current = ((current ?? 0) - 1 + matches) % matches
        jump += 1
    }

    static let fontRange: ClosedRange<Double> = 8...24
    private static let fontKey = "log.fontSize"
    private static var keeps: Bool {
        ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] == nil
    }
    private static var storedFontSize: Double {
        let v = keeps ? UserDefaults.standard.double(forKey: fontKey) : 0
        return v > 0 ? min(fontRange.upperBound, max(fontRange.lowerBound, v))
                     : 11
    }

    /// The rows the core has after the newest one here.
    func pull(_ core: CoreService?) async {
        guard let core, !pulling else { return }
        pulling = true
        defer { pulling = false }
        let after = next
        let page: (rows: [LogRow], next: UInt64)? = await Task.detached(
            priority: .utility) {
            struct Page: Decodable { var rows: [LogRow]; var next: UInt64 }
            guard let p = DTO.decode(Page.self, core.logSinceJSON(after))
            else { return nil }
            return (p.rows, p.next)
        }.value
        guard let page, !page.rows.isEmpty else { return }
        next = page.next
        rows.append(contentsOf: page.rows)
        if rows.count > Self.capacity {
            rows.removeFirst(rows.count - Self.capacity)
        }
    }

    /// Every row gone, here and in the core.
    func clear(_ core: CoreService?) {
        core?.clearLog()
        rows = []
    }

    func zoom(by delta: Double) {
        fontSize = min(Self.fontRange.upperBound,
                       max(Self.fontRange.lowerBound, fontSize + delta))
    }
}

/// The Log screen: a bar -- how many rows -- over the rows, selectable
/// and copyable, following the newest while it is scrolled to the end.
/// Its smaller and larger text, Clear and its search -- every match lit,
/// ‹ › among them -- are the title bar's (LogTitleControls).
struct LogView: View {
    @Bindable var model: AppModel

    private var log: LogState { model.logState }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 12) {
                Text("Log").font(.headline)
                Text(verbatim: log.rows.count.formatted())
                    .monospacedDigit()
                    .foregroundStyle(.secondary)
                    .help("Rows kept: the newest 16,384")
                Spacer()
                // Its text size, Clear and the search: the title bar's
                // (LogTitleControls).
            }
            .padding(.horizontal, 14)
            .frame(height: 34)
            // Its own row's ground alone: a ShapeStyle background fills
            // the safe area too -- under the title bar, a second colour
            // there beside the navigation bar's.
            .background(.bar, ignoresSafeAreaEdges: [])
            .overlay(alignment: .bottom) { Divider() }
            LogTextView(rows: log.rows, fontSize: log.fontSize,
                        query: log.query, current: log.current,
                        jump: log.jump) { count, now in
                // After the view's update: never state changed inside it.
                DispatchQueue.main.async { log.found(count, current: now) }
            }
        }
        // Read only while it is on screen.
        .task {
            while !Task.isCancelled {
                await log.pull(model.core)
                try? await Task.sleep(for: .milliseconds(300))
            }
        }
    }
}

/// The rows in a text view: new ones appended, ones that left the ring
/// taken off the top -- never the whole text redrawn for a new line.
private struct LogTextView: NSViewRepresentable {
    let rows: [LogRow]
    let fontSize: Double
    let query: String
    let current: Int?
    let jump: Int
    /// The matches found -- how many, the current one's place now.
    let report: (Int, Int?) -> Void

    final class Coordinator {
        /// What the text holds: each row's seq and length, in order, from
        /// `head` on.
        var shown: [(seq: UInt64, length: Int)] = []
        var head = 0
        var fontSize: Double = 0
        /// Characters cut off the top since the text was last set: a
        /// match's place in the log for as long as it is shown.
        var cut = 0
        /// The matches, in the text as it is; what was searched for, and
        /// whether the text changed since.
        var ranges: [NSRange] = []
        var searched: String?
        var dirty = true
        var lit: Int?
        var jumped = 0
        /// `cut` when the matches were last found.
        var cutBefore = 0
        let time: DateFormatter = {
            let f = DateFormatter()
            f.dateFormat = "HH:mm:ss.SSS"
            return f
        }()
    }

    func makeCoordinator() -> Coordinator { Coordinator() }

    func makeNSView(context: Context) -> NSScrollView {
        let scroll = NSTextView.scrollableTextView()
        if let text = scroll.documentView as? NSTextView {
            text.isEditable = false
            text.isSelectable = true
            text.isRichText = true
            text.drawsBackground = true
            text.backgroundColor = .textBackgroundColor
            text.textContainerInset = NSSize(width: 8, height: 6)
            text.layoutManager?.allowsNonContiguousLayout = true
        }
        scroll.hasVerticalScroller = true
        return scroll
    }

    func updateNSView(_ scroll: NSScrollView, context: Context) {
        guard let text = scroll.documentView as? NSTextView,
              let storage = text.textStorage else { return }
        let c = context.coordinator
        let atEnd = scroll.documentVisibleRect.maxY
            >= text.bounds.maxY - 24
        storage.beginEditing()
        if rows.isEmpty || fontSize != c.fontSize {
            storage.setAttributedString(NSAttributedString())
            c.shown = []
            c.head = 0
            c.fontSize = fontSize
            // The text set again from the first row kept: places counted
            // from it, a match's place unchanged.
            c.cutBefore -= c.cut
            c.cut = 0
            c.dirty = true
        }
        // Rows that left the ring: off the top.
        if let first = rows.first?.seq {
            var cut = 0
            while c.head < c.shown.count && c.shown[c.head].seq < first {
                cut += c.shown[c.head].length
                c.head += 1
            }
            if cut > 0 {
                storage.deleteCharacters(in: NSRange(location: 0,
                                                     length: cut))
                c.cut += cut
                c.dirty = true
            }
            if c.head > 4096 {
                c.shown.removeFirst(c.head)
                c.head = 0
            }
        }
        // New ones: at the end.
        let last = c.shown.last?.seq ?? 0
        let fresh = rows.drop { $0.seq <= last }
        if !fresh.isEmpty {
            let out = NSMutableAttributedString()
            for r in fresh {
                let line = attributed(r, c)
                c.shown.append((r.seq, line.length))
                out.append(line)
            }
            storage.append(out)
            c.dirty = true
        }
        storage.endEditing()
        let searching = !query.isEmpty
        if atEnd && !fresh.isEmpty && (!searching || current == nil) {
            text.scrollToEndOfDocument(nil)
        }
        search(text, storage, c)
    }

    /// The matches found again where the text or the query changed --
    /// the current one carried to its place -- every one lit, the current
    /// brighter, and scrolled to when a step asks.
    private func search(_ text: NSTextView, _ storage: NSTextStorage,
                        _ c: Coordinator) {
        guard let layout = text.layoutManager else { return }
        let whole = NSRange(location: 0, length: storage.length)
        if query != c.searched || c.dirty {
            let sameQuery = c.searched == query
            // The current match's place in the log, kept across a cut.
            let was = current.flatMap { i in
                c.ranges.indices.contains(i) ? c.ranges[i].location : nil
            }
            c.ranges = []
            if !query.isEmpty {
                let ns = storage.string as NSString
                var from = 0
                while from < ns.length {
                    let r = ns.range(of: query,
                                     options: [.caseInsensitive,
                                               .diacriticInsensitive],
                                     range: NSRange(location: from,
                                                    length: ns.length - from))
                    if r.location == NSNotFound { break }
                    c.ranges.append(r)
                    from = r.location + max(1, r.length)
                }
            }
            var now: Int?
            if let was, sameQuery {
                let at = was + c.cutBefore - c.cut
                now = c.ranges.firstIndex { $0.location >= at }
            }
            c.searched = query
            c.dirty = false
            c.cutBefore = c.cut
            c.lit = nil
            report(c.ranges.count, query.isEmpty ? nil : now)
            layout.removeTemporaryAttribute(.backgroundColor,
                                            forCharacterRange: whole)
            layout.removeTemporaryAttribute(.foregroundColor,
                                            forCharacterRange: whole)
            let all = NSColor.findHighlightColor.withAlphaComponent(0.35)
            for r in c.ranges {
                layout.addTemporaryAttribute(.backgroundColor, value: all,
                                             forCharacterRange: r)
            }
        }
        // The current one brighter; the one before back to the others'.
        if c.lit != current {
            let all = NSColor.findHighlightColor.withAlphaComponent(0.35)
            if let l = c.lit, c.ranges.indices.contains(l) {
                layout.addTemporaryAttribute(.backgroundColor, value: all,
                                             forCharacterRange: c.ranges[l])
                layout.removeTemporaryAttribute(
                    .foregroundColor, forCharacterRange: c.ranges[l])
            }
            // Dark words on the find colour's yellow, in a dark window too.
            if let i = current, c.ranges.indices.contains(i) {
                layout.addTemporaryAttributes(
                    [.backgroundColor: NSColor.findHighlightColor,
                     .foregroundColor: NSColor.black],
                    forCharacterRange: c.ranges[i])
            }
            c.lit = current
        }
        if jump != c.jumped, let i = current, c.ranges.indices.contains(i) {
            c.jumped = jump
            text.scrollRangeToVisible(c.ranges[i])
            text.showFindIndicator(for: c.ranges[i])
        }
    }

    /// "12:04:31.207  vpipe  INFO   text", the level and an error's or a
    /// warning's text in colour.
    private func attributed(_ r: LogRow, _ c: Coordinator) -> NSAttributedString {
        let font = NSFont.monospacedSystemFont(ofSize: fontSize,
                                               weight: .regular)
        let dim: [NSAttributedString.Key: Any] = [
            .font: font, .foregroundColor: NSColor.secondaryLabelColor,
        ]
        let tint: NSColor = switch r.level {
        case "error": .systemRed
        case "warn": .systemOrange
        case "debug": .tertiaryLabelColor
        default: .labelColor
        }
        let out = NSMutableAttributedString()
        let when = Date(timeIntervalSince1970: Double(r.time) / 1000)
        out.append(NSAttributedString(
            string: c.time.string(from: when) + "  "
                + r.source.padding(toLength: 5, withPad: " ",
                                   startingAt: 0) + "  ",
            attributes: dim))
        out.append(NSAttributedString(
            string: r.level.uppercased().padding(toLength: 5,
                                                 withPad: " ",
                                                 startingAt: 0) + "  ",
            attributes: [.font: font, .foregroundColor:
                            r.level == "info" ? .secondaryLabelColor : tint]))
        out.append(NSAttributedString(
            string: r.text + "\n",
            attributes: [.font: font, .foregroundColor:
                            r.level == "error" || r.level == "warn"
                                ? tint : NSColor.labelColor]))
        return out
    }
}
