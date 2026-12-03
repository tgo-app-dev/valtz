import AppKit
import SwiftUI

/// What the Atlas's opened cards share (DESIGN §10a Atlas): an asset
/// opened large, a generate node opened out -- the round buttons at their
/// top right (Duplicate, Close), their words SUNKEN a little into the
/// panel, a prompt's TOOLBAR above its words.

/// A round button at an opened card's top right: its symbol on a circle.
struct AtlasCircleButton: View {
    let symbol: String
    let help: String
    var prominent = false
    let action: () -> Void
    @State private var hovering = false

    var body: some View {
        Button(action: action) {
            Image(systemName: symbol)
                .font(.system(size: 11, weight: .semibold))
                .foregroundStyle(prominent ? Color.white : Color.primary)
                .frame(width: 26, height: 26)
                .background(Circle().fill(
                    prominent ? Color.accentColor
                        : Color.primary.opacity(hovering ? 0.16 : 0.09)))
                .contentShape(Circle())
        }
        .buttonStyle(.plain)
        .onHover { hovering = $0 }
        .help(Text(verbatim: help))
        .accessibilityLabel(Text(verbatim: help))
    }
}

extension View {
    /// Words set a little into the panel: a soft shade just inside the
    /// top of their edge, a hairline round it.
    func atlasSunken(_ radius: CGFloat = 8) -> some View {
        overlay {
            ZStack {
                RoundedRectangle(cornerRadius: radius)
                    .stroke(Color.black.opacity(0.13), lineWidth: 3)
                    .blur(radius: 2.5)
                    .offset(y: 1)
                RoundedRectangle(cornerRadius: radius)
                    .strokeBorder(Color.black.opacity(0.14), lineWidth: 0.5)
            }
            .clipShape(RoundedRectangle(cornerRadius: radius))
            .allowsHitTesting(false)
        }
    }
}

/// The text view a prompt's toolbar acts on.
@MainActor
final class AtlasTextControl {
    weak var view: NSTextView?
    /// The one a prompt opened large uses now (the hooks).
    static weak var shown: AtlasTextControl?

    /// `text` where the caret is -- or in place of what is selected --
    /// as typing puts it (kept as typing is).
    func insert(_ text: String) {
        guard let tv = view, tv.isEditable else { return }
        tv.window?.makeFirstResponder(tv)
        tv.insertText(text, replacementRange: tv.selectedRange())
    }

    func style(_ s: MarkdownStyle) {
        guard let tv = view, tv.isEditable else { return }
        tv.window?.makeFirstResponder(tv)
        tv.toggleMarkdown(s)
    }

    /// Its words replaced whole (a template), one undoable change.
    func replaceAll(_ text: String) {
        guard let tv = view, tv.isEditable else { return }
        tv.window?.makeFirstResponder(tv)
        let all = NSRange(location: 0, length: (tv.string as NSString).length)
        if tv.shouldChangeText(in: all, replacementString: text) {
            tv.replaceCharacters(in: all, with: text)
            tv.didChangeText()
        }
    }
}

/// A prompt's toolbar, above its words: Load Template (a model's prompt
/// outline, by what it makes), the Markdown switch, Bold / Italic /
/// Underline, and a PLACEHOLDER put in -- a picture's, a clip's or a
/// sound's, by its number in the row (the next one not in the words
/// found by its button). Only the switch where the words are not to be
/// changed.
struct AtlasPromptToolbar: View {
    @Bindable var model: AppModel
    let control: AtlasTextControl
    let text: String
    /// What a bound prompt's references are: a template's row.
    var row: [String] = []
    let editable: Bool
    @State private var kind = "img"
    @State private var number = "1"

    var body: some View {
        HStack(spacing: 8) {
            templateMenu
                .disabled(!editable)
            MarkdownToggle(model: model)
            divider
            HStack(spacing: 0) {
                styleButton(.bold, "bold", String(localized: "Bold"))
                styleButton(.italic, "italic", String(localized: "Italic"))
                styleButton(.underline, "underline",
                            String(localized: "Underline"))
            }
            .disabled(!editable)
            divider
            placeholder
                .disabled(!editable)
            Spacer(minLength: 0)
        }
        .controlSize(.small)
        .frame(height: 26)
    }

    private var divider: some View {
        Divider().frame(height: 16)
    }

    private var templateMenu: some View {
        Menu {
            ForEach([Modality.video, .image, .audio], id: \.self) { m in
                Menu(m.label) {
                    let options = model.modelOptions(for: m)
                    if options.isEmpty {
                        Text("No models")
                    }
                    // A model with no template greyed: nothing to load.
                    ForEach(options, id: \.model) { o in
                        Button(o.name) { load(o.model, name: o.name) }
                            .disabled(!hasTemplate(o.model))
                    }
                }
            }
        } label: {
            Label("Load Template", systemImage: "doc.text")
        }
        .menuStyle(.borderlessButton)
        .fixedSize()
        .help("Start from a model's prompt template: its sections, the row's media named where they go")
    }

    /// Whether `id` has a prompt template (catalog `prompting.outline`),
    /// asked once a model.
    @MainActor private static var templated: [String: Bool] = [:]

    private func hasTemplate(_ id: String) -> Bool {
        if let known = Self.templated[id] { return known }
        let has = !(model.core?.promptOutline(model: id, row: [])
            .isEmpty ?? true)
        Self.templated[id] = has
        return has
    }

    private func load(_ id: String, name: String) {
        guard let core = model.core else { return }
        let kinds = row.compactMap { model.asset(id: $0)?.kind }
        let t = core.promptOutline(model: id, row: kinds)
        guard !t.isEmpty else {
            model.flash(String(localized: "\(name) has no prompt template"),
                        level: .info)
            return
        }
        control.replaceAll(t)
    }

