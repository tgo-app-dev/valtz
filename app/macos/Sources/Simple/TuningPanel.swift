import SwiftUI

/// Favor's Custom: the model family's acceleration and quality options
/// (core models/tuning.h) at values of one's own. It opens on what the
/// preset Custom started from settles -- the state it changes -- and
/// every change is settled by the core with the rest: HyperFlow takes a
/// LoRA slot (not the Turbo LoRA's) and runs its own 8 steps, VDN's
/// branch replaces Sol-Attn. An option this Mac or install cannot have is
/// shown, off, with why. Weights dropped on it -- .safetensors files or
/// folders -- join one list: the LoRAs (the preset's Turbo LoRA among
/// them; eight run at a time), then the DiT and VAE checkpoints (one of
/// each in place of the model's own).
struct TuningPanel: View {
    /// The groups the panel shows for these options, in its order, by key
    /// -- the intro's tour walks them. The refine's only where the clip
    /// is regenerated.
    static func groupKeys(_ info: TuningInfo, regenerates: Bool = false)
        -> [String] {
        TuningGroup.allCases.filter { g in
            info.options.contains { TuningGroup.of($0) == g }
                && (g != .regenerate || regenerates)
        }.map(\.key)
    }

    /// Whose values: the card's (AppModel), a generate node's.
    var model: any TuningHost
    /// Inside another popover (the Prompt Editor's settings): its rows,
    /// at its width, which that popover scrolls.
    var embedded = false
    @State private var dropTargeted = false
    @State private var contentSize: CGSize = .zero
    /// The project's tunes, read as the panel opens and after a save.
    @State private var tunes: [SavedTune] = []
    /// The popover holding it, which it tells its size.
    @Environment(\.popoverFit) private var fit

    var body: some View {
        if embedded {
            // At least its usual width; wider rows widen the popover
            // (which scrolls) rather than spill out of a fixed one.
            content
                .frame(minWidth: 640, alignment: .leading)
                .modifier(WeightsDrop(model: model, targeted: $dropTargeted))
        } else {
            panel
        }
    }

    private var panel: some View {
        // As large as it is, up to its popover's room -- then it scrolls:
        // the LoRA list can grow, a clip regenerated adds the refine's
        // options, a long name widens the Acceleration pop-up, and a
        // popover larger than the screen is cut off. At 640 points wide
        // at least (it was 640 always: rows wider than that were cut on
        // both sides), as tall as it lays out at that width, 620 at most.
        // The POPOVER takes that size (appKitPopover(fitted:)); the panel
        // fills what it is given. It framed itself at what it measured,
        // which AppKit's popover followed inside its own layout: on macOS
        // 27.2 opening it hung, each frame given asking for another
        // constraints pass, until AppKit raised and Valtz crashed
        // (reported with MiniMax H3 Ref2VA).
        let wide = contentSize.width > (fit?.room.width ?? .infinity)
        return ScrollView(wide ? [.vertical, .horizontal] : .vertical) {
            AtIdealWidth(minWidth: 640) { content }
                .onGeometryChange(for: CGSize.self) { $0.size }
                    action: { s in
                        contentSize = s
                        fit?.fit(CGSize(width: s.width,
                                        height: min(s.height, 620)))
                    }
        }
        .scrollBounceBehavior(.basedOnSize)
        .modifier(WeightsDrop(model: model, targeted: $dropTargeted))
    }

