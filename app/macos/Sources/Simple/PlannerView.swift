import AVKit
import SwiftUI

// The Multi-shot Planner's PAGE (DESIGN §4aa), in the Prompt Editor's
// card, scrolled as one: (1) the plan's name, its resolution, its
// references -- the prompt row's -- (2) the timeline, a floating card as the Edit
// timeline's (PlannerTimeline), (3) what it has selected, the width of
// the page -- a segment's settings, a block's words, a guide's marks --
// then, a segment selected, (4) its prompts, raw and enhanced, and (5)
// its takes, the chosen one what the next continues from.

struct PlannerView: View {
    @Bindable var model: AppModel
    /// In the Atlas's sheet: no reference row of the prompt's.
    var inSheet = false

    private var planner: PlannerModel { model.planner }
    /// Still being written from its clip.
    private var writing: Bool { planner.doc?.writing == true }

    var body: some View {
        ScrollView(.vertical) {
            VStack(spacing: 0) {
                // Its name, at the left where the rows under it begin.
                title(String(localized: "The Plan"), top: inSheet ? 16 : 10)
                // Beside it its buttons; under it, the card too narrow.
                ViewThatFits(in: .horizontal) {
                    HStack(spacing: 10) {
                        PlanNameField(model: model)
                        PlanKeepButtons(model: model)
                    }
                    VStack(alignment: .leading, spacing: 10) {
                        PlanNameField(model: model)
                        PlanKeepButtons(model: model)
                    }
                }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.leading, PlanTimelineCard.margin)
                    .padding(.trailing, 24)
                    .padding(.top, 4)
                    .padding(.bottom, 16)
                FadingHairline()
                // The plan's shape, size and rate: the card's rows.
                title(String(localized: "Resolution"), top: 10)
                PlanResolutionRows(model: model)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.leading, PlanTimelineCard.margin)
                    .padding(.trailing, 24)
                    .padding(.top, 4)
                    .padding(.bottom, 16)
                FadingHairline()
                // What its subjects are drawn from: the plan's row.
                if !inSheet {
                    ReferencesSection(model: model,
                                      margin: PlanTimelineCard.margin)
                    FadingHairline()
                }
                // Its title, then the band: flat, the page's width, its
                // own margin inside it.
                title(String(localized: "Timeline"), top: 10)
                if planner.doc?.writing == true {
                    PlanWritingNote(model: model)
                        .padding(.leading, PlanTimelineCard.margin)
                        .padding(.bottom, 6)
                        .transition(.opacity)
                }
                // Greyed while it is written from its clip: laid again as
                // each reading lands, it takes no edit meanwhile.
                // (A wash over it: the timeline is an AppKit view, which
                // SwiftUI's saturation and opacity do not reach.)
                PlanTimelineCard(model: model)
                    .allowsHitTesting(!writing)
                    .overlay { if writing { PlanWritingWash() } }
                    .animation(AppModel.motion, value: writing)
                    .padding(.bottom, 20)
                PlanEditRegion(model: model)
                    .frame(maxWidth: .infinity)
                    .allowsHitTesting(!writing)
                    .overlay { if writing { PlanWritingWash() } }
                if case .segment(let id) = planner.selection,
                   let s = planner.doc?.segment(id) {
                    FadingHairline()
                    PlanPromptSection(model: model, segment: s)
                        .id("prompt-" + s.id)
                    FadingHairline()
                    PlanTakesRow(model: model, segment: s)
                }
            }
            .padding(.bottom, 20)
        }
        .scrollIndicators(.automatic)
        // Never wider than the card: content that asks for more would
        // push the card out at both ends -- under Gen's panels at the
        // right, over the edge's grip at the left, which then took no
        // drag (2026-12-16). Its rows wrap instead.
        .frame(minWidth: 0, maxWidth: .infinity, alignment: .leading)
        .onAppear {
            planner.app = model
            planner.ensurePlan()
        }
        // Not played out of sight.
        .onDisappear { planner.pause() }
        // The prompt row is the plan's.
        .onChange(of: model.rowAssetIds) { _, _ in planner.syncCard() }
    }

    /// A section's title, where the timeline's names begin.
    private func title(_ s: String, top: CGFloat) -> some View {
        EditorSectionTitle(title: s, margin: PlanTimelineCard.margin,
                           top: top)
    }
}

/// Over what may not be edited while the plan is written: the page's
/// ground, half through, taking every click.
struct PlanWritingWash: View {
    var body: some View {
        Rectangle()
            .fill(Color(nsColor: .textBackgroundColor).opacity(0.5))
            .contentShape(Rectangle())
            .onTapGesture {}
            .transition(.opacity)
            .help("The plan is still being written from its clip")
    }
}

/// A plan still being written from its clip: what it is reading yet, the
/// tracks filling in as each lands.
struct PlanWritingNote: View {
    @Bindable var model: AppModel

    var body: some View {
        HStack(spacing: 8) {
            ProgressView().controlSize(.small)
            Text(words).font(.callout).foregroundStyle(.secondary)
        }
    }

    private var words: String {
        let names: [String] = model.videoPlanWaiting.map {
            switch $0 {
            case "shots": String(localized: "its shots and camera")
            case "transcript": String(localized: "what is said and heard")
            case "summary": String(localized: "what each shot shows")
            case "people": String(localized: "who is in it")
            default: String(localized: "the music's tempo")
            }
        }
        guard !names.isEmpty else {
            return String(localized: "Writing the plan from its clip…")
        }
        return String(localized: "Writing the plan from its clip, still reading \(names.formatted(.list(type: .and)))…")
    }
}

/// The plan's reference row with nothing in it: where media go.
struct PlanEmptyRow: View {
    var body: some View {
        Text("Attach or drop a media here")
            .font(Font(PromptEditor.font))
            .foregroundStyle(.tertiary)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.leading, 22)
            .frame(height: ReferenceRow.height)
    }
}

/// The plan's timeline in the SHRUNK prompt box (DESIGN §4aa), where the
/// words are for every other model: to look at alone -- the whole plan
/// fitted to the box, no tool, nothing to click; the box's expand button
/// opens the editor. Taller than the box it scrolls.
struct PlanTimelinePreview: View {
    @Bindable var model: AppModel
    private var planner: PlannerModel { model.planner }

    var body: some View {
        ScrollView(.vertical) {
            PlannerTimeline(planner: planner, viewOnly: true)
                .frame(height: planner.timelineHeight)
        }
        .scrollBounceBehavior(.basedOnSize)
        .overlay {
            if planner.doc == nil {
                Text("No plan yet: expand the editor to lay one out")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .padding(.horizontal, 12)
                    .padding(.vertical, 6)
                    .background(Capsule()
                        .fill(Color(nsColor: .textBackgroundColor)))
                    .allowsHitTesting(false)
            }
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(Text("Timeline"))
        .onAppear {
            planner.app = model
            planner.showKept()
        }
        .onChange(of: model.projectId) { _, _ in planner.showKept() }
        // The prompt row is the plan's.
        .onChange(of: model.rowAssetIds) { _, _ in planner.syncCard() }
    }
}

/// The page's regions parted by a hairline across it, fading into the
/// page at both ends: the reference row from the timeline's title, the
/// segment's settings from its prompts, the raw prompt from the
/// enhanced, the prompts from the takes.
struct FadingHairline: View {
    /// The share of its width at each end over which it fades.
    var fade: CGFloat = 0.18
    @Environment(\.displayScale) private var scale

    var body: some View {
        // A device pixel: half a point fell between two pixels on a 1x
        // screen, and all but vanished.
        Rectangle()
            .fill(Color(nsColor: .separatorColor))
            .frame(height: 1 / max(1, scale))
            .frame(maxWidth: .infinity)
            .mask {
                LinearGradient(
                    stops: [.init(color: .clear, location: 0),
                            .init(color: .black, location: fade),
                            .init(color: .black, location: 1 - fade),
                            .init(color: .clear, location: 1)],
                    startPoint: .leading, endPoint: .trailing)
            }
            .accessibilityHidden(true)
    }
}

/// The timeline as a flat band across the page -- a hairline above and
/// below, fading out at its sides -- the Edit timeline's look within it:
/// its tools on the header row's corner; at its foot the playback
/// row, five buttons, where the playhead is and
/// the plan's length, size and rate at its right.
struct PlanTimelineCard: View {
    @Bindable var model: AppModel
    private var planner: PlannerModel { model.planner }
    /// The playback row's width and its buttons': the words' room.
    @State private var rowWidth: CGFloat = 0
    @State private var buttonsWidth: CGFloat = 0

    private var height: CGFloat { planner.timelineHeight + 12 }
    static let transportHeight: CGFloat = 44

