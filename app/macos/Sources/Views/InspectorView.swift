import AppKit
import SwiftUI

/// The inspector (the title bar's ⓘ): a grey column on the window's
/// right, under the title bar, in Preview's small type. Its sections:
///   Information  what is on the stage: its pixels, how it was made, the
///                adjustments shown on it, where its file is;
///   Layers       the picture on the stage's layer stack (LayersSection);
///   Assets       everything the project holds, in folders -- its history
///                too: each result as made, what it was made from, to
///                compare on the stage (AssetsSection).
/// Shown ONE AT A TIME, picked in a navigation row and taking the whole
/// height (the default) -- or STACKED: each under a header that folds it
/// to that one row (a click), the open ones sharing the height, as an
/// image editor's panels; so the assets can be read beside the layers,
/// and dropped on the very layer they go to. An icon switches between
/// the two (`AppModel.inspectorStacked`): at the top right beside the
/// navigation row, or -- stacked, where the first row is the first
/// section's header -- centred at the foot.
struct InspectorView: View {
    @Bindable var model: AppModel

    /// The section shown: in the Prompt Editor, Layers or Assets -- what
    /// the prompt draws on, dragged into it -- whatever was asked for;
    /// VIEW ONLY, Information alone (the tab asked for kept for after).
    private var section: InspectorTab {
        if model.viewOnly { return .info }
        return model.promptImmersive ? .assets : model.inspectorTab
    }

    /// The sections offered: the Prompt Editor's two, view only
    /// Information, else the three.
    private var sections: [InspectorTab] {
        model.viewOnly ? [.info]
            : model.promptImmersive ? [.assets]
            : InspectorTab.allCases
    }

    /// Nothing in Information to edit (AppModel.viewOnly, or an agent at
    /// work holding the project): what is shown is read, not set.
    private var readOnly: Bool { model.viewOnly || model.agentHolds }

    /// Information's folded sections: how it was made, its prompt.
    @AppStorage("view.info.methodFolded") private var methodFolded = false
    @AppStorage("view.info.promptFolded") private var promptFolded = false