    private var content: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack(alignment: .firstTextBaseline) {
                Text(verbatim: Preference.custom.label).font(.headline)
                Text(verbatim: model.tuningTitle)
                    .foregroundStyle(.secondary)
                Spacer()
                tunesMenu
                Menu("Start from") {
                    ForEach(Preference.presets) { p in
                        Button(p.label) { model.resetTuning(to: p) }
                    }
                }
                .menuStyle(.borderlessButton)
                .fixedSize()
                .help("Set every option as a preset has it")
            }
            if let info = model.tuningInfo {
                // Its rows' extent: the intro's group steps mark a group's
                // header and the options under it (TourTargets.find).
                Grid(alignment: .leading, horizontalSpacing: 12,
                     verticalSpacing: 7) {
                    ForEach(TuningGroup.allCases) { g in
                        let opts = info.options.filter {
                            TuningGroup.of($0) == g
                        }
                        // The refine's options while the clip is
                        // regenerated (past 768P, its refiner here).
                        if !opts.isEmpty,
                           g != .regenerate || model.tuningRegenerates {
                            GridRow {
                                Text(g.title)
                                    .font(.caption.weight(.semibold))
                                    .foregroundStyle(.secondary)
                                    .tourTarget("tune.group.\(g.key)")
                                    .gridCellColumns(3)
                                    .padding(.top, g == .steps ? 0 : 6)
                            }
                            if g == .weights {
                                weightRows(info)
                            } else {
                                if g == .regenerate {
                                    regenerateNote
                                }
                                ForEach(opts) { o in optionRow(o, info) }
                            }
                        }
                    }
                }
                .tourTarget("tune.rows")
            } else {
                Text("No options for this model.")
                    .foregroundStyle(.secondary)
            }
        }
        .controlSize(.small)
        .padding(16)
    }

    /// Custom's values saved in the project as a TUNE asset (Assets'
    /// Tunes folder), and those saved before loaded back -- only a tune
    /// of the model these are for; another model's listed, greyed.
    private var tunesMenu: some View {
        Menu("Tunes") {
            Button("Save to Project") {
                if model.saveTune() { tunes = model.savedTunes() }
            }
            .disabled(model.tuningInfo == nil || model.tuningProject == nil)
            let mine = tunes.filter(\.matches)
            let others = tunes.filter { !$0.matches }
            if !mine.isEmpty {
                Section("Load") {
                    ForEach(mine) { t in
                        Button(t.name) { model.loadTune(t) }
                    }
                }
            }
            if !others.isEmpty {
                Section("For other models") {
                    ForEach(others) { t in
                        Button("\(t.name) — \(t.modelName)") {}
                            .disabled(true)
                    }
                }
            }
        }
        .menuStyle(.borderlessButton)
        .fixedSize()
        .help("Save these values in the project as a tune, or load a tune saved for this model")
        .onAppear { tunes = model.savedTunes() }
        .onChange(of: model.tuningModel) { tunes = model.savedTunes() }
    }

    /// What the Regenerate group's options are about: the refine at the
    /// size asked, after the draft -- and where they come from out of
    /// Custom.
    private var regenerateNote: some View {
        GridRow {
            Color.clear.gridCellUnsizedAxes([.horizontal, .vertical])
            Text("The refine at the size asked, after the draft: Open-H3-Regenerate-2K's three steps, its latent upscaler and its decoder. Out of Custom its Sol, Sage and int8 are Favor's preset's, the rest as Settings › Upscaling sets it.")
                .font(.caption)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
                .frame(maxWidth: 480, alignment: .leading)
                .gridCellColumns(2)
        }
    }

    @ViewBuilder
    private func optionRow(_ o: TuningOption, _ info: TuningInfo) -> some View {
        let t = info.tuning
        let block = Self.blocker(o, info)
        GridRow {
            Text(Self.title(o))
                .gridColumnAlignment(.trailing)
                .foregroundStyle(block == nil ? .primary : .secondary)
            Group {
                if o.type == "bool" {
                    Toggle(Self.title(o), isOn: Binding(
                        get: { t.flags[o.key] ?? false },
                        set: { model.setTuning(o.key, flag: $0) }))
                        .labelsHidden()
                        .toggleStyle(.switch)
                } else if o.type == "sigmas" {
                    TuningSigmasField(
                        text: t.schedules[o.key] ?? "", option: o,
                        commit: { model.setTuning(o.key, schedule: $0) })
                } else if o.type == "choice" {
                    Picker(Self.title(o), selection: Binding(
                        get: { t.choices[o.key] ?? o.choices.first ?? "" },
                        set: { model.setTuning(o.key, choice: $0) })) {
                        ForEach(o.choices, id: \.self) { c in
                            Text(Self.choiceLabel(o.key, c)).tag(c)
                                .selectionDisabled(
                                    Self.isWithheld(o, c, t))
                        }
                    }
                    .labelsHidden()
                    .fixedSize()
                } else {
                    TuningNumberField(
                        value: t.numbers[o.key] ?? 0, option: o,
                        schedule: t.schedules[o.key],
                        commit: { model.setTuning(o.key, number: $0) },
                        commitSchedule: {
                            model.setTuning(o.key, schedule: $0)
                        })
                }
            }
            .disabled(block != nil)
            .gridColumnAlignment(.leading)
            let clash = o.type == "sigmas" ? Self.sigmasClash(o, info) : nil
            Text(block ?? clash ?? o.declaredNote
                 ?? (o.type == "choice" ? Self.choiceNote(o, info)
                     : o.type == "sigmas" ? Self.sigmasNote(o, info)
                     : Self.note(o)))
                .font(.caption)
                .foregroundStyle(clash == nil ? .secondary : Color.red)
                .fixedSize(horizontal: false, vertical: true)
                .frame(maxWidth: 340, alignment: .leading)
        }
        .help(o.declaredHelp ?? Self.help(o))
    }

    /// The weights, one list numbered through: the LoRAs, a row each --
    /// { its on box and number, its strength, its name, remove } -- two
    /// on at a time (one with HyperFlow, which takes the other slot);
    /// then the DiT and VAE checkpoints, their part where a LoRA's
    /// strength is, one of each on in place of the model's own. The name
    /// comes last, where a long one only takes the room left; then how to
    /// add more.
    @ViewBuilder
    private func weightRows(_ info: TuningInfo) -> some View {
        let loras = info.tuning.loras
        let parts = checkpointEntries(info.tuning)
        if let fast = info.loraOption?.fast, !fast.isEmpty {
            fastRow(fast, info)
        }
        ForEach(Array(loras.enumerated()), id: \.element.id) { n, l in
            loraRow(n + 1, l, info)
        }
        ForEach(Array(parts.enumerated()), id: \.element.id) { n, e in
            checkpointRow(loras.count + n + 1, e)
        }
        // MiniMax H3's DIALS: a constant strength each, or a schedule
        // over the clip's time.
        if let o = info.options.first(where: { $0.key == "dials" }) {
            ForEach(info.tuning.dials) { d in
                dialRows(d, curves: o.curves)
            }
        }
        GridRow {
            Color.clear.gridCellUnsizedAxes([.horizontal, .vertical])
            Text(info.options.contains(where: { $0.key == "dials" })
                 ? "Drop LoRA, DiT or VAE weights, or a Dial, on this panel: .safetensors files or folders, or a Draw Things .ckpt of a DiT."
                 : "Drop LoRA, DiT or VAE weights on this panel: .safetensors files or folders, or a Draw Things .ckpt of a DiT.")
                .font(.caption)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
                .gridCellColumns(2)
        }
    }

    /// The quick pick of the model's ACCELERATION LoRAs -- its few-step
    /// adapters as Capabilities lists them, not HyperFlow's, Pika H3
    /// Flex's or TaoMate's
    /// (their own switches) -- or none: the one picked goes into the list
    /// on, with its own steps and shifts. One not downloaded is listed,
    /// not offered.
    private func fastRow(_ fast: [FastLoRA], _ info: TuningInfo) -> some View {
        let on = Set(info.tuning.loras.filter(\.on).map(\.path))
        let current = fast.first { $0.installed && on.contains($0.path) }
        return GridRow {
            Text("Acceleration")
                .gridColumnAlignment(.trailing)
            Picker("Acceleration", selection: Binding(
                get: { current?.id ?? "" },
                set: { model.setFastLoRA($0.isEmpty ? nil : $0) })) {
                Text("None").tag("")
                Divider()
                ForEach(fast) { f in
                    Text(f.installed
                         ? f.name
                         : String(localized: "\(f.name) — not downloaded"))
                        .tag(f.id)
                        .selectionDisabled(!f.installed)
                }
            }
            .labelsHidden()
            .fixedSize()
            .gridColumnAlignment(.leading)
            Text(current.map { f in
                String(localized: "\(String(f.steps)) steps, its own shifts")
            } ?? String(localized: "The model's own steps"))
                .font(.caption)
                .foregroundStyle(.secondary)
                .frame(maxWidth: 340, alignment: .leading)
        }
        .help("A few-step LoRA distilled from the model: picked, it runs at the steps and shifts it was made for. HyperFlow, Pika H3 Flex and TaoMate have switches of their own.")
    }

    /// A DiT or VAE checkpoint, as its part's list holds it.
    private struct PartEntry: Identifiable {
        let list: String  // "dits" | "vaes"
        let checkpoint: TuningCheckpoint
        var id: String { list + ":" + checkpoint.path }
    }

    private func checkpointEntries(_ t: Tuning) -> [PartEntry] {
        ["dits", "vaes"].flatMap { list in
            (t.checkpoints[list] ?? []).map {
                PartEntry(list: list, checkpoint: $0)
            }
        }
    }

    private func loraRow(_ number: Int, _ l: TuningLoRA,
                         _ info: TuningInfo) -> some View {
        let turbo = l.path == info.turboLoRA
        let blocked = turbo && (info.tuning.flags["hyperflow"] == true ||
                                info.tuning.flags["pika_flex"] == true ||
                                info.tuning.flags["pi_h3"] == true ||
                                info.tuning.flags["ultraframe"] == true ||
                                info.tuning.flags["hyperflow_flash"] == true ||
                                info.tuning.flags["taomate"] == true)
        return weightRow(
            number: number, name: info.name(l), path: l.path,
            on: Binding(get: { l.on },
                        set: { model.setLoRA(l.path, on: $0) }),
            missing: l.missing, blocked: blocked,
            onHelp: blocked ? (info.tuning.flags["taomate"] == true
                                   ? String(localized: "TaoMate runs in its place")
                                   : info.tuning.flags["pika_flex"] == true
                                   ? String(localized: "Pika H3 Flex runs in its place")
                                   : info.tuning.flags["pi_h3"] == true
                                   ? String(localized: "pi-H3 runs in its place")
                                   : info.tuning.flags["ultraframe"] == true
                                   ? String(localized: "DWD UltraFrame runs in its place")
                                   : info.tuning.flags["hyperflow_flash"] == true
                                   ? String(localized: "HyperFlow H3 Flash runs in its place")
                                   : String(localized: "HyperFlow runs in its place"))
                            : String(localized: "Eight LoRAs run at a time"),
            fast: turbo,
            remove: { model.removeLoRA(l.path) }) {
            TuningNumberField(value: l.scale, option: Self.strength) {
                model.setLoRA(l.path, scale: $0)
            }
            .help("Strength")
        }
    }

    private func checkpointRow(_ number: Int, _ e: PartEntry) -> some View {
        let c = e.checkpoint
        return weightRow(
            number: number, name: c.name, path: c.path,
            on: Binding(get: { c.on },
                        set: { model.setCheckpoint(e.list, c.path, on: $0) }),
            missing: c.missing, blocked: false,
            onHelp: String(localized: "Runs in place of the model's own (one at a time)"),
            fast: false,
            remove: { model.removeCheckpoint(e.list, c.path) }) {
            Text(verbatim: e.list == "dits" ? "DiT" : "VAE")
                .font(.caption.weight(.medium))
                .foregroundStyle(.secondary)
                .padding(.horizontal, 6)
                .padding(.vertical, 1)
                .background(.quaternary, in: Capsule())
        }
    }

    /// A DIAL's rows: { its on box, Constant | Schedule, its name, remove },
    /// then its strength -- a slider from -3 to 3 (its two sides' words at
    /// its ends) -- or its schedule over the clip (DialCurveEditor).
    @ViewBuilder
    private func dialRows(_ d: TuningDial, curves: Bool) -> some View {
        GridRow {
            Toggle(d.name, isOn: Binding(
                get: { d.on && !d.missing },
                set: { on in model.setDial(d.path) { $0.on = on } }))
                .labelsHidden()
                .toggleStyle(.checkbox)
                .disabled(d.missing)
                .help("Steer the clip with this Dial")
                .gridColumnAlignment(.trailing)
            if curves {
                Picker("", selection: Binding(
                    get: { d.scheduled },
                    set: { on in
                        model.setDial(d.path) {
                            $0.points = on
                                ? [[0, $0.strength], [1, $0.strength]] : []
                        }
                    })) {
                    Text("Constant").tag(false)
                    Text("Schedule").tag(true)
                }
                .labelsHidden()
                .pickerStyle(.segmented)
                .fixedSize()
                .help("A strength for the whole clip, or a strength that changes over the clip's time")
            } else {
                Text("Constant").foregroundStyle(.secondary)
                    .help("A picture is one frame: a Dial runs at one strength")
            }
            HStack(spacing: 6) {
                Image(systemName: "dial.medium")
                    .foregroundStyle(.secondary)
                Text(verbatim: d.name)
                    .lineLimit(1)
                    .truncationMode(.middle)
                    .foregroundStyle(d.missing ? .secondary : .primary)
                    .strikethrough(d.missing)
                    .help(d.missing ? String(localized: "File not found: \(d.path)")
                          : [d.about, d.notes].filter { !$0.isEmpty }
                              .joined(separator: "\n\n"))
                if d.missing {
                    Text("Not found")
                        .font(.caption.weight(.semibold))
                        .foregroundStyle(.red)
                }
                Spacer(minLength: 0)
                Button {
                    model.removeDial(d.path)
                } label: {
                    Image(systemName: "minus.circle")
                }
                .buttonStyle(.borderless)
                .help("Take this Dial off the list")
            }
        }
        GridRow {
            Color.clear.gridCellUnsizedAxes([.horizontal, .vertical])
            Group {
                if d.scheduled {
                    DialCurveEditor(points: d.points, negative: d.negative,
                                    positive: d.positive) { pts in
                        model.setDial(d.path) { $0.points = pts }
                    }
                } else {
                    VStack(alignment: .leading, spacing: 2) {
                        HStack(spacing: 8) {
                            Slider(value: Binding(
                                get: { d.strength },
                                set: { v in
                                    model.setDial(d.path) {
                                        $0.strength = (v * 20).rounded() / 20
                                    }
                                }), in: DialCurveEditor.range)
                            Text(verbatim: String(format: "%+.2f", d.strength))
                                .monospacedDigit()
                                .frame(width: 40, alignment: .trailing)
                        }
                        HStack {
                            Text(verbatim: d.negative.isEmpty ? "−3"
                                 : "−3 · \(d.negative)")
                            Spacer()
                            Text(verbatim: d.positive.isEmpty ? "+3"
                                 : "\(d.positive) · +3")
                        }
                        .font(.caption2)
                        .foregroundStyle(.secondary)
                        .lineLimit(1)
                    }
                }
            }
            .disabled(!d.on || d.missing)
            .gridCellColumns(2)
        }
    }

    /// One row of the weights list: { its on box and number, `part`, its
    /// name, remove }.
    private func weightRow<Part: View>(
        number: Int, name: String, path: String, on: Binding<Bool>,
        missing: Bool, blocked: Bool, onHelp: String, fast: Bool,
        remove: @escaping () -> Void,
        @ViewBuilder part: () -> Part
    ) -> some View {
        GridRow {
            HStack(spacing: 6) {
                Toggle(name, isOn: on)
                    .labelsHidden()
                    .toggleStyle(.checkbox)
                    .disabled(missing || blocked)
                    .help(onHelp)
                Text(verbatim: String(number)).monospacedDigit()
            }
            .gridColumnAlignment(.trailing)
            part()
                .gridColumnAlignment(.leading)
            HStack(spacing: 6) {
                if fast {
                    Image(systemName: "hare")
                        .foregroundStyle(.secondary)
                        .help("The model's few-step LoRA: turned on or off, the steps are its preset's")
                }
                Text(verbatim: name)
                    .lineLimit(1)
                    .truncationMode(.middle)
                    .foregroundStyle(missing ? .secondary : .primary)
                    .strikethrough(missing)
                    .help(missing
                          ? String(localized: "File not found: \(path)")
                          : path)
                // Its file moved or deleted: said on the row, not only in
                // its tooltip; Start leaves it out and says so. Kept on
                // as it was, it runs again once the file is back; (-)
                // takes it off the list.
                if missing {
                    Text("Not found")
                        .font(.caption.weight(.semibold))
                        .foregroundStyle(.red)
                        .padding(.horizontal, 6)
                        .padding(.vertical, 1)
                        .background(Color.red.opacity(0.14), in: Capsule())
                        .fixedSize()
                        .help(String(localized: "File not found: \(path)"))
                }
                Spacer(minLength: 0)
                Button(action: remove) {
                    Image(systemName: "minus.circle")
                }
                .buttonStyle(.borderless)
                .help("Remove from the list")
            }
            .frame(maxWidth: 340, alignment: .leading)
        }
    }

    /// A LoRA's strength, as the number field takes it: negative takes
    /// the adapter's change away (a slider LoRA the other way).
    private static let strength = TuningOption([
        "key": "strength", "type": "real", "available": true,
        "min": -2.0, "max": 2.0, "step": 0.05,
    ])

    /// Why `o` cannot be changed now, or nil when it can: this Mac or
    /// install cannot have it, a choice in force sets it (the ANE's int8
    /// the int8 tier), another option on has taken its place, fixed it,
    /// or it refines one that is off. Settings › Upscaling's too.
    static func blocker(_ o: TuningOption, _ info: TuningInfo) -> String? {
        if !o.available { return why(o.why) }
        let t = info.tuning
        if let by = info.setBy[o.key], by.hasSuffix("sigmas") {
            let name = label(by)
            if o.key == "steps" {
                return String(localized: "Set by \(name): one step a sigma")
            }
            // H3's audio given no sigmas of its own follows the video's
            // through both shifts: the video's still maps them.
            if o.key == "video_shift",
               (t.schedules["audio_sigmas"] ?? "").isEmpty {
                return String(localized: "\(name) set the video's; it maps them to the audio's")
            }
            return String(localized: "Unused: \(name) set the schedule")
        }
        if let by = info.setBy[o.key] {
            let name = info.options.first { $0.key == by }
                .map(title) ?? label(by)
            let value = choiceLabel(by, t.choices[by] ?? "")
            return String(localized: "Follows \(name): \(value)")
        }
        for other in info.options where t.flags[other.key] == true {
            if other.excludes.contains(o.key) {
                return String(localized: "Replaced by \(title(other))")
            }
            if o.key == "steps", let n = other.fixedSteps {
                let steps = String(n)
                return String(localized: "\(title(other)) runs its own \(steps)")
            }
            // Any other value it decides (TaoMate's shifts), shown as set.
            if o.key != "steps", let v = other.fixes[o.key] {
                let value = v == v.rounded() ? String(Int(v)) : String(v)
                return String(localized: "\(title(other)) sets it to \(value)")
            }
        }
        if let needs = o.needs, t.flags[needs] != true {
            let name = info.options.first { $0.key == needs }
                .map(title) ?? label(needs)
            return String(localized: "With \(name) on")
        }
        return nil
    }

    /// A choice's value a switch on withholds now (the int8 tier's Fast
    /// while ANE FFN is on): listed, not to be picked.
    static func isWithheld(_ o: TuningOption, _ value: String,
                           _ t: Tuning) -> Bool {
        o.withheld.contains { t.flags[$0.key] == true
                              && $0.value.contains(value) }
    }

    /// The note beside a choice: its value's -- or, while it sets
    /// others (the int8 tier the ANE's int8), that it does.
    static func choiceNote(_ o: TuningOption, _ info: TuningInfo) -> String {
        if info.setBy.values.contains(o.key) {
            return String(localized: "The Neural Engine's int8 runs it too")
        }
        return choiceNote(o.key, info.tuning.choices[o.key] ?? "")
    }

    /// What an option goes by: an extension's own text, else Valtz's.
    /// Valtz's own words where it knows the key -- an option a built-in
    /// model declares in the catalog too (an upscaler's colour fix) --
    /// else the declaring manifest's.
    static func title(_ o: TuningOption) -> String {
        let own = label(o.key)
        return own != o.key ? own : (o.declaredLabel ?? own)
    }

    static func label(_ key: String) -> String {
        switch own(key) {
        case "steps": String(localized: "Steps")
        case "hyperflow": String(localized: "HyperFlow")
        case "pika_flex": String(localized: "Pika H3 Flex")
        case "pi_h3": String(localized: "pi-H3")
        case "pi_h3_steps": String(localized: "pi-H3 steps")
        case "pi_h3_vae": String(localized: "Decode with the VAE")
        case "ultraframe": String(localized: "DWD UltraFrame")
        case "ultraframe_mode": String(localized: "UltraFrame mode")
        case "hyperflow_flash": String(localized: "HyperFlow H3 Flash")
        case "hyperflow_flash_steps": String(localized: "Flash steps")
        case "taomate": String(localized: "TaoMate")
        case "taomate_lora": String(localized: "As a LoRA only")
        case "vdn": String(localized: "VDN branch")
        case "vdn_range": String(localized: "VDN softmax range")
        case "sol_attn": String(localized: "Sol-Attn")
        case "sol_threshold": String(localized: "Sol flavour")
        case "sol_tau": String(localized: "Sol threshold")
        case "sage_attn": String(localized: "SageAttention")
        case "sage_pv8": String(localized: "int8 P·V")
        case "sage_pv8_all_rows": String(localized: "Prompt and sound rows too")
        case "i8_gemm": String(localized: "int8 GEMM")
        case "i8_gemm_tier": String(localized: "int8 tier")
        case "vae_i8_gemm": String(localized: "VAE int8")
        case "vae_i8_gemm_tier": String(localized: "VAE int8 tier")
        case "ane_ffn": String(localized: "ANE FFN")
        case "ane_qkv": String(localized: "ANE QKV")
        case "ane_int8": String(localized: "ANE int8")
        case "ane_int8_tier": String(localized: "ANE int8 tier")
        case "motion_cache": String(localized: "MotionCache")
        case "preview": String(localized: "Live preview")
        case "video_shift": String(localized: "Video shift")
        case "audio_shift": String(localized: "Audio shift")
        case "shift": String(localized: "Shift")
        case "sampler": String(localized: "Sampler")
        case "sigmas": String(localized: "Sigmas")
        case "video_sigmas": String(localized: "Video sigmas")
        case "audio_sigmas": String(localized: "Audio sigmas")
        case "color_fix": String(localized: "Colour fix")
        case "guidance_scale": String(localized: "Guidance")
        case "fast_decoder": String(localized: "Fast decoder")
        case "refine_start": String(localized: "Refine")
        case "tiles": String(localized: "Tiles")
        case "tile_overlap": String(localized: "Tile overlap")
        case "flow_scale": String(localized: "Flow scale")
        case "scene_threshold": String(localized: "Scene cut")
        case "generate_at": String(localized: "Generate at")
        case "read_at": String(localized: "Read at")
        case "window": String(localized: "Keyframe window")
        case "model_scale": String(localized: "Model scale")
        case "creativity": String(localized: "Creativity")
        case "controlnet_scale": String(localized: "ControlNet strength")
        default: key
        }
    }

    /// The short note beside an option that can be changed -- a
    /// schedule's saying it takes one.
    static func note(_ o: TuningOption) -> String {
        // VOSR's colour fix is a choice (FlashVSR's a switch).
        if o.key == "color_fix", o.type == "choice" {
            return String(localized: "The restored picture's colour, as the picture it restored")
        }
        guard o.schedule else { return note(o.key) }
        switch own(o.key) {
        case "sol_tau":
            return String(localized: "Higher keeps fewer blocks; a list sets each step's")
        case "vdn_range":
            return String(localized: "Chunks either side kept exact; a list sets each step's")
        default:
            return note(o.key)
        }
    }

    /// ...and its help.
    static func help(_ o: TuningOption) -> String {
        if o.key == "color_fix", o.type == "choice" {
            return String(localized: "VOSR 2.0's release corrects what it restored against the picture it restored. Wavelet, its default, keeps the restored detail and takes the low frequencies — a soft blur of the picture — from the original, so colours and tones stay as they were. AdaIN moves each colour channel's mean and spread to the original's. None hands back the restorer's own colours, which can drift.")
        }
        guard o.schedule else { return help(o.key) }
        switch own(o.key) {
        case "sol_tau":
            return help(o.key) + " " + String(localized: "A list sets it step by step: 1.0, 1.5, 1.75 runs the first denoising step at 1.0, the second at 1.5, the third and any after at 1.75 (the last value is kept). Separate the values with commas; write decimals with a point. Later steps carry less noise, so they can keep fewer blocks for the same error.")
        case "vdn_range":
            return help(o.key) + " " + String(localized: "A list sets it step by step: 2, 1, 1 runs the first denoising step with 2 chunks either side, the second and any after with 1 (the last value is kept). Separate whole numbers with commas. The first steps decide the clip's layout and motion; later ones carry less noise and can hand more to the linear half.")
        default:
            return help(o.key)
        }
    }

    static func note(_ key: String) -> String {
        switch own(key) {
        case "steps": String(localized: "Denoising steps")
        case "hyperflow": String(localized: "8-step flow-map adapter; each step ~9% slower")
        case "pika_flex": String(localized: "Pika Labs' 6-step adapter, on its own schedule")
        case "pi_h3": String(localized: "pi-Flow's 2- or 4-step adapter, over the pruned DiT")
        case "pi_h3_steps": String(localized: "Four, or two for a draft")
        case "pi_h3_vae": String(localized: "Off: DWD, its pixel head makes the frames (recommended)")
        case "ultraframe": String(localized: "A draft, enlarged, then refined at the size; no VAE decoder")
        case "ultraframe_mode": String(localized: "Fast 2 + 1 steps, Cinema 3 + 1, Draft 1 + 1")
        case "hyperflow_flash": String(localized: "Video Rebirth's compressed few-step DiT")
        case "hyperflow_flash_steps": String(localized: "Six, four for speed, eight for quality")
        case "taomate": String(localized: "3-step streaming method; its cache on disk")
        case "taomate_lora": String(localized: "Its adapter for 3 steps; no streaming, no cache")
        case "vdn": String(localized: "Linear attention for long, large clips")
        case "vdn_range": String(localized: "Chunks either side kept exact; the rest linear")
        case "sol_attn": String(localized: "Attends only the key blocks that matter")
        case "sol_tau": String(localized: "Higher keeps fewer blocks: faster, less exact")
        case "sage_attn": String(localized: "int8 QK in attention, about 1.2× (M5)")
        case "sage_pv8": String(localized: "Its P·V in int8 too: attention about 1.18×")
        case "sage_pv8_all_rows": String(localized: "int8 P·V on the prompt's and soundtrack's rows as well")
        case "i8_gemm": String(localized: "int8 block matrix products, about 2×")
        case "vae_i8_gemm": String(localized: "int8 convolutions in the VAE, its decode 1.15-1.26×")
        case "ane_ffn": String(localized: "Feed-forward on the Neural Engine, beside the GPU")
        case "ane_qkv": String(localized: "q|k|v projection on the Neural Engine too")
        case "ane_int8": String(localized: "The Neural Engine's modules in int8: faster, lossy")
        case "motion_cache": String(localized: "Reuses steps it can predict (16+ steps)")
        case "preview": String(localized: "The result as it forms, each step")
        case "video_shift": String(localized: "Sigma shift of the video schedule")
        case "audio_shift": String(localized: "Sigma shift of the audio schedule")
        case "shift": String(localized: "Time shift of the noise schedule")
        case "sampler": String(localized: "How each step's prediction moves the result")
        case "sigmas", "video_sigmas": String(localized: "Each step's noise, falling to 0, in place of the shift's schedule")
        case "audio_sigmas": String(localized: "Empty: the video's, through the two shifts")
        case "tiles": String(localized: "Restored in tiles at the size it was trained at, or at once")
        case "tile_overlap": String(localized: "Pixels neighbouring tiles share, blended")
        case "color_fix": String(localized: "Each frame's colour kept to its source's")
        case "scene_threshold": String(localized: "Frames less alike than this are a cut: not blended")
        case "guidance_scale": String(localized: "How closely it follows the prompt (CFG)")
        case "fast_decoder": String(localized: "The release's own decoder: about 3.6× faster, lossy")
        case "generate_at": String(localized: "Where a size under 4 megapixels is made")
        case "read_at": String(localized: "What it reads: it makes exactly four times that")
        case "window": String(localized: "A keyframe every this many frames, less one")
        case "model_scale": String(localized: "At 2x or less: the 2x model, or the 4x fitted down")
        case "creativity": String(localized: "0 faithful to the picture ... 8 invents the most detail")
        case "controlnet_scale": String(localized: "How closely a clip follows its control clip")
        default: ""
        }
    }

    static func help(_ key: String) -> String {
        switch own(key) {
        case "hyperflow": String(localized: "Video Rebirth's flow-map adapter brings its own 8-step grid. It takes a LoRA slot, in place of the Turbo LoRA; keep the shifts at 12 and 3, which it was trained at.")
        case "pi_h3": String(localized: "Lakonik's pi-H3: pi-Flow v2 distillations of MiniMax H3 FL2VA into four or two steps, for a clip from words, a first frame, a last frame or both, with its soundtrack. Each is an adapter trained on Comfy-Org's PRUNED FL2VA DiT, which runs in place of FL2VA's own (21 GB at int8; its text encoder and VAEs are FL2VA's). Its steps, its grid and its shifts are its own; it takes a LoRA slot in place of the Turbo LoRA, and HyperFlow, Pika H3 Flex, TaoMate, VDN and MotionCache are off with it. Split with a paired Mac where both Macs' vpipe does it. No Favor preset turns it on.")
        case "ultraframe": String(localized: "Relic Studios' DWD UltraFrame: an adapter of MiniMax H3 Ref2VA that makes a clip in two stages -- a draft at about half the size on the first steps of its grid, its latent enlarged by Alissonerdx's LMS latent upscaler, then refined at the size asked on the rest, its soundtrack carried and denoised again -- the last step's features decoded straight to frames by its pixel head, no VAE decoder. The release's recipe is 768 × 1344 to 1440 × 2560. From words or references. It runs on Comfy-Org's PRUNED Ref2VA DiT (21 GB at int8; its text encoder and VAEs are Ref2VA's); its steps, grid and shifts are its own; it takes a LoRA slot in place of the Turbo LoRA, and HyperFlow, Pika H3 Flex, TaoMate, VDN and MotionCache are off with it. Not for a clip continued, never split with a paired Mac; past 768P no refiner runs after it. On an M5, Fast's int8 Per Token tier runs its int8 base as stored. The adapter is under the AGPL-3.0. No Favor preset turns it on.")
        case "ultraframe_mode": String(localized: "The release's three modes: Fast (two draft steps and one refine, the default), Cinema (three and one) and Draft (one and one).")
        case "pi_h3_steps": String(localized: "Four steps, or two -- each its own adapter, a download of its own. The release finds four the better clip; two is a quick draft.")
        case "pi_h3_vae": String(localized: "Off -- the release's recommendation -- pi-H3's DWD adapter runs (Decoding Without a Decoder): at the last step the DiT's features become the frames through the adapter's own pixel head, and the video VAE is never loaded, a lighter decode (3.1 GB against 5.8 at 832 × 480 × 73); a clip past 768P is then made at its size in one pass (there is no latent to regenerate) and keeps no latents. On, its VAE-decoded adapter runs and the clip is decoded as usual.")
        case "hyperflow_flash": String(localized: "Video Rebirth's HyperFlow H3 Flash: MiniMax H3 compressed to a 14B DiT -- three blocks left out, low-rank projections, int8 -- and distilled to 4, 6 or 8 steps, each step conditioned on where it lands. Its own DiT (a 16 GB download), the Turbo LoRA off; less than half the memory of the released model. Split with a paired Mac where both Macs' vpipe does it; past 768P made in one pass.")
        case "hyperflow_flash_steps": String(localized: "Its three grids: six (the release's default), four for speed, eight for quality.")
        case "pika_flex": String(localized: "Pika Labs' six-step post-training of MiniMax H3, an adapter for each partition (FL2VA's and Ref2VA's). Its manifest states how it must be sampled: its own grid of six steps at shifts 12 and 3, the clip's estimate put back at the next step's noise with fresh noise each step, which a plain six-step run is not. The steps and shifts are its own; it takes a LoRA slot in place of the Turbo LoRA, and HyperFlow, TaoMate and MotionCache are off with it. A clip that opens or ends on a picture shows that picture to the prompt encoder too, as Pika's release does. Made for 480p and 768p, 5 to 15 seconds; no Favor preset turns it on.")
        case "taomate": String(localized: "TaoMate-H3's streaming method, not a LoRA: the base model writes the soundtrack, then its adapter writes the video in chunks, 3 steps each, against a cache of the chunks before. It takes a LoRA slot in place of the Turbo LoRA. Words to a clip only, made in whole 5-second requests. That cache is kept on disk (in 8 bits with int8 GEMM) and read back a block at a time. An alternative to the Turbo LoRA: no Favor preset turns it on.")
        case "taomate_lora": String(localized: "TaoMate-H3's adapter run as an ordinary LoRA: 3 steps over the whole clip, at the shifts TaoMate's own schedule uses (video 12, audio 3). No soundtrack pass by the base model, no chunks and no cache, so no disk traffic, and a clip may open on a picture. Not the method the adapter was trained for: judge its results by eye.")
        case "vdn": String(localized: "VideoDeltaNet: a windowed softmax over nearby frames plus a linear recurrence over the rest, a second checkpoint beside the model. Its advantage grows with the clip's length and size; it replaces Sol-Attn.")
        case "vdn_range": String(localized: "How far VDN's softmax half reaches: the query's chunk of 5 latent frames (about 0.7 s of video) and this many chunks either side; the linear half carries every frame beyond. Wider is more of the original attention, more exact and slower; a window over the whole clip turns the linear half off. Narrower hands more to the linear half. The branch was trained at 1, so another value is outside its training: judge the results by eye.")
        case "sol_attn": String(localized: "Training-free sparse attention: key blocks a cheap proxy scores low are folded in as their centroid. Saves about a quarter to a third of the denoise on a long clip.")
        case "sol_tau": String(localized: "In standard deviations of the routing score's spread. 1.0 is the published setting.")
        case "sigmas", "video_sigmas", "audio_sigmas": String(localized: "The schedule AS RUN: the noise level each step starts from, from at most 1 falling to 0, as ComfyUI's SIGMAS list -- paste one as it is, brackets and all. It replaces the schedule the steps and the shift make, so the shift is unused, and it sets the steps: one a sigma, the final 0 aside (added when it is not written). Empty: the model's own schedule. MiniMax H3 takes the video's and the audio's apart; given only the video's, the audio's follow them through the two shifts, as ComfyUI maps them. Given both, give them as many sigmas. Under TaoMate's method neither is read. A few-step or turbo model was distilled on its own schedule: another is an experiment, judged by eye.")
        case "sampler": String(localized: "The integrator: how the model's prediction at each step moves the picture or clip toward the next. The Model's Own runs Euler, or the step a few-step adapter was distilled with (Pika H3 Flex's re-noising). Euler is first order. Heun and DPM++ SDE take two forwards a step: about twice the time. DPM++ 2M and Res Multistep are second order off the step before, one forward a step. LCM (Re-noising) takes the clean estimate at each step and adds fresh noise to the next: made for few-step and turbo models, softer on others. A turbo model was distilled with Euler, so another sampler there is an experiment: judge it by eye. MiniMax H3 runs Euler, LCM and Res Multistep; under HyperFlow or HyperFlow H3 Flash only Euler, and pi-H3 and TaoMate step by their own. Res Multistep wants many steps: at a few-step LoRA's 4 a clip breaks up into blocks.")
        case "sol_threshold": String(localized: "How Sol-Attn estimates the spread of a block's routing scores, which its threshold counts in. Diagonal reads the key blocks' variance channel by channel, as Sol has run in Valtz until now. Exact reads their full covariance, as the published Sol-Attn does (Open-H3-Regenerate-2K's own refine runs it): about 5-10% less error at the same share of blocks kept. The two keep different shares at one threshold, so a threshold chosen for one does not carry over to the other.")
        case "sage_attn": String(localized: "SageAttention computes QK in int8 with exact key smoothing. Needs the M5's matrix cores.")
        case "sage_pv8": String(localized: "Runs attention's second product, P·V, in int8 as well: the product is kept in 32-bit integers across the key blocks, the probabilities on an 8-bit grid. For a clip, the first quarter of the steps keep SageAttention alone; a picture runs it on every step. On an M5 Ultra, a 1344×768 clip of 362 frames denoised about 8% sooner than with SageAttention alone (its attention 1.18×). Needs SageAttention; off in every Favor preset.")
        case "sage_pv8_all_rows": String(localized: "With int8 P·V on, a clip's prompt and soundtrack rows, under 1% of its rows, keep SageAttention alone unless this is on.")
        case "i8_gemm": String(localized: "Dynamic int8 for the block's large matrix products, at int8 quality. Needs the M5's matrix cores.")
        case "i8_gemm_tier": String(localized: "Which int8 matrix product runs with int8 GEMM on. Accurate quantizes the weights and the activations in groups of 64 at every call. Fast keeps the block's weights as int8 in groups of 512, each group turned by a Hadamard rotation on both sides so that one large channel does not set its scale. Per Token gives each weight row and each token one scale across the whole product, after a rotation in blocks of 256: the fastest (Qwen-Image 2.1 on an M5: 1.4-1.7× Accurate). Per Token, Unrotated skips the rotation: a little faster again, its pictures further from the bf16 model's. Faster down the list, less exact. A full-precision model's blocks take it only while kept in memory: those it streams, on a smaller Mac, stay Accurate (an 8-bit compressed copy's take it either way). With ANE FFN on, Fast is not offered, the Neural Engine having no int8 of its groups, and Per Token or Per Token, Unrotated sets the Neural Engine's int8 to the same tier.")
        case "vae_i8_gemm": String(localized: "Runs the VAE's 3×3 convolutions and its attention's matrix products in int8 on the M5's matrix cores: the decode that makes the picture, and the encode of an edit's pictures. Each channel of a convolution's input gets a scale of its own. On an M5 Pro, a 1024×1024 picture decodes about 0.15-0.26 s sooner, 50-60 dB from the full-precision decode. Off in every Favor preset: the VAE is the last step before the pixels, with nothing after it to absorb an error.")
        case "vae_i8_gemm_tier": String(localized: "Which of the VAE's convolutions run in int8 with VAE int8 on. Accurate takes those inside its residual blocks, whose inputs are normalized: about 1.15× the decode. Fast takes every 3×3 convolution, the upsampling ones too: about 1.26×, a little further from the full-precision picture.")
        case "ane_ffn": String(localized: "Runs each block's feed-forward on the Apple Neural Engine at the same time as the GPU, its rows split between the two (fp16). Most worthwhile where the GPU has no int8 path (M4); the plan decides whether its module fits.")
        case "ane_qkv": String(localized: "Adds the block's q|k|v projection to the Neural Engine as a second module. Needs ANE FFN: the two are granted together, and the pair costs more memory than the feed-forward alone.")
        case "ane_int8": String(localized: "Runs the Neural Engine's modules (the feed-forward, and q|k|v with ANE QKV) in int8, weights and activations, instead of fp16: the arithmetic of the GPU's per-token int8 tiers on the Neural Engine's rows. On an M4 Pro, MiniMax H3's blocks ran 1.36× the GPU alone with the feed-forward in int8 against 1.26× in fp16, and 1.65× against 1.41× with q|k|v too; each lands as far from the exact result as the GPU tier of its name. While int8 GEMM runs Per Token or Per Token, Unrotated, this is on at that tier. Needs ANE FFN and macOS 26; a module that cannot run int8 is built in fp16. Off in every Favor preset.")
        case "ane_int8_tier": String(localized: "Which int8 the Neural Engine runs with ANE int8 on. Per Token turns each weight row and each projection's input by a Hadamard rotation in blocks of 256, then gives each row and each token one scale, so that one large channel does not set it. Per Token, Unrotated skips the rotation: about the same speed, and in a MiniMax H3 clip about 1.7× the error. While int8 GEMM runs one of these tiers, this is the same one.")
        case "motion_cache": String(localized: "Before each step, predicts how far the model's answer moved since the last one that ran; when little, reuses it. Little to gain on short schedules.")
        case "preview": String(localized: "Shows the picture or clip on the stage as it forms: its TAE, a small decoder, draws each step's result, and past 768P a clip's draft is decoded for the stage before its refine. Off, none of that runs -- a little less time and memory -- and the stage shows the progress alone until the result lands.")
        case "flow_scale": String(localized: "The resolution RIFE reads the motion at, against the frame's: the release's --scale. Auto follows its advice: the frame's own, or half past 2560 pixels (4K). Lower is faster and follows large, fast motion better; higher keeps fine motion. Its makers suggest half for 4K footage.")
        case "scene_threshold": String(localized: "Two frames whose likeness -- their structural similarity at 32 × 32 -- is under this are a scene cut: the frames between them repeat the first instead of morphing one shot into the next. 0.2 is the release's; 0 never cuts.")
        case "tiles": String(localized: "VOSR 2.0 was distilled at 512 pixels. Past that, the picture is restored in tiles of 512, each on the grid its weights know, blended where they overlap — as its release does. One Pass restores the whole picture at once: faster, but on a grid the model never saw, which can weave a periodic pattern, a checkerboard on faces.")
        case "tile_overlap": String(localized: "How many pixels neighbouring tiles share, blended into each other: more hides the seams better, at more work. At least an eighth of a tile is used. One Pass has no tiles.")
        case "color_fix": String(localized: "Corrects each restored frame's colour toward its source frame, so the upscaled layer keeps the colours of the clip it replaces. FlashVSR 1.1 moves each channel's mean and spread to the source's (AdaIN); FlashVSR+ takes the source's low frequencies and keeps its own detail (a wavelet fix).")
        case "generate_at": String(localized: "MiniMax-H3-Image works best from 4 to 20 megapixels. As released, a size under 4 megapixels is made on a 4-megapixel canvas of the same shape and resized back, so a 1024 × 1024 picture takes as long as a 2048 × 2048 one. The Size Asked makes it at its own size: several times faster, outside the range the model was trained at.")
        case "read_at": String(localized: "RelayVSR makes exactly four times the frames it reads. Its Own Size, the default, reads the clip as it is wherever four times that reaches the size shown, then fits the four-times frames down to it by lanczos: all of the clip's detail read, at more memory and time. A Quarter of the Size reads the clip at a quarter of the size it is shown at, so a layer scaled 2x is read at half its clip's size: the least memory and time. Its memory grows with the frames it reads: about 12 GB at 480 × 270 read, 22 GB at 960 × 540, 32 GB at 1280 × 720.")
        case "creativity": String(localized: "Kandinsky ImageSR 2.0's presets, as its release calibrates them: each level a time step the model was trained at, how far its one step may move from the picture. Low keeps it faithful -- sharper edges, cleaner texture, little else changed; high invents more detail and can change what is there, faces and lettering among it. 4, the release's default, sits between. The levels differ by its factor (2x, 4x): 4 is a stronger step at 4x.")
        case "model_scale": String(localized: "Where a layer is scaled up 2x or less, which RelayVSR makes it. The 2x model -- RelayVSR retrained by the LightX2V team for exactly twice the size, in ComfyUI's int8 files -- reads the frames as they are and makes twice them: about a third of the time and half the memory of the 4x model. The 4x model makes four times the frames and fits them down by lanczos; some find its detail finer at 2x, fur and foliage especially. Past 2x the 4x model runs either way. Needs RelayVSR 2x, in Settings › Capabilities › Upscalers.")
        case "controlnet_scale": String(localized: "With a clip in the prompt's row marked Control Clip, MiniMax H3 FL2VA follows its edges, depth or pose through alibaba-pai's ControlNet Union 2.0: each control block's output is scaled by this before it is added to the main stack. 1, as released, follows the control most closely; lower lets the words and the model's own motion take over; 0 turns it off. Only a clip with a control clip reads it.")
        case "window": String(localized: "RelayVSR's large model writes a keyframe every this many frames less one (16: every 15th, as released), and its small decoder makes every frame against the two keyframes around it. Larger is faster, leaning more on the small decoder; smaller runs the large model more often. A frame comes out at most this many frames after it went in.")
        case "guidance_scale": String(localized: "Classifier-free guidance: each step runs the model twice, with the prompt and with an empty one, and moves the picture away from the empty one's by this much. MOSS-Image's own setting is 3. Higher follows the words more literally, with harder colours; 1 runs one forward a step, about twice as fast, the prompt followed less.")
        case "refine_start": String(localized: "How much of the draft the refine keeps. It puts the enlarged draft back to a level of noise and denoises it again in three steps. Keep the Draft starts at 0.7: in a test at 1920×1088, a woman's face and the words on a sign stayed the draft's, their detail sharper. NVIDIA's Recipe, Open-H3-Regenerate-2K as released, starts at 0.909, keeping about 9% of the draft: it redraws more, and in the same test it gave the woman another face and garbled the sign. The refine follows the prompt's words only weakly either way, so they do not bring back what it redraws.")
        case "fast_decoder": String(localized: "Decodes the regenerated clip with the fast decoder Open-H3-Regenerate-2K ships (NVIDIA's StreamRender-H3): 24 of MiniMax H3's decoder layers distilled, over the whole clip at once. About 3.6× faster on an M4 Pro, its frames about 40 dB from the released decoder's. Its working memory grows with the clip: about 12 GB for five seconds at 2K. Needs its download, in Settings › Capabilities › MiniMax H3.")
        default: ""
        }
    }

    /// A refine option's own key (the refiner's, offered beside the
    /// model's after "regenerate_": core models::kRegeneratePrefix): its
    /// words are the option's.
    static func own(_ key: String) -> String {
        key.hasPrefix("regenerate_")
            ? String(key.dropFirst("regenerate_".count)) : key
    }

    /// What a choice's value goes by, and the note beside it chosen.
    static func choiceLabel(_ key: String, _ value: String) -> String {
        switch (own(key), value) {
        case ("i8_gemm_tier", "accurate"): String(localized: "Accurate")
        case ("i8_gemm_tier", "fast"): String(localized: "Fast")
        case ("i8_gemm_tier", "token"): String(localized: "Per Token")
        case ("i8_gemm_tier", "token_plain"):
            String(localized: "Per Token, Unrotated")
        case ("vae_i8_gemm_tier", "accurate"): String(localized: "Accurate")
        case ("vae_i8_gemm_tier", "fast"): String(localized: "Fast")
        case ("ane_int8_tier", "token"): String(localized: "Per Token")
        case ("ane_int8_tier", "token_plain"):
            String(localized: "Per Token, Unrotated")
        case ("pi_h3_steps", "4"): String(localized: "4 Steps")
        case ("ultraframe_mode", "fast"): String(localized: "Fast")
        case ("ultraframe_mode", "cinema"): String(localized: "Cinema")
        case ("ultraframe_mode", "draft"): String(localized: "Draft")
        case ("pi_h3_steps", "2"): String(localized: "2 Steps")
        case ("hyperflow_flash_steps", "4"): String(localized: "4 Steps")
        case ("hyperflow_flash_steps", "6"): String(localized: "6 Steps")
        case ("hyperflow_flash_steps", "8"): String(localized: "8 Steps")
        case ("sol_threshold", "diag"): String(localized: "Diagonal")
        case ("sampler", "auto"): String(localized: "The Model's Own")
        case ("sampler", "euler"): String(localized: "Euler")
        case ("sampler", "heun"): String(localized: "Heun")
        case ("sampler", "dpmpp_2m"): String(localized: "DPM++ 2M")
        case ("sampler", "dpmpp_sde"): String(localized: "DPM++ SDE")
        case ("sampler", "dmd"): String(localized: "LCM (Re-noising)")
        case ("sampler", "res_multistep"): String(localized: "Res Multistep")
        case ("sol_threshold", "exact"): String(localized: "Exact")
        case ("refine_start", "draft"): String(localized: "Keep the Draft")
        case ("refine_start", "release"): String(localized: "NVIDIA's Recipe")
        case ("color_fix", "wavelet"): String(localized: "Wavelet")
        case ("color_fix", "adain"): String(localized: "AdaIN")
        case ("color_fix", "none"): String(localized: "None")
        case ("tiles", "trained"): String(localized: "At Its Trained Size")
        case ("tiles", "one_pass"): String(localized: "One Pass")
        case ("flow_scale", "auto"): String(localized: "Auto")
        case ("flow_scale", "quarter"): String(localized: "Quarter")
        case ("flow_scale", "half"): String(localized: "Half")
        case ("flow_scale", "full"): String(localized: "Full")
        case ("flow_scale", "double"): String(localized: "Double")
        case ("flow_scale", "quadruple"): String(localized: "Quadruple")
        case ("generate_at", "release"): String(localized: "4 Megapixels or More")
        case ("generate_at", "asked"): String(localized: "The Size Asked")
        case ("read_at", "quarter"): String(localized: "A Quarter of the Size")
        case ("read_at", "source"): String(localized: "Its Own Size")
        case ("model_scale", "x4"): String(localized: "4x, Fitted Down")
        case ("model_scale", "x2"): String(localized: "The 2x Model")
        default: value
        }
    }

    static func choiceNote(_ key: String, _ value: String) -> String {
        switch (own(key), value) {
        case ("i8_gemm_tier", "accurate"):
            String(localized: "Groups of 64 on both sides: the closest to bf16")
        case ("i8_gemm_tier", "fast"):
            String(localized: "Rotated int8 weights in groups of 512: faster on an M5")
        case ("i8_gemm_tier", "token"):
            String(localized: "A scale a row and a token, rotated: the fastest")
        case ("i8_gemm_tier", "token_plain"):
            String(localized: "Not rotated: a little faster, less exact")
        case ("vae_i8_gemm_tier", "accurate"):
            String(localized: "The residual blocks' convolutions")
        case ("vae_i8_gemm_tier", "fast"):
            String(localized: "Every 3×3 convolution: faster, less exact")
        case ("ane_int8_tier", "token"):
            String(localized: "Rotated, a scale a row and a token: the GPU's Per Token")
        case ("ane_int8_tier", "token_plain"):
            String(localized: "Not rotated: the same speed, less exact")
        case ("sol_threshold", "diag"):
            String(localized: "The blocks' variance, channel by channel")
        case ("sampler", "auto"):
            String(localized: "Euler, or what its few-step adapter was made for")
        case ("sampler", "euler"):
            String(localized: "First order: one forward a step")
        case ("sampler", "heun"):
            String(localized: "Second order: two forwards a step, about twice as slow")
        case ("sampler", "dpmpp_2m"):
            String(localized: "Second order off the step before: one forward a step")
        case ("sampler", "dpmpp_sde"):
            String(localized: "Stochastic, two forwards a step: more varied detail")
        case ("sampler", "dmd"):
            String(localized: "The clean estimate, then fresh noise: for few-step models")
        case ("sampler", "res_multistep"):
            String(localized: "Second order off the step before, as ComfyUI's")
        case ("sol_threshold", "exact"):
            String(localized: "Their full covariance, as published: less error")
        case ("refine_start", "draft"):
            String(localized: "From noise 0.7: the draft's faces and lettering kept")
        case ("refine_start", "release"):
            String(localized: "From noise 0.909, as released: faces and lettering redrawn")
        case ("color_fix", "wavelet"):
            String(localized: "The original's low frequencies, the restored detail: as released")
        case ("color_fix", "adain"):
            String(localized: "Each channel's mean and spread moved to the original's")
        case ("color_fix", "none"):
            String(localized: "The restorer's own colours, uncorrected")
        case ("tiles", "trained"):
            String(localized: "Tiles of 512, blended where they meet: as released")
        case ("flow_scale", "auto"):
            String(localized: "The frame's own, half past 4K: the release's advice")
        case ("flow_scale", "quarter"), ("flow_scale", "half"):
            String(localized: "Coarser: faster, large motion followed better")
        case ("flow_scale", "full"):
            String(localized: "The frame's own resolution")
        case ("flow_scale", "double"), ("flow_scale", "quadruple"):
            String(localized: "Finer: slower, fine motion kept")
        case ("tiles", "one_pass"):
            String(localized: "Faster, but may weave a checkerboard through faces")
        case ("generate_at", "release"):
            String(localized: "Made at 4 MP and resized back: as released")
        case ("generate_at", "asked"):
            String(localized: "Made at its own size: faster, outside its training")
        case ("read_at", "quarter"):
            String(localized: "Read at a quarter of the size shown: the least memory")
        case ("read_at", "source"):
            String(localized: "Read as it is, the result fitted down: more memory")
        case ("model_scale", "x4"):
            String(localized: "Four times made, fitted down: finer detail, more time")
        case ("model_scale", "x2"):
            String(localized: "Made at twice: faster, less memory")
        default: ""
        }
    }

    static func why(_ code: String) -> String {
        switch code {
        case "not-installed": String(localized: "Not installed — download it in Models")
        case "continues-through": String(localized: "Not for a clip continued through its end: TaoMate streams from the prompt alone")
        case "no-adapter": String(localized: "This model has no few-step adapter")
        case "needs-matrix-cores": String(localized: "Needs an M5 or later")
        case "not-for-model": String(localized: "Not available for this model")
        case "own-schedule": String(localized: "This model sets its own schedule")
        default: String(localized: "Not available")
        }
    }
}

