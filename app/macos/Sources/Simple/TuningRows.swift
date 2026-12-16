import SwiftUI
import AppKit

// The Tune panel's rows that stand for SEVERAL options -- a method and its
// modes (pi-H3's steps and decode), a switch and its tier (int8 GEMM's)
// -- as one capsule of buttons, Off first; and a few-step method's BADGE,
// what it runs on and how that stands here, a popover to download from.
// One planner for every host of the panel: the generation card, the
// Prompt Editor's settings, an Atlas generate node.

/// One button of a capsule: the options it sets, picked together.
struct TuneSegment: Identifiable {
    let id: String
    let label: String
    var help: String = ""
    var flags: [String: Bool] = [:]
    var choices: [String: String] = [:]
    /// The numbers it gives back to their defaults, which follow it
    /// (UltraFrame's noise, its upscaler's own).
    var resets: [String] = []
    /// Why it cannot be picked now; nil when it can.
    var blocked: String?
}

/// A capsule row: the options it stands for, its buttons and which one
/// the values are.
struct TuneCombo: Identifiable {
    let id: String
    let title: String
    /// The options it stands for (the panel shows no row of their own).
    let keys: [String]
    /// The switch Off turns off.
    let master: TuningOption
    let segments: [TuneSegment]
    let selected: String
    /// A number beside it: Sol's threshold, VDN's reach.
    var trailing: TuningOption?
    /// The whole row's: why none of it can be changed now.
    var blocked: String?
    /// A few-step method's: its parts, as the badge lists them -- and the
    /// modes to pick first when nothing of it is here.
    var parts: [TuningPart] = []
    var recommended: [String] = []
    /// Options with no row while it stands as it does: shown by another
    /// row of its own, or of no use now.
    var hidden: [String] = []
}

/// A menu row with a number beside it: UltraFrame's pixel upscaler and
/// the refine's noise.
struct TuneMenuRow: Identifiable {
    let id: String
    let title: String
    let option: TuningOption
    let items: [CapsuleMenu.Item]
    let number: TuningOption?
}

/// A row of the panel: one option, a capsule of several, or a menu and
/// its number.
enum TuneRow: Identifiable {
    case option(TuningOption)
    case combo(TuneCombo)
    case menu(TuneMenuRow)
    var id: String {
        switch self {
        case .option(let o): o.key
        case .combo(let c): c.id
        case .menu(let m): m.id
        }
    }
}

/// How a method's parts stand: every part it needs here (or one of the
/// one-of's, a mode's), some on their way, or not.
enum PartsStatus { case ready, coming, missing }

enum TuneRows {
    /// The Steps group's order: HyperFlow H3 Flash under HyperFlow.
    static let stepsOrder = ["steps", "hyperflow", "hyperflow_flash",
                             "pika_flex", "anyflow2", "pi_h3",
                             "ultraframe", "ultraframe_upscaler",
                             "ultraframe_pixel",
                             "ultraframe_vae", "taomate",
                             "two_pass", "two_pass_scale",
                             "two_pass_upscaler", "two_pass_pixel",
                             "two_pass_noise", "two_pass_steps",
                             "two_pass_sigmas"]

    /// `opts` (one group's) as rows: the capsules first claim their
    /// options, the rest are rows of their own, in the core's order.
    static func plan(_ opts: [TuningOption], _ info: TuningInfo) -> [TuneRow] {
        var found: [String: TuneCombo] = [:]
        var claimed: Set<String> = []
        for p in ["", "regenerate_"] {
            for c in combos(prefix: p, opts, info) {
                found[c.keys[0]] = c
                claimed.formUnion(c.keys)
                claimed.formUnion(c.hidden)
            }
        }
        var rows: [TuneRow] = []
        for o in opts {
            // Two Passes off: its switch alone.
            if o.needs == "two_pass", info.tuning.flags["two_pass"] != true {
                continue
            }
            if let c = found[o.key] {
                rows.append(.combo(c))
                if let m = pixelRow(after: c, opts, info) {
                    rows.append(.menu(m))
                }
            } else if !claimed.contains(o.key) {
                rows.append(.option(o))
            }
        }
        // The listed keys in their order, then the rest as they came.
        let order = Dictionary(uniqueKeysWithValues:
            stepsOrder.enumerated().map { ($1, $0) })
        return rows.enumerated().sorted { a, b in
            let ka = order[TuningPanel.own(a.element.id)] ?? 1000 + a.offset
            let kb = order[TuningPanel.own(b.element.id)] ?? 1000 + b.offset
            return ka < kb
        }.map(\.element)
    }

