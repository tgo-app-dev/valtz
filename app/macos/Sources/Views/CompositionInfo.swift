import SwiftUI

/// Information's NAME: what the stage shows, its kind in a badge before
/// it and a pencil right after it that makes it a field -- Return keeps the name, Escape or an empty one
/// leaves it as it was (the core keeps one line: AppModel.renameAsset).
struct InfoNameField: View {
    @Bindable var model: AppModel
    let asset: AssetDTO
    let readOnly: Bool
    @State private var editing = false
    @State private var text = ""
    @FocusState private var focused: Bool

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: 6) {
            if editing {
                TextField("Name", text: $text)
                    .capsuleTextField()
                    .font(.system(size: 12, weight: .semibold))
                    .focused($focused)
                    .onSubmit(commit)
                    .onExitCommand { editing = false }
                    .onChange(of: focused) { _, f in
                        if !f, editing { commit() }
                    }
            } else {
                InfoBadge(text: Self.kind(asset),
                          tint: TimelineRow.Kind.of(asset))
                Text(verbatim: asset.name)
                    .font(.system(size: 12, weight: .semibold))
                    .textSelection(.enabled)
                    .fixedSize(horizontal: false, vertical: true)
                if !readOnly {
                    InfoEditButton(help: "Rename") {
                        text = asset.name
                        editing = true
                        DispatchQueue.main.async { focused = true }
                    }
                }
                Spacer(minLength: 0)
            }
        }
        .onChange(of: asset.id) { _, _ in editing = false }
    }

    /// What it is, in a word: the badge before its name.
    static func kind(_ a: AssetDTO) -> LocalizedStringKey {
        if a.isMarkupAsset { return "Markup" }
        if a.isComposition {
            return a.kind == "audio" ? "Sound"
                : a.isTimeline ? "Timeline" : "Still"
        }
        return switch a.kind {
        case "video": "Clip"
        case "audio": "Sound"
        case "text": "Text"
        case "refmod": "RefMod"
        case "scene": "3-D"
        case "mesh": "Mesh"
        case "gaussians": "Gaussians"
        default: "Picture"
        }
    }

    private func commit() {
        editing = false
        let name = text.trimmingCharacters(in: .whitespacesAndNewlines)
        if !name.isEmpty, name != asset.name {
            model.renameAsset(asset.id, name)
        }
    }
}

/// A word in a rounded badge: an asset's or a layer's kind, filled in
/// its timeline block's colour (TimelineRow.Kind.color); the project's
/// or the selection's mark in the accent.
struct InfoBadge: View {
    let text: LocalizedStringKey
    var tint: TimelineRow.Kind? = nil
    var accent = false

    var body: some View {
        Text(text)
            .font(.system(size: 10, weight: .semibold))
            .foregroundStyle(foreground)
            .padding(.horizontal, 6)
            .padding(.vertical, 2)
            .background(RoundedRectangle(cornerRadius: 5).fill(fill))
            .fixedSize()
    }

    private var foreground: Color {
        if let tint, tint != .blank, tint != .folder {
            // As a block's name is written on it.
            return tint == .markup ? .black : .white
        }
        return accent ? .accentColor : .secondary
    }

    private var fill: Color {
        if let tint, tint != .blank, tint != .folder {
            return Color(nsColor: tint.color)
        }
        return (accent ? Color.accentColor : Color.primary)
            .opacity(accent ? 0.14 : 0.08)
    }
}

extension TimelineRow.Kind {
    /// What an asset would be as a timeline's block: its colour's kind
    /// (none for a text or a RefMod).
    static func of(_ a: AssetDTO) -> TimelineRow.Kind? {
        if a.isMarkupAsset { return .markup }
        if a.isComposition {
            return a.kind == "audio" ? .sound
                : a.isTimeline ? .composition : .still
        }
        return switch a.kind {
        case "video": .clip
        case "audio": .sound
        case "image": .picture
        default: nil
        }
    }

    /// Its kind in a word, a layer's badge.
    var word: LocalizedStringKey {
        switch self {
        case .clip: "Clip"
        case .sound: "Sound"
        case .picture: "Picture"
        case .markup: "Markup"
        case .composition: "Timeline"
        case .still: "Still"
        case .blank: "Empty"
        case .folder: "Folder"
        case .object: "3-D Object"
        }
    }
}