/// How the panel groups the options.
private enum TuningGroup: CaseIterable, Identifiable {
    case steps, weights, attention, compute, schedule
    // A clip past 768P regenerated (DESIGN §4q): the refine's own
    // options, the model's refiner's.
    case regenerate
    // The clip's live preview, last.
    case preview
    var id: Self { self }
    /// Its name for the intro's tour (`tune.group.<key>`).
    var key: String { String(describing: self) }

    var title: String {
        switch self {
        case .steps: String(localized: "Steps")
        case .weights: String(localized: "LoRAs and checkpoints")
        case .attention: String(localized: "Attention")
        case .compute: String(localized: "Compute")
        case .schedule: String(localized: "Schedule")
        case .regenerate: String(localized: "High resolution pass")
        case .preview: String(localized: "Preview")
        }
    }

    static func of(_ o: TuningOption) -> TuningGroup {
        // An extension's option says where it goes.
        switch o.declaredGroup {
        case "steps": return .steps
        case "attention": return .attention
        case "compute": return .compute
        case .some: return .schedule
        case nil: return of(o.key)
        }
    }

    static func of(_ key: String) -> TuningGroup {
        if key.hasPrefix("regenerate_") { return .regenerate }
        if key == "preview" { return .preview }
        return switch key {
        case "steps", "hyperflow", "pika_flex", "pi_h3", "pi_h3_steps",
             "pi_h3_vae", "hyperflow_flash", "hyperflow_flash_steps",
             "ultraframe", "ultraframe_mode", "taomate", "taomate_lora":
            .steps
        case "loras", "dits", "vaes", "dials": .weights
        case "vdn", "vdn_range", "sol_attn", "sol_threshold", "sol_tau",
             "sage_attn", "sage_pv8", "sage_pv8_all_rows":
            .attention
        case "i8_gemm", "i8_gemm_tier", "vae_i8_gemm", "vae_i8_gemm_tier",
             "ane_ffn", "ane_qkv", "ane_int8", "ane_int8_tier",
             "motion_cache": .compute
        default: .schedule
        }
    }
}

