import AppKit
import SwiftUI

// MARK: - The timeline, in the model

/// One row of the TIMELINE (DESIGN §10a Timeline): a layer of the
/// composition on the stage, top first, where it lies in the
/// composition's frames (a still's pages) -- or a FOLDER's header over
/// its layers, its span theirs together.
/// A BOOKMARK on a layer's block (DESIGN §4w): what it marks, where it
/// starts and ends on the timeline's frames, its words.
struct TimelineBookmark: Equatable {
    enum Kind: String { case speech, sound, scene }
    var frame: Int
    var end: Int
    var kind: Kind
    var text: String

    /// What its tooltip says.
    var tip: String {
        switch kind {
        case .speech: String(localized: "Speech: \(text)")
        case .sound: String(localized: "Sound: \(text)")
        case .scene: String(localized: "Scene: \(text)")
        }
    }
}

struct TimelineRow: Equatable, Identifiable {
    enum Kind: Equatable {
        case clip, sound, picture, markup, composition, still, blank
        case folder
        /// A 3-D composition's object (DESIGN §6c): its row the object's
        /// own keys over the scene's frames, its children set in under it.
        case object
    }
    /// A layer's id; a folder's "folder:<id>".
    var id: String
    var title: String
    var kind: Kind
    var visible: Bool
    /// LOCKED (core set_layer_locked): pressed, it is selected and the
    /// player goes there -- nothing of it is dragged, stretched or cut.
    var locked = false
    /// A TRACK SEPARATOR (core set_layer_separator): in the track view it
    /// starts a track of its own, never laid in the track below it.
    var separator = false
    /// Its first frame, and the frame after its last -- nil while it runs
    /// on to the end, as a picture does.
    var start: Int
    var end: Int?
    /// Its keys (look, speed, sound), on the timeline's frames.
    var keys: [Int]
    /// Its source's BEATS where they fall, on the timeline's frames
    /// (DESIGN §4v): those attached to the sound or clip it shows, through
    /// its marks, speed and start -- events, and what drags snap to.
    var beats: [Int] = []
    /// Its source's BOOKMARKS where they fall (DESIGN §4w): a transcript's
    /// lines and sounds, a video summary's scenes attached to what it
    /// shows -- marked on its block, events, and what drags snap to.
    var bookmarks: [TimelineBookmark] = []
    /// What it carries that a drag snaps to: its beats and where its
    /// bookmarks start.
    var moments: [Int] { beats + bookmarks.map(\.frame) }
    /// How its values go on from a key to the next (by the first one's
    /// frame): MOVING -- some track linear or a spline there, drawn
    /// o>----->o -- or HELD, changing at once at the next, o     |o;
    /// absent where nothing changes.
    enum Way: Equatable { case moves, jumps }
    var ways: [Int: Way] = [:]
    /// The keys a drag moves: its tracks' (the first frame's dot may be
    /// where the layer starts alone).
    var movable: Set<Int> = []
    /// A sound alone: its waveform's file, and the source seconds its
    /// span shows.
    var wave: URL?
    var from = 0.0
    var until: Double?
    /// The scissors can cut it: a clip or a sound as imported or made, or
    /// a part cut from one.
    var cuttable: Bool
    /// Its block's end stretches it: a still -- a picture, a markup, a
    /// still composition -- whose length is its own (a clip's is its
    /// marks').
    var stretchable = false
    /// Its block's EDGES drag its marks (a clip, a sound, a composition
    /// at one speed: Controller::trim_layer_edge) -- the left one its
    /// mark-in and start together, the right one its mark-out -- as far
    /// as its content goes: its start no earlier than `earliest`, its end
    /// no later than `latest` (nil: as far as the timeline goes).
    var trimmable = false
    var earliest = 0
    var latest: Int?
    /// The folder it is in (a layer), or it is (a header); folded shut.
    var folder: String?
    var folded = false
    /// A folder's: where its layers play, together -- [start, end)
    /// spans, merged; its layers' ids, bottom first.
    var union: [Range<Int>] = []
    var members: [String] = []
    /// A MASK of the layer below it; the bottom layer (none below it to
    /// mask); showing a composition (decomposed from its menu); placed
    /// (what it shows is set by a drop on its header).
    var mask = false
    var bottom = false
    var composite = false
    var placed = false

    /// A 3-D object's: how deep in its parents it lies, whether it has
    /// children (a fold before its name), the symbol that says what it is.
    var level: Int?
    var opens = false
    var glyph: String?

    var isFolder: Bool { kind == .folder }
    /// Set in under a folder's header (a 3-D object: under its parents).
    var depth: Int { level ?? (folder != nil && !isFolder ? 1 : 0) }
    /// Folded or opened by a click before its name: a folder's header, a
    /// 3-D object with children.
    var foldable: Bool { isFolder || opens }
    /// What its fold names: a folder's id, an object's own.
    var foldID: String { folder ?? id }
    /// The layer's id; nil for a folder's header.
    var layer: String? { isFolder ? nil : id }

    static func folderID(_ f: String) -> String { "folder:" + f }
}

/// What happens where two layers overlap (core project::Transition):
/// `from` ends first; "cut", "dissolve", "dip-black", "dip-white".
struct TimelineTransition: Equatable {
    var from: String
    var to: String
    var kind: String
}

/// What the timeline draws: its rows, its length and rate, where the
/// player is, the selected layer, its tools and zoom, its transitions --
/// and its EVENTS, where |< and >| go: a key, where a layer begins or
/// ends, the timeline's start and end.
/// What a timeline's rows are laid out from (AppModel.timelineLayout).
struct TimelineLayoutKey: Equatable {
    var asset: AssetDTO
    var assets: Int
    var plan: UInt64?
    var active: String
    var adjust: Keyframes<ImageAdjustments>?
    var crop: ClipCrop?
    var speed: Keyframes<LayerSpeed>?
    var sound: Keyframes<LayerSound>?
    var folded: Set<String>
    var rate: FrameRate
    var tracks: Bool
}

struct TimelineModel: Equatable {
    var rows: [TimelineRow] = []
    var frames = 1
    var rate = FrameRate.fallback
    var paged = false
    var playhead = 0
    /// The selected layer's id ("" layer 0) -- `noLayer` while none is.
    var selected = ""
    static let noLayer = "\u{0}none"
    /// Layers ⌘-clicked into the selection (several: to group, merge).
    var chosen: Set<String> = []
    var cutting = false
    var zoom = 1.0
    var events: [Int] = []
    var transitions: [TimelineTransition] = []
    /// The TRACK VIEW's tracks (AppModel.timelineTracks): each a run of
    /// `rows`, top first, drawn as one row; nil in the layer view, where
    /// each row is one.
    var lanes: [Range<Int>]?
    /// An agent at work holds the project (AppModel.agentHolds): a press
    /// selects, folds and scrubs; nothing is moved, cut, named, shown,
    /// hidden, joined or dropped.
    var readOnly = false
    /// The headers' column (AppModel.timelineNameWidth).
    var nameWidth: CGFloat = 168
    /// The title bar's search for layer names: the rows it found, lit, and
    /// the current one -- brighter, scrolled into sight.
    var found: Set<String> = []
    var foundCurrent: String?
    /// Nothing on the stage has layers -- a flat picture viewed, nothing
    /// at all: said in the card.
    var empty = false
    /// A 3-D composition's objects (DESIGN §6c), not layers: a press on a
    /// header selects, folds, shows or hides; on the track, scrubs.
    var scene = false
    /// A still's page shown (from 0), as its headers' menus name it; the
    /// two layers selected can be merged.
    var page = 0
    var mergeable = false
}

extension AppModel {
    /// What the timeline shows: the active composition when it is on the
    /// stage and runs in time -- a timeline, or a still with pages.
    var timelineAsset: AssetDTO? {
        guard let s = stageStack, s.isComposition,
              activeComposition?.id == s.id else { return nil }
        return s
    }

    /// The SCISSORS' keys, wherever the keyboard is in the window but text,
    /// a list or a control (a timeline header's name field, the Assets
    /// list): S takes them up or puts them away -- a key the markup
    /// toolbar's tools leave free (V B E L R C P I, and X) -- and Escape
    /// puts them away. While the timeline is open on a timeline (a still's
    /// pages are not cut), no modifier held. Handled -- true -- or left to
    /// go on (the timeline's own keyDown had Escape only while it held the
    /// keyboard, which a click on a block does not give it).
    func scissorsKey(_ e: NSEvent) -> Bool {
        guard timelineOpen, fleetServing == nil, let w = e.window,
              !(w is NSPanel), editorWindow == nil || w === editorWindow,
              let a = timelineAsset, !a.isStill else { return false }
        let fr = w.firstResponder
        if fr is NSText || fr is NSTableView || fr is NSOutlineView
            || fr is NSCollectionView || fr is NSControl { return false }
        let mods = e.modifierFlags.intersection(.deviceIndependentFlagsMask)
            .subtracting([.capsLock, .numericPad, .function])
        guard mods.isEmpty, !agentHolds else { return false }
        if e.keyCode == 53 {
            guard timelineCutting else { return false }
            timelineCutting = false
            return true
        }
        // Backspace (or Delete): the selected layer taken off, asked first
        // -- Return confirms, Escape cancels. Not while markup has objects
        // selected (theirs, to delete).
        if e.keyCode == 51 || e.keyCode == 117 {
            guard !layerNoneSelected, markup.selection.isEmpty,
                  canRemoveLayer(activeLayer) else { return false }
            if !e.isARepeat { askRemoveSelectedLayer() }
            return true
        }
        // By the letter, else -- a layout of other letters -- by its key
        // on a US keyboard.
        let ch = (e.charactersIgnoringModifiers ?? "").lowercased()
        let latin = ch.count == 1 && ch.first.map {
            $0.isASCII && $0.isLetter } == true
        guard latin ? ch == "s" : e.keyCode == 1 else { return false }
        if !e.isARepeat { timelineCutting.toggle() }
        return true
    }

    /// The selected layer taken off the timeline, asked first: Remove the
    /// default (Return), Cancel Escape's.
    func askRemoveSelectedLayer() {
        let id = activeLayer
        guard let layer = stageStack?.layerStack.first(where: { $0.id == id })
        else { return }
        let alert = NSAlert()
        alert.messageText = String(localized: "Remove “\(layer.title)”?")
        alert.informativeText = String(localized: "The layer is taken off the timeline. Undo brings it back.")
        alert.addButton(withTitle: String(localized: "Remove"))
        alert.addButton(withTitle: String(localized: "Cancel"))
        let answer: (NSApplication.ModalResponse) -> Void = { [weak self] r in
            guard let self, r == .alertFirstButtonReturn else { return }
            self.removeLayer(id)
        }
        // (a snapshot run: answered as told)
        if let a = ProcessInfo.processInfo.environment[
            "VALTZ_SNAPSHOT_REMOVE_ANSWER"] {
            FileHandle.standardError.write(Data(
                "snapshot: remove-layer ask=\(alert.messageText) answer=\(a)\n".utf8))
            answer(a == "remove" ? .alertFirstButtonReturn
                                 : .alertSecondButtonReturn)
            return
        }
        if let w = editorWindow {
            alert.beginSheetModal(for: w, completionHandler: answer)
        } else {
            answer(alert.runModal())
        }
    }

    /// Its switch is offered beside the prompt.
    /// Not while VIEW ONLY: its wish kept for after (setViewOnly).
    var timelineAvailable: Bool {
        !promptImmersive && !viewOnly && !genMode
            // A voice-over's take: its card, and Stop, stay in sight.
            && !voiceOverRecording
    }

    /// The timeline is in the prompt's place.
    var timelineOpen: Bool { timelineWanted && timelineAvailable }

    /// What the composer shows in the prompt's place: the timeline open --
    /// and, as VIEW ONLY takes the composer away, the timeline it had, not
    /// the prompt swapped in while it goes (its text view took the
    /// keyboard on the way out).
    var composerShowsTimeline: Bool {
        timelineOpen || (viewOnly && timelineWanted && !promptImmersive)
    }

    /// The timeline in the prompt's place, or the prompt back: the
    /// generation card goes with the prompt. `flash`: the switch shown
    /// then flashes once (a switch made by itself) -- asked for FIRST,
    /// as the new switch's onAppear can run within this very change;
    /// any switch made clears a flash still asked for.
    func showTimeline(_ on: Bool, flash: Bool = false) {
        switchFlash = flash ? Date() : nil
        withAnimation(Self.motion) {
            timelineWanted = on
            if on && openPanel == .generate { openPanel = nil }
            if !on { timelineCutting = false }
        }
    }

    /// A result LANDED as `layer`, a new layer of `doc` (DESIGN §10a
    /// Timeline): with the composition holding something already -- a
    /// layer not empty beside it -- and on the stage, the timeline slides
    /// in for the prompt, to show where it went, and the switch back to
    /// the prompt flashes once it is in (Settings › General ›
    /// Generations). Only where the timeline is offered: a timeline (a
    /// sound's too) or a still with pages; not over the Prompt Editor,
    /// nor when it is open already.
    func landed(on doc: AssetDTO, layer: String) {
        guard landingOpensTimeline, !promptImmersive, !viewOnly,
              !timelineOpen,
              doc.isTimeline || doc.isPaged, doc.id == stageAssetId,
              doc.layerStack.contains(where: {
                  $0.id != layer && !$0.isEmpty })
        else { return }
        landingCounts.timeline += 1
        showTimeline(true, flash: landingFlashesSwitch)
    }

    /// A scripted run's landing (VALTZ_SNAPSHOT_TASKS `land:`): `asset`
    /// placed as a generation's result is -- a new layer of the active
    /// composition -- then what follows a landing not watched, the stage
    /// on that composition.
    func snapshotLand(_ asset: String) {
        guard let core, let projectId, let onto = activeComposition
        else { return }
        // At the playhead, as a task asked now lands -- or after the
        // timeline's content (Settings' At the End).
        var req: [String: Any] = ["asset": asset, "onto": onto.id,
                                  "offset": onto.isPaged ? stagePage
                                                         : videoFrame]
        if placesAtEnd(self.asset(id: asset)?.kind ?? "") {
            req["at_end"] = true
        }
        if self.asset(id: asset)?.kind == "image", picturesOnNewPage {
            req["new_page"] = true
        }
        let r = core.assetOp(project: projectId, "place-result", req)
        guard r.ok, let view = r["asset"] as? String else {
            note("error", r.message)
            return
        }
        reloadAssets()
        guard let doc = self.asset(id: view),
              doc.id == stageAssetId else { return }
        layersChanged()
        showLandedPage((doc, r["layer"] as? String ?? ""))
        landed(on: doc, layer: r["layer"] as? String ?? "")
    }

    var timelineModel: TimelineModel {
        // A 3-D composition on the stage: its objects.
        if sceneTimelineShown { return sceneTimelineModel }
        guard let a = timelineAsset else {
            var m = TimelineModel()
            m.empty = true
            m.nameWidth = timelineNameWidth
            m.readOnly = true
            return m
        }
        var m = timelineLayout(a)
        m.nameWidth = timelineNameWidth
        if searchTarget == .layers, !searchMatches.isEmpty {
            m.found = searchMatchSet
            m.foundCurrent = searchCurrentId
        }
        m.playhead = a.isStill ? stagePage : videoFrame
        m.page = stagePage
        m.mergeable = mergeProblem == nil
        // None selected (⌘D): no row lit.
        m.selected = layerNoneSelected ? TimelineModel.noLayer : activeLayer
        if selectedLayers.count > 1 { m.chosen = selectedLayers }
        m.cutting = timelineCutting && !agentHolds
        m.zoom = timelineZoom
        m.readOnly = agentHolds
        return m
    }

    /// The timeline's rows, its length, transitions and events -- laid
    /// out once for what they are made from: the timeline asks for its
    /// model at each of the player's frames, and a timeline of 16 000
    /// layers was laid out anew every time (2026-10-23).
    private func timelineLayout(_ a: AssetDTO) -> TimelineModel {
        let active = activeLayer
        let live = keyedStage
        let key = TimelineLayoutKey(
            asset: a, assets: assetsRevision,
            plan: clipOnStage ? stackPlayback?.plan : nil, active: active,
            adjust: live ? clipAdjustKeys : nil,
            crop: live ? clipCropKeys : nil,
            speed: live && clipOnStage ? layerSpeed : nil,
            sound: live && clipOnStage ? layerSound : nil,
            folded: foldedLayerFolders, rate: stageFrameRate,
            tracks: timelineTracks)
        if let memo = timelineLayoutMemo, memo.key == key {
            return memo.model
        }
        var m = TimelineModel()
        m.paged = a.isStill
        m.rate = a.isStill ? FrameRate(num: 1, den: 1) : stageFrameRate
        let fps = m.rate.fps
        // Each layer's modifiers, found once (each layer's tracks scanned
        // them all).
        var mods: [String: [ModifierDTO]] = [:]
        for d in a.modifiers ?? [] { mods[d.layer, default: []].append(d) }
        var spans: [String: StackSpan] = [:]
        if stackPlayback != nil, clipOnStage {
            for s in stackPlayback?.layers ?? [] { spans[s.id] = s }
        }
        var latest = 0
        for l in a.layerStack.reversed() {
            let src = source(of: l)
            // In a composition of sound everything is sound (a clip's).
            let kind = Self.timelineKind(l, src)
            var r = TimelineRow(id: l.id, title: l.title,
                                kind: a.kind == "audio" && kind != .blank
                                    ? .sound : kind,
                                visible: l.visible, start: 0, end: nil,
                                keys: [], cuttable: false)
            r.locked = l.locked
            r.separator = l.trackSeparator
            r.mask = l.mask
            r.bottom = isBottomLayer(l.id)
            r.composite = showsComposition(l)
            r.placed = isPlacedLayer(l.id)
            if a.isStill {
                let span = a.pageSpan(of: l)
                r.start = span?.lowerBound ?? 0
                r.end = span.map { $0.upperBound + 1 } ?? 0
            } else if let sp = spans[l.id] {
                r.start = Int((sp.start * fps).rounded())
                r.end = sp.end.map { Int(($0 * fps).rounded()) }
                if sp.audioOnly, let f = sp.file {
                    r.wave = f
                    r.from = sp.from
                    r.until = sp.until
                }
                // On the frame edge nearest each: where a cut or a block's
                // end lands on it.
                if !sp.beats.isEmpty {
                    var seen = Set<Int>()
                    r.beats = sp.beats.map { Int(($0 * fps).rounded()) }
                        .filter { seen.insert($0).inserted }
                }
                r.bookmarks = sp.bookmarks.map {
                    let f = Int(($0.at * fps).rounded())
                    return TimelineBookmark(
                        frame: f, end: max(f, Int(($0.end * fps).rounded())),
                        kind: .init(rawValue: $0.kind) ?? .speech,
                        text: $0.text)
                }
            } else {
                // Before the core's plan lands: as recorded.
                let t = l.time ?? LayerTimeDTO()
                r.start = t.offset
                if t.duration > 0 { r.end = t.offset + t.duration }
            }
            // A layer's first frame is a key of its own: where its
            // tracks start.
            let own = mods[l.id] ?? []
            let tracks = timelineTracks(a, layer: l.id, active: active) {
                kind in own.first { $0.kind == kind }
            }
            let dots = Array(Set(tracks.flatMap { $0.map(\.frame) }
                + (l.isEmpty ? [] : [0]))).sorted()
            r.keys = dots.map { r.start + $0 }
            r.movable = Set(tracks.flatMap { $0.map { r.start + $0.frame } })
            for (f, w) in Self.keyWays(tracks, dots: dots) {
                r.ways[r.start + f] = w
            }
            r.cuttable = !a.isStill && Self.cuttable(src)
            r.stretchable = a.kind != "audio"
                && [.picture, .markup, .still].contains(r.kind)
            // A timed source at one speed: its edges drag its marks, as
            // far as its content holds -- a frame of the timeline is
            // `speed / fps` of its seconds.
            if !a.isStill, let sp = spans[l.id], sp.timed,
               let lo = sp.contentIn, let hi = sp.contentOut,
               let speed = sp.speed, speed > 0,
               [.clip, .sound, .composition].contains(r.kind) {
                let step = speed / fps
                r.trimmable = true
                r.earliest = max(0, r.start
                    - Int(((sp.from - lo) / step + 1e-6).rounded(.down)))
                r.latest = r.start
                    + Int(((hi - sp.from) / step + 1e-6).rounded(.down))
            }
            r.folder = l.folder
            latest = max(latest, r.end ?? r.start)
            m.rows.append(r)
        }
        if a.isStill {
            m.frames = a.pageCount
        } else {
            m.frames = max(1, a.timeline ?? a.length ?? latest)
        }
        m.rows = timelineFolders(m.rows, frames: m.frames,
                                 folders: a.layerFolders ?? [])
        // A timeline's only (a still's pages have none).
        if !a.isStill {
            m.transitions = (a.transitions ?? []).map {
                TimelineTransition(from: $0.from, to: $0.to, kind: $0.kind)
            }
        }
        if timelineTracks {
            m.lanes = Self.timelineLanes(m.rows, frames: m.frames,
                                         transitions: m.transitions)
        }
        // Where |< and >| stop -- a layer's beats and bookmarks among
        // them.
        var ev: Set<Int> = [0, m.frames]
        for r in m.rows {
            ev.insert(r.start)
            if let e = r.end { ev.insert(m.paged ? e - 1 : e) }
            ev.formUnion(r.keys)
            ev.formUnion(r.moments.filter { $0 >= 0 && $0 <= m.frames })
        }
        m.events = ev.sorted()
        timelineLayoutMemo = (key, m)
        return m
    }

    /// The layers' rows with their folders' headers: each over its layers
    /// (out of sight while it is folded), its span theirs together.
    private func timelineFolders(_ rows: [TimelineRow], frames: Int,
                                 folders: [LayerFolderDTO])
        -> [TimelineRow] {
        var out: [TimelineRow] = []
        var open: String?
        // Each folder's rows, gathered once.
        var byFolder: [String: [TimelineRow]] = [:]
        for r in rows {
            if let f = r.folder { byFolder[f, default: []].append(r) }
        }
        for r in rows {
            if let f = r.folder, f != open {
                open = f
                let members = byFolder[f] ?? []
                var head = TimelineRow(
                    id: TimelineRow.folderID(f),
                    title: folders.first { $0.id == f }?.name ?? f,
                    kind: .folder, visible: members.contains(where: \.visible),
                    start: members.map(\.start).min() ?? 0, end: nil,
                    keys: [], cuttable: false)
                head.folder = f
                head.folded = isFolderFolded(f)
                head.members = members.reversed().map(\.id)
                // Their spans merged: where any of them plays.
                let spans = members.filter { $0.kind != .blank }.map {
                    $0.start..<max($0.start + 1, $0.end ?? frames)
                }.sorted { $0.lowerBound < $1.lowerBound }
                var merged: [Range<Int>] = []
                for s in spans {
                    if let last = merged.last, s.lowerBound <= last.upperBound {
                        merged[merged.count - 1] =
                            last.lowerBound..<max(last.upperBound, s.upperBound)
                    } else {
                        merged.append(s)
                    }
                }
                head.union = merged
                head.end = merged.map(\.upperBound).max()
                out.append(head)
            } else if r.folder == nil {
                open = nil
            }
            if let f = r.folder, isFolderFolded(f) { continue }
            out.append(r)
        }
        return out
    }