    var body: some View {
        VStack(spacing: 0) {
            // The page's width: its content inside the margin, its
            // grounds and lines out to the edges, faded there.
            PlannerTimeline(planner: planner, inset: Self.margin)
                .frame(height: height)
                .overlay(alignment: .topLeading) {
                    tools
                        .frame(width: planner.nameWidth - 2,
                               height: PlannerTimelineView.rulerHeight)
                        .padding(.leading, Self.margin)
                }
            Self.hairline
            transport
                .padding(.horizontal, Self.margin)
                .frame(height: Self.transportHeight)
        }
        // Flat: a hairline above and below, its ground across the page,
        // fading into the page over the outer part of its margin.
        .background(Color.primary.opacity(0.035))
        .overlay(alignment: .top) { Self.hairline }
        .overlay(alignment: .bottom) { Self.hairline }
        .mask {
            // Pure page, then the fade in, the band, the fade out, page.
            HStack(spacing: 0) {
                Color.clear.frame(width: Self.pure)
                LinearGradient(colors: [.clear, .black],
                               startPoint: .leading, endPoint: .trailing)
                    .frame(width: Self.fade)
                Color.black
                LinearGradient(colors: [.black, .clear],
                               startPoint: .leading, endPoint: .trailing)
                    .frame(width: Self.fade)
                Color.clear.frame(width: Self.pure)
            }
        }
    }

    /// Its margin to the page's edges, the timeline inside it: `pure` of
    /// bare page at the edge, then `fade` where the band fades into it.
    static let pure: CGFloat = 64
    static let fade: CGFloat = 40
    static let margin: CGFloat = pure + fade

    private static var hairline: some View {
        Rectangle()
            .fill(Color(nsColor: .separatorColor))
            .frame(height: 0.5)
    }

    /// The playback row: |< ◁| ▶/‖ |▷ >| in the middle; at its right where
    /// the playhead
    /// is over the plan's length, then its size and rate.
    private var transport: some View {
        let r = planner.playRate
        let none = (planner.doc?.length ?? 0) == 0
        // The words right of the buttons, in the room they leave there --
        // the size dropped first, then the length: in a narrow card (Gen's
        // editor) they ran under the buttons.
        let room = max(0, rowWidth / 2 - buttonsWidth / 2 - 8 - 18)
        return ZStack {
            HStack(spacing: 6) {
                Spacer(minLength: 0)
                if let d = planner.doc {
                    ViewThatFits(in: .horizontal) {
                        HStack(spacing: 6) {
                            times(d)
                            Text(verbatim: "· \(d.width) × \(d.height) @ "
                                 + planner.rateLabel)
                                .foregroundStyle(.secondary)
                        }
                        times(d)
                        Text(verbatim: planner.timecode(planner.playhead))
                        Color.clear.frame(width: 0)
                    }
                    .frame(maxWidth: room, alignment: .trailing)
                }
            }
            .font(.callout.monospacedDigit())
            .lineLimit(1)
            .padding(.trailing, 18)
            // A plan written from a clip: the CLIP played in the made
            // takes' place, at the same times -- to compare the remake
            // with what it remakes.
            if planner.sourceURL != nil {
                HStack {
                    Toggle(isOn: Binding(
                        get: { planner.showSource },
                        set: { planner.setShowSource($0) })) {
                        Text("Source Clip")
                    }
                    .toggleStyle(.switch)
                    .help("Play the clip this plan was written from in the made takes' place, at the same times")
                    Spacer(minLength: 0)
                }
                .padding(.leading, 6)
                .frame(maxWidth: max(0, rowWidth / 2 - buttonsWidth / 2 - 8),
                       alignment: .leading)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            HStack(spacing: 4) {
                TransportButton(symbol: "backward.end.fill",
                                help: "Previous event: where a segment or an action begins or ends, the start (⌘←)",
                                on: false) {
                    planner.event(next: false)
                }
                TransportButton(symbol: "backward.frame.fill",
                                help: "Back one frame (←)", on: false) {
                    planner.step(-1)
                }
                TransportButton(symbol: r == 0 ? "play.fill" : "pause.fill",
                                help: r == 0
                                    ? "Play: each segment's chosen take in turn (Space)"
                                    : "Pause (Space)",
                                on: r != 0) {
                    planner.play(r == 0 ? 1 : 0)
                }
                TransportButton(symbol: "forward.frame.fill",
                                help: "On one frame (→)", on: false) {
                    planner.step(1)
                }
                TransportButton(symbol: "forward.end.fill",
                                help: "Next event: where a segment or an action begins or ends, the end (⌘→)",
                                on: false) {
                    planner.event(next: true)
                }
            }
            .disabled(none)
            .fixedSize()
            .onGeometryChange(for: CGFloat.self) { $0.size.width } action: {
                buttonsWidth = $0
            }
        }
        .controlSize(.small)
        .onGeometryChange(for: CGFloat.self) { $0.size.width } action: {
            rowWidth = $0
            planner.timelineWidth = $0
        }
    }

    /// "0:00.00 / 0:15.08": where the playhead is, of the plan's length.
    private func times(_ d: PlanDoc) -> some View {
        HStack(spacing: 0) {
            Text(verbatim: planner.timecode(planner.playhead))
            Text(verbatim: " / " + planner.timecode(d.length))
                .foregroundStyle(.secondary)
        }
    }

    /// The scissors, ripple, zoom -- small, as the Edit timeline's
    /// corner has them.
    private var tools: some View {
        HStack(spacing: 2) {
            toolToggle("scissors", on: planner.scissors,
                       help: "Scissors: click a block to cut it in two copies") {
                planner.scissors.toggle()
            }
            toolToggle("arrow.left.and.right.text.vertical",
                       on: planner.doc?.ripple ?? false,
                       help: "Ripple: an action's time changed moves the subjects after it too") {
                planner.edit(["op": "set", "fields": [
                    "ripple": !(planner.doc?.ripple ?? false)]])
            }
            Spacer(minLength: 4)
            toolButton("minus.magnifyingglass", help: "Zoom out") {
                planner.zoom = max(PlannerModel.leastZoom,
                                   planner.zoom / 1.5)
            }
            toolButton("plus.magnifyingglass", help: "Zoom in") {
                planner.zoom = min(40, planner.zoom * 1.5)
            }
            toolButton("arrow.left.and.right.square",
                       help: "Fit the plan in the view") {
                planner.fitTimeline(width: rowWidth)
            }
        }
        .padding(.horizontal, 6)
    }

    private func toolToggle(_ symbol: String, on: Bool,
                            help: LocalizedStringKey,
                            _ act: @escaping () -> Void) -> some View {
        Button(action: act) {
            Image(systemName: symbol)
                .font(.system(size: 11, weight: .medium))
                .frame(width: 22, height: 20)
                .background(RoundedRectangle(cornerRadius: 5)
                    .fill(on ? Color.accentColor.opacity(0.25) : .clear))
                .foregroundStyle(on ? Color.accentColor : .secondary)
        }
        .buttonStyle(.plain)
        .help(help)
    }

    private func toolButton(_ symbol: String, help: LocalizedStringKey,
                            _ act: @escaping () -> Void) -> some View {
        Button(action: act) {
            Image(systemName: symbol)
                .font(.system(size: 11, weight: .medium))
                .frame(width: 22, height: 20)
                .foregroundStyle(.secondary)
        }
        .buttonStyle(.plain)
        .help(help)
    }
}

// MARK: - (3) The edit region

struct PlanEditRegion: View {
    @Bindable var model: AppModel
    private var planner: PlannerModel { model.planner }

    var body: some View {
        // A segment's settings lay themselves out (one column, or two
        // with Tune open); the rest a column in the middle.
        if case .segment(let id) = planner.selection,
           let s = planner.doc?.segment(id) {
            PlanSegmentConfig(model: model, segment: s)
                .id(s.id)
                .padding(.horizontal, 24)
                .padding(.vertical, 18)
        } else if case .block(let id) = planner.selection,
                  let (b, track) = planner.doc?.block(id),
                  ["actions", "camera", "lighting", "subtitles"]
                    .contains(track)
                    || PlanSoundTrack(rawValue: track) != nil
                    || planner.doc?.subjects.contains(where: {
                        $0.id == track }) == true {
            // An action, a camera move, a lighting, a sound or a
            // subject's block:
            // its tools, then its words, the page's width.
            PlanBlockEditor(model: model, block: b, track: track)
                .padding(.horizontal, 24)
                .padding(.vertical, 14)
        } else {
            VStack(alignment: .leading, spacing: 10) {
                switch planner.selection {
                case .block:
                    // Every block has its editor above.
                    EmptyView()
                case .track(let id):
                    if let t = planner.doc?.subjects.first(where: {
                        $0.id == id }) {
                        trackEditor(t)
                    }
                case .shot(let i):
                    shotInfo(i)
                case .segment:
                    EmptyView()
                case .guide(let id):
                    if let g = planner.doc?.guides.first(where: {
                        $0.id == id }) {
                        PlanGuideEditor(model: model, guide: g)
                            .id(g.id)
                    }
                case .pin(let id):
                    if let n = planner.doc?.pins.first(where: {
                        $0.id == id }) {
                        PlanPinEditor(model: model, pin: n).id(n.id)
                    }
                case nil:
                    planSettings
                }
            }
            .frame(maxWidth: 560, alignment: .leading)
            .padding(.horizontal, 24)
            .padding(.vertical, 18)
            .frame(maxWidth: .infinity)
        }
    }

