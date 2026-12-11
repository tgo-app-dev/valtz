import SwiftUI
import UniformTypeIdentifiers

/// The prompt's STAGED MEDIA, in a row over its text (split from it by a
/// hairline, and still while the text scrolls): each picture or clip put
/// into the prompt, as a thumbnail, in the order the model gets them --
/// the base (the picture to edit) leads, ringed in the accent; each
/// picture carries the number the model calls it by.
///
///   click (released on it)   the stage previews it; again, or a click
///                            in the text, and the stage is as it was
///   drag within the row      the order the model gets them in
///   drag into the text       a mention there (released there, the
///                            stage stays as it is); the row's order as
///                            it was once the pointer leaves the row
///   pencil badge             the picture to edit, or no longer
///   menu's First Frame,      a picture a chosen FL2VA clip opens on,
///     Last Frame, Not a      ends on -- alone too (L2VA) -- or leaves
///     Keyframe               out; its badge's glyph says which end
///   scissors badge           a clip or a sound a clip draws on (Ref2VA)
///                            cut to the clip's length -- on, as the
///                            model's makers cut them -- or used whole
///   ×                        out of the prompt, its mentions with it
struct ReferenceRow: View {
    @Bindable var model: AppModel
    /// The row in the window (SwiftUI's global space): where a dragged
    /// thumbnail is still reordering it.
    @State private var frame: CGRect = .zero
    /// Off for a scripted run, whose pointer and button are not a drag's.
    static var followsPointer = true

    /// A third taller than its width's measure (44): easier to take hold
    /// of, as wide as before.
    static let thumbHeight: CGFloat = 59
    /// What a thumbnail's width is measured by, its shape aside.
    static let thumbBase: CGFloat = 44
    /// The row, its padding included.
    static let height: CGFloat = 77

    var body: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 8) {
                ForEach(model.promptAttachments) { item in
                    ReferenceThumb(model: model, item: item)
                        // A capture's card flying into it: hidden until
                        // it lands, where it says it is.
                        .opacity(model.capturedItem == item.id ? 0 : 1)
                        .onGeometryChange(for: CGRect.self) {
                            $0.frame(in: .named(ComposerStack.cardSpace))
                        } action: { f in
                            if model.capturedItem == item.id {
                                model.capturedThumbFrame = f
                            }
                        }
                }
                // The agent's: skills to load with the next words.
                if model.activeModality.isAgentic {
                    ForEach(model.agentSkillFiles) { skill in
                        SkillChip(name: skill.name,
                                  help: skill.description) {
                            withAnimation(AppModel.motion) {
                                model.agentSkillFiles.removeAll {
                                    $0.id == skill.id
                                }
                            }
                        }
                        .frame(height: Self.thumbHeight)
                    }
                }
            }
            .padding(.leading, 14)
            // Clear stands at the row's end.
            .padding(.trailing, 46)
            .padding(.top, 9)
            .padding(.bottom, 9)
        }
        .frame(height: Self.height)
        .onGeometryChange(for: CGRect.self) {
            $0.frame(in: .global)
        } action: { frame = $0 }
        .task(id: model.rowDrag?.id) {
            guard model.rowDrag != nil, Self.followsPointer else { return }
            await followDrag()
        }
        // Fewer references, for a clip refused for memory to fit.
        .overlay {
            if model.suggestsFewerReferences {
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .strokeBorder(Color.orange, lineWidth: 1.5)
                    .padding(4)
                    .allowsHitTesting(false)
                    .help("Fewer references for the clip to fit in memory")
            }
        }
        // Media dropped on the row are staged, mentioned nowhere: files,
        // assets dragged from the list, what a drag from outside makes a
        // file of (RowDrop).
        .onDrop(of: DroppedMedia.dropTypes, delegate: PromptRowDrop(model: model))
    }

    /// While a thumbnail is dragged. SwiftUI's drop targets hear nothing
    /// once the pointer is off them, and the drag's end only where it is
    /// dropped on one, so the pointer and the button are watched: off the
    /// row, its order goes back as it was (a drag into the text is no
    /// reordering); the button let go, the drag is over -- dropped in the
    /// text, on the row or nowhere.
    private func followDrag() async {
        while !Task.isCancelled, model.rowDrag != nil {
            try? await Task.sleep(for: .milliseconds(30))
            let inRow = pointerInRow
            if NSEvent.pressedMouseButtons & 1 == 0 {
                model.endRowDrag(inRow: inRow)
                return
            }
            model.rowDragMoved(inRow: inRow)
        }
    }

    private var pointerInRow: Bool {
        guard let w = model.editorWindow, let host = w.contentView
        else { return true }
        var p = host.convert(w.convertPoint(fromScreen: NSEvent.mouseLocation),
                             from: nil)
        if !host.isFlipped { p.y = host.bounds.height - p.y }
        return frame.contains(p)
    }
}

