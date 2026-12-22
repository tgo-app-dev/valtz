import AVFoundation
import AppKit
import SwiftUI

/// The Gen screen's right side (DESIGN §10a Gen), in the inspector's
/// place: two rounded panels floating clear of the window's edges, one
/// stacked on the other -- the ASSET LIBRARY behind, at the top, the
/// SCRATCH TRAY in front, lower by a title row, so the library's title
/// shows over it. A click on the title behind swaps them: the one clicked
/// comes down in front, the other goes up behind, its title alone left
/// in sight.
struct GenShelfColumn: View {
    @Bindable var model: AppModel

    /// What the window widens by for it: the panel and its margins.
    static let width: CGFloat = 340
    static let margin: CGFloat = 14
    /// A panel's title row: what of the one behind stays in sight.
    static let titleHeight: CGFloat = 40

    var body: some View {
        GeometryReader { g in
            let h = max(200, g.size.height - Self.margin * 2
                        - Self.titleHeight)
            ZStack(alignment: .top) {
                card(.library, height: h)
                card(.tray, height: h)
            }
            .padding(.horizontal, Self.margin)
            .padding(.vertical, Self.margin)
        }
        .frame(width: Self.width)
        .transition(.move(edge: .trailing).combined(with: .opacity))
    }

    private func card(_ s: GenShelf, height: CGFloat) -> some View {
        let front = model.genShelf == s
        return GenShelfPanel(model: model, shelf: s, front: front)
            .frame(height: height)
            .offset(y: front ? Self.titleHeight : 0)
            .zIndex(front ? 1 : 0)
    }
}

/// One of the two panels: its title row (the sort menu at its right), the
/// tray's tool row under it, and its tiles, two a row.
private struct GenShelfPanel: View {
    @Bindable var model: AppModel
    let shelf: GenShelf
    let front: Bool
    @Environment(\.colorScheme) private var scheme
    @State private var dropTargeted = false

    private var title: String {
        shelf == .tray ? String(localized: "Scratch Tray")
                       : String(localized: "Asset Library")
    }

    private var items: [AssetDTO] {
        shelf == .tray ? model.trayItems : model.libraryItems
    }

    var body: some View {
        VStack(spacing: 0) {
            titleRow
            if shelf == .tray {
                toolRow
            }
            Divider().opacity(front ? 1 : 0)
            tiles
                .opacity(front ? 1 : 0)
                .allowsHitTesting(front)
        }
        .background {
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .fill(Color(nsColor: .windowBackgroundColor))
                .overlay {
                    // Behind: a shade darker, its tiles out of reach.
                    if !front {
                        RoundedRectangle(cornerRadius: 16,
                                         style: .continuous)
                            .fill(Color.primary.opacity(
                                scheme == .dark ? 0.05 : 0.035))
                    }
                }
        }
        .clipShape(RoundedRectangle(cornerRadius: 16, style: .continuous))
        .overlay {
            RoundedRectangle(cornerRadius: 16, style: .continuous)
                .strokeBorder(dropTargeted ? Color.accentColor
                                           : Color(nsColor: .separatorColor),
                              lineWidth: dropTargeted ? 3 : 0.5)
        }
        // Files from outside: into the tray, as scratch.
        .onDrop(of: DroppedMedia.dropTypes,
                delegate: TrayDrop(model: model, shelf: shelf,
                                   targeted: $dropTargeted))
        .shadow(color: .black.opacity(front ? 0.22 : 0.10),
                radius: front ? 14 : 6, y: front ? 4 : 1)
    }