/// The pencil after a row of Information that opens what changes it.
struct InfoEditButton: View {
    let help: LocalizedStringKey
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            Image(systemName: "pencil")
                .font(.system(size: 11, weight: .medium))
                .foregroundStyle(.secondary)
                .frame(width: 18, height: 16)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(help)
        .accessibilityLabel(Text(help))
    }
}

/// A composition's information (DESIGN §10a Information): the project's
/// marked "Used as the Project", another's under nothing, it being what
/// is on the stage (its kind is the name's badge). Read, not typed: its frame and
/// rate ("832 × 480 @ 24 fps"), its length (what it holds: no field), the
/// project's colour space, sound ("Stereo @ 48 kHz") and intermediate
/// format. A pencil opens what changes a row: Canvas Size with the frame
/// rate, the sound's channels and rate, the intermediate format. What
/// exporting writes is the export's own, set in its panel.
struct CompositionInfoSection: View {
    @Bindable var model: AppModel
    let asset: AssetDTO
    let readOnly: Bool

    private var output: OutputSettingsDTO { model.projectOutput }
    private var sound: Bool { asset.kind == "audio" }
    private var still: Bool { !asset.isTimeline }

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            if asset.isProject {
                InfoBadge(text: "Used as the Project", accent: true)
            }
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8,
                 verticalSpacing: 4) {
                if !sound {
                    row("Frame") {
                        HStack(spacing: 4) {
                            Text(verbatim: frameLine).monospacedDigit()
                            if !readOnly { frameEdit }
                        }
                    }
                }
                if let n = asset.length, let r = asset.compositionRate {
                    row("Length") {
                        Text(verbatim: String(format: "%.2f",
                                              Double(n) / r.fps) + " s")
                            .monospacedDigit()
                            .help("What the timeline holds: its length follows its content")
                    }
                }
                if !sound {
                    row("Color space") {
                        HStack(spacing: 4) {
                            Text(OutputFields.colorLabel(output.color))
                            if !readOnly { colorEdit }
                        }
                    }
                }
                if !still {
                    row("Sound") {
                        HStack(spacing: 4) {
                            Text(verbatim: audioLine)
                            if !readOnly { audioEdit }
                        }
                    }
                }
                row("Intermediate") {
                    HStack(spacing: 4) {
                        Text(verbatim: OutputFields.intermediateLabel(
                            output.intermediate))
                        if !readOnly { intermediateEdit }
                    }
                }
                if !(asset.transitions ?? []).isEmpty {
                    row("Transitions") {
                        Text(verbatim: String((asset.transitions ?? []).count))
                    }
                }
            }
        }
    }

    /// "832 × 480 @ 24 fps": the canvas, a timeline's rate after it.
    private var frameLine: String {
        let s = model.canvasSize(of: asset)
        var line = "\(s.width) × \(s.height)"
        if asset.isTimeline, let r = asset.compositionRate {
            line += " @ " + OutputFields.rateLabel([Int64(r.num),
                                                   Int64(r.den)]) + " fps"
        }
        return line
    }

    /// "Stereo @ 48 kHz".
    private var audioLine: String {
        let ch = output.channels == 1 ? String(localized: "Mono")
            : output.channels == 2 ? String(localized: "Stereo")
            : String(localized: "\(output.channels) channels")
        return ch + " @ " + OutputFields.sampleRateLabel(output.sampleRate)
    }

    private var frameEdit: some View {
        InfoEditButton(help: asset.isTimeline
                       ? "Change the canvas size and frame rate"
                       : "Change the canvas size") {
            model.showsCanvasSize = true
        }
        .popover(isPresented: $model.showsCanvasSize, arrowEdge: .leading) {
            CanvasSizePopover(
                size: model.canvasSize(of: asset),
                own: model.ownFrame(of: asset),
                rate: asset.isTimeline ? asset.compositionRate : nil,
                setRate: { fps in
                    model.setCompositionRate(asset, num: fps[0], den: fps[1])
                }
            ) { w, h, ax, ay in
                model.showsCanvasSize = false
                model.setCanvas(asset, width: w, height: h, anchorX: ax,
                                anchorY: ay)
            } reset: {
                model.showsCanvasSize = false
                model.resetCanvas(asset)
            }
        }
    }

    private var audioEdit: some View {
        InfoEditButton(help: "Change the channels and sample rate") {
            model.showsAudioFormat = true
        }
        .popover(isPresented: $model.showsAudioFormat, arrowEdge: .leading) {
            AudioFormatPopover(output: Binding(
                get: { model.projectOutput },
                set: { model.setProjectOutput($0) }))
        }
    }

    private var colorEdit: some View {
        InfoEditButton(help: "Change the color space") {
            model.showsColorSpace = true
        }
        .popover(isPresented: $model.showsColorSpace, arrowEdge: .leading) {
            ColorSpacePopover(
                kind: still ? .still : .timeline,
                output: Binding(get: { model.projectOutput },
                                set: { model.setProjectOutput($0) }))
        }
    }

    private var intermediateEdit: some View {
        InfoEditButton(help: "Change the intermediate format") {
            model.showsIntermediate = true
        }
        .popover(isPresented: $model.showsIntermediate, arrowEdge: .leading) {
            IntermediatePopover(output: Binding(
                get: { model.projectOutput },
                set: { model.setProjectOutput($0) }))
        }
    }

    private func row<Value: View>(
        _ label: LocalizedStringKey, @ViewBuilder value: () -> Value
    ) -> some View {
        GridRow {
            Text(label)
                .foregroundStyle(.secondary)
                .gridColumnAlignment(.trailing)
                .frame(minWidth: 72, alignment: .trailing)
            value()
        }
    }
}

