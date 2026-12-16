import AppKit
import SwiftUI

/// Settings › Capabilities: the model families as a tree (core
/// Controller::capability_tree). A family shows what it makes -- video,
/// video edits, pictures, picture edits, help with prompts, upscaling --
/// each icon checked where it works here now; under it, every resource it
/// runs with: its models, previews, LoRAs, branches and VAEs. Each can be
/// downloaded into the models folder Valtz manages, or LINKED where it
/// already is -- vpipe's models, ComfyUI's, Draw Things', anywhere.
struct CapabilitiesView: View {
    @Bindable var model: AppModel
    @State private var expanded: Set<String> = []
    /// What Settings' search finds (SettingsMarks): a family holding a
    /// model it finds is opened, as one a setting picked from its results
    /// lies in.
    @Environment(\.settingsQuery) private var query
    @Environment(\.settingsReveal) private var reveal

    var body: some View {
        ScrollViewReader { scroller in
        // A plain stack, not a List of DisclosureGroups: SwiftUI drives
        // such a List through an NSOutlineView, and Valtz 34 crashed in
        // it -- AppKit refusing a family's rows removed under a parent it
        // no longer held as SwiftUI's diff did (NSOutlineView
        // _validateParentRowEntry), as a model copied from a member
        // landed and the tree was read again. Here no outline keeps rows
        // of its own to fall out of step.
        //
        // And EAGER, not a LazyVStack: a lazy stack only estimates the
        // rows it has not laid out, so a family opened near the end, the
        // bottom in sight, made the page's height a guess, and AppKit
        // set the scroll offset from it -- Agentic helpers opened at the
        // bottom put the page at the top. The rows are a few hundred.
        ScrollView(.vertical) {
        VStack(alignment: .leading, spacing: 0) {
            SettingsHeader(page: .capabilities)
                .background(Color.primary.opacity(0.04),
                            in: RoundedRectangle(cornerRadius: 12,
                                                 style: .continuous))
                .padding(.bottom, 12)
            HStack {
                if let hw = model.hardware {
                    Text("\(hw.chip) · \(hw.ramGb) GB · \(model.engine)")
                        .font(.callout)
                        .foregroundStyle(.secondary)
                }
                Spacer()
                // Where downloads come from: vpipe's sources, when it has
                // more than one (ModelScope mirrors most of the models,
                // and is what mainland China reaches).
                if let tree = model.capabilityTree,
                   let sources = tree.downloadSources, sources.count > 1 {
                    Picker("Download From", selection: Binding(
                        get: { tree.downloadSource ?? "huggingface" },
                        set: { model.setDownloadSource($0) })) {
                        ForEach(sources) { Text($0.title).tag($0.name) }
                    }
                    .fixedSize()
                    .controlSize(.small)
                    .help("Where models are downloaded from. ModelScope mirrors most of them and can be reached from mainland China; a model it does not carry comes from Hugging Face. Either way it is the same files, in the same folder.")
                    .settingsMark(String(localized: "Download From"),
                                  String(localized: "Hugging Face"),
                                  String(localized: "ModelScope"))
                    .tourTarget("caps.source")
                }
                Button("Rescan") { model.rescanModels() }
                    .controlSize(.small)
                    .help("Look for models again")
                    .tourTarget("caps.rescan")
            }
            ForEach(model.capabilityTree?.families ?? []) { f in
                let open = expanded.contains(f.id)
                // The whole row opens and closes the family.
                Button { toggle(f.id) } label: {
                    HStack(spacing: 4) {
                        Image(systemName: "chevron.right")
                            .font(.system(size: 10, weight: .semibold))
                            .foregroundStyle(.secondary)
                            .rotationEffect(.degrees(open ? 90 : 0))
                            .frame(width: 14)
                        FamilyRow(family: f)
                            .padding(.leading, 2)
                    }
                    .padding(.vertical, 6)
                    .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(.isHeader)
                .accessibilityValue(open ? Text("Expanded")
                                         : Text("Collapsed"))
                .tourTarget("caps.family.\(f.id)")
                .id(f.id)
                if open {
                    ForEach(f.members) { m in
                        VStack(spacing: 0) {
                            Divider()
                            MemberRow(model: model, member: m)
                                .padding(.vertical, 6)
                        }
                        .padding(.leading, 18)
                        .id("\(f.id)/\(m.id)")
                    }
                }
                Divider()
            }
        }
        .padding(.horizontal, 20)
        .padding(.vertical, 12)
        }
        .onAppear {
            model.refreshMachine()
            // The first family open, the rest closed.
            if expanded.isEmpty, let f = model.capabilityTree?.families.first {
                expanded = [f.id]
            }
            openAsked(scroller)
        }
        // A family asked for (a preset's LoRA to download): opened.
        .onChange(of: model.capabilitiesFamily) { _, _ in
            openAsked(scroller)
        }
        // What the search finds inside a shut family, shown.
        .onChange(of: query, initial: true) { _, q in openFound(q) }
        // A setting picked from the search's results: its family opened
        // and scrolled to the top, its rows lit under it -- a List scrolls
        // to a row's own id, not one inside it, and not to a row of a
        // family just opened, so this page does it itself.
        // (initial: the page is made by the very pick that sets it.)
        .onChange(of: reveal, initial: true) { _, r in
            guard let r else { return }
            openFound(r.name, exact: true)
            guard let id = revealedRow(r.name) else { return }
            // Once the family just opened is laid out, and not animated:
            // sooner, or animated, the List scrolls nowhere.
            Task { @MainActor in
                try? await Task.sleep(for: .milliseconds(500))
                scroller.scrollTo(id, anchor: .top)
            }
        }
        // A gated model's Download: its license and the access token.
        .sheet(item: $model.gatedDownload) { m in
            GatedDownloadSheet(model: model, member: m)
        }
        // A compress asked for: what it replaces, what it costs.
        .alert(compressTitle, isPresented: Binding(
            get: { model.compressAsk != nil },
            set: { if !$0 { model.compressAsk = nil } })) {
            Button("Compress") {
                if let ask = model.compressAsk {
                    model.compress(model: ask.member.model, bits: ask.bits)
                }
                model.compressAsk = nil
            }
            // Both kept, to try the copy before the original goes.
            Button("Compress and Keep Original") {
                if let ask = model.compressAsk {
                    model.compress(model: ask.member.model, bits: ask.bits,
                                   keepOriginal: true)
                }
                model.compressAsk = nil
            }
            Button("Cancel", role: .cancel) { model.compressAsk = nil }
        } message: {
            Text(verbatim: compressMessage)
        }
        // A copy kept beside its original: one of them kept, the other
        // deleted.
        .alert(keepTitle, isPresented: Binding(
            get: { model.compressKeepAsk != nil },
            set: { if !$0 { model.compressKeepAsk = nil } })) {
            if let ask = model.compressKeepAsk {
                Button("Delete", role: .destructive) {
                    model.keepCompressed(model: ask.member.model,
                                         ask.compressed)
                    model.compressKeepAsk = nil
                }
            }
            Button("Cancel", role: .cancel) { model.compressKeepAsk = nil }
        } message: {
            Text(verbatim: keepMessage)
        }
        // A download's Cancel: what has come down is deleted -- or, while
        // it runs, paused instead.
        .alert(cancelTitle, isPresented: Binding(
            get: { model.downloadCancelAsk != nil },
            set: { if !$0 { model.downloadCancelAsk = nil } })) {
            if let m = model.downloadCancelAsk {
                Button(cancelRunning == nil ? String(localized: "Delete")
                       : String(localized: "Cancel Download"),
                       role: .destructive) {
                    model.cancelDownload(model: m.model)
                    model.downloadCancelAsk = nil
                }
                if cancelRunning != nil {
                    Button("Pause Instead") {
                        model.pauseDownload(model: m.model)
                        model.downloadCancelAsk = nil
                    }
                }
            }
            Button(cancelRunning == nil ? String(localized: "Keep")
                   : String(localized: "Keep Downloading"),
                   role: .cancel) { model.downloadCancelAsk = nil }
        } message: {
            Text(verbatim: cancelMessage)
        }
        }
    }

    /// The download the cancel alert asks about, while it runs.
    private var cancelRunning: JobInfo? {
        guard let m = model.downloadCancelAsk else { return nil }
        return model.jobs.values.first {
            $0.purpose == "download" && $0.model == m.model
                && ($0.state == "queued" || $0.state == "running")
        }
    }

    private var cancelTitle: String {
        guard let m = model.downloadCancelAsk else { return "" }
        return cancelRunning == nil
            ? String(localized: "Delete the paused download of \(m.name)?")
            : String(localized: "Cancel the download of \(m.name)?")
    }

    /// What goes: the bytes come down so far -- the download's own count
    /// while it runs, what is on disk once paused.
    private var cancelMessage: String {
        guard let m = model.downloadCancelAsk else { return "" }
        let style = ByteCountFormatStyle(style: .file)
        if let job = cancelRunning {
            guard let p = job.phase, p.phase == "download", p.done > 0 else {
                return String(localized: "What has come down so far is deleted. Pause it instead to go on later.")
            }
            let have = Int64(p.done).formatted(style)
            return String(localized: "The \(have) that has come down so far is deleted. Pause it instead to go on later.")
        }
        guard m.bytes > 0 else {
            return String(localized: "What has come down is deleted; downloading it again starts from the beginning.")
        }
        let have = m.bytes.formatted(style)
        return String(localized: "The \(have) that has come down is deleted; downloading it again starts from the beginning.")
    }

    private var compressTitle: String {
        guard let ask = model.compressAsk else { return "" }
        return String(localized: "Compress \(ask.member.name) to \(String(ask.bits))-bit?")
    }

    /// What the copy replaces and costs: the download deleted once the
    /// copy is checked; pictures a little different, 4 bits more so; the
    /// original a download away.
    private var compressMessage: String {
        guard let ask = model.compressAsk,
              let w = ask.member.compress?.widths.first(where: {
                  $0.bits == ask.bits })
        else { return "" }
        let style = ByteCountFormatStyle(style: .file)
        let now = ask.member.bytes.formatted(style)
        let copy = w.bytes.formatted(style)
        let quality = ask.bits == 4
            ? String(localized: "At 4 bits its results lose some detail and follow the prompt a little less closely.")
            : String(localized: "At 8 bits its results are very close to the original's.")
        let both = String(localized: "Or keep the original to try the copy first: both stay on disk, the copy in use, until you keep one of them in the compress menu.")
        return String(localized: "Its \(now) download is replaced by a copy of about \(copy), made here and checked before the download is deleted. \(quality) To have the original back, download it again.") + "\n\n" + both
    }

    private var keepTitle: String {
        guard let ask = model.compressKeepAsk,
              let c = ask.member.compressed else { return "" }
        let bits = String(c.bits)
        return ask.compressed
            ? String(localized: "Keep the \(bits)-bit copy of \(ask.member.name) and delete its original?")
            : String(localized: "Keep the original of \(ask.member.name) and delete its \(bits)-bit copy?")
    }

    /// What goes, and how to have it again.
    private var keepMessage: String {
        guard let ask = model.compressKeepAsk,
              let c = ask.member.compressed else { return "" }
        let style = ByteCountFormatStyle(style: .file)
        if ask.compressed {
            let size = c.originalBytes.formatted(style)
            return String(localized: "The original's \(size) is deleted. To have it back, download it again.")
        }
        let size = (c.bytes ?? 0).formatted(style)
        return String(localized: "The copy's \(size) is deleted. It can be compressed again later.")
    }

    /// The family asked for opened, and scrolled to the top: one far down
    /// the list (Listening) is otherwise opened out of sight.
    private func openAsked(_ scroller: ScrollViewProxy) {
        guard let f = model.capabilitiesFamily else { return }
        withAnimation(AppModel.motion) { _ = expanded.insert(f) }
        model.capabilitiesFamily = nil
        DispatchQueue.main.async {
            withAnimation(AppModel.motion) {
                scroller.scrollTo(f, anchor: .top)
            }
        }
    }

    /// The family a setting picked by `name` is in: the one it names, or
    /// the one holding a model of that label or name.
    private func revealedRow(_ name: String) -> String? {
        (model.capabilityTree?.families ?? []).first { f in
            f.name == name
                || f.members.contains { $0.label == name || $0.name == name }
        }?.id
    }

    /// The families holding a model `q` finds -- or, `exact`, the one
    /// whose model or own name it is -- opened.
    private func openFound(_ q: String, exact: Bool = false) {
        let found = (model.capabilityTree?.families ?? []).filter { f in
            f.members.contains { m in
                exact ? m.label == q || m.name == q
                      : SettingsSearchText.matches(m.label, q)
                        || SettingsSearchText.matches(m.name, q)
            }
        }
        let shut = found.map(\.id).filter { !expanded.contains($0) }
        guard !shut.isEmpty else { return }
        withAnimation(AppModel.motion) { expanded.formUnion(shut) }
    }

    private func toggle(_ id: String) {
        withAnimation(AppModel.motion) {
            if expanded.contains(id) { expanded.remove(id) }
            else { expanded.insert(id) }
        }
    }
}

/// A family: its name and what it makes, each feature an icon -- checked
/// where it works here now.
private struct FamilyRow: View {
    let family: CapabilityTree.Family