/// A number option: typed (taken on Return or when left, held to its
/// range by the core) or stepped. One that takes a SCHEDULE
/// (TuningOption.schedule) takes a list too, comma-separated -- a value
/// a step -- stepped all together.
struct TuningNumberField: View {
    let value: Double
    let option: TuningOption
    /// The schedule it holds ("1,1.5,1.75"), nil: the value.
    var schedule: String? = nil
    let commit: (Double) -> Void
    var commitSchedule: ((String) -> Void)? = nil
    @State private var text = ""
    /// What it last showed: text unlike it is being typed.
    @State private var shown = ""
    @FocusState private var focused: Bool

    var body: some View {
        HStack(spacing: 4) {
            TextField(TuningPanel.label(option.key), text: $text)
                .labelsHidden()
                .textFieldStyle(.roundedBorder)
                .multilineTextAlignment(.trailing)
                .font(.callout.monospacedDigit())
                .frame(width: option.schedule ? 128 : 56)
                .focused($focused)
                .onSubmit(take)
                // ↑ / ↓ step it, as the arrows beside it do.
                .onKeyPress(.upArrow) { nudge(1); return .handled }
                .onKeyPress(.downArrow) { nudge(-1); return .handled }
            Stepper(TuningPanel.label(option.key),
                    onIncrement: { nudge(1) }, onDecrement: { nudge(-1) })
                .labelsHidden()
        }
        .onAppear { show(current) }
        // What the core settled shows, focused or not, unless a value is
        // being typed in it.
        .onChange(of: value) { _, _ in
            if text == shown { show(current) }
        }
        .onChange(of: schedule) { _, _ in
            if text == shown { show(current) }
        }
        .onChange(of: focused) { _, f in
            if !f { take() }
        }
    }

