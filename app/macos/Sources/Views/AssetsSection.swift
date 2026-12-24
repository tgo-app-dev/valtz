import AppKit
import ImageIO
import os
import SwiftUI
import UniformTypeIdentifiers

// MARK: - The asset list, in the model

extension AppModel {
    /// What a drag of an asset from the list carries: this, and its id.
    static let assetPrefix = "valtz-asset:"
    /// What a drag from the stage carries (beside its flattened file).
    static let stagePrefix = "valtz-stage"
    /// What a drag of a FOLDER of the list carries: this, and its id.
    static let folderPrefix = "valtz-folder:"

    /// The folder a drag from the list carries.
    static func draggedFolder(_ s: String) -> String? {
        s.hasPrefix(folderPrefix) ? String(s.dropFirst(folderPrefix.count))
                                  : nil
    }

    /// The asset a drag from the list carries -- the first, where it
    /// carries several.
    static func draggedAsset(_ s: String) -> String? {
        draggedAssetList(s).first
    }

    /// The assets a drag carries: "valtz-asset:<id>", or several picked
    /// together (the Gen screen's tray) "valtz-asset:<id>,<id>,..." -- one
    /// pasteboard item, as a SwiftUI drag makes one.
    static func draggedAssetList(_ s: String) -> [String] {
        guard s.hasPrefix(assetPrefix) else { return [] }
        return s.dropFirst(assetPrefix.count).split(separator: ",")
            .map(String.init).filter { !$0.isEmpty }
    }

    /// What a drag of `ids` carries.
    static func assetDrag(_ ids: [String]) -> String {
        assetPrefix + ids.joined(separator: ",")
    }

    /// The assets a drop carries as URLs. A row's "valtz-asset:<id>" has a
    /// scheme, so macOS offers it as a URL as well as text, and a
    /// destination for URLs (files) is the one that gets it: each such
    /// destination asks this first, or the drop is accepted and lost.
    static func draggedAssets(_ urls: [URL]) -> [String] {
        urls.flatMap { draggedAssetList($0.absoluteString) }
    }

    /// Drops meant for Assets, said in the system log (category
    /// assets-drop: what each carried, what was taken -- counts and
    /// types, no paths): a Finder drag refused that no scripted drag
    /// reproduced shows there (`log show --predicate 'subsystem ==
    /// "com.tgous.valtz"'`).
    static let dropLog = Logger(subsystem: "com.tgous.valtz",
                                category: "assets-drop")

    /// The asset list's rows, newest first: every asset but the project's
    /// compositions (pinned on top) and the HIDDEN ones (the Valtz mark's)
    /// -- versionless compositions (drawn) and a task's asset being made
    /// too.
    var listedAssets: [AssetDTO] {
        assets.filter {
            ($0.head > 0 || $0.isComposition || $0.kind == "scene"
             || task(of: $0.id) != nil)
                && $0.op != "project" && !$0.isProject
                && !$0.isHidden
        }
            .sorted { $0.created > $1.created }
    }

    /// One item of the panel's top level: an asset, or a folder.
    enum AssetItem: Identifiable {
        case asset(AssetDTO)
        case folder(FolderDTO)
        var id: String {
            switch self {
            case .asset(let a): a.id
            case .folder(let f): f.id
            }
        }
        var isFolder: Bool {
            if case .folder = self { return true }
            return false
        }
    }

    /// The top level as the panel shows it: `assets` (those in no
    /// folder) and `folders`, in the sort's order -- folders on top or
    /// among them. A folder's time is its newest asset's.
    func assetItems(_ assets: [AssetDTO], folders: [FolderDTO])
        -> [AssetItem] {
        var newest: [String: Int64] = [:]
        for a in listedAssets {
            if let f = a.folder, !f.isEmpty {
                newest[f] = max(newest[f] ?? 0, Int64(a.created))
            }
        }
        let items = assets.filter { ($0.folder ?? "").isEmpty }
            .map(AssetItem.asset) + folders.map(AssetItem.folder)
        return ordered(items) { item in
            switch item {
            case .asset(let a):
                return (Int64(a.created), a.name, Self.kindRank(a))
            case .folder(let f):
                return (newest[f.id] ?? 0, f.name, -1)
            }
        }
    }

    /// A folder's assets -- or the filter's matches, wherever they are --
    /// in the sort's order.
    func sortedAssets(_ assets: [AssetDTO]) -> [AssetDTO] {
        ordered(assets.map(AssetItem.asset)) { item in
            guard case .asset(let a) = item else { return (0, "", 0) }
            return (Int64(a.created), a.name, Self.kindRank(a))
        }.compactMap {
            if case .asset(let a) = $0 { return a }
            return nil
        }
    }

    /// `items` by the sort: each one's time, name and kind's rank. Folders
    /// on top: before the rest, in that order.
    private func ordered(_ items: [AssetItem],
                         by key: (AssetItem) -> (Int64, String, Int))
        -> [AssetItem] {
        let s = assetSort
        func less(_ a: (Int64, String, Int), _ b: (Int64, String, Int))
            -> Bool {
            let byName = a.1.localizedStandardCompare(b.1)
            switch s.key {
            case .made:
                return a.0 != b.0 ? a.0 < b.0 : byName == .orderedAscending
            case .name:
                return byName != .orderedSame ? byName == .orderedAscending
                    : a.0 < b.0
            case .kind:
                return a.2 != b.2 ? a.2 < b.2
                    : byName != .orderedSame ? byName == .orderedAscending
                    : a.0 < b.0
            }
        }
        let sorted = items.sorted { x, y in
            s.ascending ? less(key(x), key(y)) : less(key(y), key(x))
        }
        var out = sorted
        if s.foldersFirst {
            out = out.filter(\.isFolder) + out.filter { !$0.isFolder }
        }
        return out
    }

    /// The order a kind sorts in: compositions, pictures, clips, sounds,
    /// words, the rest.
    private static func kindRank(_ a: AssetDTO) -> Int {
        if a.isComposition { return 0 }
        switch a.kind {
        case "image": return 1
        case "video": return 2
        case "audio": return 3
        case "text": return 4
        default: return 5
        }
    }

    /// The panel's whole order as it is shown now: the top level, each
    /// folder's assets after it.
    func shownAssetOrder() -> [String] {
        let all = listedAssets
        var out: [String] = []
        for item in assetItems(all, folders: assetFolders) {
            out.append(item.id)
            if case .folder(let f) = item {
                out += sortedAssets(all.filter { $0.folder == f.id })
                    .map(\.id)
            }
        }
        return out
    }

    /// The sort chosen. The list is always kept in it: an order arranged
    /// by hand -- a row let go on another -- was dropped (2026-12-01): a
    /// drag in the panel reads as a move into a folder as much as a
    /// place in the order.
    func setAssetSort(_ new: AssetSort) {
        withAnimation(AppModel.motion) { assetSort = new }
    }

    /// An asset the list's filter keeps: its name, or its folder's, has
    /// every word typed.
    func passesAssetFilter(_ a: AssetDTO, words: [String]) -> Bool {
        let folder = a.folder.flatMap { f in
            assetFolders.first { $0.id == f }?.name
        }
        return Self.matches(words, in: [a.name, folder])
    }

    /// Files dropped to go into the project -- on Assets, or anywhere in
    /// the window no panel takes them (`added`: said, as the list may not
    /// be in sight): imported; those in Assets already -- dropped before,
    /// or through the prompt's row -- not again, and that is said.
    /// `folder`: into that folder of Assets, those there already moved.
    func importDropped(_ files: [URL], added: Bool = false,
                       into folder: String? = nil) {
        guard !files.isEmpty else { return }
        let known = files.filter { asset(forFile: $0) != nil }
        let missing = files.filter {
            !FileManager.default.fileExists(atPath: $0.path)
        }
        let fresh = files.filter { f in
            !known.contains(f) && !missing.contains(f)
        }
        Self.dropLog.notice("files: \(files.count) (\(known.count) in Assets already, \(missing.count) not found)")
        let job = importFiles(fresh)
        if let folder, !folder.isEmpty {
            for f in known {
                if let id = asset(forFile: f)?.id { moveAsset(id, to: folder) }
            }
            Task { @MainActor [weak self] in
                guard let ids = await self?.importedAssets(fresh, job: job)
                else { return }
                for id in ids.compactMap({ $0 }) {
                    self?.moveAsset(id, to: folder)
                }
            }
        }
        if known.count == files.count {
            flash(String(localized: "Already in Assets"))
        } else if added && !fresh.isEmpty {
            flash(String(localized: "Added to Assets"))
        }
    }

    /// A drop TAKEN into the project (DroppedMedia) -- on Assets, a
    /// folder of it (`folder`), or the window where no panel takes it
    /// (`added`: said, the list maybe out of sight): its files imported
    /// -- a folder's pictures, clips and sounds, a text file's words as
    /// a text asset -- what it made a file of (a browser's picture, an
    /// app's bytes, a link) imported as copies, and, `words`, the words
    /// dragged in kept as a text asset.
    func takeIntoAssets(_ intake: DroppedMedia.Intake,
                        into folder: String? = nil, added: Bool = false,
                        words: Bool = false) {
        guard !refusedForAgent() else { return }
        var media: [URL] = []
        var texts: [String] = []
        var names: [String?] = []
        for f in intake.files {
            var dir: ObjCBool = false
            let fm = FileManager.default
            if fm.fileExists(atPath: f.path, isDirectory: &dir),
               dir.boolValue, !Self.isProjectFile(f) {
                media += DroppedMedia.media(in: f)
            } else if let t = Self.textFile(f) {
                texts.append(t)
                names.append(f.deletingPathExtension().lastPathComponent)
            } else {
                media.append(f)
            }
        }
        if words {
            texts += intake.text
            names += intake.text.map { _ in nil }
        }
        Self.dropLog.notice("taken into assets: \(intake.files.count) file(s) -> \(media.count) media, \(texts.count) text(s), makes \(intake.makes)")
        importDropped(media, added: added, into: folder)
        if !texts.isEmpty {
            let made = addTextAssets(texts, names: names, into: folder)
            if !made.isEmpty && media.isEmpty && (added || !intake.makes) {
                flash(String(localized: "Added to Assets"))
            }
        }
        if intake.makes {
            Task { @MainActor [weak self] in
                let made = await intake.made()
                guard let self else { return }
                if let e = intake.failed.first {
                    self.flash(e, level: made.isEmpty ? .error : .warning)
                }
                self.importMade(made, into: folder) { [weak self] ids in
                    if !ids.isEmpty {
                        self?.flash(String(localized: "Added to Assets"))
                    }
                }
            }
        } else if media.isEmpty && texts.isEmpty && intake.files.isEmpty {
            flash(String(localized: "Nothing in the drag to add: no picture, clip, sound or words."),
                  level: .warning)
        } else if media.isEmpty && texts.isEmpty {
            flash(String(localized: "No picture, clip or sound in what was dropped."),
                  level: .warning)
        }
    }

    /// A TEXT file's words (plain text, Markdown; up to 1 MB of UTF-8),
    /// for a text asset: nil for anything else.
    nonisolated static func textFile(_ f: URL) -> String? {
        guard let t = UTType(filenameExtension: f.pathExtension),
              (t.conforms(to: .plainText) && !t.conforms(to: .sourceCode))
                || ["md", "markdown"].contains(f.pathExtension.lowercased()),
              let size = (try? f.resourceValues(forKeys: [.fileSizeKey]))?
                  .fileSize, size <= 1 << 20,
              let d = try? Data(contentsOf: f),
              let s = String(data: d, encoding: .utf8),
              !s.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
        else { return nil }
        return s
    }

    /// What the active project uses: the stage's asset, the prompt row's,
    /// and every asset another is made from or shows on a layer.
    var assetsInUse: Set<String> {
        var used = Set(stageAssetsHeld)
        if let s = stageStack?.id { used.insert(s) }
        for item in promptAttachments {
            if let id = assetId(of: item) { used.insert(id) }
        }
        for a in assets {
            used.formUnion(a.inputAssets)
            for l in a.layers ?? [] {
                if let s = l.source { used.insert(s) }
            }
        }
        return used
    }

    /// How many are stale (the snapshot hooks' summary).
    var staleCount: Int {
        let used = assetsInUse
        return assets.filter { isStale($0, used: used) }.count
    }

    /// A GENERATION the project no longer uses -- replaced by another,
    /// nothing made from it, in no prompt: STALE. It stays until removed.
    func isStale(_ a: AssetDTO, used: Set<String>) -> Bool {
        a.isGeneration && a.head > 0 && !used.contains(a.id)
    }