    private func heading(_ t: String, _ sub: String = "") -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(verbatim: t).font(.headline)
            if !sub.isEmpty {
                Text(verbatim: sub).font(.callout.monospacedDigit())
                    .foregroundStyle(.secondary)
            }
        }
    }

    @ViewBuilder
    private func trackEditor(_ t: PlanTrack) -> some View {
        heading(planner.subjectName(t))
        TextField("Name", text: Binding(
            get: { t.name },
            set: { planner.edit(["op": "set_track", "track": t.id,
                                 "name": $0]) }))
            .capsuleTextField()
        Picker("Kind", selection: Binding(
            get: { t.kind },
            set: { planner.edit(["op": "set_track", "track": t.id,
                                 "kind": $0]) })) {
            Text("Subject").tag("subject")
            Text("Environment").tag("environment")
        }
        .pickerStyle(.segmented)
        Text("Its blocks say what it is over their time; the scissors cut one into two copies to change it.")
            .font(.callout).foregroundStyle(.secondary)
    }

    @ViewBuilder
    private func shotInfo(_ i: Int) -> some View {
        if let shots = planner.doc?.shots, shots.indices.contains(i) {
            let s = shots[i]
            heading(String(localized: "Shot \(i + 1)"))
            Grid(alignment: .leading, horizontalSpacing: 12,
                 verticalSpacing: 6) {
                GridRow {
                    Text("Starts").foregroundStyle(.secondary).fixedSize()
                    Text(verbatim: planner.timecode(s.start))
                }
                GridRow {
                    Text("Ends").foregroundStyle(.secondary).fixedSize()
                    Text(verbatim: planner.timecode(s.end))
                }
                GridRow {
                    Text("Length").foregroundStyle(.secondary).fixedSize()
                    Text(verbatim: "\(planner.seconds(s.end - s.start)) · "
                         + "\(s.end - s.start) "
                         + String(localized: "frames"))
                }
            }
            .font(.callout.monospacedDigit())
            Text("Read from the actions: a shot starts at an action that starts one.")
                .font(.callout).foregroundStyle(.secondary)
        }
    }

    /// Nothing selected: what to do.
    @ViewBuilder
    private var planSettings: some View {
        Text("Click a block on the timeline to edit it. Hover past a block's end for its +; right-click for its menu.")
            .font(.callout).foregroundStyle(.secondary)
    }
}

/// The plan's name -- its asset's -- typed over: kept on Return or when
/// the keyboard leaves it, one command.
struct PlanNameField: View {
    @Bindable var model: AppModel
    @State private var value = ""
    @FocusState private var focused: Bool

    private var doc: PlanDoc? { model.planner.doc }

    var body: some View {
        TextField("Name", text: $value)
            .capsuleTextField()
            .frame(minWidth: 140, idealWidth: 140, maxWidth: 320)
            .focused($focused)
            .disabled(doc == nil)
            .onAppear { value = doc?.name ?? "" }
            .onChange(of: doc?.plan) { _, _ in value = doc?.name ?? "" }
            .onChange(of: doc?.name) { _, n in
                if !focused { value = n ?? "" }
            }
            .onSubmit(commit)
            .onChange(of: focused) { _, on in if !on { commit() } }
            .onDisappear(perform: commit)
            .help("The plan's name, as Assets lists it")
    }

    private func commit() {
        guard let d = doc else { return }
        let n = value.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !n.isEmpty, n != d.name else {
            value = d.name
            return
        }
        model.renameAsset(d.plan, n)
        model.planner.reload()
    }
}

/// Beside the plan's name: New Plan, and -- the plan still the scratch
/// tray's -- Save to Asset Library. Saved, it opens again from there.
private struct PlanKeepButtons: View {
    @Bindable var model: AppModel
    private var planner: PlannerModel { model.planner }

    var body: some View {
        HStack(spacing: 8) {
            if planner.canSaveToLibrary {
                Button { planner.saveToLibrary() } label: {
                    Label("Save to Asset Library",
                          systemImage: "tray.and.arrow.down")
                }
                .disabled(planner.isEmptyPlan)
                .help("Keep this plan and its references in the project. Its takes stay in the Scratch Tray until you accept them.")
            }
            Button { planner.startNew() } label: {
                Label("New Plan", systemImage: "plus")
            }
            .disabled(planner.isEmptyPlan)
            .help(planner.canSaveToLibrary
                  ? "Begin another plan. This one stays in the Scratch Tray."
                  : "Begin another plan. This one stays in the Asset Library.")
        }
        .buttonStyle(.bordered)
        .buttonBorderShape(.capsule)
        .fixedSize()
    }
}

// MARK: a segment

/// A segment's settings, the width of the page: one column in its middle
/// -- model, continuation, Favor, which prompt, seed, Tune, its three
/// steps, its states -- or, Tune open, that column at the left and
/// Custom's options beside it, scrolled.
struct PlanSegmentConfig: View {
    @Bindable var model: AppModel
    let segment: PlanSegment
    @State private var seedText = ""
    @State private var host: PlanSegmentTuning?
    /// Its name being typed over (the pencil's), nil while not.
    @State private var naming: String?
    @FocusState private var nameFocused: Bool
    /// The settings' column's height as laid out: Custom's side as tall
    /// (its least 420), so a long column -- Chunks' section open -- leaves
    /// no blank under the options to scroll past.
    @State private var columnHeight: CGFloat = 0

    private var planner: PlannerModel { model.planner }

    /// What the panel's values are read for: its model, Favor, Custom
    /// or not -- the panel made again when any changes.
    private var hostKey: String {
        let c = segment.config
        let z = planner.clipSize(of: segment)
        return "\(segment.id)|\(c.preview)|\(c.runsOn)|\(c.preference)|"
            + "\(c.custom)|\(z?.width ?? 0)x\(z?.height ?? 0)|"
            + "\(segment.regenerate)"
    }

    var body: some View {
        // The settings at the left, Custom's options always beside them
        // -- the preset's values until one is changed, which makes the
        // segment's Favor Tune -- scrolled within their room.
        HStack(alignment: .top, spacing: 20) {
            column
                .frame(width: Self.columnWidth, alignment: .leading)
                .onGeometryChange(for: CGFloat.self) { $0.size.height }
                    action: { columnHeight = $0 }
            Divider()
            ScrollView([.vertical, .horizontal]) {
                if let host {
                    TuningPanel(model: host, embedded: true)
                        .padding(.trailing, 12)
                        // Clear of the fades at either end.
                        .padding(.vertical, Self.fade)
                }
            }
            .scrollIndicators(.visible)
            .frame(minWidth: 0, maxWidth: .infinity)
            .frame(height: max(Self.tuneHeight, columnHeight))
            .clipped()
            // A line's height faded at its top and bottom: what scrolls
            // past them goes out softly.
            .mask {
                VStack(spacing: 0) {
                    LinearGradient(colors: [.clear, .black],
                                   startPoint: .top, endPoint: .bottom)
                        .frame(height: Self.fade)
                    Rectangle()
                    LinearGradient(colors: [.black, .clear],
                                   startPoint: .top, endPoint: .bottom)
                        .frame(height: Self.fade)
                }
            }
        }
        .onAppear {
            seedText = Self.seedText(segment.config.seed)
            host = PlanSegmentTuning(app: model, segment: segment)
        }
        .onChange(of: hostKey) { _, _ in
            host = PlanSegmentTuning(app: model, segment: segment)
        }
        // Custom's values changed elsewhere -- a memory slot recalled over
        // a segment already on Tune, undone, the agent's: the panel kept
        // showing the old ones, and wrote them back at the next change.
        .onChange(of: segment.config) { _, c in
            if c.custom, let host, !host.holds(c.tuning) {
                self.host = PlanSegmentTuning(app: model, segment: segment)
            }
            seedText = Self.seedText(c.seed)
        }
        .onChange(of: segment.isPreview) { _, _ in
            seedText = Self.seedText(segment.config.seed)
        }
    }

    /// The settings' column: as wide as its rows, the rest Custom's.
    static let columnWidth: CGFloat = 340
    /// Custom's side at its least: as tall as a plain column.
    static let tuneHeight: CGFloat = 420
    /// The Tune side's faded edges: a line's height.
    static let fade: CGFloat = 18