    private var titleRow: some View {
        HStack(spacing: 8) {
            Image(systemName: shelf == .tray ? "tray.full"
                                             : "photo.on.rectangle.angled")
                .font(.system(size: 13))
                .foregroundStyle(front ? Color.accentColor : .secondary)
            Text(verbatim: title)
                .font(.system(size: 13, weight: .semibold))
                .foregroundStyle(front ? .primary : .secondary)
            Text(verbatim: String(items.count))
                .font(.system(size: 11).monospacedDigit())
                .foregroundStyle(.tertiary)
            Spacer(minLength: 0)
            if front {
                sortMenu
            } else {
                Image(systemName: "chevron.down")
                    .font(.system(size: 10, weight: .semibold))
                    .foregroundStyle(.tertiary)
            }
        }
        .padding(.horizontal, 14)
        .frame(height: GenShelfColumn.titleHeight)
        .contentShape(Rectangle())
        // The panel behind brought to the front: a Button over its row
        // (it holds no menu then) -- a click as AppKit hands it on,
        // which a tap gesture missed when posted (the intro's tour).
        .overlay {
            if !front {
                Button { model.setGenShelf(shelf) } label: {
                    Color.clear.contentShape(Rectangle())
                }
                .buttonStyle(.plain)
            }
        }
        .tourTarget(shelf == .tray ? "gen.tray" : "gen.library")
        .help(front ? Text(verbatim: title)
                    : Text("Bring \(title) to the front"))
        .accessibilityAddTraits(.isButton)
        .accessibilityLabel(Text(verbatim: title))
    }

    private var sort: Binding<GenSort> {
        shelf == .tray ? $model.traySort : $model.librarySort
    }

    private var sortMenu: some View {
        Menu {
            Picker("Sort By", selection: sort.key) {
                ForEach(GenSort.Key.allCases) { k in
                    Text(verbatim: k.label).tag(k)
                }
            }
            .pickerStyle(.inline)
            Picker("Order", selection: sort.ascending) {
                Text(sort.wrappedValue.key == .made ? "Newest First"
                                                    : "Descending")
                    .tag(false)
                Text(sort.wrappedValue.key == .made ? "Oldest First"
                                                    : "Ascending")
                    .tag(true)
            }
            .pickerStyle(.inline)
        } label: {
            Image(systemName: "arrow.up.arrow.down")
                .font(.system(size: 12))
        }
        .menuStyle(.borderlessButton)
        .menuIndicator(.hidden)
        .fixedSize()
        .help("Sort")
    }

    /// The tray's tools, under its title: what is in it, Clear.
    private var toolRow: some View {
        let accepted = model.trayItems.filter { !$0.isScratch }.count
        return HStack(spacing: 8) {
            // Its results, or the prompts they were made with.
            Picker("Show", selection: $model.genTrayPrompts) {
                Image(systemName: "square.grid.2x2")
                    .help("Results")
                    .tag(false)
                Image(systemName: "text.quote")
                    .help("Prompts, before and after enhancement")
                    .tag(true)
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .fixedSize()
            .controlSize(.small)
            Text("\(String(accepted)) accepted")
                .font(.system(size: 11))
                .foregroundStyle(.secondary)
            Spacer(minLength: 0)
            Button {
                model.clearScratchTray()
            } label: {
                Label(String(localized: "gen.tray.clear",
                             defaultValue: "Clear"),
                      systemImage: "trash")
                    .font(.system(size: 11))
            }
            .buttonStyle(.borderless)
            .disabled(model.trayItems.isEmpty || !front)
            .help("Clear the tray: what was not accepted is removed; what was stays in the Asset Library")
        }
        .padding(.horizontal, 14)
        .padding(.bottom, 8)
        .opacity(front ? 1 : 0)
    }

    @ViewBuilder
    private var tiles: some View {
        if shelf == .tray && model.genTrayPrompts {
            GenTrayPrompts(model: model)
        } else {
            grid
        }
    }

    private var grid: some View {
        let columns = [GridItem(.flexible(), spacing: 14),
                       GridItem(.flexible(), spacing: 14)]
        return ScrollView {
            if items.isEmpty {
                Text(shelf == .tray
                     ? "What you generate here lands in the tray. Accept it to keep it in the project."
                     : "The project's pictures, clips, sounds and multi-shot plans.")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .multilineTextAlignment(.center)
                    .padding(24)
                    .frame(maxWidth: .infinity)
            }
            LazyVGrid(columns: columns, spacing: 14) {
                ForEach(items) { a in
                    GenTile(model: model, asset: a, inTray: shelf == .tray,
                            list: items)
                        .id(a.id)
                }
            }
            .padding(14)
            // A click between the tiles lets the picked ones go.
            .background {
                Color.clear.contentShape(Rectangle())
                    .onTapGesture { model.genSelection = [] }
            }
        }
    }
}

/// The Scratch Tray's PROMPTS (DESIGN §10a Gen): each its results were
/// made with -- an enhanced one with the words before it, under it --
/// each loaded into the prompt box by its button or a double-click.
private struct GenTrayPrompts: View {
    @Bindable var model: AppModel