    // ---- UltraFrame's pixel upscaler ------------------------------------

    /// Why a pixel upscaler cannot be picked now; nil when it can.
    static func pixelBlocked(_ u: TuningOption, _ v: String,
                             _ t: Tuning) -> String? {
        if modeReady(u.parts, mode: v), !TuningPanel.isWithheld(u, v, t) {
            return nil
        }
        return u.parts.first { $0.mode == v }?.coming == true
            ? String(localized: "Needs a newer engine: update Valtz")
            : String(localized: "Not downloaded: its mark beside the row lists what it needs")
    }

    /// Under Enlarge Draft's capsule at Pixel: the upscalers in a menu --
    /// those not here greyed, saying so -- and the refine's noise.
    private static func pixelRow(after c: TuneCombo, _ opts: [TuningOption],
                                 _ info: TuningInfo) -> TuneMenuRow? {
        let u = c.master
        guard ["ultraframe_upscaler", "two_pass_upscaler"]
                .contains(TuningPanel.own(u.key)),
              c.selected == "pixel" else { return nil }
        let items = u.choices.filter { $0 != "latent" }.map { v in
            let label = TuningPanel.choiceLabel(u.key, v)
            let off = pixelBlocked(u, v, info.tuning) != nil
            let here = modeReady(u.parts, mode: v)
            return CapsuleMenu.Item(
                value: v,
                label: off && !here
                    ? String(localized: "\(label) (not downloaded)") : label,
                disabled: off)
        }
        return TuneMenuRow(
            id: u.key == "two_pass_upscaler" ? "two_pass_pixel"
                : "ultraframe_pixel",
            title: String(localized: "Upscaler"),
            option: u, items: items,
            number: u.key == "two_pass_upscaler" ? nil : opts.first {
                TuningPanel.own($0.key) == "ultraframe_noise" })
    }

    // ---- the capsules ---------------------------------------------------