/// The project's sound: its channels and sample rate, each a pop-up,
/// taken as chosen.
struct AudioFormatPopover: View {
    @Binding var output: OutputSettingsDTO

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("Sound").font(.headline)
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8,
                 verticalSpacing: 8) {
                GridRow {
                    Text("Channels").gridColumnAlignment(.trailing)
                    Picker("Channels", selection: $output.channels) {
                        Text("Mono").tag(1)
                        Text("Stereo").tag(2)
                    }
                    .labelsHidden()
                    .fixedSize()
                }
                GridRow {
                    Text("Sample rate")
                    Picker("Sample rate", selection: $output.sampleRate) {
                        ForEach(OutputFields.sampleRates, id: \.self) { r in
                            Text(verbatim: OutputFields.sampleRateLabel(r))
                                .tag(r)
                        }
                        if !OutputFields.sampleRates.contains(
                            output.sampleRate) {
                            Text(verbatim: OutputFields.sampleRateLabel(
                                output.sampleRate)).tag(output.sampleRate)
                        }
                    }
                    .labelsHidden()
                    .fixedSize()
                }
            }
            Text("How the project's sound is mixed. A sound at another rate is resampled to it.")
                .font(.system(size: 11))
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
        .padding(16)
        .frame(width: 260)
    }
}

/// The project's colour space: what it is drawn and exported in, a
/// pop-up of the kind's spaces -- a still's display ones, a timeline's
/// video ones -- and what the one chosen is.
struct ColorSpacePopover: View {
    let kind: ProjectKind
    @Binding var output: OutputSettingsDTO

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("Color Space").font(.headline)
            Picker("Color space", selection: $output.color) {
                ForEach(OutputFields.colors(for: kind), id: \.id) { c in
                    Text(c.label).tag(c.id)
                }
                // One set before, not offered for this kind.
                if !OutputFields.colors(for: kind).contains(where: {
                    $0.id == output.color }) {
                    Text(OutputFields.colorLabel(output.color))
                        .tag(output.color)
                }
            }
            .labelsHidden()
            .fixedSize()
            Text(Self.about(output.color))
                .font(.system(size: 11))
                .fixedSize(horizontal: false, vertical: true)
            Text("What the project is exported in. Each asset keeps its own; a picture or clip in another space is converted to it.")
                .font(.system(size: 11))
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
        .padding(16)
        .frame(width: 280)
    }

    static func about(_ id: String) -> LocalizedStringKey {
        switch id {
        case "rec709":
            "The HD video standard: sRGB's colours with video's curve. What most screens, players and sites expect."
        case "srgb":
            "The web's and most displays' space: a picture looks the same nearly everywhere."
        case "display-p3":
            "Apple's wide-gamut display space: richer reds and greens on Macs, iPhones and iPads; sRGB screens show it clipped."
        case "rec2020":
            "The UHD standard's wide gamut, standard dynamic range: deeper colours where a screen can show them."
        case "rec2100-pq":
            "HDR10's: Rec. 2020's colours with the PQ curve, highlights up to 10,000 nits. For HDR screens and grading."
        case "rec2100-hlg":
            "Broadcast HDR: Rec. 2020's colours with the HLG curve, which SDR screens still show reasonably."
        default:
            "A color space this version does not know."
        }
    }
}

