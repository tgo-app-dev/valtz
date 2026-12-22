import AppKit
import AVFoundation
import ImageIO
import SwiftUI
import UniformTypeIdentifiers

/// A MENTION in the prompt text: a staged medium (the row over the text,
/// PromptAttachment) named where it stands -- a small thumbnail with the
/// number the model calls it by.
final class MentionAttachment: NSTextAttachment {
    let item: UUID

    init(item: UUID, image: NSImage) {
        self.item = item
        super.init(data: nil, ofType: nil)
        self.image = image
        let s = image.size
        // Centred on the text line rather than sat on the baseline.
        bounds = CGRect(x: 0, y: -(s.height - 12) / 2, width: s.width,
                        height: s.height)
    }

    required init?(coder: NSCoder) { fatalError("not used") }
}

/// A positional REFERENCE in the prompt text (DESIGN §10c): the text's
/// "<valtz_ref_img_0>" -- the row's first picture, whatever is there --
/// drawn as a TAG: its kind and place ("Image 1") in the accent, joined to
/// the thumbnail of what the row has there; red, alone, while it has
/// nothing there yet.
final class RefTagAttachment: NSTextAttachment {
    let kind: String   // "img" | "vid" | "aud"
    let index: Int     // its place within its kind, from 0

    init(kind: String, index: Int, image: NSImage) {
        self.kind = kind
        self.index = index
        super.init(data: nil, ofType: nil)
        self.image = image
        let s = image.size
        bounds = CGRect(x: 0, y: -(s.height - 12) / 2, width: s.width,
                        height: s.height)
    }

    required init?(coder: NSCoder) { fatalError("not used") }

    /// What it stands for in the prompt's text.
    var tag: String { "<valtz_ref_\(kind)_\(index)>" }

    /// Its kind as a person reads it.
    static func kindName(_ kind: String) -> String {
        switch kind {
        case "vid": Modality.video.label
        case "aud": Modality.audio.label
        default: Modality.image.label
        }
    }
}

/// The prompt text view: plain text with MENTIONS of the staged media --
/// a thumbnail dragged in from the row over it, or a file dropped (or
/// pasted) into it, which is staged and mentioned where it lands.
final class PromptTextView: NSTextView {
    /// CODE (CodeEditing): its language while a code tab is open, and the
    /// brackets marked beside the caret.
    var codeLanguage: String?
    var bracketMarks: [NSRange] = []
    var bracketsMatched = true
    /// Files dropped or pasted in: staged, their ids back, in order.
    var onFilesDropped: (([URL]) -> [UUID])?
    var onDropTargeted: ((Bool) -> Void)?
    /// A mention's picture, as the row has it now.
    var mentionImage: ((UUID) -> NSImage)?
    /// A click in the text: the stage shows what it showed again.
    var onClick: (() -> Void)?
    /// A positional tag's picture: its kind and place, joined to what the
    /// row has there.
    var refTagImage: ((String, Int) -> NSImage)?
    /// Focus taken: this is the prompt the toolbar formats.
    var onFocus: (() -> Void)?
    /// Focus taken or let go: Markdown's markers show only while the
    /// text is being edited.
    var onFocusChange: (() -> Void)?

    override func becomeFirstResponder() -> Bool {
        let took = super.becomeFirstResponder()
        if took {
            onFocus?()
            afterFocusChange(onFocusChange)
        }
        return took
    }

    override func resignFirstResponder() -> Bool {
        let gave = super.resignFirstResponder()
        if gave { afterFocusChange(onFocusChange) }
        return gave
    }

    /// The caret only while the box has the keyboard. (Media dragged over
    /// it are shown where they will land by a marker of its own: AppKit
    /// draws no insertion point in a view without the keyboard, which a
    /// drag from the row never gives it.)
    override var shouldDrawInsertionPoint: Bool {
        super.shouldDrawInsertionPoint && window?.firstResponder === self
            && dropIndex == nil
    }
    /// Where media dragged over the words would be mentioned: a steady
    /// vertical line there, the selection left as it is.
    private var dropIndex: Int? {
        didSet {
            if dropIndex != oldValue { needsDisplay = true }
        }
    }