    // MARK: Viewing an asset (a single click)

    /// An asset VIEWED: a single click on its row puts it on the stage --
    /// set down from above, larger and fading in, as a thing put on a
    /// desk -- while the ACTIVE one waits to come back. Another click
    /// views another; the list losing focus (Escape, a click elsewhere,
    /// on its open space) takes it off, the same way reversed, and puts
    /// the active one back, editable. A double-click (or the pencil)
    /// makes it the active one instead.
    ///
    /// `quiet`: put on the stage at once, not lifted in, and not played
    /// by itself -- the planner's playback showing take after take.
    func viewAsset(_ a: AssetDTO, quiet: Bool = false) {
        // A multi-shot plan opens in its planner (DESIGN §4aa).
        if isPlanAsset(a) {
            openPlan(a.id)
            return
        }
        guard viewedAsset != a.id, !refusedForRefMod(a) else { return }
        guard !refusedForColorTarget(), !refusedForCompare(a) else { return }
        noteNavigation()
        // A snapshot run: how long a posted click took to get here, and
        // to be on the stage.
        let clickedAt = AppDelegate.postedClickAt
        if clickedAt > 0 {
            print("snapshot: view-asset after-click="
                  + "\(Int((CACurrentMediaTime() - clickedAt) * 1000))ms")
            AppDelegate.postedClickAt = 0
        }
        // What to come back to: the active one -- kept while one viewed
        // asset follows another.
        var back = viewedAsset == nil ? stageAssetId : viewReturn
        // A task's preview over the stage left for it: the composition
        // behind the preview is what the viewing comes back to.
        if generationJob != nil {
            back = watchReturn ?? back
            followsQueue = false
            unwatchTask()
            watchReturn = nil
        }
        viewedAsset = a.id
        viewReturn = back
        if focusedReference != nil { endActivation(restore: false) }
        if quiet {
            stageReturn = nil
            putOnStage(a)
            return
        }
        swapStageAnimated { [weak self] in
            self?.stageReturn = nil
            self?.putOnStage(a)
            // A preview plays (DESIGN §10a): a clip, a timeline, a sound.
            self?.askAutoplay(a.id)
            if clickedAt > 0 {
                print("snapshot: view-asset staged after-click="
                      + "\(Int((CACurrentMediaTime() - clickedAt) * 1000))ms")
            }
        }
    }

    /// A RefMod is not viewed: it is latents, with no picture or clip of
    /// its own for the stage (putting it there failed, "cannot find
    /// asset"). Said as a notice -- not supported yet, not an error --
    /// with how it is used. True: refused.
    func refusedForRefMod(_ a: AssetDTO) -> Bool {
        guard a.kind == "refmod" else { return false }
        flash(String(localized: "Previewing a RefMod isn't supported yet. To use “\(a.name)”, drag it into the prompt's row."), level: .info)
        return true
    }

    /// The COMPARE on: an asset clicked in the list is not viewed -- it
    /// would take the stage from the two sides. One shown there already
    /// does nothing; another is said: compared by a drag onto A or B, or
    /// the compare turned off first (its title bar button). It stays on
    /// until then, or until a composition is made active from the list
    /// (activateFromList). True: refused.
    func refusedForCompare(_ a: AssetDTO) -> Bool {
        guard compareOn else { return false }
        if [stage.aCompared, stage.bCompared, stageAssetId].contains(a.id) {
            return true
        }
        flash(String(localized: "Compare is on: drag “\(a.name)” onto A or B to compare it, or turn the compare off first with the title bar's Compare button."), level: .warning)
        return true
    }

    /// A composition made ACTIVE from the list -- its double-click, its
    /// pencil, its menu's Set Active: the compare ends with it (as its
    /// button ends it: the current state back in A, B set aside), and the
    /// notice a double-click's first click raised goes.
    func activateFromList(_ a: AssetDTO) {
        if compareOn {
            endCompare()
            dismissNotice()
        }
        viewedAsset = nil
        viewReturn = nil
        setActive(a)
    }

    /// An asset from the list on the stage, viewed (its ⓧ shown).
    var viewingOnStage: Bool {
        viewedAsset != nil && viewedAsset == stageAssetId && !isGenerating
    }

    /// A task's PREVIEW over what the stage held -- the active composition
    /// waiting behind it: a temporary preview, as a viewed asset is (its
    /// ⓧ shown). The first generation onto an empty stage is not one.
    var watchingOverStage: Bool {
        generationJob != nil && watchReturn != nil && exportShow == nil
    }

    /// A TEMPORARY PREVIEW on the stage -- an asset viewed from the list,
    /// a task's preview over what it held -- left by its ⓧ, Escape,
    /// another asset clicked, or the timeline moved; a click elsewhere
    /// leaves it be.
    var temporaryPreviewOnStage: Bool { viewingOnStage || watchingOverStage }

    func endTemporaryPreview() {
        if watchingOverStage {
            endWatching()
        } else {
            endViewing()
        }
    }

    /// The stage leaves the task it watches -- it runs on, its result
    /// landing where it was asked -- the active composition back.
    func endWatching() {
        guard generationJob != nil else { return }
        let back = watchReturn
        followsQueue = false
        unwatchTask()
        watchReturn = nil
        swapStageAnimated { [weak self] in
            guard let self else { return }
            if let back, let a = self.asset(id: back) {
                self.putOnStage(a)
            } else {
                self.clearStage()
            }
        }
    }

    /// The viewed asset off the stage, the active one back on it. Not
    /// when the stage has moved on meanwhile -- the viewed one edited
    /// (its copy made), set active, a result landed: that stays.
    func endViewing() {
        guard let viewed = viewedAsset else { return }
        let back = viewReturn
        viewedAsset = nil
        viewReturn = nil
        guard stageAssetId == viewed else { return }
        swapStageAnimated { [weak self] in
            guard let self else { return }
            if let back, let a = self.asset(id: back) {
                self.putOnStage(a)
            } else {
                self.clearStage()
            }
        }
    }

    /// A click away from the viewing -- anywhere in the editor's window
    /// but the asset list and the stage itself (where the viewed asset is
    /// looked at, zoomed, panned) -- ends it. The bar under the stage is
    /// the stage's: a click on its Grab Frame ended the viewing first, the
    /// active composition back by the time the button acted -- a frame
    /// grabbed from it, or none, never from the clip viewed.
    func endViewingIfOutside(_ event: NSEvent) {
        guard viewedAsset != nil, let w = event.window, !(w is NSPanel),
              let content = w.contentView else {
            return
        }
        let p = event.locationInWindow
        let at = CGPoint(x: p.x, y: content.bounds.height - p.y)
        if assetListFrame.contains(at) || stageCardFrame.contains(at)
            || stageBarFrame.contains(at) {
            return
        }
        endViewing()
    }

    /// The stage's bar said in the system log (category stage-bar): each
    /// press over it -- where the keyboard was, the drag band, a viewing
    /// -- and each transport button's and the scrubber's action as it
    /// runs: a press with no action after it was taken before it reached
    /// the button (`/usr/bin/log show --predicate 'subsystem ==
    /// "com.tgous.valtz" && category == "stage-bar"'`; zsh's own `log` is
    /// another command). A clip's transport that took no click after a
    /// generation was never seen to in a scripted run.
    static let barLog = Logger(subsystem: "com.tgous.valtz",
                               category: "stage-bar")

    /// A press over the stage's bar (the window's mouse-down monitor).
    func notePressOnBar(_ event: NSEvent) {
        guard !stageBarFrame.isNull, let w = event.window, !(w is NSPanel),
              let content = w.contentView else { return }
        let p = event.locationInWindow
        let at = CGPoint(x: p.x, y: content.bounds.height - p.y)
        guard stageBarFrame.contains(at) else { return }
        let fr = w.firstResponder.map { String(describing: type(of: $0)) }
            ?? "-"
        // What AppKit hands the press to, and its ancestors: the
        // scrubber's view, the window's SwiftUI (a transport button) --
        // or something else lying over the bar unseen.
        var chain: [String] = []
        var v = w.contentView?.superview?.hitTest(p)
        while let x = v, chain.count < 4 {
            chain.append(String(describing: type(of: x)))
            v = x.superview
        }
        noteBar("press at \(Int(at.x)),\(Int(at.y)) key=\(w.isKeyWindow)"
                + " active=\(NSApp.isActive) responder=\(fr)"
                + " band=\(stageDragReady) viewing=\(viewedAsset != nil)"
                + " rate=\(videoRate) bar=\(Int(stageBarFrame.minX)),"
                + "\(Int(stageBarFrame.minY)),\(Int(stageBarFrame.width))x"
                + "\(Int(stageBarFrame.height)) hit="
                + (chain.isEmpty ? "-" : chain.joined(separator: "<")))
    }

    /// A transport button's or the scrubber's action, as it runs.
    func noteBar(_ what: String) {
        Self.barLog.notice("\(what, privacy: .public)")
    }

    /// The stage card taken off (lifted, larger, fading out), `change`,
    /// and the new one put down (from above, settling).
    private func swapStageAnimated(_ change: @escaping @MainActor () -> Void) {
        // Eased OUT: it moves from the first frame (eased in, the first
        // tenth of a second hardly showed).
        let up = Animation.easeOut(duration: 0.15 * AppModel.animationScale)
        withAnimation(stageVisible ? up : nil) {
            stageLift = 1
        } completion: { [weak self] in
            guard let self else { return }
            change()
            withAnimation(.spring(duration: 0.45 * AppModel.animationScale,
                                  bounce: 0.18)) {
                self.stageLift = 0
            }
        }
    }

    /// What a blank asset is (newBlankAsset).
    enum BlankKind { case timeline, still, sound }

    /// A new, BLANK asset of the list: a composition (a timeline at the
    /// project's frame and rate, else 832 x 480 at 24), a still
    /// composition (the project's frame, else 1024 x 1024) or audio -- a
    /// composition of sound alone, which records -- named in turn
    /// ("Audio 2"), never the project's by itself; made active
    /// (`activate`: the Atlas's leave the active one as it is).
    @discardableResult
    func newBlankAsset(_ kind: BlankKind,
                       activate: Bool = true) -> String? {
        guard let core, let projectId else { return nil }
        let base = switch kind {
        case .timeline: String(localized: "Composition")
        case .still: String(localized: "Still Composition")
        case .sound: String(localized: "Audio")
        }
        var name = base
        var n = 2
        while assets.contains(where: { $0.name == name }) {
            name = "\(base) \(n)"
            n += 1
        }
        // The project's frame, where it has one.
        let frame = projectViews.first.flatMap { p -> (Int, Int)? in
            guard p.kind != "audio" else { return nil }
            let f = ownFrame(of: p)
            return f.width > 0 && f.height > 0 ? (f.width, f.height) : nil
        }
        var req: [String: Any] = ["still": kind == .still, "claim": false,
                                  "name": name]
        switch kind {
        case .sound:
            req["width"] = 0
            req["height"] = 0
        case .still:
            req["width"] = frame?.0 ?? 1024
            req["height"] = frame?.1 ?? 1024
        case .timeline:
            req["width"] = frame?.0 ?? 832
            req["height"] = frame?.1 ?? 480
            if let r = projectViews.first?.compositionRate,
               projectViews.first?.kind == "video" {
                req["rate_num"] = r.num
                req["rate_den"] = r.den
            }
        }
        let r = core.assetOp(project: projectId, "new-composition", req)
        guard r.ok, let id = r["asset"] as? String else {
            flash(r.message, level: .error)
            return nil
        }
        reloadAssets()
        if activate, let a = asset(id: id) { setActive(a) }
        return id
    }

    /// A new folder, "New Folder" (numbered past the ones there), its id.
    @discardableResult
    func createFolder() -> String? {
        guard let core, let projectId else { return nil }
        let base = String(localized: "New Folder")
        var name = base
        var n = 2
        while assetFolders.contains(where: { $0.name == name }) {
            name = "\(base) \(n)"
            n += 1
        }
        let r = core.assetOp(project: projectId, "create-folder",
                             ["name": name])
        guard r.ok else {
            flash(r.message, level: .error)
            return nil
        }
        reloadAssets()
        return r["folder"] as? String
    }

    func renameFolder(_ id: String, _ name: String) {
        assetListOp("rename-folder", ["folder": id, "name": name])
    }

    func deleteFolder(_ id: String) {
        assetListOp("delete-folder", ["folder": id])
    }

    /// Into a folder ("" the top of the list).
    func moveAsset(_ id: String, to folder: String) {
        assetListOp("move", ["asset": id, "folder": folder])
    }