    private var column: some View {
        let s = segment
        let segs = planner.doc?.segments ?? []
        let index = segs.firstIndex { $0.id == s.id } ?? 0
        let c = s.config
        return VStack(alignment: .leading, spacing: 12) {
            PlanModeSwitch(preview: s.isPreview) { preview in
                planner.edit(["op": "set_segment", "segment": s.id,
                              "mode": preview ? "preview" : "full"])
            }
            // In the middle of the column, over the settings it chooses.
            .frame(maxWidth: .infinity)
            VStack(alignment: .leading, spacing: 2) {
                titleRow(s, index: index, count: segs.count)
                Text(verbatim: "\(planner.timecode(s.start)) – "
                     + "\(planner.timecode(s.end)) · "
                     + "\(s.end - s.start) " + String(localized: "frames")
                     + (s.guide > 0
                        ? " + \(s.guide) " + String(localized: "redone")
                        : ""))
                    .font(.callout.monospacedDigit())
                    .foregroundStyle(.secondary)
                if s.isPreview, s.previewWidth > 0 {
                    Text("Previewed at \(String(s.previewWidth)) × \(String(s.previewHeight)), one pass, with settings of its own")
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            Grid(alignment: .leading, horizontalSpacing: 12,
                 verticalSpacing: 10) {
                GridRow {
                    label("Memory")
                    GenerationMemoryButtons(
                        model: model, target: .video,
                        keep: { planner.keepMemory(of: s, in: $0) },
                        recall: { planner.recallMemory($0, into: s) })
                        .help("Your generation settings, kept across projects: click M, then a number, to keep this segment's model, Favor, Custom values and seed there; a number recalls them into the segment")
                }
                GridRow {
                    label("Model")
                    Picker("Model", selection: Binding(
                        get: { c.model },
                        set: { planner.edit(c.op(s.id, ["model": $0])) })) {
                        if c.preview {
                            Text("As the Segment (\(planner.modelName(s.runsOn)))")
                                .tag("")
                        } else {
                            Text("Auto (\(planner.modelName(s.runsOn)))")
                                .tag("")
                        }
                        Divider()
                        ForEach(planner.doc?.models ?? []) { m in
                            Text(verbatim: m.ready ? m.name
                                 : m.name + " · "
                                     + String(localized: "Not Downloaded"))
                                .tag(m.id)
                        }
                    }
                    .labelsHidden()
                    .fixedSize()
                }
                if index > 0 {
                    GridRow {
                        label("Continues")
                        Picker("Continues", selection: Binding(
                            get: { s.method },
                            set: { planner.edit([
                                "op": "set_segment", "segment": s.id,
                                "continue": ["method": $0,
                                             "seconds": s.seconds]]) })) {
                            ForEach(["", "reference", "latents", "through",
                                     "cleaned"], id: \.self) { m in
                                if m.isEmpty || planner.methods(of: s)
                                    .contains(m) {
                                    Text(PlannerModel.methodLabel(m)).tag(m)
                                }
                            }
                        }
                        .labelsHidden()
                        .fixedSize()
                    }
                }
                GridRow {
                    label("Favor")
                    PlanCapsules(
                        items: Preference.allCases.map {
                            ($0.rawValue, $0.label, true)
                        },
                        selection: c.custom ? Preference.custom.rawValue
                                            : c.preference) { p in
                        if p == Preference.custom.rawValue {
                            planner.edit(c.op(s.id, ["custom": true]))
                        } else {
                            planner.edit(c.op(s.id, ["preference": p,
                                                     "custom": false]))
                        }
                    }
                }
                // Past 768P with the refiner here (DESIGN §4q): drafted and
                // regenerated -- the default -- or one pass, as the card's
                // row; Tune's Two Passes say it for themselves.
                if let z = planner.clipSize(of: s), !s.isPreview,
                   let draft = model.regenerateDraft(
                       model: c.runsOn, width: z.width, height: z.height) {
                    if !c.custom {
                        GridRow {
                            label("High-res pass")
                            PlanCapsules(
                                items: [("two", String(localized: "Draft and Regenerate"), true),
                                        ("one", String(localized: "One Pass"), true)],
                                selection: s.regenerate ? "two" : "one") { v in
                                planner.edit(["op": "set_segment",
                                              "segment": s.id,
                                              "regenerate": v == "two"])
                            }
                            .help(s.regenerate
                                  ? String(localized: "Drafted at \(String(draft.width)) × \(String(draft.height)), then regenerated at \(String(z.width)) × \(String(z.height)). Tune's Two Passes choose the refiner and the draft's size")
                                  : String(localized: "Made at the size directly, as the model makes it"))
                        }
                    }
                }
                GridRow {
                    label("Latents")
                    let needed = planner.latentsNeeded(after: s)
                    Toggle("Keep for continuing", isOn: Binding(
                        get: { s.keepLatents || needed },
                        set: { planner.edit(["op": "set_segment",
                                             "segment": s.id,
                                             "keep_latents": $0]) }))
                        .toggleStyle(.checkbox)
                        .disabled(needed)
                        .help(needed
                              ? "The next segment continues from this one's latents: they are kept"
                              : "Keep the take's latents with it in the project (a few MB): the next segment can then continue from them -- through its end, or carried -- not only from its picture and sound read again")
                }
                GridRow {
                    label("Seed")
                    HStack {
                        TextField("Random", text: $seedText)
                            .capsuleTextField()
                            .frame(width: 120)
                            .onSubmit { commitSeed() }
                        Button {
                            seedText = String(Int.random(in: 0..<2_147_483_647))
                            commitSeed()
                        } label: { Image(systemName: "dice") }
                            .buttonStyle(.borderless)
                    }
                }
            }
            .fixedSize()
            .font(.system(size: 11))
            .controlSize(.small)
            .environment(\.planCapsulesSmall, true)
            // A PSEUDO MULTI-SEGMENT: one pass, chunked by its map.
            if !s.isPreview || s.attention != nil {
                Divider()
                PlanAttentionSection(
                    planner: planner, segment: s,
                    available: planner.mapsAttention(of: s),
                    why: planner.doc?.videoAttention == true
                        ? String(localized: "Only MiniMax H3 FL2VA and Ref2VA make a clip by an attention map")
                        : String(localized: "Needs a newer engine: update Valtz to make a clip in chunks in one pass"))
                    // At Tune's size, as the settings above it.
                    .font(.system(size: 11))
                    .controlSize(.small)
                    .environment(\.planCapsulesSmall, true)
            }
            // The prompt's and the take's rows apart from the settings.
            Divider()
            // Prompt: its state, then { ( EN | ZH ) Build Enhance } at the
            // right; Takes: its state, then { ( Raw | Enhanced Prompt )
            // Make } -- each named at its left, as the settings' rows are.
            Grid(alignment: .leading, horizontalSpacing: 12,
                 verticalSpacing: 6) {
                GridRow {
                    label("Prompt")
                    status(Self.promptStatus(s),
                           stale: s.promptState == "stale")
                }
                GridRow {
                    HStack(spacing: 6) {
                        Spacer(minLength: 0)
                        PromptOutputChoice(model: model, modelId: s.runsOn)
                        Button("Build") { planner.buildPrompt(s.id) }
                            .help("Build Prompt: this segment's prompt from what falls in it, at the times its model counts")
                        Button {
                            planner.enhancePrompt(s.id)
                        } label: {
                            Text(planner.enhancing[s.id] != nil
                                 ? "Enhancing…" : "Enhance")
                        }
                        .disabled(planner.enhancing[s.id] != nil)
                        .help("Enhance Prompt: the segment's prompt rewritten for its model")
                        // Beside the button: in it, greyed, it hardly
                        // shows.
                        if planner.enhancing[s.id] != nil {
                            WorkingCircle()
                        }
                    }
                    .frame(maxWidth: .infinity, alignment: .trailing)
                    .gridCellColumns(2)
                }
                GridRow {
                    label("Takes")
                    status(Self.takeStatus(s),
                           stale: s.generationState == "stale"
                               || s.takeMade == "failed"
                               || s.takeMade == "gone")
                }
                if !s.method.isEmpty {
                    GridRow {
                        label("Continuation")
                        status(Self.continuationStatus(s),
                               stale: s.continuationState == "stale")
                    }
                }
                // How far the take being made is.
                if let job = s.makingJob {
                    GridRow {
                        Color.clear.gridCellUnsizedAxes([.horizontal,
                                                         .vertical])
                        PlanTakeProgress(model: model, job: job)
                    }
                }
                // Across the whole column, at its right: on one line even
                // with "Make Previz" and Stop beside it.
                GridRow {
                    HStack(spacing: 6) {
                        Spacer(minLength: 0)
                        promptUsed(s)
                        makeButtons(s)
                    }
                    .gridCellColumns(2)
                }
                // Why Make was refused, until it is asked for again.
                if let why = planner.refused[s.id] {
                    GridRow {
                        Color.clear.gridCellUnsizedAxes([.horizontal,
                                                         .vertical])
                        Label {
                            Text(verbatim: why)
                                .fixedSize(horizontal: false, vertical: true)
                        } icon: {
                            Image(systemName: "exclamationmark.octagon.fill")
                                .foregroundStyle(.red)
                        }
                    }
                }
            }
            .buttonStyle(.bordered)
            .buttonBorderShape(.capsule)
            .font(.system(size: 11))
            .controlSize(.small)
            .environment(\.planCapsulesSmall, true)
        }
    }

    private func label(_ t: LocalizedStringKey) -> some View {
        Text(t).foregroundStyle(.secondary).fixedSize()
            .gridColumnAlignment(.trailing)
    }

    /// { its name, a pencil to rename it -- ‹ › to the one before and
    /// after }.
    @ViewBuilder
    private func titleRow(_ s: PlanSegment, index: Int, count: Int)
        -> some View {
        HStack(spacing: 6) {
            if let text = naming {
                TextField(String(localized: "Segment \(index + 1)"),
                          text: Binding(get: { text },
                                        set: { naming = $0 }))
                    .capsuleTextField()
                    .font(.headline)
                    .frame(maxWidth: 200)
                    .focused($nameFocused)
                    .onSubmit { commitName() }
                    .onExitCommand { naming = nil }
                    .onChange(of: nameFocused) { _, on in
                        if !on { commitName() }
                    }
            } else {
                Text(verbatim: s.title(index))
                    .font(.headline)
                    .lineLimit(1)
                    .truncationMode(.tail)
                Button {
                    naming = s.name
                    nameFocused = true
                } label: {
                    Image(systemName: "pencil")
                }
                .buttonStyle(.borderless)
                .help("Rename this segment")
            }
            Spacer(minLength: 8)
            SegmentStepper(
                canBack: index > 0, canOn: index + 1 < count,
                back: { step(-1, from: index) },
                on: { step(1, from: index) })
        }
    }

    private func commitName() {
        guard let text = naming else { return }
        naming = nil
        let name = text.trimmingCharacters(in: .whitespacesAndNewlines)
        if name != segment.name {
            planner.edit(["op": "set_segment", "segment": segment.id,
                          "name": name])
        }
    }

    private func step(_ by: Int, from index: Int) {
        guard let segs = planner.doc?.segments,
              segs.indices.contains(index + by) else { return }
        commitName()
        planner.selection = .segment(segs[index + by].id)
    }

    private static func seedText(_ seed: Int) -> String {
        seed >= 0 ? String(seed) : ""
    }

    private func commitSeed() {
        let v = Int(seedText.trimmingCharacters(in: .whitespaces)) ?? -1
        let c = segment.config
        if v != c.seed {
            planner.edit(c.op(segment.id, ["seed": v]))
        }
    }

    /// ( Raw Prompt | Enhanced Prompt ): which of its prompts a take is
    /// made from.
    private func promptUsed(_ s: PlanSegment) -> some View {
        PlanCapsules(
            items: [("raw", String(localized: "plan.rawPrompt"), true),
                    ("enhanced", String(localized: "plan.enhancedPrompt"),
                     !s.enhancedText.isEmpty)],
            selection: s.use) { u in
            planner.edit(["op": "set_prompt", "segment": s.id, "use": u])
        }
        .help("Which of its prompts the segment is made from")
    }

    /// Stop while its latest take is being made -- Make stays, another
    /// take queued behind it -- then ( Make | v ).
    @ViewBuilder
    private func makeButtons(_ s: PlanSegment) -> some View {
        if s.makingJob != nil {
            Button {
                planner.stop(s.id)
            } label: {
                Image(systemName: "stop.fill")
            }
            .help("Stop this segment's latest take being made")
        }
        PlanMakeButton(model: model, preview: s.isPreview) {
            planner.generate(s.id, runOn: $0)
        }
    }

    /// A state after its row's name: a dot (a warning while out of
    /// date), then its words.
    private func status(_ how: String, stale: Bool) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 5) {
            Image(systemName: stale ? "exclamationmark.triangle.fill"
                                    : "circle.fill")
                .foregroundStyle(stale ? Color.yellow : Color.secondary)
                .imageScale(.small)
            Text(verbatim: how)
                .fixedSize(horizontal: false, vertical: true)
        }
        // The column of states takes the width the button rows span, so
        // the names keep to the settings' edge.
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    private static func promptStatus(_ s: PlanSegment) -> String {
        s.promptState == "none" ? String(localized: "Not built")
            : s.promptState == "stale"
                ? String(localized: "Out of date: its blocks changed")
                : String(localized: "Built")
    }

    private static func takeStatus(_ s: PlanSegment) -> String {
        s.held ? String(localized: "Waiting for the take before")
            : s.generationState == "none"
                ? String(localized: "None made")
            : s.generationState == "preview"
                ? String(localized: "A preview: Start makes it whole")
            : s.generationState == "stale"
                ? String(localized: "Out of date: made from other words or settings")
            : s.takeMade == "making"
                ? String(localized: "Being made")
            : s.takeMade == "failed" || s.takeMade == "gone"
                ? String(localized: "Not made: choose another take or make it again")
                : String(localized: "Current")
    }

    private static func continuationStatus(_ s: PlanSegment) -> String {
        s.continuationState == "stale"
            ? String(localized: "Out of date: the take before was made again")
            : s.continuationState == "current"
                ? String(localized: "From the chosen take before")
                : String(localized: "Made with its first take")
    }
}

/// ( Previz | Final ): which settings Make uses -- a quick look at 384
/// on the short side, or the segment as planned. Atop its settings, as
/// wide as its two words.
struct PlanModeSwitch: View {
    let preview: Bool
    let pick: (Bool) -> Void
    @Environment(\.colorScheme) private var scheme