/// A SKILL loaded or to load (DESIGN §9b): its name on a capsule -- never
/// its text -- with a × while it is staged; in a chat bubble, none.
struct SkillChip: View {
    let name: String
    var help: String = ""
    var remove: (() -> Void)?

    var body: some View {
        HStack(spacing: 5) {
            Image(systemName: "graduationcap")
                .font(.system(size: 11, weight: .semibold))
            Text(verbatim: name)
                .font(.system(size: 12, weight: .medium))
                .lineLimit(1)
                .truncationMode(.middle)
                .frame(maxWidth: 180, alignment: .leading)
            if let remove {
                Button(action: remove) {
                    Image(systemName: "xmark.circle.fill")
                        .font(.system(size: 11))
                        .foregroundStyle(.secondary)
                }
                .buttonStyle(.borderless)
                .help("Don't load this skill")
            }
        }
        .padding(.horizontal, 9)
        .padding(.vertical, 5)
        .background(Capsule().fill(Color.accentColor.opacity(0.14)))
        .overlay(Capsule().strokeBorder(Color.accentColor.opacity(0.35),
                                        lineWidth: 0.5))
        .help(help.isEmpty ? String(localized: "Skill: \(name)")
                           : String(localized: "Skill: \(name) — \(help)"))
        .accessibilityLabel(Text("Skill \(name)"))
    }
}

private struct ReferenceThumb: View {
    @Bindable var model: AppModel
    let item: PromptAttachment
    @State private var hovering = false

    private var h: CGFloat { ReferenceRow.thumbHeight }