    /// The TRACK VIEW's tracks (DESIGN §10a Timeline): the rows laid
    /// together as a traditional editor's tracks -- each a run of rows,
    /// top first. Walking up from the bottom, a layer goes in the track
    /// under it unless it is a TRACK SEPARATOR, lies in another folder
    /// than that track's, or overlaps one of the track's layers with no
    /// transition between the two; a folder's header and a blank layer
    /// are a track of their own, so no track runs across a folder's edge.
    static func timelineLanes(_ rows: [TimelineRow], frames: Int,
                              transitions: [TimelineTransition])
        -> [Range<Int>] {
        var joined: Set<[String]> = []
        for t in transitions {
            joined.insert([t.from, t.to])
            joined.insert([t.to, t.from])
        }
        var lanes: [Range<Int>] = []   // bottom first while laid
        // The last track's layers and where they play, together: a span
        // clear of them all joins at once -- clips laid one after another
        // are not each compared with all the others (16 000 layers).
        var members: [(id: String, span: Range<Int>)] = []
        var covers = 0..<0
        var open = false
        var folder: String?
        for i in rows.indices.reversed() {
            let r = rows[i]
            let alone = r.isFolder || r.kind == .blank
            let s = r.start..<max(r.start + 1, r.end ?? frames)
            if open, !alone, !r.separator, r.folder == folder,
               s.lowerBound >= covers.upperBound
                || s.upperBound <= covers.lowerBound
                || members.allSatisfy({ !$0.span.overlaps(s)
                    || joined.contains([$0.id, r.id]) }) {
                lanes[lanes.count - 1] = i..<lanes[lanes.count - 1].upperBound
                members.append((r.id, s))
                covers = min(covers.lowerBound, s.lowerBound)
                    ..< max(covers.upperBound, s.upperBound)
                continue
            }
            lanes.append(i..<i + 1)
            members = alone ? [] : [(r.id, s)]
            covers = s
            open = !alone
            folder = r.folder
        }
        return lanes.reversed()
    }

    /// What a row is, by what its layer shows -- a part cut from a clip
    /// or a sound is that clip or sound.
    static func timelineKind(_ l: LayerDTO,
                             _ src: AssetDTO?) -> TimelineRow.Kind {
        if l.isMarkup { return .markup }
        guard let src else { return l.isEmpty ? .blank : .picture }
        if src.kind == "audio" { return .sound }
        if src.isTimeline {
            return src.layerStack.count == 1 && src.kind == "video"
                && (src.modifiers ?? []).isEmpty ? .clip : .composition
        }
        if src.isComposition { return .still }
        return src.kind == "video" ? .clip : .picture
    }

    /// A clip or a sound as imported or made, or a part the scissors cut
    /// (a timeline of one plain layer showing one): the core has the last
    /// word (Controller::split_layer).
    static func cuttable(_ src: AssetDTO?) -> Bool {
        guard let src, src.kind == "video" || src.kind == "audio" else {
            return false
        }
        if !src.isComposition { return true }
        return src.isTimeline && src.layerStack.count == 1
            && (src.modifiers ?? []).isEmpty
    }

    /// A key as the timeline sees it: where it is, how it goes on.
    typealias TrackKey = (frame: Int, interp: KeyInterp)

    /// A layer's tracks -- its look, speed and sound -- each its keys
    /// from its own start: the panels' tracks for the selected layer (what
    /// they hold now), the record's for the others. A track that changes
    /// nothing has none to show.
    func timelineTracks(_ a: AssetDTO, layer: String) -> [[TrackKey]] {
        timelineTracks(a, layer: layer, active: activeLayer) { kind in
            a.modifiers?.first { $0.kind == kind && $0.layer == layer }
        }
    }

    /// The same, the active layer and the layer's modifier of each kind
    /// found by the caller (timelineLayout: for every layer at once).
    private func timelineTracks(_ a: AssetDTO, layer: String,
                                active: String,
                                modifier: (String) -> ModifierDTO?)
        -> [[TrackKey]] {
        func keys<T>(_ k: Keyframes<T>) -> [TrackKey]? {
            k.isIdentity ? nil : k.keys.map { ($0.frame, $0.interp) }
        }
        var t: [[TrackKey]?]
        if layer == active && keyedStage {
            t = [keys(clipAdjustKeys), keys(clipCropKeys.place),
                 keys(clipCropKeys.turn), keys(clipCropKeys.edge)]
            if clipOnStage { t += [keys(layerSpeed), keys(layerSound)] }
        } else {
            let crop = AssetDTO.cropKeys(modifier("crop"))
            t = [keys(AssetDTO.adjustKeys(modifier("adjust"))),
                 keys(crop.place), keys(crop.turn), keys(crop.edge),
                 keys(AssetDTO.speedKeys(modifier("speed"))),
                 keys(AssetDTO.soundKeys(modifier("audio")))]
        }
        return t.compactMap { $0 }
    }

    /// How the values go on from each of `dots` (ascending) to the next:
    /// MOVING where any track there runs on linear or along a spline; else
    /// HELD where a held track has its next key at the next dot (its value
    /// changes at once there); else nothing -- a held track passing
    /// another's key changes nothing there, nor a track before its first
    /// key or after its last.
    static func keyWays(_ tracks: [[TrackKey]],
                        dots: [Int]) -> [Int: TimelineRow.Way] {
        var out: [Int: TimelineRow.Way] = [:]
        for (from, to) in zip(dots, dots.dropFirst()) {
            var moves = false, jumps = false
            for keys in tracks {
                guard let first = keys.first?.frame,
                      let last = keys.last?.frame, first <= from, to <= last,
                      let span = keys.last(where: { $0.frame <= from })
                else { continue }
                if span.interp == .hold {
                    jumps = jumps || keys.contains { $0.frame == to }
                } else {
                    moves = true
                }
            }
            if moves {
                out[from] = .moves
            } else if jumps {
                out[from] = .jumps
            }
        }
        return out
    }

    /// The player at frame `n` of the timeline -- a still's page.
    func timelineSeek(_ n: Int) {
        // A temporary preview -- an asset viewed, a task's preview over
        // the stage -- left as the timeline is moved: the composition it
        // is back on the stage, there.
        if temporaryPreviewOnStage { endTemporaryPreview() }
        if timelineAsset?.isStill == true {
            goToPage(n)
        } else {
            seekVideo(to: n)
        }
    }

    /// A frame on or back (a still's page; a sound's 10 ms, as the Trim
    /// panel steps it).
    func timelineStep(_ n: Int) {
        if timelineOpen && pagedOnStage && !clipOnStage {
            goToPage(stagePage + n)
        } else {
            stepVideo(n)
        }
    }

    /// |< and >|: the timeline's previous or next EVENT -- a key, where a
    /// layer begins or ends, its start or end.
    func timelineEvent(next: Bool) {
        let m = timelineModel
        let last = max(0, m.frames - 1)
        let at = Set(m.events.map { min(max(0, $0), last) }).sorted()
        let p = m.playhead
        if let to = next ? at.first(where: { $0 > p })
                         : at.last(where: { $0 < p }) {
            timelineSeek(to)
        }
    }

    /// The scissors: the layer's clip cut at timeline frame `frame` in
    /// two parts (core Controller::split_layer), the second on a new
    /// layer above it -- selected.
    func cutTimelineLayer(_ id: String, at frame: Int) {
        guard let core, let projectId, let a = timelineAsset,
              a.isTimeline else { return }
        flushPanels()
        let r = core.layerOp(project: projectId, asset: a.id, "split",
                             layer: id, extra: ["frame": frame])
        guard r.ok else {
            NSSound.beep()
            flash(r.message, level: .error)
            return
        }
        timelineLayersChanged(select: r["layer"] as? String)
    }

    /// A still's block stretched by its end: it runs `length` frames (a
    /// still's pages), the timeline's length grown to hold it.
    func stretchTimelineLayer(_ id: String, length: Int) {
        guard let core, let projectId, let a = timelineAsset else { return }
        flushPanels()
        let r = core.layerOp(project: projectId, asset: a.id, "stretch",
                             layer: id, extra: ["length": max(1, length)])
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        timelineLayersChanged(select: id)
    }

    /// A timed block's edge dragged (core trim_layer_edge): the left edge
    /// to `to`, its mark-in and start with it; the right edge's end at
    /// `to`, its mark-out. Then the Trim panel reads its marks again.
    func trimTimelineLayerEdge(_ id: String, left: Bool, to: Int) {
        guard let core, let projectId, let a = timelineAsset else { return }
        flushPanels()
        let r = core.layerOp(project: projectId, asset: a.id, "edge",
                             layer: id, extra: ["left": left, "to": to])
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        timelineLayersChanged(select: id)
    }

    /// A layer's key dragged along its block: every track keyed at `from`
    /// keyed at `to` instead -- frames from the layer's start (a still's
    /// pages). One command ("Undo Move Key").
    func moveTimelineKey(_ id: String, from: Int, to: Int) {
        guard let core, let projectId, let a = timelineAsset else { return }
        flushPanels()
        let r = core.layerOp(project: projectId, asset: a.id, "move-key",
                             layer: id, extra: ["from": from, "to": to])
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        timelineLayersChanged(select: id)
    }

    /// What happens where two layers overlap (DESIGN §6a): `kind`
    /// "dissolve", "dip-black" or "dip-white" -- "" takes it away --
    /// `from` the one that ends first. One command ("Undo Transition").
    func setTimelineTransition(from: String, to: String, kind: String) {
        guard let core, let projectId, let a = timelineAsset else { return }
        flushPanels()
        let r = core.layerOp(project: projectId, asset: a.id, "transition",
                             layer: from, extra: ["to": to, "kind": kind])
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        timelineLayersChanged(select: nil)
    }

    /// A clip dragged along the timeline: it starts at `offset` (a
    /// still's page), the timeline's length grown to hold it.
    func slideTimelineLayer(_ id: String, to offset: Int) {
        guard let core, let projectId, let a = timelineAsset else { return }
        flushPanels()
        let r = core.layerOp(project: projectId, asset: a.id, "slide",
                             layer: id, extra: ["offset": max(0, offset)])
        guard r.ok else {
            flash(r.message, level: .error)
            return
        }
        timelineLayersChanged(select: id)
    }

    /// An asset dropped on the timeline: a NEW layer showing it, right
    /// above the row it was dropped on (none: on top), from where it was
    /// dropped -- selected.
    @discardableResult
    func dropOnTimeline(asset id: String, above layer: String?,
                        at frame: Int) -> Bool {
        guard let core, let projectId, let t = timelineAsset,
              let a = asset(id: id) else {
            return false
        }
        guard ["image", "video", "audio"].contains(a.kind) else {
            flash(String(localized: "Text does not go on the timeline: put it in the prompt."), level: .warning)
            return false
        }
        var extra: [String: Any] = ["asset": id, "onto": t.id,
                                    "offset": max(0, frame),
                                    "new_layer": true]
        if let layer { extra["at"] = layer }
        let r = core.assetOp(project: projectId, "instantiate", extra)
        guard r.ok else {
            flash(r.message, level: .error)
            return false
        }
        timelineLayersChanged(select: r["layer"] as? String)
        return true
    }

    /// Files dropped on the timeline: imported, then the first picture,
    /// clip or sound put there as an asset is.
    func dropFilesOnTimeline(_ urls: [URL], above layer: String?,
                             at frame: Int) -> Bool {
        guard let url = urls.first(where: {
            ["image", "video", "audio"].contains(PromptTextView.kind(of: $0))
        }) else { return false }
        if let a = asset(forFile: url) {
            return dropOnTimeline(asset: a.id, above: layer, at: frame)
        }
        importFiles([url])
        Task { @MainActor [weak self] in
            for _ in 0..<600 {
                guard let self else { return }
                if let a = self.asset(forFile: url) {
                    self.dropOnTimeline(asset: a.id, above: layer, at: frame)
                    return
                }
                try? await Task.sleep(for: .milliseconds(100))
            }
        }
        return true
    }

    /// The timeline's layers changed in the core: the panels take the
    /// selected layer as it now is -- nothing of theirs written back over
    /// it -- and the layer named is selected.
    private func timelineLayersChanged(select id: String?) {
        reloadAssets()
        if let a = stageStack {
            if clipOnStage { loadTrim(a) }
            if keyedStage { loadClipTracks(a, layer: activeLayer) }
        }
        if let id, !isSelectedLayer(id) { selectLayer(id) }
        if clipOnStage { refreshStackPlan() } else { recomposite() }
    }

    /// Zoomed in or out (a factor), never further out than the whole of
    /// it in half the view.
    static let timelineZoomOut = 0.5
    func zoomTimeline(to z: Double) {
        timelineZoom = min(16_384, max(Self.timelineZoomOut, z))
    }

    /// The rows in view set (the top edge dragged): whole rows, held to
    /// the range, at once -- the drag is the motion.
    func setTimelineRows(_ n: Int) {
        let r = min(Self.timelineRowRange.upperBound,
                    max(Self.timelineRowRange.lowerBound, n))
        if r != timelineRows { timelineRows = r }
    }

    /// One row more or fewer in view.
    func timelineRows(by d: Int) {
        let n = min(Self.timelineRowRange.upperBound,
                    max(Self.timelineRowRange.lowerBound, timelineRows + d))
        guard n != timelineRows else { return }
        withAnimation(Self.motion) { timelineRows = n }
    }
}

// MARK: - The card

/// The TIMELINE (DESIGN §10a Timeline), in the prompt's place: a wide
/// card with the prompt card's shadow. On its left the layers, top
/// first, frozen there; along its top the time in the composition's own
/// frames, frozen there; between them the clips where they play -- a key
/// a dot, a sound its waveform's shadow -- and the player's line through
/// all of them. Its top-left corner holds the scissors and the zoom; its
/// right edge one row more or fewer; its foot the transport, |< and >|
/// going from event to event.
struct TimelineCard: View {
    @Bindable var model: AppModel
    @State private var peaks: [String: AudioWaveform.TimedPeaks] = [:]

    static let transportHeight: CGFloat = 48
    static let radius: CGFloat = 20

    /// Its height with `rows` rows in view.
    static func height(rows: Int) -> CGFloat {
        TimelineNSView.rulerHeight
            + CGFloat(rows) * TimelineNSView.rowHeight + 0.5
            + transportHeight
    }

    var body: some View {
        let m = model.timelineModel
        let shape = RoundedRectangle(cornerRadius: Self.radius,
                                     style: .continuous)
        VStack(spacing: 0) {
            TimelineCanvas(model: m, peaks: peaks, actions: actions(m))
                .accessibilityLabel(Text("Timeline"))
                .frame(height: TimelineNSView.rulerHeight
                       + CGFloat(model.timelineRows)
                           * TimelineNSView.rowHeight)
                .overlay(alignment: .topLeading) {
                    corner(m)
                        .frame(width: m.nameWidth,
                               height: TimelineNSView.rulerHeight)
                }
                // Nothing on the stage has layers: said, where its rows
                // would be.
                .overlay {
                    if m.empty {
                        Text("Nothing on the stage has layers: a composition, a still or a sound made active shows its layers here.")
                            .font(.callout)
                            .foregroundStyle(.secondary)
                            .multilineTextAlignment(.center)
                            .padding(.horizontal, 30)
                            .allowsHitTesting(false)
                    }
                }
            Rectangle()
                .fill(Color(nsColor: .separatorColor))
                .frame(height: 0.5)
            transport(m)
                .frame(height: Self.transportHeight)
        }
        .clipShape(shape)
        .background(shape.fill(Color(nsColor: .textBackgroundColor)))
        .overlay(shape.strokeBorder(Color.primary.opacity(0.08),
                                    lineWidth: 0.5))
        // Its TOP EDGE dragged: the rows in view, a whole row at a time
        // (up: more).
        .overlay(alignment: .top) {
            TimelineHeightHandle(
                rows: model.timelineRows,
                set: { model.setTimelineRows($0) })
                .frame(height: 8)
                .offset(y: -4)
        }
        .shadow(color: .black.opacity(0.13), radius: 18, y: 8)
        .task(id: m.rows.compactMap(\.wave?.path)) {
            for r in m.rows {
                guard let url = r.wave, peaks[url.path] == nil else {
                    continue
                }
                if let p = await AudioWaveform.timedPeaks(url) {
                    peaks[url.path] = p
                }
            }
        }
    }

    private func actions(_ m: TimelineModel) -> TimelineActions {
        if m.scene { return model.sceneTimelineActions }
        return TimelineActions(
            seek: { model.timelineSeek($0) },
            select: { id in
                // The target tool on: the stage stays on its layer.
                if !model.isSelectedLayer(id),
                   !model.refusedForColorTarget() {
                    model.selectLayer(id)
                }
            },
            slide: { model.slideTimelineLayer($0, to: $1) },
            stretch: { model.stretchTimelineLayer($0, length: $1) },
            trimEdge: { model.trimTimelineLayerEdge($0, left: $1, to: $2) },
            moveKey: { model.moveTimelineKey($0, from: $1, to: $2) },
            cut: { model.cutTimelineLayer($0, at: $1) },
            zoom: { model.zoomTimeline(to: $0) },
            stopCutting: { model.timelineCutting = false },
            toggleVisible: { id in
                if let r = m.rows.first(where: { $0.id == id }) {
                    model.setLayerVisible(id, !r.visible)
                }
            },
            toggleLocked: { id in
                if let r = m.rows.first(where: { $0.id == id }) {
                    model.setLayerLocked(id, !r.locked)
                }
            },
            setVisible: { model.setLayersVisible($0, $1) },
            setLocked: { model.setLayersLocked($0, $1) },
            setSeparator: { model.setLayerSeparator($0, $1) },
            moveLayer: { model.moveLayer($0, by: $1) },
            addLayer: { model.addLayer(above: $0) },
            duplicateLayer: { model.duplicateLayer($0) },
            removeLayer: { model.removeLayer($0) },
            canRemove: { model.canRemoveLayer($0) },
            toggleFolded: { model.toggleFolderFolded($0) },
            toggleFolderVisible: { f in
                let shown = m.rows.first { $0.isFolder && $0.folder == f }?
                    .visible ?? true
                model.setFolderVisible(f, !shown)
            },
            place: { model.placeLayers($0, above: $1, folder: $2) },
            group: { id in
                if !(model.selectedLayers.count > 1
                     && model.selectedLayers.contains(id)) {
                    model.selectLayer(id)
                }
                model.groupSelectedLayers()
            },
            ungroup: { model.ungroupLayers($0) },
            extendSelection: { model.toggleLayerSelection($0) },
            setTransition: {
                model.setTimelineTransition(from: $0, to: $1, kind: $2)
            },
            renameLayer: { model.renameLayer($0, $1) },
            renameFolder: { model.renameLayerFolder($0, $1) },
            dropAsset: { model.dropOnTimeline(asset: $0, above: $1, at: $2) },
            dropFiles: {
                model.dropFilesOnTimeline($0, above: $1, at: $2)
            },
            setMask: { model.setLayerMask($0, $1) },
            decompose: { model.decomposeLayer($0) },
            merge: { model.mergeSelectedLayers() },
            setPages: { model.setLayerPages($0, $1) },
            setSource: { model.setLayerSource($0, asset: $1) },
            setSourceFile: { model.setLayerSource($0, from: $1) },
            setNameWidth: { model.setTimelineNameWidth($0) })
    }

    /// The scissors, then zoom out, in and to the whole timeline -- a
    /// still's pages added and removed where the scissors are (pages are
    /// not cut).
    private func corner(_ m: TimelineModel) -> some View {
        HStack(spacing: 0) {
            if m.paged {
                TimelineTool(symbol: "", on: false,
                             drawn: AnyView(PageGlyph(adds: true)),
                             help: model.stagePages > 1
                                 ? "Add a page after this one: layers running across it continue there"
                                 : "Add a page: the picture becomes a page, and layers on it continue on the next") {
                    model.addPage()
                }
                .disabled(m.readOnly || model.isGenerating)
                TimelineTool(symbol: "", on: false,
                             drawn: AnyView(PageGlyph(adds: false)),
                             help: "Remove this page, and the layers only it has") {
                    model.removePage()
                }
                .disabled(m.readOnly || model.isGenerating
                          || model.stagePages < 2)
            } else {
            TimelineTool(symbol: "scissors", on: model.timelineCutting,
                         help: m.paged
                             ? "Pages cannot be cut: the scissors cut clips and sounds"
                             : model.timelineCutting
                             ? "Put the scissors away (Escape or S)"
                             : "Scissors (S): click a clip or a sound to cut it there in two") {
                model.timelineCutting.toggle()
            }
            .shortcutHint("S")
            .tourTarget("timeline.scissors")
            .disabled(m.paged || m.readOnly)
            }
            Spacer(minLength: 4)
            // How the timeline is SHOWN, changing nothing in the project:
            // the track view, then the zoom. The TRACK VIEW: the layers
            // laid in tracks, as a traditional editor shows them -- or a
            // row each again.
            TimelineTool(symbol: "rectangle.compress.vertical",
                         on: model.timelineTracks,
                         help: model.timelineTracks
                             ? "Layer view: a row for each layer"
                             : "Track view: layers that follow one another, or meet in transitions, in one track") {
                withAnimation(AppModel.motion) {
                    model.timelineTracks.toggle()
                }
            }
            .tourTarget("timeline.tracks")
            TimelineTool(symbol: "minus.magnifyingglass", on: false,
                         help: "Zoom out") {
                model.zoomTimeline(to: model.timelineZoom / 1.6)
            }
            .disabled(model.timelineZoom <= AppModel.timelineZoomOut)
            TimelineTool(symbol: "plus.magnifyingglass", on: false,
                         help: "Zoom in") {
                model.zoomTimeline(to: model.timelineZoom * 1.6)
            }
            .tourTarget("timeline.zoomin")
            TimelineTool(symbol: "arrow.left.and.right", on: false,
                         help: "The whole timeline") {
                model.zoomTimeline(to: 1)
            }
            .disabled(model.timelineZoom == 1)
        }
        .padding(.horizontal, 6)
    }

    /// The transport -- |< and >| from event to event -- the layer
    /// tools on its left, and on its right where the player is over the
    /// timeline's length, "00:00:01:12 / 00:00:05:00", in the
    /// composition's own frames (a still's "Page 2 of 4"). Both on the
    /// right: beside the six tools a narrow window had no room for it.
    @ViewBuilder
    private func transport(_ m: TimelineModel) -> some View {
        if m.scene { sceneTransport(m) } else { layerTransport(m) }
    }