    var body: some View {
        HStack(spacing: 3) {
            item(true, "Previz", "eye")
            item(false, "Final", "film")
        }
        .padding(3)
        .background(Capsule().fill(Color.primary.opacity(0.05)))
        .overlay(Capsule().strokeBorder(Color.primary.opacity(0.1)))
        .fixedSize()
    }

    private func item(_ p: Bool, _ title: LocalizedStringKey,
                      _ symbol: String) -> some View {
        let on = p == preview
        return Button {
            if !on { pick(p) }
        } label: {
            Label(title, systemImage: symbol)
                .font(.body.weight(on ? .semibold : .regular))
                .foregroundStyle(on ? (scheme == .dark ? Color.black
                                                       : .white)
                                    : Color.primary)
                .padding(.horizontal, 14)
                .frame(minWidth: 92)
                .frame(height: 30)
                // Valtz's accent, as every chosen capsule's.
                .background(Capsule().fill(
                    on ? Color.valtzAccent : .clear))
                .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        .help(p ? "Previz: a quick look at the segment, 384 pixels on the short side, with a model, Favor, Custom values and seed of its own"
                : "Final: the segment as planned, at the plan's size")
    }
}

/// A take being made, beside Stop and Make: what it is doing and how far
/// -- "Generating · 47%" -- its time, and the bar under them.
struct PlanTakeProgress: View {
    @Bindable var model: AppModel
    let job: String

    static func fraction(_ model: AppModel, _ job: String) -> Double? {
        guard let j = model.jobs[job], j.state == "running",
              j.progress > 0 else { return nil }
        return min(1, j.progress)
    }

    private var caption: String {
        guard let j = model.jobs[job], j.state == "running" else {
            return String(localized: "Queued")
        }
        return j.phase?.caption(kind: .video)
            ?? String(localized: "Preparing…")
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            // What it does and how far, whole; its time as far as the row
            // has room: "0:15 of ~0:20", "0:15", none.
            TimelineView(.periodic(from: .now, by: 1)) { ctx in
                let t = model.taskTiming(job)
                ViewThatFits(in: .horizontal) {
                    words(t.started, ctx.date, t.ends)
                    words(t.started, ctx.date, nil)
                    Text(verbatim: caption).lineLimit(1)
                }
            }
            .font(.caption.monospacedDigit())
            // Queued: no bar going to and fro for it.
            if model.jobs[job]?.state == "running" {
                PhaseBar(fraction: Self.fraction(model, job))
                    .progressViewStyle(.linear)
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
    }

    private func words(_ start: Date?, _ now: Date,
                       _ ends: Date?) -> some View {
        HStack(spacing: 6) {
            Text(verbatim: caption).lineLimit(1).fixedSize()
            Spacer(minLength: 4)
            if let start {
                Text(GenerationStatus.timing(start: start, now: now,
                                             ends: ends))
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                    .fixedSize()
            }
        }
    }
}

/// ( Make | v ): a take of the segment -- as Start's ( Start | v ), its
/// arrow the places it may run (This Mac, a fleet member, split).
struct PlanMakeButton: View {
    @Bindable var model: AppModel
    let preview: Bool
    let make: (String?) -> Void

    var body: some View {
        let places = model.startDestinations
        Menu {
            Text("Make On")
            if places.isEmpty {
                Button {
                    make("here")
                } label: {
                    Label("This Mac", systemImage: "laptopcomputer")
                }
            }
            ForEach(places) { d in
                if d.kind == .member, d.id == places.first(where: {
                    $0.kind == .member })?.id {
                    Divider()
                }
                if d.kind == .split { Divider() }
                Button {
                    make(d.runOn)
                } label: {
                    switch d.kind {
                    case .here:
                        Label("This Mac Only", systemImage: "laptopcomputer")
                    case .member:
                        Label("\(d.name) Only", systemImage: "desktopcomputer")
                    case .split:
                        Label("Split with \(d.name)",
                              systemImage: "square.split.2x1")
                    }
                }
                .disabled(!d.ready)
                .help(d.ready ? String() : d.why)
            }
        } label: {
            // Its words whole: a button-style Menu sized its label to
            // the minimum, cutting "Make Previz" short.
            Text(preview ? "Make Previz" : "Make")
                .lineLimit(1)
                .fixedSize()
                .frame(minWidth: 48)
        } primaryAction: {
            make(nil)
        }
        .menuStyle(.button)
        .menuIndicator(.visible)
        .fixedSize()
        .tint(.accentColor)
        .help(preview ? "Make a previz take of this segment; its arrow: where it runs"
                      : "Make a take of this segment; its arrow: where it runs. Each Make is another take")
    }
}

/// A row of choices as one capsule, the chosen one filled: Favor, the
/// prompt used. An item may be off (greyed).
struct PlanCapsules: View {
    let items: [(id: String, label: String, enabled: Bool)]
    let selection: String
    let pick: (String) -> Void
    @Environment(\.colorScheme) private var scheme
    /// Tune's size (11 points, 20 high): a segment's settings.
    @Environment(\.planCapsulesSmall) private var small