    /// The line a mention inserted at `index` would start on: its glyph's
    /// left edge (the last glyph's right edge at the end), its line's
    /// height, in the view's points.
    func insertionRect(at index: Int) -> NSRect? {
        guard let lm = layoutManager, let tc = textContainer,
              let storage = textStorage else { return nil }
        let origin = textContainerOrigin
        let n = storage.length
        let i = min(max(0, index), n)
        lm.ensureLayout(for: tc)
        // At the end after a line break, or of nothing: the empty last
        // line's.
        if n == 0 || (i == n && (storage.string as NSString)
                          .character(at: n - 1) == 0x0a) {
            var r = lm.extraLineFragmentRect
            if r.isEmpty {
                let f = (typingAttributes[.font] as? NSFont)
                    ?? NSFont.systemFont(ofSize: NSFont.systemFontSize)
                r = NSRect(x: 0, y: 0, width: 1,
                           height: lm.defaultLineHeight(for: f))
            }
            return NSRect(x: origin.x + tc.lineFragmentPadding + r.minX,
                          y: origin.y + r.minY, width: 2,
                          height: r.height)
        }
        let at = i == n ? n - 1 : i
        let g = lm.glyphIndexForCharacter(at: at)
        let line = lm.lineFragmentRect(forGlyphAt: g, effectiveRange: nil)
        let glyph = lm.boundingRect(forGlyphRange: NSRange(location: g,
                                                           length: 1),
                                    in: tc)
        let x = i == n ? glyph.maxX : glyph.minX
        return NSRect(x: origin.x + x - 1, y: origin.y + line.minY,
                      width: 2, height: line.height)
    }

    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)
        guard let i = dropIndex, let r = insertionRect(at: i) else { return }
        NSColor.controlAccentColor.setFill()
        NSBezierPath(roundedRect: r, xRadius: 1, yRadius: 1).fill()
    }

    /// ⌘B, ⌘I, ⌘U: Markdown's bold, italic and underline (PromptMarkdown)
    /// -- the text stays plain.
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if window?.firstResponder === self,
           event.modifierFlags.intersection(.deviceIndependentFlagsMask)
               == .command {
            switch event.charactersIgnoringModifiers {
            case "b": toggleMarkdown(.bold); return true
            case "i": toggleMarkdown(.italic); return true
            case "u": toggleMarkdown(.underline); return true
            default: break
            }
        }
        return super.performKeyEquivalent(with: event)
    }

    /// What a thumbnail dragged from the row carries: this, and its id.
    static let referencePrefix = "valtz-reference:"
    static let mentionHeight: CGFloat = 24

    /// Assets dragged in from the list: staged, their ids back.
    var onAssetsDropped: (([String]) -> [UUID])?
    /// A folder of Assets dropped: its media staged in the row.
    var onFolderDropped: ((String) -> Void)?
    /// Files dropped: the SKILLS among them taken (the agent's), the rest
    /// handed back.
    var onSkillsDropped: (([URL]) -> [URL])?
    /// The stage dragged in: what it shows, captured and staged.
    var onStageDropped: (() -> Void)?
    /// What a drag from outside makes a file of -- a browser's or Photos'
    /// picture, an app's bytes, a link to media (DroppedMedia): staged.
    var onMediaTaken: ((DroppedMedia.Intake) -> Void)?

    /// A drag from the stage.
    static func draggedStage(_ pb: NSPasteboard) -> Bool {
        pb.string(forType: .string) == AppModel.stagePrefix
    }

    /// The staged medium a drag from the row carries.
    static func draggedReference(_ pb: NSPasteboard) -> UUID? {
        guard let s = pb.string(forType: .string),
              s.hasPrefix(referencePrefix) else { return nil }
        return UUID(uuidString: String(s.dropFirst(referencePrefix.count)))
    }

    /// An asset a drag from the asset list carries.
    @MainActor
    static func draggedAsset(_ pb: NSPasteboard) -> String? {
        pb.string(forType: .string).flatMap { AppModel.draggedAsset($0) }
    }

    /// Every asset it carries (several picked together in the Gen
    /// screen's tray).
    @MainActor
    static func draggedAssetList(_ pb: NSPasteboard) -> [String] {
        pb.string(forType: .string)
            .map { AppModel.draggedAssetList($0) } ?? []
    }

    /// A folder a drag from the asset list carries.
    @MainActor
    static func draggedFolder(_ pb: NSPasteboard) -> String? {
        pb.string(forType: .string).flatMap { AppModel.draggedFolder($0) }
    }

    private func carriesMedia(_ pb: NSPasteboard) -> Bool {
        Self.draggedReference(pb) != nil || Self.draggedAsset(pb) != nil
            || Self.draggedFolder(pb) != nil || Self.draggedStage(pb) || !Self.fileURLs(pb).isEmpty
            || DroppedMedia.peek(pb, links: .media).made > 0
    }

    override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation {
        guard carriesMedia(sender.draggingPasteboard) else {
            return super.draggingEntered(sender)
        }
        if Self.draggedReference(sender.draggingPasteboard) == nil {
            onDropTargeted?(true)
        }
        let p = convert(sender.draggingLocation, from: nil)
        dropIndex = characterIndexForInsertion(at: p)
        return .copy
    }

    override func draggingUpdated(_ sender: NSDraggingInfo) -> NSDragOperation {
        guard carriesMedia(sender.draggingPasteboard) else {
            return super.draggingUpdated(sender)
        }
        // Marked where the mention will land.
        let p = convert(sender.draggingLocation, from: nil)
        dropIndex = characterIndexForInsertion(at: p)
        return .copy
    }

    override func draggingExited(_ sender: NSDraggingInfo?) {
        onDropTargeted?(false)
        dropCaretGone()
        super.draggingExited(sender)
    }

    override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
        let pb = sender.draggingPasteboard
        onDropTargeted?(false)
        dropCaretGone()
        let p = convert(sender.draggingLocation, from: nil)
        let at = characterIndexForInsertion(at: p)
        // A thumbnail from the row: mentioned here -- the one way a
        // mention is made. (Released here, not on the row: the stage stays
        // as it is.)
        if let id = Self.draggedReference(pb) {
            insertMentions([id], at: at)
            window?.makeFirstResponder(self)
            return true
        }
        // Anything else is STAGED in the row, mentioned nowhere -- a
        // mention is made by dragging its thumbnail into the text. The
        // stage: what it shows, captured.
        if Self.draggedStage(pb) {
            onStageDropped?()
            return true
        }
        let assets = Self.draggedAssetList(pb)
        if !assets.isEmpty {
            _ = onAssetsDropped?(assets)
            return true
        }
        if let folder = Self.draggedFolder(pb) {
            onFolderDropped?(folder)
            return true
        }
        var urls = Self.fileURLs(pb)
        if !urls.isEmpty, let skills = onSkillsDropped {
            urls = skills(urls)
            if urls.isEmpty { return true }
        }
        guard !urls.isEmpty else {
            // A link to a page is words; to a picture, a clip or a sound,
            // media, as a browser's picture, Photos' or an app's bytes.
            let intake = DroppedMedia.take(pb, links: .media)
            guard intake.makes, let taken = onMediaTaken else {
                return super.performDragOperation(sender)
            }
            taken(intake)
            return true
        }
        _ = onFilesDropped?(urls)
        return true
    }

    /// The drag over the words gone: its marker with it, the caret
    /// shown again only where the box has the keyboard.
    private func dropCaretGone() {
        guard dropIndex != nil else { return }
        dropIndex = nil
        updateInsertionPointStateAndRestartTimer(
            window?.firstResponder === self)
    }

    /// Where the caret is -- its selection's end -- for a mention put in
    /// from the row's menu (Insert at Cursor): the words keep it while the
    /// box has not the keyboard.
    var cursorIndex: Int {
        min(NSMaxRange(selectedRange()), textStorage?.length ?? 0)
    }

    /// ⌘V: files copied in the Finder, and a PICTURE copied -- a
    /// screenshot to the clipboard, a browser's Copy Image -- staged in the
    /// row as a drop stages them (the agent's chat attaching them); words,
    /// words, plain.
    override func paste(_ sender: Any?) {
        if !pasteMedia(from: .general) {
            pasteAsPlainText(sender)  // no fonts or colors from elsewhere
        }
    }

    /// The pasteboard's files or picture staged in the row; false when it
    /// holds neither (words to paste).
    @discardableResult
    func pasteMedia(from pb: NSPasteboard) -> Bool {
        let urls = Self.fileURLs(pb)
        if !urls.isEmpty {
            _ = onFilesDropped?(urls)  // staged in the row
            return true
        }
        guard let taken = onMediaTaken, let intake = DroppedMedia.pasted(pb)
        else { return false }
        taken(intake)
        return true
    }

    /// Paste is offered for a picture alone too: the text view takes no
    /// pictures of its own (importsGraphics off), so it would grey it.
    override func validateUserInterfaceItem(
        _ item: any NSValidatedUserInterfaceItem) -> Bool {
        if item.action == #selector(paste(_:)), isEditable,
           onMediaTaken != nil, DroppedMedia.pastes(.general) {
            return true
        }
        return super.validateUserInterfaceItem(item)
    }

    override func mouseDown(with event: NSEvent) {
        onClick?()
        super.mouseDown(with: event)
    }

    /// Mentions of `ids` at `index`, each followed by a space, as one
    /// undoable change.
    func insertMentions(_ ids: [UUID], at index: Int) {
        guard let storage = textStorage, !ids.isEmpty else { return }
        let at = min(index, storage.length)
        let piece = NSMutableAttributedString()
        for id in ids {
            let img = mentionImage?(id) ?? NSImage()
            piece.append(NSAttributedString(
                attachment: MentionAttachment(item: id, image: img)))
            piece.append(NSAttributedString(string: " "))
        }
        piece.addAttributes(typingAttributes,
                            range: NSRange(location: 0, length: piece.length))
        guard shouldChangeText(in: NSRange(location: at, length: 0),
                               replacementString: piece.string) else {
            return
        }
        storage.insert(piece, at: at)
        didChangeText()
        setSelectedRange(NSRange(location: at + piece.length, length: 0))
    }

    /// The mentions drawn again as the row has them now (their numbers,
    /// the base, thumbnails that loaded) -- and those of media no longer
    /// staged taken out. True when the text changed.
    @discardableResult
    func refreshMentions(staged: Set<UUID>) -> Bool {
        guard let storage = textStorage else { return false }
        var found: [(NSRange, UUID)] = []
        storage.enumerateAttribute(
            .attachment, in: NSRange(location: 0, length: storage.length)
        ) { value, range, _ in
            if let a = value as? MentionAttachment { found.append((range, a.item)) }
        }
        guard !found.isEmpty else { return false }
        var removed = false
        storage.beginEditing()
        // From the end, so the ranges before stay where they are.
        for (range, id) in found.reversed() {
            if !staged.contains(id) {
                // The mention, and the space that followed it.
                var r = range
                if r.upperBound < storage.length,
                   (storage.string as NSString).character(at: r.upperBound)
                       == 0x20 {
                    r.length += 1
                }
                storage.deleteCharacters(in: r)
                removed = true
                continue
            }
            let attrs = storage.attributes(at: range.location,
                                           effectiveRange: nil)
                .filter { $0.key != .attachment }
            let piece = NSMutableAttributedString(attachment: MentionAttachment(
                item: id, image: mentionImage?(id) ?? NSImage()))
            piece.addAttributes(attrs, range: NSRange(location: 0, length: 1))
            storage.replaceCharacters(in: range, with: piece)
        }
        storage.endEditing()
        // Undo kept the text's old ranges; a length that changed outside
        // it would replay them in the wrong places. Only the text's own
        // steps (its storage's): the other fields' and Clear's stay.
        if removed { undoManager?.removeAllActions(withTarget: storage) }
        return removed
    }

    // MARK: Positional tags (DESIGN §10c)

    /// A tag as text with its look: an attachment in the typing
    /// attributes.
    func tagPiece(kind: String, index: Int) -> NSAttributedString {
        let piece = NSMutableAttributedString(attachment: RefTagAttachment(
            kind: kind, index: index,
            image: refTagImage?(kind, index) ?? NSImage()))
        piece.addAttributes(typingAttributes.filter { $0.key != .attachment },
                            range: NSRange(location: 0, length: 1))
        return piece
    }

    /// Tags typed or pasted as text ("<valtz_ref_img_0>") made tags --
    /// each one undoable edit. True when any was.
    @discardableResult
    func convertTypedTags() -> Bool {
        guard let storage = textStorage else { return false }
        let found = AppModel.refTags(in: storage.string)
        guard !found.isEmpty else { return false }
        var sel = selectedRange()
        for t in found.reversed() {
            let piece = tagPiece(kind: t.kind, index: t.index)
            guard shouldChangeText(in: t.range,
                                   replacementString: piece.string) else {
                continue
            }
            storage.replaceCharacters(in: t.range, with: piece)
            // The caret keeps its place in the text that follows.
            if sel.location >= t.range.upperBound {
                sel.location -= t.range.length - 1
            }
        }
        didChangeText()
        setSelectedRange(NSRange(location: min(sel.location, storage.length),
                                 length: 0))
        return true
    }

    /// The tag at `location` made `kind`, `index` -- one undoable edit,
    /// the selection kept on it.
    func setTag(at location: Int, kind: String, index: Int) {
        guard let storage = textStorage, location < storage.length,
              storage.attribute(.attachment, at: location,
                                effectiveRange: nil) is RefTagAttachment
        else { return }
        let r = NSRange(location: location, length: 1)
        let attrs = storage.attributes(at: location, effectiveRange: nil)
            .filter { $0.key != .attachment }
        let piece = NSMutableAttributedString(attachment: RefTagAttachment(
            kind: kind, index: max(0, index),
            image: refTagImage?(kind, max(0, index)) ?? NSImage()))
        piece.addAttributes(attrs, range: NSRange(location: 0, length: 1))
        guard shouldChangeText(in: r, replacementString: piece.string) else {
            return
        }
        storage.replaceCharacters(in: r, with: piece)
        didChangeText()
        setSelectedRange(r)
    }

    /// The tags drawn again as the row has them now: bound or not, the
    /// thumbnail of what is at their place. The text is unchanged.
    func refreshTags() {
        guard let storage = textStorage else { return }
        var found: [(NSRange, RefTagAttachment)] = []
        storage.enumerateAttribute(
            .attachment, in: NSRange(location: 0, length: storage.length)
        ) { value, range, _ in
            if let a = value as? RefTagAttachment { found.append((range, a)) }
        }
        guard !found.isEmpty else { return }
        // The same characters, drawn anew: the selection stays where it
        // is (a replacement would put it after them -- off a selected
        // tag, its editor closing).
        let selection = selectedRanges
        storage.beginEditing()
        for (range, a) in found {
            let attrs = storage.attributes(at: range.location,
                                           effectiveRange: nil)
                .filter { $0.key != .attachment }
            let piece = NSMutableAttributedString(attachment: RefTagAttachment(
                kind: a.kind, index: a.index,
                image: refTagImage?(a.kind, a.index) ?? NSImage()))
            piece.addAttributes(attrs, range: NSRange(location: 0, length: 1))
            storage.replaceCharacters(in: range, with: piece)
        }
        storage.endEditing()
        selectedRanges = selection
    }

    /// The tag selected, if the selection is exactly one.
    var selectedTag: (location: Int, tag: RefTagAttachment)? {
        let r = selectedRange()
        guard r.length == 1, let storage = textStorage,
              r.location < storage.length,
              let a = storage.attribute(.attachment, at: r.location,
                                        effectiveRange: nil)
                as? RefTagAttachment else { return nil }
        return (r.location, a)
    }

    /// Where a character is drawn, in the view.
    func rect(ofCharacter at: Int) -> NSRect {
        guard let lm = layoutManager, let tc = textContainer else {
            return .zero
        }
        let g = lm.glyphRange(forCharacterRange: NSRange(location: at,
                                                         length: 1),
                              actualCharacterRange: nil)
        var r = lm.boundingRect(forGlyphRange: g, in: tc)
        r.origin.x += textContainerOrigin.x
        r.origin.y += textContainerOrigin.y
        return r
    }

    /// Insert Reference: a positional tag at the caret -- the first place
    /// of that kind no tag in the text names yet.
    override func menu(for event: NSEvent) -> NSMenu? {
        let menu = super.menu(for: event) ?? NSMenu()
        let insert = NSMenu()
        for kind in ["img", "vid", "aud"] {
            let item = NSMenuItem(title: RefTagAttachment.kindName(kind),
                                  action: #selector(insertRefTag(_:)),
                                  keyEquivalent: "")
            item.representedObject = kind
            item.target = self
            insert.addItem(item)
        }
        let top = NSMenuItem(title: String(localized: "Insert Reference"),
                             action: nil, keyEquivalent: "")
        top.submenu = insert
        menu.insertItem(top, at: 0)
        menu.insertItem(.separator(), at: 1)
        return menu
    }

    @objc private func insertRefTag(_ sender: NSMenuItem) {
        guard let kind = sender.representedObject as? String,
              let storage = textStorage else { return }
        var used = Set<Int>()
        storage.enumerateAttribute(
            .attachment, in: NSRange(location: 0, length: storage.length)
        ) { value, _, _ in
            if let a = value as? RefTagAttachment, a.kind == kind {
                used.insert(a.index)
            }
        }
        var index = 0
        while used.contains(index) { index += 1 }
        let piece = tagPiece(kind: kind, index: index)
        let at = selectedRange()
        guard shouldChangeText(in: at, replacementString: piece.string) else {
            return
        }
        storage.replaceCharacters(in: at, with: piece)
        didChangeText()
        setSelectedRange(NSRange(location: at.location, length: 1))
    }

    /// A positional tag's look: what the chosen model calls what is at
    /// its place ("Picture 1", "Image 2" -- AppModel.refNames; `label`
    /// nil, its place: "Image 3") on a rounded tag in the accent, joined
    /// to the thumbnail of what the row has there; in red, alone, while
    /// the row has nothing there. Drawn as the appearance is when it is
    /// drawn (the accent is near black, near white in the dark).
    /// `tint`: its colour where neither bound (the accent) nor missing
    /// (red) says it -- an Atlas prompt's tags, linked to no row.
    static func refTagChip(kind: String, index: Int, bound: Bool,
                           thumb: CGImage?, label: String? = nil,
                           tint: NSColor? = nil)
        -> NSImage {
        let h: CGFloat = 22
        let label = label
            ?? RefTagAttachment.kindName(kind) + " " + String(index + 1)
        let font = NSFont.systemFont(ofSize: 11, weight: .semibold)
        let textW = ceil(NSAttributedString(string: label,
                                            attributes: [.font: font])
            .size().width)
        let labelW = textW + 14
        let aspect = thumb.map {
            CGFloat($0.width) / CGFloat(max(1, $0.height))
        } ?? 1
        let thumbW = bound ? min(max(h * aspect, h * 0.8), h * 1.6) : 0
        let size = NSSize(width: labelW + thumbW, height: h)
        return NSImage(size: size, flipped: false) { r in
            let fill: NSColor = tint
                ?? (bound ? .controlAccentColor : .systemRed)
            // Light text on a dark accent, dark on a light one.
            let rgb = fill.usingColorSpace(.sRGB)
            let lum = rgb.map {
                0.2126 * $0.redComponent + 0.7152 * $0.greenComponent
                    + 0.0722 * $0.blueComponent
            } ?? 0
            let ink: NSColor = lum > 0.6 ? .black : .white
            let whole = NSBezierPath(roundedRect: r, xRadius: 5, yRadius: 5)
            NSGraphicsContext.saveGraphicsState()
            whole.addClip()
            fill.setFill()
            NSRect(x: 0, y: 0, width: labelW, height: h).fill()
            if bound {
                let t = NSRect(x: labelW, y: 0, width: thumbW, height: h)
                if let thumb {
                    let s = max(t.width / CGFloat(thumb.width),
                                t.height / CGFloat(thumb.height))
                    let dw = CGFloat(thumb.width) * s
                    let dh = CGFloat(thumb.height) * s
                    NSGraphicsContext.current?.cgContext.draw(
                        thumb, in: CGRect(x: t.midX - dw / 2,
                                          y: t.midY - dh / 2,
                                          width: dw, height: dh))
                } else {
                    NSColor.quaternaryLabelColor.setFill()
                    t.fill()
                }
            }
            NSGraphicsContext.restoreGraphicsState()
            // One outline round the two, so they read as one.
            fill.setStroke()
            let ring = NSBezierPath(roundedRect: r.insetBy(dx: 0.5, dy: 0.5),
                                    xRadius: 4.5, yRadius: 4.5)
            ring.lineWidth = 1
            ring.stroke()
            let text = NSAttributedString(string: label, attributes: [
                .font: font, .foregroundColor: ink])
            let ts = text.size()
            text.draw(at: NSPoint(x: (labelW - ts.width) / 2,
                                  y: (h - ts.height) / 2 + 0.5))
            return true
        }
    }

    /// A mention's look: the thumbnail, small, rounded -- an accent ring
    /// on the base -- and its number in the corner; a placeholder until
    /// the thumbnail loads.
    static func mentionChip(_ cg: CGImage?, kind: String, number: Int?,
                            base: Bool) -> NSImage {
        let h = mentionHeight
        let aspect = cg.map { CGFloat($0.width) / CGFloat(max(1, $0.height)) }
            ?? 1
        let w = min(max(h * aspect, h * 0.8), h * 1.6)
        return NSImage(size: NSSize(width: w, height: h), flipped: false) { r in
            let path = NSBezierPath(roundedRect: r, xRadius: 5, yRadius: 5)
            NSGraphicsContext.saveGraphicsState()
            path.addClip()
            if let cg {
                let s = max(r.width / CGFloat(cg.width),
                            r.height / CGFloat(cg.height))
                let dw = CGFloat(cg.width) * s, dh = CGFloat(cg.height) * s
                NSGraphicsContext.current?.cgContext.draw(
                    cg, in: CGRect(x: (r.width - dw) / 2,
                                   y: (r.height - dh) / 2,
                                   width: dw, height: dh))
            } else {
                NSColor.quaternaryLabelColor.setFill()
                r.fill()
            }
            NSGraphicsContext.restoreGraphicsState()
            let ring = NSBezierPath(roundedRect: r.insetBy(dx: 0.75, dy: 0.75),
                                    xRadius: 4.5, yRadius: 4.5)
            ring.lineWidth = base ? 1.5 : 0.5
            (base ? NSColor.controlAccentColor
                  : NSColor.black.withAlphaComponent(0.2)).setStroke()
            ring.stroke()
            let label = number.map(String.init) ?? (kind == "video" ? "▶" : "")
            if !label.isEmpty {
                let font = NSFont.systemFont(ofSize: 8, weight: .bold)
                let text = NSAttributedString(string: label, attributes: [
                    .font: font, .foregroundColor: NSColor.white])
                let ts = text.size()
                let d = max(ts.width + 5, 11)
                let c = NSRect(x: r.maxX - d - 1.5, y: 1.5, width: d,
                               height: 11)
                (base ? NSColor.controlAccentColor
                      : NSColor.black.withAlphaComponent(0.6)).setFill()
                NSBezierPath(roundedRect: c, xRadius: 5.5, yRadius: 5.5).fill()
                text.draw(at: NSPoint(x: c.midX - ts.width / 2,
                                      y: c.midY - ts.height / 2))
            }
            return true
        }
    }

    // MARK: - Helpers

    static func fileURLs(_ pb: NSPasteboard) -> [URL] {
        (pb.readObjects(forClasses: [NSURL.self],
                        options: [.urlReadingFileURLsOnly: true]) as? [URL])
            ?? []
    }

    static func kind(of url: URL) -> String {
        // A RefMod (DESIGN §4s), told by its header.
        if RefModFile.namedAs(url) != nil { return "refmod" }
        if let k = AppModel.remuxKind(url) { return k }
        guard let t = UTType(filenameExtension: url.pathExtension) else {
            return "file"
        }
        if t.conforms(to: .image) { return "image" }
        if t.conforms(to: .movie) || t.conforms(to: .video) { return "video" }
        if t.conforms(to: .audio) { return "audio" }
        return "file"
    }

    nonisolated static func imageThumbnail(_ url: URL, maxPixels: Int)
        -> CGImage? {
        guard let src = CGImageSourceCreateWithURL(url as CFURL, nil) else {
            return nil
        }
        let opts: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceThumbnailMaxPixelSize: maxPixels,
            kCGImageSourceShouldCache: false,
        ]
        return CGImageSourceCreateThumbnailAtIndex(src, 0, opts as CFDictionary)
    }

    nonisolated static func videoFrame(_ url: URL, maxPixels: Int) async
        -> CGImage? {
        let gen = AVAssetImageGenerator(asset: AVURLAsset(url: url))
        gen.appliesPreferredTrackTransform = true
        gen.maximumSize = CGSize(width: maxPixels, height: maxPixels)
        return try? await gen.image(at: .zero).image
    }
}