    var body: some View {
        let thumb = model.referenceThumbs[item.id]
        let focused = model.focusedReference == item.id
        let number = model.referenceNumber(item)
        let badge = model.referenceBadge(item)
        let role = model.keyframeRole(item)
        picture(thumb)
            .frame(width: width(thumb), height: h)
            .clipShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
            .overlay {
                RoundedRectangle(cornerRadius: 8, style: .continuous)
                    .strokeBorder(item.isBase ? Color.accentColor
                                  : Color.black.opacity(0.15),
                                  lineWidth: item.isBase ? 2 : 0.5)
            }
            .overlay(alignment: .bottomLeading) {
                // What the model calls it: a picture's number, or a clip's
                // reference ("P1", "V1", "A1").
                if let badge {
                    // A keyframe's end before its number: |◀ the first
                    // frame, ▶| the last.
                    HStack(spacing: 1) {
                        if role == .first || role == .last {
                            Image(systemName: role == .first
                                  ? "backward.end.fill" : "forward.end.fill")
                                .font(.system(size: 6, weight: .bold))
                        }
                        Text(verbatim: badge)
                            .font(.system(size: 9, weight: .bold))
                    }
                    .foregroundStyle(.white)
                    .padding(.horizontal, 3)
                    .frame(minWidth: 14, minHeight: 14)
                    .background(Capsule().fill(
                        item.isBase || role == .first || role == .last
                            ? Color.accentColor : .black.opacity(0.6)))
                    .padding(3)
                } else if item.kind == "video" {
                    Image(systemName: "play.fill")
                        .font(.system(size: 7))
                        .foregroundStyle(.white)
                        .frame(width: 14, height: 14)
                        .background(Circle().fill(.black.opacity(0.55)))
                        .padding(3)
                }
            }
            .overlay(alignment: .topTrailing) {
                if item.kind == "image"
                    && (item.isBase || hovering || hinted) {
                    pencil
                        // The edit-base suggestion, pointing at it.
                        .appKitPopover(isPresented: Binding(
                            get: { hinted },
                            set: { if !$0 { model.baseHint = nil } }),
                                       arrowEdge: .top) {
                            BaseHint()
                        }
                }
            }
            .overlay(alignment: .topLeading) {
                if hovering { remove }
            }
            // A clip or a sound drawn on: cut to the clip's length, or
            // whole.
            .overlay(alignment: .topTrailing) {
                if let cut = model.cutsToLength(item) {
                    scissors(cut)
                }
            }
            // A RefMod given to the video model alone: the prompt never
            // reads it.
            .overlay(alignment: .topTrailing) {
                if model.readsLatentsOnly(item) == true {
                    Image(systemName: "eye.slash")
                        .font(.system(size: 8, weight: .bold))
                        .foregroundStyle(.white)
                        .frame(width: 16, height: 16)
                        .background(Circle().fill(Color.accentColor))
                        .padding(3)
                        .help("Latents only: the video model draws on it, and the prompt never reads or names it")
                }
            }
            // The clip the new one FOLLOWS (FL2VA's ControlNet): cut to
            // its length.
            .overlay(alignment: .topTrailing) {
                if model.controlItem?.id == item.id {
                    Image(systemName: "figure.walk.motion")
                        .font(.system(size: 8, weight: .bold))
                        .foregroundStyle(.white)
                        .frame(width: 16, height: 16)
                        .background(Circle().fill(Color.accentColor))
                        .padding(3)
                        .help(String(localized: "Control clip: the new clip follows its edges, depth or pose, cut to its length (\(String(format: "%.1f", model.controlCutSeconds)) s)"))
                }
            }
            // The clip carried on from: its tail is what the new one
            // continues.
            .overlay(alignment: .topTrailing) {
                if item.continues {
                    Image(systemName: "arrow.right.to.line")
                        .font(.system(size: 8, weight: .bold))
                        .foregroundStyle(.white)
                        .frame(width: 16, height: 16)
                        .background(Circle().fill(Color.accentColor))
                        .padding(3)
                        .help("Continued: the new clip carries on from its end")
                }
            }
            // The one the stage previews: lifted, a bar under it.
            .overlay(alignment: .bottom) {
                if focused {
                    Capsule()
                        .fill(Color.accentColor)
                        .frame(width: 16, height: 3)
                        .offset(y: 6)
                }
            }
            .scaleEffect(focused ? 1.06 : 1)
            // What the clip a chosen model makes does not read: faint.
            .opacity(model.unreadVideoMedia.contains { $0.id == item.id }
                     ? 0.45 : 1)
            .contentShape(Rectangle())
            .onHover { hovering = $0 }
            // On release only: a drag that ends elsewhere (in the text)
            // is not a click.
            .onTapGesture { model.toggleReferenceFocus(item.id) }
            .onDrag {
                model.beginRowDrag(item.id)
                return NSItemProvider(object:
                    (PromptTextView.referencePrefix + item.id.uuidString)
                        as NSString)
            } preview: {
                picture(thumb)
                    .frame(width: width(thumb), height: h)
                    .clipShape(RoundedRectangle(cornerRadius: 8,
                                                style: .continuous))
            }
            .onDrop(of: [.utf8PlainText],
                    delegate: ReorderDrop(target: item.id, model: model))
            .help(help(number))
            .contextMenu {
                if let role {
                    // What it is to the clip: the frame it opens on, the
                    // one it ends on, or neither.
                    Section("Keyframe") {
                        keyframeItem("First Frame", .first, role)
                        if model.endsOnPicture {
                            keyframeItem("Last Frame", .last, role)
                        }
                        // Beside FL2VA's keyframes, a picture that is
                        // none is a reference (Ref2VA-like).
                        if model.readsReferencesBeside {
                            keyframeItem("Reference", .neither, role)
                        } else {
                            keyframeItem("Not a Keyframe", .neither, role)
                        }
                    }
                } else if item.kind == "image" {
                    Button(item.isBase ? "Not the Picture to Edit"
                                       : "Picture to Edit") {
                        model.toggleBase(item.id)
                    }
                }
                if let cut = model.cutsToLength(item) {
                    Button(cut ? "Use Whole" : "Cut to the Clip's Length") {
                        model.toggleWhole(item.id)
                    }
                }
                // The clip the new one follows (FL2VA's ControlNet): an
                // edge map, a depth map, a pose.
                if model.offersControl(item) {
                    Toggle("Control Clip (ControlNet)", isOn: Binding(
                        get: { item.control },
                        set: { _ in model.toggleControl(item.id) }))
                        .help("The new clip follows this clip's edges, depth or pose, cut to its length; it is made from the words alone")
                }
                // As ComfyUI's Apply H3 RefMod gives one, or its Text
                // Encode (the default).
                if let alone = model.readsLatentsOnly(item) {
                    Toggle("Latents Only", isOn: Binding(
                        get: { alone },
                        set: { _ in model.toggleLatentsOnly(item.id) }))
                        .help("The video model draws on its latents alone; the prompt never reads or names it")
                }
                // A mention without the drag: where the words' caret is.
                Button("Insert at Cursor") {
                    model.mentionAtCursor(item.id)
                }
                .disabled(!model.canMentionAtCursor)
                Divider()
                Button("Remove from Prompt") {
                    model.removeReference(item.id)
                }
            }
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(Text(verbatim: name))
            .accessibilityAddTraits(.isButton)
            .accessibilityAddTraits(focused ? .isSelected : [])
            .animation(.smooth(duration: 0.15), value: hovering)
    }