    var body: some View {
        HStack(spacing: 2) {
            ForEach(items, id: \.id) { it in
                let on = it.id == selection
                Button {
                    if !on { pick(it.id) }
                } label: {
                    // The chosen one in Valtz's accent, as the generation
                    // card's selectors, the sliders and Tune's capsules
                    // draw theirs: a grey fill read as greyed out.
                    Text(verbatim: it.label)
                        .font(small
                              ? .system(size: 11,
                                        weight: on ? .semibold : .regular)
                              : .callout.weight(on ? .semibold : .regular))
                        .foregroundStyle(on ? (scheme == .dark ? Color.black
                                                               : .white)
                                            : Color.primary)
                        .padding(.horizontal, small ? 9 : 11)
                        .frame(height: small ? 20 : 22)
                        .background(Capsule().fill(
                            on ? Color.valtzAccent : .clear))
                        .contentShape(Capsule())
                }
                .buttonStyle(.plain)
                .disabled(!it.enabled)
                .opacity(it.enabled ? 1 : 0.4)
            }
        }
        .padding(2)
        .background(Capsule().fill(Color.primary.opacity(0.05)))
        .overlay(Capsule().strokeBorder(Color.primary.opacity(0.08)))
        .fixedSize()
    }
}

extension EnvironmentValues {
    /// PlanCapsules at Tune's size, for a segment's settings.
    @Entry var planCapsulesSmall = false
}

/// Custom's panel for a segment: its values the plan's (set_segment's
/// tuning), settled by the core for its model.
@MainActor @Observable
final class PlanSegmentTuning: TuningHost {
    let segment: String
    let modelId: String
    /// The settings it is for: the segment's own, or its preview's.
    let config: PlanConfig
    private let size: PixelSize?
    private let regenerate: Bool
    private(set) var base: Preference
    var tuningInfo: TuningInfo?
    @ObservationIgnored private weak var app: AppModel?
    /// The plan's values the panel is of: as it read them, or as it last
    /// wrote them.
    @ObservationIgnored private var planned: [String: Any]

    init(app: AppModel, segment: PlanSegment) {
        self.app = app
        self.segment = segment.id
        config = segment.config
        size = app.planner.clipSize(of: segment)
        regenerate = segment.regenerate
        planned = segment.config.tuning
        defer { Self.shown = self }
        modelId = config.runsOn
        base = Preference(rawValue: config.preference) ?? .balanced
        // Not Custom yet: the preset's values, as Favor has them.
        tuningInfo = app.core?.tuning(model: modelId,
                                      preference: base.rawValue,
                                      edit: false, size: size,
                                      regenerate: regenerate,
                                      overrides: config.custom
                                          ? config.tuning : [:])
    }

    private func keep(_ info: TuningInfo) {
        app?.planner.edit(config.op(segment, [
            "custom": true, "tuning": info.tuning.json]))
        planned = app?.planner.doc?.segment(segment)?.config.tuning
            ?? info.tuning.json
    }

    /// The panel's, for a scripted run.
    static weak var shown: PlanSegmentTuning?

    func holds(_ t: [String: Any]) -> Bool {
        NSDictionary(dictionary: planned).isEqual(to: t)
    }

    /// Its Favor is beside it: no Start From of its own.
    var tuningStartsFrom: Bool { false }

    var tuningTitle: String { app?.modelName(modelId) ?? modelId }
    /// The plan's size -- a preview's own -- and whether the segment may
    /// be regenerated past 768P.
    var tuningSize: PixelSize? { size }
    var tuningCore: CoreService? { app?.core }
    func tuningWarn(_ text: String) { app?.flash(text, level: .warning) }
    func tuningNote(_ text: String) { app?.flash(text, level: .info) }
    var tuningApp: AppModel? { app }
    var tuningModel: String { modelId }
    var tuningProject: String? { app?.projectId }
    var tuningBase: Preference { base }

    func loadTuning(_ t: Tuning, base b: Preference?) {
        if let b, b != .custom { base = b }
        guard let next = tuningCore?.tuning(model: modelId,
                                            preference: base.rawValue,
                                            edit: false, size: size,
                                      regenerate: regenerate, overrides: t.json)
        else { return }
        tuningInfo = next
        keep(next)
    }

    func settleTuning(_ t: Tuning, stepsFollow: Bool) {
        var json = t.json
        if stepsFollow { json["steps"] = nil }
        guard let next = tuningCore?.tuning(model: modelId,
                                            preference: base.rawValue,
                                            edit: false, size: size,
                                      regenerate: regenerate, overrides: json)
        else { return }
        tuningInfo = next
        keep(next)
    }

    func resetTuning(to p: Preference) {
        guard let preset = tuningCore?.tuning(model: modelId,
                                              preference: p.rawValue,
                                              edit: false, size: size,
                                      regenerate: regenerate, overrides: [:])
        else { return }
        base = p
        tuningInfo = preset
        keep(preset)
    }
}

// MARK: a guide

struct PlanGuideEditor: View {
    @Bindable var model: AppModel
    let guide: PlanGuide
    @State private var player: AVPlayer?
    @State private var at: Double = 0

    private var planner: PlannerModel { model.planner }

    var body: some View {
        let g = guide
        let fps = planner.doc?.fps ?? 24
        VStack(alignment: .leading, spacing: 10) {
            Text(verbatim: PlannerTimelineView.guideKindLabel(g.kind)
                 + " · " + (model.asset(id: g.asset)?.name ?? ""))
                .font(.headline)
            Text(verbatim: String(localized: "On the plan from \(planner.timecode(g.start)) to \(planner.timecode(g.end))"))
                .font(.callout.monospacedDigit())
                .foregroundStyle(.secondary)
            // A small view of it, the scrubber over its whole length with
            // its marks.
            if let player {
                VideoPlayer(player: player)
                    .frame(height: 140)
                    .clipShape(RoundedRectangle(cornerRadius: 8))
            }
            GeometryReader { geo in
                let w = geo.size.width
                let len = CGFloat(max(1, g.length))
                ZStack(alignment: .leading) {
                    Capsule().fill(Color.primary.opacity(0.1))
                        .frame(height: 6)
                    Rectangle().fill(Color.pink.opacity(0.6))
                        .frame(width: w * CGFloat(g.outFrame - g.inFrame)
                                   / len, height: 6)
                        .offset(x: w * CGFloat(g.inFrame) / len)
                    Circle().fill(Color.accentColor)
                        .frame(width: 10, height: 10)
                        .offset(x: w * CGFloat(at * fps) / len - 5)
                }
                .frame(height: 14)
                .contentShape(Rectangle())
                .gesture(DragGesture(minimumDistance: 0).onChanged { v in
                    at = max(0, min(Double(len), Double(v.location.x / w
                                                         * len))) / fps
                    player?.seek(to: CMTime(seconds: at,
                                            preferredTimescale: 600),
                                 toleranceBefore: .zero,
                                 toleranceAfter: .zero)
                })
            }
            .frame(height: 14)
            HStack(spacing: 8) {
                Button {
                    if player?.rate == 0 { player?.play() } else {
                        player?.pause()
                    }
                } label: { Image(systemName: "playpause.fill") }
                Button("Mark In") {
                    planner.edit(["op": "set_track", "track": g.id,
                                  "in": min(g.outFrame - 1,
                                            Int((at * fps).rounded()))])
                }
                Button("Mark Out") {
                    planner.edit(["op": "set_track", "track": g.id,
                                  "out": max(g.inFrame + 1,
                                             Int((at * fps).rounded()))])
                }
                Spacer()
                Text(verbatim: "\(planner.timecode(g.inFrame)) – "
                     + "\(planner.timecode(g.outFrame))")
                    .font(.callout.monospacedDigit())
                    .foregroundStyle(.secondary)
            }
            .buttonStyle(.bordered)
            .buttonBorderShape(.capsule)
            if g.kind != "sound" {
                HStack {
                    Text("Strength").foregroundStyle(.secondary)
                    Slider(value: Binding(
                        get: { g.strength },
                        set: { planner.edit(["op": "set_track",
                                             "track": g.id,
                                             "strength": $0]) }),
                           in: 0...2)
                    Text(verbatim: String(format: "%.2f", g.strength))
                        .monospacedDigit()
                }
            }
        }
        .onAppear {
            if let url = model.asset(id: g.asset)?.url {
                player = AVPlayer(url: url)
            }
            at = Double(g.inFrame) / fps
        }
        .onDisappear { player?.pause() }
    }
}

// MARK: a pinned picture

struct PlanPinEditor: View {
    @Bindable var model: AppModel
    let pin: PlanPin
    @State private var typed = ""
    @FocusState private var focused: Bool