/// A scroller without its track: over the white prompt card only the
/// knob shows, even in the always-visible (legacy) style.
final class KnobScroller: NSScroller {
    override class var isCompatibleWithOverlayScrollers: Bool { true }
    override func drawKnobSlot(in slotRect: NSRect, highlight flag: Bool) {}
}

/// The prompt's scroll view. Its vertical padding is a content inset, not
/// the text view's, so scrolling keeps the caret clear of the card's edges
/// (the host fades out what scrolls into them). The text view covers only
/// its text, so a click or a drop anywhere else in the box is passed on
/// to it: the whole card stays one field and one drop target.
final class PromptScrollView: NSScrollView {
    private var text: PromptTextView? { documentView as? PromptTextView }

    /// Whether it takes the keyboard as it appears now: not as view only
    /// ends (AppModel.promptKeepsOffKeyboard) -- Tab, which ended it, is
    /// the next Tab's to toggle again, not a tab typed in the box.
    var takesKeyboard: () -> Bool = { true }

    /// Typing goes to the prompt when it appears -- not to the first text
    /// field AppKit's key-view loop finds, which was one in the closed
    /// generation drawer.
    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        guard let window else { return }
        window.initialFirstResponder = documentView
        DispatchQueue.main.async { [weak self, weak window] in
            guard let self, let window, self.window === window,
                  self.takesKeyboard() else { return }
            window.makeFirstResponder(self.documentView)
        }
    }

    override func mouseDown(with event: NSEvent) {
        window?.makeFirstResponder(documentView)
    }

    override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation {
        text?.draggingEntered(sender) ?? []
    }

    override func draggingUpdated(_ sender: NSDraggingInfo) -> NSDragOperation {
        text?.draggingUpdated(sender) ?? []
    }

    override func draggingExited(_ sender: NSDraggingInfo?) {
        text?.draggingExited(sender)
    }

    override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
        text?.performDragOperation(sender) ?? false
    }
}