    var body: some View {
        HStack(spacing: 10) {
            Text(verbatim: family.name).font(.body.weight(.semibold))
                .settingsMark(family.name, scope: family.id)
            Spacer()
            HStack(spacing: 6) {
                ForEach(family.features) { FeatureBadge(feature: $0) }
            }
        }
        .padding(.vertical, 2)
    }
}

private struct FeatureBadge: View {
    let feature: CapabilityTree.Feature

    var body: some View {
        Image(systemName: Self.symbol(feature.feature))
            .font(.system(size: 13))
            .foregroundStyle(feature.available ? Color.accentColor
                                               : Color.secondary.opacity(0.6))
            .frame(width: 26, height: 22)
            .background(RoundedRectangle(cornerRadius: 5)
                .fill(feature.available ? Color.accentColor.opacity(0.12)
                                        : Color.primary.opacity(0.04)))
            .overlay(alignment: .bottomTrailing) {
                if feature.available {
                    Image(systemName: "checkmark.circle.fill")
                        .font(.system(size: 9))
                        .foregroundStyle(.white, .green)
                        .offset(x: 3, y: 3)
                }
            }
            .help(Self.name(feature.feature) + " — " + Self.why(feature.why))
            .accessibilityLabel(Text(verbatim: Self.name(feature.feature)))
            .accessibilityValue(Text(verbatim: Self.why(feature.why)))
    }