    /// A 3-D composition's: the scene played, stepped and taken from key
    /// to key, as the viewport's own transport.
    private func sceneTransport(_ m: TimelineModel) -> some View {
        let s = model.scene3D
        let r = s.speed
        return ZStack {
            HStack {
                Spacer(minLength: 8)
                position(m)
                    .font(.callout.monospacedDigit())
                    .lineLimit(1)
                    .fixedSize()
            }
            .padding(.trailing, 18)
            HStack(spacing: 4) {
                TransportButton(symbol: "backward.end.fill",
                                help: "Previous key, or the start",
                                on: false) {
                    model.sceneTimelineEvent(next: false)
                }
                TransportButton(symbol: "backward.fill", help: "Fast rewind",
                                on: r < -1) { s.wind(forward: false) }
                TransportButton(symbol: "backward.frame.fill",
                                help: "Back one frame", on: false) {
                    s.step(-1)
                }
                TransportButton(symbol: "pause.fill", help: "Pause",
                                on: r == 0) { s.play(at: 0) }
                TransportButton(symbol: "forward.frame.fill",
                                help: "On one frame", on: false) {
                    s.step(1)
                }
                TransportButton(symbol: "play.fill", help: "Play",
                                on: r == 1) { s.play(at: 1) }
                TransportButton(symbol: "forward.fill", help: "Fast forward",
                                on: r > 1) { s.wind(forward: true) }
                TransportButton(symbol: "forward.end.fill",
                                help: "Next key, or the end", on: false) {
                    model.sceneTimelineEvent(next: true)
                }
            }
        }
        .controlSize(.small)
    }

    private func layerTransport(_ m: TimelineModel) -> some View {
        let r = model.videoRate
        let timed = !m.paged
        return ZStack {
            HStack(spacing: 2) {
                layerTools(m)
                Spacer(minLength: 8)
                position(m)
                    .font(.callout.monospacedDigit())
                    .lineLimit(1)
                    .fixedSize()
            }
            .padding(.leading, 10)
            .padding(.trailing, 18)
            HStack(spacing: 4) {
                TransportButton(symbol: "backward.end.fill",
                                help: "Previous event: a key, where a layer begins or ends, the start (⌘←)",
                                on: false) {
                    model.timelineEvent(next: false)
                }
                .shortcutHint("⌘←")
                TransportButton(symbol: "backward.fill", help: "Fast rewind",
                                on: r < -1, action: model.fastRewind)
                    .disabled(!timed)
                TransportButton(symbol: "play.fill", mirrored: true,
                                help: "Play backward", on: r == -1) {
                    model.playVideo(rate: -1)
                }
                .disabled(!timed)
                TransportButton(symbol: "backward.frame.fill",
                                help: m.paged ? "The page before (←)"
                                    : "Back one frame (←)",
                                on: false) {
                    model.timelineStep(-1)
                }
                .shortcutHint("←")
                TransportButton(symbol: "pause.fill", help: "Pause",
                                on: timed && r == 0) {
                    model.playVideo(rate: 0)
                }
                .disabled(!timed)
                TransportButton(symbol: "forward.frame.fill",
                                help: m.paged ? "The page after (→)"
                                    : "On one frame (→)",
                                on: false) {
                    model.timelineStep(1)
                }
                .shortcutHint("→")
                TransportButton(symbol: "play.fill", help: "Play",
                                on: r == 1) {
                    model.playVideo(rate: 1)
                }
                .shortcutHint(String(localized: "Space"))
                .tourTarget("timeline.play")
                .disabled(!timed)
                TransportButton(symbol: "forward.fill", help: "Fast forward",
                                on: r > 1, action: model.fastForward)
                    .disabled(!timed)
                TransportButton(symbol: "forward.end.fill",
                                help: "Next event: a key, where a layer begins or ends, the end (⌘→)",
                                on: false) {
                    model.timelineEvent(next: true)
                }
                .shortcutHint("⌘→")
            }
        }
        .controlSize(.small)
    }

    /// What the Layers section had beside add and remove: two layers
    /// merged, the selected put in a folder, the selected a mask of the
    /// one below, the layers captured as an asset.
    @ViewBuilder
    private func layerTools(_ m: TimelineModel) -> some View {
        let none = model.layerNoneSelected
        let stack = model.stageStack?.layerStack ?? []
        let isMask = stack.first { $0.id == model.activeLayer }?.mask == true
        TimelineTool(symbol: "", on: false, drawn: AnyView(MergeGlyph()),
                     help: model.mergeProblem.map { LocalizedStringKey($0) }
                        ?? "Merge the two selected layers into one (⌘-click to select a second)") {
            model.mergeSelectedLayers()
        }
        .disabled(model.mergeProblem != nil || m.readOnly
                  || model.isGenerating)
        // Not a picture of the frame (the stage's Grab Frame has the
        // camera): the layers CAPTURED into a new asset, as they are --
        // pinned, layers again once dragged back onto the stage.
        Menu {
            Button("Capture and Flatten All Layers into a New Asset") {
                model.captureStage(selectedOnly: false)
            }
            Button("Capture and Flatten Selected Layers into a New Asset") {
                model.captureStage(selectedOnly: true)
            }
            .disabled(model.selectedLayers.isEmpty)
        } label: {
            // A menu's label is drawn as an image alone: the glyph made
            // one, a template the menu tints.
            Image(nsImage: CaptureGlyph.image)
                .frame(width: 24, height: 22)
        }
        .menuStyle(.borderlessButton)
        .menuIndicator(.hidden)
        .fixedSize()
        .disabled(m.readOnly || model.isGenerating)
        .help("Capture the layers and flatten them into a new asset: what they show and their looks, as they are now. Dragged back onto the stage, they are layers to edit again.")
        TimelineTool(symbol: "", on: isMask, drawn: AnyView(MaskGlyph()),
                     help: isMask
                        ? "Release the mask: a layer again"
                        : "Use as the mask of the layer below: it shows where this layer is bright") {
            model.setLayerMask(model.activeLayer, !isMask)
        }
        .disabled(none || model.isBottomLayer(model.activeLayer)
                  || m.readOnly || model.isGenerating)
        TimelineTool(symbol: "folder", on: false,
                     help: "Put the selected layers in a folder (⌘-click to select several)") {
            model.groupSelectedLayers()
        }
        .disabled(none || m.readOnly || model.isGenerating)
        // Last, as Photoshop has them: a blank layer on top, the selected
        // one gone.
        TimelineTool(symbol: "plus.square", on: false,
                     help: "Add a blank layer on top") {
            model.addLayer()
        }
        .disabled(m.readOnly)
        TimelineTool(symbol: "trash", on: false,
                     help: "Remove the selected layer") {
            model.removeLayer(model.activeLayer)
        }
        .disabled(!model.canRemoveLayer(model.activeLayer)
                  || m.readOnly || model.layerNoneSelected)
    }

    /// "00:00:01:12 / 00:00:05:00", the length in grey -- a still's
    /// "Page 2 of 4".
    @ViewBuilder
    private func position(_ m: TimelineModel) -> some View {
        if m.paged {
            Text("Page \(String(m.playhead + 1)) of \(String(m.frames))")
        } else {
            HStack(spacing: 0) {
                Text(verbatim: m.rate.timecode(m.playhead))
                Text(verbatim: " / " + m.rate.timecode(m.frames))
                    .foregroundStyle(.secondary)
            }
        }
    }
}

/// The switch beside the prompt to the timeline (its wedge pointing
/// right), and beside the timeline back to the prompt and its
/// generation settings (pointing left): a grey tab of its own.
struct TimelineSwitch: View {
    let model: AppModel
    let toTimeline: Bool
    let action: () -> Void
    @State private var hovering = false
    /// Flashed: in the accent, for a moment.
    @State private var lit = false

    var body: some View {
        Button(action: action) {
            VStack(spacing: 5) {
                Image(systemName: toTimeline ? "film.stack" : "text.cursor")
                    .font(.system(size: 11))
                Image(systemName: toTimeline ? "chevron.right"
                                             : "chevron.left")
                    .font(.system(size: 12, weight: .bold))
            }
            .foregroundStyle(lit ? AnyShapeStyle(Color.white)
                                 : AnyShapeStyle(.secondary))
            .frame(width: 24, height: 58)
            .background(Capsule().fill(lit ? Color.accentColor
                                           : Color.primary.opacity(
                                               hovering ? 0.12 : 0.07)))
            .scaleEffect(lit ? 1.12 : 1)
            .contentShape(Capsule())
        }
        .buttonStyle(.plain)
        // View › Timeline's key; back, ⇧⌘P -- the prompt's, the keyboard
        // in it.
        .shortcutHint(toTimeline ? "⇧⌘T" : "⇧⌘P")
        .onHover { hovering = $0 }
        // The timeline came by itself (AppModel.landed): the way back to
        // the prompt flashes once, when it is in.
        .onAppear { flashIfAsked() }
        .onChange(of: model.switchFlash) { _, _ in flashIfAsked() }
        .help(toTimeline ? "Show the timeline in place of the prompt (⇧⌘T)"
                         : "Back to the prompt and its generation settings (⇧⌘P)")
        .accessibilityLabel(Text(toTimeline ? "Timeline" : "Prompt"))
    }

    /// Asked within the last few seconds (the timeline's stack can take a
    /// moment to load): taken, and -- once the slide that brings the
    /// switch in is over -- the switch lit quickly and let go.
    private func flashIfAsked() {
        guard !toTimeline, let asked = model.switchFlash else { return }
        model.switchFlash = nil
        guard Date().timeIntervalSince(asked) < 5 else { return }
        let scale = AppModel.animationScale
        Task { @MainActor in
            try? await Task.sleep(for: .seconds(0.45 * scale))
            model.landingCounts.flash += 1
            withAnimation(.easeOut(duration: 0.12 * scale)) { lit = true }
            try? await Task.sleep(for: .seconds(0.22 * scale))
            withAnimation(.easeIn(duration: 0.45 * scale)) { lit = false }
        }
    }
}

/// A small tool in the timeline's corner and side: its symbol, pressed in
/// while it is on.
private struct TimelineTool: View {
    let symbol: String
    let on: Bool
    /// Drawn in the symbol's place: a glyph SF Symbols has not.
    var drawn: AnyView? = nil
    let help: LocalizedStringKey
    let action: () -> Void
    @State private var hovering = false
    @Environment(\.isEnabled) private var enabled

    var body: some View {
        Button(action: action) {
            Group {
                if let drawn { drawn } else { Image(systemName: symbol) }
            }
                .font(.system(size: 12))
                .frame(width: 24, height: 22)
                .background(Capsule().fill(
                    on ? Color.accentColor.opacity(0.25)
                       : Color.primary.opacity(hovering && enabled
                                               ? 0.08 : 0)))
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .foregroundStyle(on ? Color.accentColor
                         : enabled ? Color.primary : Color.secondary)
        .opacity(enabled ? 1 : 0.5)
        .help(help)
        .accessibilityLabel(Text(help))
        .onHover { hovering = $0 }
    }
}

/// A page added or removed: a portrait page, its bottom right corner
/// lifted, a + or a − on it.
private struct PageGlyph: View {
    let adds: Bool

    var body: some View {
        Canvas { c, _ in
            let l: CGFloat = 2.5, t: CGFloat = 1, r: CGFloat = 12.5
            let b: CGFloat = 15, curl: CGFloat = 4
            var page = Path()
            page.move(to: CGPoint(x: l, y: t))
            page.addLine(to: CGPoint(x: r, y: t))
            page.addLine(to: CGPoint(x: r, y: b - curl))
            page.addLine(to: CGPoint(x: r - curl, y: b))
            page.addLine(to: CGPoint(x: l, y: b))
            page.closeSubpath()
            let line = StrokeStyle(lineWidth: 1.2, lineCap: .round,
                                   lineJoin: .round)
            c.stroke(page, with: .foreground, style: line)
            // The corner turned up: its back, folded over the page.
            var flap = Path()
            flap.move(to: CGPoint(x: r, y: b - curl))
            flap.addLine(to: CGPoint(x: r - curl + 0.5, y: b - curl + 0.5))
            flap.addLine(to: CGPoint(x: r - curl, y: b))
            flap.closeSubpath()
            c.fill(flap, with: .foreground)
            c.stroke(flap, with: .foreground, style: line)
            var mark = Path()
            let mid = CGPoint(x: (l + r) / 2, y: 6.75)
            mark.move(to: CGPoint(x: mid.x - 2.75, y: mid.y))
            mark.addLine(to: CGPoint(x: mid.x + 2.75, y: mid.y))
            if adds {
                mark.move(to: CGPoint(x: mid.x, y: mid.y - 2.75))
                mark.addLine(to: CGPoint(x: mid.x, y: mid.y + 2.75))
            }
            c.stroke(mark, with: .foreground,
                     style: StrokeStyle(lineWidth: 1.3, lineCap: .round))
        }
        .frame(width: 15, height: 16)
    }
}

/// Photoshop's layer mask: a rectangle with a round hole in it. SF
/// Symbols has only a square one (circle.square).
private struct MaskGlyph: View {
    var body: some View {
        RoundedRectangle(cornerRadius: 2)
            .subtracting(Path(ellipseIn:
                CGRect(x: 4, y: 2, width: 7, height: 7)))
            .frame(width: 15, height: 11)
    }
}

/// Merge Down: two pages lying one over the other, drawn in an oblique
/// projection, an arrow from the upper into the lower.
private struct MergeGlyph: View {
    var body: some View {
        Canvas { c, _ in MergeGlyph.draw(in: &c) }
            .frame(width: 16, height: 16)
    }

    /// The glyph in a 16 x 16 box: the upper page an outline, the lower
    /// one filled.
    static func draw(in c: inout GraphicsContext) {
        func page(_ y: CGFloat) -> Path {
            var p = Path()
            p.move(to: CGPoint(x: 4.5, y: y))
            p.addLine(to: CGPoint(x: 15.25, y: y))
            p.addLine(to: CGPoint(x: 11.5, y: y + 4))
            p.addLine(to: CGPoint(x: 0.75, y: y + 4))
            p.closeSubpath()
            return p
        }
        c.stroke(page(0.75), with: .foreground,
                 style: StrokeStyle(lineWidth: 1.2, lineJoin: .round))
        c.fill(page(11.25), with: .foreground)
        var shaft = Path()
        shaft.move(to: CGPoint(x: 8, y: 6.25))
        shaft.addLine(to: CGPoint(x: 8, y: 8))
        c.stroke(shaft, with: .foreground, lineWidth: 1.4)
        var head = Path()
        head.move(to: CGPoint(x: 5.25, y: 7.5))
        head.addLine(to: CGPoint(x: 10.75, y: 7.5))
        head.addLine(to: CGPoint(x: 8, y: 10.25))
        head.closeSubpath()
        c.fill(head, with: .foreground)
    }
}

/// Capture: the merge glyph's right half -- the pages and the arrow
/// going down into them -- and a + beside it: something new made of the
/// layers.
private struct CaptureGlyph: View {
    var body: some View {
        Canvas { c, _ in
            var half = c
            half.clip(to: Path(CGRect(x: 0, y: 0, width: 9, height: 16)))
            half.translateBy(x: -7, y: 0)
            MergeGlyph.draw(in: &half)
            var plus = Path()
            plus.move(to: CGPoint(x: 12, y: 8))
            plus.addLine(to: CGPoint(x: 17, y: 8))
            plus.move(to: CGPoint(x: 14.5, y: 5.5))
            plus.addLine(to: CGPoint(x: 14.5, y: 10.5))
            c.stroke(plus, with: .foreground,
                     style: StrokeStyle(lineWidth: 1.4, lineCap: .round))
        }
        .frame(width: 18, height: 16)
    }

    /// The glyph as a template image, drawn once.
    @MainActor static let image: NSImage = render()

    @MainActor private static func render() -> NSImage {
        let r = ImageRenderer(content: CaptureGlyph()
            .foregroundStyle(Color.black))
        r.scale = 2
        let img = r.nsImage ?? NSImage(size: NSSize(width: 18, height: 16))
        img.isTemplate = true
        return img
    }
}

/// The timeline's top edge as a handle: the up-and-down cursor over it, a
/// drag changing the rows in view a whole row at a time (up: more). An
/// AppKit view: it hears the pointer whatever SwiftUI's gestures do.
struct TimelineHeightHandle: NSViewRepresentable {
    let rows: Int
    let set: (Int) -> Void

    func makeNSView(context: Context) -> HandleView {
        let v = HandleView()
        v.rows = rows
        v.set = set
        return v
    }

    func updateNSView(_ v: HandleView, context: Context) {
        v.rows = rows
        v.set = set
    }

    final class HandleView: NSView {
        var rows = 3
        var set: (Int) -> Void = { _ in }
        private var start: (y: CGFloat, rows: Int)?

        // The up-and-down cursor ONLY while the pointer is over it (or a
        // drag from it is under way), the arrow again once it is not --
        // whichever way, however slowly. The events alone do not hold
        // it: crossing slowly upward, a cursorUpdate for this area came
        // after its mouseExited (the timeline under it hears the same
        // moves), the up-and-down cursor set again with the pointer
        // already over the stage, which sets none of its own -- kept there
        // until the pointer crossed a view that did (2026-11-26, Valtz
        // 274). So each setting asks where the pointer IS, an exit looks
        // again on the next turn of the run loop, and while the cursor is
        // this handle's a window monitor watches the pointer's moves --
        // the window told to report them meanwhile (over a clip's player
        // nothing else asks it to) -- and gives the arrow back at the
        // first one off it.
        //
        // Its BOUNDS, never .inVisibleRect: hosted by SwiftUI (an
        // AppKitPlatformViewHost) this view's visibleRect is the whole
        // window, not its 8-point strip -- the cursor area was the
        // window's, and with the pointer off the timeline (whose own
        // moves set its cursor) AppKit gave the cursor to it: up and down
        // over the stage, its exit never coming (Valtz 274, seen in the
        // hooks: bounds 944 x 8, visibleRect 1024 x 768).
        override func updateTrackingAreas() {
            super.updateTrackingAreas()
            trackingAreas.forEach(removeTrackingArea)
            addTrackingArea(NSTrackingArea(
                rect: bounds,
                options: [.mouseEnteredAndExited, .cursorUpdate,
                          .activeInKeyWindow],
                owner: self))
        }

        // Its area follows its size (updateTrackingAreas is called as the
        // window's areas are next looked at; a strip resized meanwhile
        // kept the old one).
        override func setFrameSize(_ s: NSSize) {
            super.setFrameSize(s)
            updateTrackingAreas()
        }

        override func cursorUpdate(with e: NSEvent) { settle() }

        override func mouseEntered(with e: NSEvent) { settle() }

        override func mouseExited(with e: NSEvent) {
            // Held through a drag past the edge; let go there, the arrow.
            settle()
            DispatchQueue.main.async { [weak self] in self?.settle() }
        }

        override func viewWillMove(toWindow w: NSWindow?) {
            if w == nil { disarm() }
            super.viewWillMove(toWindow: w)
        }

        /// The handle on screen (the hooks: timeline-edge).
        nonisolated(unsafe) static weak var shown: HandleView?

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            if window != nil { Self.shown = self }
        }

        /// The pointer over the handle NOW -- its bounds (not its
        /// visibleRect: the window's here) -- where it is on screen, not
        /// where the last event said it was.
        var pointerOver: Bool {
            guard let window, !isHiddenOrHasHiddenAncestor else {
                return false
            }
            let p = convert(window.convertPoint(fromScreen:
                                NSEvent.mouseLocation), from: nil)
            return bounds.contains(p)
        }

        /// The cursor as the pointer has it: up-and-down over the handle
        /// or dragging from it (watched), else the arrow -- where the
        /// up-and-down one still shows: a view below that set its own
        /// keeps it -- and the watch ended.
        func settle() {
            if start != nil || pointerOver {
                NSCursor.resizeUpDown.set()
                arm()
            } else {
                if NSCursor.current == NSCursor.resizeUpDown {
                    NSCursor.arrow.set()
                }
                disarm()
            }
        }

        private var monitor: Any?
        private var reportedMoves: Bool?

        private func arm() {
            guard monitor == nil, let window else { return }
            reportedMoves = window.acceptsMouseMovedEvents
            window.acceptsMouseMovedEvents = true
            monitor = NSEvent.addLocalMonitorForEvents(
                matching: [.mouseMoved, .mouseExited]) { [weak self] e in
                if let self, e.window === self.window {
                    // After the event's own handling: what it sets first.
                    DispatchQueue.main.async { self.settle() }
                }
                return e
            }
        }

        private func disarm() {
            if let monitor { NSEvent.removeMonitor(monitor) }
            monitor = nil
            if let reportedMoves, let window {
                window.acceptsMouseMovedEvents = reportedMoves
            }
            reportedMoves = nil
        }

        /// The watch armed (the hooks: timeline-edge).
        var watching: Bool { monitor != nil }

        // Dragged at once, the window not yet key.
        override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

        override func mouseDown(with e: NSEvent) {
            start = (e.locationInWindow.y, rows)
            if ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] != nil {
                FileHandle.standardError.write(Data(
                    "snapshot: timeline-height down rows=\(rows)\n".utf8))
            }
        }

        override func mouseDragged(with e: NSEvent) {
            guard let start else { return }
            // Window points go up: a drag up grows the timeline.
            let dy = e.locationInWindow.y - start.y
            let n = start.rows
                + Int((dy / TimelineNSView.rowHeight).rounded())
            if n != rows { set(n) }
        }

        override func mouseUp(with e: NSEvent) {
            start = nil
            settle()
        }
    }
}

// MARK: - The view

extension TimelineNSView: NSViewToolTipOwner {
    static var keyTipText: String {
        String(localized: "Zoom in until this key shows as a dot, then drag it to move it.")
    }

    /// A key's bar, zoomed out: how to move it; a bookmark's flag: its
    /// words.
    func view(_ view: NSView, stringForToolTip tag: NSView.ToolTipTag,
              point: NSPoint, userData data: UnsafeMutableRawPointer?)
        -> String {
        markTipText[tag] ?? Self.keyTipText
    }
}