    var body: some View {
        let list = model.trayPrompts
        ScrollView {
            if list.isEmpty {
                Text("The prompts of what you generate here show here — as you wrote them, and as enhanced.")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .multilineTextAlignment(.center)
                    .padding(24)
                    .frame(maxWidth: .infinity)
            }
            LazyVStack(spacing: 10) {
                ForEach(list) { p in
                    card(p)
                }
            }
            .padding(14)
        }
    }

    private func card(_ p: AppModel.TrayPrompt) -> some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 6) {
                Text(p.original != nil ? "Enhanced" : "Prompt")
                    .font(.system(size: 10, weight: .semibold))
                    .foregroundStyle(p.original != nil ? Color.accentColor
                                                       : .secondary)
                if p.made > 0 {
                    Text(p.made == 1 ? String(localized: "1 result")
                                     : String(localized: "\(p.made) results"))
                        .font(.system(size: 10).monospacedDigit())
                        .foregroundStyle(.tertiary)
                }
                Spacer(minLength: 0)
            }
            words(p.prompt, primary: true)
            if let o = p.original {
                Divider().opacity(0.6)
                Text("Before enhancing")
                    .font(.system(size: 10, weight: .semibold))
                    .foregroundStyle(.secondary)
                words(o, primary: false)
            }
        }
        .padding(10)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(Color(nsColor: .quaternarySystemFill),
                    in: RoundedRectangle(cornerRadius: 10,
                                         style: .continuous))
    }

    /// A prompt's words, a few lines, and its Load button.
    private func words(_ a: AssetDTO, primary: Bool) -> some View {
        HStack(alignment: .top, spacing: 8) {
            Text(verbatim: a.text ?? a.name)
                .font(.system(size: primary ? 12 : 11))
                .foregroundStyle(primary ? .primary : .secondary)
                .lineLimit(primary ? 5 : 3)
                .frame(maxWidth: .infinity, alignment: .leading)
                .help(Text(verbatim: a.text ?? a.name))
            Button {
                model.usePrompt(a)
            } label: {
                Image(systemName: "arrow.down.doc")
                    .font(.system(size: 12, weight: .medium))
                    .frame(width: 24, height: 22)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.borderless)
            .help("Load into the prompt box")
        }
        .contentShape(Rectangle())
        .onTapGesture(count: 2) { model.usePrompt(a) }
    }
}

/// The SCRATCH TRAY's drop: media from outside -- the Finder's files, a
/// browser's picture -- imported as scratch tiles (DESIGN §10a Gen). The
/// library's panel takes none; tiles dragged from either are not taken.
private struct TrayDrop: DropDelegate {
    let model: AppModel
    let shelf: GenShelf
    @Binding var targeted: Bool

    /// The drag's own pasteboard (DragBoard).
    private var pasteboard: NSPasteboard { DragBoard.pasteboard }

    func validateDrop(info: DropInfo) -> Bool {
        guard shelf == .tray, !model.agentHolds else { return false }
        let pb = pasteboard
        return DroppedMedia.rows(pb).isEmpty && DroppedMedia.peek(pb).media
    }

    func dropEntered(info: DropInfo) { targeted = true }
    func dropExited(info: DropInfo) { targeted = false }

    func performDrop(info: DropInfo) -> Bool {
        targeted = false
        let intake = DroppedMedia.take(pasteboard)
        AppModel.dropLog.notice("taken on the tray: \(intake.files.count) file(s), makes \(intake.makes)")
        model.takeIntoTray(intake)
        return true
    }
}

/// A tile: a card floating -- a rim light or dark with the look, and a
/// shadow -- the picture on top, cut off from its label by a straight
/// line: the name, and in the tray how long it took and the model that
/// made it. Accepted, a check at its top right (the tray's); being made,
/// its latest preview and how far it is. A click picks it (⌘ and ⇧ more),
/// a double-click puts it on the stage; dragged -- with the others
/// picked -- onto the stage or the prompt. Under the pointer, a capsule
/// over the picture: to the stage, to the prompt's row, and in the tray
/// accept.
struct GenTile: View {
    @Bindable var model: AppModel
    let asset: AssetDTO
    let inTray: Bool
    /// The panel's tiles in order: what a ⇧-click picks through, and the
    /// order a drag of several carries them in.
    let list: [AssetDTO]
    @State private var image: CGImage?
    @State private var hovering = false
    @State private var overActions = false
    @Environment(\.colorScheme) private var scheme