    static func symbol(_ f: String) -> String {
        switch f {
        case "video-gen": "film"
        case "video-edit": "film.stack"
        case "image-gen": "photo"
        case "image-edit": "wand.and.stars"
        case "audio-gen": "music.note"
        case "speech-gen": "waveform.and.person.filled"
        case "helper": "brain"
        case "video-upscale": "arrow.up.left.and.arrow.down.right"
        case "image-upscale": "plus.magnifyingglass"
        case "audio-transcribe": "captions.bubble"
        case "video-summary": "text.below.photo"
        case "audio-separate": "music.mic"
        case "audio-separate-lead": "person.2.wave.2"
        case "micro-agent": "bolt"
        case "frame-interpolation": "film.stack.fill"
        default: "questionmark"
        }
    }

    static func name(_ f: String) -> String {
        switch f {
        case "video-gen": String(localized: "Video generation")
        case "video-edit": String(localized: "Video editing")
        case "image-gen": String(localized: "Image generation")
        case "image-edit": String(localized: "Image editing")
        case "audio-gen": String(localized: "Music generation")
        case "speech-gen": String(localized: "Speech generation, voice cloning")
        case "helper": String(localized: "Agentic helper")
        case "video-upscale": String(localized: "Video upscaling")
        case "image-upscale": String(localized: "Image upscaling")
        case "audio-transcribe": String(localized: "Transcription, sound events")
        case "video-summary": String(localized: "Video summary")
        case "audio-separate": String(localized: "Vocals and accompaniment")
        case "audio-separate-lead": String(localized: "Lead and backing vocals")
        case "micro-agent": String(localized: "Micro agent: names, a 2K pass's words")
        case "frame-interpolation": String(localized: "Frame interpolation, slow motion")
        default: f
        }
    }