    /// Its name in the list (the core keeps one line; empty is refused).
    func renameAsset(_ id: String, _ name: String) {
        assetListOp("rename", ["asset": id, "name": name])
    }

    /// A folder of the list opened or folded.
    func toggleFolder(_ id: String) {
        withAnimation(Self.motion) {
            if closedFolders.contains(id) {
                closedFolders.remove(id)
            } else {
                closedFolders.insert(id)
            }
        }
    }

    /// Out of the project -- refused (and said why) while it is in use.
    func removeAsset(_ id: String) {
        if let why = removalRefusal(id) {
            flash(why, level: .warning)
            return
        }
        // Only looked at -- on the stage, in the prompt's row: let go of
        // there first. (The Atlas called such a leaf removable and greyed
        // its Remove: what the Edit stage showed, out of sight there.)
        if viewedAsset == id { endViewing() }
        if stageAssetId == id { clearStage() }
        for item in promptAttachments where assetId(of: item) == id {
            removeReference(item.id)
        }
        removeFromGenStage(id)
        assetListOp("remove", ["asset": id])
    }

    /// Why `id` may not go, said: a part of another asset -- made from
    /// it, a layer showing it -- or what a task or the stage will put
    /// back. None for what is only looked at: on the stage, in the
    /// prompt (removeAsset takes it off them).
    func removalRefusal(_ id: String) -> String? {
        let name = asset(id: id)?.name ?? ""
        if let o = assets.first(where: {
            $0.id != id && ($0.inputAssets.contains(id)
                || ($0.layers ?? []).contains { $0.source == id })
        }) {
            return String(localized: "\(name) is a part of \(o.name): remove that first, or take it off its layer.")
        }
        if task(of: id) != nil {
            return String(localized: "\(name) is being made: stop its task first.")
        }
        let held = stageAssetsHeld.filter { $0 != stageAssetId }
        if held.contains(id) {
            return String(localized: "\(name) is what the stage goes back to after a picture or a task: let that finish first.")
        }
        return nil
    }

    /// Every stale generation, removed.
    func removeStaleAssets() {
        let used = assetsInUse
        for a in assets where isStale(a, used: used) {
            assetListOp("remove", ["asset": a.id], reload: false)
        }
        reloadAssets()
    }

    private func assetListOp(_ op: String, _ extra: [String: Any],
                             reload: Bool = true) {
        guard let core, let projectId else { return }
        let r = core.assetOp(project: projectId, op, extra)
        if !r.ok { flash(r.message, level: .error) }
        if reload { reloadAssets() }
    }

    /// A drag taken into the prompt -- on its row or into its words: its
    /// files staged, what it made a file of (DroppedMedia) imported as
    /// copies and staged as their assets once they are.
    func stageDropped(_ intake: DroppedMedia.Intake) {
        // While an agent works too: an import adds, and its hold lets it
        // through (importFiles).
        if !intake.files.isEmpty { addReferences(intake.files) }
        guard intake.makes else { return }
        Task { @MainActor [weak self] in
            let made = await intake.made()
            guard let self else { return }
            if let e = intake.failed.first {
                self.flash(e, level: made.isEmpty ? .error : .warning)
            }
            self.importMade(made) { [weak self] ids in
                _ = self?.addAssetReferences(ids)
            }
        }
    }

    /// A FOLDER of the list into the prompt's row (DESIGN §10c): its
    /// media -- pictures, clips, sounds, RefMods; its texts and anything
    /// else left out -- by name as the Finder sorts them (asset-list
    /// folders hold no folders: its contents are the whole of it), each
    /// once, up to what the row may hold for what Start runs now
    /// (`rowRoom`). Those left out are said. A subject's look, voice and
    /// outfit kept in a folder go in with one drag.
    @discardableResult
    func addFolderReferences(_ folder: String) -> [UUID] {
        let inRow = Set(promptAttachments.compactMap { assetId(of: $0) })
        let media = assets
            .filter {
                $0.folder == folder && !$0.isHidden && $0.op != "project"
                    && !$0.isProject
                    && ["image", "video", "audio", "refmod"].contains($0.kind)
            }
            .sorted {
                $0.name.localizedStandardCompare($1.name) == .orderedAscending
            }
        var room = rowRoom()
        var take: [String] = []
        var left = 0
        for a in media {
            let kind = a.kind == "refmod" ? a.namedAs : a.kind
            // Already in it; or a kind this model reads none of (a sound
            // for an edit): passed over, not "left out".
            if inRow.contains(a.id) || !room.kinds.contains(kind) { continue }
            if room.take(kind: kind) {
                take.append(a.id)
            } else {
                left += 1
            }
        }
        let name = assetFolders.first { $0.id == folder }?.name ?? ""
        if media.isEmpty {
            flash(String(localized: "“\(name)” holds no pictures, clips or sounds."),
                  level: .warning)
        } else if left > 0 {
            flash(String(localized: "\(left) of “\(name)” left out: the row is full for this model."),
                  level: .warning)
        }
        return addAssetReferences(take)
    }

    /// How many more media of each kind the prompt's row takes for what
    /// Start runs now, as its model's catalog says (CatalogModel
    /// `referenceLimits`, `maxReferences`): a clip from references its
    /// pictures, clips, sounds and all of them; an edit its pictures (the
    /// base among them); a clip opening -- or ending -- on pictures those;
    /// speech its voices. What is in the row already counts. Nil: no
    /// limit known.
    struct RowRoom {
        var kinds: Set<String>
        var pictures: Int?
        var clips: Int?
        var sounds: Int?
        var total: Int?

        /// One of `kind` ("image", "video", "audio") taken, if there is
        /// room for it.
        mutating func take(kind: String) -> Bool {
            guard kinds.contains(kind) else { return false }
            func fits(_ n: Int?) -> Bool { n.map { $0 > 0 } ?? true }
            switch kind {
            case "image": guard fits(pictures) else { return false }
            case "video": guard fits(clips) else { return false }
            default: guard fits(sounds) else { return false }
            }
            guard fits(total) else { return false }
            switch kind {
            case "image": pictures = pictures.map { $0 - 1 }
            case "video": clips = clips.map { $0 - 1 }
            default: sounds = sounds.map { $0 - 1 }
            }
            total = total.map { $0 - 1 }
            return true
        }
    }

    func rowRoom() -> RowRoom {
        let all: Set<String> = ["image", "video", "audio"]
        var room: RowRoom
        switch activeModality {
        case .video where videoChoicePinned:
            // A chosen clip model that reads no references: the pictures
            // it opens -- and ends -- on.
            let m = catalog.first { $0.id == runningModel }
            room = RowRoom(kinds: ["image"],
                           pictures: m?.lastFrame == true ? 2 : 1)
        case .video:
            let l = catalog.first { $0.id == videoReferenceModel }?
                .referenceLimits
            room = RowRoom(kinds: all, pictures: l?.pictures,
                           clips: l?.clips, sounds: l?.sounds,
                           total: l?.total)
        case .image:
            let n = catalog.first { $0.id == editModel }?.maxReferences
            room = RowRoom(kinds: ["image"], pictures: n, total: n)
        case .audio:
            // Voices: a sound, or a clip's.
            let n = runningModelInfo?.speakers
            room = RowRoom(kinds: ["audio", "video"], total: n)
        default:
            room = RowRoom(kinds: all)
        }
        // What the row holds already.
        for att in promptAttachments where att.isMedia {
            let k = att.namedAs
            room.pictures = room.pictures.map { k == "image" ? $0 - 1 : $0 }
            room.clips = room.clips.map { k == "video" ? $0 - 1 : $0 }
            room.sounds = room.sounds.map { k == "audio" ? $0 - 1 : $0 }
            room.total = room.total.map { $0 - 1 }
        }
        return room
    }

    /// Assets of the list into the prompt's row -- each once -- as they
    /// are (a look of their own goes with them). Their row ids, in order.
    @discardableResult
    func addAssetReferences(_ ids: [String]) -> [UUID] {
        var list = promptAttachments
        var out: [UUID] = []
        var fresh: [PromptAttachment] = []
        for id in ids {
            // A composition with no file to stand in for it (a still
            // showing a clip's frame) is drawn, as the core draws it.
            // A multi-shot plan is opened, never a reference.
            guard let a = asset(id: id), !isPlanAsset(a),
                  let url = a.url ?? (a.isComposition && projectId != nil
                      ? core?.renderedPath(project: projectId!, asset: id)
                      : nil) else { continue }
            if let i = list.firstIndex(where: { assetId(of: $0) == id }) {
                out.append(list[i].id)
                continue
            }
            let kind = ["image", "video", "audio", "refmod"].contains(a.kind)
                ? a.kind : "file"
            var item = PromptAttachment(id: UUID(), url: url, kind: kind,
                                        asset: id)
            if kind == "refmod" { item.refmodKind = a.namedAs }
            list.append(item)
            fresh.append(item)
            out.append(item.id)
        }
        withAnimation(Self.motion) { promptAttachments = list }
        for item in fresh { loadAssetThumb(item) }
        promptChanged()
        return out
    }

    /// Its thumbnail as it looks (core thumbnail: a look of its own drawn).
    private func loadAssetThumb(_ item: PromptAttachment) {
        guard let core, let projectId, let a = item.asset else { return }
        let id = item.id
        let sound = item.kind == "audio"
        let url = item.url
        Task { [weak self] in
            let cg = sound
                ? await AudioWaveform.image(url, width: 240, height: 120)
                : await Task.detached(priority: .userInitiated) {
                core.thumbnail(project: projectId, asset: a, maxPixels: 240)
                    .flatMap { AppModel.loadImage($0) }
            }.value
            guard let self, let cg else { return }
            self.referenceThumbs[id] = cg
        }
    }

    /// An asset dropped on the stage: INSTANTIATED in what the stage is
    /// working on (core instantiate) -- in its selected layer when that is
    /// blank, else in a new one right above it -- its layers copied in,
    /// editable, one level deep (a layer of it that shows another asset
    /// still shows it); a capture unfrozen. Into nothing, the project.
    /// Never into itself. The layer it went to is selected.
    @discardableResult
    func dropAssetOnStage(_ id: String) -> Bool {
        guard let core, let projectId,
              let a = asset(id: id) else {
            return false
        }
        guard !refusedForAgent(), !refusedForColorTarget() else {
            return false
        }
        // A 3-D composition on the stage: a mesh or a cloud goes IN it,
        // an object at the middle, selected (DESIGN §6c); nothing else
        // does.
        if sceneOnStage, sceneEditable {
            guard a.kind == "mesh" || a.kind == "gaussians" else {
                flash(String(localized: "Only meshes and 3-D Gaussians go in a 3-D composition."), level: .warning)
                return false
            }
            addAssetToScene(id)
            return true
        }
        guard a.kind == "image" || a.kind == "video" || a.kind == "audio"
        else {
            flash(String(localized: "Text does not go on the stage: put it in the prompt."), level: .warning)
            return false
        }
        // Onto what the stage works on -- a flat asset there through its
        // edited copy -- else the project's composition.
        let target = stageStack.map { composedTarget($0.id) }
        var extra: [String: Any] = ["asset": id]
        if let t = target {
            extra["onto"] = t
            extra["at"] = activeLayer
            // On a timeline: where the player is; a still's pages: on
            // the page shown.
            if clipOnStage { extra["offset"] = videoFrame }
            if pagedOnStage { extra["offset"] = stagePage }
        }
        let r = core.assetOp(project: projectId, "instantiate", extra)
        guard r.ok, let held = r["asset"] as? String else {
            flash(r.message, level: .error)
            return false
        }
        reloadAssets()
        let landed = r["layer"] as? String ?? ""
        if target != nil, let u = asset(id: held) {
            if stageAssetId != held { putOnStage(u) }
            layersChanged()
            selectLayer(landed)
        } else if let u = asset(id: held) {
            putOnStage(u)
        }
        return true
    }