/// What the timeline asks of the model.
struct TimelineActions {
    var seek: (Int) -> Void = { _ in }
    var select: (String) -> Void = { _ in }
    var slide: (String, Int) -> Void = { _, _ in }
    /// A still's block stretched: its length, in frames (pages).
    var stretch: (String, Int) -> Void = { _, _ in }
    /// A timed block's edge dragged: the layer, the left edge or the
    /// right, the frame it goes to (the right: the frame after its last).
    var trimEdge: (String, Bool, Int) -> Void = { _, _, _ in }
    /// A key dragged: {layer, from, to}, frames from the layer's start.
    var moveKey: (String, Int, Int) -> Void = { _, _, _ in }
    var cut: (String, Int) -> Void = { _, _ in }
    var zoom: (Double) -> Void = { _ in }
    var stopCutting: () -> Void = {}
    var toggleVisible: (String) -> Void = { _ in }
    var toggleLocked: (String) -> Void = { _ in }
    /// A track's layers shown or hidden, locked or unlocked, together;
    /// a layer made a track separator or not.
    var setVisible: ([String], Bool) -> Void = { _, _ in }
    var setLocked: ([String], Bool) -> Void = { _, _ in }
    var setSeparator: (String, Bool) -> Void = { _, _ in }
    var moveLayer: (String, Int) -> Void = { _, _ in }
    var addLayer: (String) -> Void = { _ in }
    var duplicateLayer: (String) -> Void = { _ in }
    var removeLayer: (String) -> Void = { _ in }
    var canRemove: (String) -> Bool = { _ in false }
    /// Folders: folded or open, every layer shown or hidden, layers put
    /// in or out ({ids, above, folder}), a new one of a layer (and the
    /// others selected), one undone; ⌘-click's selection.
    var toggleFolded: (String) -> Void = { _ in }
    var toggleFolderVisible: (String) -> Void = { _ in }
    var place: ([String], String?, String) -> Void = { _, _, _ in }
    var group: (String) -> Void = { _ in }
    var ungroup: (String) -> Void = { _ in }
    var extendSelection: (String) -> Void = { _ in }
    /// A transition between two layers ({from, to, kind}; "" none).
    var setTransition: (String, String, String) -> Void = { _, _, _ in }
    /// A header's name typed over: a layer's, a folder's.
    var renameLayer: (String, String) -> Void = { _, _ in }
    var renameFolder: (String, String) -> Void = { _, _ in }
    var dropAsset: (String, String?, Int) -> Bool = { _, _, _ in false }
    var dropFiles: ([URL], String?, Int) -> Bool = { _, _, _ in false }
    /// The Layers section's, ported: a layer the mask of the one below
    /// or not; a composition's layers in its place; the two selected
    /// merged; on which of a still's pages; what it shows -- an asset, a
    /// file -- dropped on its header.
    var setMask: (String, Bool) -> Void = { _, _ in }
    var decompose: (String) -> Void = { _ in }
    var merge: () -> Void = {}
    var setPages: (String, AppModel.LayerPages) -> Void = { _, _ in }
    var setSource: (String, String) -> Void = { _, _ in }
    var setSourceFile: (String, URL) -> Void = { _, _ in }
    /// The headers' column dragged at its edge.
    var setNameWidth: (CGFloat) -> Void = { _ in }
}

struct TimelineCanvas: NSViewRepresentable {
    var model: TimelineModel
    var peaks: [String: AudioWaveform.TimedPeaks]
    var actions: TimelineActions

    func makeNSView(context: Context) -> TimelineNSView { TimelineNSView() }

    func updateNSView(_ v: TimelineNSView, context: Context) {
        v.actions = actions
        if v.peakPaths != Set(peaks.keys) { v.peaks = peaks }
        v.model = model
    }
}

/// The timeline drawn and handled by AppKit: the layers' names frozen on
/// the left, the ruler frozen on top, the tracks scrolling under both
/// (sideways with a trackpad's swipe or ⇧ and the wheel; up and down
/// through more rows than are shown; ⌘ or a pinch zooms where the
/// pointer is). A click on the ruler, or between clips, puts the player
/// there; a clip is dragged along its row, its ends snapping to the
/// others' events; the scissors cut a clip where it is clicked. Assets
/// and files dropped on it go on a new layer above the row, from where
/// they were dropped.
@MainActor
final class TimelineNSView: NSView {
    /// The headers' column's width at first; dragged wider or narrower
    /// at its edge (TimelineModel.nameWidth, AppModel.timelineNameWidth):
    /// longer names, or more of the time.
    static let defaultNameWidth: CGFloat = 168
    static let nameWidthRange: ClosedRange<CGFloat> = 120...420
    /// The headers' column, as the model has it.
    var nameWidth: CGFloat { model.nameWidth }
    static let rulerHeight: CGFloat = 26
    static let rowHeight: CGFloat = 22
    /// A key's dot, across: where a frame's cell is narrower, the key is
    /// drawn as its cell instead.
    static let keyDot: CGFloat = 6
    /// How near, in points, an end comes before it snaps.
    private static let snap: CGFloat = 8

    var model = TimelineModel() {
        didSet {
            guard model != oldValue else { return }
            if model.rows != oldValue.rows {
                rowIndex = Dictionary(
                    model.rows.indices.compactMap { i in
                        model.rows[i].isFolder ? nil : (model.rows[i].id, i)
                    }, uniquingKeysWith: { first, _ in first })
            }
            if model.rows != oldValue.rows || model.lanes != oldValue.lanes {
                laneOf = []
                if let lanes = model.lanes {
                    laneOf = Array(repeating: 0, count: model.rows.count)
                    for (k, l) in lanes.enumerated() {
                        for i in l where i < laneOf.count { laneOf[i] = k }
                    }
                }
            }
            modelChanged(from: oldValue)
            needsDisplay = true
        }
    }
    /// Each layer's row, by its id (a folder's header left out): found by
    /// a search of the rows, a transition's arrows searched 16 000 of them
    /// twice at every draw (2026-10-23).
    private var rowIndex: [String: Int] = [:]
    /// In the TRACK VIEW, each row's track (TimelineModel.lanes); empty
    /// in the layer view, where a row is its own.
    private var laneOf: [Int] = []
    var actions = TimelineActions()
    var peaks: [String: AudioWaveform.TimedPeaks] = [:] {
        didSet { needsDisplay = true }
    }
    var peakPaths: Set<String> { Set(peaks.keys) }

    /// Points of time scrolled off the left; of rows off the top.
    private var scrollX: CGFloat = 0
    private var scrollY: CGFloat = 0
    /// The frame under the pointer as a zoom began, and where it was.
    private var zoomAnchor: (frame: Double, x: CGFloat)?

    private enum Drag {
        case scrub
        case slide(row: Int, downX: CGFloat, to: Int)
        /// A still's block's end dragged: it ends at `end`.
        case stretch(row: Int, end: Int)
        /// A timed block's edge dragged (TimelineRow.trimmable): its
        /// start -- mark-in with it -- at `to`, or its end at `to`.
        case trimIn(row: Int, to: Int)
        case trimOut(row: Int, to: Int)
        /// A key's dot dragged: the key at `from` going to `to`, within
        /// `range` -- between the keys either side, on its block.
        case key(row: Int, from: Int, to: Int, downX: CGFloat,
                 range: ClosedRange<Int>)
        /// A header pressed -- a layer's, or a folder's with its layers
        /// -- `moving` once it has gone 3 points, to `spot`.
        case reorder(row: Int, downY: CGFloat, spot: Spot, moving: Bool)
        /// The headers' column's edge dragged: its width from `from`.
        case split(downX: CGFloat, from: CGFloat)
    }
    /// Where a header dragged goes: the gap above row `gap` (the rows'
    /// count: under the last), or INTO the folder of row `into`.
    private enum Spot: Equatable {
        case gap(Int)
        case into(Int)
    }
    private var drag: Drag?
    private var hover: CGPoint?
    /// Zoomed out, the keys' bars, where a tooltip says to zoom in to move
    /// one: as last set, and their tags.
    private var keyTips: [CGRect] = []
    private var keyTipTags: [NSView.ToolTipTag] = []
    /// The bookmarks' flags in sight, each with its words as a tooltip.
    private var markTips: [CGRect] = []
    private var markTipWords: [String] = []
    private var markTipText: [NSView.ToolTipTag: String] = [:]
    /// A header's name being typed over (a double-click): its field, and
    /// the row's id.
    private var nameField: NSTextField?
    private var naming: String?
    /// Where a drop would go: above which row (nil: on top), from which
    /// frame.
    private var dropAt: (row: Int?, frame: Int)?
    /// ⌘ held: the selected layer's overlaps with the others highlighted,
    /// to be clicked into a transition. Watched while in a window -- the
    /// view need not have the keyboard -- and let go as the app goes to
    /// the back (its key-up never comes).
    fileprivate var commandHeld = false {
        didSet { if commandHeld != oldValue { needsDisplay = true } }
    }
    private var commandMonitor: Any?
    private var commandObserver: (any NSObjectProtocol)?

    override init(frame: NSRect) {
        super.init(frame: frame)
        registerForDraggedTypes([.string, .fileURL, .URL])
        setAccessibilityRole(.group)
    }