    static func why(_ w: String) -> String {
        switch w {
        case "ready": String(localized: "ready")
        case "download": String(localized: "download a model to enable")
        case "memory": String(localized: "needs more memory")
        default: String(localized: "engine support in progress")
        }
    }
}

/// One resource: whether it is here, what it is, how big, where it is
/// kept -- and what can be done: download it, link it where it already
/// is, undo a link, show it in the Finder, open its page.
private struct MemberRow: View {
    @Bindable var model: AppModel
    let member: CapabilityTree.Member

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            row
            // Why its last download failed (a gated one refused, ...).
            if let why = model.downloadFailures[member.model],
               member.state != "installed", fetching == nil {
                Label {
                    Text(verbatim: why)
                } icon: {
                    Image(systemName: "exclamationmark.triangle.fill")
                }
                .font(.caption)
                .foregroundStyle(.orange)
                .padding(.leading, 26)
                .textSelection(.enabled)
            }
            // Its files as last checked (a link made or refused), and its
            // last compress: what was found, what it freed.
            if let check = model.modelChecks[member.model] {
                NotesView(notes: check.notes) {
                    model.modelChecks[member.model] = nil
                }
            }
            if let note = model.compressNotes[member.model], fetching == nil {
                NotesView(notes: [note]) {
                    model.compressNotes[member.model] = nil
                }
            }
            if let note = model.readSpeedNotes[member.model] {
                NotesView(notes: [note]) {
                    model.readSpeedNotes[member.model] = nil
                }
            }
        }
    }

    private var row: some View {
        let m = member
        return HStack(spacing: 10) {
            stateIcon
            VStack(alignment: .leading, spacing: 1) {
                Text(verbatim: m.label)
                Text(verbatim: m.name)
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
            .help(m.notes.isEmpty ? m.hfPath : m.notes)
            .settingsMark(m.label, m.name, scope: m.model)
            roleTag
            if let vs = m.versions {
                versionMenu(vs)
            }
            Spacer(minLength: 8)
            Text(verbatim: size)
                .font(.callout.monospacedDigit())
                .foregroundStyle(.secondary)
            readSpeedTag
            if !m.source.isEmpty {
                Text(verbatim: where_)
                    .font(.caption)
                    .padding(.horizontal, 6)
                    .padding(.vertical, 1)
                    .background(.quaternary, in: Capsule())
                    .help(m.path)
            }
            // A compressed copy in its download's place -- or beside
            // it, the one in use said.
            if let c = m.compressed {
                let bits = String(c.bits)
                let tint = c.copyInUse ? Color.accentColor : Color.secondary
                Text(verbatim: !c.besideOriginal
                     ? String(localized: "\(bits)-bit")
                     : c.copyInUse
                     ? String(localized: "\(bits)-bit · original kept")
                     : String(localized: "original · \(bits)-bit kept"))
                    .font(.caption.weight(.medium))
                    .foregroundStyle(tint)
                    .padding(.horizontal, 6)
                    .padding(.vertical, 1)
                    .background(tint.opacity(0.12), in: Capsule())
                    .help(compressedHelp(c))
            }
            // Parts from Draw Things checkpoints or ComfyUI files, the
            // rest from here.
            if let parts = m.parts, !parts.isEmpty {
                let gone = parts.values.filter { !$0.present }
                let tint = gone.isEmpty ? Color.accentColor : Color.orange
                // Short: the row has no room for the parts' names, which
                // the help gives.
                Text(verbatim: m.partsFromComfy ? "ComfyUI" : "Draw Things")
                    .lineLimit(1)
                    .fixedSize()
                    .font(.caption.weight(.medium))
                    .foregroundStyle(tint)
                    .padding(.horizontal, 6)
                    .padding(.vertical, 1)
                    .background(tint.opacity(0.12), in: Capsule())
                    .help(gone.isEmpty
                          ? (m.partsFromComfy
                             ? String(localized: "From ComfyUI (\(Self.partNames(parts.keys))): \(Self.partFiles(parts)). Its configs and tokenizer are laid in Valtz's models folder.")
                             : String(localized: "From Draw Things (\(Self.partNames(parts.keys))): \(Self.partFiles(parts)). Its configs and tokenizer come from the model's own files."))
                          : String(localized: "Not there any more: \(gone.map(\.path).joined(separator: ", "))"))
            }
            actions
        }
        .padding(.vertical, 2)
    }

    /// A line of versions' pop-up: Automatic (the newest here), or one
    /// by name -- each marked downloaded or not. Chosen, the row is that
    /// version: its Download, link and delete are that file's.
    private func versionMenu(_ vs: CapabilityTree.Versions) -> some View {
        let shown = member.version ?? ""
        return HStack(spacing: 4) {
            Menu {
                Button {
                    model.setModelVersion(line: vs.line, version: "")
                } label: {
                    if vs.chosen.isEmpty {
                        Label("Automatic (Newest Downloaded)",
                              systemImage: "checkmark")
                    } else {
                        Text("Automatic (Newest Downloaded)")
                    }
                }
                Divider()
                ForEach(vs.versions) { v in
                    Button {
                        model.setModelVersion(line: vs.line, version: v.model)
                    } label: {
                        let words = v.state == "installed"
                            ? String(localized: "\(v.version) · Downloaded")
                            : String(localized: "\(v.version) · Not Downloaded")
                        if vs.chosen == v.model {
                            Label(words, systemImage: "checkmark")
                        } else {
                            Text(verbatim: words)
                        }
                    }
                }
            } label: {
                Text(verbatim: shown)
                    .font(.caption.monospacedDigit())
            }
            .menuStyle(.borderlessButton)
            .fixedSize()
            .help(vs.chosen.isEmpty
                  ? String(localized: "Version \(shown), the newest downloaded. Choose another to run it.")
                  : String(localized: "Version \(shown), chosen. Automatic runs the newest downloaded."))
            if let n = vs.newer {
                Text("\(n.version) available")
                    .lineLimit(1)
                    .fixedSize()
                    .font(.caption.weight(.medium))
                    .foregroundStyle(Color.accentColor)
                    .padding(.horizontal, 6)
                    .padding(.vertical, 1)
                    .background(Color.accentColor.opacity(0.12),
                                in: Capsule())
                    .help("A newer version: choose it in the pop-up, then download it")
            }
        }
    }

    @ViewBuilder
    private var stateIcon: some View {
        switch member.state {
        case "installed" where member.isFrame:
            Image(systemName: "circle.lefthalf.filled")
                .foregroundStyle(Color.accentColor)
                .help("Configuration only: prompts and settings are ready, and a clip runs with a DiT given apart -- HyperFlow H3 Flash or pi-H3 in Favor's Custom, or one dropped on its Tune panel. Download brings its own weights.")
        case "installed":
            Image(systemName: "checkmark.circle.fill").foregroundStyle(.green)
                .help("Installed")
        case "partial":
            Image(systemName: "pause.circle")
                .foregroundStyle(.orange)
                .help("Paused or interrupted: Resume goes on from where it stopped")
        default:
            Image(systemName: "circle.dashed").foregroundStyle(.secondary)
                .help("Not installed")
        }
    }

    private var roleTag: some View {
        let t: String = switch member.role {
        case "assistant": String(localized: "Agentic helper")
        case "preview": String(localized: "Preview")
        case "lora": String(localized: "LoRA")
        case "branch": String(localized: "Branch")
        case "controlnet": String(localized: "ControlNet")
        case "vae": String(localized: "VAE")
        case "encoder": String(localized: "Encoder")
        case "prompt": String(localized: "Prompt guide")
        default: String(localized: "Model")
        }
        return Text(verbatim: t)
            .font(.caption2.weight(.medium))
            .foregroundStyle(.secondary)
            .padding(.horizontal, 5)
            .padding(.vertical, 1)
            .overlay(Capsule().strokeBorder(.quaternary))
    }

    /// Its size: as it is on disk, or about what a download would take.
    private var size: String {
        let style = ByteCountFormatStyle(style: .file)
        if member.isFrame {
            let est = Int64(member.diskGb * 1e9).formatted(style)
            return String(localized: "Configuration only · weights about \(est)")
        }
        if member.state == "installed" && member.bytes > 0 {
            return member.bytes.formatted(style)
        }
        let est = Int64(member.diskGb * 1e9).formatted(style)
        // Paused: how far it came.
        if member.state == "partial" && member.bytes > 0 && fetching == nil {
            let have = member.bytes.formatted(style)
            return String(localized: "\(have) of about \(est)")
        }
        return String(localized: "about \(est)")
    }

    private var where_: String {
        switch member.source {
        case "valtz": member.storage == "slow"
            ? String(localized: "Slow Storage") : String(localized: "Valtz")
        case "vpipe": String(localized: "vpipe")
        case "link": String(localized: "Linked")
        default: ""
        }
    }

    /// The download sources offered (vpipe's), more than one for a choice.
    private var sources: [CapabilityTree.DownloadSource] {
        model.capabilityTree?.downloadSources ?? []
    }

    /// Where a click on Download takes it from: the source chosen --
    /// passed over for Hugging Face where it does not carry the model.
    private var primarySource: String {
        let chosen = model.capabilityTree?.downloadSource ?? "huggingface"
        if member.sources == nil || member.path(on: chosen) != nil {
            return chosen
        }
        return "huggingface"
    }

    private func sourceTitle(_ name: String) -> String {
        sources.first { $0.name == name }?.title
            ?? String(localized: "Hugging Face")
    }

    /// Download (Resume, a paused one): from the source chosen at a
    /// click; its menu, with a choice of sources, from any that carries
    /// it -- each a source of the same files, into the same folder, so a
    /// download paused on one goes on from the other.
    @ViewBuilder
    private var downloadButton: some View {
        let m = member
        let resume = m.state == "partial"
        let from = primarySource
        let chosen = model.capabilityTree?.downloadSource ?? "huggingface"
        let help: String = !m.fits
            ? String(localized: "Needs a Mac with more memory")
            : m.isGated && from == "huggingface"
            ? String(localized: "Gated on Hugging Face: accept its license there, then download it with your access token")
            : m.isGated && from == "hf-mirror"
            ? String(localized: "Gated on Hugging Face: hf-mirror.com serves it only with a token given for the mirror (HF_MIRROR_TOKEN) -- Valtz never sends your Hugging Face token to it")
            : from != chosen
            ? String(localized: "Not on \(sourceTitle(chosen)): downloads from \(sourceTitle(from)) into the models folder Valtz manages")
            : sources.count > 1
            ? String(localized: "Download from \(sourceTitle(from)) into the models folder Valtz manages")
            : String(localized: "Download into the models folder Valtz manages")
        let copies = m.fleet ?? []
        // A slow models folder set: a download can go there instead (a
        // paused one goes on where it began).
        let slow = !resume && model.capabilityTree?.slowStorage != nil
        if let host = m.host, !host.isEmpty, copies.isEmpty, !slow {
            // Its makers' own file, not a hub's: no source to choose.
            Button(resume ? "Resume" : "Download") {
                model.startDownload(m, from: from)
            }
            .disabled(!m.fits)
            .help(String(localized: "Download from \(host), where its makers publish it -- not a model hub: Valtz fetches their file, checks it is the one it knows and keeps the weights in the models folder it manages"))
        } else if sources.count > 1 || !copies.isEmpty || slow {
            Menu {
                if let host = m.host, !host.isEmpty {
                    Button(resume ? "Resume from \(host)"
                                  : "Download from \(host)") {
                        model.startDownload(m, from: from)
                    }
                } else {
                    hubSources(m, resume: resume)
                }
                if slow {
                    Divider()
                    Button("Download to Slow Storage") {
                        model.startDownload(m, from: from, storage: "slow")
                    }
                    .disabled(model.capabilityTree?.slowStorage?.there
                              != true)
                    .help(model.capabilityTree?.slowStorage?.there == true
                          ? String(localized: "Download from \(sourceTitle(from)) into the slow models folder: for a model used now and then -- it loads more slowly from there")
                          : String(localized: "The slow models folder is not there: is its drive connected?"))
                }
                if !copies.isEmpty {
                    Divider()
                    ForEach(copies) { c in
                        if let bits = c.bits {
                            Button("Copy \(String(bits))-bit Compressed from \(c.name)") {
                                model.startDownload(m, from: c.source)
                            }
                            .help(copyHelp(c))
                        } else {
                            Button(resume ? "Resume from \(c.name)"
                                          : "Copy from \(c.name)") {
                                model.startDownload(m, from: c.source)
                            }
                            .help(copyHelp(c))
                        }
                        if slow {
                            // Straight into the slow models folder: no
                            // copy here first, then a move.
                            Group {
                                if let bits = c.bits {
                                    Button("Copy \(String(bits))-bit Compressed from \(c.name) to Slow Storage") {
                                        model.startDownload(m, from: c.source,
                                                            storage: "slow")
                                    }
                                } else {
                                    Button("Copy from \(c.name) to Slow Storage") {
                                        model.startDownload(m, from: c.source,
                                                            storage: "slow")
                                    }
                                }
                            }
                            .disabled(model.capabilityTree?.slowStorage?.there
                                      != true)
                            .help(model.capabilityTree?.slowStorage?.there == true
                                  ? String(localized: "Copy from \(c.name) into the slow models folder: for a model used now and then -- it loads more slowly from there")
                                  : String(localized: "The slow models folder is not there: is its drive connected?"))
                        }
                    }
                }
            } label: {
                Text(resume ? "Resume" : "Download")
            } primaryAction: {
                // A cable to a member that has it: the copy, faster than
                // any download.
                if let c = cabledCopy(copies) {
                    model.startDownload(m, from: c.source)
                } else {
                    model.startDownload(m, from: from)
                }
            }
            .menuStyle(.button)
            .fixedSize()
            .disabled(!m.fits)
            .help(cabledCopy(copies).map(copyHelp) ?? help)
        } else {
            Button(resume ? "Resume" : "Download") {
                model.startDownload(m, from: from)
            }
            .disabled(!m.fits)
            .help(help)
        }
    }

    /// The copy a click takes: over a cable, the original before a
    /// compressed copy (the widest first).
    private func cabledCopy(_ copies: [CapabilityTree.FleetCopy])
        -> CapabilityTree.FleetCopy?
    {
        copies.filter(\.thunderbolt)
            .min { ($0.bits ?? 99) > ($1.bits ?? 99) }
    }

    /// What a copy from a member does, and over what.
    private func copyHelp(_ c: CapabilityTree.FleetCopy) -> String {
        if let bits = c.bits {
            let size = ByteCountFormatter.string(
                fromByteCount: c.bytes ?? 0, countStyle: .file)
            return c.thunderbolt
                ? String(localized: "Copy the \(String(bits))-bit compressed copy \(c.name) made of it (\(size)) over Thunderbolt (\(String(c.cables)) cable(s), \(String(c.gbps)) Gb/s) -- it runs here as that copy, Download brings the original")
                : String(localized: "Copy the \(String(bits))-bit compressed copy \(c.name) made of it (\(size)) over the network -- it runs here as that copy, Download brings the original")
        }
        return c.thunderbolt
            ? String(localized: "Copy its files from \(c.name), a member of your fleet, over Thunderbolt (\(String(c.cables)) cable(s), \(String(c.gbps)) Gb/s) into the models folder Valtz manages")
            : String(localized: "Copy its files from \(c.name), a member of your fleet, over the network into the models folder Valtz manages")
    }

    /// The download sources carrying the model, as menu items.
    @ViewBuilder
    private func hubSources(_ m: CapabilityTree.Member,
                            resume: Bool) -> some View {
        ForEach(sources) { s in
            if let there = m.path(on: s.name) {
                Button(resume ? "Resume from \(s.title)"
                              : "Download from \(s.title)") {
                    model.startDownload(m, from: s.name)
                }
                .help(there == m.hfPath ? "" : String(localized: "There as \(there)"))
            } else {
                Button("Not on \(s.title)") {}
                    .disabled(true)
            }
        }
    }

    /// A download of it -- or, a quantized variant, its quantizing; a
    /// download, its compressing -- still running.
    private var fetching: JobInfo? {
        model.jobs.values.first {
            ($0.purpose == "download" || $0.purpose == "quantize"
             || $0.purpose == "compress" || $0.purpose == "relocate")
                && $0.model == member.model
                && ($0.state == "queued" || $0.state == "running")
        }
    }

    @ViewBuilder
    private var actions: some View {
        let m = member
        HStack(spacing: 6) {
            if let job = fetching {
                let stopping = job.purpose == "download"
                    ? model.downloadStopping[m.model] : nil
                PhaseBar(fraction: job.phase?.fraction)
                    .controlSize(.small)
                    .frame(width: 70)
                Text(verbatim: stopping.map {
                        $0 ? String(localized: "Cancelling…")
                            : String(localized: "Pausing…")
                     } ?? job.phase?.percent
                     ?? (job.purpose == "quantize"
                         ? String(localized: "Quantizing…")
                         : job.purpose == "compress"
                         ? String(localized: "Compressing…")
                         : job.purpose == "relocate"
                         ? moveCaption(job) : ""))
                    .font(.caption.monospacedDigit())
                    // Its own width: the row squeezed it to nothing.
                    .fixedSize()
                    .help(progressHelp(job))
                // A download PAUSED -- what came down kept, Resume going
                // on from there -- or CANCELLED, that deleted (asked
                // first).
                if job.purpose == "download" {
                    Button {
                        model.pauseDownload(model: m.model)
                    } label: {
                        Image(systemName: "pause.circle")
                    }
                    .buttonStyle(.borderless)
                    .disabled(stopping != nil)
                    .help("Pause the download: what has come down stays, and Resume goes on from there")
                    Button {
                        model.downloadCancelAsk = m
                    } label: {
                        Image(systemName: "xmark.circle")
                    }
                    .buttonStyle(.borderless)
                    .disabled(stopping == true)
                    .help("Cancel the download and delete what has come down")
                }
            } else if let q = m.quantize, m.state != "installed" {
                // Made here from its source -- no download of its own.
                Button("Quantize") { model.quantize(model: m.model) }
                    .disabled(!q.ready || !m.fits)
                    .help(q.ready
                          ? String(localized: "Quantize \(q.fromName) into it: \(String(q.bits))-bit, groups of \(String(q.groupSize)), in the models folder Valtz manages")
                          : String(localized: "Download \(q.fromName) first: this is quantized from it — or link a pack already made"))
            } else if m.state != "installed" || m.isFrame {
                downloadButton
                    .tourTarget("caps.member.\(m.model).download")
                if m.isGated {
                    Image(systemName: "lock.fill")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                        .help("Gated on Hugging Face: its license is accepted there first")
                }
                // Paused in the models folder Valtz manages: what came
                // down can go (asked first).
                if m.state == "partial" && m.source == "valtz" {
                    Button {
                        model.downloadCancelAsk = m
                    } label: {
                        Image(systemName: "xmark.circle")
                    }
                    .buttonStyle(.borderless)
                    .help("Delete what has come down of it")
                }
            }
            if testsReadSpeed && fetching == nil {
                readSpeedButton
            }
            if m.state == "installed", !m.isFrame, let c = m.compress,
               fetching == nil {
                compressMenu(c)
            }
            if let job = fetching, job.purpose == "relocate",
               job.phase?.phase != "deleting" {
                Button {
                    model.stopModelMove(m.model)
                } label: {
                    Image(systemName: "xmark.circle")
                }
                .buttonStyle(.borderless)
                .help("Stop the move: what was copied goes, the model where it was")
            }
            if fetching == nil { storageButton }
            Menu {
                ForEach(LinkPlace.found) { place in
                    Button(place.title) { link(from: place.url) }
                }
                Divider()
                Button("Choose a File or Folder…") { link(from: nil) }
                if m.state == "installed" && !m.isFrame {
                    Divider()
                    Button("Check Files") { model.checkModel(m.model) }
                }
                if m.source == "link" {
                    Divider()
                    Button("Unlink") { model.unlinkModel(m.model) }
                }
                if !(m.parts ?? [:]).isEmpty {
                    Divider()
                    if m.partsFromComfy {
                        Button("Unlink the ComfyUI Files") {
                            model.unlinkModel(m.model, parts: true)
                        }
                    } else {
                        Button("Unlink the Draw Things Files") {
                            model.unlinkModel(m.model, parts: true)
                        }
                    }
                }
            } label: {
                Image(systemName: "link")
            }
            .menuStyle(.borderlessButton)
            .fixedSize()
            .help("Use it from where it already is — its files checked first")
            .tourTarget("caps.member.\(m.model).link")
            if m.state == "installed" && !m.path.isEmpty {
                Button {
                    NSWorkspace.shared.activateFileViewerSelecting(
                        [URL(fileURLWithPath: m.path)])
                } label: { Image(systemName: "folder") }
                    .buttonStyle(.borderless)
                    .help("Show in Finder")
                    .tourTarget("caps.member.\(m.model).finder")
            }
            if let url = URL(string: m.url) {
                Link(destination: url) {
                    Image(systemName: "arrow.up.right.square")
                }
                // As the icons beside it, not the system's link blue.
                .foregroundStyle(.secondary)
                .help(m.site.map { Text("Open \($0)'s site") }
                      ?? Text("Open its page on Hugging Face"))
            }
        }
        .controlSize(.small)
    }

    /// Moved between the models folder and the slow one: a drive button
    /// while a slow folder is set and the model is in one of Valtz's own.
    @ViewBuilder
    private var storageButton: some View {
        let m = member
        if let slow = model.capabilityTree?.slowStorage,
           m.state == "installed", !m.isFrame,
           let at = m.storage, at == "fast" || at == "slow" {
            let toSlow = at == "fast"
            Button {
                model.moveModel(m, to: toSlow ? "slow" : "fast")
            } label: {
                Image(systemName: toSlow ? "externaldrive" : "internaldrive")
            }
            .buttonStyle(.borderless)
            .disabled(!slow.there || model.locations?.moving != nil)
            .help(!slow.there
                  ? String(localized: "The slow models folder is not there: is its drive connected?")
                  : toSlow
                  ? String(localized: "Move to Slow Storage: its files into the slow models folder, out of the models folder -- it loads more slowly from there")
                  : String(localized: "Move to the Models Folder: its files back from slow storage, to load at the models folder's speed"))
        }
    }

    /// A model's move, as it goes.
    private func moveCaption(_ job: JobInfo) -> String {
        switch job.phase?.phase {
        case "waiting": String(localized: "Waiting…")
        case "deleting": String(localized: "Deleting…")
        default: job.phase?.percent ?? String(localized: "Moving…")
        }
    }

    /// READ SPEED (DESIGN §8b): a model past 10 GB is tested for how fast
    /// its files come off where it is -- what a load of it waits for.
    private var testsReadSpeed: Bool {
        member.state == "installed" && member.bytes > 10_000_000_000
    }

    @ViewBuilder
    private var readSpeedButton: some View {
        if model.readSpeedTesting == member.model {
            ProgressView()
                .controlSize(.mini)
            Text("Testing…")
                .font(.caption)
                .fixedSize()
        } else {
            Button {
                model.testReadSpeed(member.model)
            } label: {
                Image(systemName: "gauge.with.dots.needle.67percent")
            }
            .buttonStyle(.borderless)
            .disabled(model.readSpeedTesting != nil)
            .help("Test how fast its files load from where they are: up to ten seconds of reads, past the memory cache")
        }
    }

    /// Its last test's figure, "2.8 GB/s" -- orange when other work
    /// shared the drive meanwhile.
    @ViewBuilder
    private var readSpeedTag: some View {
        if testsReadSpeed, let s = member.readSpeed, s.read > 0 {
            let rate = Self.rate(s.gbps)
            let tint = s.busy ? Color.orange : Color.secondary
            Text("\(rate) GB/s")
                .font(.caption.monospacedDigit())
                .foregroundStyle(tint)
                .padding(.horizontal, 6)
                .padding(.vertical, 1)
                .background(tint.opacity(0.12), in: Capsule())
                .fixedSize()
                .help(Self.readSpeedHelp(s))
        }
    }

    /// Two significant digits: 6.5, 0.45, 12.
    static func rate(_ gbps: Double) -> String {
        gbps.formatted(.number.precision(.significantDigits(2)))
    }

    /// What was read, from where, and what was left out.
    static func readSpeedHelp(_ s: CapabilityTree.ReadSpeed) -> String {
        let style = ByteCountFormatStyle(style: .file)
        let read = s.read.formatted(style)
        let total = s.total.formatted(style)
        let secs = s.seconds.formatted(.number.precision(.fractionLength(1)))
        let drives = s.places.map { p in
            let r = rate(p.gbps)
            return String(localized: "“\(p.volume.name)” (\(driveKind(p.volume))) at \(r) GB/s")
        }.joined(separator: "; ")
        var lines = [String(localized: "Read \(read) of its \(total) in \(secs) s, past the memory cache: \(drives)")]
        // How it was read: as the engine reads a model's tensors when it
        // loads it, or as plain files (none it reads so).
        let engine = s.engine ?? 0
        if s.read > 0 {
            lines.append(engine >= s.read
                ? String(localized: "Its tensors read as the engine reads them when it loads the model")
                : engine > 0
                ? String(localized: "Partly read as the engine loads the model, partly as plain files")
                : String(localized: "Read as plain files, not as the engine loads the model"))
        }
        if s.cached > 0 {
            let held = s.cached.formatted(style)
            lines.append(String(localized: "\(held) of it already in memory was not read"))
        }
        if s.busy {
            lines.append(String(localized: "Other work ran during the test and shared the drive: the figure may be low"))
        }
        return lines.joined(separator: "\n")
    }

    /// "internal", "external, USB, Samsung PSSD T7", "network share".
    static func driveKind(_ v: CapabilityTree.ReadSpeed.Volume) -> String {
        if v.network { return String(localized: "network share") }
        if v.isInternal { return String(localized: "internal") }
        let how = [v.link, v.device].filter { !$0.isEmpty }
        return ([String(localized: "external")] + how)
            .joined(separator: ", ")
    }

    /// What the row's percentage is of: a download's the WHOLE model --
    /// every file, "482.2 MB / 963.9 MB" (vpipe's model-fetch counts them
    /// as one) -- else the job's phase.
    private func progressHelp(_ job: JobInfo) -> String {
        guard let p = job.phase else { return job.title }
        let caption = p.caption(kind: .image)
        guard p.phase == "download", !p.detail.isEmpty else { return caption }
        return String(localized: "\(caption) (\(p.detail))")
    }

    /// COMPRESS (DESIGN §8b): its download replaced by a copy at 8 or 4
    /// bits, what each would take -- confirmed first; compressed, the way
    /// back (the original downloaded again); not Valtz's own download,
    /// greyed, saying why.
    @ViewBuilder
    private func compressMenu(_ c: CapabilityTree.Compress) -> some View {
        let m = member
        let style = ByteCountFormatStyle(style: .file)
        Menu {
            if let done = m.compressed, done.besideOriginal {
                // Both kept: which runs, then which stays.
                let bits = String(done.bits)
                Text("Compressed to \(bits)-bit, the original kept")
                Toggle("Use the \(bits)-bit Copy", isOn: Binding(
                    get: { done.copyInUse },
                    set: { if $0 { model.useCompressed(model: m.model, true) } }))
                Toggle("Use the Original", isOn: Binding(
                    get: { !done.copyInUse },
                    set: { if $0 { model.useCompressed(model: m.model, false) } }))
                Divider()
                Button("Keep the \(bits)-bit Copy, Delete the Original (\(done.originalBytes.formatted(style)))…") {
                    model.compressKeepAsk = (m, true)
                }
                Button("Keep the Original, Delete the \(bits)-bit Copy (\((done.bytes ?? 0).formatted(style)))…") {
                    model.compressKeepAsk = (m, false)
                }
            } else if let done = m.compressed {
                Text("Compressed to \(String(done.bits))-bit")
                Button("Download the Original Again (\(done.originalBytes.formatted(style)))") {
                    model.startDownload(m, from: primarySource)
                }
            } else {
                Text("Compress to free disk space")
                ForEach(c.widths) { w in
                    Button("\(String(w.bits))-bit · about \(w.bytes.formatted(style)), \(w.saves.formatted(style)) freed") {
                        model.compressAsk = (m, w.bits)
                    }
                }
            }
        } label: {
            Image(systemName: "arrow.down.right.and.arrow.up.left")
        }
        .menuStyle(.borderlessButton)
        .fixedSize()
        .disabled(!c.ready && m.compressed == nil)
        .help(compressHelp(c))
    }

    /// The parts in the model's order: Draw Things' and ComfyUI's.
    private static let partOrder = ["dit", "encoder", "text_encoder", "vae",
                                    "video_vae", "audio_vae"]

    /// "DiT, text encoder, VAE": the parts linked, in the model's order.
    static func partNames<S: Sequence<String>>(_ parts: S) -> String {
        let have = Set(parts)
        return partOrder.filter(have.contains).map { p in
            switch p {
            case "dit": String(localized: "DiT")
            case "encoder", "text_encoder": String(localized: "text encoder")
            case "video_vae": String(localized: "video VAE")
            case "audio_vae": String(localized: "audio VAE")
            default: String(localized: "VAE")
            }
        }.joined(separator: ", ")
    }

    /// Each part's file, by name.
    static func partFiles(_ parts: [String: CapabilityTree.PartLink])
        -> String {
        partOrder.compactMap { p in
            parts[p].map { "\(partNames([p])) \(URL(fileURLWithPath: $0.path).lastPathComponent)" }
        }.joined(separator: "; ")
    }

    private func compressHelp(_ c: CapabilityTree.Compress) -> String {
        if let done = member.compressed, done.besideOriginal {
            return String(localized: "A \(String(done.bits))-bit copy beside the original: choose which one runs, and which one to keep")
        }
        if let done = member.compressed {
            return String(localized: "Compressed to \(String(done.bits)) bits: download the original again to have it back")
        }
        switch c.why {
        case "link": return String(localized: "Linked from elsewhere: Valtz compresses only the models it downloaded, replacing the download")
        case "vpipe": return String(localized: "In vpipe's models folder: Valtz compresses only the models it downloaded, replacing the download")
        case "engine": return String(localized: "The engine here cannot compress models")
        default:
            // One width offered (MAGI-2-preview: 8 alone) is named so.
            if let offered = c.bits, offered.count == 1, let b = offered.first {
                return String(localized: "Compress to \(String(b)) bits to free disk space: the download is replaced by a smaller copy")
            }
            return String(localized: "Compress to 8 or 4 bits to free disk space: the download is replaced by a smaller copy")
        }
    }

    private func compressedHelp(_ c: CapabilityTree.Compressed) -> String {
        let style = ByteCountFormatStyle(style: .file)
        let bits = String(c.bits)
        guard c.besideOriginal else {
            return String(localized: "Compressed to \(bits) bits in place of its \(c.originalBytes.formatted(style)) download")
        }
        return c.copyInUse
            ? String(localized: "The \(bits)-bit copy is in use; the \(c.originalBytes.formatted(style)) original is kept beside it")
            : String(localized: "The original is in use; its \(bits)-bit copy is kept beside it, set aside")
    }

    /// A file or folder chosen -- starting in `from` -- linked.
    private func link(from: URL?) {
        let panel = NSOpenPanel()
        panel.canChooseFiles = true
        panel.canChooseDirectories = true
        panel.allowsMultipleSelection = false
        panel.message = member.quantize != nil
            ? String(localized: "Choose a quantized \(member.label) already made: the folder holding it (vpipe's prepare-moss-tts-v1.5 writes local/MOSS-TTS-v1.5-8bit).")
            : member.takesComfy
            ? String(localized: "Choose the weights for \(member.label): the folder holding them, a ComfyUI models folder or one of its DiT files (.safetensors), or Draw Things' Models folder or one of its checkpoints (.ckpt).")
            : member.takesDrawThings
            ? String(localized: "Choose the weights for \(member.label): the folder holding them, or Draw Things' Models folder or one of its checkpoints (.ckpt) — its DiT, text encoder or VAE. Its configs and tokenizer still come from its own files.")
            : String(localized: "Choose the weights for \(member.label): a .safetensors file or the folder holding them.")
        if let from { panel.directoryURL = from }
        if panel.runModal() == .OK, let url = panel.url {
            model.linkModel(member.model, to: url)
        }
    }
}