    /// File › Insert Valtz Mark (core insert_valtz_mark): the mark and
    /// its sonic logo -- a hidden asset of the project, not listed -- a
    /// new layer on top of what the stage works on, where the player is
    /// (a still's page shown): a timeline the clip, a still the mark, a
    /// sound the chord; the picture in the frame's middle third. With
    /// nothing on the stage, the project's composition -- else a 960 x
    /// 544 timeline made for it. Drawn off the main thread (a second or
    /// so the first time at a size).
    func insertValtzMark() {
        guard let core, let projectId, !insertingMark else { return }
        guard !refusedForAgent(), !refusedForColorTarget() else { return }
        let onto = stageStack.map { composedTarget($0.id) }
        let offset = onto == nil ? 0
            : pagedOnStage ? stagePage
            : clipOnStage ? videoFrame : 0
        insertingMark = true
        Task { @MainActor [weak self] in
            let r = await Task.detached {
                var extra: [String: Any] = ["offset": offset]
                if let onto { extra["onto"] = onto }
                return core.assetOp(project: projectId, "insert-mark", extra)
            }.value
            guard let self else { return }
            self.insertingMark = false
            guard r.ok, let comp = r["asset"] as? String else {
                self.flash(r.message, level: .error)
                return
            }
            self.reloadAssets(force: true)
            if self.stageAssetId != comp, let c = self.asset(id: comp) {
                self.putOnStage(c)
            }
            self.layersChanged()
            self.selectLayer(r["layer"] as? String ?? "")
        }
    }

    /// Files dropped on the stage: imported, then each instantiated as an
    /// asset is (a picture, a clip or a sound; the first that is one).
    func dropFilesOnStage(_ urls: [URL]) -> Bool {
        guard !refusedForAgent(), !refusedForColorTarget() else {
            return false
        }
        let kinds = sceneOnStage && sceneEditable
            ? ["scene3d"] : ["image", "video", "audio"]
        guard let url = urls.first(where: {
            kinds.contains(Self.stageDropKind($0))
        }) else { return false }
        if let a = asset(forFile: url) { return dropAssetOnStage(a.id) }
        importFiles([url])
        Task { @MainActor [weak self] in
            for _ in 0..<600 {
                guard let self else { return }
                if let a = self.asset(forFile: url) {
                    self.dropAssetOnStage(a.id)
                    return
                }
                try? await Task.sleep(for: .milliseconds(100))
            }
        }
        return true
    }

    /// A file's kind for the stage: a picture, a clip, a sound -- or a
    /// 3-D file (a mesh's, a cloud's) as a 3-D composition takes it.
    static func stageDropKind(_ url: URL) -> String {
        ["glb", "gltf", "ply", "splat"].contains(url.pathExtension.lowercased())
            ? "scene3d" : PromptTextView.kind(of: url)
    }

    /// The stage dragged into the prompt: what it shows CAPTURED -- every
    /// layer with its adjustments, crop and turn, keys and trim, frozen --
    /// and staged in the row (a picture, as the one to edit), so the
    /// model gets it as it looks: rendered by the core before it goes
    /// in. (A picture to edit on the stage is in the row already.)
    @discardableResult
    func addStageToPrompt() -> [UUID] {
        guard let c = captureStageAsset(selectedOnly: false) else {
            return []
        }
        let ids = addAssetReferences([c])
        if let first = ids.first,
           let item = promptAttachments.first(where: { $0.id == first }),
           item.kind == "image", !item.isBase {
            toggleBase(first)
        }
        return ids
    }

    /// The stage's picture or clip, its layers -- all, or the selected
    /// ones -- captured as an asset, frozen.
    func captureStage(selectedOnly: Bool) {
        if captureStageAsset(selectedOnly: selectedOnly) != nil {
            flash(String(localized: "Captured in Assets"))
        }
    }

    /// The capture made, its id; nil with nothing to capture.
    func captureStageAsset(selectedOnly: Bool) -> String? {
        guard !refusedForAgent() else { return nil }
        guard let core, let projectId,
              let s = stageStack ?? assets.first(where: {
                  $0.id == stageAssetId }) else { return nil }
        flushPanels()
        let name = s.op == "project" && !projectName.isEmpty
            ? projectName : s.name
        var extra: [String: Any] = [
            "asset": s.id,
            "name": String(localized: "\(name), captured"),
        ]
        if selectedOnly { extra["layers"] = Array(selectedLayers) }
        let r = core.assetOp(project: projectId, "capture", extra)
        guard r.ok, let id = r["asset"] as? String else {
            flash(r.message, level: .error)
            return nil
        }
        reloadAssets()
        return id
    }
}

// MARK: - The inspector's Assets

/// The inspector's ASSETS: everything the project holds -- pictures, clips
/// and sounds put into Valtz, each generation's result, the modified
/// copies the prompt's pictures were changed through, captures of the
/// stage -- newest first, in FOLDERS of the user's. It is the project's
/// history too: a generation stays as it was made (the project's
/// composition takes the changes), with the picture it was made from as
/// the model got it beside it.
///
///   Set Active      it is what every panel works on, changed in place
///                   (its button, a double-click, its menu)
///   drag a row      into the prompt (its row, or a mention in the text);
///                   onto the stage: INSTANTIATED in the active work --
///                   its layers on top, editable (a capture unfrozen);
///                   onto A or B under the stage: COMPARED there;
///                   onto a folder
///   its base        the small picture at a result's end: an edit's base,
///                   a clip's first picture, as the model got it -- onto
///                   A or B, or into the prompt
///   STALE           a generation nothing uses any more -- replaced, in
///                   no prompt, nothing made from it: marked, kept until
///                   removed (its menu, or Remove Stale)
struct AssetsSection: View {
    @Bindable var model: AppModel
    /// Its notes at the foot (the stacked inspector leaves them out).
    var notes = true
    @State private var renaming: String?
    @State private var dropFolder: String?
    @FocusState private var listFocused: Bool
    @FocusState private var filterFocused: Bool