    @ViewBuilder
    private func picture(_ cg: CGImage?) -> some View {
        if let cg {
            Image(decorative: cg, scale: 1)
                .resizable()
                .scaledToFill()
        } else {
            ZStack {
                Color.primary.opacity(0.06)
                Image(systemName: item.kind == "video" ? "film"
                                  : item.kind == "audio" ? "waveform"
                                  : item.kind == "image" ? "photo"
                                  : item.kind == "refmod" ? "cube.transparent"
                                  : "doc")
                    .foregroundStyle(.secondary)
            }
        }
    }

    /// As wide as its picture's shape, within reason.
    private func width(_ cg: CGImage?) -> CGFloat {
        let base = ReferenceRow.thumbBase
        guard let cg, cg.height > 0 else { return base }
        let a = CGFloat(cg.width) / CGFloat(cg.height)
        return base * min(max(a, 0.75), 1.6)
    }

    private var hinted: Bool { model.baseHint == item.id && !item.isBase }

    /// A keyframe role in the menu, checked where it is.
    private func keyframeItem(_ title: LocalizedStringKey,
                              _ to: KeyframeRole,
                              _ now: KeyframeRole) -> some View {
        Toggle(title, isOn: Binding(
            get: { now == to },
            set: { _ in model.setKeyframe(item.id, to) }))
    }

    /// The base toggle: accent on the base -- shown whether or not the
    /// pointer is over it, ringed in white so it reads as on in any
    /// accent -- faint on the others (shown under the pointer).
    private var pencil: some View {
        Button {
            model.toggleBase(item.id)
        } label: {
            Image(systemName: "pencil")
                .font(.system(size: 8.8, weight: .bold))
                .foregroundStyle(.white.opacity(item.isBase ? 1 : 0.85))
                .frame(width: 17.6, height: 17.6)
                .background(Circle().fill(item.isBase
                    ? Color.accentColor : .black.opacity(0.4)))
                .overlay {
                    if item.isBase {
                        Circle().strokeBorder(.white.opacity(0.9),
                                              lineWidth: 1)
                    }
                }
                .shadow(color: .black.opacity(item.isBase ? 0.35 : 0),
                        radius: 1.5, y: 0.5)
                .contentShape(Circle())
        }
        .buttonStyle(.plain)
        .padding(3)
        .help(model.offersKeyframeRoles
            ? (item.isBase ? "The clip's first frame — click to open it on none"
                           : "Open the clip on this picture")
            : item.isBase ? "The picture to edit — click to edit none"
                          : "Make this the picture to edit")
    }

    /// The cut toggle: accent while the reference is cut to the clip's
    /// length, faint while it is used whole.
    private func scissors(_ cut: Bool) -> some View {
        let s = String(format: "%.1f", model.referenceCutSeconds)
        return Button {
            model.toggleWhole(item.id)
        } label: {
            Image(systemName: "scissors")
                .font(.system(size: 8, weight: .bold))
                .foregroundStyle(.white.opacity(cut ? 1 : 0.85))
                .frame(width: 16, height: 16)
                .background(Circle().fill(cut
                    ? Color.accentColor : .black.opacity(0.4)))
                .contentShape(Circle())
        }
        .buttonStyle(.plain)
        .padding(3)
        .help(cut
            ? "Cut to the clip's length: its first \(s) s are read — click to use it whole"
            : "Used whole — click to cut it to the clip's length, \(s) s")
        .accessibilityLabel(cut ? Text("Cut to the Clip's Length")
                                : Text("Used Whole"))
    }