    /// One step from what the field holds -- typed and not yet taken, or
    /// the value -- shown at once and committed, focused or not. A
    /// schedule's every value moves by it.
    private func nudge(_ dir: Double) {
        let base = typed ?? held
        let next = base.map {
            Swift.min(option.max,
                      Swift.max(option.min, $0 + dir * option.step))
        }
        guard !next.isEmpty else { return }
        show(written(next))
        if next != held { send(next) }
    }

    private func show(_ s: String) {
        text = s
        shown = s
    }

    /// What it holds now: the schedule's values, else the value.
    private var held: [Double] {
        schedule.flatMap(Self.values) ?? [value]
    }

    private var current: String { written(held) }

    /// What is typed, as values: a schedule's comma-separated list
    /// (decimals with a point), else one number (a decimal comma read
    /// as a point). nil: not numbers.
    private var typed: [Double]? {
        let t = text.trimmingCharacters(in: .whitespaces)
        if option.schedule { return Self.values(t) }
        return Double(t.replacingOccurrences(of: ",", with: ".")).map { [$0] }
    }

    static func values(_ text: String) -> [Double]? {
        let vs = text.split(separator: ",", omittingEmptySubsequences: false)
            .map { Double($0.trimmingCharacters(in: .whitespaces)) }
        guard !vs.isEmpty, vs.allSatisfy({ $0 != nil }) else { return nil }
        return vs.compactMap { $0 }
    }