    static let radius: CGFloat = 10
    /// The rim's width: wide enough to read as the tile's edge.
    static let rimWidth: CGFloat = 2

    private var picked: Bool { model.genSelection.contains(asset.id) }
    private var onStage: Bool { model.genStage.contains(asset.id) }
    /// A multi-shot plan: opened in its planner, on no stage or row.
    private var isPlan: Bool { model.isPlanAsset(asset) }

    /// The label's height under the picture: a row for the name, and in
    /// the tray a second for how it was made.
    private var labelHeight: CGFloat { inTray ? 38 : 24 }

    var body: some View {
        card(model.genTask(of: asset.id))
            .tourTarget("gen.tile.\(asset.id)")
            .onHover { h in
                withAnimation(.easeOut(duration: 0.12)) { hovering = h }
            }
            .help(Text(verbatim: asset.name))
            .task(id: "\(asset.id)-\(asset.head)-\(asset.modified)-\(asset.plan?.take ?? "")") {
                await load()
            }
    }

    private func card(_ task: TaskDTO?) -> some View {
        let shape = RoundedRectangle(cornerRadius: Self.radius,
                                     style: .continuous)
        // The card -- the click, the double-click and the drag its own:
        // the capsule over it keeps its buttons' (an ancestor's
        // double-click held every button's click back, and a pointer
        // moving off took the capsule and its click with it).
        return VStack(spacing: 0) {
            Color(nsColor: .quaternarySystemFill)
                .aspectRatio(1, contentMode: .fit)
                .overlay { picture(task) }
                .clipped()
            // The split: straight, no corner of its own.
            Rectangle()
                .fill(splitLine)
                .frame(height: 1)
            label(task)
                .frame(height: labelHeight)
                .frame(maxWidth: .infinity)
                .background(labelGround)
        }
        .clipShape(shape)
        .contentShape(shape)
        .onTapGesture { model.clickGenTile(asset.id, in: list) }
        .onDrag {
            let ids = model.genDragIds(from: asset.id, in: list)
            genLog.info("drag \(ids.count) tile(s)")
            return NSItemProvider(object: AppModel.assetDrag(ids)
                                    as NSString)
        } preview: {
            dragPreview
        }
        // Floating: a rim, light on light, dark on dark, and a shadow
        // under it.
        .overlay {
            shape.strokeBorder(rim, lineWidth: Self.rimWidth)
                .allowsHitTesting(false)
        }
        .overlay {
            if picked {
                shape.inset(by: -3.5)
                    .strokeBorder(Color.accentColor, lineWidth: 2.5)
                    .allowsHitTesting(false)
            }
        }
        .shadow(color: .black.opacity(scheme == .dark ? 0.55 : 0.22),
                radius: hovering ? 9 : 6, y: hovering ? 4 : 3)
        .overlay(alignment: .topTrailing) {
            if inTray && !asset.isScratch && task == nil {
                Image(systemName: "checkmark.circle.fill")
                    .font(.system(size: 17))
                    .symbolRenderingMode(.palette)
                    .foregroundStyle(.white, Color.accentColor)
                    // On any picture, any accent: a dark ring under it.
                    .background(Circle().fill(.black.opacity(0.45))
                        .padding(-1.5))
                    .shadow(color: .black.opacity(0.3), radius: 2)
                    .padding(7)
                    .help("Accepted: in the Asset Library")
                    .allowsHitTesting(false)
            }
        }
        .overlay(alignment: .topLeading) {
            HStack(spacing: 4) {
                if asset.kind != "image" {
                    badge(isPlan ? "film.stack"
                          : asset.kind == "video" ? "video.fill"
                                                  : "waveform")
                }
                if onStage && task == nil {
                    badge("eye.fill")
                        .help("On the stage")
                }
            }
            .padding(7)
            .allowsHitTesting(false)
        }
        // Over the picture's foot, clear of the label.
        .overlay(alignment: .bottom) {
            if (hovering || overActions || model.genHoverShown == asset.id)
                && task == nil {
                actions
                    .onHover { overActions = $0 }
                    .padding(.bottom, labelHeight + 1 + 8)
                    .transition(.opacity.combined(with: .scale(0.9)))
            }
        }
        .overlay(alignment: .bottom) {
            if let task {
                GenTaskProgress(model: model, asset: asset.id, task: task)
                    .padding(.bottom, labelHeight + 1)
            }
        }
        // A tray item not on the stage: dropped alone, at its top right,
        // in the capsule's glass.
        .overlay(alignment: .topTrailing) {
            if inTray && !onStage && task == nil
                && (hovering || overActions
                    || model.genHoverShown == asset.id) {
                dropButton
                    .onHover { overActions = $0 }
                    .padding(6)
                    .transition(.opacity.combined(with: .scale(0.9)))
            }
        }
    }