/// Notes under a model's row -- its files checked, its compress -- each
/// with its level's sign; closed by its ×.
private struct NotesView: View {
    let notes: [ModelCheck.Note]
    let close: () -> Void

    var body: some View {
        HStack(alignment: .top, spacing: 6) {
            VStack(alignment: .leading, spacing: 2) {
                ForEach(Array(notes.prefix(6).enumerated()), id: \.offset) {
                    _, n in
                    Label {
                        Text(verbatim: n.text)
                            .fixedSize(horizontal: false, vertical: true)
                    } icon: {
                        Image(systemName: Self.symbol(n.level))
                            .foregroundStyle(Self.color(n.level))
                    }
                }
            }
            Spacer(minLength: 4)
            Button(action: close) {
                Image(systemName: "xmark").font(.caption2)
            }
            .buttonStyle(.borderless)
            .help("Dismiss")
        }
        .font(.caption)
        .foregroundStyle(.secondary)
        .textSelection(.enabled)
        .padding(.leading, 26)
    }

    static func symbol(_ level: String) -> String {
        switch level {
        case "error": "xmark.octagon.fill"
        case "warning": "exclamationmark.triangle.fill"
        default: "checkmark.seal.fill"
        }
    }

    static func color(_ level: String) -> Color {
        switch level {
        case "error": .red
        case "warning": .orange
        default: .green
        }
    }
}