    private func take() {
        if let vs = typed, !vs.isEmpty, vs != held { send(vs) }
        show(current)
    }

    /// One value as the number, several as the schedule.
    private func send(_ vs: [Double]) {
        if vs.count == 1 || commitSchedule == nil {
            commit(vs[0])
        } else {
            commitSchedule?(vs.map { String(format: "%g", $0) }
                .joined(separator: ","))
        }
    }

    private func written(_ vs: [Double]) -> String {
        vs.map(display).joined(separator: ", ")
    }

    /// Whole steps; a shift or threshold to its step's precision, finer
    /// where the value is (a threshold of 1.75).
    private func display(_ v: Double) -> String {
        if option.type == "int" { return String(Int(v.rounded())) }
        var digits = option.step < 0.1 ? 2 : 1
        while digits < 3 {
            let scaled = v * pow(10, Double(digits))
            if abs(scaled - scaled.rounded()) < 1e-6 { break }
            digits += 1
        }
        return String(format: "%.\(digits)f", v)
    }
}

/// Weights dropped anywhere on the panel: each filed by what it is -- a
/// LoRA, a DiT or a VAE checkpoint.
private struct WeightsDrop: ViewModifier {
    let model: any TuningHost
    @Binding var targeted: Bool

    func body(content: Content) -> some View {
        content
            .dropDestination(for: URL.self) { urls, _ in
                model.addWeights(urls)
            } isTargeted: { targeted = $0 }
            .overlay {
                if targeted {
                    RoundedRectangle(cornerRadius: 10, style: .continuous)
                        .strokeBorder(Color.accentColor,
                                      style: StrokeStyle(lineWidth: 2,
                                                         dash: [7, 5]))
                        .padding(4)
                        .allowsHitTesting(false)
                }
            }
    }
}