    /// The label: the name, and in the tray how long it took and its
    /// model where the recipe says.
    private func label(_ task: TaskDTO?) -> some View {
        VStack(alignment: .leading, spacing: 1) {
            Text(verbatim: asset.name)
                .font(.system(size: 11, weight: picked ? .semibold
                                                       : .medium))
                .foregroundStyle(.primary)
                .lineLimit(1)
                .truncationMode(.middle)
            if inTray {
                Text(verbatim: task == nil ? made : "")
                    .font(.system(size: 10).monospacedDigit())
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                    .truncationMode(.tail)
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.horizontal, 8)
    }

    /// "12.3 sec · Qwen-Image 2.1 Turbo": what is known of it.
    private var made: String {
        var parts: [String] = []
        if let p = asset.plan {
            return p.empty ? String(localized: "Empty plan") : planWords(p)
        }
        // A batch's picture: its share of the batch's time.
        if let s = asset.timing?.seconds, s.isFinite, s > 0 {
            parts.append(InspectorView.duration(
                s / Double(model.batchShare(of: asset))))
        }
        if let m = asset.recipe?.model, !m.isEmpty {
            parts.append(model.modelName(m))
        }
        return parts.joined(separator: " · ")
    }

    /// "3 segments · 8.5 s".
    private func planWords(_ p: PlanSummaryDTO) -> String {
        let n = p.segments == 1 ? String(localized: "1 segment")
            : String(localized: "\(String(p.segments)) segments")
        return n + " · " + String(format: "%.1f s", p.seconds)
    }

    /// The line between the picture and its label.
    private var splitLine: Color {
        scheme == .dark ? Color.black.opacity(0.6)
                        : Color.black.opacity(0.12)
    }

    /// The label's ground: the panel's, a shade off it.
    private var labelGround: Color {
        scheme == .dark ? Color(nsColor: .controlBackgroundColor)
                        : Color.white
    }

    /// The rim: light on a light look, dark on a dark one.
    private var rim: Color {
        scheme == .dark ? Color.black.opacity(0.75)
                        : Color.white.opacity(0.95)
    }

    private func badge(_ symbol: String) -> some View {
        Image(systemName: symbol)
            .font(.system(size: 9))
            .foregroundStyle(.white)
            .frame(width: 18, height: 18)
            .background(Circle().fill(.black.opacity(0.5)))
    }

    /// What follows the pointer: the picture, and how many go with it.
    private var dragPreview: some View {
        let n = model.genDragIds(from: asset.id, in: list).count
        return ZStack(alignment: .topTrailing) {
            Group {
                if let image {
                    Image(decorative: image, scale: 1)
                        .resizable().aspectRatio(contentMode: .fill)
                } else {
                    Color.gray.opacity(0.3)
                }
            }
            .frame(width: 96, height: 96)
            .clipShape(RoundedRectangle(cornerRadius: 8,
                                        style: .continuous))
            if n > 1 {
                Text(verbatim: String(n))
                    .font(.system(size: 11, weight: .bold).monospacedDigit())
                    .foregroundStyle(.white)
                    .padding(.horizontal, 6).padding(.vertical, 2)
                    .background(Capsule().fill(Color.red))
                    .offset(x: 6, y: -6)
            }
        }
        .padding(8)
    }

    @ViewBuilder
    private func picture(_ task: TaskDTO?) -> some View {
        if task != nil, let t = model.batchCell(of: asset.id)
            ?? (model.batchPlace(of: asset.id) == nil
                ? model.taskThumbs[asset.id] : nil) {
            Image(decorative: t, scale: 1)
                .resizable()
                .aspectRatio(contentMode: .fill)
        } else if let image {
            Image(decorative: image, scale: 1)
                .resizable()
                .aspectRatio(contentMode: asset.kind == "audio" ? .fit
                                                                : .fill)
        } else if task != nil {
            ProgressView().controlSize(.small)
        } else if isPlan {
            VStack(spacing: 8) {
                Image(systemName: "film.stack")
                    .font(.system(size: 28))
                Text("Multi-shot Plan")
                    .font(.system(size: 10, weight: .medium))
                // The library's label is one row: told here.
                if !inTray, !made.isEmpty {
                    Text(verbatim: made)
                        .font(.system(size: 10).monospacedDigit())
                        .foregroundStyle(.tertiary)
                }
            }
            .foregroundStyle(.secondary)
        } else {
            Image(systemName: asset.kind == "audio" ? "waveform"
                              : asset.kind == "video" ? "film" : "photo")
                .font(.system(size: 28))
                .foregroundStyle(.tertiary)
        }
    }

    /// The capsule of three: stage, row, accept.
    private var actions: some View {
        HStack(spacing: 2) {
            if isPlan {
                capsuleButton("square.and.pencil",
                              help: "Open in the Multi-shot Planner") {
                    model.openPlan(asset.id)
                }
            } else if onStage {
                // On the stage already: taken off it.
                capsuleButton("eye.slash", help: "Remove from the stage") {
                    model.removeFromGenStage(asset.id)
                }
            } else {
                capsuleButton("eye", help: "Send to the stage") {
                    model.sendToGenStage(asset.id)
                }
            }
            if !isPlan {
                capsuleButton("paperclip",
                              help: "Send to the prompt's references") {
                    model.sendToGenRow(asset.id)
                }
            }
            // The library's are the project's: nothing to accept.
            if inTray {
                capsuleButton(asset.isScratch ? "checkmark"
                                              : "checkmark.circle.fill",
                              help: asset.isScratch && isPlan
                                  ? "Save the plan and its references to the Asset Library — its takes stay here until you accept them"
                                  : asset.isScratch
                                  ? "Accept into the Asset Library, with its prompt and references"
                                  : "In the Asset Library",
                              on: !asset.isScratch) {
                    model.acceptScratch(asset.id)
                }
                .disabled(!asset.isScratch)
            }
        }
        .padding(3)
        .glassEffect(.regular, in: Capsule())
    }

    /// The tile's trash: a scratch result removed, an accepted one taken
    /// out of the tray.
    private var dropButton: some View {
        Button {
            model.dropScratch(asset.id)
        } label: {
            Image(systemName: "trash")
                .font(.system(size: 13, weight: .semibold))
                .foregroundStyle(Color.primary)
                .frame(width: 30, height: 30)
                .contentShape(Circle())
        }
        .buttonStyle(.plain)
        .glassEffect(.regular, in: Circle())
        .help(asset.isScratch
              ? "Remove it from the Scratch Tray"
              : "Take it out of the Scratch Tray — it stays in the Asset Library")
    }

    private func capsuleButton(_ symbol: String, help: LocalizedStringKey,
                               on: Bool = false,
                               action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: symbol)
                .font(.system(size: 13, weight: .semibold))
                .foregroundStyle(on ? Color.accentColor : Color.primary)
                .frame(width: 30, height: 26)
                .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        .help(help)
    }