    private static func combos(prefix p: String, _ opts: [TuningOption],
                               _ info: TuningInfo) -> [TuneCombo] {
        let t = info.tuning
        func opt(_ k: String) -> TuningOption? {
            opts.first { $0.key == p + k }
        }
        /// Flags by key, those of options not there left out.
        func flags(_ pairs: [(TuningOption?, Bool)]) -> [String: Bool] {
            var d: [String: Bool] = [:]
            for (o, v) in pairs { if let o { d[o.key] = v } }
            return d
        }
        /// A sub-option's own reason it cannot be had.
        func lacks(_ o: TuningOption?) -> String? {
            guard let o, !o.available else { return nil }
            return TuningPanel.why(o.why)
        }
        let off = TuneSegment(id: "off", label: String(localized: "Off"))
        var out: [TuneCombo] = []

        func combo(_ master: TuningOption, _ keys: [TuningOption?],
                   _ segs: [TuneSegment], selected: String,
                   trailing: TuningOption? = nil,
                   recommended: [String] = []) -> TuneCombo {
            let block = TuningPanel.blocker(master, info)
            return TuneCombo(
                id: master.key, title: TuningPanel.title(master),
                keys: ([master] + keys.compactMap { $0 }
                       + [trailing].compactMap { $0 }).map(\.key),
                master: master, segments: [off] + segs,
                selected: t.flags[master.key] ?? false ? selected : "off",
                trailing: trailing, blocked: block, parts: master.parts,
                recommended: recommended)
        }
        /// The value picked for a choice segment: the one the values are.
        func picked(_ segs: [TuneSegment]) -> String {
            segs.first { s in
                s.flags.allSatisfy { (t.flags[$0.key] ?? false) == $0.value }
                    && s.choices.allSatisfy { k, v in
                        (t.choices[k] ?? opts.first { $0.key == k }?
                            .choices.first ?? "") == v
                    }
            }?.id ?? segs.first?.id ?? "off"
        }
        /// A method's mode: picked with its master on, blocked while its
        /// parts are not here.
        func mode(_ master: TuningOption, _ id: String, _ label: String,
                  help: String = "", flags: [String: Bool] = [:],
                  choices: [String: String] = [:],
                  part: String? = nil) -> TuneSegment {
            var f = flags
            f[master.key] = true
            let ready = master.parts.isEmpty
                || modeReady(master.parts, mode: part)
            return TuneSegment(
                id: id, label: label, help: help, flags: f,
                choices: choices,
                blocked: ready ? nil
                    : String(localized: "Not downloaded: its mark beside the row lists what it needs"))
        }

        // HyperFlow H3 Flash: Off, 4, 6, 8 steps.
        if let m = opt("hyperflow_flash"),
           let s = opt("hyperflow_flash_steps") {
            let segs = ["4", "6", "8"].filter(s.choices.contains).map { v in
                mode(m, v, String(localized: "\(v) Steps"),
                     help: TuningPanel.choiceNote(s.key, v),
                     choices: [s.key: v])
            }
            out.append(combo(m, [s], segs, selected: picked(segs)))
        }
        // pi-H3: Off, 2 or 4 steps, DWD or decoded by the VAE.
        if let m = opt("pi_h3"), let s = opt("pi_h3_steps") {
            let vae = opt("pi_h3_vae")
            let modes: [(String, String, String, Bool)] = [
                ("2-dwd", "2", String(localized: "2 DWD"), false),
                ("4-dwd", "4", String(localized: "4 DWD"), false),
                ("2", "2", String(localized: "2 VAE"), true),
                ("4", "4", String(localized: "4 VAE"), true),
            ]
            let segs = modes.filter { s.choices.contains($0.1)
                                      && (vae != nil || !$0.3) }
                .map { id, steps, label, decoded in
                    var f: [String: Bool] = [:]
                    if let vae { f[vae.key] = decoded }
                    return mode(m, id, label,
                                help: decoded
                                    ? String(localized: "Its VAE-decoded adapter: the clip decoded as usual")
                                    : String(localized: "DWD: its pixel head makes the frames, no VAE (recommended)"),
                                flags: f, choices: [s.key: steps],
                                part: id)
                }
            out.append(combo(m, [s, vae], segs, selected: picked(segs),
                             recommended: ["4-dwd", "2-dwd", "4", "2"]))
        }
        // DWD UltraFrame: Off, Fast, Cinema, Draft.
        if let m = opt("ultraframe"), let s = opt("ultraframe_mode") {
            let noise = opt("ultraframe_noise")
            let segs = s.choices.map { v in
                var g = mode(m, v, TuningPanel.choiceLabel(s.key, v),
                             choices: [s.key: v])
                g.resets = [noise?.key].compactMap { $0 }
                return g
            }
            out.append(combo(m, [s], segs, selected: picked(segs)))
            // What enlarges its draft: Latent or Pixel -- a choice with no
            // Off. Pixel's own row, its upscaler and the refine's noise,
            // follows it (`pixelRow`); Latent, the mode's own noise.
            if let u = opt("ultraframe_upscaler") {
                let now = t.choices[u.key] ?? "latent"
                let pixel = u.choices.filter { $0 != "latent" }
                let ready = pixel.filter { pixelBlocked(u, $0, t) == nil }
                let ways = [
                    TuneSegment(
                        id: "latent",
                        label: TuningPanel.choiceLabel(u.key, "latent"),
                        help: TuningPanel.choiceNote(u.key, "latent"),
                        choices: [u.key: "latent"],
                        resets: [noise?.key].compactMap { $0 }),
                    TuneSegment(
                        id: "pixel", label: String(localized: "Pixel"),
                        help: String(localized: "Its frames, by the upscaler picked below"),
                        choices: [u.key: now != "latent"
                                    ? now : ready.first ?? "latent"],
                        blocked: ready.isEmpty
                            ? pixel.first.flatMap { pixelBlocked(u, $0, t) }
                            : nil),
                ]
                var c = TuneCombo(
                    id: u.key, title: TuningPanel.title(u),
                    keys: [u.key], master: u, segments: ways,
                    selected: now == "latent" ? "latent" : "pixel",
                    blocked: TuningPanel.blocker(u, info),
                    parts: u.parts)
                c.hidden = [noise?.key].compactMap { $0 }
                if now == "latent", let vae = opt("ultraframe_vae") {
                    c.hidden.append(vae.key)
                }
                out.append(c)
            }
        }
        // Two Passes' Enlarge Draft: Latent or Pixel, as UltraFrame's.
        if let u = opt("two_pass_upscaler") {
            let now = t.choices[u.key] ?? "latent"
            let pixel = u.choices.filter { $0 != "latent" }
            let ready = pixel.filter { pixelBlocked(u, $0, t) == nil }
            out.append(TuneCombo(
                id: u.key, title: TuningPanel.title(u), keys: [u.key],
                master: u, segments: [
                    TuneSegment(
                        id: "latent",
                        label: TuningPanel.choiceLabel(u.key, "latent"),
                        help: TuningPanel.choiceNote(u.key, "latent"),
                        choices: [u.key: "latent"],
                        blocked: pixelBlocked(u, "latent", t)),
                    TuneSegment(
                        id: "pixel", label: String(localized: "Pixel"),
                        help: String(localized: "Its frames, by the upscaler picked below"),
                        choices: [u.key: now != "latent"
                                    ? now : ready.first ?? "latent"],
                        blocked: ready.isEmpty
                            ? pixel.first.flatMap { pixelBlocked(u, $0, t) }
                            : nil),
                ],
                selected: now == "latent" ? "latent" : "pixel",
                blocked: TuningPanel.blocker(u, info), parts: u.parts))
        }
        // TaoMate: Off, LoRA Only, Full Streaming.
        if let m = opt("taomate") {
            let lora = opt("taomate_lora")
            var segs: [TuneSegment] = []
            if let lora {
                segs.append(mode(m, "lora", String(localized: "LoRA Only"),
                                 help: TuningPanel.note(lora),
                                 flags: [lora.key: true]))
                segs.append(mode(m, "stream",
                                 String(localized: "Full Streaming"),
                                 help: TuningPanel.note(m),
                                 flags: [lora.key: false]))
            } else {
                segs.append(mode(m, "stream",
                                 String(localized: "Full Streaming")))
            }
            out.append(combo(m, [lora], segs, selected: picked(segs)))
        }
        // VDN's branch and its reach, one row.
        if let m = opt("vdn") {
            let r = opt("vdn_range")
            let segs = [mode(m, "on", String(localized: "On"))]
            out.append(combo(m, [], segs, selected: "on", trailing: r))
        }
        // Sol-Attn: Off, Diagonal, Exact -- its threshold beside it.
        if let m = opt("sol_attn") {
            let fl = opt("sol_threshold")
            let segs: [TuneSegment] = fl.map { fl in
                fl.choices.map { v in
                    TuneSegment(id: v,
                                label: TuningPanel.choiceLabel(fl.key, v),
                                help: TuningPanel.choiceNote(fl.key, v),
                                flags: [m.key: true],
                                choices: [fl.key: v], blocked: lacks(fl))
                }
            } ?? [TuneSegment(id: "on", label: String(localized: "On"),
                              flags: [m.key: true])]
            out.append(combo(m, [fl], segs, selected: picked(segs),
                             trailing: opt("sol_tau")))
        }
        // SageAttention: Off, QK, + P·V, + Prompt and Sound.
        if let m = opt("sage_attn") {
            let pv = opt("sage_pv8"), all = opt("sage_pv8_all_rows")
            var segs = [TuneSegment(
                id: "qk", label: String(localized: "QK"),
                help: TuningPanel.note(m),
                flags: flags([(m, true), (pv, false), (all, false)]))]
            if let pv {
                segs.append(TuneSegment(
                    id: "pv", label: String(localized: "+ P·V"),
                    help: TuningPanel.note(pv),
                    flags: flags([(m, true), (pv, true), (all, false)]),
                    blocked: lacks(pv)))
            }
            if let pv, let all {
                segs.append(TuneSegment(
                    id: "all", label: String(localized: "+ Prompt and Sound"),
                    help: TuningPanel.note(all),
                    flags: [m.key: true, pv.key: true, all.key: true],
                    blocked: lacks(pv) ?? lacks(all)))
            }
            out.append(combo(m, [pv, all], segs, selected: picked(segs)))
        }
        // int8 GEMM and the VAE's: Off, then each tier.
        for k in ["i8_gemm", "vae_i8_gemm"] {
            guard let m = opt(k) else { continue }
            let tier = opt(k + "_tier")
            let segs: [TuneSegment] = tier.map { tr in
                tr.choices.map { v in
                    TuneSegment(
                        id: v, label: tierLabel(v),
                        help: TuningPanel.choiceLabel(tr.key, v),
                        flags: [m.key: true], choices: [tr.key: v],
                        blocked: TuningPanel.isWithheld(tr, v, t)
                            ? String(localized: "Not with ANE FFN on")
                            : lacks(tr))
                }
            } ?? [TuneSegment(id: "on", label: String(localized: "On"),
                              flags: [m.key: true])]
            out.append(combo(m, [tier], segs, selected: picked(segs)))
        }
        // The Neural Engine: Off, FFN, + QKV.
        if let m = opt("ane_ffn") {
            let qkv = opt("ane_qkv")
            var segs = [TuneSegment(
                id: "ffn", label: String(localized: "FFN"),
                help: TuningPanel.note(m),
                flags: flags([(m, true), (qkv, false)]))]
            if let qkv {
                segs.append(TuneSegment(
                    id: "qkv", label: String(localized: "+ QKV"),
                    help: TuningPanel.note(qkv),
                    flags: [m.key: true, qkv.key: true],
                    blocked: lacks(qkv)))
            }
            out.append(combo(m, [qkv], segs, selected: picked(segs)))
        }
        // Its int8: Off, then each tier.
        if let m = opt("ane_int8") {
            let tier = opt("ane_int8_tier")
            let segs: [TuneSegment] = tier.map { tr in
                tr.choices.map { v in
                    TuneSegment(id: v, label: tierLabel(v),
                                help: TuningPanel.choiceLabel(tr.key, v),
                                flags: [m.key: true],
                                choices: [tr.key: v])
                }
            } ?? [TuneSegment(id: "on", label: String(localized: "On"),
                              flags: [m.key: true])]
            var c = combo(m, [tier], segs, selected: picked(segs))
            // Set by the int8 tier: the capsule shows what it set.
            if let tier,
               info.setBy[tier.key] != nil || info.setBy[m.key] != nil {
                c.blocked = TuningPanel.blocker(tier, info)
                    ?? TuningPanel.blocker(m, info)
            }
            out.append(c)
        }
        return out
    }