    private func styleButton(_ s: MarkdownStyle, _ symbol: String,
                             _ help: String) -> some View {
        Button { control.style(s) } label: {
            Image(systemName: symbol)
                .frame(width: 24, height: 20)
                .contentShape(Rectangle())
        }
        .buttonStyle(.borderless)
        .help(Text(verbatim: help))
        .accessibilityLabel(Text(verbatim: help))
    }

    // "Reference Placeholder:" what it names -- a clip's, a picture's,
    // a sound's -- its number, the next one unused, and Insert.
    private var placeholder: some View {
        HStack(spacing: 6) {
            Text("Reference Placeholder:")
                .foregroundStyle(.secondary)
                .fixedSize()
            // The prompt box's target icons: a clip's, a picture's, a
            // sound's.
            Picker("Reference Placeholder", selection: $kind) {
                ForEach([("vid", Modality.video), ("img", .image),
                         ("aud", .audio)], id: \.0) { k, m in
                    Image(systemName: m.symbol)
                        .help(Text(verbatim: m.label))
                        .accessibilityLabel(Text(verbatim: m.label))
                        .tag(k)
                }
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .fixedSize()
            .help("What the placeholder names: a clip, a picture or a sound of the row")
            TextField("#", text: $number)
                .textFieldStyle(.roundedBorder)
                .multilineTextAlignment(.center)
                .frame(width: 36)
                .help("Its number among the row's media of its kind")
            Button {
                number = String(nextUnused)
            } label: {
                Label("Next ID", systemImage: "arrow.forward.to.line")
            }
            .help("The next number the words do not use yet")
            Button {
                let n = max(1, Int(number) ?? 1)
                control.insert("<valtz_ref_\(kind)_\(n - 1)>")
                number = String(nextUnused(after: n))
            } label: {
                Label("Insert", systemImage: "plus.rectangle.on.rectangle")
            }
            .help("Put the placeholder where the caret is: the model is told the row's medium at its place")
        }
    }

    /// The first number of `kind` the words do not name, from 1.
    private var nextUnused: Int { nextUnused(after: 0) }

    private func nextUnused(after floor: Int) -> Int {
        let used = Set(AppModel.refTags(in: text)
            .filter { $0.kind == kind }.map { $0.index + 1 })
        var n = 1
        while used.contains(n) || n <= floor { n += 1 }
        return n
    }
}

extension AppModel {
    /// A prompt typed in the Atlas: one the person wrote, nothing made
    /// from it -- not an enhanced or a bound one (their words are what
    /// made them), not one in use (its copy is what changes).
    func atlasPromptEditable(_ a: AssetDTO) -> Bool {
        a.isPrompt && a.origin != "derived" && (a.uses ?? 0) == 0
            && (a.enhanced ?? 0) == 0 && !agentHolds
    }

    /// Something was made from it, or it was made: Duplicate to Edit.
    func atlasPromptFixed(_ a: AssetDTO) -> Bool {
        a.isPrompt && !atlasPromptEditable(a)
    }
}

/// An opened card's RUN at its top right -- Generate, Bind, Enhance --
/// as tall as the round buttons beside it, its ends half circles of
/// their radius, its icon and its whole word between.
struct AtlasCapsuleButton: View {
    let symbol: String
    let title: String
    let help: String
    let action: () -> Void
    @Environment(\.isEnabled) private var enabled

    var body: some View {
        Button(action: action) {
            HStack(spacing: 5) {
                Image(systemName: symbol)
                    .font(.system(size: 10, weight: .bold))
                Text(verbatim: title)
                    .font(.system(size: 12, weight: .semibold))
                    .fixedSize()
            }
            .foregroundStyle(enabled ? Color.white : Color.secondary)
            .padding(.horizontal, 13)
            .frame(height: 26)
            .background(Capsule().fill(enabled ? Color.accentColor
                                       : Color.primary.opacity(0.09)))
            .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        .help(Text(verbatim: help))
        .accessibilityLabel(Text(verbatim: title))
    }
}

extension AppModel {
    /// A size preset's pixels -- `size` shaped `o`, `r` -- as the
    /// generation card works them out (`dimensions`), for a model of
    /// `grid` (a clip's; a picture's 64) and a clip Large's short side.
    static func presetSize(_ size: SizeClass, _ o: Orientation,
                           _ ratio: AspectRatio, modality: Modality,
                           grid: Int, largeShort: Int)
        -> (width: Int, height: Int) {
        let edge = size.edge(modality)
        let r = o == .square ? 1 : ratio.ratio
        let area = Double(edge * edge)
        let shortSided = size == .large && modality == .video
        let side = Double(largeShort)
        let long = size == .ultra ? Double(edge)
            : shortSided ? side * r : (area * r).squareRoot()
        let short = size == .ultra ? Double(edge) / r
            : shortSided ? side : area / long
        let g = modality == .video ? Double(max(16, grid)) : 64
        func snap(_ v: Double) -> Int {
            max(256, Int((v / g).rounded()) * Int(g))
        }
        return o == .portrait ? (snap(short), snap(long))
                              : (snap(long), snap(short))
    }
}

extension AppModel {
    /// Words with their reference placeholders said as a person counts
    /// them -- "<valtz_ref_img_0>" as "[Image 1]" -- for a preview.
    static func tagsNamed(_ text: String) -> String {
        let ns = NSMutableString(string: text)
        for t in refTags(in: text).reversed() {
            ns.replaceCharacters(
                in: t.range,
                with: "[\(RefTagAttachment.kindName(t.kind)) \(t.index + 1)]")
        }
        return ns as String
    }
}