    var body: some View {
        let used = model.assetsInUse
        // The project's compositions are the project, pinned on top; the
        // others -- versionless, drawn -- are listed as any asset is.
        // Being made (a task's asset, no version yet) too: T0, T1, ...
        let all = model.listedAssets
        // By id: a row asks of the set (of 16 000, each row asked of an
        // array of them).
        let stale = Set(all.filter { model.isStale($0, used: used) }
            .map(\.id))
        // The filter: the rows whose name -- or whose folder's -- has
        // every word typed; a folder holding none is left out, the others
        // open whatever their fold.
        let words = AppModel.filterWords(model.assetFilter)
        let filtering = !words.isEmpty
        let shown = filtering
            ? all.filter { model.passesAssetFilter($0, words: words) } : all
        let views = filtering
            ? model.projectViews.filter {
                AppModel.matches(words, in: [String(localized: "Project"),
                                             $0.name])
            } : model.projectViews
        let folders = filtering
            ? model.assetFolders.filter { f in
                shown.contains { $0.folder == f.id }
            } : model.assetFolders
        VStack(alignment: .leading, spacing: 6) {
            HStack(spacing: 2) {
                // Blank ones, to build up -- or a sound to record into.
                Menu {
                    Button("New Composition") { model.newBlankAsset(.timeline) }
                    Button("New Still Composition") { model.newBlankAsset(.still) }
                    Button("New Audio") { model.newBlankAsset(.sound) }
                    Button("New 3D Scene") { model.newScene() }
                } label: {
                    Image(systemName: "plus.rectangle.on.folder")
                        .foregroundStyle(.secondary)
                        .frame(width: 22, height: 20)
                        .contentShape(Rectangle())
                }
                // A borderless BUTTON's look and grey, as the tools beside
                // it: a borderless menu drew its symbol in the text's
                // darker colour.
                .menuStyle(.button)
                .buttonStyle(.plain)
                .menuIndicator(.hidden)
                .fixedSize()
                .help("A new, blank asset: a composition (a timeline), a still composition, or audio to record into")
                tool("folder.badge.plus", "New folder") {
                    if let id = model.createFolder() { renaming = id }
                }
                tool("square.and.arrow.down", "Add files to the project") {
                    importFiles()
                }
                Spacer()
                if !stale.isEmpty {
                    Button("Remove Unused (\(stale.count))") {
                        model.removeStaleAssets()
                    }
                    .buttonStyle(.borderless)
                    .help("Remove every generation nothing uses any more")
                }
                sortMenu
                // As a list, or as thumbnails: bigger pictures.
                Picker("View", selection: Binding(
                    get: { model.assetsGrid },
                    set: { g in withAnimation(AppModel.motion) {
                        model.assetsGrid = g } })) {
                    Image(systemName: "list.bullet")
                        .help("As a list")
                        .tag(false)
                    Image(systemName: "square.grid.2x2")
                        .help("As thumbnails")
                        .tag(true)
                }
                .pickerStyle(.segmented)
                .labelsHidden()
                .fixedSize()
                .controlSize(.small)
                .help("Show the assets as a list or as thumbnails")
            }
            // An agent at work holds the project: its assets are looked
            // through, not added to, filed or removed.
            .disabled(model.agentHolds)
            .padding(.horizontal, 12)
            let empty = all.isEmpty && model.projectViews.isEmpty
                && model.assetFolders.isEmpty && model.tasks.isEmpty
            // A long list filtered by name as it is typed.
            if !empty || filtering {
                FilterField(text: $model.assetFilter,
                            prompt: "Filter by name",
                            focused: $filterFocused) {
                    filterFocused = false
                }
                .help("Show only the assets whose name, or whose folder's, has these words")
                .padding(.horizontal, 12)
            }
            // The project's own composition counts: a timeline of markups
            // alone (its markups no assets of their own) is listed.
            if filtering && shown.isEmpty && views.isEmpty {
                Text("No assets match “\(model.assetFilter)”")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .multilineTextAlignment(.center)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .padding(.horizontal, 12)
            } else if empty {
                ContentUnavailableView(
                    "No assets yet", systemImage: "photo.stack",
                    description: Text("Pictures, clips and sounds put into Valtz, and everything made here, are listed here."))
                    .controlSize(.small)
                    .frame(maxHeight: .infinity)
            } else {
                ScrollViewReader { proxy in
                Group {
                    if model.assetsGrid {
                        grid(views: views, shown: shown, folders: folders,
                             stale: stale, used: used, filtering: filtering)
                    } else {
                        list(views: views, shown: shown, folders: folders,
                             stale: stale, used: used, filtering: filtering)
                    }
                }
                // The title bar's search's current asset: in sight -- in
                // the thumbnails, its folder opened first.
                .onChange(of: model.assetScrollCount) {
                    guard let id = model.assetScrollTarget else { return }
                    if model.assetsGrid, let a = model.asset(id: id) {
                        let f = a.folder ?? ""
                        model.assetsGridFolder = f.isEmpty ? nil : f
                    }
                    Task { @MainActor in
                        withAnimation(AppModel.motion) {
                            proxy.scrollTo(id, anchor: .center)
                        }
                    }
                }
                }
                // Viewing takes the list's focus: Escape there puts the
                // active asset back (as a click away from the list and
                // the stage does: AppModel.endViewingIfOutside).
                .focusable()
                .focused($listFocused)
                .focusEffectDisabled()
                // Tab is the focus's here, not view-only's.
                .onChange(of: listFocused) { _, f in
                    model.assetListFocused = f
                }
                .onDisappear { model.assetListFocused = false }
                .onKeyPress(.escape) {
                    guard model.viewedAsset != nil else { return .ignored }
                    model.endViewing()
                    return .handled
                }
                .onChange(of: model.viewedAsset) { _, v in
                    if v != nil { listFocused = true }
                }
                .onGeometryChange(for: CGRect.self) {
                    $0.frame(in: .global)
                } action: { model.assetListFrame = $0 }
                // No drop destination of its own: the section's takes what
                // is dropped on the list -- a row to the top, files
                // imported. One for rows alone here lay in FRONT of it and
                // AppKit hands a drag to the front one only: once the list
                // had a row, a file from the Finder was refused over it.
            }
            if notes {
                Text("Set an asset active to edit it. Drag it into the prompt to use it, onto the stage to place its layers in what is there, onto A or B under the stage to compare it, or onto a folder. A generation nothing uses any more is marked unused; it stays until you remove it.")
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.horizontal, 14)
                    .padding(.bottom, 12)
            }
        }
        // Media from outside -- the Finder's files, a browser's picture,
        // an app's bytes, a link, words -- into the project; a row of its
        // own: to the top of the list. The only drop destination over
        // the list -- see above.
        .onDrop(of: DroppedMedia.dropTypes,
                delegate: AssetsDrop(model: model, folder: "",
                                     targeted: .constant(false)))
    }

    /// How the panel is ordered: by when each was imported or made, its
    /// name or its kind, either way; folders on top or among the assets.
    private var sortMenu: some View {
        let s = model.assetSort
        func set(_ change: (inout AssetSort) -> Void) {
            var n = s
            change(&n)
            model.setAssetSort(n)
        }
        func check(_ on: Bool, _ title: LocalizedStringKey,
                   _ action: @escaping () -> Void) -> some View {
            Toggle(isOn: Binding(get: { on }, set: { _ in action() })) {
                Text(title)
            }
        }
        return Menu {
            Section("Sort By") {
                check(s.key == .made, "Date Imported or Made") {
                    set { $0.key = .made }
                }
                check(s.key == .name, "Name") { set { $0.key = .name } }
                check(s.key == .kind, "Kind") { set { $0.key = .kind } }
            }
            Section {
                check(s.ascending, s.key == .made ? "Oldest First"
                      : s.key == .name ? "A to Z" : "Ascending") {
                    set { $0.ascending = true }
                }
                check(!s.ascending, s.key == .made ? "Newest First"
                      : s.key == .name ? "Z to A" : "Descending") {
                    set { $0.ascending = false }
                }
            }
            Section {
                check(s.foldersFirst, "Folders on Top") {
                    set { $0.foldersFirst.toggle() }
                }
            }
        } label: {
            Image(systemName: "arrow.up.arrow.down")
                .frame(width: 22, height: 20)
        }
        .menuStyle(.borderlessButton)
        .menuIndicator(.hidden)
        .fixedSize()
        .help("Sort the assets: by when they were imported or made, by name or by kind; folders on top or among them")
    }

    /// A folder: its header, and -- open -- its assets set in under it.
    /// Folded, they slide up under the header as the block closes.
    private func folderBlock(_ f: FolderDTO, items: [AssetDTO],
                             stale: Set<String>,
                             used: Set<String>, open: Bool) -> some View {
        VStack(spacing: 2) {
            folderRow(f, count: items.count, open: open)
                .background(Color.valtzPanel)
                .zIndex(1)
            if open {
                VStack(spacing: 2) {
                    ForEach(items) { a in
                        AssetRow(model: model, asset: a,
                                 stale: stale.contains(a.id),
                                 used: used.contains(a.id))
                            .id(a.id)
                    }
                }
                .padding(.leading, 18)
                .transition(.move(edge: .top).combined(with: .opacity))
            }
        }
        .clipped()
    }

    private func folderRow(_ f: FolderDTO, count: Int,
                           open: Bool) -> some View {
        HStack(spacing: 6) {
            Image(systemName: "chevron.right")
                .font(.system(size: 9, weight: .semibold))
                .rotationEffect(.degrees(open ? 90 : 0))
                .foregroundStyle(.secondary)
                .frame(width: 10)
            Image(systemName: open ? "folder" : "folder.fill")
                .foregroundStyle(.secondary)
            if renaming == f.id {
                NameField(name: f.name) { name in
                    renaming = nil
                    if !name.isEmpty && name != f.name {
                        model.renameFolder(f.id, name)
                    }
                }
            } else {
                Text(verbatim: f.name)
                    .lineLimit(1)
                    .onTapGesture(count: 2) { renaming = f.id }
            }
            Spacer(minLength: 0)
            Text(verbatim: "\(count)")
                .foregroundStyle(.tertiary)
                .monospacedDigit()
        }
        .padding(.horizontal, 6)
        .padding(.vertical, 5)
        .background(RoundedRectangle(cornerRadius: 6)
            .fill(dropFolder == f.id ? Color.accentColor.opacity(0.18)
                                     : .clear))
        .contentShape(Rectangle())
        .onTapGesture {
            guard renaming != f.id else { return }
            model.toggleFolder(f.id)
        }
        // A row dropped on it goes in; a file from the Finder is imported,
        // as on the list (a destination for rows alone refused it here).
        .onDrop(of: DroppedMedia.dropTypes,
                delegate: AssetsDrop(model: model, folder: f.id,
                                     targeted: Binding(
                    get: { dropFolder == f.id },
                    set: { dropFolder = $0 ? f.id : nil })))
        // Dragged into the prompt's row: its media, by name, as many as
        // the row takes (AppModel.addFolderReferences).
        .onDrag {
            NSItemProvider(object: (AppModel.folderPrefix + f.id) as NSString)
        }
        .contextMenu {
            Button("Rename Folder") { renaming = f.id }
            Button("Delete Folder") { model.deleteFolder(f.id) }
        }
        .help("Its assets stay in the project when the folder is deleted")
    }

    /// The LIST: the project's compositions pinned on top, exports being
    /// written, each folder's block, the assets at the top level.
    private func list(views: [AssetDTO], shown: [AssetDTO],
                      folders: [FolderDTO], stale: Set<String>,
                      used: Set<String>, filtering: Bool) -> some View {
        ScrollView {
            LazyVStack(spacing: 2) {
                ForEach(views) { v in
                    AssetRow(model: model, asset: v, stale: false,
                             used: true)
                }
                if !views.isEmpty {
                    Divider().padding(.vertical, 4)
                }
                // Exports queued or running: a row each until the
                // file is written (no asset yet: not filtered for).
                if !filtering {
                    ForEach(model.tasks.filter {
                        $0.kind == "export" }) { t in
                        ExportTaskRow(model: model, task: t)
                    }
                }
                // A folder is ONE item of the list -- its header
                // and its rows, set in -- so a row's place never
                // depends on which ForEach the lazy stack matched
                // it to (an asset moved into a folder kept the
                // top level's place), and folding slides the rows
                // up under the header.
                // In the sort's order: folders on top or among the
                // assets.
                ForEach(model.assetItems(shown, folders: folders)) { item in
                    switch item {
                    case .folder(let f):
                        folderBlock(f, items: model.sortedAssets(
                            shown.filter { $0.folder == f.id }),
                                    stale: stale, used: used,
                                    open: filtering
                                        || !model.closedFolders
                                            .contains(f.id))
                    case .asset(let a):
                        AssetRow(model: model, asset: a,
                                 stale: stale.contains(a.id),
                                 used: used.contains(a.id))
                            .id(a.id)
                    }
                }
            }
            .padding(.horizontal, 8)
            .padding(.bottom, 8)
            // A click on the list's open space: the viewed asset
            // off the stage.
            .background(Color.clear.contentShape(Rectangle())
                .onTapGesture { model.endViewing() })
        }
    }

    /// The THUMBNAILS: as many tiles a row as the panel's width holds --
    /// two at its least -- the top level's folders tiles of their own,
    /// one opened into its own grid under a path bar back to the top.
    /// Filtered, every match at once, wherever it is filed.
    private func grid(views: [AssetDTO], shown: [AssetDTO],
                      folders: [FolderDTO], stale: Set<String>,
                      used: Set<String>, filtering: Bool) -> some View {
        // A folder deleted while open: the top again.
        let open = model.assetsGridFolder.flatMap { id in
            model.assetFolders.first { $0.id == id } }
        let items: [AppModel.AssetItem] = filtering
            ? model.sortedAssets(shown).map(AppModel.AssetItem.asset)
            : open.map { o in
                model.sortedAssets(shown.filter { $0.folder == o.id })
                    .map(AppModel.AssetItem.asset)
            } ?? model.assetItems(shown, folders: folders)
        let columns = [GridItem(.adaptive(minimum: Self.tileWidth),
                                spacing: 8, alignment: .top)]
        return VStack(spacing: 6) {
            if let open, !filtering {
                pathBar(open)
                    .padding(.horizontal, 12)
            }
            ScrollView {
                LazyVGrid(columns: columns, spacing: 10) {
                    if open == nil || filtering {
                        ForEach(views) { v in
                            AssetRow(model: model, asset: v, stale: false,
                                     used: true, tile: true)
                        }
                    }
                    ForEach(items) { item in
                        switch item {
                        case .folder(let f):
                            folderTile(f, count: shown.filter {
                                $0.folder == f.id }.count)
                        case .asset(let a):
                            AssetRow(model: model, asset: a,
                                     stale: stale.contains(a.id),
                                     used: used.contains(a.id), tile: true)
                                .id(a.id)
                        }
                    }
                }
                .padding(.horizontal, 8)
                .padding(.bottom, 8)
                // Exports queued or running: rows under the tiles until
                // their files are written.
                if !filtering && open == nil {
                    LazyVStack(spacing: 2) {
                        ForEach(model.tasks.filter {
                            $0.kind == "export" }) { t in
                            ExportTaskRow(model: model, task: t)
                        }
                    }
                    .padding(.horizontal, 8)
                }
            }
            .background(Color.clear.contentShape(Rectangle())
                .onTapGesture { model.endViewing() })
        }
    }

    /// The least width of a tile: two in a row at the panel's least width
    /// (InspectorColumn.width less its margins), more as it is widened.
    static let tileWidth: CGFloat = 120

    /// Where the thumbnails are: Assets › the folder. Assets takes them
    /// back to the top -- and, dropped on, a row out of the folder.
    private func pathBar(_ f: FolderDTO) -> some View {
        HStack(spacing: 4) {
            Button {
                withAnimation(AppModel.motion) {
                    model.assetsGridFolder = nil
                }
            } label: {
                Label("Assets", systemImage: "square.grid.2x2")
                    .labelStyle(.titleAndIcon)
                    .padding(.horizontal, 5)
                    .padding(.vertical, 2)
                    .background(Capsule()
                        .fill(dropFolder == "" ? Color.accentColor
                            .opacity(0.18) : .clear))
                    .contentShape(Rectangle())
            }
            .buttonStyle(.borderless)
            .help("Back to the top of the assets")
            .onDrop(of: DroppedMedia.dropTypes,
                    delegate: AssetsDrop(model: model, folder: "",
                                         targeted: Binding(
                        get: { dropFolder == "" },
                        set: { dropFolder = $0 ? "" : nil })))
            Image(systemName: "chevron.right")
                .font(.system(size: 9, weight: .semibold))
                .foregroundStyle(.tertiary)
            Image(systemName: "folder")
                .foregroundStyle(.secondary)
            Text(verbatim: f.name)
                .fontWeight(.semibold)
                .lineLimit(1)
                .truncationMode(.middle)
            Spacer(minLength: 0)
        }
        .font(.callout)
    }

    /// A folder among the thumbnails: a click opens it. Rows dropped on
    /// it go in; dragged into the prompt, its media.
    private func folderTile(_ f: FolderDTO, count: Int) -> some View {
        VStack(spacing: 3) {
            ZStack {
                RoundedRectangle(cornerRadius: 4)
                    .fill(Color.primary.opacity(0.04))
                Image(systemName: "folder.fill")
                    .font(.system(size: 44))
                    .foregroundStyle(Color.accentColor.opacity(0.75))
            }
            .aspectRatio(1, contentMode: .fit)
            if renaming == f.id {
                NameField(name: f.name) { name in
                    renaming = nil
                    if !name.isEmpty && name != f.name {
                        model.renameFolder(f.id, name)
                    }
                }
            } else {
                Text(verbatim: f.name)
                    .font(.callout)
                    .lineLimit(1)
                    .truncationMode(.middle)
            }
            Text(count == 1 ? String(localized: "1 asset")
                            : String(localized: "\(String(count)) assets"))
                .font(.system(size: 10))
                .foregroundStyle(.secondary)
        }
        .padding(4)
        .background(RoundedRectangle(cornerRadius: 6)
            .fill(dropFolder == f.id ? Color.accentColor.opacity(0.18)
                                     : .clear))
        .contentShape(Rectangle())
        .onTapGesture {
            guard renaming != f.id else { return }
            withAnimation(AppModel.motion) { model.assetsGridFolder = f.id }
        }
        .onDrop(of: DroppedMedia.dropTypes,
                delegate: AssetsDrop(model: model, folder: f.id,
                                     targeted: Binding(
                    get: { dropFolder == f.id },
                    set: { dropFolder = $0 ? f.id : nil })))
        .onDrag {
            NSItemProvider(object: (AppModel.folderPrefix + f.id) as NSString)
        }
        .contextMenu {
            Button("Open Folder") { model.assetsGridFolder = f.id }
            Button("Rename Folder") { renaming = f.id }
            Button("Delete Folder") { model.deleteFolder(f.id) }
        }
        .help("Its assets stay in the project when the folder is deleted")
    }

    private func importFiles() {
        let panel = NSOpenPanel()
        panel.allowsMultipleSelection = true
        panel.allowedContentTypes = [.image, .movie, .audio]
        panel.directoryURL = model.panelFolder(.attach)
        if panel.runModal() == .OK {
            model.rememberPanel(.attach, chose: panel.urls.first)
            model.importFiles(panel.urls)
        }
    }

    private func tool(_ symbol: String, _ help: LocalizedStringKey,
                      action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: symbol)
                .frame(width: 22, height: 20)
                .contentShape(Rectangle())
        }
        .buttonStyle(.borderless)
        .help(help)
    }
}