    /// A tier as a capsule names it -- short; its full name the help's.
    static func tierLabel(_ v: String) -> String {
        switch v {
        case "accurate": String(localized: "Accurate")
        case "fast": String(localized: "Fast")
        case "token": String(localized: "tune.tier.token",
                                    defaultValue: "Token")
        case "token_plain": String(localized: "tune.tier.token_plain",
                                          defaultValue: "Token Plain")
        default: v
        }
    }

    // ---- a method's parts -------------------------------------------------

    /// Its mode `mode` (nil: the method as a whole) can run: every part it
    /// needs here or coming, one of the one-of's, the mode's own.
    static func modeReady(_ parts: [TuningPart], mode: String?) -> Bool {
        let needs = parts.filter { $0.role == "needs" }
        let oneOf = parts.filter { $0.role == "one_of" }
        let modes = parts.filter { $0.role == "mode" }
        guard needs.allSatisfy(\.coming),
              oneOf.isEmpty || oneOf.contains(where: \.coming) else {
            return false
        }
        if let mode {
            return modes.first { $0.mode == mode }?.coming ?? true
        }
        return modes.isEmpty || modes.contains(where: \.coming)
    }

    static func status(_ parts: [TuningPart]) -> PartsStatus {
        guard modeReady(parts, mode: nil) else { return .missing }
        // Ready on what is here alone, or only once a download lands.
        let needs = parts.filter { $0.role == "needs" }
        let oneOf = parts.filter { $0.role == "one_of" }
        let modes = parts.filter { $0.role == "mode" }
        let now = needs.allSatisfy(\.here)
            && (oneOf.isEmpty || oneOf.contains(where: \.here))
            && (modes.isEmpty || modes.contains(where: \.here))
        return now ? .ready : .coming
    }

