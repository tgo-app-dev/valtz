import SwiftUI

// The full editor's SECTIONS (DESIGN §10c, §4aa): References and Prompt,
// each under its title -- the Prompt Editor's page and the Multi-shot
// Planner's alike.

/// A section's title, as the planner's Resolution and Timeline have it.
struct EditorSectionTitle: View {
    let title: String
    var margin: CGFloat
    var top: CGFloat = 10

    var body: some View {
        Text(verbatim: title)
            .font(.headline.weight(.bold))
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.leading, margin)
            .padding(.top, top)
            .padding(.bottom, 8)
    }
}

/// REFERENCES: what the prompt draws on. Its recorder or camera, while one
/// is open, on a line of its own over the row it captures into; then the
/// row, its (+) after the last one -- or, with nothing in it, the (+)
/// alone. Media dropped anywhere on it go in.
struct ReferencesSection: View {
    @Bindable var model: AppModel
    /// Where its title and its row begin.
    var margin: CGFloat
    @State private var dropTargeted = false

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            EditorSectionTitle(
                title: String(localized: "editor.references",
                              defaultValue: "References"),
                margin: margin)
            if model.attachCapture != nil {
                AttachCaptureCard(model: model)
                    .onGeometryChange(for: CGRect.self) {
                        $0.frame(in: .named(ComposerStack.cardSpace))
                    } action: { model.attachCardFrame = $0 }
                    .padding(.leading, margin)
                    .padding(.trailing, 24)
                    .padding(.bottom, 10)
                    // Captured, it goes at once: its ghost flies on.
                    .transition(.asymmetric(
                        insertion: .opacity,
                        removal: model.capturedItem != nil
                            ? .identity : .opacity))
            }
            if model.promptRowEmpty {
                HStack(spacing: 10) {
                    AddReferenceButton(model: model, size: 40)
                    Text("Add a reference, or drop media here")
                        .font(.callout)
                        .foregroundStyle(.tertiary)
                    Spacer(minLength: 0)
                }
                .padding(.leading, margin)
                .padding(.trailing, 24)
                .frame(height: 56)
            } else {
                ReferenceRow(model: model, leading: margin, adds: true)
            }
            // The picker hangs here, not on the (+): that one moves as
            // the first reference lands, and its popover would go.
            Color.clear
                .frame(width: 40, height: 1)
                .popover(isPresented: $model.pickingReference,
                         arrowEdge: .bottom) {
                    ReferencePicker(model: model)
                }
                .padding(.leading, margin)
        }
        .onDisappear { model.pickingReference = false }
        .padding(.bottom, 8)
        .background {
            if dropTargeted {
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .fill(Color.accentColor.opacity(0.08))
                    .padding(6)
            }
        }
        .contentShape(Rectangle())
        .onDrop(of: DroppedMedia.dropTypes,
                delegate: PromptRowDrop(model: model,
                                        targeted: $dropTargeted))
    }
}

/// (+): its menu -- an asset of the project, a file, a sound recorded, a
/// photo or a video -- each into the row.
struct AddReferenceButton: View {
    @Bindable var model: AppModel
    var size: CGFloat = 28

    var body: some View {
        Menu {
            Button("Asset…") {
                // Once the menu has closed: a popover opened under it
                // goes with it.
                DispatchQueue.main.async { model.pickingReference = true }
            }
            Button("Browse…") { ComposerStack.attach(model, media: true) }
            if model.activeModality == .audio {
                Button("Add Lyrics…") { ComposerStack.attach(model) }
            }
            CaptureMenuItems(model: model)
        } label: {
            Image(systemName: "plus")
                .font(.system(size: size * 0.38, weight: .medium))
                .foregroundStyle(.secondary)
                .frame(width: size, height: size)
                .background(Circle().fill(Color.primary.opacity(0.05)))
                .overlay(Circle().strokeBorder(Color.primary.opacity(0.16)))
                .contentShape(Circle())
        }
        .menuStyle(.button)
        .buttonStyle(.plain)
        .menuIndicator(.hidden)
        .fixedSize()
        .disabled(model.attachCapture != nil || model.agentHolds)
        .help("Add a reference: an asset, a file, a sound recorded, a photo or a video")
        .accessibilityLabel(Text("Add Reference"))
        .shortcutHint("⇧⌘I")
    }
}

