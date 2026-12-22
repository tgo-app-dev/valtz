// An action, a camera move, a lighting or a sound selected on the
// planner's timeline: its
// TOOLS -- ‹ › to the one before and after on its track, + / − time,
// insert one before it, delete it; B / I / U -- then its WORDS, typed as
// the Prompt Editor's are: Georgia, Markdown drawn as it reads, "@"
// opening the list of what can be named (DESIGN §4aa).

import AppKit
import SwiftUI

struct PlanBlockEditor: View {
    @Bindable var model: AppModel
    let block: PlanBlock
    /// "actions" | "camera" | "lighting", a PlanSoundTrack's name, or a
    /// subject track's id.
    let track: String
    @State private var tools = PlanBlockText.Tools()

    private var planner: PlannerModel { model.planner }
    private var actions: Bool { track == "actions" }
    private var sound: PlanSoundTrack? { PlanSoundTrack(rawValue: track) }
    /// A subject's (an environment's) track: its blocks say what it is.
    private var subject: PlanTrack? {
        planner.doc?.subjects.first { $0.id == track }
    }

    private var blocks: [PlanBlock] {
        guard let d = planner.doc else { return [] }
        if let subject { return subject.blocks }
        if let sound { return d.sound[sound] ?? [] }
        switch track {
        case "actions": return d.actions
        case "lighting": return d.lighting
        case "subtitles": return d.subtitles
        default: return d.camera
        }
    }

    /// Its words per track: (one, before, after, a new one before it,
    /// delete it, what to write).
    private var words: (title: (Int) -> String, before: String,
                        after: String, insert: String, delete: String,
                        placeholder: String) {
        if let subject {
            let name = planner.subjectName(subject)
            let one = blocks.count == 1
            return ({ one ? name : "\(name) \($0)" },
                    String(localized: "Its block before"),
                    String(localized: "Its block after"),
                    String(localized: "A new block before this one, what follows moved later (a click: a second long)"),
                    String(localized: "Delete this block"),
                    subject.kind == "environment"
                        ? String(localized: "Where it happens, its light and look: name the references with @")
                        : String(localized: "Who or what it is during this time: name the references with @"))
        }
        if let sound { return soundWords(sound) }
        switch track {
        case "actions":
            return ({ String(localized: "Action \($0)") },
                    String(localized: "The action before"),
                    String(localized: "The action after"),
                    String(localized: "A new action before this one, what follows moved later (a click: a second long)"),
                    String(localized: "Delete this action"),
                    String(localized: "What happens: name the subjects with @"))
        case "lighting":
            return ({ String(localized: "Lighting \($0)") },
                    String(localized: "The lighting before"),
                    String(localized: "The lighting after"),
                    String(localized: "A new lighting before this one, what follows moved later (a click: a second long)"),
                    String(localized: "Delete this lighting"),
                    String(localized: "Setup, source, direction, quality, effects"))
        case "subtitles":
            return ({ String(localized: "Subtitle \($0)") },
                    String(localized: "The subtitle before"),
                    String(localized: "The subtitle after"),
                    String(localized: "A new subtitle before this one, what follows moved later (a click: a second long)"),
                    String(localized: "Delete this subtitle"),
                    String(localized: "The words shown at the foot of the picture (no model reads them)"))
        default:
            return ({ String(localized: "Camera \($0)") },
                    String(localized: "The camera move before"),
                    String(localized: "The camera move after"),
                    String(localized: "A new camera move before this one, what follows moved later (a click: a second long)"),
                    String(localized: "Delete this camera move"),
                    String(localized: "Movement, angle, focal length, depth of field, focus"))
        }
    }

    private func soundWords(_ t: PlanSoundTrack)
        -> (title: (Int) -> String, before: String, after: String,
            insert: String, delete: String, placeholder: String) {
        let name = t.title
        let hint = switch t {
        case .dialogue: String(localized: "Who: “what they say” — name the subjects with @")
        case .foley: String(localized: "The sounds of what is seen: footsteps, a door, cloth")
        case .ambience: String(localized: "What is heard throughout: wind, traffic, a room")
        case .music: String(localized: "The score: instruments, tempo, how it grows or fades")
        }
        return ({ "\(name) \($0)" },
                String(localized: "Its block before"),
                String(localized: "Its block after"),
                String(localized: "A new block before this one, what follows moved later (a click: a second long)"),
                String(localized: "Delete this block"),
                hint)
    }

    /// The presets over its words: (the groups, their tooltip's object).
    private var presets: (rows: [PresetRow], into: String)? {
        switch track {
        case "camera": (PlanPresets.camera, String(localized: "the camera move"))
        case "lighting": (PlanPresets.lighting, String(localized: "the lighting"))
        case "foley": (PlanPresets.foley, String(localized: "the foley"))
        case "ambience": (PlanPresets.ambience, String(localized: "the ambience"))
        case "music": (PlanPresets.music, String(localized: "the music"))
        default: nil
        }
    }

    var body: some View {
        let list = blocks
        let i = list.firstIndex { $0.id == block.id } ?? 0
        VStack(alignment: .leading, spacing: 10) {
            toolRow(index: i, count: list.count)
            Divider()
            if let p = presets {
                PlanPresets(rows: p.rows, into: p.into) { words in
                    if !tools.insert(words) {
                        planner.edit(["op": "set_block", "block": block.id,
                                      "text": block.text.isEmpty ? words
                                          : block.text + ", " + words])
                    }
                }
                // Another track's groups from its first.
                .id(track)
            }
            PlanBlockText(
                planner: planner, blockId: block.id, text: block.text,
                // A subject's words name the row; so may a sound's (a
                // song, a voice) -- but a line names who says it.
                mentions: subject != nil
                    || (sound != nil && sound != .dialogue)
                    ? .references : .subjects,
                placeholder: words.placeholder,
                tools: tools)
                .id(block.id)
                .frame(minHeight: 160, alignment: .top)
        }
    }

    // MARK: The tool row