    /// What its popover picks first: nothing for a method that runs; else
    /// what it needs that is not here, the first one-of, the first
    /// recommended mode.
    static func preselect(_ parts: [TuningPart], recommended: [String])
        -> Set<String> {
        guard !modeReady(parts, mode: nil) else { return [] }
        var s = Set(parts.filter { $0.role == "needs" && !$0.coming
                                   && !$0.gated }.map(\.id))
        let oneOf = parts.filter { $0.role == "one_of" }
        if !oneOf.contains(where: \.coming),
           let first = oneOf.first(where: { !$0.gated }) {
            s.insert(first.id)
        }
        let modes = parts.filter { $0.role == "mode" }
        if !modes.contains(where: \.coming) {
            let order = recommended + modes.map(\.mode)
            if let m = order.lazy.compactMap({ r in
                modes.first { $0.mode == r && !$0.gated }
            }).first {
                s.insert(m.id)
            }
        }
        return s
    }

    /// A mode as the parts list names it.
    static func modeLabel(_ mode: String) -> String {
        switch mode {
        case "4-dwd": String(localized: "4 Steps DWD")
        case "2-dwd": String(localized: "2 Steps DWD")
        case "4": String(localized: "4 Steps VAE")
        case "2": String(localized: "2 Steps VAE")
        case "latent", "relayvsr", "relayvsr-x2", "kandinsky",
             "ultrasharp":
            TuningPanel.choiceLabel("ultraframe_upscaler", mode)
        default: mode
        }
    }
}