/// A folder's or an asset's name, being typed: Return or clicking away
/// keeps it, Escape leaves it as it was.
/// A drop on the list -- or on a folder's row: `folder` ("" the top):
/// rows moved there; the Finder's files, a browser's picture, an app's
/// bytes, a link to media, words: into the project (AppModel
/// .takeIntoAssets). One destination takes all of it: AppKit hands a
/// drag to the front destination only, and one for rows alone in front
/// of the files' refused every file over the list once it had a row.
/// Read off the drag's pasteboard (DroppedMedia: an onDrop closure is
/// handed providers -- promises received -- before it runs); each drop
/// said in the system log (AppModel.dropLog).
private struct AssetsDrop: DropDelegate {
    let model: AppModel
    let folder: String
    @Binding var targeted: Bool

    /// The drag's own pasteboard (DragBoard: a Dock stack's is not the
    /// named drag pasteboard).
    private var pasteboard: NSPasteboard { DragBoard.pasteboard }

    func validateDrop(info: DropInfo) -> Bool {
        // An agent at work holds the project: nothing goes into it.
        if model.agentHolds { return false }
        let pb = pasteboard
        let p = DroppedMedia.peek(pb)
        return !DroppedMedia.rows(pb).isEmpty || p.media || p.text
    }

    func dropEntered(info: DropInfo) { targeted = true }
    func dropExited(info: DropInfo) { targeted = false }

    func performDrop(info: DropInfo) -> Bool {
        targeted = false
        let pb = pasteboard
        let rows = DroppedMedia.rows(pb)
        for id in rows
        where (model.asset(id: id)?.folder ?? "") != folder {
            model.moveAsset(id, to: folder)
        }
        let intake = DroppedMedia.take(pb)
        AppModel.dropLog.notice("taken on the list: \(rows.count) row(s), \(intake.files.count) file(s), \(intake.text.count) text(s), makes \(intake.makes)")
        if !rows.isEmpty && intake.files.isEmpty && !intake.makes {
            return true
        }
        model.takeIntoAssets(intake, into: folder, words: rows.isEmpty)
        return true
    }
}

private struct NameField: View {
    @State var name: String
    let done: (String) -> Void
    @FocusState private var focused: Bool

    @State private var ended = false

    var body: some View {
        TextField("Name", text: $name)
            .capsuleTextField()
            .focused($focused)
            .onSubmit { end(name) }
            .onExitCommand { end("") }
            .onAppear { focused = true }
            .onChange(of: focused) { _, f in
                if !f { end(name) }
            }
    }

    /// Once: Return, then the focus leaving, would say it twice.
    private func end(_ text: String) {
        guard !ended else { return }
        ended = true
        done(text.trimmingCharacters(in: .whitespacesAndNewlines))
    }
}

/// One asset: its picture, its name, what it is -- and STALE when it is a
/// generation nothing uses any more.
private struct AssetRow: View {
    @Bindable var model: AppModel
    let asset: AssetDTO
    let stale: Bool
    let used: Bool
    @State private var image: CGImage?
    @State private var hovering = false
    @Environment(\.colorScheme) private var colorScheme
    /// When it was last clicked: a second click within the double-click
    /// interval is a double-click's.
    @State private var lastClick: CFTimeInterval = 0
    /// A text's click, waiting out the double-click interval.
    @State private var pendingClick: Task<Void, Never>?

    /// Shown in the thumbnails: a bigger picture, its name under it.
    var tile = false

    var body: some View {
        let a = asset
        Group {
            if tile { tileLayout } else { rowLayout }
        }
        .padding(.horizontal, tile ? 4 : 6)
        .padding(.vertical, tile ? 4 : 3)
        .background(RoundedRectangle(cornerRadius: 6)
            .fill(active ? Color.accentColor.opacity(0.10)
                  : Color.primary.opacity(hovering ? 0.06 : 0)))
        // Found by the title bar's search: lit, the current one brighter.
        .background {
            let found = model.searchLevel(a.id, .assets)
            if found != .none {
                RoundedRectangle(cornerRadius: 6)
                    .fill(Color(nsColor: .findHighlightColor)
                        .opacity(found == .current ? 0.85 : 0.3))
            }
        }
        // On the current match's bright highlight, its words dark, as
        // the system's find draws them -- in either appearance.
        .environment(\.colorScheme,
                     model.searchLevel(a.id, .assets) == .current
                        ? .light : colorScheme)
        .opacity(stale ? 0.7 : 1)
        .overlay {
            // Viewed: on the stage now, the active one waiting.
            if model.viewedAsset == a.id {
                RoundedRectangle(cornerRadius: 6)
                    .strokeBorder(Color.accentColor, lineWidth: 1.5)
            }
        }
        .contentShape(Rectangle())
        .onHover { hovering = $0 }
        // A click VIEWS it on the stage at once -- a task's, its preview
        // and progress; the second click of a double-click then does
        // more (a prompt into the box, a composition made active). One
        // gesture, the second click told by its time: a double-click
        // gesture beside a single one holds every click back for the
        // double-click interval (350 ms) to tell the two apart. (The
        // action runs after AppKit's event: NSApp.currentEvent is not the
        // click, and its clickCount can throw.)
        .onTapGesture {
            guard !renaming else { return }
            let now = CACurrentMediaTime()
            let second = now - lastClick <= NSEvent.doubleClickInterval
            lastClick = second ? 0 : now
            pendingClick?.cancel()
            pendingClick = nil
            if second {
                doubleClicked()
            } else if asset.kind == "text" {
                // Text opens the Prompt Editor; a prompt's double-click
                // puts it in the box instead -- so its click waits to know
                // which (it changes no stage).
                pendingClick = Task {
                    try? await Task.sleep(
                        for: .seconds(NSEvent.doubleClickInterval))
                    if !Task.isCancelled { clicked() }
                }
            } else {
                clicked()
            }
        }
        // Let go on it: rows into its folder, files imported there.
        .onDrop(of: DroppedMedia.dropTypes,
                delegate: AssetsDrop(model: model, folder: a.folder ?? "",
                                     targeted: .constant(false)))
        .onDrag {
            NSItemProvider(object: (AppModel.assetPrefix + a.id) as NSString)
        } preview: {
            ZStack {
                if let image {
                    Image(decorative: image, scale: 1)
                        .resizable()
                        .aspectRatio(contentMode: .fit)
                }
            }
            .frame(width: 64, height: 64)
        }
        .contextMenu {
            if let t = task {
                Button("Show on Stage") { model.showTask(t.job) }
                Button(t.running ? "Stop" : "Remove from Queue") {
                    model.cancel(job: t.job)
                }
                Divider()
                Button("Rename") { model.renamingAsset = a.id }
            } else if a.isPrompt {
                Button("Use in Prompt") { model.usePrompt(a) }
                // An enhanced prompt: the words before it, to change and
                // enhance again.
                if let up = model.promptUpstream(of: a) {
                    Button("Use Original in Prompt") { model.usePrompt(up) }
                }
            } else {
                if a.isComposition {
                    Button("Set Active") { model.activateFromList(a) }
                } else if a.kind == "image" || a.kind == "video"
                    || a.kind == "audio" {
                    // Only a composition is edited: a flat asset through
                    // its edited copy.
                    Button("Edit a Copy") {
                        model.viewedAsset = nil
                        model.viewReturn = nil
                        model.editCopy(a)
                    }
                    .help("A composition of one layer showing it, made active: what it is changed in")
                }
                if a.kind == "image" || a.kind == "video"
                    || a.kind == "audio", !project {
                    Button("Place on the Stage") {
                        model.dropAssetOnStage(a.id)
                    }
                }
                if a.isComposition && !project {
                    Button("Use as Project") { model.useAsProject(a) }
                }
                if a.isDrawn || a.assetClass == "generated" {
                    Button("Flatten") { model.flattenAsset(a) }
                        .help("A flat asset of it as it looks: a picture, a movie or a sound")
                }
                // A clip or a song made here, as it was made.
                if a.isGeneration && (a.kind == "video" || a.kind == "audio") {
                    Button("Show on Stage") { model.showMadeOnStage(a) }
                }
                Button("Add to Prompt") { model.addAssetReferences([a.id]) }
                // A program's drawing, drawn again -- another size, length,
                // seed -- or a program drawn (DESIGN §4t).
                if a.isProgramDrawing || a.isProgram {
                    Button(a.isProgram ? "Render…" : "Render Again…") {
                        model.openRenderAgain(a)
                    }
                    .disabled(model.agentHolds)
                    .help("Draw its program again, at a size and length you choose")
                }
                // A RefMod's own file, for ComfyUI-MiniMaxH3Mod or another
                // Valtz (DESIGN §4s).
                if a.kind == "refmod" {
                    Button("Save RefMod…") { model.saveRefMod(a) }
                }
                // The ASSET OPERATIONS it takes (DESIGN §4j), as the core
                // lists them -- a sound's or a clip's speech transcribed,
                // a clip summarized, a song's vocals and accompaniment
                // separated -- each new assets made from it, a task.
                ForEach(model.operations(for: a)) { op in
                    let ready = op.take(a.kind)?.ready == true
                    Button(op.title) { model.perform(op, on: a) }
                        .disabled(!ready || model.agentHolds)
                        .help(ready ? op.help : op.needs)
                }
                // A MULTI-SHOT PLAN written from the clip (DESIGN §4ab):
                // its shots, what is said and heard, what each shot shows.
                if a.kind == "video",
                   model.operation("shots")?.take("video")?.ready == true {
                    Button("Write Multi-shot Plan from Video") {
                        model.writePlanFromVideo(a.id, scratch: false)
                    }
                    .disabled(model.agentHolds)
                    .help("A multi-shot plan laid on this clip's shots and their camera, what is said and heard in it, and what each shot shows -- each read as a task of its own -- opened in the planner")
                }
                // Its BEATS (DESIGN §4v), once detected: shown on its
                // layers on every timeline -- events, drags snap to them
                // -- or not.
                if a.kind == "audio" || a.kind == "video",
                   let found = a.beats.flatMap({ model.asset(id: $0) })
                       ?? model.beatsMade(from: a) {
                    Toggle("Show Beats on Timelines", isOn: Binding(
                        get: { a.beats != nil },
                        set: { model.attachBeats($0 ? found.id : nil,
                                                 to: a.id) }))
                        .disabled(model.agentHolds)
                        .help("Its beats as events on the layers showing it: |< and >| stop at them, and drags snap to them")
                }
                // Beats detected: attached to any sound or clip -- a
                // song's to the clip cut to it.
                if a.isBeats {
                    Menu("Attach Beats To") {
                        ForEach(Array(model.beatsTargets.prefix(40))) { t in
                            Toggle(t.name, isOn: Binding(
                                get: { t.beats == a.id },
                                set: { model.attachBeats($0 ? a.id : nil,
                                                         to: t.id) }))
                        }
                    }
                    .disabled(model.agentHolds)
                }
                // Its BOOKMARKS (DESIGN §4w): its transcript's lines and
                // sounds, its summary's scenes, marked on its layers on
                // every timeline -- events, drags snap to them -- or not.
                if a.kind == "audio" || a.kind == "video" {
                    let texts = model.bookmarkTexts(of: a)
                    ForEach(texts) { t in
                        let alike = texts.filter {
                            $0.isTranscript == t.isTranscript }.count > 1
                        Toggle(isOn: Binding(
                            get: { a.bookmarks?.contains(t.id) == true },
                            set: { model.attachBookmarks(t.id, to: a.id, $0) })) {
                            if alike {
                                Text("Show Bookmarks from \(t.name)")
                            } else if t.isTranscript {
                                Text("Show Transcript as Bookmarks")
                            } else if t.isShots {
                                Text("Show Shots as Bookmarks")
                            } else {
                                Text("Show Summary as Bookmarks")
                            }
                        }
                        .disabled(model.agentHolds)
                        .help(t.isTranscript
                              ? "Its lines and the sounds heard as bookmarks on the layers showing it: |< and >| stop at them, and drags snap to them"
                              : "Its scenes as bookmarks on the layers showing it: |< and >| stop at them, and drags snap to them")
                    }
                }
                // A transcript or a summary: its moments on any sound or
                // clip -- a song's lyrics on the clip cut to it.
                if a.givesBookmarks {
                    Menu("Show as Bookmarks On") {
                        ForEach(Array(model.beatsTargets.prefix(40))) { t in
                            Toggle(t.name, isOn: Binding(
                                get: { t.bookmarks?.contains(a.id) == true },
                                set: { model.attachBookmarks(a.id, to: t.id,
                                                             $0) }))
                        }
                    }
                    .disabled(model.agentHolds)
                }
                if a.kind == "image" {
                    Divider()
                    Button("Compare as A") { model.compareAsset(a, in: .a) }
                        .disabled(!model.stageTakesCompare)
                    Button("Compare as B") { model.compareAsset(a, in: .b) }
                        .disabled(!model.stageTakesCompare)
                }
                if let base {
                    Menu("Base as Sent") {
                        Button("Compare as A") { model.compare(base, in: .a) }
                            .disabled(!model.stageTakesCompare)
                        Button("Compare as B") { model.compare(base, in: .b) }
                            .disabled(!model.stageTakesCompare)
                        Button("Show in Finder") {
                            NSWorkspace.shared.activateFileViewerSelecting(
                                [base.url])
                        }
                    }
                }
            }
            if let url = a.url, !project, a.kind != "text" {
                Button("Show in Finder") {
                    NSWorkspace.shared.activateFileViewerSelecting([url])
                }
            }
            // The project itself is not named, filed or removed here --
            // nor anything while an agent at work holds the project.
            if !project && task == nil {
                Group {
                Button("Rename") { model.renamingAsset = a.id }
                Menu("Move To") {
                    Button("Top of the List") { model.moveAsset(a.id, to: "") }
                        .disabled((a.folder ?? "").isEmpty)
                    if !model.assetFolders.isEmpty { Divider() }
                    ForEach(model.assetFolders) { f in
                        Button(f.name) { model.moveAsset(a.id, to: f.id) }
                            .disabled(a.folder == f.id)
                    }
                }
                Divider()
                Button("Remove from Project") { model.removeAsset(a.id) }
                    .disabled(used)
                }
                .disabled(model.agentHolds)
            }
        }
        .help(used ? Text("In use: on the stage, in the prompt, or a part of another asset")
                   : Text(verbatim: a.name))
        .task(id: "\(a.id)-\(a.modified)-\(a.head)-\(tile)") {
            guard let core = model.core, let project = model.projectId
            else { return }
            if a.kind == "audio", let url = a.url {
                image = await AudioWaveform.image(
                    url, width: tile ? 384 : 192, height: tile ? 384 : 96)
                return
            }
            // A prompt is words, a RefMod latents: its symbol is its
            // picture.
            if a.kind == "text" || a.kind == "refmod" { return }
            // A 3-D asset: drawn by the app's renderer.
            if model.isSceneAsset(a) {
                image = SceneThumbnails.shared.image(
                    for: a, model: model, pixels: tile ? 384 : 96)
                return
            }
            let id = a.id
            let px = tile ? 384 : 96
            image = await Task.detached(priority: .utility) {
                core.thumbnail(project: project, asset: id, maxPixels: px)
                    .flatMap { AppModel.loadImage($0) }
            }.value
        }
    }