/// Where models often already are: vpipe's, ComfyUI's and Draw Things'
/// models folders, as this Mac has them.
private struct LinkPlace: Identifiable {
    let title: String
    let url: URL
    var id: String { url.path }

    static var found: [LinkPlace] {
        let home = FileManager.default.homeDirectoryForCurrentUser
        let all: [(String, String)] = [
            (String(localized: "In vpipe's Models…"), "vpipe/models"),
            (String(localized: "In ComfyUI's Models…"), "ComfyUI/models"),
            (String(localized: "In ComfyUI's Models…"),
             "Documents/ComfyUI/models"),
            (String(localized: "In Draw Things' Models…"),
             "Library/Containers/com.liuliu.draw-things/Data/Documents/Models"),
        ]
        var seen: Set<String> = []
        return all.compactMap { title, rel in
            let url = home.appendingPathComponent(rel)
            guard FileManager.default.fileExists(atPath: url.path),
                  seen.insert(title).inserted else { return nil }
            return LinkPlace(title: title, url: url)
        }
    }
}

/// A GATED model's download (Settings › Capabilities): its publisher asks
/// for its license to be accepted on Hugging Face first, by the person's
/// own account, and the files then come only with that account's access
/// token. The sheet says how, and takes the token -- for this download
/// alone: it goes through the core into the fetch, in memory, and is kept
/// nowhere (not on disk, not in the settings, not in the log), so the next
/// gated model asks for it again.
struct GatedDownloadSheet: View {
    @Bindable var model: AppModel
    let member: CapabilityTree.Member
    /// The intro's: Skip Step beside Cancel -- the model left for later.
    var onSkip: (() -> Void)?
    @State private var token = ""
    @Environment(\.dismiss) private var dismiss