/// The card's room beside the words -- the corner buttons' column, which
/// the text wraps before -- passed on to the text as the scroll view's
/// room under it is: one field, one drop target. The scroll view stops
/// where the words wrap, and a drop beside them fell through to the
/// window's (a project's), refused: a thumbnail dragged in from the row
/// and let go right of the words was lost. Behind the buttons, it hears
/// only what nothing else takes; a mention lands at the end of the line
/// beside it.
/// A row item the "@" list offers (DESIGN §10c): what the chosen model
/// calls it, short ("P1", "2"), its name, its thumbnail, its tag's place.
struct RefChoice {
    let id: UUID
    let kind: String     // the tag's: "img" | "vid" | "aud"
    let index: Int
    let short: String
    let name: String
    let thumb: CGImage?
    let itemKind: String // the row item's: "image" | "video" | ...

    /// A name past 8 characters cut to 8, an ellipsis after.
    static func cut(_ name: String) -> String {
        name.count > 8 ? String(name.prefix(8)) + "…" : name
    }
}

/// The "@" list: a row an item -- its thumbnail, its label as the model
/// numbers it, its name -- one lit (↑ ↓, the pointer), a click taking it.
/// It never takes the keyboard: typing stays in the prompt.
final class RefPickerView: NSView {
    var onPick: ((Int) -> Void)?
    private(set) var choices: [RefChoice] = []
    private(set) var lit = 0
    static let rowHeight: CGFloat = 30
    static let width: CGFloat = 200
    static let pad: CGFloat = 5
    static let maxRows = 8
    /// Rows past the eighth: scrolled, the lit one in sight.
    private var first = 0

    override var isFlipped: Bool { true }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    var fitting: NSSize {
        NSSize(width: Self.width,
               height: CGFloat(min(choices.count, Self.maxRows))
                   * Self.rowHeight + Self.pad * 2)
    }

    func show(_ c: [RefChoice], lit: Int) {
        choices = c
        self.lit = min(max(0, lit), max(0, c.count - 1))
        keepLitInSight()
        setFrameSize(fitting)
        needsDisplay = true
    }

    func move(_ by: Int) {
        guard !choices.isEmpty else { return }
        lit = (lit + by + choices.count) % choices.count
        keepLitInSight()
        needsDisplay = true
    }

    private func keepLitInSight() {
        if lit < first { first = lit }
        if lit >= first + Self.maxRows { first = lit - Self.maxRows + 1 }
        first = max(0, min(first, max(0, choices.count - Self.maxRows)))
    }

    private func row(at p: NSPoint) -> Int? {
        let i = Int((p.y - Self.pad) / Self.rowHeight) + first
        return p.y >= Self.pad && choices.indices.contains(i) ? i : nil
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(
            rect: bounds, options: [.mouseMoved, .activeAlways, .inVisibleRect],
            owner: self))
    }

    override func mouseMoved(with event: NSEvent) {
        if let i = row(at: convert(event.locationInWindow, from: nil)),
           i != lit {
            lit = i
            needsDisplay = true
        }
    }

    override func scrollWheel(with event: NSEvent) {
        let by = event.scrollingDeltaY < 0 ? 1 : event.scrollingDeltaY > 0
            ? -1 : 0
        guard by != 0, choices.count > Self.maxRows else { return }
        first = max(0, min(first + by, choices.count - Self.maxRows))
        needsDisplay = true
    }

    override func mouseDown(with event: NSEvent) {
        if let i = row(at: convert(event.locationInWindow, from: nil)) {
            onPick?(i)
        }
    }

    override func draw(_ dirtyRect: NSRect) {
        let bold = NSFont.systemFont(ofSize: 12, weight: .semibold)
        let plain = NSFont.systemFont(ofSize: 12)
        let last = min(choices.count, first + Self.maxRows)
        for i in first..<last {
            let c = choices[i]
            let y = Self.pad + CGFloat(i - first) * Self.rowHeight
            let r = NSRect(x: Self.pad, y: y,
                           width: bounds.width - Self.pad * 2,
                           height: Self.rowHeight)
            let on = i == lit
            if on {
                NSColor.selectedContentBackgroundColor.setFill()
                NSBezierPath(roundedRect: r, xRadius: 5, yRadius: 5).fill()
            }
            // Its thumbnail, or its kind's symbol.
            let t = NSRect(x: r.minX + 4, y: r.minY + 3, width: 24,
                           height: 24)
            NSGraphicsContext.saveGraphicsState()
            NSBezierPath(roundedRect: t, xRadius: 4, yRadius: 4).addClip()
            if let cg = c.thumb {
                let s = max(t.width / CGFloat(cg.width),
                            t.height / CGFloat(cg.height))
                let dw = CGFloat(cg.width) * s, dh = CGFloat(cg.height) * s
                // Flipped view: the image drawn upright through NSImage.
                NSImage(cgImage: cg, size: NSSize(width: dw, height: dh))
                    .draw(in: NSRect(x: t.midX - dw / 2, y: t.midY - dh / 2,
                                     width: dw, height: dh))
            } else {
                NSColor.quaternaryLabelColor.setFill()
                t.fill()
                let symbol = c.itemKind == "audio" ? "waveform"
                    : c.itemKind == "video" ? "film"
                    : c.itemKind == "refmod" ? "person.crop.square"
                    : "photo"
                if let img = NSImage(systemSymbolName: symbol,
                                     accessibilityDescription: nil) {
                    img.draw(in: t.insetBy(dx: 5, dy: 5))
                }
            }
            NSGraphicsContext.restoreGraphicsState()
            let ink: NSColor = on ? .alternateSelectedControlTextColor
                : .labelColor
            let dim: NSColor = on ? .alternateSelectedControlTextColor
                : .secondaryLabelColor
            let label = NSAttributedString(string: c.short, attributes: [
                .font: bold, .foregroundColor: ink])
            let ls = label.size()
            label.draw(at: NSPoint(x: t.maxX + 8,
                                   y: r.midY - ls.height / 2))
            let name = NSAttributedString(string: c.name, attributes: [
                .font: plain, .foregroundColor: dim])
            name.draw(at: NSPoint(x: t.maxX + 8 + max(ls.width, 22) + 8,
                                  y: r.midY - name.size().height / 2))
        }
    }
}

struct PromptMargin: NSViewRepresentable {
    let model: AppModel

    final class Margin: NSView {
        var text: () -> NSTextView? = { nil }

        override init(frame: NSRect) {
            super.init(frame: frame)
            registerForDraggedTypes(DroppedMedia.pasteboardTypes)
        }

        required init?(coder: NSCoder) { fatalError("not used") }

        override func mouseDown(with event: NSEvent) {
            if let t = text() { window?.makeFirstResponder(t) }
        }

        override func draggingEntered(_ sender: NSDraggingInfo)
            -> NSDragOperation {
            text()?.draggingEntered(sender) ?? []
        }

        override func draggingUpdated(_ sender: NSDraggingInfo)
            -> NSDragOperation {
            text()?.draggingUpdated(sender) ?? []
        }

        override func draggingExited(_ sender: NSDraggingInfo?) {
            text()?.draggingExited(sender)
        }

        override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
            text()?.performDragOperation(sender) ?? false
        }
    }

    func makeNSView(context: Context) -> Margin {
        let v = Margin()
        v.text = { [weak model] in model?.promptTextView }
        return v
    }

    func updateNSView(_ v: Margin, context: Context) {}
}

/// SwiftUI host: keeps `model.prompt` (the text) and
/// `model.promptMentions` (the staged media it mentions, in order) in
/// sync -- the mentions drawn as the row has them, those of media taken
/// out of the row taken out of the text -- and reports the height the
/// text needs so the box can grow smoothly, and how many lines it takes.
///
/// Two sizes once the text runs past two lines: the box grows with it up
/// to `maxHeight`, or -- `compact` -- stays three rows tall and scrolls,
/// with a scroll bar that stays visible so the hidden lines are evident.
struct PromptEditor: NSViewRepresentable {
    let model: AppModel
    @Binding var height: CGFloat
    @Binding var dropTargeted: Bool
    /// Lines the text takes as wrapped, an empty last line included.
    @Binding var lines: Int
    var compact = false
    var minHeight: CGFloat = 60
    var maxHeight: CGFloat = 240
    /// How tall the box would be not compact: what it grows back to.
    var fullHeight: Binding<CGFloat>?
    /// Text to mark wherever it occurs (the title bar's search).
    var highlight = ""
    /// Room around the text: the box's own, or immersive editing's wider
    /// margins.
    var inset = PromptEditor.inset
    /// The agent's chat input (AgentChat): Return sends, ⇧Return (⌥Return)
    /// breaks the line.
    var chat = false

    /// The prompt's type: Georgia -- a serif keeps a long prompt, as a
    /// model's template makes it, readable -- falling back to the system's
    /// own for what it has no glyphs for: Chinese (and Japanese, Korean)
    /// in the system's sans, as it is.
    static let font: NSFont = {
        let size: CGFloat = 15
        let system = NSFont.systemFont(ofSize: size)
        guard let georgia = NSFont(name: "Georgia", size: size) else {
            return system
        }
        // The system font's own fallbacks for these languages (PingFang
        // for Chinese): Georgia's would pick a serif (Songti).
        let langs = Locale.preferredLanguages
            + ["zh-Hans", "zh-Hant", "ja", "ko"]
        let cascade = CTFontCopyDefaultCascadeListForLanguages(
            system as CTFont, langs as CFArray) as? [NSFontDescriptor] ?? []
        let d = georgia.fontDescriptor.addingAttributes(
            [.cascadeList: cascade])
        return NSFont(descriptor: d, size: size) ?? georgia
    }()
    /// A paragraph of Latin text: its lines 1.1x apart, a little room
    /// after it. A paragraph with Chinese (Japanese, Korean) in it keeps
    /// the system's own spacing.
    static let latinParagraph: NSParagraphStyle = {
        let p = NSMutableParagraphStyle()
        p.lineHeightMultiple = 1.1
        p.paragraphSpacing = 5
        return p
    }()
    static let cjkParagraph = NSParagraphStyle.default
    /// A fenced block's line of code: no room between lines.
    static let codeParagraph: NSParagraphStyle = {
        let p = NSMutableParagraphStyle()
        p.lineHeightMultiple = 1
        p.paragraphSpacing = 0
        return p
    }()
    static let inset = NSSize(width: 14, height: 17)
    /// The chat input's: a line and its room.
    static let chatInset = NSSize(width: 10, height: 10)
    static let chatMinHeight: CGFloat = 40