/// [ Record Sound ], [ Camera ]: what the attach menus capture.
struct CaptureMenuItems: View {
    @Bindable var model: AppModel

    var body: some View {
        Section("Record Sound") {
            Button("From the Microphone") { model.attachSound(system: false) }
            Button("From the System’s Audio") {
                model.attachSound(system: true)
            }
            // Takes recorded onto the timeline on the stage as it plays
            // (VoiceOver.swift): the audio target's alone.
            if model.activeModality == .audio {
                Button("Voice-over…") { model.openVoiceOver() }
                    .disabled(!model.canVoiceOver)
                    .help("Record over the timeline or sound on the stage as it plays: each take goes on it where it was heard")
            }
        }
        .disabled(model.activeModality == .image)
        Section("Camera") {
            Button("Take a Photo or Video…") { model.attachCamera() }
        }
    }
}

extension AppModel {
    /// What the row may draw on, of the scratch tray and of the asset
    /// library (an accepted result once, in the tray), whose names have
    /// `find`.
    func referenceChoices(_ find: String)
        -> (tray: [AssetDTO], library: [AssetDTO]) {
        let kinds: Set<String> = switch activeModality {
        case .image: ["image", "video"]
        case .audio: ["audio", "video"]
        case .video: isPlanner ? ["image", "video", "audio"]
                               : ["image", "video", "audio", "refmod"]
        default: ["image", "video", "audio"]
        }
        let words = find.lowercased().split(separator: " ")
        let fits = { (a: AssetDTO) in
            let name = a.name.lowercased()
            return kinds.contains(a.kind) && !self.isPlanAsset(a)
                && (a.head > 0 || a.isComposition)
                && words.allSatisfy { name.contains($0) }
        }
        let mods = assets.filter { $0.kind == "refmod" && !$0.isHidden }
        return (trayItems.filter(fits),
                (libraryItems + mods).filter { !$0.inTray && fits($0) })
    }

    /// Put in the row, or -- there already -- taken out.
    func toggleReference(_ a: AssetDTO) {
        if let item = promptAttachments.first(where: {
            assetId(of: $0) == a.id }) {
            withAnimation(Self.motion) { removeReference(item.id) }
        } else {
            _ = addAssetReferences([a.id])
        }
    }
}

/// The project's media to put in the row: a search field over what the
/// scratch tray and the asset library hold. A click puts one in, another
/// takes it out; open until the person is done.
private struct ReferencePicker: View {
    @Bindable var model: AppModel
    @State private var find = ""
    @FocusState private var focused: Bool

    var body: some View {
        let (tray, library) = model.referenceChoices(find)
        VStack(spacing: 0) {
            HStack(spacing: 6) {
                Image(systemName: "magnifyingglass")
                    .foregroundStyle(.secondary)
                TextField("Search Assets", text: $find)
                    .textFieldStyle(.plain)
                    .focused($focused)
            }
            .padding(.horizontal, 10)
            .frame(height: 28)
            .background(Capsule().fill(Color.primary.opacity(0.06)))
            .padding(10)
            Divider()
            ScrollView {
                LazyVStack(alignment: .leading, spacing: 2) {
                    section("Scratch Tray", tray)
                    section("Asset Library", library)
                    if tray.isEmpty && library.isEmpty {
                        Text(find.isEmpty
                             ? "Nothing in this project to draw on yet"
                             : "No asset has these words in its name")
                            .foregroundStyle(.secondary)
                            .multilineTextAlignment(.center)
                            .frame(maxWidth: .infinity)
                            .padding(24)
                    }
                }
                .padding(8)
            }
        }
        .frame(width: 320, height: 360)
        .onAppear {
            // Its thumbnails are the planner's, loaded as asked for.
            model.planner.app = model
            focused = true
        }
    }