    init(model: AppModel, member: CapabilityTree.Member,
         onSkip: (() -> Void)? = nil) {
        self.model = model
        self.member = member
        self.onSkip = onSkip
    }

    private static let tokensPage =
        URL(string: "https://huggingface.co/settings/tokens")!

    private var ready: Bool {
        !token.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            HStack(alignment: .top, spacing: 12) {
                Image(systemName: "lock.shield")
                    .font(.system(size: 30))
                    .foregroundStyle(.secondary)
                VStack(alignment: .leading, spacing: 4) {
                    Text("\(member.name) is a gated model")
                        .font(.headline)
                    Text("Its publisher asks you to accept its license on Hugging Face before you download it.")
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                    if !member.license.isEmpty {
                        Text("License: \(member.license)")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                }
            }
            VStack(alignment: .leading, spacing: 12) {
                step(1, "Sign in to Hugging Face and accept the license on the model's page.") {
                    if let url = URL(string: member.url) {
                        Link(destination: url) {
                            Label("Open Model Page", systemImage: "arrow.up.right.square")
                        }
                    }
                }
                step(2, "Create an access token that can read (a Read token is enough), and copy it.") {
                    Link(destination: Self.tokensPage) {
                        Label("Open Access Tokens", systemImage: "arrow.up.right.square")
                    }
                }
                step(3, "Paste the token here:") {
                    SecureField("Access token", text: $token,
                                prompt: Text(verbatim: "hf_…"))
                        .labelsHidden()
                        .capsuleTextField()
                        .frame(width: 300)
                        .onSubmit(download)
                }
            }
            HStack(alignment: .top, spacing: 8) {
                Image(systemName: "hand.raised")
                    .foregroundStyle(.secondary)
                Text("Your access token is used for this download only. Valtz sends it to Hugging Face with the download's requests and does not store it anywhere — not on disk, not in its settings, not in the log — so you paste it again for the next gated model.")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .padding(10)
            .background(.quaternary.opacity(0.5),
                        in: RoundedRectangle(cornerRadius: 8))
            HStack {
                if let onSkip {
                    Button("Skip Step") {
                        token = ""
                        onSkip()
                        dismiss()
                    }
                }
                Spacer()
                Button("Cancel", role: .cancel) { close() }
                    .keyboardShortcut(.cancelAction)
                Button("Download", action: download)
                    .keyboardShortcut(.defaultAction)
                    .disabled(!ready)
            }
        }
        .padding(20)
        .frame(width: 480)
        .onAppear {
            if let t = model.snapshotGatedToken {
                token = t
                model.snapshotGatedToken = nil
            }
        }
        // Gone with the sheet, however it closes.
        .onDisappear { token = "" }
    }

    private func step<Content: View>(
        _ n: Int, _ text: LocalizedStringKey,
        @ViewBuilder _ content: () -> Content
    ) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: 10) {
            Text(verbatim: "\(n)")
                .font(.callout.weight(.semibold).monospacedDigit())
                .frame(width: 20, height: 20)
                .background(.quaternary, in: Circle())
            VStack(alignment: .leading, spacing: 6) {
                Text(text)
                    .fixedSize(horizontal: false, vertical: true)
                content()
            }
        }
    }

    private func download() {
        guard ready else { return }
        model.downloadGated(member, token: token)
        token = ""
        dismiss()
    }

    private func close() {
        token = ""
        model.gatedDownload = nil
        dismiss()
    }
}