    private var planner: PlannerModel { model.planner }

    var body: some View {
        HStack(alignment: .top, spacing: 16) {
            if let img = planner.thumb(pin.asset) {
                Image(decorative: img, scale: 1)
                    .resizable()
                    .scaledToFit()
                    .frame(maxWidth: 160, maxHeight: 110)
                    .clipShape(RoundedRectangle(cornerRadius: 8))
            }
            VStack(alignment: .leading, spacing: 10) {
                Text(verbatim: String(localized: "Pinned Frame") + " · "
                     + (model.asset(id: pin.asset)?.name ?? ""))
                    .font(.headline)
                Text("The clip passes through this picture here.")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                HStack(spacing: 8) {
                    Text("At").foregroundStyle(.secondary)
                    TextField("48, 2 s", text: $typed)
                        .capsuleTextField()
                        .frame(width: 90)
                        .focused($focused)
                        .onSubmit(take)
                        .onChange(of: focused) { _, on in if !on { take() } }
                    Text(verbatim: planner.timecode(pin.start))
                        .monospacedDigit()
                        .fixedSize()
                        .foregroundStyle(.secondary)
                    Button("At the Playhead") { put(planner.playhead) }
                        .fixedSize()
                }
                HStack(spacing: 8) {
                    Text("Held for").foregroundStyle(.secondary)
                    Picker("Held for", selection: Binding(
                        get: { pin.steps },
                        set: { planner.edit(["op": "set_pin", "pin": pin.id,
                                             "steps": $0]) })) {
                        Text("Every Step").tag(0)
                        Divider()
                        ForEach(1..<max(9, pin.steps + 1), id: \.self) { n in
                            Text("First \(String(n)) Steps").tag(n)
                        }
                    }
                    .labelsHidden()
                    .fixedSize()
                    .help("How many of the denoise's steps it is held for. Let go early, the rest of the steps settle it into the motion: looser, and smoother through it")
                }
                Toggle("Read It as a Reference Too", isOn: Binding(
                    get: { pin.reference },
                    set: { planner.edit(["op": "set_pin", "pin": pin.id,
                                         "reference": $0]) }))
                    .help("Off, it is only where the clip passes: the prompt does not name it")
                Button("Unpin") {
                    planner.edit(["op": "remove_pin", "pin": pin.id])
                    planner.selection = nil
                }
            }
        }
        .onAppear { typed = "\(pin.start)" }
        .onChange(of: pin.start) { _, f in typed = "\(f)" }
    }

    private func put(_ f: Int) {
        guard f != pin.start else { return }
        planner.edit(["op": "set_pin", "pin": pin.id, "start": f])
    }

    private func take() {
        let t = typed.trimmingCharacters(in: .whitespaces)
        if let f = Int(t), f >= 0 {
            put(f)
        } else if let f = planner.frames(t), f >= 0 {
            put(f)
        }
        typed = "\(planner.doc?.pins.first { $0.id == pin.id }?.start ?? pin.start)"
    }
}

// MARK: - (4) Its prompts

/// A segment's prompts: the RAW one -- built from what falls in it, or
/// edited -- and under it, once it is made, the ENHANCED one, greyed
/// until then. Both typed in as the Prompt Editor's text is: Georgia, the
/// references it names drawn as their thumbnails.
struct PlanPromptSection: View {
    @Bindable var model: AppModel
    let segment: PlanSegment
    private var planner: PlannerModel { model.planner }

    var body: some View {
        let s = segment
        VStack(alignment: .leading, spacing: 0) {
            header(String(localized: "Prompt"),
                   used: s.use == "raw",
                   stale: s.promptState == "stale"
                       ? String(localized: "Out of date: its blocks changed")
                       : nil,
                   text: s.raw)
            PlanPromptText(planner: planner, text: s.raw, names: s.names,
                           placeholder: String(localized: "Build Prompt writes this segment's prompt from what falls in it, at the times its model counts.")) {
                planner.edit(["op": "set_prompt", "segment": s.id,
                              "raw": $0])
            }
            .padding(.horizontal, 18)
            .padding(.bottom, 14)
            FadingHairline()
            header(String(localized: "Enhanced Prompt"),
                   used: s.use == "enhanced",
                   stale: s.enhancedState == "stale"
                       ? String(localized: "Made from other raw words")
                       : nil,
                   text: s.enhancedText,
                   writing: planner.enhancing[s.id] != nil)
            PlanPromptText(planner: planner, text: s.enhancedText,
                           names: s.names,
                           placeholder: String(localized: "Enhance Prompt writes it from the raw prompt."),
                           enabled: !s.enhancedText.isEmpty) {
                planner.edit(["op": "set_prompt", "segment": s.id,
                              "enhanced_text": $0])
            }
            .padding(.horizontal, 18)
            .padding(.bottom, 14)
            .opacity(s.enhancedText.isEmpty ? 0.45 : 1)
        }
    }

    private func header(_ title: String, used: Bool, stale: String?,
                        text: String, writing: Bool = false) -> some View {
        HStack(spacing: 8) {
            Text(verbatim: title)
                .font(.caption.weight(.semibold))
                .foregroundStyle(.secondary)
            if used && !text.isEmpty {
                Text("Used")
                    .font(.caption2.weight(.semibold))
                    .padding(.horizontal, 6).padding(.vertical, 1)
                    .background(Capsule().fill(Color.accentColor
                        .opacity(0.2)))
            }
            if writing {
                WorkingCircle()
                Text("Writing…").font(.caption).foregroundStyle(.secondary)
            } else if let stale {
                Label(stale, systemImage: "exclamationmark.triangle.fill")
                    .font(.caption)
                    .foregroundStyle(.yellow)
            }
            Spacer()
            Button("Copy") {
                NSPasteboard.general.clearContents()
                NSPasteboard.general.setString(text, forType: .string)
            }
            .buttonStyle(.borderless)
            .font(.caption)
            .disabled(text.isEmpty)
        }
        .padding(.horizontal, 24)
        .frame(height: 34)
    }
}

/// A reference a segment's prompt names ("<Picture 1>"), drawn as the
/// Prompt Editor draws a tag: its name joined to its thumbnail.
final class PlanNameAttachment: NSTextAttachment {
    let name: String
    init(name: String, image: NSImage) {
        self.name = name
        super.init(data: nil, ofType: nil)
        self.image = image
        let s = image.size
        bounds = CGRect(x: 0, y: -(s.height - 12) / 2, width: s.width,
                        height: s.height)
    }
    required init?(coder: NSCoder) { fatalError("not used") }
}

/// A prompt's text, typed in place: Georgia as the Prompt Editor's, the
/// names in `names` drawn as their thumbnails; as tall as its words, the
/// page scrolling. Written back as the typing pauses.
struct PlanPromptText: NSViewRepresentable {
    let planner: PlannerModel
    let text: String
    let names: [String: String]
    let placeholder: String
    var enabled = true
    let commit: (String) -> Void

    final class TextView: NSTextView {
        var placeholder = ""
        override func draw(_ dirtyRect: NSRect) {
            super.draw(dirtyRect)
            guard string.isEmpty, !placeholder.isEmpty else { return }
            NSAttributedString(string: placeholder, attributes: [
                .font: PromptEditor.font,
                .foregroundColor: NSColor.tertiaryLabelColor,
            ]).draw(with: bounds.insetBy(dx: textContainerInset.width + 5,
                                         dy: textContainerInset.height),
                    options: [.usesLineFragmentOrigin])
        }
    }

    @MainActor
    final class Coordinator: NSObject, NSTextViewDelegate {
        var parent: PlanPromptText
        var shown = ""
        var thumbKey = ""
        var pending: Task<Void, Never>?
        init(_ p: PlanPromptText) { parent = p }

        func textDidChange(_ n: Notification) {
            guard let tv = n.object as? NSTextView else { return }
            let now = PlanPromptText.words(of: tv.attributedString())
            shown = now
            tv.invalidateIntrinsicContentSize()
            pending?.cancel()
            let commit = parent.commit
            let was = parent.text
            pending = Task { @MainActor in
                try? await Task.sleep(for: .milliseconds(700))
                guard !Task.isCancelled, now != was else { return }
                commit(now)
            }
        }
    }

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeNSView(context: Context) -> TextView {
        let tv = TextView()
        tv.delegate = context.coordinator
        tv.isRichText = true
        tv.importsGraphics = false
        tv.allowsUndo = true
        tv.drawsBackground = false
        // SwiftUI sizes it (sizeThatFits): resizing itself to its text,
        // it grew past its place over the hairline under it.
        tv.isVerticallyResizable = false
        tv.isHorizontallyResizable = false
        tv.textContainerInset = NSSize(width: 4, height: 6)
        tv.textContainer?.widthTracksTextView = true
        tv.font = PromptEditor.font
        tv.typingAttributes = Self.attrs
        tv.placeholder = placeholder
        return tv
    }