/// The capsule of buttons: Off first, the one the values are filled -- the
/// accent where something is on -- those that cannot be picked faded.
struct TuneCapsules: View {
    let segments: [TuneSegment]
    let selected: String
    var disabled = false
    let pick: (TuneSegment) -> Void

    var body: some View {
        HStack(spacing: 1) {
            ForEach(segments) { s in
                let on = s.id == selected
                let faded = disabled || s.blocked != nil
                Button { pick(s) } label: {
                    Text(verbatim: s.label)
                        .font(.system(size: 11, weight: on ? .semibold
                                                           : .regular))
                        .lineLimit(1)
                        .fixedSize()
                        .foregroundStyle(
                            on ? (s.id == "off" ? Color.primary : .white)
                            : faded ? Color.secondary.opacity(0.55)
                            : Color.primary)
                        .padding(.horizontal, 9)
                        .frame(height: 20)
                        .background {
                            if on {
                                Capsule().fill(s.id == "off"
                                    ? Color.primary.opacity(0.14)
                                    : Color.accentColor)
                            }
                        }
                        .contentShape(Capsule())
                }
                .buttonStyle(.plain)
                .disabled(faded || on)
                .help(s.blocked ?? s.help)
                .accessibilityAddTraits(on ? .isSelected : [])
            }
        }
        .padding(2)
        .background(Capsule().fill(Color.primary.opacity(0.06)))
        .overlay(Capsule().strokeBorder(Color.primary.opacity(0.10)))
        .opacity(disabled ? 0.6 : 1)
        .animation(.smooth(duration: 0.18), value: selected)
    }
}

/// A few-step method's mark: a green tick in a circle where it runs here
/// (some of its modes at least), an arrow while what it needs is coming,
/// a yellow triangle where it is not here. Clicked, its parts.
struct MethodBadge: View {
    let title: String
    let parts: [TuningPart]
    var recommended: [String] = []
    let host: any TuningHost
    @State private var open = false

    var body: some View {
        let st = TuneRows.status(parts)
        Button { open.toggle() } label: {
            Image(systemName: st == .ready ? "checkmark.circle.fill"
                  : st == .coming ? "arrow.down.circle.fill"
                  : "exclamationmark.triangle.fill")
                .foregroundStyle(st == .ready ? Color.green
                                 : st == .coming ? Color.blue
                                 : Color.yellow)
                .imageScale(.medium)
        }
        .buttonStyle(.borderless)
        .help(st == .ready
              ? String(localized: "Here. Click for its parts, to download more")
              : st == .coming
              ? String(localized: "Downloading. Click for its parts")
              : String(localized: "Not downloaded. Click for what it needs, to download it"))
        .popover(isPresented: $open, arrowEdge: .trailing) {
            MethodPartsView(title: title, parts: parts,
                            recommended: recommended, host: host)
        }
    }
}

/// A method's parts: what it needs, one of which, each mode's -- each
/// with how it stands, its download's progress; those not here picked to
/// download at once.
struct MethodPartsView: View {
    let title: String
    let parts: [TuningPart]
    let recommended: [String]
    let host: any TuningHost
    @State private var chosen: Set<String> = []