    private var remove: some View {
        Button {
            model.removeReference(item.id)
        } label: {
            Image(systemName: "xmark")
                .font(.system(size: 7, weight: .bold))
                .foregroundStyle(.white)
                .frame(width: 15, height: 15)
                .background(Circle().fill(.black.opacity(0.55)))
                .contentShape(Circle())
        }
        .buttonStyle(.plain)
        .padding(3)
        .help("Remove from the prompt")
    }

    private var name: String {
        model.asset(forFile: item.url)?.name ?? item.url.lastPathComponent
    }

    private func help(_ number: Int?) -> String {
        // A chosen FL2VA clip's keyframes, by the end each is; neither,
        // left out.
        switch model.keyframeRole(item) {
        case .first?:
            return String(localized: "\(name) — the clip's first frame, picture \(String(number ?? 1)) to the model. Right-click to make it the last frame, or no keyframe.")
        case .last?:
            return String(localized: "\(name) — the clip's last frame, picture \(String(number ?? 1)) to the model: the clip leads up to it. Right-click to make it the first frame, or no keyframe.")
        case .neither?:
            return String(localized: "\(name) — no keyframe: the clip does not read it. Right-click to make it the first or the last frame.")
        case nil:
            break
        }
        if item.isBase {
            return String(localized: "\(name) — the picture to edit. Click to see it on the stage; drag it into the text to mention it.")
        }
        // A reference by the model's own name ("Video 1": a clip is no
        // picture); a picture of an edit by its number.
        if let called = model.referenceName(item) {
            return String(localized: "\(name) — “\(called)” to the model. Click to see it on the stage; drag it into the text to mention it, or along the row to change the order.")
        }
        if let number {
            return String(localized: "\(name) — picture \(String(number)). Click to see it on the stage; drag it into the text to mention it, or along the row to change the order.")
        }
        return String(localized: "\(name). Click to see it on the stage; drag it into the text to mention it.")
    }
}