/// The project's intermediate format: how the clips made in it are kept,
/// a pop-up and what the one chosen is.
struct IntermediatePopover: View {
    @Binding var output: OutputSettingsDTO

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("Intermediate Format").font(.headline)
            Picker("Intermediate", selection: $output.intermediate) {
                ForEach(OutputFields.intermediates, id: \.id) { f in
                    Text(verbatim: f.label).tag(f.id)
                }
                if !OutputFields.intermediates.contains(where: {
                    $0.id == output.intermediate }) {
                    Text(verbatim: output.intermediate)
                        .tag(output.intermediate)
                }
            }
            .labelsHidden()
            .fixedSize()
            Text(Self.about(output.intermediate))
                .font(.system(size: 11))
                .fixedSize(horizontal: false, vertical: true)
            Text("How the clips made in this project are kept: generated, upscaled, rendered. Clips made before keep their own.")
                .font(.system(size: 11))
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
        .padding(16)
        .frame(width: 280)
    }

    static func about(_ id: String) -> LocalizedStringKey {
        switch id {
        case "prores4444xq":
            "The most kept: 12-bit colour at the highest data rate, for grading and effects. The largest files."
        case "prores4444":
            "12-bit colour, nearly as much as XQ in smaller files: for grading and compositing."
        case "prores422hq":
            "10-bit colour, visually lossless at a high data rate: the default, for editing."
        case "prores422":
            "10-bit colour at a lower data rate: smaller files, still good for editing."
        case "hevc":
            "10-bit HEVC: the least room, compressed as a delivery file is; its artefacts show through further edits."
        default:
            "A format this version does not know."
        }
    }
}