    required init?(coder: NSCoder) { fatalError() }

    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }
    /// A click in the window behind another works at once, as in any
    /// editor's timeline.
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    // MARK: Geometry

    private var trackWidth: CGFloat { max(1, bounds.width - nameWidth) }

    /// Points a frame: the whole timeline across the tracks, times the
    /// zoom -- a frame at most 48 points wide (a page 600; a millisecond
    /// 2.4).
    private func scale(zoom: Double) -> CGFloat {
        let fit = (trackWidth - 12) / CGFloat(max(1, model.frames))
        let top: CGFloat = model.paged ? 600
            : min(48, 2400 / CGFloat(max(1, model.rate.fps)))
        return min(max(fit, top), fit * CGFloat(zoom))
    }

    private var scale: CGFloat { scale(zoom: model.zoom) }

    private func x(_ frame: Double) -> CGFloat {
        nameWidth + CGFloat(frame) * scale - scrollX
    }

    private func frame(at x: CGFloat) -> Double {
        Double((x - nameWidth + scrollX) / scale)
    }

    /// A frame is a CELL of the time, `scale` wide, from x(f) to x(f + 1):
    /// a layer's block covers its frames' cells, a cut or a start is at a
    /// cell's edge, and what is AT a frame -- the player's line, a key's
    /// dot -- is drawn through its cell's middle, so the line runs through
    /// the dot of the key it is on.
    private func mid(_ frame: Int) -> CGFloat {
        x(Double(frame) + 0.5)
    }

    // The TRACKS drawn one under another: in the track view each lays
    // several rows side by side (TimelineModel.lanes), in the layer view
    // each is a row.

    private var laneCount: Int { model.lanes?.count ?? model.rows.count }

    /// Row `i`'s track.
    private func lane(_ i: Int) -> Int {
        model.lanes == nil || i >= laneOf.count ? i : laneOf[i]
    }

    /// Track `k`'s rows, top first.
    private func laneRows(_ k: Int) -> Range<Int> {
        model.lanes?[k] ?? k..<k + 1
    }

    private func laneTop(_ k: Int) -> CGFloat {
        Self.rulerHeight + CGFloat(k) * Self.rowHeight - scrollY
    }

    private var rowsHeight: CGFloat {
        CGFloat(laneCount) * Self.rowHeight
    }

    private func rowTop(_ i: Int) -> CGFloat { laneTop(lane(i)) }

    /// The tracks that can show between `area`'s top and foot: the rest
    /// are out of sight -- a timeline of 16 000 layers was drawn whole at
    /// each of the player's frames (2026-10-23).
    private func lanesShown(_ area: CGRect) -> Range<Int> {
        let n = laneCount
        let first = Int(((area.minY - Self.rulerHeight + scrollY)
                         / Self.rowHeight).rounded(.down))
        let last = Int(((area.maxY - Self.rulerHeight + scrollY)
                        / Self.rowHeight).rounded(.up))
        let lo = min(max(0, first), n)
        return lo..<min(max(lo, last + 1), n)
    }

    /// Their rows.
    private func rowsShown(_ area: CGRect) -> Range<Int> {
        let k = lanesShown(area)
        guard let first = k.first, let last = k.last else { return 0..<0 }
        return laneRows(first).lowerBound..<laneRows(last).upperBound
    }

    private func lane(at y: CGFloat) -> Int? {
        guard y >= Self.rulerHeight else { return nil }
        let k = Int(((y - Self.rulerHeight + scrollY) / Self.rowHeight)
            .rounded(.down))
        return k >= 0 && k < laneCount ? k : nil
    }

    /// The row at height `y` -- in a track of several, the one whose
    /// block is at `x` (the topmost where two meet; else the nearest),
    /// and over the headers -- no `x`, or left of the tracks -- the one
    /// at the player's line, else the top one.
    private func row(at y: CGFloat, x: CGFloat? = nil) -> Int? {
        guard let k = lane(at: y) else { return nil }
        let rows = laneRows(k)
        guard rows.count > 1 else { return rows.lowerBound }
        if let x, x >= nameWidth {
            var near: (d: CGFloat, i: Int)?
            for i in rows {
                guard let b = block(i) else { continue }
                if x >= b.minX && x < b.maxX { return i }
                let d = x < b.minX ? b.minX - x : x - b.maxX
                if d < (near?.d ?? .infinity) { near = (d, i) }
            }
            if let near { return near.i }
        }
        return rows.first { model.rows[$0].kind != .blank
            && model.rows[$0].start <= model.playhead
            && model.playhead < end(of: model.rows[$0]) } ?? rows.lowerBound
    }

    /// How far it scrolls: past the end by a third of the view, so a clip
    /// can be dragged out beyond it.
    private var maxScrollX: CGFloat {
        max(0, CGFloat(model.frames) * scale + trackWidth * 0.33
            - trackWidth)
    }

    private var maxScrollY: CGFloat {
        max(0, rowsHeight - (bounds.height - Self.rulerHeight))
    }

    private func clampScroll() {
        scrollX = min(max(0, scrollX), maxScrollX)
        scrollY = min(max(0, scrollY), maxScrollY)
    }

    /// A row's block: from its start to its end -- the timeline's end for
    /// one that runs on -- moved where it is being dragged.
    private func block(_ i: Int) -> CGRect? {
        let r = model.rows[i]
        guard r.kind != .blank, !r.isFolder else { return nil }
        var start = r.start
        var end = r.end ?? max(model.frames, r.start + 1)
        if case .slide(let row, _, let to)? = drag, row == i {
            end += to - start
            start = to
        }
        if case .stretch(let row, let to)? = drag, row == i { end = to }
        if case .trimIn(let row, let to)? = drag, row == i { start = to }
        if case .trimOut(let row, let to)? = drag, row == i { end = to }
        // The row's whole height, as a cell of Flash's timeline.
        let x0 = x(Double(start)), x1 = x(Double(end))
        return CGRect(x: x0, y: rowTop(i), width: max(2, x1 - x0),
                      height: Self.rowHeight)
    }

    // MARK: Changes

    private func modelChanged(from old: TimelineModel) {
        let oldScale = scale(zoom: old.zoom)
        if model.zoom != old.zoom || model.frames != old.frames {
            // The frame under the pointer stays under it; else the
            // player's line where it is, if it shows; else the left edge.
            let a: (frame: Double, x: CGFloat)
            if let z = zoomAnchor {
                a = z
            } else {
                let head = Double(old.playhead) + 0.5
                let px = nameWidth + CGFloat(head) * oldScale - scrollX
                a = px >= nameWidth && px <= bounds.width
                    ? (head, px)
                    : (Double(scrollX / oldScale), nameWidth)
            }
            scrollX = CGFloat(a.frame) * scale - (a.x - nameWidth)
            zoomAnchor = nil
        }
        if model.cutting != old.cutting {
            window?.invalidateCursorRects(for: self)
        }
        // The title bar's search's current layer: in sight.
        if let id = model.foundCurrent, id != old.foundCurrent,
           let i = model.rows.firstIndex(where: { $0.id == id }) {
            let top = rowTop(i)
            if top < Self.rulerHeight {
                scrollY -= Self.rulerHeight - top
            } else if top + Self.rowHeight > bounds.height {
                scrollY += top + Self.rowHeight - bounds.height
            }
            scrollY = min(max(0, scrollY), maxScrollY)
        }
        // The row being named gone (undone, removed): its field too.
        if let id = naming, !model.rows.contains(where: { $0.id == id }) {
            endNaming(commit: false)
        }
        clampScroll()
        // The player's line kept in view as it moves.
        if model.playhead != old.playhead, drag == nil {
            let px = mid(model.playhead)
            if px < nameWidth || px > bounds.width - 16 {
                scrollX = CGFloat(model.playhead) * scale - trackWidth * 0.1
                clampScroll()
            }
        }
    }

    override func setFrameSize(_ newSize: NSSize) {
        super.setFrameSize(newSize)
        clampScroll()
    }

    // MARK: Drawing

    override func draw(_ dirtyRect: NSRect) {
        let w = bounds.width, h = bounds.height
        let nameW = nameWidth, rulerH = Self.rulerHeight
        let tracks = CGRect(x: nameW, y: rulerH, width: w - nameW,
                            height: max(0, h - rulerH))
        NSGraphicsContext.saveGraphicsState()
        NSBezierPath(rect: tracks).addClip()
        drawTracks(tracks)
        NSGraphicsContext.restoreGraphicsState()
        drawRuler(CGRect(x: nameW, y: 0, width: w - nameW, height: rulerH))
        drawPlayhead(height: h)
        drawKeyDragMark()
        drawNames(CGRect(x: 0, y: rulerH, width: nameW,
                         height: max(0, h - rulerH)))
        // The corner (the tools sit on it), the ruler's hairline, and the
        // divider between the layers' headers and their time.
        Self.chrome.setFill()
        CGRect(x: 0, y: 0, width: nameW, height: rulerH).fill()
        NSColor.separatorColor.setFill()
        CGRect(x: 0, y: rulerH - 0.5, width: w, height: 0.5).fill()
        NSColor.labelColor.withAlphaComponent(0.16).setFill()
        CGRect(x: nameW - Self.divider, y: 0, width: Self.divider,
               height: h).fill()
        drawReorderMark()
        updateKeyTips()
        updateMarkTips()
    }

    /// The bookmarks' flags in sight, a column down the block at each --
    /// set again only when they have moved or changed. Several flags
    /// within a few points share one, their words together.
    private func updateMarkTips() {
        var rects: [CGRect] = [], words: [String] = []
        let area = CGRect(x: nameWidth, y: Self.rulerHeight,
                          width: max(0, bounds.width - nameWidth),
                          height: max(0, bounds.height - Self.rulerHeight))
        for i in rowsShown(area) {
            let r = model.rows[i]
            guard !r.bookmarks.isEmpty, let b = block(i) else { continue }
            for m in r.bookmarks {
                let bx = mid(m.frame).rounded() + 0.5
                if let last = rects.last, last.minY == b.minY,
                   bx - last.midX < 4 {
                    words[words.count - 1] += "\n" + m.tip
                    continue
                }
                let tip = CGRect(x: bx - 3, y: b.minY, width: 7,
                                 height: b.height).intersection(area)
                guard !tip.isNull, tip.width > 0 else { continue }
                rects.append(tip)
                words.append(m.tip)
            }
        }
        guard rects != markTips || words != markTipWords else { return }
        markTips = rects
        markTipWords = words
        markTipText.keys.forEach(removeToolTip)
        markTipText = [:]
        for (r, w) in zip(rects, words) {
            markTipText[addToolTip(r, owner: self, userData: nil)] = w
        }
    }

    /// The keys' bars, zoomed out, each with its tooltip -- set again only
    /// when they have moved (a scroll, a zoom, a change), not as the
    /// player's line does.
    private func updateKeyTips() {
        var rects: [CGRect] = []
        if scale < Self.keyDot {
            let area = CGRect(x: nameWidth, y: Self.rulerHeight,
                              width: max(0, bounds.width - nameWidth),
                              height: max(0, bounds.height - Self.rulerHeight))
            for i in rowsShown(area) {
                let r = model.rows[i]
                guard let b = block(i) else { continue }
                for k in r.movable.sorted() where k >= r.start
                    && k < end(of: r) {
                    // A line's few points widened to find with the pointer.
                    let bar = keyBar(mid(k), in: b).insetBy(dx: -2, dy: 0)
                        .intersection(area)
                    if !bar.isNull, bar.width > 0 { rects.append(bar) }
                }
            }
        }
        guard rects != keyTips else { return }
        keyTips = rects
        keyTipTags.forEach(removeToolTip)
        keyTipTags = rects.map { addToolTip($0, owner: self, userData: nil) }
    }

    /// The divider's width.
    static let divider: CGFloat = 3

    /// A header being dragged: where it would go -- a line across, set in
    /// when it goes into a folder; a folder it goes into, tinted.
    private func drawReorderMark() {
        guard case .reorder(let i, _, let spot, true)? = drag,
              let to = place(moving: i, to: spot) else { return }
        NSColor.controlAccentColor.setFill()
        switch spot {
        case .into(let h):
            NSColor.controlAccentColor.withAlphaComponent(0.25).setFill()
            CGRect(x: 0, y: rowTop(h), width: bounds.width,
                   height: Self.rowHeight).fill()
        case .gap(let g):
            let inset: CGFloat = to.folder.isEmpty || model.rows[i].isFolder
                ? 0 : Self.indent
            CGRect(x: inset, y: rowTop(g) - 1, width: bounds.width - inset,
                   height: 2).fill()
        }
    }

    /// The ruler's and the names' ground: a shade off the card.
    private static let chrome = NSColor(name: nil) { a in
        a.bestMatch(from: [.darkAqua, .aqua]) == .darkAqua
            ? NSColor.white.withAlphaComponent(0.04)
            : NSColor.black.withAlphaComponent(0.03)
    }

    private func drawTracks(_ area: CGRect) {
        let n = model.rows.count
        let shown = rowsShown(area)
        let lanes = lanesShown(area)
        // Tracks, every other one shaded; the selected one's tinted.
        for k in lanes {
            let r = CGRect(x: area.minX, y: laneTop(k), width: area.width,
                           height: Self.rowHeight)
            guard r.intersects(area) else { continue }
            let rows = laneRows(k)
            if rows.contains(where: { model.rows[$0].id == model.selected
                || model.chosen.contains(model.rows[$0].id) }) {
                NSColor.controlAccentColor.withAlphaComponent(0.1).setFill()
                r.fill()
            } else if model.rows[rows.lowerBound].isFolder {
                NSColor.labelColor.withAlphaComponent(0.04).setFill()
                r.fill()
            } else if k % 2 == 1 {
                NSColor.labelColor.withAlphaComponent(0.025).setFill()
                r.fill()
            }
        }
        // Past the timeline's end.
        let endX = x(Double(model.frames))
        if endX < area.maxX {
            NSColor.labelColor.withAlphaComponent(0.06).setFill()
            CGRect(x: max(area.minX, endX), y: area.minY,
                   width: area.maxX - max(area.minX, endX),
                   height: area.height).fill()
            NSColor.separatorColor.setFill()
            CGRect(x: endX - 0.5, y: area.minY, width: 1,
                   height: area.height).fill()
        }
        if n == 0, !model.empty {
            let s = NSAttributedString(
                string: String(localized: "Drop pictures, clips and sounds here"),
                attributes: [.font: NSFont.systemFont(ofSize: 12),
                             .foregroundColor: NSColor.tertiaryLabelColor])
            let sz = s.size()
            s.draw(at: CGPoint(x: area.midX - sz.width / 2,
                               y: area.minY + 10))
        }
        // Bottom first: in a track, a layer over the one under it where
        // the two meet in a transition (and the selected one over both).
        var top: Int?
        for i in shown.reversed() {
            if model.rows[i].isFolder {
                drawFolderSpan(i, area)
                continue
            }
            if model.lanes != nil, model.rows[i].id == model.selected {
                top = i
                continue
            }
            guard let b = block(i), b.intersects(area) else { continue }
            drawBlock(i, b, area)
        }
        if let i = top, let b = block(i), b.intersects(area) {
            drawBlock(i, b, area)
        }
        // The tracks' lines, over the blocks that fill them.
        NSColor.labelColor.withAlphaComponent(0.08).setFill()
        for k in lanes {
            CGRect(x: area.minX, y: laneTop(k) + Self.rowHeight - 0.5,
                   width: area.width, height: 0.5).fill()
        }
        drawGrid(area)
        drawOverlaps()
        drawTransitions()
        drawCutLine()
        drawDropMark(area)
    }

    /// A line down from each of the ruler's labelled ticks, across every
    /// layer to the view's foot -- over the blocks, as the rows' lines
    /// are -- so what lines up in time is seen to.
    private func drawGrid(_ area: CGRect) {
        let major = tickSteps().0
        let first = max(0, Int(frame(at: area.minX)) / major * major)
        let last = Int(frame(at: area.maxX)) + major
        NSColor.labelColor.withAlphaComponent(0.1).setFill()
        var f = first
        while f <= last {
            let fx = x(Double(f)).rounded() + 0.5
            if fx >= area.minX {
                CGRect(x: fx - 0.5, y: area.minY, width: 1,
                       height: area.height).fill()
            }
            f += major
        }
    }

    /// A folder's row: where any of its layers plays, a grey band each
    /// span, its name in the first.
    private func drawFolderSpan(_ i: Int, _ area: CGRect) {
        let r = model.rows[i]
        for (k, s) in r.union.enumerated() {
            let x0 = x(Double(s.lowerBound)), x1 = x(Double(s.upperBound))
            let b = CGRect(x: x0, y: rowTop(i) + 4, width: max(2, x1 - x0),
                           height: Self.rowHeight - 8)
            guard b.intersects(area) else { continue }
            NSColor.labelColor.withAlphaComponent(r.visible ? 0.22 : 0.08)
                .setFill()
            b.fill()
            NSColor.labelColor.withAlphaComponent(0.35).setStroke()
            let edge = NSBezierPath(rect: b.insetBy(dx: 0.5, dy: 0.5))
            edge.lineWidth = 1
            edge.stroke()
            if k == 0 {
                let left = max(b.minX, area.minX) + 5
                let room = b.maxX - left - 5
                if room > 24 {
                    NSAttributedString(string: r.title, attributes: [
                        .font: NSFont.systemFont(ofSize: 9.5,
                                                 weight: .semibold),
                        .foregroundColor: NSColor.labelColor
                            .withAlphaComponent(0.75),
                    ]).draw(with: CGRect(x: left, y: b.minY + 0.5,
                                         width: room, height: 13),
                            options: [.usesLineFragmentOrigin,
                                      .truncatesLastVisibleLine])
                }
            }
        }
    }

    /// A block's colour by what it shows: muted, so the dots, the
    /// waveforms and the player's line stand out on them.
    private static func color(_ k: TimelineRow.Kind) -> NSColor {
        k.color
    }

    /// A bookmark's colour by what it marks: a line spoken, a sound
    /// heard, a scene seen -- bright, over the muted blocks.
    private static func color(_ k: TimelineBookmark.Kind) -> NSColor {
        switch k {
        case .speech: NSColor(srgbRed: 1.0, green: 0.84, blue: 0.30, alpha: 1)
        case .sound: NSColor(srgbRed: 0.55, green: 0.90, blue: 0.55, alpha: 1)
        case .scene: NSColor(srgbRed: 0.98, green: 0.58, blue: 0.86, alpha: 1)
        }
    }

    /// A row's bookmarks on its block `b`: a line spoken or a sound
    /// heard its span as a band along the foot, under the keys -- the
    /// speech lowest, the sounds just above it (a scene's needs none: the
    /// scenes follow one another, their flags the cuts); a pennant at each
    /// start from the top edge and a line down from it -- a flag at most
    /// every 4 points, the rest their bands alone (a tooltip says each
    /// one's words).
    private func drawBookmarks(_ r: TimelineRow, _ b: CGRect,
                               _ area: CGRect, shift: CGFloat) {
        let lo = max(b.minX, area.minX) - 6
        let hi = min(b.maxX, area.maxX) + 6
        let alpha: CGFloat = r.visible ? 1 : 0.45
        for m in r.bookmarks where m.kind != .scene {
            let x0 = max(x(Double(m.frame)) + shift, b.minX)
            let x1 = min(x(Double(max(m.end, m.frame + 1))) + shift, b.maxX)
            guard x1 > lo, x0 < hi, x1 - x0 >= 1 else { continue }
            Self.color(m.kind).withAlphaComponent(0.7 * alpha).setFill()
            let y = m.kind == .speech ? b.maxY - 2.5 : b.maxY - 4.5
            CGRect(x: x0, y: y, width: x1 - x0, height: 2).fill()
        }
        var last = -CGFloat.infinity
        for m in r.bookmarks {
            let bx = (mid(m.frame) + shift).rounded() + 0.5
            guard bx >= lo, bx <= hi, bx - last >= 4 else { continue }
            last = bx
            let c = Self.color(m.kind)
            let line = NSBezierPath()
            line.move(to: CGPoint(x: bx, y: b.minY + 6))
            line.line(to: CGPoint(x: bx, y: b.maxY - 0.5))
            line.lineWidth = 1
            c.withAlphaComponent(0.55 * alpha).setStroke()
            line.stroke()
            let flag = NSBezierPath()
            flag.move(to: CGPoint(x: bx - 0.5, y: b.minY + 1))
            flag.line(to: CGPoint(x: bx + 5, y: b.minY + 3.5))
            flag.line(to: CGPoint(x: bx - 0.5, y: b.minY + 6))
            flag.close()
            c.withAlphaComponent(alpha).setFill()
            flag.fill()
            flag.lineWidth = 0.5
            NSColor.black.withAlphaComponent(0.35 * alpha).setStroke()
            flag.stroke()
        }
    }

    private func drawBlock(_ i: Int, _ b: CGRect, _ area: CGRect) {
        let r = model.rows[i]
        let base = Self.color(r.kind)
        let path = NSBezierPath(rect: b)
        base.withAlphaComponent(r.visible ? 0.85 : 0.3).setFill()
        path.fill()
        // A sound's waveform, as a shadow on it.
        if let url = r.wave, let p = peaks[url.path] {
            drawWave(p, r, b, area)
        }
        let selected = r.id == model.selected
        (selected ? NSColor.labelColor : base.shadow(withLevel: 0.25)
            ?? base).withAlphaComponent(selected ? 0.85 : 0.9).setStroke()
        let edge = NSBezierPath(rect: b.insetBy(dx: selected ? 1 : 0.5,
                                                dy: selected ? 1 : 0.5))
        edge.lineWidth = selected ? 2 : 1
        edge.stroke()
        // A timed block's edges drag its marks: a grip at each.
        if r.trimmable, b.width > 24 {
            let grip = NSBezierPath()
            for gx in [b.minX + (selected ? 5 : 4.5),
                       b.maxX - (selected ? 5 : 4.5)] {
                grip.move(to: CGPoint(x: gx, y: b.minY + 5))
                grip.line(to: CGPoint(x: gx, y: b.maxY - 9))
            }
            grip.lineWidth = 1
            NSColor.white.withAlphaComponent(r.visible ? 0.45 : 0.2)
                .setStroke()
            grip.stroke()
        }
        // A still's end stretches it: a grip there.
        if r.stretchable, b.width > 16 {
            let gx = b.maxX - (selected ? 5 : 4.5)
            let grip = NSBezierPath()
            for dx: CGFloat in [-1.25, 1.25] {
                grip.move(to: CGPoint(x: gx + dx, y: b.minY + 5))
                grip.line(to: CGPoint(x: gx + dx, y: b.maxY - 9))
            }
            grip.lineWidth = 1
            (r.kind == .markup ? NSColor.black : NSColor.white)
                .withAlphaComponent(r.visible ? 0.5 : 0.25).setStroke()
            grip.stroke()
        }
        // Its name, from where it shows -- in a track, past the arrow of
        // a transition it begins in, which lies over its start.
        var left = max(b.minX, area.minX) + 6
        if let past = transitionEnd(into: i) { left = max(left, past + 4) }
        let room = b.maxX - left - (r.stretchable ? 10 : 6)
        if room > 24 {
            let dark = r.kind == .markup
            let s = NSAttributedString(string: r.title, attributes: [
                .font: NSFont.systemFont(ofSize: 9.5, weight: .medium),
                .foregroundColor: dark ? NSColor.black.withAlphaComponent(0.8)
                                       : NSColor.white.withAlphaComponent(
                                           r.visible ? 0.95 : 0.6),
            ])
            s.draw(with: CGRect(x: left, y: b.minY + 1, width: room,
                                height: 12),
                   options: [.usesLineFragmentOrigin,
                             .truncatesLastVisibleLine])
        }
        // What it carries moves with it as it slides.
        var shift: CGFloat = 0
        if case .slide(let row, _, let to)? = drag, row == i {
            shift = CGFloat(to - r.start) * scale
        }
        // Its BEATS (DESIGN §4v): a tick from its top edge at each, where
        // they lie far enough apart to tell.
        if !r.beats.isEmpty {
            let gaps = zip(r.beats, r.beats.dropFirst()).map { $1 - $0 }
            let apart = CGFloat(gaps.min() ?? 1000) * scale
            if apart >= 3 {
                let ticks = NSBezierPath()
                let lo = max(b.minX, area.minX) - 1
                let hi = min(b.maxX, area.maxX) + 1
                let tall: CGFloat = apart >= 8 ? 6 : 4
                for f in r.beats {
                    let bx = (mid(f) + shift).rounded() + 0.5
                    guard bx >= lo, bx <= hi else { continue }
                    ticks.move(to: CGPoint(x: bx, y: b.minY + 1))
                    ticks.line(to: CGPoint(x: bx, y: b.minY + 1 + tall))
                }
                ticks.lineWidth = 1
                (r.kind == .markup ? NSColor.black : NSColor.white)
                    .withAlphaComponent(r.visible ? 0.8 : 0.4).setStroke()
                ticks.stroke()
            }
        }
        // Its BOOKMARKS (DESIGN §4w).
        if !r.bookmarks.isEmpty {
            drawBookmarks(r, b, area, shift: shift)
        }
        // Its keys: solid dots along its foot, the ways between them.
        let y = keyY(b)
        func keyX(_ k: Int) -> CGFloat {
            var kx = mid(k)
            if case .slide(let row, _, let to)? = drag, row == i {
                kx += CGFloat(to - r.start) * scale
            }
            // Inside the block, a key at its very start too.
            return min(max(kx, b.minX + 4), b.maxX - 4)
        }
        // A key being dragged: where it goes, its way on with it (the
        // layer's start keeps its dot).
        var keys = r.keys, ways = r.ways
        if case .key(let row, let from, let to, _, _)? = drag, row == i,
           from != to {
            keys = Set(keys.filter { $0 != from || $0 == r.start } + [to])
                .sorted()
            ways[to] = ways.removeValue(forKey: from)
        }
        for (k, next) in zip(keys, keys.dropFirst()) {
            if let way = ways[k] {
                drawWay(way, from: keyX(k), to: keyX(next), y: y)
            }
        }
        for k in keys {
            var kx = mid(k)
            if case .slide(let row, _, let to)? = drag, row == i {
                kx += CGFloat(to - r.start) * scale
            }
            guard kx >= b.minX - 1, kx <= b.maxX + 1 else { continue }
            if scale < Self.keyDot {
                NSColor.black.withAlphaComponent(0.75).setFill()
                NSBezierPath(rect: keyBar(kx, in: b)).fill()
                continue
            }
            kx = keyX(k)
            // The accent's, ringed in the card's ground to show on any
            // block; the one being dragged a size up.
            var d = Self.keyDot
            if case .key(let row, _, let to, _, _)? = drag, row == i,
               to == k {
                d += 2
            }
            let dot = NSBezierPath(ovalIn: CGRect(x: kx - d / 2, y: y - d / 2,
                                                  width: d, height: d))
            NSColor.controlAccentColor.setFill()
            dot.fill()
            NSColor.textBackgroundColor.setStroke()
            dot.lineWidth = 1.25
            dot.stroke()
        }
    }

    /// Where a block's keys lie across: along its foot.
    private func keyY(_ b: CGRect) -> CGFloat { b.maxY - 4.5 }

    /// Zoomed out, a frame narrower than the dot: the key is its frame's
    /// cell -- a dark bar down the block, a line at least -- so it says
    /// which frame; a seam between cells wide enough keeps keys a frame
    /// apart two.
    private func keyBar(_ kx: CGFloat, in b: CGRect) -> CGRect {
        let w = scale >= 3 ? scale - 1 : max(scale, 1.5)
        let bx = min(max(kx - w / 2, b.minX + 1), b.maxX - 1 - w)
        return CGRect(x: bx, y: b.minY + 1, width: w, height: b.height - 2)
    }

    /// A key being dragged: where it goes, on the ruler -- its time (a
    /// page) and how far it has gone.
    private func drawKeyDragMark() {
        guard case .key(_, let from, let to, _, _)? = drag else { return }
        let kx = mid(to)
        guard kx >= nameWidth, kx <= bounds.width else { return }
        let place = model.paged ? String(localized: "Page \(String(to + 1))")
                                : model.rate.timecode(to)
        let by = to == from ? "" : to > from ? "  +\(to - from)"
                                             : "  \(to - from)"
        let s = NSAttributedString(string: place + by, attributes: [
            .font: NSFont.monospacedDigitSystemFont(ofSize: 9.5,
                                                    weight: .medium),
            .foregroundColor: NSColor.white,
        ])
        let size = s.size()
        let w = size.width + 10, h = Self.rulerHeight - 8
        let lx = min(max(kx - w / 2, nameWidth + 2), bounds.width - w - 2)
        let tag = NSBezierPath(roundedRect: CGRect(x: lx, y: 4, width: w,
                                                   height: h),
                               xRadius: h / 2, yRadius: h / 2)
        NSColor.controlAccentColor.setFill()
        tag.fill()
        s.draw(at: CGPoint(x: lx + 5, y: 4 + (h - size.height) / 2))
    }

    /// The way from a key (at `a`) to the next (at `b`): moving,
    /// o>----->o -- a line, a chevron after the first and before the
    /// next -- or held, o     |o -- a bar before the next, where the value
    /// changes. In the dots' accent, haloed in the card's ground to show
    /// on any block; left out where the keys are too close for it.
    private func drawWay(_ way: TimelineRow.Way, from a: CGFloat,
                         to b: CGFloat, y: CGFloat) {
        let x0 = a + 5, x1 = b - 5
        guard x1 - x0 >= (way == .moves ? 12 : 3) else { return }
        let p = NSBezierPath()
        switch way {
        case .moves:
            p.move(to: CGPoint(x: x0, y: y))
            p.line(to: CGPoint(x: x1, y: y))
            for tip in [x0 + 3, x1] {
                p.move(to: CGPoint(x: tip - 3, y: y - 2.5))
                p.line(to: CGPoint(x: tip, y: y))
                p.line(to: CGPoint(x: tip - 3, y: y + 2.5))
            }
        case .jumps:
            p.move(to: CGPoint(x: x1, y: y - 3.5))
            p.line(to: CGPoint(x: x1, y: y + 3.5))
        }
        p.lineCapStyle = .round
        p.lineJoinStyle = .round
        p.lineWidth = 3
        NSColor.textBackgroundColor.withAlphaComponent(0.6).setStroke()
        p.stroke()
        p.lineWidth = 1.25
        NSColor.controlAccentColor.setStroke()
        p.stroke()
    }

    /// The waveform of the source's span the block shows, its loudest
    /// at each couple of points, dark over the block.
    private func drawWave(_ p: AudioWaveform.TimedPeaks, _ r: TimelineRow,
                          _ b: CGRect, _ area: CGRect) {
        let fps = model.rate.fps
        let frames = Double((r.end ?? model.frames) - r.start)
        guard frames > 0 else { return }
        let seconds = frames / fps
        let until = r.until ?? (r.from + seconds)
        let k = (until - r.from) / seconds   // source seconds a second
        let lo = max(b.minX, area.minX), hi = min(b.maxX, area.maxX)
        guard hi > lo else { return }
        let mid = b.midY + 1, half = (b.height - 6) / 2
        let step: CGFloat = 2
        let wave = NSBezierPath()
        var px = lo
        while px < hi {
            let t0 = Double((px - b.minX) / scale) / fps
            let t1 = Double((px + step - b.minX) / scale) / fps
            let v = CGFloat(p.peak(from: r.from + t0 * k,
                                   to: r.from + t1 * k))
            let hh = max(0.5, v * half)
            wave.appendRect(CGRect(x: px, y: mid - hh, width: step * 0.75,
                                   height: hh * 2))
            px += step
        }
        NSGraphicsContext.saveGraphicsState()
        NSBezierPath(rect: b).addClip()
        NSColor.black.withAlphaComponent(0.3).setFill()
        wave.fill()
        NSGraphicsContext.restoreGraphicsState()
    }

    /// The scissors over a clip: where it would cut.
    private func drawCutLine() {
        guard model.cutting, drag == nil, let h = hover,
              let i = row(at: h.y, x: h.x), model.rows[i].cuttable,
              let b = block(i), b.contains(h) else { return }
        let cx = x(Double(cutFrame(h.x, row: i)))
        let line = NSBezierPath()
        line.move(to: CGPoint(x: cx, y: b.minY - 2))
        line.line(to: CGPoint(x: cx, y: b.maxY + 2))
        line.lineWidth = 1.5
        line.setLineDash([3, 2], count: 2, phase: 0)
        NSColor.systemRed.setStroke()
        line.stroke()
    }

    /// A drop's place: a line where the new layer would go -- above the
    /// row -- and one at the frame it would start.
    private func drawDropMark(_ area: CGRect) {
        guard let d = dropAt else { return }
        NSColor.controlAccentColor.setFill()
        let y = d.row.map { rowTop($0) } ?? rowTop(0)
        CGRect(x: area.minX, y: y - 1, width: area.width, height: 2).fill()
        let dx = x(Double(d.frame))
        CGRect(x: dx - 1, y: area.minY, width: 2, height: area.height)
            .fill()
    }

    private func drawRuler(_ r: CGRect) {
        Self.chrome.setFill()
        r.fill()
        NSGraphicsContext.saveGraphicsState()
        NSBezierPath(rect: r).addClip()
        let endX = x(Double(model.frames))
        if endX < r.maxX {
            NSColor.labelColor.withAlphaComponent(0.06).setFill()
            CGRect(x: max(r.minX, endX), y: r.minY,
                   width: r.maxX - max(r.minX, endX), height: r.height)
                .fill()
        }
        let (major, minor) = tickSteps()
        let first = max(0, Int(frame(at: r.minX)) / minor * minor)
        let last = Int(frame(at: r.maxX)) + minor
        let font = NSFont.monospacedDigitSystemFont(ofSize: 9.5,
                                                    weight: .regular)
        NSColor.secondaryLabelColor.setFill()
        var f = first
        while f <= last {
            let fx = x(Double(f)).rounded() + 0.5
            let isMajor = f % major == 0
            let len: CGFloat = isMajor ? 9 : 4
            CGRect(x: fx - 0.5, y: r.maxY - len, width: 1, height: len)
                .fill()
            if isMajor {
                let label = model.paged ? String(f + 1)
                                        : model.rate.timecode(f)
                let s = NSAttributedString(string: label, attributes: [
                    .font: font,
                    .foregroundColor: NSColor.secondaryLabelColor,
                ])
                // After its tick, over its frame's cell: a time, a page's
                // number (the player's line is in the cell's middle).
                s.draw(at: CGPoint(x: fx + 3, y: r.minY + 3))
            }
            f += minor
        }
        NSGraphicsContext.restoreGraphicsState()
    }

    /// The ruler's labelled step and its small one, in frames: a label at
    /// least 90 points from the next (a millisecond's 100).
    private func tickSteps() -> (Int, Int) {
        if model.paged {
            let every = max(1, Int((40 / scale).rounded(.up)))
            return (every, every)
        }
        let fps = model.rate.fps
        let room: CGFloat = model.rate.isMilliseconds ? 104 : 88
        let perSecond = max(1, Int(fps.rounded()))
        var steps: [Int] = []
        if model.rate.isMilliseconds {
            steps = [10, 20, 50, 100, 200, 500]
        } else {
            steps = [1, 2, 5, 10].filter { $0 < perSecond }
        }
        steps += [1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600]
            .map { $0 * perSecond }
        let major = steps.first { CGFloat($0) * scale >= room }
            ?? steps.last ?? perSecond
        let minor = major % 5 == 0 ? major / 5
            : major % 2 == 0 ? major / 2 : major
        return (major, max(1, minor))
    }

    /// The player's line through the middle of the frame it is at (the
    /// page shown) -- a cell, tinted through every row once it is wide
    /// enough to be seen.
    private func drawPlayhead(height h: CGFloat) {
        let px = mid(model.playhead).rounded() + 0.5
        guard px >= nameWidth, px <= bounds.width else { return }
        if model.paged || scale >= 4 {
            NSColor.systemRed.withAlphaComponent(0.06).setFill()
            CGRect(x: x(Double(model.playhead)), y: Self.rulerHeight,
                   width: scale, height: h - Self.rulerHeight).fill()
        }
        NSColor.systemRed.setFill()
        CGRect(x: px - 0.75, y: 4, width: 1.5, height: h - 4).fill()
        let head = NSBezierPath()
        head.move(to: CGPoint(x: px - 5, y: 2))
        head.line(to: CGPoint(x: px + 5, y: 2))
        head.line(to: CGPoint(x: px + 5, y: 9))
        head.line(to: CGPoint(x: px, y: 14))
        head.line(to: CGPoint(x: px - 5, y: 9))
        head.close()
        head.fill()
    }

    private func drawNames(_ area: CGRect) {
        Self.chrome.setFill()
        area.fill()
        NSGraphicsContext.saveGraphicsState()
        NSBezierPath(rect: area).addClip()
        for k in lanesShown(area) {
            let rows = laneRows(k)
            if rows.count > 1 {
                drawTrackHeader(rows, area)
                continue
            }
            let i = rows.lowerBound
            let r = model.rows[i]
            let top = rowTop(i)
            let rr = CGRect(x: 0, y: top, width: area.width,
                            height: Self.rowHeight)
            guard rr.intersects(area) else { continue }
            if r.id == model.selected || model.chosen.contains(r.id) {
                NSColor.controlAccentColor.withAlphaComponent(0.16).setFill()
                rr.fill()
            } else if r.isFolder {
                NSColor.labelColor.withAlphaComponent(0.05).setFill()
                rr.fill()
            }
            // Found by the title bar's search: lit, the current brighter.
            if model.found.contains(r.id) {
                NSColor.findHighlightColor.withAlphaComponent(
                    r.id == model.foundCurrent ? 0.85 : 0.3).setFill()
                rr.insetBy(dx: 1, dy: 1).fill()
            }
            if case .reorder(let from, _, _, true)? = drag, from == i {
                NSColor.labelColor.withAlphaComponent(0.08).setFill()
                rr.fill()
            }
            // On the current match's bright highlight, dark glyphs, as
            // the system's find draws them -- in either appearance.
            let lit = r.id == model.foundCurrent
            // (Dynamic colours never compare equal: each says its
            // black's strength.)
            let ink = { (c: NSColor, dark: CGFloat) -> NSColor in
                lit ? NSColor.black.withAlphaComponent(dark) : c
            }
            let tint: NSColor = r.visible
                ? ink(.secondaryLabelColor, 0.55)
                : ink(.tertiaryLabelColor, 0.3)
            // Shown or hidden, as the Layers section's eye (a folder's:
            // all of its layers).
            if let eye = Self.image(r.visible ? "eye" : "eye.slash",
                                    r.visible ? ink(.labelColor, 0.85)
                                        : ink(.tertiaryLabelColor, 0.3)) {
                Self.draw(eye, centredIn: Self.eyeRect(top: top))
            }
            var x = Self.iconX + CGFloat(r.depth) * Self.indent
            if r.foldable {
                if let fold = Self.image(r.folded ? "chevron.right"
                                                  : "chevron.down",
                                         ink(.secondaryLabelColor, 0.55)) {
                    Self.draw(fold, centredIn: Self.foldRect(
                        top: top, depth: r.isFolder ? 0 : r.depth))
                }
                x += 12
            } else if r.level != nil {
                // An object without children: its name where its
                // siblings' with children are.
                x += 12
            }
            // A mask: its own sign -- the transport's, Photoshop's: a
            // rectangle with a round hole -- where what it shows would be.
            let sign = CGRect(x: x, y: top, width: 14, height: Self.rowHeight)
            if r.mask {
                let box = CGRect(x: sign.midX - 6, y: sign.midY - 4.5,
                                 width: 12, height: 9)
                let glyph = NSBezierPath(roundedRect: box, xRadius: 1.5,
                                         yRadius: 1.5)
                glyph.append(NSBezierPath(ovalIn: box.insetBy(dx: 3.25,
                                                              dy: 1.75)))
                glyph.windingRule = .evenOdd
                tint.setFill()
                glyph.fill()
            } else if let img = r.glyph.flatMap({ Self.image($0, tint) })
                        ?? Self.symbol(r.kind, tint) {
                Self.draw(img, centredIn: sign)
            }
            // A layer's lock, at the header's end: shut while it is
            // locked, faintly open while it is not.
            if !r.isFolder, r.kind != .object,
               let lock = Self.image(r.locked ? "lock.fill" : "lock.open",
                                     r.locked ? ink(.labelColor, 0.85)
                                         : ink(.tertiaryLabelColor, 0.3)) {
                Self.draw(lock, centredIn: lockRect(top: top))
            }
            let s = NSAttributedString(string: r.title, attributes: [
                .font: NSFont.systemFont(ofSize: 10.5,
                                         weight: r.isFolder ? .semibold
                                                            : .regular),
                .foregroundColor: r.visible ? ink(.labelColor, 0.85)
                                            : ink(.secondaryLabelColor, 0.55),
            ])
            // Being named: its field is there instead.
            if r.id != naming {
                s.draw(with: CGRect(x: x + 17, y: top + 4.5,
                                    width: area.width - x - 17
                                        - Self.divider - 4
                                        - (r.isFolder ? 0 : Self.lockWidth),
                                    height: 14),
                       options: [.usesLineFragmentOrigin,
                                 .truncatesLastVisibleLine])
            }
            NSColor.labelColor.withAlphaComponent(0.08).setFill()
            CGRect(x: 0, y: rr.maxY - 0.5, width: area.width, height: 0.5)
                .fill()
            if r.separator { drawSeparatorMark(rr) }
        }
        NSGraphicsContext.restoreGraphicsState()
    }

    /// A track of several layers' header, in the track view: an eye and
    /// a lock for them all, its layers' names in the order they play.
    private func drawTrackHeader(_ rows: Range<Int>, _ area: CGRect) {
        let top = rowTop(rows.lowerBound)
        let rr = CGRect(x: 0, y: top, width: area.width,
                        height: Self.rowHeight)
        guard rr.intersects(area) else { return }
        let members = rows.map { model.rows[$0] }
        if members.contains(where: { $0.id == model.selected
            || model.chosen.contains($0.id) }) {
            NSColor.controlAccentColor.withAlphaComponent(0.16).setFill()
            rr.fill()
        }
        let visible = members.contains(where: \.visible)
        let locked = members.allSatisfy(\.locked)
        if let eye = Self.image(visible ? "eye" : "eye.slash",
                                visible ? .labelColor : .tertiaryLabelColor) {
            Self.draw(eye, centredIn: Self.eyeRect(top: top))
        }
        let x = Self.iconX
            + CGFloat(members.first?.depth ?? 0) * Self.indent
        let tint: NSColor = visible ? .secondaryLabelColor
                                    : .tertiaryLabelColor
        let kinds = Set(members.map(\.kind))
        if let img = kinds.count == 1
            ? Self.symbol(members[0].kind, tint)
            : Self.image("rectangle.split.3x1", tint) {
            Self.draw(img, centredIn: CGRect(x: x, y: top, width: 14,
                                             height: Self.rowHeight))
        }
        if let lock = Self.image(locked ? "lock.fill" : "lock.open",
                                 locked ? .labelColor : .tertiaryLabelColor) {
            Self.draw(lock, centredIn: lockRect(top: top))
        }
        let names = members.sorted { $0.start < $1.start }.map(\.title)
        NSAttributedString(string: names.joined(separator: " · "),
                           attributes: [
            .font: NSFont.systemFont(ofSize: 10.5),
            .foregroundColor: visible ? NSColor.labelColor
                                      : NSColor.secondaryLabelColor,
        ]).draw(with: CGRect(x: x + 17, y: top + 4.5,
                             width: area.width - x - 17 - Self.divider - 4
                                 - Self.lockWidth,
                             height: 14),
                options: [.usesLineFragmentOrigin,
                          .truncatesLastVisibleLine])
        NSColor.labelColor.withAlphaComponent(0.08).setFill()
        CGRect(x: 0, y: rr.maxY - 0.5, width: area.width, height: 0.5)
            .fill()
        if members.last?.separator == true { drawSeparatorMark(rr) }
    }

    /// A track separator's mark: a firm line along its header's foot, the
    /// edge it keeps from the track below.
    private func drawSeparatorMark(_ rr: CGRect) {
        NSColor.labelColor.withAlphaComponent(0.45).setFill()
        CGRect(x: 2, y: rr.maxY - 1.5,
               width: nameWidth - Self.divider - 4, height: 1.5).fill()
    }

    /// The headers' columns: the eye, a folder's fold, what a row is
    /// (set in under a folder).
    private static let iconX: CGFloat = 20
    static let indent: CGFloat = 12

    /// A row's eye: where a click shows or hides its layer (a folder's).
    private static func eyeRect(top: CGFloat) -> CGRect {
        CGRect(x: 3, y: top, width: 16, height: rowHeight)
    }

    /// A layer's lock: where a click locks or unlocks it, at the end of
    /// its header.
    private static let lockWidth: CGFloat = 18
    private func lockRect(top: CGFloat) -> CGRect {
        CGRect(x: nameWidth - Self.divider - Self.lockWidth - 1, y: top,
               width: Self.lockWidth, height: Self.rowHeight)
    }

    /// A folder's fold: where a click folds it shut or opens it.
    private static func foldRect(top: CGFloat, depth: Int = 0) -> CGRect {
        CGRect(x: iconX + CGFloat(depth) * indent, y: top, width: 12,
               height: rowHeight)
    }

    private static func image(_ name: String, _ tint: NSColor) -> NSImage? {
        let cfg = NSImage.SymbolConfiguration(pointSize: 9, weight: .medium)
            .applying(.init(paletteColors: [tint]))
        return NSImage(systemSymbolName: name, accessibilityDescription: nil)?
            .withSymbolConfiguration(cfg)
    }

    private static func draw(_ img: NSImage, centredIn r: CGRect) {
        let sz = img.size
        img.draw(in: CGRect(x: r.midX - sz.width / 2,
                            y: r.midY - sz.height / 2,
                            width: sz.width, height: sz.height))
    }

    private static func symbol(_ k: TimelineRow.Kind,
                               _ tint: NSColor) -> NSImage? {
        let name = switch k {
        case .clip: "film"
        case .sound: "waveform"
        case .picture: "photo"
        case .markup: "pencil.tip"
        case .composition: "rectangle.stack"
        case .still: "photo.stack"
        case .blank: "square.dashed"
        case .folder: "folder"
        case .object: "cube"
        }
        return image(name, tint)
    }

    // MARK: Moving headers

    /// A header dragged to `spot`: the layers it moves (a folder's, all
    /// of them), the layer they go right above (nil: the bottom), the
    /// folder they go in -- or nil where it would not move.
    private func place(moving i: Int, to spot: Spot)
        -> (ids: [String], above: String?, folder: String)? {
        let rows = model.rows
        guard rows.indices.contains(i) else { return nil }
        let mv = rows[i]
        let ids = mv.isFolder ? mv.members : [mv.id]
        // The layer topmost under a row: a folder's, its top one.
        let anchor = { (r: TimelineRow) -> String? in
            r.isFolder ? r.members.last : r.id
        }
        switch spot {
        case .into(let h):
            // A layer into a folder, on top; not a folder into another.
            guard !mv.isFolder, rows.indices.contains(h),
                  let f = rows[h].folder, mv.folder != f else { return nil }
            return (ids, anchor(rows[h]), f)
        case .gap(let g):
            // Not next to itself (a folder: not within its own rows).
            if g == i || g == i + 1 { return nil }
            if mv.isFolder, (i + 1..<min(rows.count, i + 1
                    + (mv.folded ? 0 : mv.members.count))).contains(g) {
                return nil
            }
            let below = g < rows.count ? rows[g] : nil
            let above = g > 0 ? rows[g - 1] : nil
            var to = below.flatMap(anchor)
            // Between a folder's header (open) or one of its layers and
            // one of its layers: in it.
            var folder = ""
            if let a = above, let f = a.folder, !(a.isFolder && a.folded),
               let b = below, !b.isFolder, b.folder == f {
                folder = f
            }
            if mv.isFolder {
                // A folder goes between others, never into one: above the
                // one it was dropped in.
                if !folder.isEmpty, folder != mv.folder,
                   let h = rows.first(where: { $0.isFolder
                       && $0.folder == folder }) {
                    to = h.members.last
                }
                folder = mv.folder ?? ""
            }
            return (ids, to, folder)
        }
    }

    // MARK: Snapping

    /// What an end snaps to: the other rows' events -- their beats and
    /// bookmarks too -- the timeline's start and end, the player's line.
    /// `ownMoments`: row `i`'s own beats and bookmarks as well (a cut, a
    /// key put on its own beat or line).
    private func snapTargets(excluding i: Int?,
                             ownMoments: Bool = false) -> [Int] {
        var t: Set<Int> = [0, model.frames, model.playhead]
        for (j, r) in model.rows.enumerated() where !r.isFolder {
            if j == i {
                if ownMoments { t.formUnion(r.moments) }
                continue
            }
            t.insert(r.start)
            if let e = r.end { t.insert(e) }
            t.formUnion(r.keys)
            t.formUnion(r.moments)
        }
        return Array(t)
    }

    /// The frame at `x`, snapped to an event within reach.
    private func snapped(_ x: CGFloat, excluding i: Int? = nil) -> Int {
        let f = frame(at: x)
        let reach = Double(Self.snap / scale)
        if let t = snapTargets(excluding: i)
            .min(by: { abs(Double($0) - f) < abs(Double($1) - f) }),
           abs(Double(t) - f) <= reach {
            return t
        }
        return Int(f.rounded())
    }

    /// Where the scissors cut: the frame edge nearest the pointer, or an
    /// event (the player's line, a beat or a bookmark -- its own too)
    /// within reach.
    private func cutFrame(_ x: CGFloat, row i: Int) -> Int {
        let f = frame(at: x)
        let reach = Double(Self.snap / scale)
        if let t = snapTargets(excluding: i, ownMoments: true)
            .min(by: { abs(Double($0) - f) < abs(Double($1) - f) }),
           abs(Double(t) - f) <= reach {
            return t
        }
        return Int(f.rounded())
    }

    /// Where a row's block ends: its end, or the timeline's for one that
    /// runs on.
    private func end(of r: TimelineRow) -> Int {
        r.end ?? max(model.frames, r.start + 1)
    }

    /// Over a timed block's left or right edge -- its first or last few
    /// points, or just past it: where a press drags its marks. true the
    /// left edge, false the right, nil neither.
    private func atTrimEdge(_ i: Int, _ p: CGPoint) -> Bool? {
        guard model.rows.indices.contains(i), model.rows[i].trimmable,
              let b = block(i), p.y >= b.minY, p.y <= b.maxY else {
            return nil
        }
        let reach = min(5, b.width / 3)
        if p.x >= b.minX - 4, p.x <= b.minX + reach { return true }
        if p.x >= b.maxX - reach, p.x <= b.maxX + 4 { return false }
        return nil
    }

    /// Over a still's block's right end -- its last few points, or just
    /// past it: where a press stretches it.
    private func atStretchEnd(_ i: Int, _ p: CGPoint) -> Bool {
        guard model.rows.indices.contains(i), model.rows[i].stretchable,
              let b = block(i), p.y >= b.minY, p.y <= b.maxY else {
            return false
        }
        return p.x >= b.maxX - min(5, b.width / 3) && p.x <= b.maxX + 4
    }

    /// The key whose dot is under `p` -- shown as a dot, it is dragged
    /// along its block -- the nearest: its row and frame.
    private func keyHit(_ p: CGPoint) -> (row: Int, frame: Int)? {
        guard scale >= Self.keyDot, p.x >= nameWidth,
              let i = row(at: p.y, x: p.x), let b = block(i),
              abs(p.y - keyY(b)) <= 6 else { return nil }
        let r = model.rows[i]
        var best: (d: CGFloat, k: Int)?
        for k in r.movable where k >= r.start && k < end(of: r) {
            let kx = min(max(mid(k), b.minX + 4), b.maxX - 4)
            let d = abs(kx - p.x)
            if d <= 5, d < (best?.d ?? .infinity) { best = (d, k) }
        }
        return best.map { (i, $0.k) }
    }

    /// Where a key may go: between the keys either side of it, on its
    /// layer's frames (a still's pages).
    private func keyRange(_ i: Int, _ k: Int) -> ClosedRange<Int> {
        let r = model.rows[i]
        let lo = max(r.start, (r.movable.filter { $0 < k }.max() ?? -1) + 1)
        let hi = min(end(of: r) - 1,
                     (r.movable.filter { $0 > k }.min() ?? .max) - 1)
        return lo...max(lo, hi)
    }

    /// A row dragged by `dx` points: its start, its start or end -- or
    /// one of its own beats or bookmarks -- snapped to an event within
    /// reach (a beat of another: a clip's beat laid on the music's; a line
    /// spoken on a scene's start) -- never before the timeline's start.
    private func slideStart(_ i: Int, dx: CGFloat) -> Int {
        let r = model.rows[i]
        let s = Double(r.start) + Double(dx / scale)
        let len = r.end.map { Double($0 - r.start) }
        let reach = Double(Self.snap / scale)
        let targets = snapTargets(excluding: i).sorted()
        var best: (d: Double, to: Double)?
        // What lies `at` (start + `by` frames) snaps to its nearest
        // target: the start that puts it there.
        func near(_ by: Double) {
            let at = s + by
            var lo = 0, hi = targets.count
            while lo < hi {
                let m = (lo + hi) / 2
                if Double(targets[m]) < at { lo = m + 1 } else { hi = m }
            }
            for k in [lo - 1, lo] where targets.indices.contains(k) {
                let tt = Double(targets[k])
                let d = abs(tt - at)
                if d <= reach, d < (best?.d ?? .infinity) {
                    best = (d, tt - by)
                }
            }
        }
        near(0)
        if let len { near(len) }
        for b in r.moments { near(Double(b - r.start)) }
        return max(0, Int((best?.to ?? s).rounded()))
    }

    // MARK: Pointer

    override func mouseDown(with e: NSEvent) {
        window?.makeFirstResponder(self)
        let p = convert(e.locationInWindow, from: nil)
        if Self.tracing {
            print("snapshot: timeline-down \(Int(p.x)),\(Int(p.y)) row=\(row(at: p.y, x: p.x).map(String.init) ?? "-")")
        }
        // The headers' column's edge: dragged, longer names or more time.
        if atSplit(p) {
            drag = .split(downX: p.x, from: nameWidth)
            NSCursor.resizeLeftRight.set()
            return
        }
        if p.y < Self.rulerHeight {
            if p.x >= nameWidth {
                drag = .scrub
                scrubX = p.x
                scrub(p.x)
            }
            return
        }
        let i = row(at: p.y, x: p.x)
        if p.x < nameWidth {
            guard let i else { return }
            let lanes = laneRows(lane(i))
            if lanes.count > 1 {
                trackHeaderDown(lanes, at: p)
                return
            }
            let r = model.rows[i]
            // The eye shows or hides it (a folder's, all its layers); a
            // folder's fold folds it; elsewhere a press selects a layer
            // (⌘ or ⇧: in or out of the selection), and a drag moves it --
            // a folder with its layers -- up or down the stack.
            // Read-only: selected and folded, nothing more.
            let foldHit = r.foldable && Self.foldRect(
                top: rowTop(i), depth: r.isFolder ? 0 : r.depth).contains(p)
            // A 3-D composition's objects: folded, shown or hidden,
            // selected (⌘ or ⇧: in or out of the selection).
            if model.scene {
                if foldHit {
                    actions.toggleFolded(r.foldID)
                } else if !model.readOnly,
                          Self.eyeRect(top: rowTop(i)).contains(p) {
                    actions.toggleVisible(r.id)
                } else if e.modifierFlags.contains(.command)
                            || e.modifierFlags.contains(.shift) {
                    actions.extendSelection(r.id)
                } else {
                    actions.select(r.id)
                }
                return
            }
            if model.readOnly {
                if foldHit {
                    actions.toggleFolded(r.foldID)
                } else if let id = r.layer {
                    actions.select(id)
                }
                return
            }
            if Self.eyeRect(top: rowTop(i)).contains(p) {
                if let f = r.folder, r.isFolder {
                    actions.toggleFolderVisible(f)
                } else {
                    actions.toggleVisible(r.id)
                }
                return
            }
            if foldHit {
                actions.toggleFolded(r.foldID)
                return
            }
            if !r.isFolder, lockRect(top: rowTop(i)).contains(p) {
                actions.toggleLocked(r.id)
                return
            }
            let mods = e.modifierFlags
            // A double-click on its name names it, as in the Layers
            // section (AppKit's click count: the second click of two).
            if e.clickCount == 2, !mods.contains(.command),
               !mods.contains(.shift) {
                beginNaming(i)
                return
            }
            if let id = r.layer {
                if mods.contains(.command) || mods.contains(.shift) {
                    actions.extendSelection(id)
                    return
                }
                actions.select(id)
            }
            // Up and down the stack in the layer view; the track view's
            // places are its tracks, not the rows'.
            if model.lanes == nil {
                drag = .reorder(row: i, downY: p.y, spot: .gap(i),
                                moving: false)
            }
            return
        }
        // A transition's arrow: its ways, in a menu.
        if !model.readOnly, let n = transition(at: p),
           let m = transitionMenu(n) {
            m.popUp(positioning: nil, at: p, in: self)
            return
        }
        // ⌘ held over an overlap the selected layer has with another: a
        // transition between them -- a cross dissolve to start.
        if !model.cutting, !model.readOnly,
           let o = overlap(at: p, held: e.modifierFlags.contains(.command)) {
            actions.setTransition(o.from, o.to, "dissolve")
            return
        }
        guard let i else {
            drag = .scrub
            scrub(p.x)
            return
        }
        let r = model.rows[i]
        if r.isFolder {
            drag = .scrub
            scrub(p.x)
            return
        }
        // A locked layer -- or every one, read-only: selected, the
        // player where it was pressed -- nothing of it moves.
        if r.locked || model.readOnly {
            actions.select(r.id)
            drag = .scrub
            scrub(p.x)
            return
        }
        // A key's dot: dragged, the key moves along its block.
        if !model.cutting, let k = keyHit(p) {
            actions.select(r.id)
            drag = .key(row: k.row, from: k.frame, to: k.frame, downX: p.x,
                        range: keyRange(k.row, k.frame))
            NSCursor.resizeLeftRight.set()
            needsDisplay = true
            return
        }
        // A timed block's edge: dragged, its marks move.
        if !model.cutting, let left = atTrimEdge(i, p) {
            actions.select(r.id)
            drag = left ? .trimIn(row: i, to: r.start)
                        : .trimOut(row: i, to: end(of: r))
            NSCursor.resizeLeftRight.set()
            return
        }
        // A still's block's end: dragged, it stretches the still.
        if !model.cutting, atStretchEnd(i, p) {
            actions.select(r.id)
            drag = .stretch(row: i, end: end(of: r))
            NSCursor.resizeLeftRight.set()
            return
        }
        if let b = block(i), b.contains(p) {
            actions.select(r.id)
            if model.cutting {
                if r.cuttable {
                    actions.cut(r.id, cutFrame(p.x, row: i))
                } else {
                    NSSound.beep()
                }
                return
            }
            drag = .slide(row: i, downX: p.x, to: r.start)
            NSCursor.closedHand.set()
        } else {
            actions.select(r.id)
            drag = .scrub
            scrub(p.x)
        }
    }

    /// A press on the header of a track of several layers (the track
    /// view's): its eye shows or hides them all, its lock locks or
    /// unlocks them all, each one command; elsewhere it selects the layer
    /// at the player's line, else the top one. Its layers are moved up or
    /// down the stack, and named, in the layer view.
    private func trackHeaderDown(_ rows: Range<Int>, at p: CGPoint) {
        let members = rows.map { model.rows[$0] }
        let top = rowTop(rows.lowerBound)
        let ids = members.map(\.id)
        if !model.readOnly, Self.eyeRect(top: top).contains(p) {
            actions.setVisible(ids, !members.contains(where: \.visible))
            return
        }
        if !model.readOnly, lockRect(top: top).contains(p) {
            actions.setLocked(ids, !members.allSatisfy(\.locked))
            return
        }
        if let i = row(at: p.y) { actions.select(model.rows[i].id) }
    }

    override func mouseDragged(with e: NSEvent) {
        let p = convert(e.locationInWindow, from: nil)
        switch drag {
        case .split(let downX, let from)?:
            actions.setNameWidth(from + p.x - downX)
            NSCursor.resizeLeftRight.set()
        case .scrub?:
            scrubX = p.x
            scrub(p.x)
            // At the tracks' left or right edge, or past it: they scroll,
            // the player's line kept in sight there.
            if scrubScroll(p.x) != 0, scrubTimer == nil {
                startScrubScroll()
            }
        case .slide(let i, let downX, _)?:
            drag = .slide(row: i, downX: downX,
                          to: slideStart(i, dx: p.x - downX))
            needsDisplay = true
        case .trimIn(let i, _)?:
            // Snapped; held to its content and a frame before its end.
            let r = model.rows[i]
            let to = snapped(p.x, excluding: i)
            drag = .trimIn(row: i, to: min(max(to, r.earliest),
                                           end(of: r) - 1))
            needsDisplay = true
        case .trimOut(let i, _)?:
            let r = model.rows[i]
            var to = max(r.start + 1, snapped(p.x, excluding: i))
            if let most = r.latest { to = min(to, most) }
            drag = .trimOut(row: i, to: to)
            needsDisplay = true
        case .stretch(let i, _)?:
            // Snapping to an event within reach; a frame at least; a
            // still's page within its pages.
            var to = max(model.rows[i].start + 1, snapped(p.x, excluding: i))
            if model.paged { to = min(to, model.frames) }
            drag = .stretch(row: i, end: to)
            needsDisplay = true
        case .key(let i, let from, _, let downX, let range)?:
            // As far as the pointer has gone, snapped to an event within
            // reach -- the player's line, another layer's key -- between
            // its neighbours.
            let want = Double(from) + Double((p.x - downX) / scale)
            var to = Int(want.rounded())
            if let t = snapTargets(excluding: i, ownMoments: true)
                .filter(range.contains)
                .min(by: { abs(Double($0) - want) < abs(Double($1) - want) }),
               abs(Double(t) - want) <= Double(Self.snap / scale) {
                to = t
            }
            to = min(max(to, range.lowerBound), range.upperBound)
            drag = .key(row: i, from: from, to: to, downX: downX,
                        range: range)
            needsDisplay = true
        case .reorder(let i, let downY, _, let moving)?:
            guard moving || abs(p.y - downY) > 3 else { return }
            reorderY = p.y
            reorder(i, downY: downY)
            NSCursor.closedHand.set()
            // At the rows' top or bottom, or past it: they scroll.
            if reorderScroll(p.y) != 0, reorderTimer == nil {
                startReorderScroll()
            }
        case nil:
            break
        }
    }

    /// Where a header being dragged would go, the pointer at
    /// `reorderY`: over a folder's header's middle, a layer goes into it;
    /// else into the gap between rows nearest the pointer -- held to the
    /// rows shown, so past the top or bottom it is the edge's gap while
    /// the rows scroll under it.
    private func reorder(_ i: Int, downY: CGFloat) {
        let y = min(max(reorderY, Self.rulerHeight),
                    max(Self.rulerHeight, bounds.height - 1))
        let at = (y - Self.rulerHeight + scrollY) / Self.rowHeight
        let r = Int(at.rounded(.down))
        let frac = at - at.rounded(.down)
        let spot: Spot
        if model.rows.indices.contains(r), model.rows[r].isFolder,
           !model.rows[i].isFolder, frac > 0.3, frac < 0.7 {
            spot = .into(r)
        } else {
            spot = .gap(min(max(0, Int(at.rounded())), model.rows.count))
        }
        drag = .reorder(row: i, downY: downY, spot: spot, moving: true)
        needsDisplay = true
    }

    /// The pointer's last height in a header's drag.
    private var reorderY: CGFloat = 0
    private var reorderTimer: Timer?

    /// Points a tick the rows scroll for a header dragged to `y`: within
    /// a band at the top or bottom of the rows shown, or past it, faster
    /// the further out; 0 elsewhere, or with nothing more that way.
    private func reorderScroll(_ y: CGFloat) -> CGFloat {
        let band = Self.rowHeight * 0.75
        let top = Self.rulerHeight + band
        let bottom = bounds.height - band
        let speed = { (out: CGFloat) in min(32, 2 + out / 3) }
        if y < top, scrollY > 0 { return -speed(top - y) }
        if y > bottom, scrollY < maxScrollY { return speed(y - bottom) }
        return 0
    }

    /// The rows scrolled while a header is held at their edge: AppKit
    /// sends no drag while the pointer stands still, so a timer moves
    /// them -- and the gap it would go into with them -- until the
    /// pointer comes back in, the end is reached or it is let go.
    private func startReorderScroll() {
        let t = Timer(timeInterval: 1.0 / 60, repeats: true) {
            [weak self] _ in
            MainActor.assumeIsolated { self?.reorderTick() }
        }
        RunLoop.main.add(t, forMode: .common)
        reorderTimer = t
    }

    private func reorderTick() {
        guard case .reorder(let i, let downY, _, true)? = drag else {
            stopReorderScroll()
            return
        }
        let d = reorderScroll(reorderY)
        guard d != 0 else {
            stopReorderScroll()
            return
        }
        scrollY += d
        clampScroll()
        reorder(i, downY: downY)
    }

    private func stopReorderScroll() {
        reorderTimer?.invalidate()
        reorderTimer = nil
    }

    /// Where the rows are scrolled, of how far they go (the hooks').
    var scrollSummary: String {
        "\(Int(scrollY))/\(Int(maxScrollY))"
    }

    /// The pointer's last place across in a drag of the player's line.
    private var scrubX: CGFloat = 0
    private var scrubTimer: Timer?

    /// Points a tick the tracks scroll for the player's line dragged to
    /// `x`: within a band at their left or right edge, or past it, faster
    /// the further out -- left while the start is not in sight, right
    /// while the end is not; 0 elsewhere.
    private func scrubScroll(_ x: CGFloat) -> CGFloat {
        let band: CGFloat = 16
        let left = nameWidth + band
        let right = bounds.width - band
        let speed = { (out: CGFloat) in min(40, 2 + out / 3) }
        let endShown = self.x(Double(model.frames)) <= bounds.width
        if x < left, scrollX > 0 { return -speed(left - x) }
        if x > right, !endShown, scrollX < maxScrollX {
            return speed(x - right)
        }
        return 0
    }

    /// The tracks scrolled while the player's line is held at their
    /// edge: AppKit sends no drag while the pointer stands still, so a
    /// timer moves them -- and the line with them, to the frame at the
    /// edge -- until the pointer comes back in, the start or the end
    /// comes into sight, or it is let go.
    private func startScrubScroll() {
        let t = Timer(timeInterval: 1.0 / 60, repeats: true) {
            [weak self] _ in
            MainActor.assumeIsolated { self?.scrubTick() }
        }
        RunLoop.main.add(t, forMode: .common)
        scrubTimer = t
    }

    private func scrubTick() {
        guard case .scrub? = drag else {
            stopScrubScroll()
            return
        }
        let d = scrubScroll(scrubX)
        guard d != 0 else {
            stopScrubScroll()
            return
        }
        scrollX += d
        clampScroll()
        scrub(scrubX)
        needsDisplay = true
    }

    private func stopScrubScroll() {
        scrubTimer?.invalidate()
        scrubTimer = nil
    }

    /// Where the tracks are scrolled across, of how far they go (the
    /// hooks').
    var scrollXSummary: String {
        "\(Int(scrollX))/\(Int(maxScrollX))"
    }

    override func mouseUp(with e: NSEvent) {
        stopReorderScroll()
        stopScrubScroll()
        scrubbed = -1
        defer {
            drag = nil
            needsDisplay = true
            window?.invalidateCursorRects(for: self)
        }
        if case .slide(let i, _, let to)? = drag, i < model.rows.count,
           to != model.rows[i].start {
            actions.slide(model.rows[i].id, to)
        }
        if case .stretch(let i, let to)? = drag, i < model.rows.count,
           to != end(of: model.rows[i]) {
            actions.stretch(model.rows[i].id, to - model.rows[i].start)
        }
        if case .trimIn(let i, let to)? = drag, i < model.rows.count,
           to != model.rows[i].start {
            actions.trimEdge(model.rows[i].id, true, to)
        }
        if case .trimOut(let i, let to)? = drag, i < model.rows.count,
           to != end(of: model.rows[i]) {
            actions.trimEdge(model.rows[i].id, false, to)
        }
        if case .key(let i, let from, let to, _, _)? = drag,
           i < model.rows.count, to != from {
            let r = model.rows[i]
            actions.moveKey(r.id, from - r.start, to - r.start)
        }
        // A header dropped: its layers where it went, in a folder or out.
        if case .reorder(let i, _, let spot, true)? = drag,
           let to = place(moving: i, to: spot) {
            actions.place(to.ids, to.above, to.folder)
        }
    }

    /// A layer's menu, on its header or its row: a blank layer above it,
    /// shown or hidden, removed.
    override func menu(for event: NSEvent) -> NSMenu? {
        menu(at: convert(event.locationInWindow, from: nil))
    }

    /// For the snapshot hooks: the menu a right-click on row `i` opens --
    /// on its header, or its block's middle.
    func layerMenu(row i: Int, header: Bool) -> NSMenu? {
        guard model.rows.indices.contains(i) else { return nil }
        if header {
            return menu(at: CGPoint(x: 100,
                                    y: rowTop(i) + Self.rowHeight / 2))
        }
        guard let b = block(i) else { return nil }
        return menu(at: CGPoint(x: max(b.midX, nameWidth + 1),
                                y: b.midY))
    }

    private func menu(at p: CGPoint) -> NSMenu? {
        // Read-only: every item of it would change the project.
        if model.readOnly { return nil }
        if p.x >= nameWidth, p.y >= Self.rulerHeight,
           let n = transition(at: p) {
            return transitionMenu(n)
        }
        guard let i = row(at: p.y, x: p.x) else { return nil }
        let lanes = laneRows(lane(i))
        if p.x < nameWidth, lanes.count > 1 {
            return trackMenu(lanes)
        }
        let r = model.rows[i]
        let m = NSMenu()
        // A folder's: every layer of it shown or hidden; undone.
        if r.isFolder, let f = r.folder {
            m.addItem(Self.item(r.visible ? String(localized: "Hide Layers")
                                          : String(localized: "Show Layers")) {
                [weak self] in self?.actions.toggleFolderVisible(f)
            })
            m.addItem(Self.item(String(localized: "Ungroup")) {
                [weak self] in self?.actions.ungroup(f)
            })
            return m
        }
        // Several chosen with it: they go in a folder together.
        let several = model.chosen.count > 1 && model.chosen.contains(r.id)
        if !several { actions.select(r.id) }
        m.addItem(Self.item(several
                            ? String(localized: "Group Selected Layers")
                            : String(localized: "Put in a New Folder")) {
            [weak self] in self?.actions.group(r.id)
        })
        if let f = r.folder,
           let head = model.rows.first(where: { $0.isFolder
               && $0.folder == f }) {
            m.addItem(Self.item(String(localized: "Take Out of Its Folder")) {
                [weak self] in
                self?.actions.place([r.id], head.members.last, "")
            })
        }
        m.addItem(.separator())
        m.addItem(Self.item(String(localized: "Add Layer Above")) { [weak self] in
            self?.actions.addLayer(r.id)
        })
        if r.kind != .blank {
            m.addItem(Self.item(String(localized: "Duplicate Layer")) {
                [weak self] in self?.actions.duplicateLayer(r.id)
            })
        }
        m.addItem(Self.item(r.visible ? String(localized: "Hide Layer")
                                      : String(localized: "Show Layer")) {
            [weak self] in self?.actions.toggleVisible(r.id)
        })
        m.addItem(Self.item(r.locked ? String(localized: "Unlock Layer")
                                     : String(localized: "Lock Layer")) {
            [weak self] in self?.actions.toggleLocked(r.id)
        })
        m.addItem(separatorItem(r))
        // The Layers section's: up and down the stack, the mask, a
        // composition decomposed, two merged, a still's pages.
        m.addItem(.separator())
        m.addItem(Self.item(String(localized: "Move Up")) { [weak self] in
            self?.actions.moveLayer(r.id, 1)
        })
        m.addItem(Self.item(String(localized: "Move Down")) { [weak self] in
            self?.actions.moveLayer(r.id, -1)
        })
        if !r.bottom {
            let mask = Self.item(r.mask
                ? String(localized: "Release Mask")
                : String(localized: "Use as Mask of Layer Below")) {
                [weak self] in self?.actions.setMask(r.id, !r.mask)
            }
            mask.isEnabled = !r.locked
            m.addItem(mask)
        }
        if r.composite {
            let d = Self.item(String(localized: "Decompose")) {
                [weak self] in self?.actions.decompose(r.id)
            }
            d.toolTip = String(localized: "Replace this layer by the composition's own layers, placed where it shows them")
            d.isEnabled = !r.locked
            m.addItem(d)
        }
        if model.chosen.count == 2, model.chosen.contains(r.id) {
            let merge = Self.item(String(localized: "Merge Selected Layers")) {
                [weak self] in self?.actions.merge()
            }
            merge.isEnabled = model.mergeable
            m.addItem(merge)
        }
        if model.paged {
            m.addItem(.separator())
            let page = String(model.page + 1)
            for (title, which) in [
                (String(localized: "Only on Page \(page)"),
                 AppModel.LayerPages.thisPage),
                (String(localized: "From Page \(page) On"), .fromHere),
                (String(localized: "On Every Page"), .every),
            ] {
                let it = Self.item(title) { [weak self] in
                    self?.actions.setPages(r.id, which)
                }
                it.isEnabled = !r.locked
                m.addItem(it)
            }
        }
        m.addItem(.separator())
        let remove = Self.item(String(localized: "Remove Layer")) {
            [weak self] in self?.actions.removeLayer(r.id)
        }
        remove.isEnabled = actions.canRemove(r.id)
        m.addItem(remove)
        return m
    }

    /// Track Separator, checked while `r` is one: in the track view it
    /// starts a track of its own, never laid in the track below it.
    private func separatorItem(_ r: TimelineRow) -> NSMenuItem {
        let it = Self.item(String(localized: "Track Separator")) {
            [weak self] in self?.actions.setSeparator(r.id, !r.separator)
        }
        it.state = r.separator ? .on : .off
        it.identifier = NSUserInterfaceItemIdentifier("separator")
        it.toolTip = String(localized: "In the track view, this layer starts a track of its own: it is not laid in the track below it, though the layers above it may join its track.")
        return it
    }

    /// A track of several layers' menu (on its header, in the track
    /// view): its layers shown or hidden, locked or unlocked, together;
    /// a blank layer above it; whether its bottom layer -- where it meets
    /// the track below -- is a track separator.
    private func trackMenu(_ rows: Range<Int>) -> NSMenu {
        let members = rows.map { model.rows[$0] }
        let ids = members.map(\.id)
        let shown = members.contains(where: \.visible)
        let locked = members.allSatisfy(\.locked)
        let m = NSMenu()
        m.addItem(Self.item(shown ? String(localized: "Hide Layers")
                                  : String(localized: "Show Layers")) {
            [weak self] in self?.actions.setVisible(ids, !shown)
        })
        m.addItem(Self.item(locked ? String(localized: "Unlock Layers")
                                   : String(localized: "Lock Layers")) {
            [weak self] in self?.actions.setLocked(ids, !locked)
        })
        if let bottom = members.last { m.addItem(separatorItem(bottom)) }
        m.addItem(.separator())
        if let top = members.first {
            m.addItem(Self.item(String(localized: "Add Layer Above")) {
                [weak self] in self?.actions.addLayer(top.id)
            })
        }
        return m
    }

    /// A menu item running `run`.
    private static func item(_ title: String,
                             _ run: @escaping @MainActor () -> Void)
        -> NSMenuItem {
        let it = NSMenuItem(title: title, action: #selector(MenuRun.go(_:)),
                            keyEquivalent: "")
        let target = MenuRun(run)
        it.target = target
        it.representedObject = target  // kept alive with the item
        return it
    }

    /// The player at the frame under `px` -- held to the tracks shown,
    /// so a pointer dragged past their edge leaves the line at the edge,
    /// in sight, while they scroll -- once a frame.
    private func scrub(_ px: CGFloat) {
        let last = max(0, model.frames - 1)
        let x = min(max(px, nameWidth), bounds.width - 1)
        let f = min(max(0, Int(frame(at: x).rounded(.down))), last)
        guard f != scrubbed || drag == nil else { return }
        scrubbed = f
        actions.seek(f)
    }
    /// The frame a drag of the line last asked for (not asked again).
    private var scrubbed = -1

    // MARK: Naming a header

    /// A row's name made a field, where it is drawn: its words selected.
    private func beginNaming(_ i: Int) {
        endNaming(commit: true)
        let r = model.rows[i]
        guard r.layer != nil || r.folder != nil else { return }
        let x = Self.iconX + CGFloat(r.depth) * Self.indent
            + (r.isFolder ? 12 : 0) + 14
        let f = NSTextField(string: r.title)
        f.font = .systemFont(ofSize: 10.5,
                             weight: r.isFolder ? .semibold : .regular)
        f.isBordered = true
        f.isBezeled = true
        f.bezelStyle = .roundedBezel
        capsuleShaped(f)
        f.drawsBackground = true
        f.focusRingType = .none
        f.cell?.isScrollable = true
        f.cell?.wraps = false
        f.delegate = self
        f.frame = CGRect(x: x, y: rowTop(i) + 2,
                         width: nameWidth - x - Self.divider - 2,
                         height: Self.rowHeight - 4)
        f.setAccessibilityLabel(String(localized: "Layer name"))
        addSubview(f)
        nameField = f
        naming = r.id
        needsDisplay = true
        // Its editing begun, the words selected (selectText ends any
        // editing under way: a makeFirstResponder before it was undone).
        f.selectText(nil)
    }

    /// The field gone: its name kept (Return, a click away) or not
    /// (Escape). A layer's emptied takes its default name back; a
    /// folder's is never empty.
    private func endNaming(commit: Bool) {
        guard let f = nameField, let id = naming else { return }
        nameField = nil
        naming = nil
        let text = f.stringValue.trimmingCharacters(in: .whitespaces)
        f.delegate = nil
        f.removeFromSuperview()
        needsDisplay = true
        if window?.firstResponder == nil
            || window?.firstResponder === window {
            window?.makeFirstResponder(self)
        }
        guard commit, let r = model.rows.first(where: { $0.id == id }),
              text != r.title else { return }
        if r.isFolder, let folder = r.folder {
            if !text.isEmpty { actions.renameFolder(folder, text) }
        } else if let layer = r.layer {
            actions.renameLayer(layer, text)
        }
    }

    /// Whether a header's name is being typed (the hooks).
    var isNaming: Bool { nameField != nil }

    override func scrollWheel(with e: NSEvent) {
        // The rows move: the name being typed is kept first.
        endNaming(commit: true)
        let mods = e.modifierFlags
        var dx = e.scrollingDeltaX, dy = e.scrollingDeltaY
        if !e.hasPreciseScrollingDeltas {
            dx *= 8
            dy *= 8
        }
        if mods.contains(.command) || mods.contains(.option) {
            let p = convert(e.locationInWindow, from: nil)
            zoom(by: exp(Double(dy) * 0.01), at: p.x)
            return
        }
        if mods.contains(.shift), dx == 0 {
            (dx, dy) = (dy, 0)
        }
        if abs(dx) >= abs(dy) || maxScrollY == 0 {
            scrollX -= abs(dx) >= abs(dy) ? dx : dy
        } else {
            scrollY -= dy
        }
        clampScroll()
        needsDisplay = true
    }

    override func magnify(with e: NSEvent) {
        let p = convert(e.locationInWindow, from: nil)
        zoom(by: 1 + Double(e.magnification), at: p.x)
    }

    private func zoom(by f: Double, at px: CGFloat) {
        let at = max(nameWidth, px)
        zoomAnchor = (frame(at: at), at)
        actions.zoom(model.zoom * f)
    }

    override func keyDown(with e: NSEvent) {
        // Escape puts the scissors away.
        if e.keyCode == 53, model.cutting {
            actions.stopCutting()
            return
        }
        super.keyDown(with: e)
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        trackingAreas.forEach(removeTrackingArea)
        addTrackingArea(NSTrackingArea(
            rect: .zero,
            options: [.mouseMoved, .mouseEnteredAndExited, .cursorUpdate,
                      .activeInKeyWindow, .inVisibleRect],
            owner: self))
    }

    override func mouseMoved(with e: NSEvent) {
        hover = convert(e.locationInWindow, from: nil)
        updateCursor()
        if model.cutting { needsDisplay = true }
    }

    override func mouseExited(with e: NSEvent) {
        hover = nil
        NSCursor.arrow.set()
        if model.cutting { needsDisplay = true }
    }

    override func cursorUpdate(with e: NSEvent) {
        hover = convert(e.locationInWindow, from: nil)
        updateCursor()
    }

    /// On the headers' column's edge: a few points either side of it.
    private func atSplit(_ p: CGPoint) -> Bool {
        abs(p.x - nameWidth) <= 3 && p.y >= 0
    }

    private func updateCursor() {
        if drag == nil, let h = hover, atSplit(h) {
            NSCursor.resizeLeftRight.set()
            return
        }
        // Over a locked layer's row: nothing to drag there.
        if drag == nil, let h = hover, h.x >= nameWidth,
           let i = row(at: h.y, x: h.x), model.rows[i].locked {
            NSCursor.arrow.set()
            return
        }
        if drag == nil, !model.cutting, let h = hover, keyHit(h) != nil {
            NSCursor.resizeLeftRight.set()
            return
        }
        if drag == nil, !model.cutting, let h = hover,
           let i = row(at: h.y, x: h.x), h.x >= nameWidth,
           atStretchEnd(i, h) || atTrimEdge(i, h) != nil {
            NSCursor.resizeLeftRight.set()
            return
        }
        guard drag == nil, let h = hover, let i = row(at: h.y, x: h.x),
              h.x >= nameWidth, let b = block(i), b.contains(h) else {
            NSCursor.arrow.set()
            return
        }
        if model.cutting {
            (model.rows[i].cuttable ? Self.scissors : .operationNotAllowed)
                .set()
        } else {
            NSCursor.openHand.set()
        }
    }

    private static let scissors: NSCursor = {
        let cfg = NSImage.SymbolConfiguration(pointSize: 16, weight: .medium)
            .applying(.init(paletteColors: [.labelColor]))
        guard let img = NSImage(systemSymbolName: "scissors",
                                accessibilityDescription: nil)?
            .withSymbolConfiguration(cfg) else { return .crosshair }
        return NSCursor(image: img, hotSpot: CGPoint(x: img.size.width / 2,
                                                     y: img.size.height / 2))
    }()

    // MARK: Drops

    private func carries(_ pb: NSPasteboard) -> Bool {
        PromptTextView.draggedAsset(pb) != nil
            || !PromptTextView.fileURLs(pb).isEmpty
    }

    /// A drop's place: above the row -- in the track view, above the
    /// track's topmost layer, so what is dropped goes on top of what the
    /// track holds (in it, where nothing there overlaps it) -- from the
    /// frame.
    private func place(of info: NSDraggingInfo) -> (row: Int?, frame: Int) {
        place(at: convert(info.draggingLocation, from: nil))
    }

    private func place(at p: CGPoint) -> (row: Int?, frame: Int) {
        (lane(at: p.y).map { laneRows($0).lowerBound },
         max(0, snapped(max(nameWidth, p.x))))
    }

    /// For the snapshot hooks: `asset` dropped on row `i` at frame `f`,
    /// placed as a drop there is.
    func drop(asset id: String, row i: Int, frame f: Int) -> Bool {
        guard model.rows.indices.contains(i) else { return false }
        let at = place(at: CGPoint(x: x(Double(f)),
                                   y: rowTop(i) + Self.rowHeight / 2))
        return actions.dropAsset(id, at.row.map { model.rows[$0].id },
                                 at.frame)
    }

    override func draggingEntered(_ s: NSDraggingInfo) -> NSDragOperation {
        draggingUpdated(s)
    }

    override func draggingUpdated(_ s: NSDraggingInfo) -> NSDragOperation {
        guard !model.readOnly, carries(s.draggingPasteboard) else {
            return []
        }
        let at = place(of: s)
        if dropAt?.row != at.row || dropAt?.frame != at.frame {
            dropAt = at
            needsDisplay = true
        }
        return .copy
    }

    override func draggingExited(_ s: NSDraggingInfo?) {
        dropAt = nil
        needsDisplay = true
    }

    override func performDragOperation(_ s: NSDraggingInfo) -> Bool {
        defer {
            dropAt = nil
            needsDisplay = true
        }
        let pb = s.draggingPasteboard
        // On a layer's header: what it shows -- as the Layers section's
        // row took a drop.
        let p = convert(s.draggingLocation, from: nil)
        if p.x < nameWidth, p.y >= Self.rulerHeight, !model.readOnly,
           let i = row(at: p.y, x: p.x), laneRows(lane(i)).count == 1,
           model.rows[i].placed, !model.rows[i].isFolder,
           !model.rows[i].locked {
            let id = model.rows[i].id
            if let a = PromptTextView.draggedAsset(pb) {
                actions.setSource(id, a)
                return true
            }
            if let f = PromptTextView.fileURLs(pb).first {
                actions.setSourceFile(id, f)
                return true
            }
        }
        let at = place(of: s)
        let layer = at.row.map { model.rows[$0].id }
        if let id = PromptTextView.draggedAsset(pb) {
            return actions.dropAsset(id, layer, at.frame)
        }
        let files = PromptTextView.fileURLs(pb)
        return !files.isEmpty && actions.dropFiles(files, layer, at.frame)
    }

    /// For the snapshot hooks: a frame's place in the window's points
    /// from its top left, at a row's middle.
    func windowPoint(frame f: Int, row i: Int) -> CGPoint? {
        guard let win = window else { return nil }
        let local = CGPoint(x: x(Double(f)) + min(1, scale * 0.4),
                            y: rowTop(i) + Self.rowHeight / 2)
        let w = convert(local, to: nil)
        return CGPoint(x: w.x, y: win.frame.height - w.y)
    }

    /// For the snapshot hooks: where a key's dot is (or would be: frame
    /// `f` on row `i`), in the window's points from its top left.
    func windowPoint(key f: Int, row i: Int) -> CGPoint? {
        guard let win = window, model.rows.indices.contains(i),
              let b = block(i) else { return nil }
        let local = CGPoint(x: min(max(mid(f), b.minX + 4), b.maxX - 4),
                            y: keyY(b))
        let w = convert(local, to: nil)
        return CGPoint(x: w.x, y: win.frame.height - w.y)
    }

    /// For the snapshot hooks: the words a bookmark's flag on row `i` at
    /// frame `f` shows as its tooltip, "-" none; and how many flags have
    /// tooltips.
    func markTip(frame f: Int, row i: Int) -> (tip: String, flags: Int) {
        guard let b = block(i) else { return ("-", markTips.count) }
        let c = CGPoint(x: mid(f), y: b.midY)
        guard let k = markTips.firstIndex(where: { $0.contains(c) }) else {
            return ("-", markTips.count)
        }
        return (markTipWords[k], markTips.count)
    }

    /// For the snapshot hooks: the tooltip a key's bar has on row `i`
    /// ("-" none: shown as a dot, or no key there), and how many bars
    /// have one.
    func keyTip(frame f: Int, row i: Int) -> (tip: String, bars: Int) {
        guard model.rows.indices.contains(i), let b = block(i) else {
            return ("-", keyTips.count)
        }
        let c = CGPoint(x: keyBar(mid(f), in: b).midX, y: b.midY)
        guard keyTips.contains(where: { $0.contains(c) }) else {
            return ("-", keyTips.count)
        }
        return (Self.keyTipText, keyTips.count)
    }

    /// For the snapshot hooks: a row's block's right end, in the window's
    /// points from its top left.
    func windowPoint(endOf i: Int) -> CGPoint? {
        guard let win = window, let b = block(i) else { return nil }
        let w = convert(CGPoint(x: b.maxX - 1, y: b.midY), to: nil)
        return CGPoint(x: w.x, y: win.frame.height - w.y)
    }

    /// For the snapshot hooks: a row's header in the window -- its eye,
    /// or its name -- or the gap above row `gap`, in points from the
    /// window's top left.
    func windowPoint(header i: Int, eye: Bool = false, fold: Bool = false,
                     lock: Bool = false, gap: Double? = nil) -> CGPoint? {
        guard let win = window else { return nil }
        // A gap's line, or (a fraction) that far into a row.
        let y = gap.map {
            Self.rulerHeight + CGFloat($0) * Self.rowHeight - scrollY
        } ?? rowTop(i) + Self.rowHeight / 2
        let x: CGFloat = eye ? 11 : fold ? Self.iconX + 6
            : lock ? lockRect(top: 0).midX : 100
        let w = convert(CGPoint(x: x, y: y), to: nil)
        return CGPoint(x: w.x, y: win.frame.height - w.y)
    }

    /// For the snapshot hooks: the ruler over frame `f`, and a point `by`
    /// points past the tracks' left (or right) edge, over the ruler --
    /// where the player's line is held for them to scroll.
    func windowPoint(ruler f: Int) -> CGPoint? {
        guard let win = window else { return nil }
        let w = convert(CGPoint(x: mid(f), y: Self.rulerHeight / 2), to: nil)
        return CGPoint(x: w.x, y: win.frame.height - w.y)
    }

    func windowPoint(pastSide right: Bool, by: CGFloat) -> CGPoint? {
        guard let win = window else { return nil }
        let x = right ? bounds.width + by : nameWidth - by
        let w = convert(CGPoint(x: x, y: Self.rulerHeight / 2), to: nil)
        return CGPoint(x: w.x, y: win.frame.height - w.y)
    }

    /// A point `by` points past the rows' top or bottom edge, over the
    /// headers -- where a header is held for the rows to scroll.
    func windowPoint(past bottom: Bool, by: CGFloat) -> CGPoint? {
        guard let win = window else { return nil }
        let y = bottom ? bounds.height + by : Self.rulerHeight - by
        let w = convert(CGPoint(x: 100, y: y), to: nil)
        return CGPoint(x: w.x, y: win.frame.height - w.y)
    }

    /// The timeline on screen (the snapshot hooks find it), and whether
    /// its clicks are printed.
    static weak var shown: TimelineNSView?
    static let tracing =
        ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] != nil

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        if window != nil {
            Self.shown = self
            TourTargets.shared.register(region: self)
        }
        if let m = commandMonitor { NSEvent.removeMonitor(m) }
        if let o = commandObserver {
            NotificationCenter.default.removeObserver(o)
        }
        commandMonitor = nil
        commandObserver = nil
        commandHeld = false
        guard window != nil else { return }
        commandMonitor = NSEvent.addLocalMonitorForEvents(
            matching: .flagsChanged, handler: { [weak self] e in
                MainActor.assumeIsolated {
                    self?.commandHeld = e.modifierFlags.contains(.command)
                }
                return e
            })
        commandObserver = NotificationCenter.default.addObserver(
            forName: NSApplication.didResignActiveNotification, object: nil,
            queue: .main
        ) { [weak self] _ in
            MainActor.assumeIsolated { self?.commandHeld = false }
        }
    }
}

