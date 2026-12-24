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
    /// -- the intro's tour walks them.
    static func groupKeys(_ info: TuningInfo) -> [String] {
        TuningGroup.allCases.filter { g in
            info.options.contains { TuningGroup.of($0) == g }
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
    /// The capsules with a number beside them (VDN's, Sol's), by row: as
    /// wide as the widest, so their numbers line up.
    @State private var leadWidths: [String: CGFloat] = [:]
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
                if model.tuningStartsFrom {
                    Menu("Start from") {
                        ForEach(Preference.presets) { p in
                            Button(p.label) { model.resetTuning(to: p) }
                        }
                    }
                    .menuStyle(.borderlessButton)
                    .fixedSize()
                    .help("Set every option as a preset has it")
                }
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
                        if !opts.isEmpty {
                            GridRow {
                                Text(g.title)
                                    .font(.caption.weight(.semibold))
                                    .foregroundStyle(.secondary)
                                    .tourTarget("tune.group.\(g.key)")
                                    .gridCellColumns(2)
                                    .padding(.top, g == .steps ? 0 : 6)
                            }
                            if g == .weights {
                                weightRows(info)
                            } else {
                                ForEach(TuneRows.plan(opts, info,
                                                      past: past)) { row in
                                    switch row {
                                    case .option(let o): optionRow(o, info)
                                    case .combo(let c): comboRow(c, info)
                                    case .menu(let m): menuRow(m, info)
                                    case .size(let z): sizeRow(z, info)
                                    case .refiner: regenerateNote
                                    }
                                }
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
        // A method's part downloaded (or one on its way): what is offered
        // changes with it.
        .onChange(of: model.tuningApp?.modelsRevision) {
            model.resettleTuning()
        }
    }

    /// A capsule row: { its title, its capsule -- a number beside it, a
    /// method's mark -- its note }.
    @ViewBuilder
    private func comboRow(_ c: TuneCombo, _ info: TuningInfo) -> some View {
        let t = info.tuning
        // (A row with no Off -- UltraFrame's upscaler -- is off with what
        // it needs.)
        let offNow = c.segments.contains { $0.id == "off" }
            ? !(t.flags[c.master.key] ?? false) : c.blocked != nil
        GridRow {
            Text(verbatim: c.title)
                .gridColumnAlignment(.trailing)
                .foregroundStyle(c.blocked == nil ? .primary : .secondary)
            HStack(spacing: 8) {
                TuneCapsules(segments: c.segments, selected: c.selected,
                             disabled: c.blocked != nil
                                 && c.master.why != "not-installed") { s in
                    if s.id == "off", s.flags.isEmpty {
                        model.setTuning(c.master.key, flag: false)
                    } else {
                        model.setTunings(flags: s.flags, choices: s.choices,
                                         resets: s.resets)
                    }
                }
                .onGeometryChange(for: CGFloat.self) { $0.size.width }
                    action: { w in
                        if c.trailing != nil, leadWidths[c.id] != w {
                            leadWidths[c.id] = w
                        }
                    }
                .frame(minWidth: c.trailing == nil ? 0
                           : leadWidths.values.max() ?? 0,
                       alignment: .leading)
                if let r = c.trailing {
                    // What the number is: VDN's reach, Sol's threshold.
                    Text(verbatim: Self.own(r.key) == "sol_tau" ? "τ"
                         : Self.own(r.key) == "spark_topk"
                         ? String(localized: "Top-k")
                         : Self.own(r.key) == "vdn_range"
                         ? String(localized: "Range") : Self.title(r))
                        .foregroundStyle(.secondary)
                        .frame(minWidth: 52, alignment: .trailing)
                    TuningNumberField(
                        value: t.numbers[r.key] ?? 0, option: r,
                        schedule: t.schedules[r.key],
                        commit: { model.setTuning(r.key, number: $0) },
                        commitSchedule: {
                            model.setTuning(r.key, schedule: $0)
                        })
                        .disabled(offNow || Self.blocker(r, info) != nil
                                  && r.needs != c.master.key)
                        .help(Self.title(r) + " -- " + Self.help(r))
                }
                if !c.parts.isEmpty {
                    MethodBadge(title: c.title, parts: c.parts,
                                recommended: c.recommended, host: model)
                }
                if let o = c.also {
                    // UltraFrame's own, beside its button.
                    MethodBadge(title: Self.title(o), parts: o.parts,
                                host: model)
                }
                TuneInfoBadge(title: c.title, note: Self.comboNote(c, info),
                          about: comboHelp(c, info))
            }
            .gridColumnAlignment(.leading)
        }
        .help(comboHelp(c, info))
    }

    /// A menu row: { its title, its menu, its number, its note }.
    @ViewBuilder
    private func menuRow(_ m: TuneMenuRow, _ info: TuningInfo) -> some View {
        let t = info.tuning
        let block = Self.blocker(m.option, info)
        let picked = t.choices[m.option.key] ?? ""
        GridRow {
            Text(verbatim: m.title)
                .gridColumnAlignment(.trailing)
                .foregroundStyle(block == nil ? .primary : .secondary)
            HStack(spacing: 8) {
                CapsuleMenu(title: m.title, items: m.items,
                            selection: picked) {
                    model.setTuning(m.option.key, choice: $0)
                }
                if let n = m.number {
                    Text(verbatim: Self.title(n))
                        .foregroundStyle(.secondary)
                        .padding(.leading, 8)
                    TuningNumberField(
                        value: t.numbers[n.key] ?? 0, option: n,
                        schedule: nil,
                        commit: { model.setTuning(n.key, number: $0) },
                        commitSchedule: { _ in })
                        .help(Self.title(n) + " -- " + Self.help(n))
                }
                TuneInfoBadge(
                    title: m.title,
                    note: Self.choiceNote(m.option.key, picked),
                    about: m.number.map { Self.help($0) } ?? "")
            }
            .disabled(block != nil)
            .gridColumnAlignment(.leading)
        }
    }

    /// The clip is larger than its model was trained at.
    private var past: Bool {
        guard let z = model.tuningSize,
              let r = model.tuningApp?.catalog.first(where: {
                  $0.id == model.tuningModel })?.regenerate
        else { return false }
        return min(z.width, z.height) > r.above
    }

    /// The draft's size: { a share, or a short side in pixels; the number;
    /// what it comes to at the clip's size }.
    @ViewBuilder
    private func sizeRow(_ z: TuneSizeRow, _ info: TuningInfo) -> some View {
        let t = info.tuning
        let edge = t.choices[z.by.key] == "edge"
        let n = edge ? z.edge : z.scale
        let draft = model.tuningSize.map { c in
            (clip: c, draft: t.draftSize(
                of: c, align: model.tuningApp?.catalog.first {
                    $0.id == model.tuningModel }?.sizeAlign ?? 32))
        }
        let whole = draft.map {
            min($0.draft.width, $0.draft.height)
                >= min($0.clip.width, $0.clip.height)
        } ?? false
        GridRow {
            Text(Self.title(z.by))
                .gridColumnAlignment(.trailing)
            HStack(spacing: 8) {
                TuneCapsules(
                    segments: z.by.choices.map {
                        TuneSegment(id: $0,
                                    label: Self.choiceLabel(z.by.key, $0),
                                    help: Self.choiceNote(z.by.key, $0))
                    },
                    selected: edge ? "edge" : "ratio") { s in
                    switchSizeBy(s.id, z, draft?.draft, draft?.clip)
                }
                TuningNumberField(
                    value: t.numbers[n.key] ?? 0, option: n, schedule: nil,
                    commit: { model.setTuning(n.key, number: $0) },
                    commitSchedule: { _ in })
                if let draft {
                    Text(verbatim: whole && t.refinedBy != nil
                         ? String(localized: "No larger than its draft: made in one pass")
                         : "\(String(draft.draft.width)) × \(String(draft.draft.height)) → \(String(draft.clip.width)) × \(String(draft.clip.height))")
                        .font(.callout.monospacedDigit())
                        .foregroundStyle(whole ? Color.orange
                                               : Color.secondary)
                        .fixedSize()
                }
                TuneInfoBadge(title: Self.title(z.by),
                              note: Self.note(z.by),
                              about: Self.help(z.by))
            }
            .gridColumnAlignment(.leading)
        }
        .help(Self.help(z.by))
    }

    /// Said the other way, the draft stays the size it is.
    private func switchSizeBy(_ by: String, _ z: TuneSizeRow,
                              _ draft: PixelSize?, _ clip: PixelSize?) {
        guard let info = model.tuningInfo else { return }
        var t = info.tuning
        t.choices[z.by.key] = by
        if let draft, let clip {
            let d = Double(min(draft.width, draft.height))
            if by == "edge" {
                t.numbers[z.edge.key] = d
            } else {
                t.numbers[z.scale.key] =
                    (d / Double(min(clip.width, clip.height)) * 100)
                        .rounded() / 100
            }
        }
        model.settleTuning(t, stepsFollow: false)
    }

    private func comboHelp(_ c: TuneCombo, _ info: TuningInfo) -> String {
        c.keys.compactMap { k in
            info.options.first { $0.key == k }.map {
                $0.declaredHelp ?? Self.help($0)
            }
        }.filter { !$0.isEmpty }.joined(separator: "\n\n")
    }

    /// A capsule row's note: why it cannot be changed (a method not here
    /// pointing at its mark), else what its number is, else the method's.
    static func comboNote(_ c: TuneCombo, _ info: TuningInfo) -> String {
        if c.master.why == "not-installed", !c.parts.isEmpty {
            return String(localized: "Not downloaded: its mark lists what it needs")
        }
        if let b = c.blocked { return b }
        if let r = c.trailing {
            return Self.title(r) + ": " + Self.note(r)
        }
        return c.master.declaredNote ?? Self.note(c.master)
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
            Text("The refiner's own pass: its three steps, its latent upscaler and its decoder. Out of Custom its Sol, Sage and int8 are Favor's preset's, the rest as Settings › Upscaling sets it.")
                .font(.caption)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
                .frame(maxWidth: 480, alignment: .leading)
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
                    HStack(spacing: 8) {
                        Toggle(Self.title(o), isOn: Binding(
                            get: { t.flags[o.key] ?? false },
                            set: { model.setTuning(o.key, flag: $0) }))
                            .labelsHidden()
                            .toggleStyle(.switch)
                            .disabled(block != nil)
                        if !o.parts.isEmpty {
                            MethodBadge(title: Self.title(o), parts: o.parts,
                                        host: model)
                        }
                    }
                } else if o.type == "sigmas" {
                    TuningSigmasField(
                        text: t.schedules[o.key] ?? "", option: o,
                        commit: { model.setTuning(o.key, schedule: $0) })
                } else if o.type == "choice" {
                    CapsuleMenu(
                        title: Self.title(o),
                        items: o.choices.map { c in
                            CapsuleMenu.Item(
                                value: c, label: Self.choiceLabel(o.key, c),
                                disabled: Self.isWithheld(o, c, t))
                        },
                        selection: t.choices[o.key] ?? o.choices.first ?? ""
                    ) { model.setTuning(o.key, choice: $0) }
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
            .disabled(block != nil && o.type != "bool")
            .modifier(InfoAfter(
                title: Self.title(o),
                note: Self.rowNote(o, info, block: block),
                about: o.declaredHelp ?? Self.help(o),
                alarm: o.type == "sigmas"
                    && Self.sigmasClash(o, info) != nil))
            .gridColumnAlignment(.leading)
        }
        .help(o.declaredHelp ?? Self.help(o))
    }

    /// What a row's (i) says first: why it cannot be changed, a clash,
    /// else what it is.
    static func rowNote(_ o: TuningOption, _ info: TuningInfo,
                        block: String?) -> String {
        let clash = o.type == "sigmas" ? sigmasClash(o, info) : nil
        let missing = o.why == "not-installed" && !o.parts.isEmpty
            ? String(localized: "Not downloaded: its mark lists what it needs")
            : nil
        return missing ?? block ?? clash ?? o.declaredNote
            ?? (o.type == "choice" ? choiceNote(o, info)
                : o.type == "sigmas" ? sigmasNote(o, info)
                : note(o))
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
                .frame(maxWidth: Self.weightPartWidth + 360,
                       alignment: .leading)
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
            CapsuleMenu(
                title: String(localized: "Acceleration"),
                items: [CapsuleMenu.Item(value: "",
                                         label: String(localized: "None"),
                                         divider: true)]
                    + fast.map { f in
                        CapsuleMenu.Item(
                            value: f.id,
                            label: f.installed ? f.name
                                : String(localized: "\(f.name) — not downloaded"),
                            disabled: !f.installed)
                    },
                selection: current?.id ?? ""
            ) { model.setFastLoRA($0.isEmpty ? nil : $0) }
            .modifier(InfoAfter(
                title: String(localized: "Acceleration"),
                note: current.map { f in
                    String(localized: "\(String(f.steps)) steps, its own shifts")
                } ?? String(localized: "The model's own steps"),
                about: String(localized: "A few-step LoRA distilled from the model: picked, it runs at the steps and shifts it was made for. HyperFlow, Pika H3 Flex and TaoMate have switches of their own.")))
            .gridColumnAlignment(.leading)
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
        // "Both · 2nd 0.6": a few-step LoRA's strength in the second.
        let both = l.secondScale.map {
            String(localized: "Both · 2nd \(String(format: "%.2g", $0))")
        } ?? String(localized: "Both")
        let blocked = turbo && (info.tuning.flags["hyperflow"] == true ||
                                info.tuning.flags["pika_flex"] == true ||
                                info.tuning.flags["anyflow2"] == true ||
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
                                   : info.tuning.flags["anyflow2"] == true
                                   ? String(localized: "AnyFlow 2.0 runs in its place")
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
            // Of two passes, where it runs.
            if info.tuning.twoPassBy == "own" {
                CapsuleMenu(
                    title: String(localized: "Pass"),
                    items: [
                        CapsuleMenu.Item(
                            value: "0", label: both),
                        CapsuleMenu.Item(
                            value: "1",
                            label: String(localized: "First pass")),
                        CapsuleMenu.Item(
                            value: "2",
                            label: String(localized: "Second pass")),
                    ],
                    selection: String(l.pass ?? 0)
                ) { model.setLoRA(l.path, pass: Int($0) ?? 0) }
                .help(l.secondScale == nil
                      ? String(localized: "The pass this LoRA runs in")
                      : String(localized: "The pass this LoRA runs in. In both, a few-step LoRA runs at 0.6 of its strength in the second: at full strength a keyframed clip comes out under a grid. Put in the second pass alone, it runs at the strength typed."))
            }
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
            Self.partBadge(e.list == "dits" ? "DiT" : "VAE")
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
            // As a weight's row: its kind where a strength is, then (-),
            // its name, (i).
            HStack(spacing: 10) {
                Self.partBadge(String(localized: "Dial"))
                    .frame(width: partWidth, alignment: .leading)
                weightName(
                    name: d.name, path: d.path, missing: d.missing,
                    icon: "dial.medium",
                    about: [d.about, d.notes].filter { !$0.isEmpty }
                        .joined(separator: "\n\n"),
                    removeHelp: String(localized: "Take this Dial off the list"),
                    remove: { model.removeDial(d.path) })
            }
            .gridColumnAlignment(.leading)
        }
        GridRow {
            Color.clear.gridCellUnsizedAxes([.horizontal, .vertical])
            VStack(alignment: .leading, spacing: 4) {
                if curves {
                    Picker("", selection: Binding(
                        get: { d.scheduled },
                        set: { on in
                            model.setDial(d.path) {
                                $0.points = on
                                    ? [[0, $0.strength], [1, $0.strength]]
                                    : []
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
                    .disabled(!d.on || d.missing)
                }
            }
            .frame(maxWidth: Self.weightPartWidth + 360, alignment: .leading)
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
            // Its strength (or part) as wide on every row, then (-),
            // the few-step LoRA's hare (its room kept on every row), its
            // name and (i): every row's (-) and name in one line down.
            HStack(spacing: 10) {
                HStack(spacing: 8) { part() }
                    .frame(width: partWidth, alignment: .leading)
                weightName(
                    name: name, path: path, missing: missing,
                    icon: fast ? "hare" : nil,
                    iconHelp: String(localized: "The model's few-step LoRA: turned on or off, the steps are its preset's"),
                    about: fast
                        ? String(localized: "The model's few-step LoRA: turned on or off, the steps are its preset's")
                        : "",
                    removeHelp: String(localized: "Remove from the list"),
                    remove: remove)
            }
            .gridColumnAlignment(.leading)
        }
    }

    /// A weight's strength field (its stepper beside it) -- or a DiT /
    /// VAE / Dial badge -- as wide on every row.
    private static let weightPartWidth: CGFloat = 84
    /// ...and the pass beside it, while a clip is made in two.
    private var partWidth: CGFloat {
        Self.weightPartWidth
            + (model.tuningInfo?.tuning.twoPassBy == "own" ? 140 : 0)
    }

    /// A weight's kind where a LoRA's strength is.
    static func partBadge(_ text: String) -> some View {
        Text(verbatim: text)
            .font(.caption.weight(.medium))
            .foregroundStyle(.secondary)
            .padding(.horizontal, 6)
            .padding(.vertical, 1)
            .background(.quaternary, in: Capsule())
    }

    /// { (-), its icon's room, its name, Not found, (i) }.
    private func weightName(name: String, path: String, missing: Bool,
                            icon: String?, iconHelp: String = "",
                            about: String, removeHelp: String,
                            remove: @escaping () -> Void) -> some View {
        HStack(spacing: 6) {
            Button(action: remove) {
                Image(systemName: "minus.circle")
            }
            .buttonStyle(.borderless)
            .help(removeHelp)
            Group {
                if let icon {
                    Image(systemName: icon)
                        .foregroundStyle(.secondary)
                        .help(iconHelp)
                } else {
                    Color.clear
                }
            }
            .frame(width: 16)
            Text(verbatim: name)
                .lineLimit(1)
                .truncationMode(.middle)
                .foregroundStyle(missing ? .secondary : .primary)
                .strikethrough(missing)
                .help(missing
                      ? String(localized: "File not found: \(path)")
                      : path)
            // Its file moved or deleted: said on the row, not only in
            // its tooltip; Start leaves it out and says so. Kept on as it
            // was, it runs again once the file is back; (-) takes it off
            // the list.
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
            TuneInfoBadge(title: name,
                      note: missing
                          ? String(localized: "File not found: \(path)")
                          : path,
                      about: about, alarm: missing)
        }
        .frame(maxWidth: 360, alignment: .leading)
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
            if o.key == "steps" || o.key == "two_pass_steps" {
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
        // A method's grid says where a second pass starts.
        if o.key == "two_pass_noise", let by = info.setBy[o.key] {
            return String(localized: "\(label(by)) starts it: the last steps of its own grid")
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
        case "anyflow2": String(localized: "AnyFlow 2.0")
        case "pi_h3": String(localized: "pi-H3")
        case "pi_h3_steps": String(localized: "pi-H3 steps")
        case "pi_h3_vae": String(localized: "Decode with the VAE")
        case "ultraframe": String(localized: "DWD UltraFrame")
        case "ultraframe_mode": String(localized: "UltraFrame mode")
        case "ultraframe_upscaler": String(localized: "Enlarge draft")
        case "ultraframe_noise": String(localized: "Noise")
        case "ultraframe_vae": String(localized: "Decode draft with the VAE")
        case "two_pass": String(localized: "Two Passes")
        case "two_pass_scale", "two_pass_edge", "two_pass_size_by":
            String(localized: "Draft size")
        case "two_pass_by": String(localized: "Second pass by")
        case "two_pass_upscaler": String(localized: "Enlarge draft")
        case "two_pass_noise": String(localized: "Second pass noise")
        case "two_pass_steps": String(localized: "Second pass steps")
        case "two_pass_sigmas": String(localized: "Second pass sigmas")
        case "hyperflow_flash": String(localized: "HyperFlow H3 Flash")
        case "hyperflow_flash_steps": String(localized: "Flash steps")
        case "taomate": String(localized: "TaoMate")
        case "taomate_lora": String(localized: "As a LoRA only")
        case "vdn": String(localized: "VDN branch")
        case "vdn_range": String(localized: "VDN softmax range")
        case "sol_attn": String(localized: "Sol-Attn")
        case "sol_threshold": String(localized: "Sol flavour")
        case "sol_tau": String(localized: "Sol threshold")
        case "spark_attn": String(localized: "Spark-Attn")
        case "spark_topk": String(localized: "Spark top-k")
        case "spark_mode": String(localized: "Spark mode")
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
        case "weights": String(localized: "Weights")
        case "temporal_overlap": String(localized: "Chunk overlap")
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
        case "anyflow2": String(localized: "NVIDIA's 4-step adapter, on its own schedule")
        case "pi_h3": String(localized: "pi-Flow's 2- or 4-step adapter, over the pruned DiT")
        case "pi_h3_steps": String(localized: "Four, or two for a draft")
        case "pi_h3_vae": String(localized: "Off: DWD, its pixel head makes the frames (recommended)")
        case "ultraframe": String(localized: "A draft, enlarged, then refined at the size; no VAE decoder")
        case "ultraframe_mode": String(localized: "Fast 2 + 1 steps, Cinema 3 + 1, Draft 1 + 1")
        case "ultraframe_upscaler": String(localized: "Its latent, or its frames by a pixel upscaler")
        case "ultraframe_noise": String(localized: "Lower keeps more of the enlarged draft")
        case "ultraframe_vae": String(localized: "Crisper, more contrast, some colour fringes")
        case "two_pass": String(localized: "A smaller draft, enlarged, then refined at the size")
        case "two_pass_scale": String(localized: "Of the clip's width and height")
        case "two_pass_size_by": String(localized: "A share of the clip's, or its short side in pixels")
        case "two_pass_by": String(localized: "What draws the enlarged draft's detail")
        case "two_pass_upscaler": String(localized: "Its latent, or its frames by a pixel upscaler")
        case "two_pass_noise": String(localized: "Lower keeps more of the enlarged draft")
        case "two_pass_steps": String(localized: "From that noise down to 0")
        case "two_pass_sigmas": String(localized: "Each step's noise, in place of the two above")
        case "hyperflow_flash": String(localized: "Video Rebirth's compressed few-step DiT")
        case "hyperflow_flash_steps": String(localized: "Six, four for speed, eight for quality")
        case "taomate": String(localized: "3-step streaming method; its cache on disk")
        case "taomate_lora": String(localized: "Its adapter for 3 steps; no streaming, no cache")
        case "vdn": String(localized: "Linear attention for long, large clips")
        case "vdn_range": String(localized: "Chunks either side kept exact; the rest linear")
        case "sol_attn": String(localized: "Attends only the key blocks that matter")
        case "sol_tau": String(localized: "Higher keeps fewer blocks: faster, less exact")
        case "spark_attn": String(localized: "Sol's alternative: rows regrouped, a share of blocks exact")
        case "spark_topk": String(localized: "Share of key blocks kept exact: lower is faster, less exact")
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
        case "weights": String(localized: "Its transformer's file: fp16, or ComfyUI's int8")
        case "temporal_overlap": String(localized: "Latent frames a clip's chunks share, cross-faded")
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
        case "ultraframe_upscaler": String(localized: "What enlarges UltraFrame's draft before it is refined. Latent, the release's way, enlarges its latent: the fastest. A pixel upscaler enlarges its FRAMES instead -- decoded by the adapter's pixel head, restored by the upscaler as Settings › Upscaling has it run, encoded back to a latent by MiniMax H3's VAE -- so the refine starts from a cleaner, sharper clip and keeps the draft's lettering, faces and layout. RelayVSR reads neighbouring frames together; Kandinsky and 4x-UltraSharp restore each frame by itself, the refine evening out what changes from frame to frame. Upscaling and encoding take time and memory of their own.")
        case "ultraframe_noise": String(localized: "How much noise the enlarged draft is given before the refine, from 0.2 to 0.95. Higher lets the refine redraw more: steadier from frame to frame, further from the draft. Lower keeps more of what the upscaler drew, the draft's mistakes and any flicker too. The default is the mode's own (0.72 for Fast), the level the adapter was trained at.")
        case "ultraframe_vae": String(localized: "With a pixel upscaler: the draft's frames made by MiniMax H3's VAE instead of the adapter's pixel head. Crisper, with more contrast; it also brings colour fringes and a woven texture that the upscaler sharpens. Off, the pixel head's frames are softer, their colours and lettering cleaner.")
        case "pi_h3_steps": String(localized: "Four steps, or two -- each its own adapter, a download of its own. The release finds four the better clip; two is a quick draft.")
        case "pi_h3_vae": String(localized: "Off -- the release's recommendation -- pi-H3's DWD adapter runs (Decoding Without a Decoder): at the last step the DiT's features become the frames through the adapter's own pixel head, and the video VAE is never loaded, a lighter decode (3.1 GB against 5.8 at 832 × 480 × 73); a clip past 768P is then made at its size in one pass (there is no latent to regenerate) and keeps no latents. On, its VAE-decoded adapter runs and the clip is decoded as usual.")
        case "hyperflow_flash": String(localized: "Video Rebirth's HyperFlow H3 Flash: MiniMax H3 compressed to a 14B DiT -- three blocks left out, low-rank projections, int8 -- and distilled to 4, 6 or 8 steps, each step conditioned on where it lands. Its own DiT (a 16 GB download), the Turbo LoRA off; less than half the memory of the released model. Split with a paired Mac where both Macs' vpipe does it; past 768P made in one pass.")
        case "hyperflow_flash_steps": String(localized: "Its three grids: six (the release's default), four for speed, eight for quality.")
        case "pika_flex": String(localized: "Pika Labs' six-step post-training of MiniMax H3, an adapter for each partition (FL2VA's and Ref2VA's). Its manifest states how it must be sampled: its own grid of six steps at shifts 12 and 3, the clip's estimate put back at the next step's noise with fresh noise each step, which a plain six-step run is not. The steps and shifts are its own; it takes a LoRA slot in place of the Turbo LoRA, and HyperFlow, TaoMate and MotionCache are off with it. A clip that opens or ends on a picture shows that picture to the prompt encoder too, as Pika's release does. Made for 480p and 768p, 5 to 15 seconds; no Favor preset turns it on.")
        case "anyflow2": String(localized: "NVIDIA's AnyFlow 2.0 four-step distillation of MiniMax H3, an adapter for each partition (FL2VA's and Ref2VA's). Besides its LoRA it reshapes the model's output by where each step starts and lands, and its inference.yml states its own grid of four steps at shifts 12 and 3. The steps and shifts are its own; it takes a LoRA slot in place of the Turbo LoRA, and HyperFlow, Pika H3 Flex, TaoMate, MotionCache and VDN are off with it. Trained at 768 × 1344 and 124 frames; no Favor preset turns it on.")
        case "taomate": String(localized: "TaoMate-H3's streaming method, not a LoRA: the base model writes the soundtrack, then its adapter writes the video in chunks, 3 steps each, against a cache of the chunks before. It takes a LoRA slot in place of the Turbo LoRA. Words to a clip only, made in whole 5-second requests. That cache is kept on disk (in 8 bits with int8 GEMM) and read back a block at a time. An alternative to the Turbo LoRA: no Favor preset turns it on.")
        case "taomate_lora": String(localized: "TaoMate-H3's adapter run as an ordinary LoRA: 3 steps over the whole clip, at the shifts TaoMate's own schedule uses (video 12, audio 3). No soundtrack pass by the base model, no chunks and no cache, so no disk traffic, and a clip may open on a picture. Not the method the adapter was trained for: judge its results by eye.")
        case "vdn": String(localized: "VideoDeltaNet: a windowed softmax over nearby frames plus a linear recurrence over the rest, a second checkpoint beside the model. Its advantage grows with the clip's length and size; it replaces Sol-Attn.")
        case "vdn_range": String(localized: "How far VDN's softmax half reaches: the query's chunk of 5 latent frames (about 0.7 s of video) and this many chunks either side; the linear half carries every frame beyond. Wider is more of the original attention, more exact and slower; a window over the whole clip turns the linear half off. Narrower hands more to the linear half. The branch was trained at 1, so another value is outside its training: judge the results by eye.")
        case "sol_attn": String(localized: "Training-free sparse attention: key blocks a cheap proxy scores low are folded in as their centroid. Saves about a quarter to a third of the denoise on a long clip.")
        case "sol_tau": String(localized: "In standard deviations of the routing score's spread. 1.0 is the published setting.")
        case "spark_attn": String(localized: "Spark-H3's training-free sparse attention, an alternative to Sol-Attn (one or the other). For each head it regroups the video's queries and keys so that a block holds rows that attend alike, attends a share of the key blocks exactly, and stands in for every other block with one term weighted around the block's mean query. The prompt's and soundtrack's rows stay exact, as do the first fifth of the steps; a forward under 8,192 rows stays dense (a picture under about 8 MP). It takes memory Sol does not: about 1.1 GB at 832 x 480 for 5 s. SageAttention runs on its exact half. Measured by vpipe on a 2K refine of 15 s: its attention about 6x faster than dense at 10%, 8x with SageAttention's QK and P·V. Not split across two Macs yet.")
        case "spark_topk": String(localized: "The share of the video's key blocks each query block attends exactly, from 0.01 to 1. 0.1 is the release's setting. The exact half's cost grows with it.")
        case "spark_mode": String(localized: "Which of Spark-Attn's parts run. Full: rows regrouped and the other blocks reweighted, the release's. Reblock Only: regrouped, each other block its plain mean. Reweight Only: the sequence's own blocks, reweighted. Top-k Only: neither, block top-k on plain means -- the baseline the release compares against.")
        case "two_pass": String(localized: "The clip made twice over by the model itself, as a ComfyUI graph with two samplers makes it: first a smaller draft, with the steps, schedule and LoRAs set on this panel; then the draft enlarged and refined at the clip's size, starting part way down from noise, so its composition and motion stay and its detail is drawn anew. The sound goes through both passes. Each LoRA can run in both passes, or in one: a few-step Turbo LoRA in the second alone, say. Keyframes, pinned pictures and references hold in both. Not for a clip continued or following a control clip; a paired Mac does not split it.")
        case "two_pass_scale", "two_pass_edge", "two_pass_size_by":
            String(localized: "The size the first pass makes: a share of the clip's width and height, or the length of its short side in pixels -- 768, the size MiniMax H3 was trained at, for a clip regenerated at 2K. Smaller is quicker, and leaves more for the second pass to draw.")
        case "two_pass_by": String(localized: "What refines the enlarged draft. This Model: MiniMax H3 itself, with the noise, steps and LoRAs set here -- at any size. Regenerate 2K: NVIDIA's Open-H3-Regenerate-2K, three steps under a LoRA made for this, on FL2VA; what a clip past 768P gets by itself. Regenerate 2K in Context: its IC version on Ref2VA, which holds the draft beside the clip as a reference -- faces, mouths and lettering kept, slower. The refiners make their best from a 768 draft, and draw no sound: the draft's is the clip's.")
        case "two_pass_upscaler": String(localized: "What enlarges the draft before the second pass. Latent enlarges its latent: the fastest. Pixel decodes its frames, enlarges each with the upscaler picked, and encodes them back: steadier and closer to the draft, slower.")
        case "two_pass_noise": String(localized: "How much noise the enlarged draft is given before the second pass, from 0.05 to 1. Higher redraws more; lower keeps more of the draft, its mistakes too. About 0.6 is usual.")
        case "two_pass_steps": String(localized: "The second pass's steps, from its noise down to 0. Three or four are usual, with a few-step LoRA in it.")
        case "two_pass_sigmas": String(localized: "The second pass's schedule AS RUN: the noise level each of its steps starts from, as ComfyUI's SIGMAS list -- 0.636, 0.498, 0.1579, 0 -- pasted as it is. It starts at 1 or below, at the noise the draft is given, and ends at 0; it sets the second pass's noise and steps. Empty: those two.")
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
        case "weights": String(localized: "Which file of SeedVR2's transformer runs. fp16 is the release's arithmetic. int8 is ComfyUI's int8 ConvRot repack of the same transformer: half the bytes to read and hold, its codes widened as each product runs (or run as stored on an M5's Per Token tiers) -- a little further from the reference. Needs that file, in Settings › Capabilities › Upscalers.")
        case "temporal_overlap": String(localized: "SeedVR2 restores a clip a chunk of frames at a time -- as many as this Mac holds. Where a clip takes more than one chunk, this many latent frames (four frames each) are shared by neighbouring chunks and cross-faded, so the joins do not show as a step. 0, as ComfyUI's template, joins them end to end. More overlap is more work.")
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

    /// Two Passes' upscalers go by UltraFrame's words.
    static func shared(_ key: String) -> String {
        key == "two_pass_upscaler" ? "ultraframe_upscaler" : own(key)
    }

    /// What a choice's value goes by, and the note beside it chosen.
    static func choiceLabel(_ key: String, _ value: String) -> String {
        switch (shared(key), value) {
        case ("two_pass_by", "own"): String(localized: "This Model")
        case ("two_pass_by", "regenerate"): String(localized: "Regenerate 2K")
        case ("two_pass_by", "regenerate-ic"): String(localized: "Regenerate 2K in Context")
        case ("two_pass_size_by", "ratio"): String(localized: "Ratio")
        case ("two_pass_size_by", "edge"): String(localized: "Short Edge")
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
        case ("ultraframe_upscaler", "latent"): String(localized: "Latent")
        case ("ultraframe_upscaler", "relayvsr"): String(localized: "RelayVSR 4×")
        case ("ultraframe_upscaler", "relayvsr-x2"): String(localized: "RelayVSR 2×")
        case ("ultraframe_upscaler", "kandinsky"): String(localized: "Kandinsky")
        case ("ultraframe_upscaler", "ultrasharp"): String(localized: "4×-UltraSharp")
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
        case ("spark_mode", "full"): String(localized: "Full")
        case ("spark_mode", "reblock_only"): String(localized: "Reblock Only")
        case ("spark_mode", "reweight_only"): String(localized: "Reweight Only")
        case ("spark_mode", "topk_only"): String(localized: "Top-k Only")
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
        case ("weights", "fp16"): String(localized: "fp16")
        case ("weights", "int8"): String(localized: "int8")
        case ("lm_weights", "auto"): String(localized: "Auto")
        case ("lm_weights", "bits4"): String(localized: "4-bit")
        case ("lm_weights", "bits8"): String(localized: "8-bit")
        case ("lm_weights", "bf16"): String(localized: "bf16")
        case ("language", "auto"): String(localized: "Auto")
        case ("language", "en"): String(localized: "English")
        case ("language", "zh"): String(localized: "Chinese")
        case ("language", "ja"): String(localized: "Japanese")
        case ("language", "ko"): String(localized: "Korean")
        case ("language", "es"): String(localized: "Spanish")
        case ("language", "fr"): String(localized: "French")
        case ("language", "de"): String(localized: "German")
        case ("language", "it"): String(localized: "Italian")
        case ("language", "pt"): String(localized: "Portuguese")
        case ("language", "ru"): String(localized: "Russian")
        default: value
        }
    }

    static func choiceNote(_ key: String, _ value: String) -> String {
        switch (shared(key), value) {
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
        case ("two_pass_by", "own"): String(localized: "With the noise, steps and LoRAs set here")
        case ("two_pass_by", "regenerate"): String(localized: "NVIDIA's refiner, three steps on FL2VA")
        case ("two_pass_by", "regenerate-ic"): String(localized: "The draft held as a reference, on Ref2VA: slower, truer to it")
        case ("two_pass_size_by", "ratio"): String(localized: "Of the clip's width and height")
        case ("two_pass_size_by", "edge"): String(localized: "Its short side, in pixels")
        case ("ultraframe_upscaler", "latent") where key == "two_pass_upscaler":
            String(localized: "Its latent, by H3's latent upscaler: the fastest")
        case ("ultraframe_upscaler", "latent"):
            String(localized: "The LMS latent upscaler, the release's: the fastest")
        case ("ultraframe_upscaler", "relayvsr"):
            String(localized: "Its frames, four times, fitted down: the sharpest of RelayVSR's")
        case ("ultraframe_upscaler", "relayvsr-x2"):
            String(localized: "Its frames, twice: quicker, softer")
        case ("ultraframe_upscaler", "kandinsky"):
            String(localized: "Each frame by itself: the most detail, the slowest")
        case ("ultraframe_upscaler", "ultrasharp"):
            String(localized: "Each frame by itself, an ESRGAN: crisp edges and texture")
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
        case ("spark_mode", "full"):
            String(localized: "Rows regrouped, the other blocks reweighted: the release's")
        case ("spark_mode", "reblock_only"):
            String(localized: "Rows regrouped, each other block its plain mean")
        case ("spark_mode", "reweight_only"):
            String(localized: "The sequence's own blocks, the others reweighted")
        case ("spark_mode", "topk_only"):
            String(localized: "Neither: block top-k on plain means, the baseline")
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
        case ("weights", "fp16"):
            String(localized: "The release's arithmetic")
        case ("weights", "int8"):
            String(localized: "ComfyUI's int8 ConvRot: half the bytes, lossy")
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
        case "needs-pixel-upscaler": String(localized: "With Pixel picked above")
        case "needs-engine": String(localized: "Needs a newer engine: update Valtz")
        case "continues": String(localized: "Not for a clip continued")
        case "controlled": String(localized: "Not beside a control clip")
        case "own-schedule": String(localized: "This model sets its own schedule")
        default: String(localized: "Not available")
        }
    }
}

/// How the panel groups the options.
private enum TuningGroup: CaseIterable, Identifiable {
    case steps, weights, attention, compute, schedule
    // Two passes after the first pass's own settings: its schedule set,
    // what the second does with the draft (MiniMax H3's).
    case twoPass
    // The clip's live preview, last.
    case preview
    var id: Self { self }
    /// Its name for the intro's tour (`tune.group.<key>`).
    var key: String { String(describing: self) }

    var title: String {
        switch self {
        case .steps: String(localized: "Steps")
        case .twoPass: String(localized: "Two passes")
        case .weights: String(localized: "LoRAs and checkpoints")
        case .attention: String(localized: "Attention")
        case .compute: String(localized: "Compute")
        case .schedule: String(localized: "Schedule")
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
        // Two passes: the model's own, a refiner's (DESIGN §4q) with its
        // options, UltraFrame's.
        if key.hasPrefix("regenerate_") || key.hasPrefix("ultraframe") {
            return .twoPass
        }
        if key == "preview" { return .preview }
        if key.hasPrefix("two_pass") { return .twoPass }
        return switch key {
        case "steps", "hyperflow", "pika_flex", "anyflow2", "pi_h3",
             "pi_h3_steps",
             "pi_h3_vae", "hyperflow_flash", "hyperflow_flash_steps",
             "taomate", "taomate_lora":
            .steps
        case "loras", "dits", "vaes", "dials": .weights
        case "vdn", "vdn_range", "sol_attn", "sol_threshold", "sol_tau",
             "spark_attn", "spark_topk", "spark_mode",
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
                .multilineTextAlignment(.trailing)
                .font(.callout.monospacedDigit())
                .frame(width: option.schedule ? 112 : 40)
                .capsuleField(focused: focused)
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
            .font(.callout.monospacedDigit())
            .frame(width: 240)
            .capsuleField(focused: focused, wrong: wrong)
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
        // A second pass starts where its noise does, at most 1.
        if let p = Self.problem(
            trimmed, fromOne: option.key != "two_pass_sigmas") {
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
        problem(text, fromOne: false) == nil ? numbers(text) : nil
    }

    /// Why the text is not a schedule, in words; nil when it is one.
    static func problem(_ text: String, fromOne: Bool = true) -> String? {
        guard let s = numbers(text) else {
            return String(localized: "Not a schedule: only numbers, between commas or spaces")
        }
        guard s.count >= 2 else {
            return String(localized: "Not a schedule: at least a 1 and a 0")
        }
        if !fromOne, s[0] > 1 {
            return String(localized: "Not a schedule: no sigma is above 1")
        }
        if fromOne, s[0] != 1 {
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