/// AN EMPTY PROJECT's Information (DESIGN §10a Information): no
/// composition stands for it yet. Its badge and why; then one CREATED --
/// a still, a timeline or sound alone, chosen in a glass capsule -- its
/// settings in a composition's rows (CompositionInfoSection), what can be
/// set alone (a timeline's length is what it holds: left out), each
/// row's pencil opening what sets it; Set Up Project makes it.
struct EmptyProjectSetup: View {
    @Bindable var model: AppModel
    @State private var kind = ProjectKind.timeline
    @State private var width = 832
    @State private var height = 480
    /// The project's output as it is (an intermediate format set before
    /// stays): what the rows set, the project's once it is set up.
    @State private var output = OutputSettingsDTO()
    @State private var loaded = false

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            InfoBadge(text: "Empty Project", accent: true)
            Text("No composition has been created to represent the project. Its first result makes one -- or create one now.")
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
            Text("Create one:")
                .font(.system(size: 11, weight: .semibold))
            GlassSegments(
                items: [
                    GlassSegment(value: ProjectKind.still, label: "Still",
                                 symbol: "photo"),
                    GlassSegment(value: ProjectKind.timeline,
                                 label: "Timeline", symbol: "film"),
                    GlassSegment(value: ProjectKind.sound, label: "Sound",
                                 symbol: "waveform"),
                ],
                selection: Binding(get: { kind }, set: { pick($0) }))
                .fixedSize()
                .frame(maxWidth: .infinity)
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8,
                 verticalSpacing: 4) {
                if kind != .sound {
                    row("Frame") {
                        Text(verbatim: frameLine).monospacedDigit()
                        frameEdit
                    }
                    row("Color space") {
                        Text(OutputFields.colorLabel(output.color))
                        colorEdit
                    }
                }
                if kind != .still {
                    row("Sound") {
                        Text(verbatim: audioLine)
                        audioEdit
                    }
                }
                row("Intermediate") {
                    Text(verbatim: OutputFields.intermediateLabel(
                        output.intermediate))
                    intermediateEdit
                }
            }
            HStack {
                Spacer()
                Button("Set Up Project") {
                    model.setUpProject(kind, width: max(1, width),
                                       height: max(1, height),
                                       output: output)
                }
                .buttonStyle(.glassProminent)
                .buttonBorderShape(.capsule)
                .controlSize(.regular)
                .disabled(kind != .sound && (width < 1 || height < 1
                                             || width > 32768
                                             || height > 32768))
                .help("Make the project this composition, set up as shown")
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 14)
        .frame(maxWidth: .infinity, alignment: .leading)
        .onAppear {
            guard !loaded else { return }
            loaded = true
            output = model.projectOutput
        }
    }

    /// A clip's usual frame, a picture's -- where it was the other's; a
    /// colour space a still does not offer back to one it does.
    private func pick(_ k: ProjectKind) {
        if k == .still, (width, height) == (832, 480) {
            (width, height) = (1024, 1024)
        } else if k == .timeline, (width, height) == (1024, 1024) {
            (width, height) = (832, 480)
        }
        if !OutputFields.colors(for: k).contains(where: {
            $0.id == output.color }) {
            output.color = "rec709"
        }
        kind = k
    }

    /// "832 × 480 @ 24 fps".
    private var frameLine: String {
        var line = "\(width) × \(height)"
        if kind == .timeline {
            line += " @ " + OutputFields.rateLabel(output.fps) + " fps"
        }
        return line
    }

    private var audioLine: String {
        let ch = output.channels == 1 ? String(localized: "Mono")
            : String(localized: "Stereo")
        return ch + " @ " + OutputFields.sampleRateLabel(output.sampleRate)
    }

    private var frameEdit: some View {
        InfoEditButton(help: kind == .timeline
                       ? "Set the frame size and frame rate"
                       : "Set the frame size") {
            model.showsCanvasSize = true
        }
        .popover(isPresented: $model.showsCanvasSize, arrowEdge: .leading) {
            FrameSetupPopover(width: $width, height: $height,
                              fps: kind == .timeline ? $output.fps : nil)
        }
    }

    private var colorEdit: some View {
        InfoEditButton(help: "Set the color space") {
            model.showsColorSpace = true
        }
        .popover(isPresented: $model.showsColorSpace, arrowEdge: .leading) {
            ColorSpacePopover(kind: kind, output: $output)
        }
    }

    private var audioEdit: some View {
        InfoEditButton(help: "Set the channels and sample rate") {
            model.showsAudioFormat = true
        }
        .popover(isPresented: $model.showsAudioFormat, arrowEdge: .leading) {
            AudioFormatPopover(output: $output)
        }
    }

    private var intermediateEdit: some View {
        InfoEditButton(help: "Set the intermediate format") {
            model.showsIntermediate = true
        }
        .popover(isPresented: $model.showsIntermediate, arrowEdge: .leading) {
            IntermediatePopover(output: $output)
        }
    }

    private func row<Value: View>(
        _ label: LocalizedStringKey, @ViewBuilder value: () -> Value
    ) -> some View {
        GridRow {
            Text(label)
                .foregroundStyle(.secondary)
                .gridColumnAlignment(.trailing)
                .frame(minWidth: 72, alignment: .trailing)
            HStack(spacing: 4) { value() }
        }
    }
}

/// The frame of a project being set up: its width and height -- a
/// timeline's frame rate too. Nothing is there yet to anchor.
struct FrameSetupPopover: View {
    @Binding var width: Int
    @Binding var height: Int
    var fps: Binding<[Int64]>?

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("Frame").font(.headline)
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8,
                 verticalSpacing: 8) {
                GridRow {
                    Text("Width").gridColumnAlignment(.trailing)
                    dimension($width)
                }
                GridRow {
                    Text("Height")
                    dimension($height)
                }
                if let fps {
                    GridRow {
                        Text("Frame rate")
                        Picker("Frame rate", selection: fps) {
                            ForEach(OutputFields.rates, id: \.label) { r in
                                Text(verbatim: r.label + " fps").tag(r.fps)
                            }
                            if !OutputFields.rates.contains(where: {
                                $0.fps == fps.wrappedValue }) {
                                Text(verbatim: OutputFields.rateLabel(
                                    fps.wrappedValue) + " fps")
                                    .tag(fps.wrappedValue)
                            }
                        }
                        .labelsHidden()
                        .fixedSize()
                    }
                }
            }
            Text("The project's canvas, in pixels: what its pictures and clips are placed on, and what exporting it writes.")
                .font(.system(size: 11))
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
        .padding(16)
        .frame(width: 260)
    }

    private func dimension(_ v: Binding<Int>) -> some View {
        HStack(spacing: 4) {
            TextField("", value: v, format: .number.grouping(.never))
                .capsuleTextField()
                .frame(width: 72)
                .monospacedDigit()
            Text("pixels").foregroundStyle(.secondary)
        }
    }
}