    /// Han, kana, Hangul, and their punctuation: CJK text.
    nonisolated static func hasCJK(_ s: String) -> Bool {
        s.unicodeScalars.contains {
            switch $0.value {
            case 0x3000...0x303F, 0x3040...0x30FF, 0x3400...0x4DBF,
                 0x4E00...0x9FFF, 0xAC00...0xD7AF, 0xF900...0xFAFF,
                 0xFF00...0xFFEF, 0x20000...0x2FA1F: true
            default: false
            }
        }
    }

    @MainActor
    final class Coordinator: NSObject, NSTextViewDelegate {
        var parent: PromptEditor
        var revision = -1
        weak var textView: PromptTextView?
        weak var scrollView: NSScrollView?
        var wasCompact = false
        var marked = ""
        /// The row as the mentions were last drawn from it.
        var drawnFrom = ""
        /// The tag being edited: where it is, its editor, digits typed.
        var editingTagAt: Int?
        var tagEditor: NSPopover?
        var typedDigits = ""
        /// Markdown as last drawn: on or off, and the paragraph whose
        /// markers show (the caret's).
        var markdownOn: Bool?
        var caretParagraph = NSRange(location: NSNotFound, length: 0)
        /// CODE (DESIGN §10c): the language of the tab open, its strings'
        /// and comments' ranges (brackets there are none), its gutter.
        var code: String?
        var codeSkip: [NSRange] = []
        weak var ruler: LineNumberRuler?
        /// Typing as words had it, before code took over.
        var wordsSpelling: Bool?
        /// "@" REFERENCES (DESIGN §10c): the list open under an "@" typed
        /// before the caret, the sequence it filters by, where an Escape
        /// shut it (not opened again for that "@"), and an "@" sequence
        /// a space was just typed after -- made a tag once the space is
        /// in, an edit of its own that ⌘Z takes back.
        var atPicker: NSPopover?
        var atQuery: (range: NSRange, token: String)?
        var atChoices: [RefChoice] = []
        var atDismissed: Int?
        var atSpace: (range: NSRange, token: String)?

        init(_ p: PromptEditor) { parent = p }

        /// Code or words: the text's look, its gutter, what typing does.
        func setCode(_ language: String?) {
            guard language != code, let tv = textView,
                  let scroll = scrollView else { return }
            code = language
            tv.codeLanguage = language
            if language != nil {
                wordsSpelling = wordsSpelling
                    ?? tv.isContinuousSpellCheckingEnabled
                tv.isContinuousSpellCheckingEnabled = false
                tv.isAutomaticSpellingCorrectionEnabled = false
                tv.isAutomaticTextReplacementEnabled = false
                tv.typingAttributes = CodeEditing.typing
                if ruler == nil {
                    let r = LineNumberRuler(scrollView: scroll, textView: tv)
                    scroll.verticalRulerView = r
                    ruler = r
                }
                scroll.hasVerticalRuler = true
                scroll.rulersVisible = true
                markdownOn = nil
                codeSkip = CodeEditing.paint(tv, language: language ?? "")
                ruler?.refresh()
            } else {
                scroll.rulersVisible = false
                if let w = wordsSpelling {
                    tv.isContinuousSpellCheckingEnabled = w
                }
                tv.typingAttributes = [
                    .font: PromptEditor.font,
                    .foregroundColor: NSColor.labelColor,
                    .paragraphStyle: PromptEditor.latinParagraph]
                // The code's look gone: words in the words' type again.
                if let storage = tv.textStorage, storage.length > 0 {
                    storage.addAttributes(tv.typingAttributes, range:
                        NSRange(location: 0, length: storage.length))
                }
                showBrackets(nil)
                codeSkip = []
                styleParagraphs()
                styleMarkdown()
            }
        }

        /// The bracket beside the caret and its match marked -- the last
        /// ones let go -- or nothing (`nil`: words).
        func matchBrackets() {
            guard let tv = textView, code != nil else { return }
            showBrackets(CodeEditing.brackets(tv, skip: codeSkip))
        }

        private func showBrackets(_ b: (ranges: [NSRange], matched: Bool)?) {
            guard let tv = textView, let lm = tv.layoutManager else { return }
            let length = (tv.string as NSString).length
            for r in tv.bracketMarks where NSMaxRange(r) <= length {
                lm.removeTemporaryAttribute(.backgroundColor,
                                            forCharacterRange: r)
            }
            tv.bracketMarks = b?.ranges ?? []
            tv.bracketsMatched = b?.matched ?? true
            guard let b else { return }
            let tint = b.matched
                ? NSColor.controlAccentColor.withAlphaComponent(0.28)
                : NSColor.systemRed.withAlphaComponent(0.35)
            for r in b.ranges where NSMaxRange(r) <= length {
                lm.addTemporaryAttribute(.backgroundColor, value: tint,
                                         forCharacterRange: r)
            }
        }

        /// In the agent's chat, Return SENDS -- Start, as the Send button
        /// -- and ⇧Return or ⌥Return breaks the line. (An input method
        /// composing takes its own Return: it never comes here.)
        func textView(_ textView: NSTextView,
                      doCommandBy selector: Selector) -> Bool {
            // The "@" list open: ↑ ↓ move in it, Return or Tab take the
            // one lit, Escape shuts it.
            if atPicker?.isShown == true, let view = atView {
                switch selector {
                case #selector(NSResponder.moveDown(_:)):
                    view.move(1)
                    return true
                case #selector(NSResponder.moveUp(_:)):
                    view.move(-1)
                    return true
                case #selector(NSResponder.insertNewline(_:)),
                     #selector(NSResponder.insertTab(_:)):
                    if view.lit < atChoices.count {
                        pickAt(atChoices[view.lit])
                    }
                    return true
                case #selector(NSResponder.cancelOperation(_:)):
                    atDismissed = atQuery?.range.location
                    closeAt()
                    return true
                default:
                    break
                }
            }
            // Code: Return keeps the line's indent, Tab puts in spaces.
            if code != nil, !parent.chat, textView.isEditable {
                switch selector {
                case #selector(NSResponder.insertNewline(_:)):
                    CodeEditing.newline(textView)
                    return true
                case #selector(NSResponder.insertTab(_:)):
                    CodeEditing.tab(textView)
                    return true
                default:
                    return false
                }
            }
            guard parent.chat else { return false }
            switch selector {
            case #selector(NSResponder.insertNewline(_:)):
                let flags = NSApp.currentEvent?.modifierFlags ?? []
                if flags.contains(.shift) || flags.contains(.option) {
                    textView.insertNewlineIgnoringFieldEditor(nil)
                } else {
                    parent.model.startPressed()
                }
                return true
            case #selector(NSResponder.insertLineBreak(_:)):
                textView.insertNewlineIgnoringFieldEditor(nil)
                return true
            default:
                return false
            }
        }

        func textDidChange(_ notification: Notification) {
            // Typed (the person's change, never a load): the editor is
            // being edited.
            if parent.model.promptImmersive {
                parent.model.editorEdited = true
            }
            sync()
            if let typed = atSpace {
                atSpace = nil
                // After this change: its own undo step, so ⌘Z gives the
                // "@" sequence back as typed (DESIGN §10c).
                DispatchQueue.main.async { [weak self] in
                    self?.translateAt(typed)
                }
            }
            refreshAt()
        }

        func sync() {
            guard let tv = textView, let storage = tv.textStorage else {
                return
            }
            // An input method's unconfirmed text (Pinyin, Kana, ...): the
            // storage left alone until it is committed or cancelled, which
            // syncs. Restyled under it -- fonts re-set, CJK fonts
            // substituted again -- the composition was laid out at the
            // start of its run of CJK text, over the words there, and the
            // input method's panel went with it.
            if tv.hasMarkedText() {
                measure()
                return
            }
            // Tags typed or pasted as text become tags: an edit of its
            // own, which syncs again. Code keeps its text as typed, drawn
            // as code.
            if let language = code {
                codeSkip = CodeEditing.paint(tv, language: language)
                ruler?.refresh()
            } else {
                if tv.convertTypedTags() { return }
                styleParagraphs()
                styleMarkdown()
            }
            let (marked, items) = PromptEditor.marked(storage)
            let text = marked.replacingOccurrences(of: "\u{FFFC}", with: "")
            let model = parent.model
            if model.prompt != text || model.promptMentions != items
                || model.promptMarked != marked {
                model.prompt = text
                model.promptMarked = marked
                model.promptMentions = items
                model.promptChanged()
            }
            measure()
            mark(parent.highlight, reveal: false)
            matchBrackets()
        }

        /// Each paragraph's spacing: a Latin one 1.1x, a CJK one the
        /// system's (PromptEditor.latinParagraph); typing follows the one
        /// at the caret.
        func styleParagraphs() {
            if let tv = textView { PromptEditor.styleParagraphs(tv) }
        }

        /// Markdown drawn as it reads (PromptMarkdown): every span's
        /// style; its markers dimmed in the caret's paragraph, hidden
        /// elsewhere. Off: the text as typed. Attributes only -- the
        /// characters, and so the prompt, are untouched.
        func styleMarkdown() {
            guard let tv = textView, code == nil else { return }
            let on = parent.model.promptMarkdown
            caretParagraph = PromptEditor.caretParagraph(of: tv)
            // Nothing drawn before, and nothing to draw: leave the text.
            if markdownOn == false && !on { return }
            markdownOn = on
            PromptEditor.paintMarkdown(tv, on: on, caret: caretParagraph)
        }