    static var attrs: [NSAttributedString.Key: Any] {
        [.font: PromptEditor.font,
         .paragraphStyle: PromptEditor.latinParagraph,
         .foregroundColor: NSColor.labelColor]
    }

    func updateNSView(_ tv: TextView, context: Context) {
        let c = context.coordinator
        c.parent = self
        tv.placeholder = placeholder
        tv.isEditable = enabled
        tv.isSelectable = enabled
        let thumbs = names.values.sorted().map {
            $0 + (planner.thumb($0) == nil ? "-" : "+")
        }.joined(separator: ",")
        let editing = tv.window?.firstResponder === tv
        if (text != c.shown && !editing) || thumbs != c.thumbKey {
            c.shown = text
            c.thumbKey = thumbs
            tv.textStorage?.setAttributedString(rendered())
            tv.invalidateIntrinsicContentSize()
        }
    }

    func sizeThatFits(_ proposal: ProposedViewSize, nsView tv: TextView,
                      context: Context) -> CGSize? {
        let w = max(120, proposal.width ?? 600)
        guard let lm = tv.layoutManager, let tc = tv.textContainer else {
            return nil
        }
        tc.containerSize = NSSize(width: w - tv.textContainerInset.width * 2,
                                  height: .greatestFiniteMagnitude)
        lm.ensureLayout(for: tc)
        let h = lm.usedRect(for: tc).height
            + tv.textContainerInset.height * 2
        return CGSize(width: w, height: max(48, ceil(h)))
    }

    /// The words, the names drawn as their thumbnails.
    private func rendered() -> NSAttributedString {
        let out = NSMutableAttributedString(string: text,
                                            attributes: Self.attrs)
        // Longest first: "<Picture 12>" before "<Picture 1>".
        for name in names.keys.sorted(by: { $0.count > $1.count }) {
            guard let asset = names[name] else { continue }
            let label = name.trimmingCharacters(
                in: CharacterSet(charactersIn: "<>"))
            let chip = PromptTextView.refTagChip(
                kind: "img", index: 0, bound: true,
                thumb: planner.thumb(asset), label: label)
            var search = out.string.startIndex
            while let r = out.string.range(of: name,
                                           range: search..<out.string.endIndex) {
                let ns = NSRange(r, in: out.string)
                let piece = NSMutableAttributedString(
                    attachment: PlanNameAttachment(name: name, image: chip))
                piece.addAttributes(Self.attrs,
                                    range: NSRange(location: 0, length: 1))
                out.replaceCharacters(in: ns, with: piece)
                let next = ns.location + 1
                guard next <= out.length else { break }
                search = out.string.index(out.string.startIndex,
                                          offsetBy: next)
            }
        }
        return out
    }

    /// The text again, each thumbnail its name.
    static func words(of a: NSAttributedString) -> String {
        var out = ""
        a.enumerateAttribute(.attachment,
                             in: NSRange(location: 0, length: a.length)) {
            v, r, _ in
            if let n = v as? PlanNameAttachment {
                out += n.name
            } else {
                out += (a.string as NSString).substring(with: r)
            }
        }
        return out
    }
}

// MARK: - (5) Its takes

/// A segment's takes, a row of thumbnails: a click shows one on the stage
/// at the window's top left; the tick at its corner chooses it -- what the
/// plan puts together and the next segment continues from.
struct PlanTakesRow: View {
    @Bindable var model: AppModel
    let segment: PlanSegment
    private var planner: PlannerModel { model.planner }

    private var aspect: CGFloat {
        guard let d = planner.doc, d.height > 0 else { return 16 / 9 }
        return CGFloat(d.width) / CGFloat(d.height)
    }

    var body: some View {
        let s = segment
        // As the prompts' sections: a header row, then the content, both
        // from the page's left.
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 8) {
                Text("Takes")
                    .font(.caption.weight(.semibold))
                    .foregroundStyle(.secondary)
                if !s.takes.isEmpty {
                    Text(verbatim: "\(s.takes.count)")
                        .font(.caption.monospacedDigit())
                        .foregroundStyle(.tertiary)
                }
                Spacer()
            }
            .padding(.horizontal, 24)
            .frame(height: 34)
            if s.takes.isEmpty {
                Text("Make makes its first take.")
                    .font(.callout).foregroundStyle(.secondary)
                    .padding(.horizontal, 24)
                    .padding(.bottom, 8)
            } else {
                ScrollView(.horizontal) {
                    HStack(spacing: 12) {
                        ForEach(Array(s.takes.enumerated()),
                                id: \.element.id) { i, t in
                            tile(s, t, i)
                        }
                    }
                    .padding(.horizontal, 24)
                    .padding(.bottom, 8)
                }
                .scrollIndicators(.automatic)
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.bottom, 14)
    }

    private func tile(_ s: PlanSegment, _ t: PlanTake,
                      _ i: Int) -> some View {
        let chosen = t.asset == s.take
        let shape = RoundedRectangle(cornerRadius: 10, style: .continuous)
        let h: CGFloat = 84
        return VStack(alignment: .leading, spacing: 4) {
            ZStack {
                Color(nsColor: .quaternarySystemFill)
                if t.state == "made", let img = planner.thumb(t.asset) {
                    Image(decorative: img, scale: 1)
                        .resizable()
                        .aspectRatio(contentMode: .fill)
                } else if t.state == "making" {
                    // Its latest preview, how far it is along its foot.
                    if let img = model.taskThumbs[t.asset] {
                        Image(decorative: img, scale: 1)
                            .resizable()
                            .aspectRatio(contentMode: .fill)
                    } else {
                        ProgressView().controlSize(.small)
                    }
                    PhaseBar(fraction: PlanTakeProgress.fraction(model,
                                                                 t.job))
                        .progressViewStyle(.linear)
                        .padding(.horizontal, 8)
                        .padding(.bottom, 6)
                        .frame(maxHeight: .infinity, alignment: .bottom)
                } else if t.state == "failed" {
                    Image(systemName: "xmark.octagon")
                        .foregroundStyle(.red)
                }
            }
            .frame(width: h * aspect, height: h)
            .clipShape(shape)
            .overlay(shape.strokeBorder(
                chosen ? Color.accentColor : Color.primary.opacity(0.1),
                lineWidth: chosen ? 2.5 : 0.5))
            .overlay(alignment: .topTrailing) {
                Button {
                    planner.edit(["op": "choose_take", "segment": s.id,
                                  "asset": t.asset])
                } label: {
                    Image(systemName: chosen ? "checkmark.circle.fill"
                                             : "circle")
                        .font(.system(size: 17, weight: .semibold))
                        .symbolRenderingMode(.palette)
                        .foregroundStyle(chosen ? Color.white : Color.white,
                                         chosen ? Color.accentColor
                                                : Color.black.opacity(0.25))
                        .shadow(color: .black.opacity(0.35), radius: 2)
                        .padding(5)
                }
                .buttonStyle(.plain)
                .help(chosen ? String(localized: "The take the next segment continues from, and the plan puts together")
                             : String(localized: "Choose this take"))
            }
            .contentShape(shape)
            .onTapGesture {
                if t.state == "made" {
                    planner.showTake(t.asset)
                } else if t.state == "making" {
                    planner.watchTake(t)
                }
            }
            Text("Take \(i + 1)")
                .font(.caption.weight(chosen ? .semibold : .regular))
                .foregroundStyle(chosen ? .primary : .secondary)
        }
        .contextMenu {
            Button("Choose This Take") {
                planner.edit(["op": "choose_take", "segment": s.id,
                              "asset": t.asset])
            }
            Button("Remove From the Segment") {
                planner.edit(["op": "remove_take", "segment": s.id,
                              "asset": t.asset])
            }
        }
    }
}

/// ‹ › in one capsule: the segment before, the one after.
struct SegmentStepper: View {
    let canBack: Bool
    let canOn: Bool
    var backHelp = String(localized: "The segment before")
    var onHelp = String(localized: "The segment after")
    let back: () -> Void
    let on: () -> Void

    var body: some View {
        HStack(spacing: 0) {
            Button(action: back) {
                Image(systemName: "chevron.left")
                    .frame(width: 26, height: 20)
                    .contentShape(Rectangle())
            }
            .disabled(!canBack)
            .help(backHelp)
            Rectangle()
                .fill(Color(nsColor: .separatorColor))
                .frame(width: 1, height: 14)
            Button(action: on) {
                Image(systemName: "chevron.right")
                    .frame(width: 26, height: 20)
                    .contentShape(Rectangle())
            }
            .disabled(!canOn)
            .help(onHelp)
        }
        .buttonStyle(.borderless)
        .font(.callout.weight(.medium))
        .padding(.horizontal, 2)
        .background(Capsule().fill(Color.primary.opacity(0.06)))
        .overlay(Capsule().strokeBorder(Color.primary.opacity(0.1),
                                        lineWidth: 0.5))
        .fixedSize()
    }
}