// MARK: - Transitions

/// Where two layers overlap, a TRANSITION hands one over to the other
/// (DESIGN §6a, §10a Timeline): ⌘ held with a layer selected highlights
/// its overlaps with the other layers that show a picture; a click on one
/// makes a cross dissolve there. Each is drawn as an ARROW across the
/// rows -- from the layer that ends first, where the two begin to meet,
/// to the other where they stop -- with a badge of the way it goes:
/// the two layers' colours mixed, or through black or white. A click on
/// the arrow (or its menu) chooses: Cross Dissolve, Dip to Black, Dip to
/// White; or takes it away.
extension TimelineNSView {
    /// An overlap a transition could take: the other layer's row, which
    /// of the two ends first (`from`), the frames they share.
    struct Overlap: Equatable {
        var row: Int
        var from: String
        var to: String
        var frames: Range<Int>
    }

    /// The layers a transition joins: those that show a picture.
    private static func joins(_ k: TimelineRow.Kind) -> Bool {
        [.clip, .picture, .markup, .composition, .still].contains(k)
    }

    /// Where row `i` plays, in frames: to the timeline's end for one that
    /// runs on.
    private func frames(of i: Int) -> Range<Int> {
        let r = model.rows[i]
        return r.start..<max(r.start + 1, r.end ?? model.frames)
    }