        // MARK: Editing a tag (DESIGN §10c)

        /// A tag selected -- clicked, or the caret run over it -- opens its
        /// editor: its kind from a pop-up, its place typed or stepped.
        /// Digits typed while it is selected are its place.
        func textViewDidChangeSelection(_ notification: Notification) {
            // Composing: the selection is the input method's (sync).
            guard let tv = textView, !tv.hasMarkedText() else { return }
            if code != nil {
                matchBrackets()
                ruler?.needsDisplay = true
                return
            }
            // Another paragraph: its markers show, the last one's hide.
            if parent.model.promptMarkdown, let ns = tv.textStorage?.string
                as NSString? {
                let sel = tv.selectedRange()
                let at = min(sel.location, ns.length)
                let para = ns.paragraphRange(for: NSRange(
                    location: at, length: min(sel.length, ns.length - at)))
                if !NSEqualRanges(para, caretParagraph) {
                    styleMarkdown()
                    measure()
                }
            }
            refreshAt()
            if let sel = tv.selectedTag {
                if editingTagAt != sel.location { typedDigits = "" }
                editingTagAt = sel.location
                showTagEditor(sel.tag, at: sel.location)
            } else {
                editingTagAt = nil
                typedDigits = ""
                if tagEditor?.isShown == true { tagEditor?.close() }
            }
        }

        func textView(_ textView: NSTextView,
                      clickedOn cell: any NSTextAttachmentCellProtocol,
                      in cellFrame: NSRect, at charIndex: Int) {
            guard let storage = textView.textStorage,
                  charIndex < storage.length,
                  storage.attribute(.attachment, at: charIndex,
                                    effectiveRange: nil) is RefTagAttachment
            else { return }
            textView.setSelectedRange(NSRange(location: charIndex,
                                              length: 1))
        }

        func textView(_ textView: NSTextView,
                      shouldChangeTextIn range: NSRange,
                      replacementString s: String?) -> Bool {
            // A space typed right after an "@" sequence naming a row item
            // as the model numbers it: the sequence becomes its tag once
            // the space is in (textDidChange). Only that sequence.
            if s == " ", range.length == 0, let tv = self.textView,
               !tv.hasMarkedText(), atEnabled,
               let q = Self.atToken(tv.string as NSString, before:
                                        range.location),
               choice(exactly: q.token) != nil {
                atSpace = q
            }
            guard let tv = self.textView, let sel = tv.selectedTag,
                  range == NSRange(location: sel.location, length: 1),
                  let s else { return true }
            // Digits: the tag's place, as a person counts (1 the first).
            if !s.isEmpty, s.count <= 6,
               s.allSatisfy({ $0.isASCII && $0.isNumber }) {
                typedDigits = String((typedDigits + s).suffix(6))
                retag(sel.location, kind: sel.tag.kind)
                return false
            }
            // Delete takes a digit back while there are typed ones.
            if s.isEmpty, !typedDigits.isEmpty {
                typedDigits.removeLast()
                retag(sel.location, kind: sel.tag.kind)
                return false
            }
            return true
        }

        private func retag(_ at: Int, kind: String) {
            let n = max(1, Int(typedDigits) ?? 1)
            // After this change has been refused: an edit of its own.
            DispatchQueue.main.async { [weak self] in
                self?.textView?.setTag(at: at, kind: kind, index: n - 1)
            }
        }

        // MARK: "@" references (DESIGN §10c)

        /// Words, not code or the agent's chat, with something in the
        /// row a tag can name.
        var atEnabled: Bool {
            code == nil && !parent.chat
                && parent.model.promptAttachments.contains {
                    AppModel.refKind($0.namedAs) != nil
                }
        }

        /// The "@" sequence ending at `end`: "@", then up to eight
        /// letters and digits, the "@" at the text's start or after a
        /// space, a line, a mention or an opening bracket -- not inside a
        /// word (an address) -- or right after a CJK character: words
        /// there run on with no space between them.
        static func atToken(_ ns: NSString, before end: Int)
            -> (range: NSRange, token: String)? {
            guard end <= ns.length else { return nil }
            var i = end
            while i > 0, end - i <= 8 {
                let c = ns.character(at: i - 1)
                guard c < 128, let u = UnicodeScalar(c),
                      CharacterSet.alphanumerics.contains(u) else { break }
                i -= 1
            }
            guard end - i <= 8, i > 0, ns.character(at: i - 1) == 0x40 else {
                return nil
            }
            let at = i - 1
            if at > 0 {
                let p = ns.character(at: at - 1)
                let opens: Set<unichar> = [0x28, 0x5B, 0x7B, 0x22, 0x27,
                                           0x201C, 0x2018, 0xFFFC]
                let blank = UnicodeScalar(p).map {
                    CharacterSet.whitespacesAndNewlines.contains($0)
                } ?? false
                guard blank || opens.contains(p)
                        || isCJK(ns, before: at) else { return nil }
            }
            return (NSRange(location: at, length: end - at),
                    ns.substring(with: NSRange(location: i,
                                               length: end - i)))
        }

        /// The character before `end` is Chinese, Japanese or Korean --
        /// an ideograph (its extensions past the first plane too), kana,
        /// hangul, their punctuation or full-width forms.
        static func isCJK(_ ns: NSString, before end: Int) -> Bool {
            guard end > 0 else { return false }
            let c = ns.character(at: end - 1)
            switch c {
            case 0x1100...0x11FF, 0x2E80...0x2FDF, 0x3000...0x30FF,
                 0x3100...0x31FF, 0x3400...0x4DBF, 0x4E00...0x9FFF,
                 0xA960...0xA97F, 0xAC00...0xD7AF, 0xF900...0xFAFF,
                 0xFE30...0xFE4F, 0xFF00...0xFFEF:
                return true
            case 0xDC00...0xDFFF:
                // A pair's second half: planes 2 and 3 are ideographs.
                guard end > 1 else { return false }
                let h = ns.character(at: end - 2)
                return (0xD840...0xD8BF).contains(h)
            default:
                return false
            }
        }

        /// The row's items a tag can name, as the chosen model calls
        /// them, in the row's order.
        func refChoices() -> [RefChoice] {
            let model = parent.model
            let names = model.refNames()
            return model.promptAttachments.compactMap { att in
                guard let n = names[att.id] else { return nil }
                return RefChoice(id: att.id, kind: n.kind, index: n.index,
                                 short: n.short,
                                 name: RefChoice.cut(model.rowItemName(att)),
                                 thumb: model.referenceThumbs[att.id],
                                 itemKind: att.kind)
            }
        }

        /// The item `token` names exactly, as the list shows it (case
        /// aside).
        func choice(exactly token: String) -> RefChoice? {
            guard !token.isEmpty else { return nil }
            return refChoices().first {
                $0.short.caseInsensitiveCompare(token) == .orderedSame
            }
        }

        /// The list follows the "@" before the caret: opened, filtered,
        /// lit -- shut where there is none, nothing matches, or Escape
        /// shut it for this one.
        func refreshAt() {
            guard let tv = textView, tv.window != nil, tv.isEditable,
                  !tv.hasMarkedText(), atEnabled,
                  tv.selectedRange().length == 0,
                  let q = Self.atToken(tv.string as NSString,
                                       before: tv.selectedRange().location)
            else {
                atDismissed = nil
                closeAt()
                return
            }
            if atDismissed == q.range.location { closeAt(); return }
            atDismissed = nil
            let all = refChoices()
            let shown = q.token.isEmpty ? all : all.filter {
                $0.short.lowercased().hasPrefix(q.token.lowercased())
            }
            guard !shown.isEmpty else { closeAt(); return }
            atQuery = q
            atChoices = shown
            // Lit: the one named exactly, else the first.
            let lit = shown.firstIndex {
                $0.short.caseInsensitiveCompare(q.token) == .orderedSame
            } ?? 0
            let rect = tv.rect(ofCharacter: q.range.location)
            if let pop = atPicker, pop.isShown, let view = atView {
                view.show(shown, lit: lit)
                pop.contentSize = view.fitting
                pop.positioningRect = rect
                return
            }
            let view = RefPickerView()
            view.onPick = { [weak self] i in
                guard let self, i < self.atChoices.count else { return }
                self.pickAt(self.atChoices[i])
            }
            view.show(shown, lit: lit)
            let c = NSViewController()
            c.view = view
            let pop = NSPopover()
            pop.contentViewController = c
            pop.contentSize = view.fitting
            pop.behavior = .semitransient
            pop.animates = false
            pop.show(relativeTo: rect, of: tv, preferredEdge: .maxY)
            atPicker = pop
            // Typing stays in the text: it filters the list.
            tv.window?.makeFirstResponder(tv)
        }

        var atView: RefPickerView? {
            atPicker?.contentViewController?.view as? RefPickerView
        }

        func closeAt() {
            atQuery = nil
            atChoices = []
            if atPicker?.isShown == true { atPicker?.close() }
            atPicker = nil
        }

        /// One picked from the list: the "@" sequence made its tag and a
        /// space -- an edit of its own (the typing before it apart), so
        /// ⌘Z gives the sequence back.
        func pickAt(_ c: RefChoice) {
            guard let q = atQuery else { return }
            replaceAt(q.range, with: c, space: true)
        }

        /// The "@" sequence a space was typed after, made its tag -- if
        /// it is still there as typed, the space after it, and still
        /// names an item.
        func translateAt(_ typed: (range: NSRange, token: String)) {
            guard let tv = textView else { return }
            let ns = tv.string as NSString
            let r = typed.range
            guard NSMaxRange(r) < ns.length,
                  ns.substring(with: r) == "@" + typed.token,
                  ns.character(at: NSMaxRange(r)) == 0x20,
                  let c = choice(exactly: typed.token) else { return }
            replaceAt(r, with: c, space: false)
        }