/// Its one view at the width it takes unconstrained -- `minWidth` at
/// least -- and as tall as it lays out AT that width. `.fixedSize()` asks
/// the height with no width proposed, every wrapping note a single line
/// long, then lays the view out at its width, where the notes wrap: the
/// rows overran the height measured, and the scroll view holding them
/// cut off the last (the regenerate pass's Fast decoder).
struct AtIdealWidth: Layout {
    var minWidth: CGFloat = 0

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews,
                      cache: inout ()) -> CGSize {
        guard let v = subviews.first else { return .zero }
        let w = max(minWidth, v.sizeThatFits(.unspecified).width)
        let h = v.sizeThatFits(ProposedViewSize(width: w, height: nil))
        return CGSize(width: w, height: h.height)
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize,
                       subviews: Subviews, cache: inout ()) {
        subviews.first?.place(
            at: bounds.origin, anchor: .topLeading,
            proposal: ProposedViewSize(width: bounds.width, height: nil))
    }
}

extension TuningPanel {
    /// What a schedule as run makes, as it stands: its steps -- or, for
    /// MiniMax H3's audio given none, that it follows the video's.
    static func sigmasNote(_ o: TuningOption, _ info: TuningInfo) -> String {
        let text = info.tuning.schedules[o.key] ?? ""
        let steps = TuningSigmasField.steps(text)
        if steps > 0 {
            let n = String(steps)
            return String(localized: "\(n) steps, one a sigma")
        }
        return note(o)
    }