    private var selectedRow: Int? { rowIndex[model.selected] }

    /// With ⌘ held and a layer selected: its overlaps with the others
    /// that show a picture and have none with it yet. The one that starts
    /// first is the one that ends first, as the core takes it.
    fileprivate func overlaps(held: Bool) -> [Overlap] {
        guard held, !model.paged, drag == nil, let s = selectedRow,
              Self.joins(model.rows[s].kind) else { return [] }
        let a = frames(of: s), me = model.rows[s].id
        // The layers it has a transition with already.
        let joined = Set(model.transitions.compactMap {
            $0.from == me ? $0.to : $0.to == me ? $0.from : nil
        })
        var out: [Overlap] = []
        for (j, r) in model.rows.enumerated()
            where j != s && !r.isFolder && Self.joins(r.kind) {
            let b = frames(of: j)
            let lo = max(a.lowerBound, b.lowerBound)
            let hi = min(a.upperBound, b.upperBound)
            guard hi > lo, !joined.contains(r.id) else { continue }
            let first = (a.lowerBound, a.upperBound)
                <= (b.lowerBound, b.upperBound)
            out.append(Overlap(row: j, from: first ? me : r.id,
                               to: first ? r.id : me, frames: lo..<hi))
        }
        return out
    }

    private func rect(_ o: Overlap, row i: Int) -> CGRect {
        let x0 = x(Double(o.frames.lowerBound))
        let x1 = x(Double(o.frames.upperBound))
        return CGRect(x: x0, y: rowTop(i) + 2, width: max(4, x1 - x0),
                      height: Self.rowHeight - 4)
    }