    @ViewBuilder
    private func section(_ title: LocalizedStringKey,
                         _ items: [AssetDTO]) -> some View {
        if !items.isEmpty {
            Text(title)
                .font(.caption.weight(.semibold))
                .foregroundStyle(.secondary)
                .padding(.horizontal, 6)
                .padding(.top, 6)
            ForEach(items) { row($0) }
        }
    }

    private func row(_ a: AssetDTO) -> some View {
        let on = model.rowAssetIds.contains(a.id)
        return Button { model.toggleReference(a) } label: {
            HStack(spacing: 8) {
                ZStack {
                    Color.primary.opacity(0.06)
                    if a.kind != "audio", a.kind != "refmod",
                       let t = model.planner.thumb(a.id) {
                        Image(decorative: t, scale: 1)
                            .resizable()
                            .aspectRatio(contentMode: .fill)
                    } else {
                        Image(systemName: a.kind == "audio" ? "waveform"
                              : a.kind == "refmod" ? "person.crop.square"
                              : "photo")
                            .foregroundStyle(.secondary)
                    }
                }
                .frame(width: 44, height: 32)
                .clipShape(RoundedRectangle(cornerRadius: 5))
                .overlay(alignment: .bottomLeading) {
                    if a.kind == "video" {
                        Image(systemName: "play.fill")
                            .font(.system(size: 7))
                            .foregroundStyle(.white)
                            .padding(3)
                            .shadow(radius: 1)
                    }
                }
                Text(verbatim: a.name)
                    .lineLimit(1)
                    .truncationMode(.middle)
                Spacer(minLength: 4)
                if on {
                    Image(systemName: "checkmark")
                        .foregroundStyle(Color.accentColor)
                }
            }
            .padding(.horizontal, 6)
            .padding(.vertical, 3)
            .background(RoundedRectangle(cornerRadius: 7)
                .fill(on ? Color.accentColor.opacity(0.10) : .clear))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(on ? "In the references: click to take it out"
                 : "Put it in the references")
        .accessibilityAddTraits(on ? .isSelected : [])
    }
}

// MARK: - The Prompt section

/// What an enhanced prompt is written in -- ( EN | ZH ) -- or, for a
/// model that reads JSON or prose (Ideogram 4.6), as: ( JSON | Plain ).
/// The last choice kept between launches; nothing for another model.
struct PromptOutputChoice: View {
    @Bindable var model: AppModel
    /// The catalog model the prompt is for.
    let modelId: String

    var body: some View {
        let m = model.catalog.first { $0.id == modelId }
        if (m?.promptLanguages ?? []).count > 1 {
            PlanCapsules(items: [("en", "EN", true), ("zh", "ZH", true)],
                         selection: model.promptLanguage) {
                model.promptLanguage = $0
            }
            .help("The language the enhanced prompt is written in: English or Chinese")
            .accessibilityLabel(Text("Enhanced prompt's language"))
        } else if (m?.promptFormats ?? []).count > 1 {
            PlanCapsules(items: [("plain", String(localized: "Plain"), true),
                                 ("json", "JSON", true)],
                         selection: model.promptForm) {
                model.promptForm = $0
            }
            .help("How the enhanced prompt is written: plain words, or the model's JSON caption")
            .accessibilityLabel(Text("Enhanced prompt's form"))
        }
    }
}

/// The Prompt section's first row: its title; which of the two prompts
/// Start uses; what the enhanced one is written in; Enhance.
struct PromptSectionHeader: View {
    @Bindable var model: AppModel
    var margin: CGFloat