    /// One row -- or, the card too narrow for it, two: its place and its
    /// words' tools, then the time's.
    private func toolRow(index: Int, count: Int) -> some View {
        ViewThatFits(in: .horizontal) {
            HStack(spacing: 10) {
                place(index, count)
                Divider().frame(height: 22)
                timeTools(index)
                Spacer(minLength: 10)
                wordTools(index)
            }
            VStack(alignment: .leading, spacing: 8) {
                HStack(spacing: 10) {
                    place(index, count)
                    Spacer(minLength: 10)
                    wordTools(index)
                }
                HStack(spacing: 10) { timeTools(index) }
            }
        }
        .buttonStyle(.bordered)
        .buttonBorderShape(.capsule)
        .controlSize(.small)
    }

    @ViewBuilder
    private func place(_ index: Int, _ count: Int) -> some View {
        SegmentStepper(
            canBack: index > 0, canOn: index + 1 < count,
            backHelp: words.before, onHelp: words.after,
            back: { go(index - 1) }, on: { go(index + 1) })
        VStack(alignment: .leading, spacing: 1) {
            Text(words.title(index + 1))
                .font(.headline)
            Text(verbatim: "\(planner.timecode(block.start)) – "
                 + "\(planner.timecode(block.end)) · "
                 + planner.seconds(block.length))
                .font(.caption.monospacedDigit())
                .foregroundStyle(.secondary)
        }
        .fixedSize()
    }

    @ViewBuilder
    private func timeTools(_ index: Int) -> some View {
        timeMenu(String(localized: "+ Time"), "",
                 help: String(localized: "Make it longer: what follows moves later (a click: a second)")) {
            planner.edit(["op": "shift", "block": block.id,
                          "frames": $0])
        }
        timeMenu(String(localized: "− Time"), "",
                 help: String(localized: "Make it shorter: what follows moves earlier (a click: a second)")) {
            planner.edit(["op": "shift", "block": block.id,
                          "frames": -$0])
        }
        timeMenu(String(localized: "Insert Before"), "arrow.left.to.line",
                 help: words.insert) {
            let made = planner.edit(["op": "insert_before",
                                     "block": block.id, "frames": $0])
            if !made.isEmpty { planner.selection = .block(made) }
        }
        Button {
            remove(index)
        } label: {
            Label("Delete", systemImage: "trash")
        }
        .help(words.delete)
    }

    @ViewBuilder
    private func wordTools(_ index: Int) -> some View {
        formatButtons
        if actions {
            // On: this action starts a new shot; off: it goes on in
            // the shot before.
            Toggle("New Shot", isOn: Binding(
                get: { block.shot != "append" },
                set: { planner.edit(["op": "set_block",
                                     "block": block.id,
                                     "shot": $0 ? "new" : "append"]) }))
                .toggleStyle(.switch)
                .fixedSize()
                .disabled(index == 0)
                .help(index == 0
                      ? "The first action always starts the first shot"
                      : "On: this action starts a new shot. Off: it goes on in the shot before")
        }
    }

    /// A tool whose click takes a second, its menu other lengths.
    private func timeMenu(_ title: String, _ symbol: String, help: String,
                          _ run: @escaping (Int) -> Void) -> some View {
        let fps = planner.doc?.fps ?? 24
        let second = max(1, Int(fps.rounded()))
        return Menu {
            Button("1 Frame") { run(1) }
            Button("½ Second") { run(max(1, second / 2)) }
            Button("1 Second") { run(second) }
            Button("2 Seconds") { run(second * 2) }
            Button("5 Seconds") { run(second * 5) }
            Divider()
            Button("Other…") {
                if let f = askFrames(title) { run(f) }
            }
        } label: {
            if symbol.isEmpty {
                Text(verbatim: title)
            } else {
                Label(title, systemImage: symbol)
            }
        } primaryAction: {
            run(second)
        }
        .menuStyle(.button)
        .fixedSize()
        .help(help)
    }

    private var formatButtons: some View {
        HStack(spacing: 2) {
            ForEach([(MarkdownStyle.bold, "bold"),
                     (MarkdownStyle.italic, "italic"),
                     (MarkdownStyle.underline, "underline")],
                    id: \.1) { style, symbol in
                Button {
                    tools.format(style)
                } label: {
                    Image(systemName: symbol).frame(width: 16)
                }
                .buttonStyle(.borderless)
                .help(style == .bold ? "Bold (⌘B)"
                      : style == .italic ? "Italic (⌘I)"
                      : "Underline (⌘U)")
            }
        }
    }

    // MARK: Actions

    private func go(_ i: Int) {
        let list = blocks
        guard list.indices.contains(i) else { return }
        tools.commit()
        planner.selection = .block(list[i].id)
    }

    /// Deleted: the one after it selected, else the one before.
    private func remove(_ index: Int) {
        let list = blocks
        let next = index + 1 < list.count ? list[index + 1].id
            : index > 0 ? list[index - 1].id : nil
        planner.edit(["op": "remove_block", "block": block.id])
        planner.selection = next.map { .block($0) }
    }

    private func askFrames(_ title: String) -> Int? {
        let a = NSAlert()
        a.messageText = title
        a.informativeText = String(localized: "Seconds (“2 s”) or frames (“48 frames”)")
        let f = NSTextField(frame: CGRect(x: 0, y: 0, width: 220, height: 24))
        f.stringValue = "1 s"
        a.accessoryView = f
        a.addButton(withTitle: String(localized: "OK"))
        a.addButton(withTitle: String(localized: "Cancel"))
        a.window.initialFirstResponder = f
        guard a.runModal() == .alertFirstButtonReturn,
              let n = planner.frames(f.stringValue), n > 0 else {
            return nil
        }
        return n
    }
}

/// One preset: a chip, or a chip in two halves -- a move either way
/// ("dolly in" | "out") -- each half its own words put in.
struct PresetChip {
    let halves: [(words: String, label: String)]
    init(_ words: String, _ label: String) { halves = [(words, label)] }
    init(_ a: (String, String), _ b: (String, String)) {
        halves = [a, b]
    }
}