    var body: some View {
        let app = host.tuningApp
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text(verbatim: title).font(.headline)
                Spacer()
                Text(statusText).font(.caption).foregroundStyle(.secondary)
            }
            section(String(localized: "Needs"), parts.filter { $0.role == "needs" }, app)
            section(String(localized: "One of these"),
                    parts.filter { $0.role == "one_of" }, app)
            section(String(localized: "Modes: each its own download"),
                    modesInOrder, app)
            Divider()
            HStack {
                let gb = parts.filter { chosen.contains($0.id) }
                    .reduce(0) { $0 + $1.diskGb }
                Text(chosen.isEmpty ? String(localized: "Pick what to download")
                     : String(localized: "\(gbText(gb)) to download"))
                    .font(.caption)
                    .foregroundStyle(.secondary)
                Spacer()
                Button("Download Selected") {
                    for id in chosen { app?.download(model: id) }
                    chosen = []
                }
                .disabled(chosen.isEmpty || app == nil)
                .keyboardShortcut(.defaultAction)
            }
        }
        .controlSize(.small)
        .padding(14)
        .frame(width: 460)
        .onAppear {
            chosen = TuneRows.preselect(parts, recommended: recommended)
        }
    }

    private var statusText: String {
        switch TuneRows.status(parts) {
        case .ready: String(localized: "Ready")
        case .coming: String(localized: "Downloading")
        case .missing: String(localized: "Not downloaded")
        }
    }

    private var modesInOrder: [TuningPart] {
        let modes = parts.filter { $0.role == "mode" }
        let order = recommended + modes.map(\.mode)
        var seen: Set<String> = []
        return order.compactMap { m in
            guard !seen.contains(m) else { return nil }
            seen.insert(m)
            return modes.first { $0.mode == m }
        }
    }

    @ViewBuilder
    private func section(_ title: String, _ list: [TuningPart],
                         _ app: AppModel?) -> some View {
        if !list.isEmpty {
            VStack(alignment: .leading, spacing: 5) {
                Text(title)
                    .font(.caption.weight(.semibold))
                    .foregroundStyle(.secondary)
                ForEach(list) { p in row(p, app) }
            }
        }
    }

    private func row(_ p: TuningPart, _ app: AppModel?) -> some View {
        let job = app?.jobs.values.first {
            $0.purpose == "download" && $0.model == p.id
                && ($0.state == "queued" || $0.state == "running")
        }
        let can = !p.coming && !p.gated && job == nil
        return HStack(spacing: 8) {
            Toggle(p.name, isOn: Binding(
                get: { chosen.contains(p.id) },
                set: { on in
                    if on { chosen.insert(p.id) } else { chosen.remove(p.id) }
                }))
                .labelsHidden()
                .toggleStyle(.checkbox)
                .disabled(!can)
            // A mode's name first, its file's under it with its size.
            VStack(alignment: .leading, spacing: 1) {
                Text(verbatim: p.mode.isEmpty ? p.name
                     : TuneRows.modeLabel(p.mode))
                    .lineLimit(1)
                    .truncationMode(.middle)
                Text(verbatim: p.mode.isEmpty ? gbText(p.diskGb)
                     : "\(p.name) · \(gbText(p.diskGb))")
                    .font(.caption2)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                    .truncationMode(.middle)
            }
            .help(p.name)
            Spacer(minLength: 8)
            if let job {
                PhaseBar(fraction: job.phase?.fraction)
                    .frame(width: 60)
                Text(verbatim: job.phase?.percent ?? "")
                    .font(.caption.monospacedDigit())
                    .fixedSize()
            } else if p.here {
                Label("Downloaded", systemImage: "checkmark.circle.fill")
                    .labelStyle(.titleAndIcon)
                    .font(.caption)
                    .foregroundStyle(.green)
            } else if p.gated {
                Text("Gated: download it in Settings › Capabilities")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                    .frame(maxWidth: 150, alignment: .trailing)
            } else if p.state == "partial" {
                Text("Partly downloaded")
                    .font(.caption)
                    .foregroundStyle(.orange)
            } else {
                Text("Not downloaded")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
        }
    }

    private func gbText(_ gb: Double) -> String {
        let v = gb.formatted(.number.precision(.fractionLength(1)))
        return String(localized: "\(v) GB")
    }
}

// ---- capsule menus and fields ----------------------------------------------

/// A pop-up menu drawn as the panel's capsules are: its value and a
/// chevron in a capsule; its items a menu, the one chosen checked, those
/// that cannot be chosen greyed.
struct CapsuleMenu: View {
    struct Item: Identifiable {
        let value: String
        let label: String
        var disabled = false
        /// A divider after it.
        var divider = false
        var id: String { value }
    }
    let title: String
    let items: [Item]
    let selection: String
    let choose: (String) -> Void

    var body: some View {
        Menu {
            ForEach(items) { item in
                Button {
                    choose(item.value)
                } label: {
                    if item.value == selection {
                        Label(item.label, systemImage: "checkmark")
                    } else {
                        Text(verbatim: item.label)
                    }
                }
                .disabled(item.disabled)
                if item.divider { Divider() }
            }
        } label: {
            HStack(spacing: 6) {
                Text(verbatim: items.first { $0.value == selection }?.label
                     ?? selection)
                    .lineLimit(1)
                Image(systemName: "chevron.up.chevron.down")
                    .font(.system(size: 8, weight: .semibold))
                    .foregroundStyle(.secondary)
            }
            .font(.system(size: 11))
            .foregroundStyle(Color.primary)
            .padding(.horizontal, 10)
            .frame(height: 22)
            .background(Capsule().fill(Color.primary.opacity(0.06)))
            .overlay(Capsule().strokeBorder(Color.primary.opacity(0.12)))
            .contentShape(Capsule())
        }
        .menuStyle(.button)
        .buttonStyle(.plain)
        .menuIndicator(.hidden)
        .fixedSize()
        .accessibilityLabel(Text(verbatim: title))
    }
}