    /// The list's row: a small picture, the name and what it is, its
    /// badges and buttons after.
    private var rowLayout: some View {
        HStack(spacing: 8) {
            thumbnail(side: 36)
            VStack(alignment: .leading, spacing: 1) {
                HStack(spacing: 4) {
                    nameView
                    badges
                }
                Text(verbatim: subtitle)
                    .font(.system(size: 10))
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
            }
            Spacer(minLength: 0)
            sides
            if let base {
                BaseThumb(model: model, entry: base)
            }
            if let t = task {
                TaskBadge(task: t)
            }
            hoverButton
        }
    }

    /// The thumbnails' tile: the picture as large as the column, its
    /// name and what it is under it; its compare side, task and base on
    /// the picture's corners.
    private var tileLayout: some View {
        VStack(spacing: 3) {
            GeometryReader { g in
                thumbnail(side: g.size.width)
            }
            .aspectRatio(1, contentMode: .fit)
            .overlay { tilePlayback }
            .overlay(alignment: .topLeading) {
                if let t = task { TaskBadge(task: t).padding(4) }
            }
            .overlay(alignment: .topTrailing) {
                HStack(spacing: 2) {
                    sides
                    hoverButton
                        .background(Circle().fill(.regularMaterial))
                }
                .padding(4)
            }
            .overlay(alignment: .bottomLeading) {
                if let base {
                    BaseThumb(model: model, entry: base).padding(4)
                }
            }
            nameView
                .font(.callout)
                .frame(maxWidth: .infinity)
            HStack(spacing: 4) {
                badges
            }
            Text(verbatim: subtitle)
                .font(.system(size: 10))
                .foregroundStyle(.secondary)
                .lineLimit(1)
                .truncationMode(.middle)
        }
        .multilineTextAlignment(.center)
        .background(TileProbe(player: model.tilePlayer, asset: asset.id))
    }

    /// A clip or a sound plays on its tile: its play / pause in the
    /// middle while the pointer is over the tile, a clip's picture over
    /// the thumbnail and how far it is along the foot (TilePlayer).
    private var tilePlayable: Bool {
        let a = asset
        return (a.kind == "video" || a.kind == "audio") && !a.isComposition
            && a.url != nil && a.missing == nil && task == nil
    }

    @ViewBuilder
    private var tilePlayback: some View {
        let tp = model.tilePlayer
        let mine = tp.asset == asset.id
        if tilePlayable {
            ZStack {
                if mine, asset.kind == "video", let p = tp.player {
                    TileVideo(player: p)
                        .clipShape(RoundedRectangle(cornerRadius: 4))
                }
                if mine {
                    GeometryReader { g in
                        Capsule()
                            .fill(Color.accentColor)
                            .frame(width: max(2, g.size.width * tp.progress),
                                   height: 2)
                            .frame(maxHeight: .infinity,
                                   alignment: .bottom)
                    }
                    .padding(.horizontal, 3)
                    .padding(.bottom, 2)
                    .allowsHitTesting(false)
                }
                if hovering {
                    let on = mine && tp.playing
                    Button {
                        if let url = asset.url {
                            tp.toggle(asset.id, url: url)
                        }
                    } label: {
                        Image(systemName: on ? "pause.fill" : "play.fill")
                            .font(.system(size: 14, weight: .semibold))
                            .foregroundStyle(.white)
                            .frame(width: 34, height: 34)
                            .background(Circle().fill(.black.opacity(0.5)))
                            .contentShape(Circle())
                    }
                    .buttonStyle(.plain)
                    .help(on ? Text("Pause") : Text("Play"))
                }
            }
        }
    }

    /// Its picture -- a waveform for a sound, a symbol for words -- in a
    /// square of `side` points; being made, its task's latest preview.
    private func thumbnail(side: CGFloat) -> some View {
        let a = asset
        return ZStack {
                RoundedRectangle(cornerRadius: 4)
                    .fill(Color.primary.opacity(0.06))
                if let image {
                    Image(decorative: image, scale: 1)
                        .resizable()
                        .aspectRatio(contentMode: .fit)
                        .clipShape(RoundedRectangle(cornerRadius: 4))
                } else {
                    Image(systemName: symbol)
                        .font(.system(size: max(13, side / 4)))
                        .foregroundStyle(.tertiary)
                }
            }
            .frame(width: side, height: side)
            .overlay {
                // Being made: its latest preview, or a spinner before one.
                if let t = task {
                    if let thumb = model.taskThumbs[a.id] {
                        Image(decorative: thumb, scale: 1)
                            .resizable()
                            .aspectRatio(contentMode: .fit)
                            .clipShape(RoundedRectangle(cornerRadius: 4))
                    } else if t.running {
                        ProgressView().controlSize(.small)
                    }
                }
            }
            .overlay(alignment: .bottomTrailing) {
                if a.kind == "video" {
                    Image(systemName: "video.fill")
                        .font(.system(size: 7))
                        .foregroundStyle(.white)
                        .padding(2)
                        .background(Circle().fill(.black.opacity(0.55)))
                        .padding(1)
                }
            }
    }

    /// Its name, or the field it is typed in.
    @ViewBuilder
    private var nameView: some View {
        let a = asset
        if renaming {
            NameField(name: a.name) { name in
                model.renamingAsset = nil
                if !name.isEmpty && name != a.name {
                    model.renameAsset(a.id, name)
                }
            }
        } else {
            Text(verbatim: project ? String(localized: "Project") : a.name)
                .fontWeight(project ? .semibold : .regular)
                .lineLimit(1)
                .truncationMode(.middle)
        }
    }

    /// Active, Missing, Unused.
    @ViewBuilder
    private var badges: some View {
        let a = asset
            if active {
                Text("Active")
                    .font(.system(size: 9, weight: .semibold))
                    .foregroundStyle(Color.accentColor)
                    .padding(.horizontal, 4)
                    .padding(.vertical, 1)
                    .background(Capsule().fill(
                        Color.accentColor.opacity(0.15)))
                    .help("On the stage: every panel works on it")
            }
            if let missing = a.missing {
                // Its file is not there: drawn as nothing where
                // it is used, the project read-only.
                Text("Missing")
                    .font(.system(size: 9, weight: .semibold))
                    .foregroundStyle(.red)
                    .padding(.horizontal, 4)
                    .padding(.vertical, 1)
                    .background(Capsule().fill(
                        Color.red.opacity(0.15)))
                    .help("Its file is missing: \(missing)")
            }
            if stale {
                Text("Unused")
                    .font(.system(size: 9, weight: .semibold))
                    .foregroundStyle(.orange)
                    .padding(.horizontal, 4)
                    .padding(.vertical, 1)
                    .background(Capsule().fill(
                        Color.orange.opacity(0.15)))
                    .help("Nothing uses this generation any more: not the stage, the prompt or another asset. It stays until you remove it.")
            }
    }

    /// Hovered: a prompt put in the box, a composition set active.
    @ViewBuilder
    private var hoverButton: some View {
        let a = asset
    if task != nil {
        EmptyView()
    } else if hovering && a.isPrompt {
        // A prompt goes into the box, its media named by position.
        Button {
            model.usePrompt(a)
        } label: {
            Image(systemName: "text.insert")
                .font(.system(size: 13))
                .contentShape(Rectangle())
        }
        .buttonStyle(.borderless)
        .help("Use in the prompt: its references bind to the row's media by position")
    } else if hovering && a.isComposition
                && (!active || model.viewedAsset == a.id) {
        Button {
            model.activateFromList(a)
        } label: {
            Image(systemName: "pencil.circle")
                .font(.system(size: 14))
                .contentShape(Rectangle())
        }
        .buttonStyle(.borderless)
        .help("Set active: edit it on the stage")
    }
    }

    /// The task making it, while it is queued or running.
    private var task: TaskDTO? { model.task(of: asset.id) }

    /// Its name being typed (the menu's Rename).
    private var renaming: Bool {
        model.renamingAsset == asset.id && !project
    }

    /// The ACTIVE composition: what every panel works on, and where a
    /// generation lands (a flat asset is never active, only viewed).
    private var active: Bool {
        model.activeComposition?.id == asset.id
    }

    /// The picture it was made from, as the model got it.
    private var base: HistoryEntryDTO? { model.baseEntry(of: asset) }

    /// "A" / "B" while the compare shows it on that side.
    @ViewBuilder
    private var sides: some View {
        let inA = model.stage.aCompared == asset.id
        let inB = model.stage.bCompared == asset.id
        if inA || inB {
            HStack(spacing: 2) {
                if inA { SideBadge(side: "A") }
                if inB { SideBadge(side: "B") }
            }
        }
    }

    /// The project's own composition: its row is the project.
    private var project: Bool { asset.op == "project" }

    private var symbol: String {
        switch asset.kind {
        case "video": "film"
        case "audio": "waveform"
        case "image": "photo"
        case "text": asset.bound != nil ? "link" : "text.quote"
        case "refmod": "cube.transparent"
        default: "doc"
        }
    }

    /// "Prompt · made 3 · kept as it is": what a prompt has made; once
    /// anything, it is not changed in place.
    private var promptSubtitle: String {
        let n = asset.uses ?? 0
        let made = String(n)
        // A BOUND prompt: its references with it (the Atlas's bind).
        let refs = asset.bound?.count ?? 0
        if refs > 0 {
            let with = refs == 1 ? String(localized: "Bound with 1 reference")
                : String(localized: "Bound with \(String(refs)) references")
            if let up = model.promptUpstream(of: asset) {
                return String(localized: "Enhanced from “\(up.name)” · \(with)")
            }
            return n > 0 ? String(localized: "\(with) · made \(made)") : with
        }
        // An enhanced prompt: the words it was made from, by name.
        if let up = model.promptUpstream(of: asset) {
            let name = up.name
            return n > 0
                ? String(localized: "Enhanced from “\(name)” · made \(made)")
                : String(localized: "Enhanced from “\(name)”")
        }
        guard n > 0 else {
            // Enhanced, nothing else made from it: kept all the same.
            guard (asset.enhanced ?? 0) > 0 else {
                return String(localized: "Prompt · nothing made from it yet")
            }
            // Bound with references (a prompt of its own made from it),
            // or enhanced.
            let bound = model.assets.contains {
                $0.op == "bind-prompt" && $0.promptInput == asset.id
            }
            return bound
                ? String(localized: "Prompt · bound · kept as it is")
                : String(localized: "Prompt · enhanced · kept as it is")
        }
        return String(localized: "Prompt · made \(made) · kept as it is")
    }