struct PresetRow {
    let title: String
    let chips: [PresetChip]
}

/// A camera move's or a lighting's PRESETS: its groups as a row of TAB
/// HEADERS -- Georgia, the chosen one bold and underlined, the rest
/// regular and greyed, bold and underlined under the pointer; the
/// underline slides from the old choice to the new -- over one row of
/// the chosen group's keywords, a click putting one in its words. Shown
/// in the UI's language, put in in English -- the words the segment's
/// prompt is written in. Each label a key of its own: "Split", "Loop",
/// "back", "track" mean other things elsewhere.
struct PlanPresets: View {
    let rows: [PresetRow]
    /// Its tooltip's object: "the camera move", "the lighting".
    let into: String
    let add: (String) -> Void

    @State private var tab = 0
    @State private var hovered: Int?
    @Namespace private var underline

    var body: some View {
        let chosen = min(tab, max(0, rows.count - 1))
        VStack(alignment: .leading, spacing: 8) {
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 18) {
                    ForEach(rows.indices, id: \.self) { r in
                        header(r, chosen: r == chosen)
                    }
                }
                .padding(.bottom, 2)
            }
            if rows.indices.contains(chosen) {
                ChipFlow(spacing: 6) {
                    ForEach(rows[chosen].chips.indices, id: \.self) { c in
                        chip(rows[chosen].chips[c])
                    }
                }
                .id(chosen)
                .transition(.opacity)
            }
        }
    }

    /// One group's header: its words, laid out at the bold's width so a
    /// header made bold moves none of the others.
    private func header(_ r: Int, chosen: Bool) -> some View {
        let lit = chosen || hovered == r
        let title = rows[r].title
        return Button {
            withAnimation(.snappy(duration: 0.28)) { tab = r }
        } label: {
            ZStack {
                Text(verbatim: title).font(Self.bold).hidden()
                Text(verbatim: title)
                    .font(lit ? Self.bold : Self.regular)
                    .foregroundStyle(lit ? Color.primary
                                         : Color.primary.opacity(0.5))
            }
            .padding(.vertical, 3)
            .overlay(alignment: .bottom) {
                if chosen {
                    Rectangle().fill(Color.primary)
                        .frame(height: 1.5)
                        .matchedGeometryEffect(id: "underline",
                                               in: underline)
                } else if hovered == r {
                    Rectangle().fill(Color.primary.opacity(0.7))
                        .frame(height: 1.5)
                }
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .onHover { over in
            if over { hovered = r } else if hovered == r { hovered = nil }
        }
        .accessibilityAddTraits(chosen ? .isSelected : [])
    }

    private static let regular = Font.custom("Georgia", size: 13)
    private static let bold = Font.custom("Georgia", size: 13).bold()

    private func chip(_ c: PresetChip) -> some View {
        HStack(spacing: 0) {
            ForEach(c.halves.indices, id: \.self) { h in
                if h > 0 {
                    Rectangle().fill(Color.primary.opacity(0.15))
                        .frame(width: 1, height: 12)
                }
                let it = c.halves[h]
                Button {
                    add(it.words)
                } label: {
                    Text(verbatim: it.label)
                        .font(.callout)
                        .padding(.leading, h == 0 ? 10 : 7)
                        .padding(.trailing, h == c.halves.count - 1 ? 10 : 7)
                        .frame(height: 22)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .help(Text("Add “\(it.words)” to \(into)"))
            }
        }
        .background(Capsule().fill(Color.primary.opacity(0.06)))
        .overlay(Capsule().strokeBorder(Color.primary.opacity(0.1)))
        .fixedSize()
    }

    // MARK: The camera's

    static var camera: [PresetRow] {
        // Keys of their own where a word means something else elsewhere
        // ("Composition" an asset, "internal" a drive).
        [PresetRow(title: String(localized: "Camera position"), chips: [
            PresetChip("internal", String(localized: "camera.preset.internal",
                                          defaultValue: "internal")),
            PresetChip("external", String(localized: "camera.preset.external",
                                          defaultValue: "external")),
            PresetChip("frontal", String(localized: "frontal")),
            PresetChip("profile", String(localized: "profile")),
            PresetChip("rear", String(localized: "rear"))]),
         PresetRow(title: String(localized: "Framing"), chips: [
            PresetChip("long shot (LS)", String(localized: "long shot LS")),
            PresetChip("full shot (FS)", String(localized: "full shot FS")),
            PresetChip("medium shot (MS)",
                       String(localized: "medium shot MS")),
            PresetChip("medium close-up (MCU)",
                       String(localized: "medium close-up MCU")),
            PresetChip("close-up (CU)", String(localized: "close-up CU")),
            PresetChip("extreme close-up (ECU)",
                       String(localized: "extreme close-up ECU"))]),
         PresetRow(title: String(localized: "camera.preset.composition",
                                 defaultValue: "Composition"), chips: [
            PresetChip("clean single", String(localized: "clean single")),
            PresetChip("dirty single", String(localized: "dirty single")),
            PresetChip("over the shoulder",
                       String(localized: "over the shoulder")),
            PresetChip("two shot", String(localized: "two shot"))]),
         PresetRow(title: String(localized: "camera.preset.angle",
                                 defaultValue: "Angle"), chips: [
            PresetChip("eye level", String(localized: "camera.preset.eye",
                                           defaultValue: "eye level")),
            PresetChip("high angle", String(localized: "camera.preset.high",
                                            defaultValue: "high angle")),
            PresetChip("low angle", String(localized: "camera.preset.low",
                                           defaultValue: "low angle")),
            PresetChip("overhead", String(
                localized: "camera.preset.overhead",
                defaultValue: "overhead")),
            PresetChip("Dutch tilt", String(localized: "camera.preset.dutch",
                                            defaultValue: "Dutch tilt"))]),
         PresetRow(title: String(localized: "camera.preset.motion",
                                 defaultValue: "Motion"), chips: [
            PresetChip("static", String(localized: "camera.preset.static",
                                        defaultValue: "static")),
            PresetChip("track", String(localized: "camera.preset.track",
                                       defaultValue: "track")),
            PresetChip(("dolly in", String(
                            localized: "camera.preset.dolly-in",
                            defaultValue: "dolly in")),
                       ("dolly out", String(
                            localized: "camera.preset.dolly-out",
                            defaultValue: "out"))),
            PresetChip(("zoom in", String(
                            localized: "camera.preset.zoom-in",
                            defaultValue: "zoom in")),
                       ("zoom out", String(
                            localized: "camera.preset.zoom-out",
                            defaultValue: "out"))),
            PresetChip(("pan left", String(
                            localized: "camera.preset.pan-left",
                            defaultValue: "pan left")),
                       ("pan right", String(
                            localized: "camera.preset.pan-right",
                            defaultValue: "right"))),
            PresetChip(("tilt up", String(
                            localized: "camera.preset.tilt-up",
                            defaultValue: "tilt up")),
                       ("tilt down", String(
                            localized: "camera.preset.tilt-down",
                            defaultValue: "down"))),
            PresetChip(("truck left", String(
                            localized: "camera.preset.truck-left",
                            defaultValue: "truck left")),
                       ("truck right", String(
                            localized: "camera.preset.truck-right",
                            defaultValue: "right"))),
            PresetChip(("pedestal up", String(
                            localized: "camera.preset.pedestal-up",
                            defaultValue: "pedestal up")),
                       ("pedestal down", String(
                            localized: "camera.preset.pedestal-down",
                            defaultValue: "down"))),
            PresetChip(("arc left", String(
                            localized: "camera.preset.arc-left",
                            defaultValue: "arc left")),
                       ("arc right", String(
                            localized: "camera.preset.arc-right",
                            defaultValue: "right"))),
            PresetChip(("roll left", String(
                            localized: "camera.preset.roll-left",
                            defaultValue: "roll left")),
                       ("roll right", String(
                            localized: "camera.preset.roll-right",
                            defaultValue: "right")))]),
         PresetRow(title: String(localized: "camera.preset.lens",
                                 defaultValue: "Lens effect"), chips: [
            PresetChip("lens flare", String(localized: "camera.preset.flare",
                                            defaultValue: "flare")),
            PresetChip("halation", String(
                localized: "camera.preset.halation",
                defaultValue: "halation")),
            PresetChip("shallow depth of field", String(
                localized: "camera.preset.shallow",
                defaultValue: "shallow DOF")),
            PresetChip("deep depth of field", String(
                localized: "camera.preset.deep",
                defaultValue: "deep DOF"))]),
         PresetRow(title: String(localized: "camera.preset.focus",
                                 defaultValue: "Focus"), chips: [
            PresetChip("focus reveal", String(
                localized: "camera.preset.focus-reveal",
                defaultValue: "focus reveal")),
            PresetChip("focus fade", String(
                localized: "camera.preset.focus-fade",
                defaultValue: "focus fade")),
            PresetChip("rack focus to the background", String(
                localized: "camera.preset.rack-far",
                defaultValue: "rack far")),
            PresetChip("rack focus to the foreground", String(
                localized: "camera.preset.rack-near",
                defaultValue: "rack near"))])]
    }

    // MARK: The sound's

    static var foley: [PresetRow] {
        [PresetRow(title: String(localized: "foley.preset.steps",
                                 defaultValue: "Steps"), chips: [
            PresetChip("footsteps on stone", String(
                localized: "foley.preset.stone",
                defaultValue: "footsteps on stone")),
            PresetChip("footsteps crunching in snow", String(
                localized: "foley.preset.snow",
                defaultValue: "crunching in snow")),
            PresetChip("footsteps creaking on wood", String(
                localized: "foley.preset.wood",
                defaultValue: "creaking on wood")),
            PresetChip("running steps", String(
                localized: "foley.preset.running",
                defaultValue: "running steps"))]),
         PresetRow(title: String(localized: "foley.preset.body",
                                 defaultValue: "Body"), chips: [
            PresetChip("cloth rustling", String(
                localized: "foley.preset.cloth",
                defaultValue: "cloth rustling")),
            PresetChip("heavy breathing", String(
                localized: "foley.preset.breath",
                defaultValue: "heavy breathing")),
            PresetChip("laughter", String(
                localized: "foley.preset.laughter",
                defaultValue: "laughter")),
            PresetChip("applause", String(
                localized: "foley.preset.applause",
                defaultValue: "applause"))]),
         PresetRow(title: String(localized: "foley.preset.objects",
                                 defaultValue: "Objects"), chips: [
            PresetChip("a door closing", String(
                localized: "foley.preset.door",
                defaultValue: "a door closing")),
            PresetChip("glass breaking", String(
                localized: "foley.preset.glass",
                defaultValue: "glass breaking")),
            PresetChip("water splashing", String(
                localized: "foley.preset.splash",
                defaultValue: "water splashing")),
            PresetChip("an engine starting", String(
                localized: "foley.preset.engine",
                defaultValue: "an engine starting")),
            PresetChip("a deep impact", String(
                localized: "foley.preset.impact",
                defaultValue: "a deep impact"))])]
    }

    static var ambience: [PresetRow] {
        [PresetRow(title: String(localized: "ambience.preset.nature",
                                 defaultValue: "Nature"), chips: [
            PresetChip("soft wind", String(
                localized: "ambience.preset.wind",
                defaultValue: "soft wind")),
            PresetChip("steady rain", String(
                localized: "ambience.preset.rain",
                defaultValue: "steady rain")),
            PresetChip("distant thunder", String(
                localized: "ambience.preset.thunder",
                defaultValue: "distant thunder")),
            PresetChip("birdsong", String(
                localized: "ambience.preset.birds",
                defaultValue: "birdsong")),
            PresetChip("crickets at night", String(
                localized: "ambience.preset.crickets",
                defaultValue: "crickets at night")),
            PresetChip("waves on a shore", String(
                localized: "ambience.preset.waves",
                defaultValue: "waves on a shore"))]),
         PresetRow(title: String(localized: "ambience.preset.places",
                                 defaultValue: "Places"), chips: [
            PresetChip("quiet room tone", String(
                localized: "ambience.preset.room",
                defaultValue: "quiet room tone")),
            PresetChip("city traffic", String(
                localized: "ambience.preset.traffic",
                defaultValue: "city traffic")),
            PresetChip("a murmuring crowd", String(
                localized: "ambience.preset.crowd",
                defaultValue: "a murmuring crowd")),
            PresetChip("a crackling fire", String(
                localized: "ambience.preset.fire",
                defaultValue: "a crackling fire")),
            PresetChip("a low machine hum", String(
                localized: "ambience.preset.hum",
                defaultValue: "a low machine hum"))])]
    }

    static var music: [PresetRow] {
        [PresetRow(title: String(localized: "music.preset.instruments",
                                 defaultValue: "Instruments"), chips: [
            PresetChip("solo piano", String(
                localized: "music.preset.piano",
                defaultValue: "solo piano")),
            PresetChip("sustained strings", String(
                localized: "music.preset.strings",
                defaultValue: "sustained strings")),
            PresetChip("acoustic guitar", String(
                localized: "music.preset.guitar",
                defaultValue: "acoustic guitar")),
            PresetChip("full orchestra", String(
                localized: "music.preset.orchestra",
                defaultValue: "full orchestra")),
            PresetChip("synthesizer pads", String(
                localized: "music.preset.synth",
                defaultValue: "synthesizer pads")),
            PresetChip("deep drums", String(
                localized: "music.preset.drums",
                defaultValue: "deep drums"))]),
         PresetRow(title: String(localized: "music.preset.tempo",
                                 defaultValue: "Tempo"), chips: [
            PresetChip("a slow tempo", String(
                localized: "music.preset.slow", defaultValue: "slow")),
            PresetChip("a moderate tempo", String(
                localized: "music.preset.moderate",
                defaultValue: "moderate")),
            PresetChip("a fast, driving tempo", String(
                localized: "music.preset.fast",
                defaultValue: "fast, driving"))]),
         PresetRow(title: String(localized: "music.preset.dynamics",
                                 defaultValue: "Dynamics"), chips: [
            PresetChip("gradually building", String(
                localized: "music.preset.building",
                defaultValue: "building")),
            PresetChip("swelling to a peak", String(
                localized: "music.preset.swell",
                defaultValue: "swelling to a peak")),
            PresetChip("fading out", String(
                localized: "music.preset.fade",
                defaultValue: "fading out")),
            PresetChip("stopping abruptly", String(
                localized: "music.preset.stop",
                defaultValue: "stopping abruptly"))])]
    }

    // MARK: The lighting's

    static var lighting: [PresetRow] {
        [PresetRow(title: String(localized: "light.preset.setup",
                                 defaultValue: "Setup"), chips: [
            PresetChip("three-point lighting", String(
                localized: "light.preset.three-point",
                defaultValue: "three-point")),
            PresetChip("silhouette", String(
                localized: "light.preset.silhouette",
                defaultValue: "silhouette")),
            PresetChip("split lighting", String(
                localized: "light.preset.split", defaultValue: "split")),
            PresetChip("loop lighting", String(
                localized: "light.preset.loop", defaultValue: "loop")),
            PresetChip("Rembrandt lighting", String(
                localized: "light.preset.rembrandt",
                defaultValue: "Rembrandt")),
            PresetChip("butterfly lighting", String(
                localized: "light.preset.butterfly",
                defaultValue: "butterfly")),
            PresetChip("high-key", String(
                localized: "light.preset.high-key",
                defaultValue: "high-key")),
            PresetChip("low-key", String(
                localized: "light.preset.low-key",
                defaultValue: "low-key"))]),
         PresetRow(title: String(localized: "light.preset.source",
                                 defaultValue: "Source"), chips: [
            PresetChip("direct sunlight", String(
                localized: "light.preset.sunlight",
                defaultValue: "direct sunlight")),
            PresetChip("overcast daylight", String(
                localized: "light.preset.overcast",
                defaultValue: "overcast daylight")),
            PresetChip("golden hour", String(
                localized: "light.preset.golden",
                defaultValue: "golden hour")),
            PresetChip("blue hour", String(
                localized: "light.preset.blue", defaultValue: "blue hour")),
            PresetChip("moonlight", String(
                localized: "light.preset.moon", defaultValue: "moonlight")),
            PresetChip("window light", String(
                localized: "light.preset.window",
                defaultValue: "window light")),
            PresetChip("candlelight", String(
                localized: "light.preset.candle",
                defaultValue: "candlelight")),
            PresetChip("practical light", String(
                localized: "light.preset.practical",
                defaultValue: "practical light"))]),
         PresetRow(title: String(localized: "light.preset.direction",
                                 defaultValue: "Direction"), chips: [
            PresetChip("front light", String(
                localized: "light.preset.front", defaultValue: "front")),
            PresetChip("3/4 light", String(
                localized: "light.preset.three-quarter",
                defaultValue: "3/4")),
            PresetChip("side light", String(
                localized: "light.preset.side", defaultValue: "side")),
            PresetChip("rim light", String(
                localized: "light.preset.rim", defaultValue: "rim")),
            PresetChip("backlight", String(
                localized: "light.preset.back", defaultValue: "back")),
            PresetChip("top light", String(
                localized: "light.preset.top", defaultValue: "top")),
            PresetChip("under light", String(
                localized: "light.preset.under", defaultValue: "under"))]),
         PresetRow(title: String(localized: "light.preset.quality",
                                 defaultValue: "Quality"), chips: [
            PresetChip("hard light", String(
                localized: "light.preset.hard", defaultValue: "hard")),
            PresetChip("soft light", String(
                localized: "light.preset.soft", defaultValue: "soft")),
            PresetChip("diffused light", String(
                localized: "light.preset.diffused",
                defaultValue: "diffused")),
            PresetChip("dappled light", String(
                localized: "light.preset.dappled",
                defaultValue: "dappled"))]),
         PresetRow(title: String(localized: "light.preset.effect",
                                 defaultValue: "Effect"), chips: [
            PresetChip("volumetric light", String(
                localized: "light.preset.volumetric",
                defaultValue: "volumetric")),
            PresetChip("caustics", String(
                localized: "light.preset.caustics",
                defaultValue: "caustics")),
            PresetChip("gobo pattern", String(
                localized: "light.preset.gobo", defaultValue: "gobo"))])]
    }
}

/// Chips laid in lines, as many as fit, the next line under.
struct ChipFlow: Layout {
    var spacing: CGFloat = 6

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews,
                      cache: inout ()) -> CGSize {
        let lines = lay(subviews, width: proposal.width ?? .infinity)
        let w = lines.map(\.width).max() ?? 0
        let h = lines.map(\.height).reduce(0, +)
            + spacing * CGFloat(max(0, lines.count - 1))
        return CGSize(width: w, height: h)
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize,
                       subviews: Subviews, cache: inout ()) {
        var y = bounds.minY
        for line in lay(subviews, width: bounds.width) {
            var x = bounds.minX
            for i in line.items {
                let s = subviews[i].sizeThatFits(.unspecified)
                subviews[i].place(at: CGPoint(x: x, y: y),
                                  proposal: ProposedViewSize(s))
                x += s.width + spacing
            }
            y += line.height + spacing
        }
    }

    private struct Line {
        var items: [Int] = []
        var width: CGFloat = 0
        var height: CGFloat = 0
    }

    private func lay(_ subviews: Subviews, width: CGFloat) -> [Line] {
        var lines: [Line] = []
        var cur = Line()
        for i in subviews.indices {
            let s = subviews[i].sizeThatFits(.unspecified)
            let w = cur.items.isEmpty ? s.width
                                      : cur.width + spacing + s.width
            if !cur.items.isEmpty && w > width {
                lines.append(cur)
                cur = Line()
            }
            cur.width = cur.items.isEmpty ? s.width
                                          : cur.width + spacing + s.width
            cur.height = max(cur.height, s.height)
            cur.items.append(i)
        }
        if !cur.items.isEmpty { lines.append(cur) }
        return lines
    }
}

/// A block's words typed in place: Georgia as the Prompt Editor's,
/// Markdown drawn as it reads (⌘B ⌘I ⌘U, or the tool row's B I U), what
/// it names drawn as a chip -- typed after "@" from a list, as the
/// prompt box's references are -- written back as the typing pauses
/// (each chip its "@[Name]", which the plan stores as its tag).
struct PlanBlockText: NSViewRepresentable {
    enum Mentions { case references, subjects }

    /// The tool row's hold on the text: B / I / U, written now.
    @MainActor
    final class Tools {
        weak var coordinator: Coordinator?
        func format(_ style: MarkdownStyle) {
            coordinator?.format(style)
        }
        func commit() { coordinator?.commitNow() }
        /// Words put in at the caret (a camera preset's): false with no
        /// text view to put them in.
        @discardableResult
        func insert(_ words: String) -> Bool {
            coordinator?.insertWords(words) ?? false
        }
    }

    let planner: PlannerModel
    let blockId: String
    let text: String
    let mentions: Mentions
    let placeholder: String
    var tools: Tools? = nil

    final class TextView: NSTextView {
        var placeholder = ""
        weak var owner: Coordinator?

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

        override func performKeyEquivalent(with e: NSEvent) -> Bool {
            guard window?.firstResponder === self,
                  e.modifierFlags.intersection(.deviceIndependentFlagsMask)
                      == .command else {
                return super.performKeyEquivalent(with: e)
            }
            switch e.charactersIgnoringModifiers {
            case "b": owner?.format(.bold); return true
            case "i": owner?.format(.italic); return true
            case "u": owner?.format(.underline); return true
            default: return super.performKeyEquivalent(with: e)
            }
        }

        override func becomeFirstResponder() -> Bool {
            defer { owner?.repaint() }
            return super.becomeFirstResponder()
        }

        override func resignFirstResponder() -> Bool {
            let ok = super.resignFirstResponder()
            if ok {
                // Painted after the focus has moved: the markers hidden.
                DispatchQueue.main.async { [weak self] in
                    self?.owner?.repaint()
                    self?.owner?.closeAt()
                }
            }
            return ok
        }
    }

    @MainActor
    final class Coordinator: NSObject, NSTextViewDelegate {
        var parent: PlanBlockText
        weak var textView: TextView?
        var shown = ""
        var chipKey = ""
        var pending: Task<Void, Never>?
        var painting = false
        // The "@" list (as the prompt box's).
        var atPicker: NSPopover?
        var atQuery: (range: NSRange, token: String)?
        var atChoices: [RefChoice] = []
        var atNames: [String] = []
        var atDismissed: Int?

        init(_ p: PlanBlockText) { parent = p }

        // MARK: Words

        func textDidChange(_ n: Notification) {
            guard let tv = textView, !painting else { return }
            if !tv.hasMarkedText() { repaint() }
            tv.invalidateIntrinsicContentSize()
            let now = PlanPromptText.words(of: tv.attributedString())
            shown = now
            pending?.cancel()
            pending = Task { @MainActor [weak self] in
                try? await Task.sleep(for: .milliseconds(600))
                guard !Task.isCancelled else { return }
                self?.write(now)
            }
            refreshAt()
        }

        func textViewDidChangeSelection(_ n: Notification) {
            guard let tv = textView, !painting, !tv.hasMarkedText() else {
                return
            }
            repaint()
            refreshAt()
        }

        func write(_ words: String) {
            let stored = parent.planner.stored(words)
            if stored != parent.text {
                parent.planner.edit(["op": "set_block",
                                     "block": parent.blockId,
                                     "text": stored])
            }
        }

        func commitNow() {
            guard let tv = textView else { return }
            pending?.cancel()
            write(PlanPromptText.words(of: tv.attributedString()))
        }

        /// Markdown painted, the caret's paragraph's markers shown.
        func repaint() {
            guard let tv = textView, !tv.hasMarkedText() else { return }
            painting = true
            PromptEditor.paintMarkdown(
                tv, on: true, caret: PromptEditor.caretParagraph(of: tv))
            PromptEditor.styleParagraphs(tv)
            painting = false
        }

        func format(_ style: MarkdownStyle) {
            guard let tv = textView else { return }
            tv.window?.makeFirstResponder(tv)
            tv.toggleMarkdown(style)
            repaint()
        }

        /// Words put in at the caret, in place of a selection: after
        /// other words, a comma between them. Typed as the keyboard
        /// types, so its undo and the write back are typing's.
        func insertWords(_ words: String) -> Bool {
            guard let tv = textView else { return false }
            // No caret placed there (the keyboard elsewhere): at the end.
            let placed = tv.window?.firstResponder === tv
            tv.window?.makeFirstResponder(tv)
            let ns = tv.string as NSString
            var r = tv.selectedRange()
            if !placed || r.location == NSNotFound || r.location > ns.length {
                r = NSRange(location: ns.length, length: 0)
            }
            // The words before the caret, past the spaces there.
            var i = r.location
            while i > 0, ns.character(at: i - 1) == 0x20 { i -= 1 }
            let before = i > 0 ? ns.character(at: i - 1) : 0x0A
            var lead = ""
            if before == 0x2C || before == 0xFF0C {
                // After a comma: a space, unless one is there.
                lead = i < r.location ? "" : " "
            } else if before != 0x0A && before != 0x0D {
                // After words: ", " in place of the spaces there.
                r = NSRange(location: i, length: r.length + r.location - i)
                lead = ", "
            }
            // Words after it: a comma between.
            let end = r.location + r.length
            let after = end < ns.length ? ns.character(at: end) : 0x0A
            let trail = after == 0x0A || after == 0x0D || after == 0x2C
                || after == 0xFF0C ? "" : after == 0x20 ? "," : ", "
            tv.insertText(lead + words + trail, replacementRange: r)
            return true
        }

        // MARK: The "@" list

        /// What can be named: the subjects (an action's, a camera
        /// move's), or the reference row's media (a subject's block).
        func choices() -> [(RefChoice, String)] {
            guard let d = parent.planner.doc else { return [] }
            switch parent.mentions {
            case .subjects:
                return d.subjects.enumerated().map { i, t in
                    let name = parent.planner.subjectName(t)
                    return (RefChoice(
                        id: UUID(), kind: "img", index: i, short: name,
                        name: t.kind == "environment"
                            ? String(localized: "Environment")
                            : String(localized: "Subject"),
                        thumb: nil,
                        itemKind: t.kind == "environment" ? "image"
                                                          : "refmod"),
                            name)
                }
            case .references:
                return d.refs.indices.map { i in
                    let label = d.refLabel(i)
                    let r = d.refs[i]
                    return (RefChoice(
                        id: UUID(),
                        kind: r.kind == "video" ? "vid"
                            : r.kind == "audio" ? "aud" : "img",
                        index: i, short: label,
                        name: parent.planner.app?.asset(id: r.asset)?.name
                            ?? "",
                        thumb: parent.planner.thumb(r.asset),
                        itemKind: r.kind), label)
                }
            }
        }

        func refreshAt() {
            guard let tv = textView, tv.window != nil, tv.isEditable,
                  !tv.hasMarkedText(), tv.selectedRange().length == 0,
                  tv.window?.firstResponder === tv,
                  let q = PromptEditor.Coordinator.atToken(
                      tv.string as NSString,
                      before: tv.selectedRange().location)
            else {
                atDismissed = nil
                closeAt()
                return
            }
            if atDismissed == q.range.location { closeAt(); return }
            atDismissed = nil
            let all = choices()
            let shown = q.token.isEmpty ? all : all.filter {
                $0.0.short.lowercased().hasPrefix(q.token.lowercased())
            }
            guard !shown.isEmpty else { closeAt(); return }
            atQuery = q
            atChoices = shown.map(\.0)
            atNames = shown.map(\.1)
            let lit = atChoices.firstIndex {
                $0.short.caseInsensitiveCompare(q.token) == .orderedSame
            } ?? 0
            let rect = tv.firstRect(location: q.range.location)
            if let pop = atPicker, pop.isShown, let view = atView {
                view.show(atChoices, lit: lit)
                pop.contentSize = view.fitting
                pop.positioningRect = rect
                return
            }
            let view = RefPickerView()
            view.onPick = { [weak self] i in self?.pick(i) }
            view.show(atChoices, lit: lit)
            let c = NSViewController()
            c.view = view
            let pop = NSPopover()
            pop.contentViewController = c
            pop.contentSize = view.fitting
            pop.behavior = .semitransient
            pop.animates = false
            pop.show(relativeTo: rect, of: tv, preferredEdge: .maxY)
            atPicker = pop
            tv.window?.makeFirstResponder(tv)
        }

        var atView: RefPickerView? {
            atPicker?.contentViewController?.view as? RefPickerView
        }

        func closeAt() {
            atQuery = nil
            atChoices = []
            atNames = []
            if atPicker?.isShown == true { atPicker?.close() }
            atPicker = nil
        }

        /// The "@" sequence made the chip of the one picked, and a
        /// space: an edit of its own, ⌘Z giving the sequence back.
        func pick(_ i: Int) {
            guard let tv = textView, let storage = tv.textStorage,
                  let q = atQuery, i < atNames.count,
                  NSMaxRange(q.range) <= storage.length else { return }
            let piece = NSMutableAttributedString(
                attributedString: parent.chip(atNames[i]))
            piece.append(NSAttributedString(
                string: " ", attributes: PlanPromptText.attrs))
            tv.breakUndoCoalescing()
            guard tv.shouldChangeText(in: q.range,
                                      replacementString: piece.string)
            else { return }
            storage.replaceCharacters(in: q.range, with: piece)
            tv.didChangeText()
            tv.undoManager?.setActionName(String(localized: "Insert Mention"))
            tv.setSelectedRange(NSRange(
                location: min(q.range.location + piece.length,
                              storage.length), length: 0))
            tv.breakUndoCoalescing()
            closeAt()
        }

        func textView(_ textView: NSTextView,
                      doCommandBy selector: Selector) -> Bool {
            guard atPicker?.isShown == true, let view = atView else {
                return false
            }
            switch selector {
            case #selector(NSResponder.moveDown(_:)):
                view.move(1)
                return true
            case #selector(NSResponder.moveUp(_:)):
                view.move(-1)
                return true
            case #selector(NSResponder.insertNewline(_:)),
                 #selector(NSResponder.insertTab(_:)):
                pick(view.lit)
                return true
            case #selector(NSResponder.cancelOperation(_:)):
                atDismissed = atQuery?.range.location
                closeAt()
                return true
            default:
                return false
            }
        }
    }

    func makeCoordinator() -> Coordinator { Coordinator(self) }

    func makeNSView(context: Context) -> TextView {
        let tv = TextView()
        let c = context.coordinator
        tv.delegate = c
        tv.owner = c
        c.textView = tv
        tools?.coordinator = c
        tv.isRichText = true
        tv.importsGraphics = false
        tv.allowsUndo = true
        tv.drawsBackground = false
        tv.isVerticallyResizable = true
        tv.isHorizontallyResizable = false
        tv.textContainerInset = NSSize(width: 6, height: 8)
        tv.textContainer?.widthTracksTextView = true
        tv.font = PromptEditor.font
        tv.typingAttributes = PlanPromptText.attrs
        tv.placeholder = placeholder
        return tv
    }

    func updateNSView(_ tv: TextView, context: Context) {
        let c = context.coordinator
        c.parent = self
        tools?.coordinator = c
        tv.placeholder = placeholder
        let names = chipNames()
        let key = names.map { $0 + (thumbFor($0) == nil ? "-" : "+") }
            .joined(separator: ",")
        let words = planner.shown(text)
        let editing = tv.window?.firstResponder === tv
        if (words != c.shown && !editing) || key != c.chipKey {
            c.shown = words
            c.chipKey = key
            c.painting = true
            tv.textStorage?.setAttributedString(rendered(words, names))
            c.painting = false
            c.repaint()
            tv.invalidateIntrinsicContentSize()
        }
    }

    static func dismantleNSView(_ tv: TextView, coordinator: Coordinator) {
        coordinator.closeAt()
        coordinator.commitNow()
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
        return CGSize(width: w, height: max(60, ceil(h)))
    }

    // MARK: Chips

    /// The names a chip is drawn for: each subject's, or each
    /// reference's label.
    private func chipNames() -> [String] {
        guard let d = planner.doc else { return [] }
        switch mentions {
        case .subjects: return d.subjects.map { planner.subjectName($0) }
        case .references: return d.refs.indices.map { d.refLabel($0) }
        }
    }

    private func subjectTint(_ name: String) -> NSColor {
        let track = planner.doc?.subjects.first {
            planner.subjectName($0) == name
        }
        return PlannerTimelineView.color(
            .subject(track?.id ?? ""),
            environment: track?.kind == "environment")
    }

    private func thumbFor(_ name: String) -> CGImage? {
        guard mentions == .references, let d = planner.doc,
              let i = d.refs.indices.first(where: { d.refLabel($0) == name })
        else { return nil }
        return planner.thumb(d.refs[i].asset)
    }

    /// "@[Name]" drawn as its chip.
    func chip(_ name: String) -> NSAttributedString {
        // A subject a label alone, in its track's block colour on the
        // timeline (muted: an environment's, a subject's); a reference its
        // thumbnail beside.
        let image = PromptTextView.refTagChip(
            kind: "img", index: 0, bound: mentions == .references,
            thumb: thumbFor(name),
            label: name,
            tint: mentions == .subjects ? subjectTint(name) : nil)
        let piece = NSMutableAttributedString(
            attachment: PlanNameAttachment(name: "@[\(name)]",
                                           image: image))
        piece.addAttributes(PlanPromptText.attrs,
                            range: NSRange(location: 0, length: 1))
        return piece
    }

    private func rendered(_ words: String, _ names: [String])
        -> NSAttributedString {
        let out = NSMutableAttributedString(string: words,
                                            attributes: PlanPromptText.attrs)
        // Longest first: "@[Image 12]" before "@[Image 1]".
        for name in names.sorted(by: { $0.count > $1.count }) {
            let token = "@[\(name)]"
            var from = 0
            while from < out.length {
                let r = (out.string as NSString).range(
                    of: token, range: NSRange(location: from,
                                              length: out.length - from))
                guard r.location != NSNotFound else { break }
                out.replaceCharacters(in: r, with: chip(name))
                from = r.location + 1
            }
        }
        return out
    }
}

private extension NSTextView {
    /// Where the character at `location` is drawn, in the view.
    func firstRect(location: Int) -> NSRect {
        guard let lm = layoutManager, let tc = textContainer else {
            return .zero
        }
        let n = (string as NSString).length
        let at = min(location, max(0, n - 1))
        guard n > 0 else {
            return NSRect(x: textContainerInset.width, y: 0, width: 1,
                          height: 18)
        }
        let g = lm.glyphRange(forCharacterRange: NSRange(location: at,
                                                         length: 1),
                              actualCharacterRange: nil)
        var r = lm.boundingRect(forGlyphRange: g, in: tc)
        r.origin.x += textContainerOrigin.x
        r.origin.y += textContainerOrigin.y
        return r
    }
}