/// A text field drawn as the panel's capsules are: plain, in a capsule,
/// ringed in the accent while it has the keyboard.
struct CapsuleField: ViewModifier {
    var focused: Bool
    var wrong = false

    func body(content: Content) -> some View {
        // A line's height a capsule; a taller field the same ends, its
        // corners a line's.
        let shape = RoundedRectangle(cornerRadius: 11, style: .continuous)
        content
            .textFieldStyle(.plain)
            .padding(.horizontal, 8)
            .padding(.vertical, 3)
            .frame(minHeight: 22)
            .background(shape.fill(Color(nsColor: .textBackgroundColor)))
            .overlay(shape.strokeBorder(
                wrong ? Color.red
                : focused ? Color.accentColor : Color.primary.opacity(0.15),
                lineWidth: focused || wrong ? 2 : 1))
            .animation(.smooth(duration: 0.15), value: focused)
    }
}

extension View {
    func capsuleField(focused: Bool, wrong: Bool = false) -> some View {
        modifier(CapsuleField(focused: focused, wrong: wrong))
    }
}

extension View {
    /// Every button, pop-up, menu and segmented group under it drawn as
    /// a capsule (macOS's own border shape), as the Tune panel's
    /// capsules are: one look for Valtz's controls. Set at each window's
    /// root and each SwiftUI view AppKit hosts (an environment does not
    /// cross into one). A boxed text field takes `capsuleTextField()`;
    /// a grouped Form's fields have no box and keep none.
    func capsuleControls() -> some View {
        buttonBorderShape(.capsule)
    }
}

/// A text field in a capsule: the box `.roundedBorder` draws, round at
/// its ends, ringed in the accent while it has the keyboard.
struct CapsuleTextField: ViewModifier {
    @FocusState private var focused: Bool

    func body(content: Content) -> some View {
        content
            .textFieldStyle(.plain)
            .focused($focused)
            .capsuleField(focused: focused)
    }
}

extension View {
    func capsuleTextField() -> some View { modifier(CapsuleTextField()) }
}

/// An AppKit control drawn as the SwiftUI ones are.
@MainActor
func capsuleShaped(_ c: NSControl) {
    if let b = c as? NSButton { b.borderShape = .capsule }
    if let s = c as? NSSegmentedControl { s.borderShape = .capsule }
    if let t = c as? NSTextField { t.borderShape = .capsule }
}

/// A row's (i): what the note column said -- clipped where the panel is
/// narrow -- in a bubble when it is clicked, with what the row is about.
struct TuneInfoBadge: View {
    let title: String
    let note: String
    var about: String = ""
    /// A clash or a missing file: the badge in red.
    var alarm = false
    @State private var open = false

    var body: some View {
        Button { open.toggle() } label: {
            Image(systemName: alarm ? "exclamationmark.circle.fill"
                                    : "info.circle")
                .foregroundStyle(alarm ? Color.red : Color.secondary)
                .imageScale(.medium)
        }
        .buttonStyle(.borderless)
        .help(note)
        .accessibilityLabel(Text("About \(title)"))
        .popover(isPresented: $open, arrowEdge: .bottom) {
            VStack(alignment: .leading, spacing: 8) {
                Text(verbatim: title).font(.headline)
                if !note.isEmpty {
                    Text(verbatim: note)
                        .foregroundStyle(alarm ? Color.red : Color.primary)
                        .textSelection(.enabled)
                }
                if !about.isEmpty, about != note {
                    Text(verbatim: about)
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .textSelection(.enabled)
                }
            }
            .fixedSize(horizontal: false, vertical: true)
            .frame(width: 320, alignment: .leading)
            .padding(14)
        }
    }
}

/// A control with its (i) after it.
struct InfoAfter: ViewModifier {
    let title: String
    let note: String
    var about: String = ""
    var alarm = false

    func body(content: Content) -> some View {
        HStack(spacing: 8) {
            content
            TuneInfoBadge(title: title, note: note, about: about, alarm: alarm)
        }
    }
}