/// A thumbnail dragged along the row: the others make room as it passes,
/// and it lands where it is let go.
/// The EDIT-BASE SUGGESTION: what the pencil on a picture of the row does
/// -- marked, the model changes that picture; unmarked, it draws from it.
private struct BaseHint: View {
    var body: some View {
        HStack(alignment: .top, spacing: 10) {
            Image(systemName: "pencil.circle.fill")
                .font(.system(size: 22))
                .foregroundStyle(Color.accentColor)
            VStack(alignment: .leading, spacing: 4) {
                Text("The picture to edit?")
                    .font(.headline)
                Text("If this is the picture to change, click the pencil to mark it. Unmarked, it is a reference the model draws from.")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .padding(14)
        .frame(width: 290, alignment: .leading)
    }
}

/// A drop on the prompt's row -- or the agent's chat, its input: assets
/// of the list and files staged; the stage itself (its drag carries a
/// file too) captured; what a drag from outside makes a file of -- a
/// browser's or Photos' picture, an app's bytes, a link (DroppedMedia) --
/// imported as a copy and staged as its asset. Read off the drag's
/// pasteboard (an onDrop closure is handed providers, promises received,
/// before it runs). `targeted`: lit while a drag it takes is over it.
struct PromptRowDrop: DropDelegate {
    let model: AppModel
    var targeted: Binding<Bool>?

    /// The drag's own pasteboard (DragBoard: a Dock stack's is not the
    /// named drag pasteboard).
    private var pasteboard: NSPasteboard { DragBoard.pasteboard }

    func validateDrop(info: DropInfo) -> Bool {
        let pb = pasteboard
        return DroppedMedia.isStage(pb) || !DroppedMedia.rows(pb).isEmpty
            || !DroppedMedia.folders(pb).isEmpty
            || DroppedMedia.peek(pb).media
    }

    func dropEntered(info: DropInfo) {
        if validateDrop(info: info) { targeted?.wrappedValue = true }
    }

    func dropExited(info: DropInfo) {
        targeted?.wrappedValue = false
    }

    func performDrop(info: DropInfo) -> Bool {
        targeted?.wrappedValue = false
        return take(pasteboard)
    }

    /// The drop's pasteboard taken (a dev hook hands one of its own).
    func take(_ pb: NSPasteboard) -> Bool {
        // A folder of Assets: its media, by name, as the row takes them.
        if let folder = DroppedMedia.folders(pb).first {
            model.addFolderReferences(folder)
            return true
        }
        let ids = DroppedMedia.rows(pb)
        if !ids.isEmpty {
            model.addAssetReferences(ids)
            return true
        }
        let intake = DroppedMedia.take(pb)
        // The agent's: a SKILL among the files is staged to load with the
        // next words, never imported.
        if model.activeModality.isAgentic, !intake.files.isEmpty {
            intake.files = model.stageSkills(intake.files)
            if intake.files.isEmpty && !intake.makes {
                return true
            }
        }
        if DroppedMedia.isStage(pb)
            || (intake.files.count == 1
                && model.isStageDrag(intake.files[0])) {
            model.addStageToPrompt()
            return true
        }
        model.stageDropped(intake)
        return !intake.files.isEmpty || intake.makes
    }
}

private struct ReorderDrop: DropDelegate {
    let target: UUID
    let model: AppModel

    func validateDrop(info: DropInfo) -> Bool {
        model.rowDrag != nil && info.hasItemsConforming(to: [.utf8PlainText])
    }

    func dropEntered(info: DropInfo) {
        model.rowDragEntered(target)
    }

    func dropUpdated(info: DropInfo) -> DropProposal? {
        DropProposal(operation: .move)
    }

    func performDrop(info: DropInfo) -> Bool {
        model.endRowDrag(inRow: true)
        return true
    }
}

/// A thumbnail of the row dragged: which, the order the row had when it
/// began, and whether the pointer is off the row now.
struct RowDrag: Equatable {
    let id: UUID
    let order: [UUID]
    var outside = false
}

extension AppModel {
    /// A thumbnail's drag began: the row's order kept to go back to.
    func beginRowDrag(_ id: UUID) {
        rowDrag = RowDrag(id: id, order: promptAttachments.map(\.id))
    }

    /// The dragged thumbnail over another: it takes that one's place (the
    /// pointer is in the row, whatever was last seen).
    func rowDragEntered(_ target: UUID) {
        guard var d = rowDrag else { return }
        if d.outside {
            d.outside = false
            rowDrag = d
        }
        guard d.id != target,
              let to = promptAttachments.firstIndex(where: {
                  $0.id == target }) else { return }
        moveReference(d.id, to: to)
    }

    /// The pointer left the row, or came back. Off it, the row as it was:
    /// a thumbnail on its way into the text is no reordering. Back on it,
    /// the thumbnails it passes over take it in again.
    func rowDragMoved(inRow: Bool) {
        guard var d = rowDrag, d.outside == inRow else { return }
        d.outside = !inRow
        rowDrag = d
        if !inRow { restoreReferenceOrder(d.order) }
    }

    /// Let go: on the row, the order as it is now; off it, as it was.
    func endRowDrag(inRow: Bool) {
        rowDragMoved(inRow: inRow)
        rowDrag = nil
    }

    /// The row in `order` again (anything staged since at its end).
    func restoreReferenceOrder(_ order: [UUID]) {
        let rank = Dictionary(uniqueKeysWithValues:
            order.enumerated().map { ($1, $0) })
        let list = promptAttachments.enumerated().sorted {
            (rank[$0.element.id] ?? order.count + $0.offset,
             $0.offset)
                < (rank[$1.element.id] ?? order.count + $1.offset,
                   $1.offset)
        }.map(\.element)
        guard list != promptAttachments else { return }
        withAnimation(Self.motion) { promptAttachments = list }
    }

    /// The row's pictures changed: the first picture staged in an image
    /// prompt -- not marked the base -- gets the suggestion, once its
    /// thumbnail is there (the pencil sits where it ends up); a picture
    /// gone, or marked, takes it with it.
    func suggestBase(was: [UUID], now: [UUID]) {
        if let h = baseHint, !now.contains(h) { baseHint = nil }
        guard was.isEmpty, let first = now.first,
              activeModality == .image,
              promptAttachments.first(where: { $0.id == first })?.isBase
                  == false else { return }
        Task { @MainActor [weak self] in
            for _ in 0..<40 where self?.referenceThumbs[first] == nil {
                try? await Task.sleep(for: .milliseconds(50))
            }
            try? await Task.sleep(for: .milliseconds(150))
            guard let self, self.activeModality == .image,
                  let item = self.promptAttachments.first(where: {
                      $0.id == first }), !item.isBase else { return }
            self.baseHint = first
        }
    }
}