    var body: some View {
        HStack(spacing: 10) {
            Text("Prompt").font(.headline.weight(.bold))
            Spacer(minLength: 4)
            PlanCapsules(
                items: [("original", Self.original, true),
                        ("enhanced", String(localized: "Enhanced"),
                         model.enhanced != nil)],
                selection: model.usedEnhanced != nil ? "enhanced"
                                                     : "original") { u in
                withAnimation(AppModel.motion) {
                    model.promptUsesEnhanced = u == "enhanced"
                }
            }
            .help("Which of the two prompts Start uses")
            PromptOutputChoice(model: model, modelId: model.runningModel)
            enhance
        }
        .lineLimit(1)
        .padding(.leading, margin)
        .padding(.trailing, 18)
        .padding(.top, 10)
        .padding(.bottom, 6)
    }

    /// The words as the person wrote them (not a picture's "Original").
    static var original: String {
        String(localized: "prompt.original", defaultValue: "Original")
    }

    private var enhance: some View {
        // Nothing written yet: the model's own template to start from.
        let template = model.prompt.isEmpty && model.outlineModel != nil
        let working = model.enhanceJob != nil
        return HStack(spacing: 8) {
            // Beside the button: in it, greyed, it hardly shows.
            if working { WorkingCircle() }
            Button(action: model.assistantPressed) {
                Label(working ? "Enhancing…"
                      : template ? "Template" : "Enhance",
                      systemImage: template ? "text.badge.plus" : "sparkles")
                    .fixedSize()
            }
            .buttonStyle(.bordered)
            .buttonBorderShape(.capsule)
            .disabled(!model.assistantEnabled)
            .help(model.assistantHelp)
        }
    }
}

/// The turning circle of something being written, at its full colour.
struct WorkingCircle: View {
    var body: some View {
        ProgressView()
            .progressViewStyle(.circular)
            .controlSize(.small)
            .accessibilityLabel(Text("Working"))
    }
}

/// Over each of the two prompts: which it is, whether Start uses it, and
/// -- the enhanced one's -- what may be done with it.
struct PromptPaneHeader: View {
    @Bindable var model: AppModel
    let enhanced: Bool
    var margin: CGFloat

    static let height: CGFloat = 30

    var body: some View {
        let used = (model.usedEnhanced != nil) == enhanced
        let writing = enhanced && model.suggestionWriting
        HStack(spacing: 6) {
            badge(enhanced ? String(localized: "Enhanced")
                           : PromptSectionHeader.original,
                  fill: Color.primary.opacity(0.08))
            if used && !writing {
                badge(String(localized: "Used"), fill: Color.accentColor.opacity(0.22))
            }
            if writing {
                WorkingCircle()
                Text("Writing…").font(.caption).foregroundStyle(.secondary)
            } else if enhanced && model.enhancedStale {
                Label("Made from other words",
                      systemImage: "exclamationmark.triangle.fill")
                    .font(.caption)
                    .foregroundStyle(.yellow)
                    .help("The original was changed since: Enhance writes it again")
            }
            Spacer(minLength: 4)
            if enhanced {
                Button { model.dismissEnhanced() } label: {
                    Image(systemName: writing ? "stop.circle"
                                              : "xmark.circle.fill")
                        .foregroundStyle(.secondary)
                        .frame(width: 22, height: 22)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.borderless)
                .help(writing ? "Stop the assistant"
                              : "Let the enhanced prompt go")
                .accessibilityLabel(writing ? Text("Stop")
                                            : Text("Discard Enhanced Prompt"))
            }
        }
        .lineLimit(1)
        .padding(.leading, margin - 2)
        .padding(.trailing, 14)
        .frame(height: Self.height)
    }

    private func badge(_ t: String, fill: Color) -> some View {
        Text(verbatim: t)
            .font(.caption.weight(.semibold))
            .padding(.horizontal, 8)
            .padding(.vertical, 2)
            .background(Capsule().fill(fill))
    }
}