        private func replaceAt(_ r: NSRange, with c: RefChoice,
                               space: Bool) {
            guard let tv = textView, let storage = tv.textStorage,
                  NSMaxRange(r) <= storage.length else { return }
            let caret = tv.selectedRange()
            let piece = NSMutableAttributedString(
                attributedString: tv.tagPiece(kind: c.kind, index: c.index))
            if space {
                piece.append(NSAttributedString(
                    string: " ",
                    attributes: tv.typingAttributes.filter {
                        $0.key != .attachment
                    }))
            }
            // The typing before it its own step, this one apart.
            tv.breakUndoCoalescing()
            guard tv.shouldChangeText(in: r, replacementString: piece.string)
            else { return }
            storage.replaceCharacters(in: r, with: piece)
            tv.didChangeText()
            tv.undoManager?.setActionName(
                String(localized: "Insert Reference"))
            let shift = r.length - piece.length
            let at = space ? r.location + piece.length
                : caret.location >= NSMaxRange(r)
                    ? caret.location - shift : r.location + piece.length
            tv.setSelectedRange(NSRange(
                location: min(at, storage.length), length: 0))
            tv.breakUndoCoalescing()
            closeAt()
        }

        private func showTagEditor(_ tag: RefTagAttachment, at: Int) {
            guard let tv = textView, tv.window != nil else { return }
            let rect = tv.rect(ofCharacter: at)
            if let pop = tagEditor, pop.isShown,
               let c = pop.contentViewController as? RefTagEditor {
                c.show(kind: tag.kind, index: tag.index)
                pop.positioningRect = rect
                return
            }
            let c = RefTagEditor()
            c.onChange = { [weak self] kind, index in
                guard let self, let at = self.editingTagAt else { return }
                self.typedDigits = ""
                self.textView?.setTag(at: at, kind: kind, index: index)
            }
            c.loadViewIfNeeded()
            c.show(kind: tag.kind, index: tag.index)
            let pop = NSPopover()
            pop.contentViewController = c
            pop.behavior = .semitransient
            pop.animates = false
            pop.show(relativeTo: rect, of: tv, preferredEdge: .maxY)
            tagEditor = pop
            // Typing stays in the text: digits there are its place too.
            tv.window?.makeFirstResponder(tv)
        }

        /// Mark every occurrence of `query` as Find does, with temporary
        /// attributes (never saved with the text); a new query brings the
        /// first one into view.
        func mark(_ query: String, reveal: Bool) {
            guard let tv = textView, let lm = tv.layoutManager else { return }
            let text = tv.string as NSString
            lm.removeTemporaryAttribute(
                .backgroundColor,
                forCharacterRange: NSRange(location: 0, length: text.length))
            lm.removeTemporaryAttribute(
                .foregroundColor,
                forCharacterRange: NSRange(location: 0, length: text.length))
            marked = query
            let q = query.trimmingCharacters(in: .whitespaces)
            guard !q.isEmpty else { return }
            var first: NSRange?
            var from = 0
            while from < text.length {
                let r = text.range(
                    of: q, options: [.caseInsensitive, .diacriticInsensitive],
                    range: NSRange(location: from, length: text.length - from))
                guard r.location != NSNotFound else { break }
                lm.addTemporaryAttributes(
                    [.backgroundColor: NSColor.findHighlightColor,
                     .foregroundColor: NSColor.black],
                    forCharacterRange: r)
                if first == nil { first = r }
                from = r.location + max(r.length, 1)
            }
            if reveal, let first { tv.scrollRangeToVisible(first) }
        }

        func measure() {
            guard let tv = textView, let lm = tv.layoutManager,
                  let tc = tv.textContainer else { return }
            lm.ensureLayout(for: tc)
            let inset = parent.inset.height * 2
            let used = lm.usedRect(for: tc).height + inset
            var n = 0
            lm.enumerateLineFragments(forGlyphRange: lm.glyphRange(for: tc)) {
                _, _, _, _, _ in n += 1
            }
            // The line after a final newline (or of empty text).
            if lm.extraLineFragmentTextContainer != nil { n += 1 }

            let rows = ceil(3 * lm.defaultLineHeight(for: PromptEditor.font)
                            * PromptEditor.latinParagraph.lineHeightMultiple
                            + inset)
            let cap = parent.compact ? rows : max(rows, parent.maxHeight)
            let h = min(max(parent.minHeight, ceil(used)), cap)
            let full = min(max(parent.minHeight, ceil(used)),
                           max(rows, parent.maxHeight))
            if let f = parent.fullHeight, abs(full - f.wrappedValue) > 0.5 {
                DispatchQueue.main.async { f.wrappedValue = full }
            }
            // Switching size keeps the caret in view -- once the box has
            // its new height, or the clip view keeps the first lines.
            let reveal = parent.compact != wasCompact
            wasCompact = parent.compact
            if abs(h - parent.height) > 0.5 {
                DispatchQueue.main.async {
                    withAnimation(.smooth(duration: 0.25)) {
                        self.parent.height = h
                    } completion: {
                        if reveal { tv.scrollRangeToVisible(tv.selectedRange()) }
                    }
                }
            } else if reveal {
                DispatchQueue.main.async {
                    tv.scrollRangeToVisible(tv.selectedRange())
                }
            }
            if n != parent.lines {
                DispatchQueue.main.async {
                    withAnimation(.smooth(duration: 0.2)) {
                        self.parent.lines = n
                    }
                }
            }
            // Compact and cut short: a scroll bar that stays. The legacy
            // style narrows the text; the wrap that follows cannot undo
            // the overflow, so this settles.
            if let scroll = scrollView {
                let bar = parent.compact && used > cap + 0.5
                let style: NSScroller.Style = bar ? .legacy : .overlay
                if scroll.scrollerStyle != style {
                    scroll.scrollerStyle = style
                    scroll.autohidesScrollers = !bar
                }
            }
        }
    }

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeNSView(context: Context) -> NSScrollView {
        // TextKit 1, explicitly: exact used-rect measurement for the
        // growing box, and plain image attachments.
        let storage = NSTextStorage()
        let layout = NSLayoutManager()
        storage.addLayoutManager(layout)
        let container = NSTextContainer(
            size: NSSize(width: 0, height: CGFloat.greatestFiniteMagnitude))
        container.widthTracksTextView = true
        layout.addTextContainer(container)

        let tv = PromptTextView(frame: .zero, textContainer: container)
        tv.delegate = context.coordinator
        tv.isRichText = true           // attachments live in the storage
        tv.importsGraphics = false     // ...but only ours
        tv.allowsUndo = true
        tv.drawsBackground = false
        tv.isVerticallyResizable = true
        tv.isHorizontallyResizable = false
        // Free to grow past the visible rows: that is what scrolls.
        tv.minSize = .zero
        tv.maxSize = NSSize(width: CGFloat.greatestFiniteMagnitude,
                            height: CGFloat.greatestFiniteMagnitude)
        tv.autoresizingMask = [.width]
        tv.textContainerInset = NSSize(width: inset.width, height: 0)
        tv.font = Self.font
        tv.textColor = .labelColor
        tv.insertionPointColor = .controlAccentColor
        tv.typingAttributes = [.font: Self.font,
                               .foregroundColor: NSColor.labelColor,
                               .paragraphStyle: Self.latinParagraph]
        tv.isAutomaticQuoteSubstitutionEnabled = false
        tv.isAutomaticDashSubstitutionEnabled = false
        tv.registerForDraggedTypes(DroppedMedia.pasteboardTypes)
        tv.onDropTargeted = { t in
            DispatchQueue.main.async { dropTargeted = t }
        }
        tv.onFilesDropped = { urls in
            // The stage's own drag file: the stage captured instead.
            if urls.count == 1, model.isStageDrag(urls[0]) {
                return model.addStageToPrompt()
            }
            return model.addReferences(urls)
        }
        tv.onAssetsDropped = { ids in model.addAssetReferences(ids) }
        tv.onFolderDropped = { folder in model.addFolderReferences(folder) }
        tv.onSkillsDropped = { urls in model.stageSkills(urls) }
        tv.onStageDropped = { model.addStageToPrompt() }
        tv.onMediaTaken = { model.stageDropped($0) }
        tv.mentionImage = { id in Self.mentionImage(id, model) }
        tv.refTagImage = { kind, index in
            Self.refTagImage(kind, index, model)
        }
        tv.onClick = { model.clearReferenceFocus() }
        // The prompt the toolbar's B / I / U format (PromptBar).
        tv.onFocus = { [weak tv] in model.promptTextView = tv }
        tv.onFocusChange = { [weak coordinator = context.coordinator] in
            guard let coordinator, coordinator.code == nil,
                  coordinator.parent.model.promptMarkdown else { return }
            coordinator.styleMarkdown()
            coordinator.measure()
        }
        model.promptTextView = tv
        model.promptBox = tv
        context.coordinator.textView = tv

        let scroll = PromptScrollView()
        scroll.takesKeyboard = { !model.promptKeepsOffKeyboard }
        scroll.documentView = tv
        scroll.drawsBackground = false
        scroll.automaticallyAdjustsContentInsets = false
        scroll.contentInsets = NSEdgeInsets(top: inset.height, left: 0,
                                            bottom: inset.height,
                                            right: 0)
        scroll.verticalScroller = KnobScroller()
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.scrollerStyle = .overlay
        scroll.registerForDraggedTypes(DroppedMedia.pasteboardTypes)
        context.coordinator.scrollView = scroll
        context.coordinator.wasCompact = compact
        return scroll
    }

    /// The box out of the window -- the timeline in its place -- and its
    /// text with it: its typing steps go too. They are on the window's
    /// undo manager, which does not keep what they act on: ⌘Z in the box
    /// made again replayed them on the freed text and Valtz crashed
    /// (2026-10-17). Clear's stay -- the model's, not this text's.
    static func dismantleNSView(_ scroll: NSScrollView,
                                coordinator: Coordinator) {
        Self.dropUndo(of: coordinator.textView,
                      model: coordinator.parent.model)
    }

    /// The window's steps on `tv`'s text, as the view goes (it may be out
    /// of the window already: the editor's window's manager, then).
    static func dropUndo(of tv: NSTextView?, model: AppModel) {
        guard let tv, let storage = tv.textStorage,
              let um = tv.undoManager ?? model.editorWindow?.undoManager
        else { return }
        um.removeAllActions(withTarget: storage)
        // The Edit menu's titles -- after this update, not inside it.
        DispatchQueue.main.async { model.refreshTextUndo() }
    }