    private func load() async {
        guard asset.isMade, let core = model.core,
              let project = model.projectId else { return }
        if asset.kind == "audio", let url = asset.url {
            image = await AudioWaveform.image(url, width: 384, height: 384)
            return
        }
        // A 3-D asset: drawn by the app's renderer (the core draws none).
        if model.isSceneAsset(asset) {
            image = SceneThumbnails.shared.image(for: asset, model: model,
                                                 pixels: 384)
            return
        }
        // A plan's look: its first take's, once one is made.
        let id = isPlan ? asset.plan?.take ?? "" : asset.id
        guard !id.isEmpty else {
            image = nil
            return
        }
        image = await Task.detached(priority: .utility) {
            core.thumbnail(project: project, asset: id, maxPixels: 512)
                .flatMap { AppModel.loadImage($0) }
        }.value
    }
}

/// A generation being made, over its preview -- a tray tile's, the
/// stage's: how far (a bar, or Preparing / Queued), and Stop -- a batch's
/// picture stopped alone, the others going on.
struct GenTaskProgress: View {
    @Bindable var model: AppModel
    let asset: String
    let task: TaskDTO
    /// The stage's is larger than a tile's, and says -- as the editor's
    /// status does -- the phase and the time: on one line where the item
    /// is wide enough, on two where not, the bar alone where not even.
    var large = false