    var body: some View {
        VStack(spacing: 0) {
            // The Agent's screen: Assets alone -- dragged into its input,
            // a transcript reopened as a chat.
            if model.screen == .agent {
                Label(InspectorTab.assets.label,
                      systemImage: InspectorTab.assets.symbol)
                    .font(.system(size: 11, weight: .semibold))
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 16)
                    .padding(.top, 12)
                    .padding(.bottom, 4)
                content(.assets, stacked: false)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            // View only: Information alone, no sections to stack or pick.
            } else if model.viewOnly {
                Label(InspectorTab.info.label,
                      systemImage: InspectorTab.info.symbol)
                    .font(.system(size: 11, weight: .semibold))
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 16)
                    .padding(.top, 12)
                    .padding(.bottom, 4)
                content(.info, stacked: false)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else if model.inspectorStacked {
                stacked
                // The way back to one section at a time, at the foot.
                modeButton
                    .frame(maxWidth: .infinity)
                    .padding(.vertical, 6)
                    .overlay(alignment: .top) { Divider() }
            } else {
                HStack(spacing: 8) {
                    Picker("Section", selection: Binding(
                        get: { section },
                        set: { model.inspectorTab = $0 })) {
                        ForEach(sections) { t in
                            Label(t.label, systemImage: t.symbol).tag(t)
                        }
                    }
                    .pickerStyle(.segmented)
                    .labelsHidden()
                    .tourTarget("inspector.picker")
                    // Made again when its sections change (the Prompt
                    // Editor's two, the stage's three): the segmented
                    // control keeps the widths it had, and the new labels
                    // were cut to "…".
                    .id(model.promptImmersive)
                    modeButton
                }
                .padding(.leading, 16)
                .padding(.trailing, 10)
                .padding(.top, 10)
                .padding(.bottom, 6)
                content(section, stacked: false)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            }
        }
        .font(.system(size: 11))
        .controlSize(.small)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        // Tucked under the title bar: the grey starts below it, and
        // nothing scrolls up behind it.
        .background { Color.valtzPanel }
        .clipped()
    }

    /// One at a time, or stacked: the icon at the top right, or at the
    /// foot.
    private var modeButton: some View {
        let on = model.inspectorStacked
        return Button {
            withAnimation(AppModel.motion) { model.inspectorStacked.toggle() }
        } label: {
            Image(systemName: "rectangle.split.1x2")
                .font(.system(size: 13))
                .foregroundStyle(on ? Color.accentColor : Color.secondary)
                .frame(width: 24, height: 22)
                .background(RoundedRectangle(cornerRadius: 5)
                    .fill(on ? Color.accentColor.opacity(0.18) : .clear))
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(on ? "Show one section at a time"
                 : "Stack the sections, each folding to its header")
        .accessibilityLabel(Text(on ? "Show one section at a time"
                                    : "Stack the sections"))
    }

    @ViewBuilder
    private func content(_ t: InspectorTab, stacked: Bool) -> some View {
        switch t {
        case .info: information
        case .assets:
            AssetsSection(model: model, notes: !stacked)
                .tourTarget("inspector.assets")
        }
    }

    /// The sections stacked, each under its header; the open ones share
    /// the height by their weights -- the top edge of a header between
    /// two open ones is a divider, dragged to give one more of it.
    private var stacked: some View {
        StackedPanels {
            ForEach(sections) { t in
                let open = !model.inspectorFolded.contains(t)
                PanelHeader(tab: t, open: open) {
                    withAnimation(AppModel.motion) {
                        model.toggleInspectorFold(t)
                    }
                }
                .tourTarget("inspector.header.\(t.rawValue)")
                .overlay(alignment: .top) {
                    if let pair = resizePair(at: t) {
                        PanelDivider(model: model, above: pair.above,
                                     below: pair.below)
                    }
                }
                // Over the section above it: its divider is on top.
                .zIndex(1)
                if open {
                    content(t, stacked: true)
                        .padding(.top, 4)
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                        .clipped()
                        .onGeometryChange(for: CGFloat.self) {
                            $0.size.height
                        } action: { model.inspectorHeights[t] = $0 }
                        .layoutValue(key: PanelWeight.self,
                                     value: model.inspectorWeight(t))
                        .transition(.opacity)
                }
            }
        }
    }

    /// The two open sections the top edge of `t`'s header lies between:
    /// the last open one above it, the first open one from it down.
    private func resizePair(at t: InspectorTab)
        -> (above: InspectorTab, below: InspectorTab)? {
        guard let i = sections.firstIndex(of: t) else { return nil }
        let open = { (s: InspectorTab) in !model.inspectorFolded.contains(s) }
        guard let above = sections[..<i].last(where: open),
              let below = sections[i...].first(where: open) else {
            return nil
        }
        return (above, below)
    }

    private var information: some View {
        Group {
            if let a = model.currentAsset {
                ScrollView {
                    VStack(alignment: .leading, spacing: 10) {
                        missingFiles
                        details(a)
                    }
                    .padding(.horizontal, 16)
                    .padding(.vertical, 14)
                    .frame(maxWidth: .infinity, alignment: .leading)
                }
            } else if model.missingHolds {
                ScrollView {
                    missingFiles
                        .padding(.horizontal, 16)
                        .padding(.vertical, 14)
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
            } else if model.projectViews.isEmpty, model.projectId != nil,
                      !readOnly {
                // An empty project: set up here, or by its first result.
                ScrollView {
                    VStack(alignment: .leading, spacing: 10) {
                        section("Project") {
                            Text("Its first result makes the project a still or a timeline. Or set it up now:")
                                .font(.system(size: 11))
                                .foregroundStyle(.secondary)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                        ProjectSetupForm(model: model)
                    }
                    .padding(.horizontal, 16)
                    .padding(.vertical, 14)
                    .frame(maxWidth: .infinity, alignment: .leading)
                }
            } else {
                ContentUnavailableView(
                    "Nothing to inspect", systemImage: "info.circle",
                    description: Text(
                        "Generate an image to see its details here."))
                    .controlSize(.small)
            }
        }
    }

    /// The files the project uses that are missing (AppModel.missingHolds):
    /// each one's asset and where it was looked for -- the project open to
    /// be looked at, drawn without them, not changed.
    @ViewBuilder
    private var missingFiles: some View {
        let missing = model.document.missing
        if !missing.isEmpty {
            section("Missing Files") {
                Text("This project can be looked at, not changed, while these are missing: what uses them is drawn without them. Reconnect them and open the project again.")
                    .font(.system(size: 11))
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                ForEach(missing.prefix(50), id: \.self) { m in
                    VStack(alignment: .leading, spacing: 1) {
                        Text(verbatim: m.name)
                            .lineLimit(1)
                            .truncationMode(.middle)
                        Text(verbatim: m.path)
                            .font(.system(size: 10))
                            .foregroundStyle(.red)
                            .lineLimit(2)
                            .truncationMode(.middle)
                            .textSelection(.enabled)
                    }
                    .help(m.how == "original"
                          ? String(localized: "A linked original: moved, renamed, or on a drive not connected")
                          : String(localized: "A file of the project's own, gone from its package"))
                }
                if missing.count > 50 {
                    Text("and \(missing.count - 50) more")
                        .foregroundStyle(.secondary)
                }
            }
        }
    }

    /// A composition's information, read (CompositionInfoSection: a
    /// pencil on what may change); the project's with New Project… while
    /// it holds nothing yet, another with Use as Project.
    @ViewBuilder
    private func composition(_ a: AssetDTO) -> some View {
        CompositionInfoSection(model: model, asset: a, readOnly: readOnly)
        if !readOnly {
            if a.isProject {
                if projectIsBare(a) {
                    NewProjectButton(model: model).controlSize(.small)
                }
            } else {
                Button("Use as Project") { model.useAsProject(a) }
                    .help("Make this composition the project's")
                    .controlSize(.small)
            }
        }
    }

    /// The project holds nothing yet: its composition shows nothing, and
    /// no other picture, clip or sound is among the assets -- a new
    /// project is offered only then.
    private func projectIsBare(_ a: AssetDTO) -> Bool {
        let shows = a.layerStack.contains { $0.source != nil || $0.isMarkup }
        let others = model.assets.contains {
            $0.id != a.id && $0.kind != "text"
        }
        return !shows && !others
    }

    private func details(_ a: AssetDTO) -> some View {
        VStack(alignment: .leading, spacing: 16) {
            InfoNameField(model: model, asset: a, readOnly: readOnly)
            // Made here: when, how long, then what it is -- one group.
            if !a.isComposition, let r = a.recipe {
                madeWhen(r, timing: a.timing) { mediaRows(a) }
            }

            // Markup objects selected on it: where they lie, typed.
            if !readOnly, model.markupAsset?.id == a.id,
               let f = model.selectionFrame {
                SelectionFrameSection(model: model, frame: f)
            }

            if a.isComposition {
                composition(a)
            } else if let info = a.info {
                // Imported: what it is, under its kind.
                if a.recipe == nil {
                    section(a.kind == "audio" ? "Sound"
                            : a.kind == "video" ? "Clip" : "Picture") {
                        mediaRows(a)
                    }
                }
                let exif = ExifRow.rows(info.exif ?? [:])
                if !exif.isEmpty {
                    section("EXIF") {
                        ForEach(exif) { r in
                            row(verbatim: r.label) {
                                Text(verbatim: r.value)
                                    .textSelection(.enabled)
                                    .fixedSize(horizontal: false,
                                               vertical: true)
                            }
                        }
                    }
                }
            }
            if a.isComposition {
                selectedLayer(a)
            } else if let r = a.recipe {
                recipe(r, timing: a.timing, score: a.score)
            }
            toldIn(a)
            // A view of its own: the look changes with each step of a
            // drag, and read here the whole inspector was evaluated again.
            AdjustmentsInfo(model: model)
            if let missing = a.missing {
                // Its file is not there: where it was looked for.
                section("File") {
                    row("Missing") {
                        Text(verbatim: missing)
                            .foregroundStyle(.red)
                            .lineLimit(3)
                            .truncationMode(.middle)
                            .textSelection(.enabled)
                    }
                }
            } else if let url = a.url, a.standIn != true {
                section("File") {
                    row("Name") {
                        Text(verbatim: url.lastPathComponent)
                            .lineLimit(1)
                            .truncationMode(.middle)
                    }
                    if a.linked, let state = a.linkState {
                        row("Linked original") { Text(verbatim: state) }
                    }
                }
                Button("Show in Finder") {
                    NSWorkspace.shared.activateFileViewerSelecting([url])
                }
            }
        }
    }

    /// The composition's SELECTED layer -- the one the panels and the
    /// Layers section work on, when it is what the stage works on; else
    /// its layer 0: what it shows (that asset's kind and size or length),
    /// where it lies on a timeline, and how what it shows was made.
    @ViewBuilder
    private func selectedLayer(_ a: AssetDTO) -> some View {
        let id = model.stageStack?.id == a.id ? model.activeLayer : ""
        if let l = a.layerStack.first(where: { $0.id == id })
            ?? a.layerStack.first(where: { $0.id.isEmpty }) {
            let src = l.source.flatMap { s in
                model.asset(id: s)
            }
            VStack(alignment: .leading, spacing: 6) {
                let kind = AppModel.timelineKind(l, src)
                HStack(alignment: .firstTextBaseline, spacing: 6) {
                    InfoBadge(text: kind.word, tint: kind)
                    Text(verbatim: l.title)
                        .font(.system(size: 11, weight: .semibold))
                        .fixedSize(horizontal: false, vertical: true)
                }
                // The one the panels and the timeline work on -- else
                // layer 0, shown unselected.
                if model.stageStack?.id == a.id, model.isSelectedLayer(l.id) {
                    InfoBadge(text: "Selected", accent: true)
                }
                if let r = src?.recipe {
                    madeWhen(r, timing: src?.timing)
                }
                Grid(alignment: .leadingFirstTextBaseline,
                     horizontalSpacing: 8, verticalSpacing: 4) {
                    row("Shows") {
                        Text(verbatim: src?.name
                             ?? (l.isMarkup ? String(localized: "Markup")
                                 : String(localized: "Nothing: an empty layer")))
                            .lineLimit(2)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    if let src {
                        if let f = src.isComposition ? src.ownFrame
                            : src.info.map({ FrameSizeDTO(w: $0.frame.w,
                                                          h: $0.frame.h) }),
                           f.w > 0, src.kind != "audio" {
                            row("Dimensions") {
                                Text(verbatim: "\(f.w) × \(f.h)")
                            }
                        }
                        if let secs = src.info?.seconds, secs > 0 {
                            row("Duration") {
                                Text(verbatim: String(format: "%.2f", secs)
                                     + " s")
                            }
                        }
                    } else if let mk = l.markup {
                        row("Objects") {
                            Text(verbatim: String(mk.objects.count))
                        }
                    }
                    // On a timeline: where it starts, how long it runs.
                    if a.isTimeline, let r = a.compositionRate {
                        let span = model.currentClip?.id == a.id
                            ? model.stackPlayback?.layers
                                .first { $0.id == l.id } : nil
                        let start = span.map { r.frame(at: $0.start) }
                            ?? (l.time?.offset ?? 0)
                        row("Starts") {
                            Text(verbatim: r.timecode(start)).monospacedDigit()
                        }
                        if let len = span?.length.map({ r.frame(at: $0) })
                            ?? l.time.flatMap({ $0.duration > 0
                                ? $0.duration : nil }) {
                            row("Runs") {
                                Text(verbatim: r.timecode(len)).monospacedDigit()
                            }
                        }
                    }
                    if !l.visible {
                        row("Shown") { Text("Hidden") }
                    }
                }
            }
            if let src, let r = src.recipe {
                recipe(r, timing: src.timing, score: src.score)
            }
        }
    }

    /// The TEXT assets told from it -- its summaries (DESIGN §4i),
    /// transcripts (§4h) and beats (§4v) -- each opened in the Prompt
    /// Editor by a click.
    @ViewBuilder
    private func toldIn(_ a: AssetDTO) -> some View {
        let told = model.assets.filter { t in
            t.kind == "text" &&
                ["summarize-video", "transcribe-audio", "track-beats"]
                    .contains(t.recipe?.op ?? "") &&
                (t.recipe?.inputs ?? []).contains {
                    $0.role == "source" && $0.asset == a.id
                }
        }
        if !told.isEmpty {
            section("In Words") {
                ForEach(told) { t in
                    row(t.recipe?.op == "summarize-video" ? Text("Summary")
                        : t.recipe?.op == "track-beats" ? Text("Beats")
                        : Text("Transcript")) {
                        if readOnly {
                            // Its name: the Prompt Editor is away.
                            Text(verbatim: t.name)
                                .lineLimit(1)
                                .truncationMode(.middle)
                        } else {
                            Button {
                                model.openTextAsset(t)
                            } label: {
                                Text(verbatim: t.name)
                                    .lineLimit(1)
                                    .truncationMode(.middle)
                            }
                            .buttonStyle(.link)
                            .help("Open it in the Prompt Editor")
                        }
                    }
                }
            }
        }
    }

    @ViewBuilder
    private func recipe(_ r: RecipeDTO, timing: TimingDTO?,
                        score: String? = nil) -> some View {
        let song = r.op == "generate-audio"
        VStack(alignment: .leading, spacing: 6) {
            foldHeader("How it was made", folded: $methodFolded)
            if !methodFolded {
                Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8,
                     verticalSpacing: 4) {
                    row("Operation") {
                        switch r.op {
                        case "edit-image": Text("Edit")
                        case "generate-video": Text("Video")
                        case "generate-audio": Text("Song")
                        case "generate-speech": Text("Speech")
                        case "modify": Text("Modified copy")
                        case "capture": Text("Capture")
                        case "instance": Text("Placed from an asset")
                        case "project": Text("Project")
                        case "summarize-video": Text("Video summary")
                        case "transcribe-audio": Text("Transcript")
                        case "track-beats": Text("Beats")
                        default: Text("Generation")
                        }
                    }
                    // What it was made from, by name: an original, what was
                    // captured or placed, the clip or sound told in words.
                    if ["modify", "capture", "instance", "summarize-video",
                        "transcribe-audio", "track-beats"].contains(r.op),
                       let from = r.inputs?.first(where: {
                           $0.role == "base" || $0.role == "own" ||
                               $0.role == "source" })?.asset,
                       let a = model.asset(id: from) {
                        row("From") {
                            Text(verbatim: a.name)
                                .lineLimit(1)
                                .truncationMode(.middle)
                        }
                    }
                    if !r.model.isEmpty {
                        row("Model") {
                            Text(verbatim: model.catalog
                                    .first { $0.id == r.model }?.name
                                 ?? r.model)
                        }
                    }
                    // A clip's run-time adapter (the Turbo LoRA), its
                    // length and the picture it opened on.
                    if let lora = r.params?.lora {
                        row("Adapter") {
                            Text(verbatim: model.catalog
                                    .first { $0.id == lora }?.name
                                 ?? lora)
                        }
                    }
                    // LoRAs of one's own, by their files' names, slot by slot.
                    if let files = r.params?.loraFiles, !files.isEmpty {
                        row("LoRAs") {
                            Text(verbatim: files.map {
                                URL(fileURLWithPath: $0).deletingPathExtension()
                                    .lastPathComponent
                            }.joined(separator: ", "))
                            .lineLimit(3)
                            .truncationMode(.middle)
                        }
                    }
                    if let frames = r.params?.frames {
                        row("Frames") { Text(verbatim: "\(frames)") }
                    }
                    if let first = r.inputs?
                        .first(where: { $0.role == "first" })?
                        .asset {
                        row("First frame") {
                            Text(verbatim: model.asset(id: first)?.name
                                 ?? first)
                        }
                    }
                    // A song's plan, and the most it was let run.
                    if song, let p = r.params?.cot.flatMap(SongPlan.init) {
                        row("Score") { Text(verbatim: p.label) }
                    }
                    if song, let m = r.params?.maxSeconds, m > 0 {
                        row("Length") {
                            let t = AppModel.songTime(m)
                            Text("Up to \(t)")
                        }
                    }
                    if let steps = r.params?.steps {
                        row("Steps") { Text(verbatim: "\(steps)") }
                    }
                    if let seed = r.params?.seed {
                        row("Seed") {
                            Text(verbatim: seed).textSelection(.enabled)
                        }
                    }
                    let refs = r.inputs?
                        .filter { $0.role == "reference" }.count ?? 0
                    if refs > 0 {
                        row("References") { Text(verbatim: "\(refs)") }
                    }
                }
            }
        }
        // Its prompt, as captured -- its media named by position in the
        // row (DESIGN §10c) -- to use again; or, made before prompts were
        // kept, the words the model read.
        if let pid = r.inputs?.first(where: { $0.role == "prompt" })?.asset,
           let pa = model.asset(id: pid),
           let text = pa.text {
            VStack(alignment: .leading, spacing: 4) {
                HStack {
                    foldHeader("Prompt", folded: $promptFolded)
                    Spacer()
                    if !readOnly {
                        Button("Use in Prompt") { model.usePrompt(pa) }
                            .buttonStyle(.link)
                            .help("Put this prompt in the box: its references bind to the row's media by position")
                    }
                }
                if !promptFolded {
                    Text(verbatim: text)
                        .textSelection(.enabled)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            // An enhanced prompt: the words before the suggestion was
            // applied (its upstream), to change and enhance again.
            if !promptFolded, let up = model.promptUpstream(of: pa),
               let words = up.text {
                VStack(alignment: .leading, spacing: 4) {
                    HStack {
                        Text("Before Enhancing").foregroundStyle(.secondary)
                        Spacer()
                        if !readOnly {
                            Button("Use in Prompt") { model.usePrompt(up) }
                                .buttonStyle(.link)
                                .help("Put the words the assistant enhanced in the box, to change them and enhance again")
                        }
                    }
                    Text(verbatim: words)
                        .textSelection(.enabled)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
        } else if let prompt = r.params?.prompt, !prompt.isEmpty {
            VStack(alignment: .leading, spacing: 4) {
                foldHeader("Prompt", folded: $promptFolded)
                if !promptFolded {
                    Text(verbatim: prompt)
                        .textSelection(.enabled)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
        }
        // The score the song followed (ABC): kept with it, to read, copy,
        // or edit and sing again.
        if let score, !score.isEmpty {
            VStack(alignment: .leading, spacing: 4) {
                HStack {
                    Text("Score").foregroundStyle(.secondary)
                    Spacer()
                    Button("Copy") {
                        NSPasteboard.general.clearContents()
                        NSPasteboard.general.setString(score, forType: .string)
                    }
                    .buttonStyle(.link)
                    .help("Copy the score (ABC notation)")
                }
                ScrollView {
                    Text(verbatim: score)
                        .font(.system(size: 10, design: .monospaced))
                        .textSelection(.enabled)
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
                .frame(maxHeight: 160)
            }
        }
    }

    /// A flat asset's rows: a sound's length and format; a picture's or
    /// a clip's size (a clip's rate), a clip's length, colour, depth and
    /// format -- read, its size not changed here (a composition showing
    /// it is).
    @ViewBuilder
    private func mediaRows(_ a: AssetDTO) -> some View {
        if let info = a.info, a.kind == "audio" {
            if let s = info.seconds {
                row("Duration") {
                    Text(verbatim: String(format: "%.2f", s) + " s")
                }
            }
            row("Format") { Text(verbatim: info.codecName.isEmpty
                                 ? a.url?.pathExtension.uppercased()
                                     ?? "" : info.codecName) }
        } else if let info = a.info {
            let f = info.frame
            let clip = a.kind == "video"
            row("Dimensions") {
                Text(verbatim: "\(f.w) × \(f.h)"
                     + (clip ? info.frameRate.map {
                         " @ " + OutputFields.rateLabel(
                             [Int64($0.num), Int64($0.den)])
                             + " fps" } ?? "" : ""))
                    .monospacedDigit()
            }
            if clip, let n = info.frames, n > 0 {
                row("Length") {
                    let fps = info.frameRate?.fps ?? 24
                    let secs = (Double(n) / max(1, fps))
                        .formatted(.number.precision(.fractionLength(2)))
                    Text("\(String(n)) frames · \(secs) s")
                        .monospacedDigit()
                }
            }
            row("Color") { Text(verbatim: f.color.label) }
            row("Depth") { Text("\(f.bits)-bit") }
            row("Format") { Text(verbatim: info.codecName) }
        }
    }

    /// When it was made and how long that took, phase by phase: at the
    /// top of what is shown of it.
    @ViewBuilder
    private func madeWhen<Extra: View>(
        _ r: RecipeDTO, timing: TimingDTO?,
        @ViewBuilder extra: () -> Extra = { EmptyView() }
    ) -> some View {
        let date = r.createdDate
        let secs = timing?.seconds
        if date != nil || secs != nil || Extra.self != EmptyView.self {
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8,
                 verticalSpacing: 4) {
                if let date {
                    row("Created") {
                        Text(date, format: .dateTime.day().month().year()
                            .hour().minute())
                    }
                }
                // From Start (out of the queue) to the result, and each
                // phase of it.
                if let secs {
                    row("Generation time") {
                        VStack(alignment: .leading, spacing: 2) {
                            Text(verbatim: Self.duration(secs))
                                .monospacedDigit()
                            let sound = r.op == "generate-audio"
                                || r.op == "generate-speech"
                            let phases = Self.phases(
                                timing?.phases ?? [:],
                                kind: sound ? .audio : .image)
                            if !phases.isEmpty {
                                Text(verbatim: phases)
                                    .font(.system(size: 10))
                                    .foregroundStyle(.secondary)
                                    .fixedSize(horizontal: false,
                                               vertical: true)
                            }
                        }
                    }
                }
                extra()
            }
        }
    }

    /// A section's title that folds it (kept between launches).
    private func foldHeader(_ title: LocalizedStringKey,
                            folded: Binding<Bool>) -> some View {
        Button {
            withAnimation(AppModel.motion) { folded.wrappedValue.toggle() }
        } label: {
            HStack(spacing: 4) {
                Image(systemName: "chevron.right")
                    .font(.system(size: 8, weight: .bold))
                    .foregroundStyle(.secondary)
                    .rotationEffect(.degrees(folded.wrappedValue ? 0 : 90))
                Text(title).font(.system(size: 11, weight: .semibold))
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(folded.wrappedValue ? "Show" : "Hide")
    }

    /// "15.1 sec", "1 min, 22 sec".
    static func duration(_ s: Double, narrow: Bool = false) -> String {
        let width: Duration.UnitsFormatStyle.UnitWidth =
            narrow ? .narrow : .abbreviated
        if s < 60 {
            return Duration.milliseconds(Int64((s * 1000).rounded()))
                .formatted(.units(allowed: [.seconds], width: width,
                                  fractionalPart: .show(length: 1)))
        }
        return Duration.seconds(s.rounded())
            .formatted(.units(allowed: [.hours, .minutes, .seconds],
                              width: width))
    }

    /// "Preparing 12.0s · Generating 51.2s · Decoding 9.1s": the phases
    /// in the order they run, a blink of one left out.
    static func phases(_ p: [String: Double],
                       kind: Modality = .image) -> String {
        JobPhase.order.compactMap { k in
            guard let s = p[k], s >= 0.05 else { return nil }
            return JobPhase.name(k, kind: kind) + " "
                + duration(s, narrow: true)
        }.joined(separator: " · ")
    }

    /// A titled group of label / value rows, labels right-aligned in one
    /// column as in Preview's inspector.
    private func section<Rows: View>(
        _ title: LocalizedStringKey, @ViewBuilder rows: () -> Rows
    ) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(title).font(.system(size: 11, weight: .semibold))
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8,
                 verticalSpacing: 4) {
                rows()
            }
        }
    }

    private func row<Value: View>(
        _ label: LocalizedStringKey, @ViewBuilder value: () -> Value
    ) -> some View {
        row(Text(label), value: value)
    }

    /// A label already in the UI's language (String(localized:)).
    private func row<Value: View>(
        verbatim label: String, @ViewBuilder value: () -> Value
    ) -> some View {
        row(Text(verbatim: label), value: value)
    }

    private func row<Value: View>(
        _ label: Text, @ViewBuilder value: () -> Value
    ) -> some View {
        GridRow {
            label
                .foregroundStyle(.secondary)
                .gridColumnAlignment(.trailing)
                .frame(minWidth: 72, alignment: .trailing)
            value()
        }
    }
}

/// One EXIF row of the inspector: the fields the core read (media/exif.h)
/// under labels a person reads, values formatted as a camera app shows
/// them -- 1/125 s, f/8, 35 mm. Only what the file has; in a fixed order,
/// the camera's story first, then who made the file.
struct ExifRow: Identifiable {
    let id: String
    let label: String
    let value: String

    static func rows(_ e: [String: ExifValue]) -> [ExifRow] {
        var out: [ExifRow] = []
        func add(_ id: String, _ label: String, _ value: String?) {
            if let value, !value.isEmpty {
                out.append(ExifRow(id: id, label: label, value: value))
            }
        }
        func text(_ k: String) -> String? { e[k]?.text }
        func num(_ k: String) -> Double? { e[k]?.number }

        add("camera", String(localized: "Camera"),
            joined(text("Make"), text("Model")))
        add("lens", String(localized: "Lens"),
            joined(text("LensMake"), text("LensModel")))
        add("taken", String(localized: "Taken"),
            text("DateTimeOriginal").map(date))
        add("exposure", String(localized: "Exposure"),
            num("ExposureTime").map(exposure))
        add("aperture", String(localized: "Aperture"),
            num("FNumber").map { "f/" + decimal($0, 1) })
        add("iso", String(localized: "ISO"),
            num("ISOSpeedRatings").map { decimal($0, 0) })
        add("focal", String(localized: "Focal length"),
            num("FocalLength").map { f in
                let mm = decimal(f, 1) + " mm"
                guard let ff = num("FocalLenIn35mmFilm"),
                      abs(ff - f) >= 0.5 else { return mm }
                return String(localized: "\(mm) (\(decimal(ff, 0)) mm in 35 mm)")
            })
        if let b = num("ExposureBiasValue"), b != 0 {
            add("bias", String(localized: "Exposure bias"),
                (b > 0 ? "+" : "−") + decimal(abs(b), 1) + " EV")
        }
        add("program", String(localized: "Program"),
            num("ExposureProgram").flatMap { program(Int($0)) })
        add("metering", String(localized: "Metering"),
            num("MeteringMode").flatMap { metering(Int($0)) })
        add("flash", String(localized: "Flash"),
            num("Flash").map { Int($0) & 1 == 1
                ? String(localized: "Fired")
                : String(localized: "Did not fire") })
        add("wb", String(localized: "White balance"),
            num("WhiteBalance").map { $0 == 1
                ? String(localized: "Manual")
                : String(localized: "Auto") })
        if let lat = num("GPSLatitude"), let lon = num("GPSLongitude") {
            add("location", String(localized: "Location"),
                coordinate(lat, "N", "S") + ", " + coordinate(lon, "E", "W"))
        }
        add("altitude", String(localized: "Altitude"),
            num("GPSAltitude").map { decimal($0, 0) + " m" })
        add("description", String(localized: "Description"),
            text("ImageDescription"))
        add("artist", String(localized: "Artist"), text("Artist"))
        add("copyright", String(localized: "Copyright"), text("Copyright"))
        add("software", String(localized: "Software"), text("Software"))
        add("modified", String(localized: "Modified"),
            text("DateTime").map(date))
        return out
    }

    /// "Canon" + "Canon EOS R5" reads "Canon EOS R5", not twice the make.
    private static func joined(_ make: String?, _ model: String?) -> String? {
        guard let model else { return make }
        guard let make, !model.lowercased().hasPrefix(make.lowercased())
        else { return model }
        return make + " " + model
    }

    /// EXIF's "2024:05:01 18:30:00", as the user's dates read.
    private static func date(_ s: String) -> String {
        let f = DateFormatter()
        f.locale = Locale(identifier: "en_US_POSIX")
        f.dateFormat = "yyyy:MM:dd HH:mm:ss"
        guard let d = f.date(from: s) else { return s }
        return d.formatted(date: .abbreviated, time: .shortened)
    }

    private static func exposure(_ t: Double) -> String {
        guard t > 0 else { return "" }
        if t < 1 { return "1/" + decimal(1 / t, 0) + " s" }
        return decimal(t, 1) + " s"
    }

    /// A number as text, no digit grouping, at most `places` decimals.
    private static func decimal(_ v: Double, _ places: Int) -> String {
        v.formatted(.number.grouping(.never)
            .precision(.fractionLength(0...places)))
    }

    private static func coordinate(_ v: Double, _ pos: String,
                                   _ neg: String) -> String {
        decimal(abs(v), 4) + "° " + (v < 0 ? neg : pos)
    }

    private static func program(_ p: Int) -> String? {
        switch p {
        case 1: String(localized: "Manual")
        case 2: String(localized: "Program AE")
        case 3: String(localized: "Aperture priority")
        case 4: String(localized: "Shutter priority")
        case 5: String(localized: "Creative")
        case 6: String(localized: "Action")
        case 7: String(localized: "Portrait")
        case 8: String(localized: "Landscape")
        default: nil
        }
    }

    private static func metering(_ m: Int) -> String? {
        switch m {
        case 1: String(localized: "Average")
        case 2: String(localized: "Center-weighted")
        case 3: String(localized: "Spot")
        case 4: String(localized: "Multi-spot")
        case 5: String(localized: "Pattern")
        case 6: String(localized: "Partial")
        default: nil
        }
    }
}

/// The stacked sections' column: each header at its own height, the
/// open sections (a `PanelWeight` each) sharing what is left by weight.
private struct StackedPanels: Layout {
    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews,
                      cache: inout ()) -> CGSize {
        let w = proposal.width ?? 260
        let fixed = subviews.reduce(CGFloat(0)) { sum, v in
            v[PanelWeight.self] == nil
                ? sum + v.sizeThatFits(.init(width: w, height: nil)).height
                : sum
        }
        return CGSize(width: w, height: max(proposal.height ?? fixed, fixed))
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize,
                       subviews: Subviews, cache: inout ()) {
        let w = bounds.width
        var fixed: CGFloat = 0
        var total = 0.0
        var own: [CGFloat?] = []
        for v in subviews {
            if let weight = v[PanelWeight.self] {
                total += weight
                own.append(nil)
            } else {
                let h = v.sizeThatFits(.init(width: w, height: nil)).height
                fixed += h
                own.append(h)
            }
        }
        let rest = max(0, bounds.height - fixed)
        var y = bounds.minY
        for (i, v) in subviews.enumerated() {
            let h = own[i] ?? (total > 0
                ? rest * CGFloat((v[PanelWeight.self] ?? 0) / total) : 0)
            v.place(at: CGPoint(x: bounds.minX, y: y), anchor: .topLeading,
                    proposal: .init(width: w, height: h))
            y += h
        }
    }
}

/// An open stacked section's share of the height; none: a header, at its
/// own.
private struct PanelWeight: LayoutValueKey {
    static let defaultValue: Double? = nil
}

/// The divider between two open stacked sections, the top edge of the
/// lower one's header: dragged, the one above takes height from the one
/// below (or gives it), neither under `least`; double-clicked, every
/// section's share is even again.
/// Information's Adjustments: the Adjust panel's values not at rest.
private struct AdjustmentsInfo: View {
    let model: AppModel

    var body: some View {
        let a = model.adjustments
        let moved = ImageAdjustments.Key.allCases.filter { a[$0] != $0.rest }
        if !moved.isEmpty {
            VStack(alignment: .leading, spacing: 6) {
                Text("Adjustments").font(.system(size: 11, weight: .semibold))
                Grid(alignment: .leadingFirstTextBaseline,
                     horizontalSpacing: 8, verticalSpacing: 4) {
                    ForEach(moved) { k in
                        GridRow {
                            Text(verbatim: k.label)
                                .foregroundStyle(.secondary)
                                .gridColumnAlignment(.trailing)
                                .frame(minWidth: 72, alignment: .trailing)
                            Text(verbatim: k.display(a[k]))
                                .monospacedDigit()
                        }
                    }
                }
            }
            Text("Shown on the stage, and included when you share or save. The original is kept.")
                .font(.system(size: 10))
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
    }
}

private struct PanelDivider: View {
    let model: AppModel
    let above: InspectorTab
    let below: InspectorTab
    /// At the drag's start: the two heights, and their weights.
    @State private var start: (ha: CGFloat, hb: CGFloat, wa: Double,
                               wb: Double)?
    private let least: CGFloat = 60

    var body: some View {
        // Inside the header's top edge: what lies over the section above
        // takes its own clicks.
        DividerHandle(changed: drag, ended: { start = nil },
                      reset: { model.inspectorWeights = [:] })
            .frame(height: 6)
            .frame(maxWidth: .infinity)
            .help("Drag to share the height between the sections; double-click to share it evenly")
    }

    private func drag(_ dy: CGFloat) {
        if start == nil {
            guard let ha = model.inspectorHeights[above],
                  let hb = model.inspectorHeights[below],
                  ha + hb > 0 else { return }
            start = (ha, hb, model.inspectorWeight(above),
                     model.inspectorWeight(below))
        }
        guard let s = start else { return }
        let sum = s.ha + s.hb
        let ha = min(max(s.ha + dy, min(least, sum / 2)),
                     sum - min(least, sum / 2))
        let wa = (s.wa + s.wb) * Double(ha / sum)
        var weights = model.inspectorWeights
        weights[above] = wa
        weights[below] = s.wa + s.wb - wa
        model.inspectorWeights = weights
    }
}

/// A divider's grip: an AppKit view, so the drag is the mouse's own --
/// down, dragged, up -- with the resize cursor over it. `changed` gets how
/// far it has moved down since the press; a double-click resets.
private struct DividerHandle: NSViewRepresentable {
    var changed: (CGFloat) -> Void
    var ended: () -> Void
    var reset: () -> Void

    func makeNSView(context: Context) -> Grip {
        let v = Grip()
        v.handle = self
        return v
    }

    func updateNSView(_ v: Grip, context: Context) { v.handle = self }

    final class Grip: NSView {
        var handle: DividerHandle?
        private var pressed: CGFloat?

        override func resetCursorRects() {
            addCursorRect(bounds, cursor: .resizeUpDown)
        }

        override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

        override func mouseDown(with event: NSEvent) {
            if event.clickCount == 2 {
                pressed = nil
                handle?.reset()
                return
            }
            pressed = event.locationInWindow.y
        }

        override func mouseDragged(with event: NSEvent) {
            guard let y = pressed else { return }
            // Window coordinates grow upward; the drag counts down.
            handle?.changed(y - event.locationInWindow.y)
        }

        override func mouseUp(with event: NSEvent) {
            guard pressed != nil else { return }
            pressed = nil
            handle?.ended()
        }
    }
}

/// A stacked section's header: its fold, its icon, its name -- a click
/// folds it to this row, or opens it.
private struct PanelHeader: View {
    let tab: InspectorTab
    let open: Bool
    let toggle: () -> Void
    @State private var hovering = false

    var body: some View {
        Button(action: toggle) {
            HStack(spacing: 6) {
                Image(systemName: "chevron.right")
                    .font(.system(size: 9, weight: .semibold))
                    .rotationEffect(.degrees(open ? 90 : 0))
                    .foregroundStyle(.secondary)
                    .frame(width: 10)
                Image(systemName: tab.symbol)
                    .foregroundStyle(.secondary)
                Text(tab.label)
                    .font(.system(size: 11, weight: .semibold))
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 12)
            .frame(height: 26)
            .frame(maxWidth: .infinity)
            .background(Color.primary.opacity(hovering ? 0.07 : 0.04))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .onHover { hovering = $0 }
        .overlay(alignment: .bottom) { Divider() }
        .help(open ? "Fold this section to its header" : "Open this section")
        .accessibilityValue(Text(open ? "Open" : "Folded"))
    }
}

/// A list's filter field: a magnifier, the words, × to clear them.
/// Escape clears them too -- emptied, it is `escaped`'s (a popover shut).
struct FilterField: View {
    @Binding var text: String
    let prompt: LocalizedStringKey
    var focused: FocusState<Bool>.Binding
    var escaped: (() -> Void)?

    var body: some View {
        HStack(spacing: 4) {
            Image(systemName: "magnifyingglass")
                .font(.system(size: 11))
                .foregroundStyle(.secondary)
            TextField(prompt, text: $text)
                .textFieldStyle(.plain)
                .focused(focused)
                .onExitCommand {
                    if text.isEmpty { escaped?() } else { text = "" }
                }
            if !text.isEmpty {
                Button {
                    text = ""
                } label: {
                    Image(systemName: "xmark.circle.fill")
                        .foregroundStyle(.secondary)
                }
                .buttonStyle(.plain)
                .help("Clear the filter")
            }
        }
        .font(.system(size: 12))
        .padding(.horizontal, 7)
        .frame(height: 24)
        .background(RoundedRectangle(cornerRadius: 6, style: .continuous)
            .fill(Color.primary.opacity(0.06)))
        .contentShape(Rectangle())
        .onTapGesture { focused.wrappedValue = true }
    }
}

/// The project set up (DESIGN §6a): a STILL (a picture project), a
/// TIMELINE (clips) or SOUND alone, at a size -- the project's
/// composition from now on.
struct ProjectSetupForm: View {
    @Bindable var model: AppModel
    var done: (() -> Void)?
    @State private var kind = 0       // 0 still, 1 timeline, 2 sound
    @State private var width = 1024
    @State private var height = 1024
    /// What exporting the project writes: Rec. 709, 24 fps, stereo at
    /// 48 kHz unless chosen otherwise -- from the project's as it is (an
    /// intermediate format set before it is set up stays).
    @State private var output = OutputSettingsDTO()

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            Picker("Type", selection: $kind) {
                Text("Still").tag(0)
                Text("Timeline").tag(1)
                Text("Sound").tag(2)
            }
            .pickerStyle(.segmented)
            .labelsHidden()
            .onChange(of: kind) { _, k in
                // A clip's usual frame, a picture's.
                if k == 1, width == 1024, height == 1024 {
                    (width, height) = (832, 480)
                } else if k == 0, width == 832, height == 480 {
                    (width, height) = (1024, 1024)
                }
            }
            if kind != 2 {
                HStack(spacing: 4) {
                    TextField("Width", value: $width, format: .number.grouping(.never))
                        .frame(width: 64)
                    Text(verbatim: "×").foregroundStyle(.secondary)
                    TextField("Height", value: $height, format: .number.grouping(.never))
                        .frame(width: 64)
                    Text("pixels").foregroundStyle(.secondary)
                }
                .textFieldStyle(.roundedBorder)
                .monospacedDigit()
            } else {
                Text("No picture: sounds alone, mixed.")
                    .font(.system(size: 11))
                    .foregroundStyle(.secondary)
            }
            OutputFields(kind: ProjectKind(rawValue: kind) ?? .still,
                         output: $output)
                .onAppear { output = model.projectOutput }
            Button("Set Up Project") {
                model.setUpProject(ProjectKind(rawValue: kind) ?? .still,
                                   width: max(1, width),
                                   height: max(1, height), output: output)
                done?()
            }
            .keyboardShortcut(.defaultAction)
            .disabled(kind != 2 && (width < 1 || height < 1
                                    || width > 32768 || height > 32768))
        }
        .controlSize(.small)
    }
}

/// New Project…: a new project composition, set up in a popover; the one
/// there now stays among the assets.
struct NewProjectButton: View {
    @Bindable var model: AppModel
    @State private var open = false

    var body: some View {
        Button("New Project…") { open = true }
            .help("Set up a new project composition; this one stays an asset")
            .popover(isPresented: $open, arrowEdge: .bottom) {
                VStack(alignment: .leading, spacing: 8) {
                    Text("New Project")
                        .font(.headline)
                    ProjectSetupForm(model: model) { open = false }
                }
                .padding(14)
                .frame(width: 260)
            }
    }
}

extension View {
    /// A click acted on AT ONCE, and a second within the double-click
    /// interval told apart by its time -- in place of a count-2 tap gesture
    /// beside a single one, which holds every single click back for the
    /// double-click interval (~350 ms) to tell the two apart. The first
    /// click of a double-click has done `single` already.
    func onClick(_ single: @escaping () -> Void,
                 double: @escaping () -> Void) -> some View {
        modifier(ClickOrDouble(single: single, double: double))
    }
}

private struct ClickOrDouble: ViewModifier {
    let single: () -> Void
    let double: () -> Void
    @State private var last: CFTimeInterval = 0
    @State private var doubled: CFTimeInterval = 0

    func body(content: Content) -> some View {
        content
            .onTapGesture {
                let now = CACurrentMediaTime()
                if now - last <= NSEvent.doubleClickInterval {
                    twice(now)
                } else {
                    last = now
                    single()
                }
            }
            // In a scroll view a tap is AppKit's click: the second click
            // of a double (its click count 2) is no single tap, and only
            // a count-2 gesture sees it. Beside the single one, not
            // before it, so the single is not held back.
            .simultaneousGesture(TapGesture(count: 2).onEnded {
                twice(CACurrentMediaTime())
            })
    }

    /// The double-click's part, once however it was seen (both gestures
    /// may see its second click); a third click in the interval is none.
    private func twice(_ now: CFTimeInterval) {
        last = now
        guard now - doubled > NSEvent.doubleClickInterval else { return }
        doubled = now
        double()
    }
}

/// The SELECTED markup objects (Information): where they lie and how
/// large, in the canvas's pixels -- typed, they move or are scaled, from
/// their frame's top left. The Crop panel places the whole layer; these
/// change the objects selected on it.
private struct SelectionFrameSection: View {
    @Bindable var model: AppModel
    let frame: CGRect
    /// Every row's label, these grids' and the line style's alike: their
    /// boxes start in one column.
    static let labelWidth: CGFloat = 64

    var body: some View {
        let n = model.markup.selection.count
        VStack(alignment: .leading, spacing: 6) {
            Text(n == 1 ? "Selected Object" : "Selected Objects")
                .font(.system(size: 11, weight: .semibold))
            // X, W and the rotation in one column, Y and H in the next,
            // each box a wheel after it; the aspect lock after H.
            Grid(alignment: .leading, horizontalSpacing: 6,
                 verticalSpacing: 6) {
                GridRow {
                    rowLabel("Position")
                    axisBox("X", frame.minX, jog: .x,
                            help: "Drag the dot left or right to move them across (⌥ finer, ⇧ faster)") { v in
                        set(frame.offsetBy(dx: v - frame.minX, dy: 0))
                    }
                    axisBox("Y", frame.minY, jog: .y,
                            help: "Drag the dot left or right to move them up or down (⌥ finer, ⇧ faster)") { v in
                        set(frame.offsetBy(dx: 0, dy: v - frame.minY))
                    }
                }
                GridRow {
                    rowLabel("Size")
                    // Signed: a negative one flipped that way.
                    let flipped = model.selectionFlipped
                    axisBox("W", frame.width * (flipped.x ? -1 : 1),
                            jog: .width,
                            help: "Drag the dot left or right to make them narrower or wider (⌥ finer, ⇧ faster)") { v in
                        model.setSelectionSizeKeepingAspect(width: v)
                    }
                    axisBox("H", frame.height * (flipped.y ? -1 : 1),
                            jog: .height,
                            help: "Drag the dot left or right to make them shorter or taller (⌥ finer, ⇧ faster)") { v in
                        model.setSelectionSizeKeepingAspect(height: v)
                    }
                    aspectLock
                }
                GridRow {
                    rowLabel("Rotation")
                    axisBox("", model.selectionRotation, jog: .rotation,
                            perPoint: 0.5, accessibility: "Rotation",
                            help: "Drag the dot left or right to turn them (⌥ finer, ⇧ faster)") { v in
                        model.setSelectionRotation(v)
                    }
                    Text(verbatim: "°")
                        .font(.system(size: 11))
                        .foregroundStyle(.secondary)
                }
            }
            Text("In pixels. A negative width or height flips; the rotation turns each object about its centre. The Crop panel places the whole layer; these change the selected objects.")
                .font(.system(size: 10))
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            strokeStyle
        }
    }

    /// Their LINE: solid, dashed or dotted (lines and outlines), and a
    /// line's arrowheads at either end or both -- shown "mixed" while the
    /// selected differ.
    @ViewBuilder
    private var strokeStyle: some View {
        let sel = model.markup.selection
        let dashed = sel.filter(\.dashable)
        let lines = sel.filter { $0.kind == .line }
        if !dashed.isEmpty {
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8,
                 verticalSpacing: 6) {
                GridRow {
                    Text("Line Style")
                        .foregroundStyle(.secondary)
                        .gridColumnAlignment(.trailing)
                        .frame(minWidth: Self.labelWidth, alignment: .trailing)
                    Picker("Line Style", selection: Binding(
                        get: { Self.common(dashed.map { $0.dash ?? "solid" }) },
                        set: { model.setSelectionDash($0 == "solid" ? nil : $0) }
                    )) {
                        Text("Solid").tag("solid")
                        Text("Dashed").tag("dashed")
                        Text("Dotted").tag("dotted")
                        if Self.common(dashed.map { $0.dash ?? "solid" })
                            == "" {
                            Text("Mixed").tag("")
                        }
                    }
                    .labelsHidden()
                    .controlSize(.small)
                    .frame(width: 130)
                }
                if !lines.isEmpty {
                    GridRow {
                        Text("Arrows")
                            .foregroundStyle(.secondary)
                            .gridColumnAlignment(.trailing)
                            .frame(minWidth: Self.labelWidth, alignment: .trailing)
                        Picker("Arrows", selection: Binding(
                            get: {
                                Self.common(lines.map { $0.arrows ?? "none" })
                            },
                            set: {
                                model.setSelectionArrows($0 == "none" ? nil : $0)
                            }
                        )) {
                            Text("None").tag("none")
                            Text("At the Start").tag("start")
                            Text("At the End").tag("end")
                            Text("At Both Ends").tag("both")
                            if Self.common(lines.map { $0.arrows ?? "none" })
                                == "" {
                                Text("Mixed").tag("")
                            }
                        }
                        .labelsHidden()
                        .controlSize(.small)
                        .frame(width: 130)
                    }
                }
            }
        }
    }

    /// The value they all have; "" while they differ.
    private static func common(_ values: [String]) -> String {
        Set(values).count == 1 ? values[0] : ""
    }

    private func set(_ f: CGRect) {
        model.setSelectionFrame(f)
    }

    private func rowLabel(_ title: LocalizedStringKey) -> some View {
        Text(title)
            .foregroundStyle(.secondary)
            .frame(minWidth: Self.labelWidth, alignment: .trailing)
            .gridColumnAlignment(.trailing)
    }

    /// An axis's letter, its box -- each the same width, so the columns
    /// line up -- and its JOG WHEEL, as the Crop panel's: dragged, the
    /// selection drawn live, kept once let go.
    private func axisBox(_ axis: String, _ value: Double?,
                         jog: AppModel.SelectionJog, perPoint: Double = 1,
                         accessibility: LocalizedStringKey? = nil,
                         help: LocalizedStringKey,
                         set: @escaping (Double) -> Void) -> some View {
        HStack(spacing: 3) {
            Text(verbatim: axis)
                .font(.system(size: 10))
                .foregroundStyle(.secondary)
                .frame(width: 10, alignment: .leading)
            PixelField(axis: "", value: value, width: 50,
                       accessibility: accessibility
                           ?? LocalizedStringKey(axis),
                       ident: "info-" + (axis.isEmpty ? "R" : axis),
                       set: set)
            JogWheel(perPoint: perPoint, help: help) {
                model.jogSelection(jog, by: $0)
            } ended: {
                model.endSelectionJog()
            }
        }
    }

    /// The aspect lock: W and H held to their ratio, a typed or jogged
    /// one scaling the other.
    private var aspectLock: some View {
        let locked = model.selectionAspectLocked
        return Button {
            model.selectionAspectLocked.toggle()
        } label: {
            Image(systemName: locked ? "lock.fill" : "lock.open")
                .frame(width: 18, height: 20)
                .contentShape(Rectangle())
                .contentTransition(.symbolEffect(.replace))
        }
        .buttonStyle(.borderless)
        .foregroundStyle(locked ? Color.primary : Color.secondary)
        .help(locked
              ? "Width and height keep their ratio: click to size them apart"
              : "Width and height are sized apart: click to keep their ratio")
        .accessibilityLabel(Text("Keep the width and height in ratio"))
    }
}

/// Where Information's boxes lie in the window (SwiftUI's global space),
/// by their identifier: the snapshot hooks click into them there.
@MainActor
enum InfoFieldFrames {
    static var frames: [String: CGRect] = [:]
}

/// A number of pixels typed: taken at Return or as the field is left;
/// the value as it is otherwise ("213", "213.5").
private struct PixelField: View {
    let axis: String
    /// nil: the selected differ -- shown empty, "Mixed" in grey.
    let value: Double?
    var width: CGFloat = 60
    var least: Double = -.infinity
    var accessibility: LocalizedStringKey?
    /// Its AppKit field's identifier (the snapshot hooks find it by it).
    var ident = ""
    let set: (Double) -> Void
    @State private var text = ""
    /// What the box was last given (the value, or what was typed and
    /// taken): while its words are still those, it follows the value --
    /// an undo, a jog, a drag on the stage -- and taking it changes
    /// nothing.
    @State private var shown = ""
    @FocusState private var focused: Bool

    var body: some View {
        HStack(spacing: 3) {
            if !axis.isEmpty {
                Text(verbatim: axis)
                    .font(.system(size: 10))
                    .foregroundStyle(.secondary)
            }
            TextField(value == nil ? "Mixed" : "", text: $text)
                .textFieldStyle(.roundedBorder)
                .controlSize(.small)
                .multilineTextAlignment(.trailing)
                .monospacedDigit()
                .frame(width: width)
                .focused($focused)
                .onSubmit(take)
                .onChange(of: focused) { _, now in if !now { take() } }
                .accessibilityLabel(accessibility.map { Text($0) }
                                    ?? Text(verbatim: axis))
                .accessibilityIdentifier(ident)
                .onGeometryChange(for: CGRect.self) {
                    $0.frame(in: .global)
                } action: { f in
                    if !ident.isEmpty { InfoFieldFrames.frames[ident] = f }
                }
        }
        .onAppear { show(Self.label(value)) }
        // Not typed into since it was given its words: the value's now,
        // focused or not. (Kept while focused, a value taken at Return
        // was shown as the one before it -- and leaving the box took that
        // one back.)
        .onChange(of: value) { _, v in
            if !focused || text == shown { show(Self.label(v)) }
        }
    }

    private func show(_ words: String) {
        text = words
        shown = words
    }

    /// Return, or the box left: what was typed taken -- nothing when it
    /// is as it was given (its words rounded: taken, they would move it).
    private func take() {
        guard text != shown else { return }
        let typed = text.trimmingCharacters(in: .whitespaces)
            .replacingOccurrences(of: ",", with: ".")
            .replacingOccurrences(of: "\u{2212}", with: "-")
        guard let v = Double(typed), v.isFinite else {
            show(Self.label(value))
            return
        }
        let to = max(least, v)
        // Shown as taken until the value comes back (onChange).
        show(Self.label(to))
        if value.map({ abs(to - $0) > 1e-3 }) ?? true {
            set(to)
        }
    }

    static func label(_ v: Double?) -> String {
        guard let v else { return "" }
        let t = (v * 10).rounded() / 10
        return t == t.rounded() ? String(Int(t)) : String(format: "%.1f", t)
    }
}