    func updateNSView(_ scroll: NSScrollView, context: Context) {
        context.coordinator.parent = self
        guard let tv = context.coordinator.textView else { return }
        // A text asset something was made from: read, not written.
        // A voice-over's: no prompt taken.
        let editable = !model.activeTabReadOnly && !model.inVoiceOver
        if tv.isEditable != editable { tv.isEditable = editable }
        // A code tab or words: set before its text is put in, which takes
        // its typing's look.
        context.coordinator.setCode(chat ? nil : model.promptCodeLanguage)
        if context.coordinator.revision != model.promptRevision {
            context.coordinator.revision = model.promptRevision
            replaceText(in: tv, with: model.prompt)
            // Tags became pictures: the model's text follows the view.
            let coordinator = context.coordinator
            DispatchQueue.main.async { coordinator.sync() }
        }
        // The row changed (order, the base, a thumbnail, one taken out):
        // the mentions follow it.
        // What the chosen model calls each item is part of it: another
        // model (or base, keyframe) numbers them otherwise, and the tags
        // and mentions are drawn again with the new names.
        let names = model.refNames()
        let row = model.promptAttachments.map {
            "\($0.id)\($0.kind)\($0.isBase)\(model.referenceThumbs[$0.id] != nil)"
                + (names[$0.id].map { "\($0.short)|\($0.long)" } ?? "")
                + (model.referenceNumber($0).map(String.init) ?? "")
        }.joined(separator: ",")
        if row != context.coordinator.drawnFrom {
            context.coordinator.drawnFrom = row
            let staged = Set(model.promptAttachments.map(\.id))
            // A tag's place filled in, emptied or another medium now: its
            // thumbnail drawn again (or none, in red).
            tv.refreshTags()
            context.coordinator.refreshAt()
            if tv.refreshMentions(staged: staged) {
                let coordinator = context.coordinator
                DispatchQueue.main.async { coordinator.sync() }
            }
        }
        // Markdown drawn as it reads, or as typed: switched.
        if context.coordinator.code == nil,
           context.coordinator.markdownOn != nil,
           context.coordinator.markdownOn != model.promptMarkdown {
            context.coordinator.styleMarkdown()
        }
        context.coordinator.measure()
        if context.coordinator.marked != highlight {
            context.coordinator.mark(highlight, reveal: true)
        }
    }

    /// A positional tag's look: bound to what the row has at its place
    /// (its thumbnail), or not yet.
    @MainActor
    static func refTagImage(_ kind: String, _ index: Int,
                            _ model: AppModel) -> NSImage {
        let item = model.rowItem(kind: kind, index: index)
        return PromptTextView.refTagChip(
            kind: kind, index: index, bound: item != nil,
            thumb: item.flatMap { model.referenceThumbs[$0.id] },
            label: item.flatMap { model.refNames()[$0.id]?.long })
    }

    /// A staged medium as its mention: its thumbnail, its number, the
    /// base's ring.
    @MainActor
    static func mentionImage(_ id: UUID, _ model: AppModel) -> NSImage {
        guard let item = model.promptAttachments.first(where: { $0.id == id })
        else { return PromptTextView.mentionChip(nil, kind: "file",
                                                  number: nil, base: false) }
        return PromptTextView.mentionChip(
            model.referenceThumbs[id], kind: item.kind,
            number: model.referenceNumber(item), base: item.isBase)
    }

    /// The text as the core reads it: a mention a U+FFFC (its medium in
    /// `items`), a tag its text ("<valtz_ref_img_0>").
    @MainActor
    static func marked(_ storage: NSTextStorage) -> (String, [UUID]) {
        var items: [UUID] = []
        var marked = ""
        let all = storage.string as NSString
        storage.enumerateAttribute(
            .attachment, in: NSRange(location: 0, length: storage.length)
        ) { value, range, _ in
            if let a = value as? MentionAttachment {
                items.append(a.item)
                marked += "\u{FFFC}"
            } else if let a = value as? RefTagAttachment {
                marked += a.tag
            } else {
                marked += all.substring(with: range)
            }
        }
        return (marked, items)
    }

    /// Replace the words -- the staged media stay in the row. With the
    /// model's MARKED text to go by (`promptMarked` and its mentions,
    /// agreeing with `prompt`: a tab of immersive editing, the box after
    /// it), each mention is put back where it was, of a medium still in
    /// the row. Else each tag the text names a picture by ("<image2>",
    /// numbered as the core numbers an edit's pictures: as the row has
    /// them) becomes its mention.
    private func replaceText(in tv: PromptTextView, with text: String) {
        guard let storage = tv.textStorage else { return }
        let marked = model.promptMarked
        let mentions = model.promptMentions
        let pieces = marked.components(separatedBy: "\u{FFFC}")
        if !mentions.isEmpty, pieces.count == mentions.count + 1,
           pieces.joined() == text {
            if Self.marked(storage) == (marked, mentions) { return }
            let staged = Set(model.promptAttachments.map(\.id))
            let out = NSMutableAttributedString()
            for (i, piece) in pieces.enumerated() {
                out.append(attributedWords(piece, in: tv))
                guard i < mentions.count, staged.contains(mentions[i]) else {
                    continue
                }
                let id = mentions[i]
                let mention = NSMutableAttributedString(attachment:
                    MentionAttachment(item: id,
                                      image: Self.mentionImage(id, model)))
                mention.addAttributes(tv.typingAttributes,
                                      range: NSRange(location: 0, length: 1))
                out.append(mention)
            }
            model.dropStalePromptUndo(tv)
            storage.setAttributedString(out)
            tv.setSelectedRange(NSRange(location: storage.length, length: 0))
            tv.scrollRangeToVisible(tv.selectedRange())
            return
        }
        let current = storage.string.replacingOccurrences(of: "\u{FFFC}",
                                                          with: "")
        if current == text && !text.isEmpty { return }
        model.dropStalePromptUndo(tv)
        storage.setAttributedString(attributedWords(text, in: tv))
        tv.setSelectedRange(NSRange(location: storage.length, length: 0))
        tv.scrollRangeToVisible(tv.selectedRange())
    }

    /// Words as the text view holds them: the model's own picture tags
    /// ("<image2>") as mentions of those pictures, positional tags as
    /// tags.
    private func attributedWords(_ text: String,
                                 in tv: PromptTextView)
        -> NSMutableAttributedString {
        // Code: its characters as they are -- "<image2>" in a page's HTML
        // is no picture.
        if tv.codeLanguage != nil {
            return NSMutableAttributedString(string: text,
                                             attributes: tv.typingAttributes)
        }
        let words = text as NSString
        let inline = model.pictureTags(in: words).map { ($0.range,
                                                         $0.picture.id) }
        let out = NSMutableAttributedString()
        var at = 0
        for (r, id) in inline {
            out.append(NSAttributedString(
                string: words.substring(with: NSRange(location: at,
                                                      length: r.location - at)),
                attributes: tv.typingAttributes))
            let mention = NSMutableAttributedString(attachment:
                MentionAttachment(item: id,
                                  image: Self.mentionImage(id, model)))
            mention.addAttributes(tv.typingAttributes,
                                  range: NSRange(location: 0, length: 1))
            out.append(mention)
            at = r.location + r.length
        }
        out.append(NSAttributedString(
            string: words.substring(from: at),
            attributes: tv.typingAttributes))
        // Positional tags as tags: what the row has at their places.
        for t in AppModel.refTags(in: out.string).reversed() {
            out.replaceCharacters(in: t.range,
                                  with: tv.tagPiece(kind: t.kind,
                                                    index: t.index))
        }
        return out
    }
}

/// A positional tag's editor, under it while it is selected: its kind
/// from a pop-up (Image, Video, Audio), its place typed or stepped -- as
/// a person counts, 1 the first.
final class RefTagEditor: NSViewController, NSTextFieldDelegate {
    var onChange: ((String, Int) -> Void)?
    private let kinds = ["img", "vid", "aud"]
    private let popup = NSPopUpButton(frame: .zero, pullsDown: false)
    private let field = NSTextField()
    private let stepper = NSStepper()

    override func loadView() {
        popup.addItems(withTitles: kinds.map(RefTagAttachment.kindName))
        popup.target = self
        popup.action = #selector(kindChanged)
        popup.controlSize = .small
        capsuleShaped(popup)
        let f = NumberFormatter()
        f.allowsFloats = false
        f.minimum = 1
        f.maximum = 999
        field.formatter = f
        field.alignment = .center
        field.controlSize = .small
        field.font = .monospacedDigitSystemFont(
            ofSize: NSFont.smallSystemFontSize, weight: .regular)
        field.delegate = self
        field.widthAnchor.constraint(equalToConstant: 40).isActive = true
        stepper.minValue = 1
        stepper.maxValue = 999
        stepper.increment = 1
        stepper.valueWraps = false
        stepper.controlSize = .small
        stepper.target = self
        stepper.action = #selector(stepped)
        let stack = NSStackView(views: [popup, field, stepper])
        stack.spacing = 6
        stack.edgeInsets = NSEdgeInsets(top: 8, left: 10, bottom: 8,
                                        right: 10)
        view = stack
    }

    func show(kind: String, index: Int) {
        popup.selectItem(at: kinds.firstIndex(of: kind) ?? 0)
        field.integerValue = index + 1
        stepper.integerValue = index + 1
    }

    private var kind: String {
        kinds[max(0, min(popup.indexOfSelectedItem, kinds.count - 1))]
    }

    @objc private func kindChanged() {
        onChange?(kind, max(1, field.integerValue) - 1)
    }

    @objc private func stepped() {
        field.integerValue = stepper.integerValue
        onChange?(kind, stepper.integerValue - 1)
    }

    func controlTextDidChange(_ obj: Notification) {
        guard let n = Int(field.stringValue), n >= 1 else { return }
        stepper.integerValue = n
        onChange?(kind, n - 1)
    }
}

extension NSTextView {
    /// What follows the keyboard coming or going -- Markdown's markers
    /// shown or hidden -- run once the window has moved it, and the caret
    /// put right after. Inside resignFirstResponder the window still names
    /// this view its first responder: the restyle's edits restarted the
    /// caret's blinking there, and nothing stopped it -- the caret blinked
    /// on in a box that no longer had the keyboard, the keys going to the
    /// stage's player.
    func afterFocusChange(_ change: (() -> Void)?) {
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            change?()
            self.updateInsertionPointStateAndRestartTimer(
                self.window?.firstResponder === self)
        }
    }
}