    /// The audio's sigmas and the video's at different counts: the clip
    /// is refused so, said on the audio's row.
    static func sigmasClash(_ o: TuningOption, _ info: TuningInfo) -> String? {
        guard o.key == "audio_sigmas" else { return nil }
        let a = TuningSigmasField.steps(info.tuning.schedules[o.key] ?? "")
        let v = TuningSigmasField.steps(
            info.tuning.schedules["video_sigmas"] ?? "")
        guard a > 0, v > 0, a != v else { return nil }
        let an = String(a), vn = String(v)
        return String(localized: "\(an) steps, the video's \(vn): give both as many")
    }
}

/// A schedule AS RUN typed or pasted -- "1, 0.9, 0.5, 0", ComfyUI's
/// SIGMAS with its brackets -- taken on Return or when the keyboard
/// leaves it, checked here first: one that is not a schedule (not numbers,
/// not falling, not from exactly 1 to exactly 0) stays as typed, said in
/// red with why, and is not sent. A list that stops above 0 is a partial
/// denoise and one from below 1 needs a latent to start from: refused, as
/// vpipe refuses them, never completed. Emptied, the model's own again.
struct TuningSigmasField: View {
    let text: String
    let option: TuningOption
    let commit: (String) -> Void
    @State private var typed = ""
    @State private var shown = ""
    @State private var wrong = false
    @State private var why = ""
    @FocusState private var focused: Bool

    var body: some View {
        TextField(TuningPanel.label(option.key), text: $typed,
                  prompt: Text("Model's own"))
            .labelsHidden()
            .textFieldStyle(.roundedBorder)
            .font(.callout.monospacedDigit())
            .frame(width: 260)
            .focused($focused)
            .onSubmit(take)
            .overlay(alignment: .trailing) {
                if wrong {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .foregroundStyle(.red)
                        .padding(.trailing, 6)
                        .help(why)
                }
            }
            .onAppear { show(text) }
            .onChange(of: text) { _, t in
                if typed == shown || !focused { show(t) }
            }
            .onChange(of: focused) { _, f in
                if !f { take() }
            }
    }

    private func show(_ t: String) {
        let v = t.replacingOccurrences(of: ",", with: ", ")
        typed = v
        shown = v
        wrong = false
    }

    private func take() {
        guard typed != shown else { return }
        let trimmed = typed.trimmingCharacters(in: .whitespaces)
        if trimmed.isEmpty {
            wrong = false
            commit("")
            return
        }
        if let p = Self.problem(trimmed) {
            why = p
            wrong = true
            return
        }
        wrong = false
        commit(trimmed)
    }

    /// The sigmas -- nil when not a schedule. As the core reads them
    /// (models/tuning.cc sigmas_of).
    static func parse(_ text: String) -> [Double]? {
        problem(text) == nil ? numbers(text) : nil
    }

    /// Why the text is not a schedule, in words; nil when it is one.
    static func problem(_ text: String) -> String? {
        guard let s = numbers(text) else {
            return String(localized: "Not a schedule: only numbers, between commas or spaces")
        }
        guard s.count >= 2 else {
            return String(localized: "Not a schedule: at least a 1 and a 0")
        }
        if s[0] != 1 {
            let at = String(s[0])
            return String(localized: "It starts at \(at): a picture or clip starts from noise, so the list starts at 1")
        }
        if s[s.count - 1] != 0 {
            let at = String(s[s.count - 1])
            return String(localized: "It ends at \(at): a schedule ends at 0 -- one that stops short is a partial denoise, not taken")
        }
        for i in 1..<s.count where !(s[i] < s[i - 1]) || s[i] < 0 {
            return String(localized: "Not a schedule: each sigma below the one before")
        }
        return nil
    }

    /// The text's numbers, nil when a token is not one.
    private static func numbers(_ text: String) -> [Double]? {
        let seps = CharacterSet(charactersIn: "[],; \t\n")
        var s: [Double] = []
        for tok in text.components(separatedBy: seps) where !tok.isEmpty {
            guard let d = Double(tok), d.isFinite else { return nil }
            s.append(d)
        }
        return s.isEmpty ? nil : s
    }

    /// Its step count, 0 for none or not a schedule.
    static func steps(_ text: String) -> Int {
        guard !text.isEmpty, let s = parse(text) else { return 0 }
        return s.count - 1
    }
}