    /// The highlight under the pointer: the OTHER layer's share.
    fileprivate func overlap(at p: CGPoint, held: Bool) -> Overlap? {
        overlaps(held: held).first {
            rect($0, row: $0.row).insetBy(dx: -2, dy: -2).contains(p)
        }
    }

    /// The overlaps highlighted: the selected layer's share faint, the
    /// other's -- the one to click -- dashed, with a + where it has room.
    fileprivate func drawOverlaps() {
        let os = overlaps(held: commandHeld)
        guard !os.isEmpty, let s = selectedRow else { return }
        let accent = NSColor.controlAccentColor
        for o in os {
            accent.withAlphaComponent(0.2).setFill()
            NSBezierPath(rect: rect(o, row: s)).fill()
            let r = rect(o, row: o.row)
            let box = NSBezierPath(roundedRect: r, xRadius: 3, yRadius: 3)
            accent.withAlphaComponent(0.45).setFill()
            box.fill()
            box.lineWidth = 1.5
            box.setLineDash([4, 2], count: 2, phase: 0)
            accent.setStroke()
            box.stroke()
            guard r.width >= 14 else { continue }
            let plus = NSBezierPath()
            plus.move(to: CGPoint(x: r.midX - 4, y: r.midY))
            plus.line(to: CGPoint(x: r.midX + 4, y: r.midY))
            plus.move(to: CGPoint(x: r.midX, y: r.midY - 4))
            plus.line(to: CGPoint(x: r.midX, y: r.midY + 4))
            plus.lineWidth = 1.75
            plus.lineCapStyle = .round
            NSColor.white.setStroke()
            plus.stroke()
        }
    }

    /// A transition's arrow: from the `from` row where the two begin to
    /// overlap to the `to` row where they stop -- following a block being
    /// dragged -- nil where either is out of sight (a folded folder) or
    /// they no longer meet.
    private func arrow(_ t: TimelineTransition)
        -> (a: CGPoint, b: CGPoint, i: Int, j: Int)? {
        guard let i = rowIndex[t.from], let j = rowIndex[t.to],
              let bi = block(i), let bj = block(j) else { return nil }
        let x0 = max(bi.minX, bj.minX), x1 = min(bi.maxX, bj.maxX)
        guard x1 > x0 else { return nil }
        return (CGPoint(x: x0, y: bi.midY), CGPoint(x: x1, y: bj.midY), i, j)
    }

    /// In the track view, where the arrow ends of a transition row `i`
    /// begins in (it the later of the two) with a layer of its own track:
    /// the arrow lies over its block's start there.
    fileprivate func transitionEnd(into i: Int) -> CGFloat? {
        guard model.lanes != nil else { return nil }
        let id = model.rows[i].id
        var end: CGFloat?
        for t in model.transitions where t.to == id {
            guard let j = rowIndex[t.from], lane(j) == lane(i),
                  let (_, b, _, _) = arrow(t) else { continue }
            end = max(end ?? b.x, b.x)
        }
        return end
    }

    /// A badge's place: a small capsule at the arrow's middle.
    private static func badge(at c: CGPoint) -> CGRect {
        CGRect(x: c.x - 11, y: c.y - 6, width: 22, height: 12)
    }

    private static func middle(_ a: CGPoint, _ b: CGPoint) -> CGPoint {
        CGPoint(x: (a.x + b.x) / 2, y: (a.y + b.y) / 2)
    }

    fileprivate func drawTransitions() {
        for t in model.transitions {
            guard let (a, b, i, j) = arrow(t) else { continue }
            let p = NSBezierPath()
            p.move(to: a)
            p.line(to: b)
            // Its head, along it.
            let ang = atan2(b.y - a.y, b.x - a.x)
            let len: CGFloat = 7, wide: CGFloat = .pi / 7
            p.move(to: CGPoint(x: b.x - len * cos(ang - wide),
                               y: b.y - len * sin(ang - wide)))
            p.line(to: b)
            p.line(to: CGPoint(x: b.x - len * cos(ang + wide),
                               y: b.y - len * sin(ang + wide)))
            p.lineCapStyle = .round
            p.lineJoinStyle = .round
            p.lineWidth = 4.5
            NSColor.textBackgroundColor.withAlphaComponent(0.75).setStroke()
            p.stroke()
            p.lineWidth = 1.75
            NSColor.labelColor.setStroke()
            p.stroke()
            drawBadge(t.kind, at: Self.middle(a, b),
                      from: Self.color(model.rows[i].kind),
                      to: Self.color(model.rows[j].kind))
        }
    }

    /// The way it goes, left to right: the two layers' colours mixed (a
    /// dissolve), through black or white (a dip), or split (a cut).
    private func drawBadge(_ kind: String, at c: CGPoint, from: NSColor,
                           to: NSColor) {
        let r = Self.badge(at: c)
        let cap = NSBezierPath(roundedRect: r, xRadius: r.height / 2,
                               yRadius: r.height / 2)
        switch kind {
        case "dip-black":
            NSGradient(colors: [from, .black, to])?.draw(in: cap, angle: 0)
        case "dip-white":
            NSGradient(colors: [from, .white, to])?.draw(in: cap, angle: 0)
        case "dissolve":
            NSGradient(starting: from, ending: to)?.draw(in: cap, angle: 0)
        default:
            NSGraphicsContext.saveGraphicsState()
            cap.addClip()
            from.setFill()
            CGRect(x: r.minX, y: r.minY, width: r.width / 2,
                   height: r.height).fill()
            to.setFill()
            CGRect(x: r.midX, y: r.minY, width: r.width / 2,
                   height: r.height).fill()
            NSGraphicsContext.restoreGraphicsState()
        }
        // A dissolve's two crossing (the two pictures through each other),
        // a cut's bar -- seen even where the two layers' colours are one.
        let mark = NSBezierPath()
        if kind == "dissolve" {
            mark.move(to: CGPoint(x: r.midX - 5, y: r.minY + 3))
            mark.line(to: CGPoint(x: r.midX + 5, y: r.maxY - 3))
            mark.move(to: CGPoint(x: r.midX - 5, y: r.maxY - 3))
            mark.line(to: CGPoint(x: r.midX + 5, y: r.minY + 3))
        } else if !kind.hasPrefix("dip-") {
            mark.move(to: CGPoint(x: r.midX, y: r.minY + 2))
            mark.line(to: CGPoint(x: r.midX, y: r.maxY - 2))
        }
        mark.lineWidth = 1.25
        mark.lineCapStyle = .round
        NSColor.white.withAlphaComponent(0.9).setStroke()
        mark.stroke()
        cap.lineWidth = 1.5
        NSColor.labelColor.setStroke()
        cap.stroke()
    }

    /// The transition whose arrow (or badge) is under the pointer -- not
    /// its last points at either end, where a block's end is stretched.
    fileprivate func transition(at p: CGPoint) -> Int? {
        for (n, t) in model.transitions.enumerated().reversed() {
            guard let (a, b, _, _) = arrow(t) else { continue }
            if Self.badge(at: Self.middle(a, b)).insetBy(dx: -3, dy: -3)
                .contains(p) || Self.onLine(p, a, b) {
                return n
            }
        }
        return nil
    }

    /// Within 5 points of the line from `a` to `b`, 8 or more from its
    /// ends.
    private static func onLine(_ p: CGPoint, _ a: CGPoint,
                               _ b: CGPoint) -> Bool {
        let dx = b.x - a.x, dy = b.y - a.y
        let len = hypot(dx, dy)
        guard len > 16 else { return false }
        let t = ((p.x - a.x) * dx + (p.y - a.y) * dy) / (len * len)
        guard t * len >= 8, (1 - t) * len >= 8 else { return false }
        return hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy)) <= 5
    }

    /// A transition's menu: its ways, the one it goes checked; taken
    /// away. Each item's identifier its kind ("remove").
    func transitionMenu(_ n: Int) -> NSMenu? {
        guard model.transitions.indices.contains(n) else { return nil }
        let t = model.transitions[n]
        let m = NSMenu()
        let kinds = [("dissolve", String(localized: "Cross Dissolve")),
                     ("dip-black", String(localized: "Dip to Black")),
                     ("dip-white", String(localized: "Dip to White"))]
        for (kind, title) in kinds {
            let it = Self.item(title) { [weak self] in
                self?.actions.setTransition(t.from, t.to, kind)
            }
            it.state = t.kind == kind ? .on : .off
            it.identifier = NSUserInterfaceItemIdentifier(kind)
            m.addItem(it)
        }
        m.addItem(.separator())
        let gone = Self.item(String(localized: "Remove Transition")) {
            [weak self] in self?.actions.setTransition(t.from, t.to, "")
        }
        gone.identifier = NSUserInterfaceItemIdentifier("remove")
        m.addItem(gone)
        return m
    }

    // For the snapshot hooks.

    /// A transition's badge, in the window's points from its top left.
    func windowPoint(transition n: Int) -> CGPoint? {
        guard let win = window, model.transitions.indices.contains(n),
              let (a, b, _, _) = arrow(model.transitions[n]) else {
            return nil
        }
        let w = convert(Self.middle(a, b), to: nil)
        return CGPoint(x: w.x, y: win.frame.height - w.y)
    }

    /// Which transition a click on transition `n`'s badge finds.
    func transitionHit(_ n: Int) -> Int? {
        guard model.transitions.indices.contains(n),
              let (a, b, _, _) = arrow(model.transitions[n]) else {
            return nil
        }
        return transition(at: Self.middle(a, b))
    }

    /// What ⌘ shows: "2:90-124" (the other's row, the frames) each;
    /// "held" first while it is.
    var overlapSummary: String {
        let os = overlaps(held: commandHeld).map {
            "\($0.row):\($0.frames.lowerBound)-\($0.frames.upperBound)"
        }
        return (commandHeld ? "held" : "-")
            + (os.isEmpty ? "" : ":" + os.joined(separator: ","))
    }
}

/// A menu item's action as a closure.
@MainActor
private final class MenuRun: NSObject {
    let run: @MainActor () -> Void
    init(_ run: @escaping @MainActor () -> Void) { self.run = run }
    @objc func go(_ sender: Any?) { run() }
}

extension TimelineNSView: NSTextFieldDelegate {
    /// Return names it; Escape leaves it as it was.
    func control(_ control: NSControl, textView: NSTextView,
                 doCommandBy sel: Selector) -> Bool {
        if sel == #selector(NSResponder.cancelOperation(_:)) {
            endNaming(commit: false)
            return true
        }
        if sel == #selector(NSResponder.insertNewline(_:)) {
            endNaming(commit: true)
            return true
        }
        return false
    }

    /// A click away: kept.
    func controlTextDidEndEditing(_ obj: Notification) {
        endNaming(commit: true)
    }
}

extension TimelineRow.Kind {
    /// A block's colour by what it shows (Information's badges take it
    /// too): muted, so the dots, the waveforms and the player's line
    /// stand out on them.
    var color: NSColor {
        switch self {
        case .clip: NSColor(srgbRed: 0.38, green: 0.51, blue: 0.68, alpha: 1)
        case .sound: NSColor(srgbRed: 0.70, green: 0.55, blue: 0.37, alpha: 1)
        case .picture: NSColor(srgbRed: 0.54, green: 0.46, blue: 0.66,
                               alpha: 1)
        case .markup: NSColor(srgbRed: 0.69, green: 0.63, blue: 0.36,
                              alpha: 1)
        case .composition: NSColor(srgbRed: 0.36, green: 0.56, blue: 0.57,
                                   alpha: 1)
        case .still: NSColor(srgbRed: 0.45, green: 0.47, blue: 0.65,
                             alpha: 1)
        case .object: NSColor(srgbRed: 0.47, green: 0.58, blue: 0.48,
                              alpha: 1)
        case .blank, .folder: .clear
        }
    }
}

/// The intro's tour points at the selected clip's block (its scissors
/// step): where it lies, right of the headers.
extension TimelineNSView: TourRegions {
    func tourRect(_ id: String) -> CGRect? {
        guard id == "timeline.selected",
              let i = rowIndex[model.selected], let b = block(i) else {
            return nil
        }
        let r = b.intersection(CGRect(x: nameWidth, y: 0,
                                      width: max(0, bounds.width - nameWidth),
                                      height: bounds.height))
        return r.isNull ? nil : r
    }
}