    /// What the project's layer 0 shows.
    private var layer0Name: String {
        asset.layerStack.first { $0.id.isEmpty }?.source
            .flatMap { id in model.asset(id: id)?.name } ?? "—"
    }

    /// When it was made: "12:38" today, else "Oct 3, 12:38".
    private var made: String {
        let d = Date(timeIntervalSince1970: Double(asset.created) / 1000)
        return Calendar.current.isDateInToday(d)
            ? d.formatted(date: .omitted, time: .shortened)
            : d.formatted(.dateTime.month(.abbreviated).day().hour()
                .minute())
    }

    /// A click: text into the Prompt Editor, beside the prompt, to look
    /// at; anything else viewed on the stage -- the editor going, unless
    /// something is being written in it: then only its small stage shows
    /// it.
    private func clicked() {
        let a = asset
        // The Agent's screen shows no stage and no Prompt Editor: a row is
        // dragged into its input; a transcript double-clicked reopens.
        if model.screen == .agent { return }
        if a.kind == "text" {
            model.openTextAsset(a)
            return
        }
        // The compare on: the stage stays the two sides' (said).
        guard !model.refusedForCompare(a) else { return }
        // A RefMod, made: nothing to view (said), the editor left as it
        // is. One being made shows its task, as any.
        if task == nil, model.refusedForRefMod(a) { return }
        if !(model.promptImmersive && model.editorEdited) {
            model.retreatFromEditor()
        }
        if let t = task {
            model.showTask(t.job)
        } else {
            model.viewAsset(a)
        }
    }

    /// A double-click's second click: a prompt into the box, a
    /// composition made active; a flat asset stays viewed. Another kind
    /// than text is to be worked on: the Prompt Editor goes, even while
    /// something is being written in it.
    private func doubleClicked() {
        let a = asset
        if model.screen == .agent {
            if a.isAgentTranscript { model.openAgentChat(transcript: a) }
            return
        }
        // A RefMod, made: its first click said there is nothing to view.
        if task == nil, a.kind == "refmod" { return }
        // Another kind than text: the Prompt Editor goes.
        if a.kind != "text" { model.retreatFromEditor() }
        if let t = task {
            model.showTask(t.job)
        } else if a.isPrompt {
            model.usePrompt(a)
        } else if a.isComposition {
            model.activateFromList(a)
        } else {
            // Only a composition is made active: a flat one is viewed.
            model.viewAsset(a)
        }
    }

    /// "Generated 12:38 · 832 × 480", "Edited copy · …", "Capture · 2
    /// layers".
    private var subtitle: String {
        let a = asset
        // Being made: what it is doing, or how many run before it -- and,
        // sent to a fleet member, where (DESIGN §11).
        if let t = task {
            let doing: String
            if t.running {
                if let p = model.jobs[t.job]?.phase {
                    doing = p.caption(kind: a.kind == "video" ? .video
                                      : a.kind == "audio" ? .audio : .image)
                } else {
                    doing = String(localized: "Preparing…")
                }
            } else if t.waits {
                // Out of the line until what it needs has downloaded.
                return AppModel.waitingCaption(t)
            } else if let with = t.split {
                // Split: waiting for the member's half to begin.
                return String(localized: "Waiting for \(with) to start its half")
            } else if t.runner != "local" && t.position == 0 {
                // Sent, not begun there yet.
                return String(localized: "Sent to \(t.runner)")
            } else {
                doing = t.position <= 1
                    ? String(localized: "Queued · next")
                    : String(localized: "Queued · \(String(t.position)) ahead")
            }
            if let with = t.split {
                return String(localized: "\(doing) · split with \(with)")
            }
            return t.runner == "local" ? doing
                : String(localized: "\(doing) · on \(t.runner)")
        }
        let what: String = switch a.op {
        case _ where a.isProject:
            String(localized: "Layer 0: \(layer0Name)")
        case _ where a.isMarkupAsset: String(localized: "Markup")
        case _ where a.isComposition:
            a.kind == "audio" ? String(localized: "Composition · sound")
                : a.isTimeline ? String(localized: "Composition")
                : String(localized: "Still composition")
        case _ where a.from?.asset != nil:
            String(localized: "Flattened")
        case "generate-image", "generate-video", "generate-audio",
             "generate-speech":
            String(localized: "Generated \(made)")
        case "edit-image": String(localized: "Edited by a model \(made)")
        case "transcribe-audio": String(localized: "Transcribed \(made)")
        case "summarize-video": String(localized: "Summarized \(made)")
        case "separate-audio": String(localized: "Separated \(made)")
        case "track-beats": String(localized: "Beats found \(made)")
        case "detect-shots": String(localized: "Shots found \(made)")
        case _ where a.kind == "text" && (a.tags ?? []).contains("plan"):
            String(localized: "Multi-shot plan")
        case "make-refmod": String(localized: "RefMod made \(made)")
        case "upscale-image", "upscale-video":
            String(localized: "Upscaled \(made)")
        default:
            a.isPrompt ? promptSubtitle
                : a.kind == "audio" ? String(localized: "Sound")
                : a.kind == "refmod" ? String(localized: "RefMod")
                : String(localized: "Imported")
        }
        var parts = [what]
        // A RefMod: what it costs the DiT, not a size.
        if let r = a.info?.refmod {
            parts.append(String(localized: "\(r.tokens) tokens"))
        } else if a.isComposition, a.kind != "audio", let f = a.ownFrame {
            parts.append("\(f.w) × \(f.h)")
        } else if !a.isComposition, let f = a.info?.frame, f.w > 0 {
            parts.append("\(f.w) × \(f.h)")
        }
        // A timeline's own length at its own rate -- not its stand-in's
        // (a guide of a clip's last 2.3 s showed the whole clip's 5.2 s).
        if a.isTimeline, a.kind == "video", let n = a.timeline ?? a.length,
           let r = a.compositionRate, n > 0 {
            parts.append(String(format: "%.1f", Double(n) / r.fps) + " s")
        } else if a.kind == "video", let n = a.info?.frames,
           let r = a.info?.frameRate, n > 0 {
            parts.append(String(format: "%.1f", Double(n) / r.fps) + " s")
        }
        let n = (a.layers ?? []).count
        if n > 1 {
            parts.append(String(localized: "\(String(n)) layers"))
        }
        return parts.joined(separator: " · ")
    }
}

/// A task's place in the queue -- T0 the one running, T1 next, ... --
/// on the right of its row.
private struct TaskBadge: View {
    let task: TaskDTO

    var body: some View {
        if task.waits {
            Image(systemName: "arrow.down.circle")
                .font(.system(size: 12, weight: .semibold))
                .foregroundStyle(Color.accentColor)
                .frame(height: 16)
                .help(Text("Waiting for its model to download: it joins the queue then."))
        } else {
            number
        }
    }

    private var number: some View {
        Text(verbatim: task.badge)
            .font(.system(size: 9, weight: .bold).monospacedDigit())
            .foregroundStyle(task.running ? Color.white : Color.accentColor)
            .padding(.horizontal, 5)
            .frame(height: 16)
            .background(Capsule().fill(task.running
                ? Color.accentColor : Color.accentColor.opacity(0.15)))
            .help(task.running
                  ? Text("Running now. Click the row to watch it on the stage.")
                  : Text("In the queue: it runs when the tasks before it are done."))
    }
}

/// An export in the task queue: the file it writes, until it is written.
private struct ExportTaskRow: View {
    @Bindable var model: AppModel
    let task: TaskDTO
    @State private var hovering = false

    var body: some View {
        HStack(spacing: 8) {
            ZStack {
                RoundedRectangle(cornerRadius: 4)
                    .fill(Color.primary.opacity(0.06))
                Image(systemName: "square.and.arrow.up")
                    .foregroundStyle(.secondary)
            }
            .frame(width: 36, height: 36)
            VStack(alignment: .leading, spacing: 1) {
                Text(verbatim: file)
                    .lineLimit(1)
                    .truncationMode(.middle)
                Text(verbatim: subtitle)
                    .font(.system(size: 10))
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
            }
            Spacer(minLength: 0)
            TaskBadge(task: task)
        }
        .padding(.horizontal, 6)
        .padding(.vertical, 3)
        .background(RoundedRectangle(cornerRadius: 6)
            .fill(model.exportShow?.job == task.job
                  ? Color.accentColor.opacity(0.10)
                  : Color.primary.opacity(hovering ? 0.06 : 0)))
        .contentShape(Rectangle())
        .onHover { hovering = $0 }
        .onTapGesture { model.showTask(task.job) }
        .contextMenu {
            Button("Show on Stage") { model.showTask(task.job) }
            Button(task.running ? "Stop" : "Remove from Queue") {
                model.cancel(job: task.job)
            }
        }
        .help(Text(verbatim: task.destination ?? file))
    }

    private var file: String {
        ((task.destination ?? task.title) as NSString).lastPathComponent
    }

    private var subtitle: String {
        if task.running {
            if let p = model.jobs[task.job]?.phase {
                return p.caption(kind: .video)
            }
            return String(localized: "Export · preparing…")
        }
        return String(localized: "Export · queued")
    }
}

/// A or B: where the compare shows an asset.
private struct SideBadge: View {
    let side: String

    var body: some View {
        Text(verbatim: side)
            .font(.system(size: 9, weight: .bold))
            .frame(width: 15, height: 15)
            .background(Circle().fill(Color.accentColor.opacity(0.2)))
            .help(side == "A" ? "Shown on the stage as A"
                              : "Shown on the stage as B")
    }
}

/// The picture a result was made from, as the model got it -- an edit's
/// base, a clip's first picture -- small, at the end of its row: dragged
/// onto A or B under the stage to compare it, or into the prompt.
private struct BaseThumb: View {
    let model: AppModel
    let entry: HistoryEntryDTO
    @State private var image: CGImage?

    var body: some View {
        let inA = model.stage.aCompared == entry.id
        let inB = model.stage.bCompared == entry.id
        ZStack {
            RoundedRectangle(cornerRadius: 3)
                .fill(Color.primary.opacity(0.06))
            if let image {
                Image(decorative: image, scale: 1)
                    .resizable()
                    .aspectRatio(contentMode: .fit)
                    .clipShape(RoundedRectangle(cornerRadius: 3))
            }
        }
        .frame(width: 24, height: 24)
        .overlay {
            if inA || inB {
                RoundedRectangle(cornerRadius: 3)
                    .strokeBorder(Color.accentColor, lineWidth: 1.5)
            }
        }
        .overlay(alignment: .topTrailing) {
            if inA || inB {
                Text(verbatim: inA ? "A" : "B")
                    .font(.system(size: 7, weight: .bold))
                    .foregroundStyle(.white)
                    .frame(width: 10, height: 10)
                    .background(Circle().fill(Color.accentColor))
                    .offset(x: 4, y: -4)
            }
        }
        .help(entry.rendered
              ? "Made from this, as the model got it (adjusted or cropped). Drag it onto A or B to compare."
              : "Made from this. Drag it onto A or B to compare.")
        .accessibilityLabel(Text("Base as sent"))
        .draggable(entry.url) {
            ZStack {
                if let image {
                    Image(decorative: image, scale: 1)
                        .resizable()
                        .aspectRatio(contentMode: .fit)
                }
            }
            .frame(width: 64, height: 64)
        }
        .task(id: entry.id) {
            let u = entry.url
            image = await Task.detached(priority: .utility) {
                guard let src = CGImageSourceCreateWithURL(u as CFURL, nil)
                else { return nil }
                return CGImageSourceCreateThumbnailAtIndex(src, 0, [
                    kCGImageSourceCreateThumbnailFromImageAlways: true,
                    kCGImageSourceCreateThumbnailWithTransform: true,
                    kCGImageSourceThumbnailMaxPixelSize: 64,
                ] as CFDictionary)
            }.value
        }
    }
}

/// How the Assets panel orders what it holds (AppModel.assetSort).
struct AssetSort: Codable, Equatable {
    enum Key: String, Codable, CaseIterable {
        /// When it was imported or made.
        case made
        case name
        case kind
    }
    var key: Key = .made
    /// Newest first by default, as the list always was.
    var ascending = false
    var foldersFirst = true
}