    private var fraction: Double? {
        let p = model.jobs[task.job]?.progress ?? task.progress
        return task.state == "running" && p > 0 ? min(1, max(0, p)) : nil
    }

    private var caption: String {
        let kind: Modality = switch model.asset(id: asset)?.kind {
        case "video": .video
        case "audio": .audio
        default: .image
        }
        if let p = model.jobs[task.job]?.phase {
            return p.caption(kind: kind)
        }
        return task.state == "running" ? String(localized: "Preparing…")
                                       : String(localized: "Queued")
    }

    var body: some View {
        Group {
            if large {
                ViewThatFits(in: .horizontal) {
                    oneLine
                    twoLines
                    barAlone
                }
                .frame(maxWidth: GenerationStatus.defaultWidth)
            } else {
                small
            }
        }
        .padding(.horizontal, large ? 10 : 8)
        .padding(.vertical, large ? 7 : 6)
        .background(RoundedRectangle(cornerRadius: large ? 14 : 12,
                                     style: .continuous)
            .fill(.black.opacity(0.55)))
        .padding(large ? 12 : 8)
    }

    /// The tray's: the bar, or its words while nothing is counted.
    private var small: some View {
        HStack(spacing: 6) {
            if let f = fraction {
                ProgressView(value: f)
                    .progressViewStyle(.linear)
                    .tint(.white)
            } else {
                Text(caption)
                    .font(.system(size: 10, weight: .medium))
                    .foregroundStyle(.white)
                    .lineLimit(1)
                Spacer(minLength: 0)
            }
            stop
        }
    }

    private var bar: some View {
        PhaseBar(fraction: fraction)
            .progressViewStyle(.linear)
            .tint(.white)
    }

    private var words: some View {
        Text(caption)
            .font(.system(size: 11, weight: .medium).monospacedDigit())
            .foregroundStyle(.white)
            .lineLimit(1)
            .fixedSize()
    }

    private var time: some View {
        TimelineView(.periodic(from: .now, by: 1)) { ctx in
            let t = model.taskTiming(task.job)
            if let start = t.started {
                Text(GenerationStatus.timing(start: start, now: ctx.date,
                                             ends: t.ends))
                    .font(.system(size: 11).monospacedDigit())
                    .foregroundStyle(.white.opacity(0.75))
                    .lineLimit(1)
                    .fixedSize()
            }
        }
    }

    /// "Generating · 47%  0:42 of ~1:30" beside a bar of 80 at least.
    private var oneLine: some View {
        HStack(spacing: 8) {
            bar.frame(minWidth: 80, maxWidth: .infinity)
            words
            time
            stop
        }
    }

    /// The words and the time over the bar.
    private var twoLines: some View {
        VStack(alignment: .leading, spacing: 5) {
            HStack(spacing: 8) {
                words
                Spacer(minLength: 0)
                time
            }
            HStack(spacing: 8) {
                bar.frame(minWidth: 40, maxWidth: .infinity)
                stop
            }
        }
    }

    private var barAlone: some View {
        HStack(spacing: 6) {
            bar
            stop
        }
    }

    private var stop: some View {
        Button {
            if model.batchPlace(of: asset) != nil {
                model.stopBatchPicture(asset)
            } else {
                model.cancel(job: task.job)
            }
        } label: {
            Image(systemName: "xmark")
                .font(.system(size: large ? 10 : 9, weight: .bold))
                .foregroundStyle(.white)
                .frame(width: large ? 20 : 18, height: large ? 20 : 18)
                .background(Circle().fill(.white.opacity(0.25)))
        }
        .buttonStyle(.plain)
        .help(model.batchPlace(of: asset) != nil
              ? "Stop this picture: the others go on" : "Stop")
    }
}
