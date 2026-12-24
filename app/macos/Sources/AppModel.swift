import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// The app's model: one per window, over the one core. Its stored state
// and its opening are here; what it does is in Model/AppModel+*.swift,
// a file a part (the class is too long for one file).

@MainActor @Observable
final class AppModel: TuningHost {
    let core: CoreService?

    var startupError: String?

    // Navigation
    /// The navigation bar's tab drawn as under the pointer, by a snapshot
    /// run (TASKS `navhover:`): its tab id, or "settings".
    var navHoverProbe: String?

    /// The NAVIGATION BAR along the window's left (NavBar), its screens as
    /// card tabs: shown unless ☰ in the title bar hid it -- remembered
    /// between launches; a first launch of a version that has it shows it
    /// -- but by a scripted snapshot run (shown, VALTZ_SNAPSHOT_NAV=0 not).
    var navOpen = AppModel.storedNav {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(navOpen, forKey: Self.navKey)
            }
        }
    }

    var screen: AppScreen = .editor

    /// While the Agent's screen is shown (AgentScreen): where the person
    /// was in the editor as it opened, and the box's target before it.
    @ObservationIgnored var agentStageKept: [String: Any]?

    @ObservationIgnored var targetBeforeAgentScreen: Modality?

    /// The ATLAS (Views/AtlasView): the project's graph as the core laid
    /// it out, read while the screen shows it -- and what was read.
    var atlas: AtlasLayout?

    @ObservationIgnored var atlasRead: String?

    /// Its node selected (its edges lit), the asset opened large, the one
    /// playing in place -- its player, or its rendering being made -- and
    /// its zoom.
    var atlasSelected: String?

    /// Where an asset made from the Atlas -- its + or its ground's menu
    /// -- was put, in the graph's points (its card's top left): laid
    /// there while it is joined to nothing (AtlasLayout), kept in the
    /// project's view state (`atlasPlaced`, saved with it, no undo).
    var atlasPlaced: [String: CGPoint] = [:]

    @ObservationIgnored var atlasPlacedProject: String?

    /// A node being DRAGGED on the Atlas: its id, how far it has moved
    /// (points of the screen, at the zoom) -- drawn there, its edges with
    /// it, until let go.
    var atlasNodeDrag: AtlasNodeDrag?

    var atlasExpanded: String?

    var atlasPlaying: String?

    var atlasPlayer: AVPlayer?

    var atlasPreparing = false

    var atlasZoom: CGFloat = 1

    /// Where its scroll view is: what is in sight (zoomed points) and the
    /// viewport -- a zoom keeps the graph's point under the pointer, or
    /// the middle, where it was (setAtlasZoom).
    var atlasPosition = ScrollPosition()

    var atlasVisible = CGRect(x: 0, y: 0, width: 1000, height: 700)

    var atlasViewport = CGSize(width: 1000, height: 700)

    /// The asset opened large, playing: the editor's controls drive it.
    var atlasPlayback: AtlasPlayback?

    @ObservationIgnored var atlasEndWatch: (any NSObjectProtocol)?

    /// Its cards' pictures, kept as they scroll out of sight and back.
    @ObservationIgnored var atlasPictures: [String: CGImage] = [:]

    /// A GENERATE NODE opened out (its id: Views/AtlasGenerate), its
    /// Custom panel shown, and what that panel edits.
    var atlasNodeOpen: String?

    var atlasNodeTuneOpen = false

    var atlasNodeTuning: AtlasNodeTuning?

    /// What is typed in a node's fields (by node, then field) and not yet
    /// taken -- kept while its panel is shut and opened again.
    var atlasNodeFields: [String: [String: String]] = [:]

    /// The graph moving to the layout read last (AtlasMotion): where it
    /// moves from, and the phase it moves by -- animated, one step a
    /// layout -- and the phase as last drawn, where a motion caught
    /// midway goes on from.
    var atlasMotion = AtlasMotion()

    var atlasPhase: Double = 0

    @ObservationIgnored var atlasShownPhase: Double = 0

    /// A glide of its scroll view under way (atlasGlide).
    @ObservationIgnored var atlasGlideTask: Task<Void, Never>?

    /// Where its scroll view was as a drag on the graph's ground began
    /// (atlasDrag).
    @ObservationIgnored var atlasDragFrom: CGPoint?

    /// VIEW ONLY (DESIGN §10a): the editor as a viewer -- the ☰ column's
    /// eye, or Tab where nothing in the window takes keys. The stage
    /// alone: the prompt or the timeline, the cards over them, the panels
    /// and the markup put away; the inspector's Information only, nothing
    /// in it to edit; nothing dropped on the stage instantiated. Zoom and
    /// pan, the compare, the player's transport and scrubber -- a still's
    /// pages -- still work. Leaving it puts back what was open
    /// (setViewOnly).
    var viewOnly = false

    /// THE GEN SCREEN (DESIGN §10a Gen; Simple/GenMode.swift): the editor
    /// for making -- the same prompt box and generation card, no other
    /// card, the Video, Image and Audio targets alone; the SCRATCH TRAY
    /// and the Asset Library in the inspector's place; a stage of several
    /// pictures and clips at once. What is made there is the tray's, no
    /// part of the project until accepted.
    var genMode = false

    /// What the Gen stage shows, in order: assets of the tray or the
    /// library, sent there.
    var genStage: [String] = []

    /// The Multi-shot Planner's TAKE on Gen's stage (DESIGN §10a Gen):
    /// while the planner is open in the Prompt Editor, the take previewed
    /// -- clicked, or under the planner's playhead -- shown there alone,
    /// played by Gen's players; the stage's own items back as the planner
    /// or the editor goes.
    var genPlanTake: String?

    /// A stage tool's result while it is made (DESIGN §10a Gen): the
    /// asset it is made from, whose shape its tile takes until it has
    /// one of its own.
    var genStagePlaceholderSource: [String: String] = [:]

    /// Which of the two panels lies in front: the tray, or the library.
    var genShelf: GenShelf = .tray

    /// How each panel is sorted (its menu); not kept between launches.
    var traySort = GenSort()

    var librarySort = GenSort()

    /// Two pictures on the Gen stage compared (the title bar's Compare),
    /// shown as the editor's compare shows A and B: its canvas, its bar
    /// of modes (genViewer).
    var genCompare = false

    var genViewer = ViewerState()

    /// Super Resolution's popover open, under the stage's one item.
    var genResolveOpen = false

    /// Guide Extraction's popover open, under the stage's one picture or
    /// clip, and the kind it opens on (DESIGN §4e Guides).
    var genGuideOpen = false

    /// TO 3D's popover open (DESIGN §6c): under Gen's one picture, or
    /// under a picture on the editor's stage.
    var to3DOpen = false

    var genGuideKind: GuideKind = .depth

    /// The Gen stage's CROP being set on its one picture or clip (the
    /// row's Crop), and its cut being made.
    var genCrop: GenCrop?

    var genCropBusy = false

    /// Its TRIM being set on its one clip or sound (the row's Trim), its
    /// cut being made, and the rate a sound is stepped at meanwhile.
    var genTrim: GenTrim?

    var genTrimBusy = false

    var genTrimAudioRate = 30

    /// Gen's TIMELINES drawn to play (GenContinue): each one's movie, as
    /// the core renders it; how many times each was asked again.
    var genRendered: [String: URL] = [:]

    @ObservationIgnored var genRenderEpoch: [String: Int] = [:]

    @ObservationIgnored var genRendering: Set<String> = []

    /// The Gen stage's ZOOM, where one picture or clip is on it or two are
    /// compared: device pixels per image pixel, nil while it fits (as the
    /// editor's stage counts it); `genPan` the picture's middle off the
    /// room's, in points; `genFitZoom` what fitting is now, the view's.
    var genZoom: CGFloat?

    var genPan: CGSize = .zero

    var genFitZoom: CGFloat = 1

    /// The room the zoomed picture lies in, the view's (points), and the
    /// screen's pixels per point.
    @ObservationIgnored var genRoom: CGSize = .zero

    @ObservationIgnored var genRoomFrame: CGRect = .zero

    @ObservationIgnored var genBacking: CGFloat = 2

    /// The one picture marked up (the title bar's Markup on the Gen
    /// stage): its edited copy, a scratch composition the stage's markup
    /// draws on, and the picture it copies -- made a flat picture of the
    /// tray as the markup is put away.
    var genMarkupCopy: String?

    var genMarkupSource: String?

    /// The Gen stage's clips and sounds, played in step.
    let genPlayback = GenPlayback()

    /// A snapshot run's tile with its capsule shown (a hover a posted
    /// event does not give).
    var genHoverShown: String?

    /// The tiles picked in the panel in front (a click, ⌘ and ⇧ clicks):
    /// a drag from one of them carries them all.
    var genSelection: Set<String> = []

    @ObservationIgnored var genSelectionAnchor: String?

    /// The Scratch Tray shows its results' PROMPTS -- each as written and,
    /// enhanced, the words before it -- not its tiles.
    var genTrayPrompts = false

    /// A BATCH (Start's menu, the Gen screen's pictures): how many the
    /// menu's row says, 1-9; and the count the Start under way sends.
    var batchCount = 1

    var batchSeeds = "increment"

    var batchMode = "parallel"

    @ObservationIgnored var startBatch = 1

    /// Start's AppKit menu while it is open (a snapshot run closes it).
    @ObservationIgnored var startMenuOpen: NSMenu?

    /// A batch's live preview, by its job: vpipe's one mosaic of every
    /// picture, and how its cells lie (cut into one tile a picture).
    var batchPreviews: [String: BatchPreview] = [:]

    /// Pictures stopped while they were made, by asset: their tiles say
    /// so until the job ends and they go.
    var batchStopped: Set<String> = []

    /// What view-only put away, put back as it ends: the markup toolbar,
    /// the Prompt Editor. (The timeline only goes out of reach -- it is
    /// not offered meanwhile, timelineAvailable -- and its wish stays.)
    @ObservationIgnored var viewOnlyPutAway:
        (markup: Bool, immersive: Bool)?

    /// When view only last ended: the prompt box coming back then leaves
    /// the keyboard where it is (promptKeepsOffKeyboard).
    @ObservationIgnored var viewOnlyEnded: Date?

    /// The prompt box, coming back as view only ends, takes no keyboard:
    /// the next Tab toggles view only again, not a tab typed in the box.
    var promptKeepsOffKeyboard: Bool {
        viewOnlyEnded.map { Date().timeIntervalSince($0) < 1 } ?? false
    }

    /// The Assets list holds SwiftUI's focus (AssetsSection): a key view
    /// AppKit's first responder does not show, so Tab is its.
    var assetListFocused = false

    /// The Log screen's rows (read while it is shown).
    let logState = LogState()

    // Title bar
    /// Simple mode's name in the title bar. Simple mode works in the
    /// shared default project, so its session is anonymous: a name that
    /// is fresh each launch.
    var anonymousName = AppModel.randomAnonymousName()

    /// The open project is the anonymous session -- incognito: a package
    /// in the temporary directory, kept while the session lives and
    /// deleted, with everything made in it, on Start Over and at exit.
    var isAnonymous = false

    /// The title is being renamed (a field in the title bar).
    var renamingTitle = false

    /// Open by default: Edit's work -- layers, Information, Assets -- is
    /// in it (Gen's screen has its own shelves in its place).
    var inspectorOpen = true

    /// The inspector's column is in the window: open, on the editor.
    var showsInspectorColumn: Bool {
        inspectorOpen && !genMode && (screen == .editor || screen == .agent)
    }

    /// The editor's narrowest: the composer's column whole -- 680 between
    /// its margins. Its cards' rows hold the composer near 640 however
    /// little room it is given, so with the inspector open at the
    /// window's old 820 the editor had 520 and the prompt card ran past
    /// both its edges.
    static let editorMinWidth: CGFloat = 820

    /// The window's narrowest: the editor's, and the inspector beside it
    /// while it is open.
    var windowMinWidth: CGFloat {
        Self.editorMinWidth
            + (showsInspectorColumn ? InspectorColumn.width : 0)
            + (genMode && screen == .editor ? GenShelfColumn.width : 0)
            + (navOpen ? NavBar.width : 0)
    }

    /// The inspector's width as its left edge was dragged to (its edge
    /// included), its first width the least -- remembered between
    /// launches, but by a scripted snapshot run.
    var inspectorWidth: CGFloat = AppModel.storedInspectorWidth {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(Double(inspectorWidth),
                                          forKey: Self.inspectorWidthKey)
            }
        }
    }

    /// The Prompt Editor's STAGE COLUMN as its card's left edge was
    /// dragged to, points -- "edit" and "gen" each their own; absent, the
    /// mode's own layout (SimpleView.editorLayout). Remembered between
    /// launches, but by a scripted snapshot run.
    var editorStageWidths: [String: Double] = AppModel.storedEditorStageWidths {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(editorStageWidths,
                                          forKey: Self.editorStageKey)
            }
        }
    }

    /// The window's content width, as the root view lays it out.
    var rootWidth: CGFloat = 0

    /// The inspector's width shown: as dragged, but never so wide that the
    /// editor -- the stage, the timeline, the prompt box -- has less than
    /// its least; a window too narrow for it narrows the inspector first.
    var inspectorShownWidth: CGFloat {
        let room = rootWidth > 0 ? rootWidth - Self.editorMinWidth
                                 : inspectorWidth
        return max(InspectorColumn.width, min(inspectorWidth, room))
    }

    /// A drag of the inspector's edge to `width`: held to its least and to
    /// what the editor leaves.
    func dragInspector(to width: CGFloat) {
        let most = rootWidth > 0 ? rootWidth - Self.editorMinWidth
                                 : .greatestFiniteMagnitude
        inspectorWidth = max(InspectorColumn.width,
                             min(width.rounded(), most))
    }

    /// The status bar along the window's bottom (View › Show Status Bar):
    /// the machine's load and thermal state, remembered between launches
    /// -- except by a scripted snapshot run, which neither reads nor
    /// writes it.
    var showsStatusBar = AppModel.storedStatusBar {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(showsStatusBar,
                                          forKey: Self.statusBarKey)
            }
        }
    }

    /// RAM's popover open (a click on its meter): what Valtz holds in
    /// memory, model by model (MemoryPopover).
    var memoryPopoverOpen = false

    /// The Fleet meter's popover open (a click on it): each member's
    /// arithmetic, and the paired member's link (FleetPopover).
    var fleetPopoverOpen = false

    /// The status bar's items its context menu unchecked: remembered as
    /// the bar is.
    var hiddenStatusItems = AppModel.storedHiddenStatusItems {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(
                    hiddenStatusItems.map(\.rawValue).sorted(),
                    forKey: Self.statusItemsKey)
            }
        }
    }

    /// Settings › Experimental › Procedural: the Procedural tab over the
    /// prompt (⌘4) -- programs written and drawn (DESIGN §4t) -- off
    /// until switched on, remembered as the Agent's is
    /// (VALTZ_SNAPSHOT_EXPERIMENTAL=procedural switches it on for a run).
    /// Settings › Experimental's LoRA Trainer: the ☰ column's trainer
    /// (DESIGN §8c). Off, the screen goes (a training goes on).
    var trainerEnabled = AppModel.storedTrainerEnabled {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(trainerEnabled,
                                          forKey: Self.trainerEnabledKey)
            }
        }
    }

    func setTrainerEnabled(_ on: Bool) {
        guard on != trainerEnabled else { return }
        withAnimation(Self.motion) {
            trainerEnabled = on
            if !on && screen == .trainer { screen = .editor }
        }
    }

    var proceduralEnabled = AppModel.storedProceduralEnabled {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(proceduralEnabled,
                                          forKey: Self.proceduralEnabledKey)
            }
        }
    }

    /// Procedural switched on or off. Off, its tab goes -- the prompt back
    /// to pictures if it was there -- and its session at work stops.
    func setProceduralEnabled(_ on: Bool) {
        guard on != proceduralEnabled else { return }
        withAnimation(Self.motion) {
            proceduralEnabled = on
            if !on {
                if modality == .procedural {
                    setModality(screen == .agent ? .agent : .image)
                }
                agentDismiss(.procedural)
            }
        }
    }

    /// Is the target's tab there: Procedural only while Settings ›
    /// Experimental has it on (the Agent's always is).
    func targetEnabled(_ m: Modality) -> Bool {
        switch m {
        case .procedural: proceduralEnabled
        default: true
        }
    }

    /// Settings › Agentic Helper › Show Speed: each of the agent's turns
    /// with its prefill and decode speed in small type under it, for
    /// debugging -- off until switched on, remembered as the status bar is
    /// (VALTZ_SNAPSHOT_AGENT_SPEED switches it on for its run).
    var agentShowsSpeed = AppModel.storedAgentShowsSpeed {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(agentShowsSpeed,
                                          forKey: Self.agentSpeedKey)
            }
        }
    }

    func setAgentShowsSpeed(_ on: Bool) {
        guard on != agentShowsSpeed else { return }
        withAnimation(Self.motion) { agentShowsSpeed = on }
    }

    /// The prompt's tabs: what a generation makes, and the Agent while it
    /// is switched on.
    var modalities: [Modality] {
        Modality.allCases.filter {
            targetEnabled($0)
                // Gen: what a generation makes -- Video, Image, Audio.
                && !(genMode && ($0.isAgentic || $0 == .procedural))
        }
    }

    func showsStatusItem(_ item: StatusBarItem) -> Bool {
        !hiddenStatusItems.contains(item)
    }

    func setStatusItem(_ item: StatusBarItem, shown: Bool) {
        withAnimation(Self.motion) {
            if shown {
                hiddenStatusItems.remove(item)
            } else {
                hiddenStatusItems.insert(item)
            }
        }
    }

    /// What the status bar shows (it polls only while the bar is shown).
    let monitor: MachineMonitor

    /// The LoRA trainer's state (the ☰ column's trainer, DESIGN §8c).
    @ObservationIgnored lazy var trainer = TrainerModel(app: self)

    /// Auto-update (Sparkle, when built in): Check for Updates…, and
    /// Settings › General › Updates.
    var updater: Updater { Updater.shared }

    static let inspectorWidthKey = "view.inspectorWidth"
    static let editorStageKey = "view.editorStageWidths"

    static var storedEditorStageWidths: [String: Double] {
        guard keepsViewState else { return [:] }
        return UserDefaults.standard.dictionary(forKey: editorStageKey)
            as? [String: Double] ?? [:]
    }

    /// A key of its own, not the old ☰ panel's (which was never kept):
    /// absent, the bar is shown.
    static let navKey = "view.navBar"

    static let statusBarKey = "view.statusBar"

    static let statusItemsKey = "view.statusBarHidden"

    static let proceduralEnabledKey = "experimental.procedural"

    static let trainerEnabledKey = "experimental.trainer"

    static let agentSpeedKey = "helper.agentSpeed"

    static var keepsViewState: Bool {
        ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] == nil
    }

    static var storedInspectorWidth: CGFloat {
        let w = keepsViewState
            ? UserDefaults.standard.double(forKey: inspectorWidthKey) : 0
        return max(InspectorColumn.width, CGFloat(w))
    }

    static var storedNav: Bool {
        guard keepsViewState,
              UserDefaults.standard.object(forKey: navKey) != nil
        else { return true }
        return UserDefaults.standard.bool(forKey: navKey)
    }

    static var storedStatusBar: Bool {
        keepsViewState && UserDefaults.standard.bool(forKey: statusBarKey)
    }

    static var storedProceduralEnabled: Bool {
        keepsViewState
            && UserDefaults.standard.bool(forKey: proceduralEnabledKey)
    }

    static var storedTrainerEnabled: Bool {
        keepsViewState && UserDefaults.standard.bool(forKey: trainerEnabledKey)
    }

    static var storedAgentShowsSpeed: Bool {
        keepsViewState && UserDefaults.standard.bool(forKey: agentSpeedKey)
    }

    static var storedHiddenStatusItems: Set<StatusBarItem> {
        guard keepsViewState,
              let raw = UserDefaults.standard.stringArray(
                  forKey: statusItemsKey) else { return [] }
        return Set(raw.compactMap(StatusBarItem.init(rawValue:)))
    }

    /// The pointer is over the title bar: its bottom edge shows, as in
    /// Preview.
    var titlebarHover = false

    /// The pointer is just outside the result on the stage: it can be
    /// dragged -- into the prompt, as the picture to edit.
    var stageDragReady = false

    /// The markup toolbar (its tools are still to come).
    var markupOpen = false

    /// The title bar's search: it finds the text in the prompt and the
    /// settings in the composer's cards.
    ///
    /// Its effects run from the view (RootView's onChange), not a didSet:
    /// a change made inside an @Observable property's didSet happens
    /// within that property's own mutation, and the card it opened was
    /// never seen by the views.
    var searchText = ""

    /// Bumped by Find (⌘F) to focus the search field.
    var findRequest = 0

    /// Bumped to open the share button's menu (a scripted snapshot).
    var shareRequest = 0

    /// The composer rows that match the search (SettingsRow ids).
    var searchHits: Set<String> = []

    /// What the title bar's search looks through, chosen at its
    /// magnifier: the editor's settings (`searchHits`), the layers' names
    /// (the timeline's rows), the assets' names (Assets' rows).
    var searchTarget: SearchTarget = .ui

    /// What it found, in the order ‹ › go through it -- ids of settings
    /// rows, layers or assets -- and the current one's place.
    var searchMatches: [String] = []

    var searchMatchSet: Set<String> = []

    var searchIndex = 0

    var searchCurrentId: String? {
        searchMatches.indices.contains(searchIndex)
            ? searchMatches[searchIndex] : nil
    }

    /// An asset of Assets gone to by the search: the list scrolls to it.
    var assetScrollTarget: String?

    var assetScrollCount = 0

    /// The card that was open before a search opened another.
    var panelBeforeSearch: ComposerPanel?

    var searchOpenedPanel = false

    // Machine and models
    var hardware: HardwareInfo?

    /// Settings › Capabilities: families, features, resources.
    var capabilityTree: CapabilityTree?

    /// Settings › Agentic Helper: the helpers, the chosen one, the one in
    /// use.
    var helpers: HelperList?

    /// Settings › Valtz Server (DESIGN §9e): the MCP server's and the
    /// inference provider's settings, and whether it listens.
    var server: ServerSettings?

    var serverState: ServerState?

    /// Why the last change could not listen (a port taken); "" none.
    var serverError = ""

    /// Settings › Upscaling: each upscaler's arithmetic.
    var upscalers: [UpscalerSettings] = []

    /// Which one each kind runs (Settings › Upscaling's pick, Auto's).
    var upscalerKinds: [UpscalerKind] = []

    /// Settings › Temporal Resampling: the frame interpolators (RIFE) and
    /// their options, and which one runs.
    var interpolators: [UpscalerSettings] = []

    var interpolatorPick = InterpolatorPick()

    /// The ASSET OPERATIONS (DESIGN §4j) as this Mac runs them -- what is
    /// done to an asset with no prompt -- read with the capabilities.
    var assetOperations: [AssetOperationDTO] = []

    /// Plans being written from clips in this window (DESIGN §4ab), by
    /// the core's run: each opened in the planner as it is made.
    var videoPlanRuns: Set<String> = []
    /// What a plan being written from a clip still waits for (its draft
    /// open in the planner): "transcript", "summary", "tempo", "people".
    var videoPlanWaiting: [String] = []

    func operation(_ name: String) -> AssetOperationDTO? {
        assetOperations.first { $0.name == name }
    }

    /// The operations done to `a` itself (not to a layer of it): its
    /// menu's, in the core's order.
    func operations(for a: AssetDTO) -> [AssetOperationDTO] {
        // Edges and clay: listed once an engine draws them (no model is
        // their readiness: the engine's op).
        assetOperations.filter {
            !$0.onLayer && $0.take(a.kind) != nil
                && (($0.name != "edges" && $0.name != "clay")
                    || $0.take(a.kind)?.ready == true)
        }
    }

    /// An ASSET OPERATION asked for (core run_asset_operation): what it
    /// makes is in Assets from the request, a task. A refusal is said.
    @discardableResult
    func runOperation(_ name: String, on asset: String,
                      layer: String? = nil, model: String? = nil,
                      options: [String: Any] = [:]) -> CoreReply? {
        guard let core, let projectId else { return nil }
        var req: [String: Any] = ["project": projectId, "operation": name,
                                  "asset": asset]
        if let layer { req["layer"] = layer }
        if let model { req["model"] = model }
        if !options.isEmpty { req["options"] = options }
        let r = core.runAssetOperation(req)
        guard r.ok else {
            flash(r.message, level: .error)
            return r
        }
        reloadAssets()
        reloadTasks()
        return r
    }

    // MARK: Bookmarks (DESIGN §4w)

    /// Settings › Agentic Helper › Agent: where its model thinks, whether
    /// each step is asked for, the cloud's provider and model.
    var agentSettings: AgentSettings?

    /// The AGENT's session the prompt shows (DESIGN §9b): the last one
    /// started in this project, as the core last said it is; and its
    /// words as they are written this turn.
    var agent: AgentSession?

    var agentWriting = ""

    /// Its reasoning this turn, as it is written (a model that thinks):
    /// the chat's Thinking block, live.
    var agentThinking = ""

    /// SKILLS dragged into the agent's chat or box, to be loaded with the
    /// next words (DESIGN §9b): shown in the row by name, sent as files.
    var agentSkillFiles: [StagedSkill] = []

    /// Each session's live speed as its helper tells it ("agent.speed"):
    /// the chat's meter, ahead of the session's state.
    var agentLiveSpeed: [String: AgentLiveSpeed] = [:]

    /// The agent's TABS (Simple/AgentTabs): a conversation each, one with
    /// Valtz's tools at most; the one shown (`agentTabIndex`) is live in
    /// `agent`, `agentWriting` and the box.
    var agentTabs: [AgentTab] = [AgentTab(skills: "full")]

    var agentTabIndex = 0

    /// The other agentic target's tabs, kept while this one's are shown
    /// (swapAgentTarget).
    @ObservationIgnored var agentTargets: [Modality: AgentTarget] = [:]

    /// A step's note, typed before it is skipped (told to the model).
    var agentNote = ""

    /// The stage FOLLOWS the agent's work (its composition, the page or
    /// the time its last step was on) until the person looks elsewhere --
    /// another asset, page or frame: the agent works on in what it was
    /// asked about, the person looks where they like, and Follow on its
    /// card brings the stage back to it (followAgent). The agent never
    /// follows the stage: what it works on was taken as it was asked.
    /// Following, a clip it makes plays its preview on the stage as it is
    /// made (followAgentShots).
    var agentFollows = true

    /// The stage moved by following the agent, not by the person: it does
    /// not stop the following.
    @ObservationIgnored var agentSteering = false

    /// The project's revision as the agent's steps last had it read again
    /// (reloadAgent): a step that wrote nothing reads nothing again.
    @ObservationIgnored var agentSeenRevision: String?

    /// Where the agent's chat lies in the window (SwiftUI's global space):
    /// a dev hook's drop is aimed at it.
    @ObservationIgnored var agentChatFrame: CGRect = .zero

    /// The fleet (DESIGN §11): this Mac's place in one, the job it serves
    /// for a member (its window given over to it, the mark in blue), the
    /// offers waiting for an answer.
    var fleet: FleetStatus?

    var fleetServing: FleetServing?

    var fleetAsks: [FleetJob] = []

    var capabilities: [CapabilityStatus] = []

    var catalog: [CatalogModel] = []

    var engine = ""

    var paths: PathsInfo?

    /// Where the projects, models and cache are kept, and a move under way
    /// (Settings › General › Storage; StorageLocations).
    var locations: LocationsInfo?

    /// How much wired memory the local models may hold (Settings ›
    /// General › Memory; refreshWiredLimit).
    var wiredLimit: WiredLimit?

    /// Settings › General › Reproducibility, as the core keeps it
    /// (refreshReproducibility): read by every job the core makes.
    var reproducibility: Reproducibility?

    /// Settings › General › Generations' names of generated assets, as
    /// the core keeps them (refreshAssetNaming).
    var assetNaming: AssetNaming?

    /// A folder's change refused or failed: said in Settings, where it was
    /// asked.
    var locationError: String?

    /// The folders not there at launch, said once.
    @ObservationIgnored var locationsWarned = false

    // Project
    var projectId: String? {
        // Another project's markups -- and list -- are not this one's.
        didSet {
            if projectId != oldValue {
                markupCopies = [:]
                assetsRead = nil
                // An MCP client works on the window in front's project.
                if EditorWindows.shared.front === self {
                    tellServerFront()
                }
            }
        }
    }

    /// The revision of the asset list last read (CoreService
    /// assetsRevision): a reload with nothing written since is skipped --
    /// an action's own reload and the core's "assets.changed" after it
    /// read a list of 16 000 two or three times, 430 ms each (2026-10-23).
    @ObservationIgnored var assetsRead: String?

    /// The app's copy of each markup's objects, by asset id, under the
    /// stamp they had (reloadAssets, followPatch): a markup of thousands
    /// travels with the asset list no more.
    @ObservationIgnored var markupCopies: [String: (stamp: String,
                                                     objects: [MarkupObject])]
        = [:]

    var projectName = ""

    var projectPath = ""

    var assets: [AssetDTO] = [] {
        didSet {
            assetIndex = Dictionary(
                assets.indices.map { (assets[$0].id, $0) },
                uniquingKeysWith: { first, _ in first })
            assetsRevision &+= 1
        }
    }

    /// Counts the list's changes: what is worked out from it is kept until
    /// it changes (stageLayerIds, timelineLayout).
    @ObservationIgnored var assetsRevision = 0

    /// The stage stack's layers' ids, for the asset and revision they were
    /// read from (activeLayer).
    @ObservationIgnored var stageLayerIdsMemo:
        (asset: String, revision: Int, ids: Set<String>)?

    /// The timeline's rows as last laid out, and what from
    /// (timelineLayout).
    @ObservationIgnored var timelineLayoutMemo:
        (key: TimelineLayoutKey, model: TimelineModel)?

    /// Where each asset is in `assets`, by id: a lookup scanned the list,
    /// and every view pass makes several -- a project of 16 000 assets, or
    /// a stack of 16 000 layers each looking up its source, multiplied
    /// them (2026-10-23).
    @ObservationIgnored var assetIndex: [String: Int] = [:]

    /// The asset list's folders, in order.
    var assetFolders: [FolderDTO] = []

    /// The project's output: what exporting it writes (ProjectOutput).
    var projectOutput = OutputSettingsDTO()

    /// The folders folded in the asset list (each opens by default).
    var closedFolders: Set<String> = []

    /// The asset whose name is being typed in the asset list.
    var renamingAsset: String?

    /// The Assets panel as THUMBNAILS -- a grid of bigger pictures, a
    /// folder opened into its own grid -- or as the list. Remembered.
    var assetsGrid: Bool = AppModel.keepsViewState
        && UserDefaults.standard.bool(forKey: AppModel.assetsGridKey) {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(assetsGrid,
                                          forKey: Self.assetsGridKey)
            }
        }
    }

    static let assetsGridKey = "view.assetsGrid"

    /// The folder the thumbnails show (nil: the top, every folder a
    /// thumbnail of its own). Gone with its folder.
    var assetsGridFolder: String?

    /// A clip or a sound played on its thumbnail (TilePlayer).
    @ObservationIgnored let tilePlayer = TilePlayer()

    /// How the Assets panel orders what it holds: by when each was
    /// imported or made, its name or its kind, either way; folders on top
    /// or among the assets. Remembered for every project.
    var assetSort: AssetSort = AppModel.storedAssetSort {
        didSet {
            if Self.keepsViewState,
               let d = try? JSONEncoder().encode(assetSort) {
                UserDefaults.standard.set(d, forKey: Self.assetSortKey)
            }
        }
    }

    static let assetSortKey = "view.assetSort"

    /// The asset list's filter: the words a row's name -- or its
    /// folder's -- has; "" lists every asset.
    var assetFilter = ""

    /// The Layers section's find (its magnifier): open, and the words.
    var layerFindOpen = false

    var layerFind = ""

    /// The match Return goes to (↑ ↓ move it).
    var layerFindMark = 0

    /// A layer the Layers section brings into sight, asked for by a count
    /// (the same layer asked again scrolls to it again).
    var layerScrollTarget: String?

    var layerScrollCount = 0

    /// Where the Layers list and its selected row are on screen (a
    /// snapshot run reads whether a layer gone to is in sight).
    @ObservationIgnored var layerListFrame: CGRect = .zero

    @ObservationIgnored var activeLayerRowFrame: CGRect = .zero

    // Prompt
    var prompt = ""

    /// Bumped when `prompt` is replaced programmatically, so the inline
    /// text view reloads it.
    var promptRevision = 0

    /// The prompt's MEDIA, staged in the row over its text, in the order
    /// they go to the model: the base (the picture to edit) leads, then
    /// the references as the row has them.
    var promptAttachments: [PromptAttachment] = []

    /// A thumbnail of the row being dragged, and the row's order when it
    /// began (ReferenceRow).
    var rowDrag: RowDrag?

    /// Their thumbnails, as they load.
    var referenceThumbs: [UUID: CGImage] = [:]

    /// The picture whose pencil the EDIT-BASE SUGGESTION points at: the
    /// first picture staged in an image prompt, not marked the base
    /// (DESIGN §10a). Gone with a click anywhere else.
    var baseHint: UUID?

    /// The row's picture whose PIN card is open (its menu's Pin at a
    /// Time, its pin badge).
    var pinEditing: UUID?

    /// A task's latest preview frame, by the asset it makes: its row's
    /// picture in Assets while it runs.
    var taskThumbs: [String: CGImage] = [:]

    /// A clip task's latest preview, by the asset it makes: the whole clip
    /// at its step, played -- Gen's tile, as the editor's stage plays it.
    var taskClips: [String: PreviewClip] = [:]

    /// The staged media the text MENTIONS, in order (a thumbnail dragged
    /// from the row into the text): one per U+FFFC of `promptMarked`.
    var promptMentions: [UUID] = []

    /// The prompt with its mentions in place: U+FFFC where each sits.
    /// Sent with the assets at those places ("inline"), the core turns a
    /// picture into what the model calls it ("<image2>").
    var promptMarked = ""

    /// The row item ACTIVE on the stage (clicked in the row): its own
    /// copy is what every panel works on; none: the stage's own work.
    var focusedReference: UUID?

    @ObservationIgnored var stageReturn: StageReturn?

    @ObservationIgnored var lastStageDrag: URL?

    /// The picture dropped on the stage, while the stage shows it: it
    /// drags back into the prompt from the band around it, as a result
    /// does -- so a base taken out of the prompt can be put back.
    var stageBaseURL: URL?

    /// The base of the generation in flight: compared against (B) when
    /// its result lands. `fitted`: the engine edits it, so it is cropped
    /// to the result's frame and lines up with it (CanvasFit).
    var generationBase: (image: CGImage, label: String,
                                 fitted: Bool)?

    var negative = ""

    var intent: IntentInfo?

    // Generation settings (the simple-mode drawer)
    /// What to make: a picture or a clip.
    var modality: Modality = .image

    /// The model field: "" is AUTO -- the core's pick for the modality and
    /// for what Start does (generate, or edit when pictures are attached;
    /// `auto`) -- else a model, which runs for both (editing only if it
    /// can; otherwise the pictures stay compare-only).
    var modelChoice = ""

    /// The Video card runs the MULTI-SHOT PLANNER (DESIGN §4aa): its
    /// rows, its page in the Prompt Editor, Start making its plan. The
    /// model field's choice is kept beneath it.
    var plannerOn = false

    /// The row holds the plan's references, the card its shape
    /// (syncPlannerSide): the words' own kept meanwhile.
    @ObservationIgnored var rowIsPlans = false
    @ObservationIgnored var wordsSide: WordsSide?

    /// The tab of words last open: what the box holds while a plan's is.
    @ObservationIgnored var lastWordsTab: UUID?

    /// The box held a plan when a text asset opened the editor: back to
    /// it as the editor goes.
    @ObservationIgnored var boxWasPlan = false

    /// The agent's session setting a video prompt up as a multi-shot plan
    /// (the Prompt Editor's To Multi-shot Plan), while it works.
    var planMaking: String?

    /// The plan open in this window (Simple/Planner.swift).
    @ObservationIgnored let planner = PlannerModel()

    /// Auto's picks, by modality and op (core auto_models).
    var auto: [String: [String: AutoChoice]] = [:]

    /// The output size: a preset (size class, orientation and, unless
    /// square, aspect ratio), or a CUSTOM size -- typed, or the base's
    /// own, taken when a base comes into the prompt. A custom size sets
    /// the orientation itself and has no aspect ratio to pick.
    var orientation: Orientation = .landscape

    var aspectRatio: AspectRatio = .threeTwo

    var sizeClass: SizeClass = .standard

    var customSize: PixelSize?

    /// The custom size is the base's own (adoptBaseSize), not one the
    /// user chose: the assistant is not told it (an edit follows its
    /// base anyway).
    var sizeIsBase = false

    var preference: Preference = .balanced

    /// Favor's Custom: each model's option values (`tuningKey`), kept
    /// between launches, and the preset Custom starts from (and sends
    /// with them).
    var customTunings: [String: Tuning] = AppModel.loadCustomTunings()

    var customBase: Preference = .balanced

    /// The options the Custom panel draws, for the model Start runs.
    var tuningInfo: TuningInfo?

    /// The Custom panel is open.
    var showsTuning = false

    /// The model the intro's tour shows Custom's panel for, in its demo
    /// window -- in place of the one Start would run. Never Start's: the
    /// tour's Start is shown, not run.
    var tourModel: String?

    /// The Prompt Editor's popover of the generation card's settings (its
    /// toolbar's button) -- Tune's options open inside it.
    var showsGenerationSettings = false

    /// It was open when the mouse last went down. The popover shuts itself
    /// on a press outside it -- on the very control that opens it, too --
    /// before that click lands; asked then whether to open, a click on
    /// Custom saw it shut and opened it again.
    @ObservationIgnored var tuningOpenAtPress = false

    @ObservationIgnored var tuningPressWatch: Any?

    var seedText = ""      // empty = random

    /// A clip's length: a preset, in seconds as offered, or -- nil -- a
    /// length typed in the Length field, kept as `clipCustomFrames`.
    /// Either is made as the nearest length the video model makes
    /// (`clipFrames`: 17n + 5 frames for H3).
    var clipSeconds: Int? = AppModel.defaultClipSeconds

    var clipCustomFrames: Int?

    static let clipLengths = [2, 3, 5, 10, 15]

    static let defaultClipSeconds = 5

    var clipLengthStyle = AppModel.storedClipLengthStyle {
        didSet { Self.keep(clipLengthStyle.rawValue, as: "clip.length_style") }
    }

    /// A clip made from references keeps the first sound reference as
    /// its soundtrack -- a music video's song, as it is -- rather than the
    /// one generated with its picture.
    var keepSongSound = true

    /// A clip made KEEPS ITS LATENTS with it (the generation card's
    /// Latents row; DESIGN §4e): a continuation can then carry on from
    /// them -- the model's own frames and sound -- not only from its
    /// picture and sound read again. Off by default: they take room in
    /// the project.
    var keepLatents = false

    /// The generation card's Background row: a picture made on a
    /// TRANSPARENT background, where its model can (Qwen-Image 2.1's
    /// RGBA; DESIGN §6c) -- an object alone, ready for To 3D.
    var transparentBackground = false

    /// A clip past its model's trained size (768P for MiniMax H3), its
    /// refiner here, is DRAFTED there and REGENERATED at the size by
    /// Open-H3-Regenerate-2K -- the default -- or, off, made at the size
    /// in ONE PASS, as the model makes any length (the generation card's
    /// High-res pass row; the request's `regenerate`: DESIGN §4q).
    var regenerateHighRes = true

    /// The prompt asset the box's words came from (DESIGN §10c): one used
    /// in the box, or the one the last Start captured. Start gives it
    /// back to the core, which keeps it for the same words, changes it in
    /// place while nothing is made from it, or makes a new one.
    var promptAssetId: String?

    /// The name the person gave the box's prompt (the Prompt Editor's
    /// tab, DESIGN §10c) while it is in no prompt asset yet: Start names
    /// the prompt it captures so. One in Assets is named there
    /// (`promptTabName`).
    var promptName: String?

    /// A song's plan: the score it writes before it sings.
    var songPlan: SongPlan = .full

    /// The longest a song may run, in seconds; nil: as long as the model
    /// makes it (it ends the song itself, up to its cap -- YuE2's six
    /// minutes).
    var songSeconds: Int?

    static let songLengths = [30, 60, 120, 240]

    /// Sound CAPTURED into a blank composition of sound alone (DESIGN
    /// §7b): the sources there, the one chosen (its id), and the
    /// recording's state as the core reports it (Capture.swift).
    var captureSources: [CaptureSourceDTO] = []

    var captureSource = ""

    var capture = CaptureStateDTO()

    @ObservationIgnored var capturePoll: Task<Void, Never>?

    /// What the attach menu is capturing for the prompt's row: a sound,
    /// or the camera (AttachCapture.swift) -- or a VOICE-OVER recorded
    /// onto the timeline on the stage (VoiceOver.swift).
    var attachCapture: AttachCapture?

    /// The voice-over's: the composition it records onto, the microphone,
    /// the frame a take under way started at (nil: none is), the player's
    /// mute before it, the takes landed and where the last one went.
    var voiceOverComposition: String?

    var voiceOverSource = ""

    var voiceOverFrom: Int?

    @ObservationIgnored var voiceOverMutedBefore = false

    var voiceOverTakes = 0

    var voiceOverLast: Int?

    /// The host time the player last said a cued start began at (the
    /// snapshot hooks print it).
    @ObservationIgnored var lastCue: Double?

    /// The row item a capture just became, while the card flies into its
    /// thumbnail (ComposerStack's ghost): hidden until it lands there.
    var capturedItem: UUID?

    /// That thumbnail's frame in the prompt card: where the ghost goes.
    var capturedThumbFrame: CGRect?

    /// Where the capture's card lies in the prompt card: what its ghost
    /// flies from.
    @ObservationIgnored var attachCardFrame: CGRect = .zero

    /// The (+)'s asset picker open (a scripted run's).
    var pickingReference = false

    var camera = CameraStateDTO()

    @ObservationIgnored var cameraPoll: Task<Void, Never>?

    /// The asset VIEWED from the list -- a single click -- and the one to
    /// return to when it leaves: the ACTIVE one (nil: an empty stage).
    var viewedAsset: String?

    @ObservationIgnored var viewReturn: String?

    /// Where the asset list and the stage card are in the window (top-left
    /// origin): a click outside both ends a viewing (endViewingIfOutside).
    @ObservationIgnored var assetListFrame: CGRect = .zero

    @ObservationIgnored var stageCardFrame: CGRect = .zero

    /// The bar under the card -- the compare bar, or a clip's scrubber,
    /// transport, Grab Frame and Continue: the stage's own, so a click on
    /// it leaves a viewing as it is.
    @ObservationIgnored var stageBarFrame: CGRect = .null

    /// The stage card off the desk: 0 on it, 1 lifted -- larger, faded
    /// out. A viewed asset is put down with it, and taken off.
    var stageLift = 0.0

    /// The anonymous session's owner lock (a file descriptor held while
    /// this Valtz runs it; -1 none): AppModel.removeOrphanSessions.
    @ObservationIgnored var sessionLock: Int32 = -1

    /// About how long SPEECH runs (MOSS-TTS, DESIGN §4g), in seconds; nil:
    /// as long as its words take.
    var speechSeconds: Int?

    static let speechLengths = [5, 10, 20, 30, 60]

    /// The output shape of the modality not in use, for when it comes
    /// back: pictures and clips are shaped apart (a clip starts
    /// landscape, 16:9, at the Draft size).
    var otherShapes: [Modality: OutputShape] = [:]

    /// Which composer panel is open (at most one).
    var openPanel: ComposerPanel?

    /// The Crop card's zoom: X and Y together, their ratio kept (the
    /// lock between them), or apart. Remembered between launches.
    /// Information's W and H held to their ratio (its lock): a typed or
    /// jogged one scales the other.
    var selectionAspectLocked = false

    var cropZoomLocked = !AppModel.keepsViewState || UserDefaults.standard
        .object(forKey: AppModel.cropZoomLockKey) as? Bool ?? true {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(cropZoomLocked,
                                          forKey: Self.cropZoomLockKey)
            }
        }
    }

    static let cropZoomLockKey = "crop.zoomLocked"

    /// The TIMELINE in the prompt's place (DESIGN §10a Timeline): asked
    /// for (its switch beside the box), shown while the stage works on a
    /// timeline or a still with pages (`timelineOpen`).
    var timelineWanted = false

    /// Settings › General › Generations (DESIGN §10a Timeline): a result
    /// LANDING as a new layer of a composition that holds something
    /// already slides the timeline in for the prompt -- or does nothing;
    /// the switch back to the prompt flashes once when the timeline came
    /// by itself; the inspector opens on Assets as tasks reach two
    /// (revealTasks), and as the results made reach two (off unless
    /// checked). Kept between launches -- a scripted snapshot run takes
    /// VALTZ_SNAPSHOT_LANDING's instead ("timeline=off,flash=on,
    /// tasks=off,results=on"), saving nothing.
    var landingOpensTimeline = AppModel.storedLanding(
        "timeline", default: true) {
        didSet { Self.keep(landingOpensTimeline, as: "landing.timeline") }
    }

    var landingFlashesSwitch = AppModel.storedLanding(
        "flash", default: true) {
        didSet { Self.keep(landingFlashesSwitch, as: "landing.flash") }
    }

    var revealsTasks = AppModel.storedLanding("tasks", default: true) {
        didSet { Self.keep(revealsTasks, as: "landing.tasks") }
    }

    var revealsResults = AppModel.storedLanding("results", default: false) {
        didSet { Self.keep(revealsResults, as: "landing.results") }
    }

    /// A generated CLIP landing on the stage plays at once (on, as ever)
    /// -- muted at first if asked (`mutesNewClips`, off; only while it
    /// plays by itself). What is put on the stage by hand plays as before.
    var autoplaysNewClips = AppModel.storedLanding("autoplay",
                                                   default: true) {
        didSet { Self.keep(autoplaysNewClips, as: "landing.autoplay") }
    }

    var mutesNewClips = AppModel.storedLanding("muted", default: false) {
        didSet { Self.keep(mutesNewClips, as: "landing.muted") }
    }

    var clipPlacement = AppModel.storedPlacement {
        didSet { Self.keep(clipPlacement.rawValue, as: "landing.place") }
    }

    var landingFit = AppModel.storedLandingFit {
        didSet { Self.keep(landingFit.rawValue, as: "landing.fit") }
    }

    /// Where a generated PICTURE lands on a still (Settings › General ›
    /// Generations): a new layer on the page shown (the default, as ever),
    /// or a NEW PAGE of its own, added after the last -- the stage going
    /// to it (core Controller::place_result's `new_page`). Kept between
    /// launches -- a snapshot run takes VALTZ_SNAPSHOT_LANDING's
    /// "pictures=on".
    var picturesOnNewPage = AppModel.storedLanding("pictures",
                                                    default: false) {
        didSet { Self.keep(picturesOnNewPage, as: "landing.pictures") }
    }

    var promptHistory = AppModel.storedPromptHistory() {
        didSet { Self.keep(promptHistory.rawValue, as: "prompt.history") }
    }

    /// PROCEDURAL's size and length (its card): what its programs are
    /// drawn at unless the person asks the writer for another -- a still,
    /// or a clip of so many seconds at the project's rate. Kept between
    /// launches.
    var proceduralWidth = UserDefaults.standard
        .object(forKey: "procedural.width") as? Int ?? 1280 {
        didSet { Self.keep(proceduralWidth, as: "procedural.width") }
    }

    var proceduralHeight = UserDefaults.standard
        .object(forKey: "procedural.height") as? Int ?? 720 {
        didSet { Self.keep(proceduralHeight, as: "procedural.height") }
    }

    /// 0: a still.
    var proceduralSeconds = UserDefaults.standard
        .object(forKey: "procedural.seconds") as? Double ?? 0 {
        didSet { Self.keep(proceduralSeconds, as: "procedural.seconds") }
    }

    /// Its programs make a 3-D SCENE (media/program-scene.h): their
    /// three.js taken as a 3-D composition, not drawn as pictures.
    var proceduralScene = UserDefaults.standard
        .object(forKey: "procedural.scene") as? Bool ?? false {
        didSet { Self.keep(proceduralScene, as: "procedural.scene") }
    }

    /// The drawings put on the stage as they landed (showProgramDrawn):
    /// each once -- and the programs' jobs watched as they drew, which
    /// view their own as they land.
    @ObservationIgnored var programsShown: Set<String> = []

    @ObservationIgnored var programJobsWatched: Set<String> = []

    /// Render Again's sheet (Assets' menu), while it is open.
    var renderAgain: RenderAgainForm?

    var pointingDevice = AppModel.storedPointingDevice {
        didSet {
            Self.keep(pointingDevice.rawValue, as: "pointer.device")
            StageScroll.device = pointingDevice
        }
    }

    var launchAppearance = AppModel.storedLaunchAppearance {
        didSet {
            Self.keep(launchAppearance.rawValue, as: "appearance.launch")
        }
    }

    @ObservationIgnored var promptWordsBy: [String: PromptWords] = [:]

    @ObservationIgnored var agentWordsSent: PromptWords?

    /// The switch back to the prompt asked to flash, once it is shown
    /// (TimelineSwitch takes it): the timeline came by itself.
    var switchFlash: Date?

    /// What the landings did, for the snapshot summary: the timeline
    /// opened by itself, the switch flashed, Assets shown for a result.
    @ObservationIgnored var landingCounts = (timeline: 0, flash: 0,
                                             results: 0)

    /// The timeline's rows of layers in view (its ⌃ ⌄), remembered
    /// between launches (not by a scripted snapshot run).
    var timelineRows = AppModel.storedTimelineRows {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(timelineRows,
                                          forKey: Self.timelineRowsKey)
            }
        }
    }

    /// The TRACK VIEW (DESIGN §10a Timeline): the layers laid in tracks,
    /// as a traditional editor shows them -- remembered as the rows are.
    var timelineTracks = AppModel.storedTimelineTracks {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(timelineTracks,
                                          forKey: Self.timelineTracksKey)
            }
        }
    }

    /// The timeline's headers' column, as dragged at its edge: longer
    /// names, or more of the time -- remembered as the rows are.
    var timelineNameWidth = AppModel.storedTimelineNameWidth {
        didSet {
            if Self.keepsViewState {
                UserDefaults.standard.set(Double(timelineNameWidth),
                                          forKey: Self.timelineNameWidthKey)
            }
        }
    }

    static let timelineNameWidthKey = "view.timelineNameWidth"

    static let timelineTracksKey = "view.timelineTracks"

    static let timelineRowRange = 1...12

    static let timelineRowsKey = "view.timelineRows"

    /// The timeline's zoom: how many times the whole of it fits (1: all
    /// of it in view).
    var timelineZoom = 1.0

    /// The timeline's SCISSORS: a click on a clip cuts it there.
    var timelineCutting = false

    /// The file panels' folders kept for this session only (an anonymous
    /// one's attachments and exports; FileHistory).
    @ObservationIgnored var sessionPanelFolders: [String: URL] = [:]

    /// Layer folders folded shut, in the Layers section and the timeline
    /// ("<composition>/<folder>"): how they are looked at, not kept.
    var foldedLayerFolders: Set<String> = []

    /// A long prompt stays three rows tall and scrolls, instead of the
    /// box growing with it (to half the window).
    var promptCompact = false

    /// The box was made compact by a tray opening -- Adjust, Crop, Trim,
    /// or the generation card short of room -- not by its own toggle: it
    /// grows back when that tray goes.
    @ObservationIgnored var compactForPanel = false

    /// The editor's height and, of it, the picture's above the cards --
    /// the stage's slot, or the mark and the room around it -- as last
    /// laid out (SimpleView): what a tray opening would leave it.
    @ObservationIgnored var editorRoom: CGFloat = 0

    /// The composer's width as laid out, the column it is given, and each
    /// drawer's content as laid out (the snapshot summary's `composer=`):
    /// the composer is never wider than its column.
    @ObservationIgnored var composerWidth: CGFloat = 0

    @ObservationIgnored var composerColumn: CGFloat = 0

    @ObservationIgnored var drawerWidths: [String: CGFloat] = [:]

    /// The tray's cards' headers as their scroll view last said (the
    /// summary's `headers=`), and its ‹ › in the window (`headerScroll=`).
    @ObservationIgnored var trayHeaders = "-"

    @ObservationIgnored var trayScrollFrame: CGRect = .null

    @ObservationIgnored var stageRoom: CGFloat = 0

    @ObservationIgnored var markRoom: [Int: CGFloat] = [:]

    /// The share of the editor's height the picture keeps while the
    /// generation card is open; short of it, the box goes to its three
    /// rows.
    static let pictureShare: CGFloat = 0.3

    /// The person sized the box (its own button) with the generation card
    /// open: the card's room leaves it so until a tray opens or closes.
    @ObservationIgnored var promptSizeChosen = false

    @ObservationIgnored var roomCheckQueued = false

    /// IMMERSIVE prompt editing (View › Edit Prompt in Full; PromptStudio):
    /// the prompt the window's height under a toolbar of its own, the
    /// stage a small preview at the top left, the cards put away -- and
    /// several prompts open, as tabs. The ACTIVE tab is the prompt itself
    /// (`prompt`, `promptMarked`, ...); the others wait in `promptTabs`.
    /// Back in the box, the prompt is the tab last open.
    var promptImmersive = false

    /// The editor is being EDITED: something typed (or styled) in it
    /// since it opened. Then a click on an asset only views it in the
    /// small stage, the editor kept; a double-click (to work on it) still
    /// takes the editor away.
    var editorEdited = false

    /// The Prompt Editor's toolbar's foot, in the window: the small stage
    /// keeps a margin under it.
    var editorToolbarBottom: CGFloat = 0

    var promptTabs: [PromptTab] = []

    var activePromptTab = 0

    /// The tab whose name is being typed in its header, if any.
    var renamingPromptTab: UUID?

    /// The prompt box as it was when the editor opened: what it stays when
    /// the editor goes from a do-not-apply tab (closing tabs never
    /// changes it).
    @ObservationIgnored var boxTab: PromptTab?

    /// Markdown drawn as it reads (PromptMarkdown: bold bold, its markers
    /// hidden away from the caret) -- or the text as typed. Kept between
    /// launches.
    var promptMarkdown = UserDefaults.standard
        .object(forKey: "promptMarkdown") as? Bool ?? true {
        didSet { Self.keep(promptMarkdown, as: "promptMarkdown") }
    }

    /// The stage's corners rounded (View › Round Stage Corners) -- or
    /// square, to see a picture's own corners. Kept between launches.
    var roundStageCorners = UserDefaults.standard
        .object(forKey: "roundStageCorners") as? Bool ?? true {
        didSet { Self.keep(roundStageCorners, as: "roundStageCorners") }
    }

    /// The inspector's sections STACKED -- each under a header that folds
    /// it, several open at once, as an image editor's panels -- or one at
    /// a time, picked in its navigation row (the default). Kept between
    /// launches.
    var inspectorStacked = UserDefaults.standard
        .object(forKey: "inspectorStacked") as? Bool ?? false {
        didSet { Self.keep(inspectorStacked, as: "inspectorStacked") }
    }

    /// Stacked, the sections folded to their header. Kept between
    /// launches.
    var inspectorFolded: Set<InspectorTab> = Set(
        (UserDefaults.standard.stringArray(forKey: "inspectorFolded") ?? [])
            .compactMap(InspectorTab.init(rawValue:))) {
        didSet {
            Self.keep(inspectorFolded.map(\.rawValue).sorted(),
                      as: "inspectorFolded")
        }
    }

    /// Stacked, the open sections' shares of the height (each 1 until a
    /// divider between two is dragged; a double-click on one evens them).
    /// Kept between launches.
    var inspectorWeights: [InspectorTab: Double] = Dictionary(
        uniqueKeysWithValues: ((UserDefaults.standard
            .dictionary(forKey: "inspectorWeights") as? [String: Double])
            ?? [:]).compactMap { k, v in
                InspectorTab(rawValue: k).map { ($0, v) }
            }) {
        didSet {
            Self.keep(Dictionary(uniqueKeysWithValues: inspectorWeights.map {
                ($0.key.rawValue, $0.value)
            }), as: "inspectorWeights")
        }
    }

    /// Stacked, each open section's height as laid out: what a divider's
    /// drag turns into shares.
    @ObservationIgnored var inspectorHeights: [InspectorTab: CGFloat] = [:]

    /// The text view being written in -- the prompt's, or the Prompt
    /// Editor's suggestion beside it: what the toolbar's B / I / U format.
    @ObservationIgnored weak var promptTextView: NSTextView?

    /// The prompt box's own text view (not the suggestion's): what ⌘1 to
    /// ⌘4 put the keyboard in.
    @ObservationIgnored weak var promptBox: NSTextView?

    // Adjustments (simple mode): of the picture on the stage
    /// Applied live to what the stage shows, and RECORDED ON THE IMAGE as
    /// its modifier (core project::Modifier) -- never baked into its
    /// file: they are applied when a file is made from it (Save..., an
    /// export) and, for the picture to edit, when the model receives it
    /// (the result's recipe records them). Layers will come; a set of
    /// adjustments may then apply to one of them only.
    /// For a CLIP on the stage it is what the clip shows at the frame on
    /// screen: its adjustment track's value there (`clipAdjustKeys`).
    var adjustments = ImageAdjustments() {
        didSet {
            if adjustments != oldValue && !keyedStage { renderAdjusted() }
        }
    }

    /// The write of `adjustments` to the asset, a moment after the last
    /// change (a slider drag is many changes).
    var persistTask: Task<Void, Never>?

    // Crop and trim (simple mode): of what is on the stage
    /// The Crop panel's crop and rotation of the picture on the stage --
    /// like the adjustments, RECORDED ON THE IMAGE as its "crop" modifier
    /// and made real only where pixels leave Valtz. The stage lays it
    /// out live (`stageCropPlacement`).
    /// For a clip, its crop track's value at the frame on screen.
    var crop = CropSpec() {
        didSet { if crop != oldValue && !keyedStage { cropChanged() } }
    }

    /// A CLIP's adjustments and crop are tracks of keyframes (core
    /// media/keyframes.h): it starts with one key at its first frame, and
    /// the values between keys are interpolated linearly. The panels show
    /// and edit the values at the frame on screen.
    var clipAdjustKeys = Keyframes<ImageAdjustments>()

    var clipCropKeys = ClipCrop()

    /// The parts of the look a held Bypass button leaves out of what the
    /// stage shows -- only the showing: nothing recorded changes, and
    /// letting go shows them again.
    var bypassed: Set<KeyTrack> = []

    /// The Color panel's Bypass held: the stage shows the selected layer
    /// without its color mixer, the Adjust panel's values kept (and
    /// Adjust's Bypass keeps the mixer).
    var mixBypassed = false

    /// The Grade panel's Bypass held: the stage shows the selected layer
    /// without its color grade, the other panels' values kept.
    var gradeBypassed = false

    /// The Color panel's TARGET tool (ColorMixer.swift): a press on the
    /// stage reads the colour there and puts its hue's points on the
    /// curves, a drag moves them -- across its saturation, up and down its
    /// luminance, with ⌘ its hue.
    var colorTargeting = false

    /// The hue the target tool's drag works on, marked across the planes
    /// while it lasts.
    var colorTargetHue: Double?

    /// The target tool's drag under way.
    @ObservationIgnored var colorTargetDrag: ColorTargetDrag?

    /// The layer of the picture on the stage that the panels and a
    /// generation work on ("" is the bottom one; core project::Layer).
    var selectedLayer = ""

    /// NO layer selected -- ⌘D on a timeline (deselectLayer) -- on the
    /// composition with this id: nothing marked on the stage before or
    /// after a clip, the panels waiting, a result landing on top. Lapses
    /// when another is on the stage; a layer chosen ends it.
    var layerDeselectedOn: String?

    /// The layers selected in the layer editor (⌘-click adds one): the
    /// selected one among them; two can be merged.
    var selectedLayers: Set<String> = []

    /// The markup toolbar's tool, settings and work in hand.
    let markup = MarkupState()

    /// The inspector's section: the picture's information, or its layers.
    var inspectorTab: InspectorTab = .info

    /// Information › Canvas › Change…: the Canvas Size popover is open.
    var showsCanvasSize = false

    /// Information's sound, intermediate-format and colour-space popovers,
    /// open.
    var showsAudioFormat = false

    var showsIntermediate = false

    var showsColorSpace = false

    @ObservationIgnored var compositing = false

    @ObservationIgnored var compositeAgain = false

    /// The scale the next draw asked for meanwhile is made at: the
    /// largest asked (a draw at the picture's size wins over a live one).
    @ObservationIgnored var compositeAgainScale = 0.0

    /// THE LOOK MOVING -- a slider dragged, the target tool: when it last
    /// changed; whether the stage shows a draw at the viewport's size,
    /// which one at the picture's own replaces once the look rests; and
    /// that rest's wait.
    @ObservationIgnored var lookMovedAt: CFTimeInterval = 0

    @ObservationIgnored var stageDrawnSmall = false

    @ObservationIgnored var lookRestTask: Task<Void, Never>?

    /// A picture without a stack (the Adjust and Color panels' own draw):
    /// one draw at a time, the next at the scale asked meanwhile; and its
    /// picture kept smaller -- by powers of two -- for its live draws.
    @ObservationIgnored var adjustRendering = false

    @ObservationIgnored var adjustAgainScale = 0.0

    @ObservationIgnored var originalLevels:
        (of: ObjectIdentifier, levels: [Int: CGImage])?

    /// A snapshot run's count of the look's draws shown: live ones, ones
    /// at the picture's size, and when the last came (VALTZ_SNAPSHOT_COLOR
    /// `sweep:`).
    @ObservationIgnored var lookDraws = (small: 0, full: 0,
                                         shownAt: CFTimeInterval(0))

    var clipKeysPersistTask: Task<Void, Never>?

    /// The GUIDES over what the stage shows -- a picture, a clip, a
    /// preview (View › Show Guides). Kept between launches.
    var showsGuides = UserDefaults.standard
        .object(forKey: "showsGuides") as? Bool ?? false {
        didSet { Self.keep(showsGuides, as: "showsGuides") }
    }

    /// Guides set by hand, by the asset they were set on (in its pixels);
    /// any other's are the thirds. The project's view state keeps them
    /// ("guides"): saved with it.
    var guideSets: [String: GuideSet] = [:]

    /// Where what the guides measure lies on the stage's card (points
    /// from its top left): the picture's canvas, as zoomed and panned.
    var stageCanvasRect: CGRect?

    /// Where a ZOOMED clip's frame lies on the card (points from its top
    /// left); nil while it is fitted -- the card, as the player fits it.
    var stageVideoRect: CGRect?

    /// A guide whose number is being typed over (GuideMarks) -- its
    /// triangle then dragged, `guideDragging`, meanwhile.
    var guideEditing: GuideRef?

    var guideDragging: GuideRef?

    /// Markup moved snaps to the guides (the markup toolbar's magnet).
    /// Kept between launches.
    var snapsToGuides = UserDefaults.standard
        .object(forKey: "snapsToGuides") as? Bool ?? false {
        didSet { Self.keep(snapsToGuides, as: "snapsToGuides") }
    }

    /// Each picture to edit's crop, by file, as `baseAdjustments`.
    @ObservationIgnored
    var baseCrops: [String: CropSpec] = [:]

    var cropPersistTask: Task<Void, Never>?

    /// The selected layer's MARKS in what it shows (DESIGN §6a: a layer's
    /// time) -- in its source's own frames, a sound's milliseconds.
    var trim = TrimSpec() {
        didSet { if trim != oldValue { scheduleTrimPersist() } }
    }

    /// Where the selected layer STARTS on the timeline, in its frames.
    var trimOffset = 0 {
        didSet { if trimOffset != oldValue { scheduleTrimPersist() } }
    }

    /// The selected layer's SPEED and SOUND (DESIGN §6a) -- the Trim
    /// panel's rows -- keyed from its own start as its look is; and its
    /// pitch following its speed (a tape's) or held.
    var layerSpeed = Keyframes<LayerSpeed>() {
        didSet { if layerSpeed != oldValue { scheduleTrimPersist() } }
    }

    var layerSound = Keyframes<LayerSound>() {
        didSet { if layerSound != oldValue { scheduleTrimPersist() } }
    }

    var pitchFollowsSpeed = false {
        didSet {
            if pitchFollowsSpeed != oldValue { scheduleTrimPersist() }
        }
    }

    /// Its reverb's room -- pre-delay and size, the layer's own, not
    /// keyed (the Audio panel's).
    var layerRoom = ReverbRoom() {
        didSet { if layerRoom != oldValue { scheduleTrimPersist() } }
    }

    /// Its field -- bass mono and crossfeed, the layer's own, not keyed
    /// (the Audio panel's Space).
    var layerField = SoundField() {
        didSet { if layerField != oldValue { scheduleTrimPersist() } }
    }

    var trimPersistTask: Task<Void, Never>?

    /// The frame the clip on the stage shows (its player reports it).
    var videoFrame = 0

    /// File › Insert Valtz Mark being drawn (insertValtzMark): the menu
    /// item off meanwhile.
    var insertingMark = false

    /// The page of the still on the stage it shows and the panels work on,
    /// from 0 (DESIGN §6a).
    var stagePage = 0

    /// Asks the stage's player to show a frame. Only the clip on the
    /// stage when it was sent takes it: putting another there clears it
    /// (`forgetVideoCommand`).
    var videoCommand: VideoCommand?

    /// The last command's token: counted on through a session's reset
    /// and a cleared command, so a player that took one never mistakes a
    /// new one for it.
    @ObservationIgnored var videoCommandSerial = 0

    /// The stage's player's rate, as it reports it (0 is paused).
    var videoRate: Float = 0

    /// Its sound off, as it reports it (the transport's mute button).
    var videoMuted = false

    /// The layers the Trim panel's values and the keyed tracks were read
    /// from (loadTrim, loadClipTracks): written back onto that layer only.
    @ObservationIgnored var trimLayer: String?

    @ObservationIgnored var clipTracksLayer: String?

    /// The Trim panel's values as loaded: only what has changed in the
    /// panel since is written back (persistTrim).
    @ObservationIgnored var trimLoaded = TrimValues()

    /// The last frame of the clip on the stage, as its player knows it.
    var videoLastFrame: Int?

    /// The latest result as generated, before adjustments.
    var stageOriginal: CGImage?

    /// The picture to edit as read, before adjustments (on the stage while
    /// `stageBaseURL` is set).
    var stageBaseOriginal: CGImage?

    /// Each picture to edit's adjustments, by file: what Start lays on it.
    /// Not observed -- read at Start, and when the picture returns to the
    /// stage.
    @ObservationIgnored
    var baseAdjustments: [String: ImageAdjustments] = [:]

    /// Its asset: what share and the inspector act on in simple mode.
    var stageAssetId: String?
    /// The 3-D viewport's state: the scene on the stage, how it is seen,
    /// what is selected (DESIGN §6c).
    let scene3D = SceneViewState()

    /// What a generated clip's landing put on the stage (the clip, or
    /// the composition it went into): muted or not, as Settings › General
    /// › Generations say.
    var landedClip: String?

    /// What the stage's player starts playing BY ITSELF (DESIGN §10a):
    /// a generated clip landing in the editor's sight, as Settings ›
    /// General › Generations say, and an asset PREVIEWED -- viewed from
    /// Assets, a made clip's Show on Stage -- each once, as its player is
    /// made (`stageAutoplayed`). Anything else put on the stage waits,
    /// still, and so does the stage made again: the Log or the Atlas left,
    /// the Prompt Editor opened or shut. Every player made played, so
    /// coming back from the Log started the timeline (2026-11-02).
    var autoplayAsk: String?

    /// Where the CURRENT STATE shows -- the result as it is now (adjusted,
    /// its stack composed), or the picture to edit: A, B after a swap,
    /// nil while history states hold both sides (it is then kept aside,
    /// drawn as it changes, and Return to Current brings it back).
    var currentSlot: StageSlot? = .a

    @ObservationIgnored var currentAside: (image: CGImage,
                                                   fit: CanvasFit,
                                                   label: String,
                                                   surface: IOSurface?)?

    /// The canvas the compare lines its pictures up on: the current
    /// state's pixel grid, kept while history states hold both sides.
    @ObservationIgnored var stageCanvas: CGSize?

    /// The generation history, oldest first (core project::HistoryEntry).
    var history: [HistoryEntryDTO] = []

    /// Turned on by hand (its button), B or not.
    var compareEngaged = false

    /// B while the compare is off: what turning it on brings back.
    @ObservationIgnored var parkedB: ParkedSide?

    var adjustTask: Task<Void, Never>?

    // Assistant
    var enhanceJob: String?

    /// The suggestion as far as the assistant has written it (the core's
    /// assist.partial), shown while it writes; `enhanced` once it is done.
    var enhanceDraft = ""

    /// The tab the running suggestion is for (nil: the box, no tabs).
    var enhanceTab: UUID?

    /// The model the running suggestion is written for.
    var enhanceFor = ""

    var enhanced: EnhancedPrompt?

    /// In the Prompt Editor both prompts are kept, the original and the
    /// enhanced: Start uses the enhanced one while this is on.
    var promptUsesEnhanced = false

    /// The words the running suggestion is written from, and the enhanced
    /// prompt it replaces -- back if it is stopped or fails.
    @ObservationIgnored var enhanceFrom = ""
    @ObservationIgnored var enhancedBefore: EnhancedPrompt?

    /// The two prompts as the editor was left with, the enhanced one in
    /// the box: the editor opened again on the same words has both.
    @ObservationIgnored var appliedEnhancement: AppliedEnhancement?

    /// The generation last begun was made from the enhanced prompt, the
    /// original still the box's.
    @ObservationIgnored var begunEnhanced = false

    /// What an enhanced prompt is written in ("en" | "zh") and, for
    /// Ideogram 4.6, as ("json" | "plain"): the full editor's choice, the
    /// last one kept.
    var promptLanguage = AppModel.storedPromptLanguage {
        didSet { Self.keep(promptLanguage, as: "prompt.language") }
    }

    var promptForm = AppModel.storedPromptForm {
        didSet { Self.keep(promptForm, as: "prompt.form") }
    }

    // Jobs
    var jobs: [String: JobInfo] = [:]

    /// Exports running, and where each one goes.
    var exportJobs: [String: URL] = [:]

    var exportShow: ExportShow?

    /// The task the STAGE WATCHES -- its preview, its phase and time; nil
    /// while the stage shows anything else (the task runs on: Assets
    /// lists it, T0, T1, ...; a click there watches it again).
    var generationJob: String?

    /// The stage FOLLOWS THE QUEUE (DESIGN §3a): from a Start on it
    /// watches the generation running now -- the one ahead of those queued
    /// after it, then each as it starts -- until something else is put on
    /// the stage (`putOnStage`: an asset set active or viewed, a project
    /// opened), which it then keeps. Watching the newest, queued, it
    /// showed no preview until the queue had drained to it.
    @ObservationIgnored var followsQueue = false

    /// The task Start began last: its prompt, captured, is the box's.
    @ObservationIgnored var lastBegun: String?

    /// The TASK QUEUE (DESIGN §3a): this project's generations, upscales
    /// and exports, in the order they run -- the core's list.
    var tasks: [TaskDTO] = []

    /// What the app keeps of each task it started (TaskContext), by job.
    @ObservationIgnored var taskContexts: [String: TaskContext] = [:]

    /// When Start began it, and whether it makes a clip.
    var generationStarted: Date?

    /// When the running generation should end, by the core's estimate
    /// (JobPhase.left): nil until a count has passed 5%. Kept between
    /// events that carry none.
    var generationEnds: Date?

    /// What the running generation makes: a picture, a clip or a song.
    var generationKind: Modality = .image

    var liveStep = 0

    var liveSteps = 0

    /// A clip refined after its preview (MAGI-2's): the refine's steps,
    /// after the preview's `liveSteps`; 0 for none.
    var liveRefineSteps = 0

    var stage = ViewerState()

    /// Simple mode shows no result area until the first preview arrives.
    var stageVisible = false

    /// A finished clip plays again and again (the bar under the stage),
    /// rather than once.
    var loopClips = false

    /// Bumped to play the mark's light sweep once (MarkView).
    var markSweep = 0

    /// The screens whose mark has swept since the launch: the editor's,
    /// Gen's and the trainer's empty stages, each once.
    var startupSweepsDone: Set<String> = []

    var lastStageResult: (image: CGImage, label: String)?

    /// The notice floating over the composer (SimpleView's NoticeCapsule):
    /// what just happened, a warning, or an error -- for a few seconds.
    var notice: Notice?
    /// A big file's import told in the notice -- its job and the words
    /// shown -- so its end takes the notice away (not left at "98%").
    var importNotice: (job: String, text: String)?
    /// A movie of several audio tracks being imported: which one to keep,
    /// asked in a floating card (AudioTrackChooser), answered through
    /// `audioTrackAnswer`.
    var audioTrackAsk: AudioTrackAsk?
    @ObservationIgnored var audioTrackAnswer: CheckedContinuation<Int?, Never>?
    /// Files whose audio tracks are being read or asked about, and each
    /// file's import job once it is begun: what importedAssets waits for.
    @ObservationIgnored var importsAsking: Set<String> = []
    @ObservationIgnored var importJobs: [String: String] = [:]

    /// An upscale running (Render Upscaled, the Crop panel): its job.
    var upscaleJob: String?

    /// Render Interpolated's job (DESIGN §4u): the layer's clip at the
    /// rate its timeline shows it, by RIFE.
    var interpolateJob: String?

    /// The layer's composition being made flat (Flatten First).
    var flatteningLayer = false

    /// The last generation refused for lack of memory: what it asked for
    /// and what to change (MemoryFailure), shown over the prompt until
    /// dismissed or the next Start.
    var memoryFailure: MemoryFailure?

    var log: [LogLine] = []

    var showModels = false

    var intentTask: Task<Void, Never>?

    var bannerTask: Task<Void, Never>?

    /// Every state change the user sees. `VALTZ_ANIMATION_SCALE` (a dev
    /// knob) slows it down, to inspect or snapshot a transition midway.
    static let motion = Animation.smooth(duration: 0.45 * animationScale)

    static let animationScale = ProcessInfo.processInfo
        .environment["VALTZ_ANIMATION_SCALE"].flatMap(Double.init) ?? 1

    /// A window's model (EditorWindows): the process's one core, its
    /// events handed over by EditorWindows; `opening` what the window
    /// shows first -- a project that cannot be opened or made, an
    /// anonymous session in its place.
    init(opening: EditorWindows.Opening, createIfMissing: Bool = false) {
        let svc = EditorWindows.shared.core
        core = svc
        monitor = MachineMonitor(core: svc)
        guard let svc else {
            startupError = CoreService.createError
            return
        }
        engine = svc.engine
        planner.app = self
        refreshMachine()
        watchTextFocus()
        switch opening {
        case .anonymous:
            break
        case .open(let path):
            // createIfMissing: dev / test runs (VALTZ_DEFAULT_PROJECT).
            openProject(path: path, createIfMissing: createIfMissing)
        case .create(let url):
            createProject(at: url)
        }
        if projectId == nil { startAnonymousSession() }
    }

    // MARK: The prompt's references (DESIGN §10c)

    /// The lengths Continue offers of the clip's end -- people guide a
    /// continuation with 2 to 5 seconds, never more -- each as the model
    /// takes it: rounded UP to its grid (17n + 5 frames for H3: 2 s is 56
    /// frames, 2.33 s at 24 fps), down to what the clip holds. Those that
    /// come out the same are offered once. The core makes them so.
    static let guideSeconds = [2, 3, 4, 5]

    @ObservationIgnored var continuationLandings: [String: ContinuationLanding] = [:]

    /// What the clip on the stage kept of its latents, and which tails --
    /// frames -- they carry whole (core kept_latents): asked again as the
    /// asset list changes.
    @ObservationIgnored var latentsMemo:
        (id: String, rev: Int, tails: [Int], kept: Bool, fits: [Bool])?

    /// The clip a timeline's end shows ALONE -- its last 22 frames
    /// (FL2VA's guide) one plain clip, nothing over or beside it, no look
    /// along it (core kept_latents' `clip`, continued_tail_) -- else nil:
    /// what a continuation of the timeline from kept latents carries.
    @ObservationIgnored var tailMemo:
        (id: String, rev: Int, clip: String?)?

    /// A scripted snapshot asking for Continue's menu.
    var continueMenuRequest = 0

    static let sliderSeconds = 30.0

    /// Settings on its Capabilities page, `family` opened there.
    var settingsPageRequest: String?

    /// Where Settings is, and where it has been: its ‹ › go back and
    /// forth through this, as System Settings' do.
    var settingsHistory = SettingsHistory(SettingsPlace.firstShown)

    /// What Settings' sidebar search field holds.
    var settingsSearch = ""

    /// A setting picked from the search's results: its row scrolled to
    /// and pulsing (SettingsMarks).
    var settingsReveal: SettingsReveal?

    var capabilitiesFamily: String?

    /// A gated model whose download sheet is open (Capabilities).
    var gatedDownload: CapabilityTree.Member?

    /// Where that gated download goes: "slow" the slow models folder.
    var gatedStorage = ""

    /// Why a model's last download failed, by model id: shown under its
    /// row until it is tried again.
    var downloadFailures: [String: String] = [:]

    /// Bumped as what is installed -- or on its way -- changes: a view
    /// offering what depends on it (the Tune panel's methods) reads it
    /// again.
    var modelsRevision = 0

    /// A model's files as last CHECKED (a link made or refused, Check
    /// Files), by model id: shown under its row (DESIGN §8b).
    var modelChecks: [String: ModelCheck] = [:]

    /// How a model's last compress went, by model id: shown under its row
    /// -- what it freed, or why it did not.
    var compressNotes: [String: ModelCheck.Note] = [:]

    /// The model whose files' READ SPEED is being tested (Capabilities'
    /// Test Read Speed), one at a time; and a test that failed, its why
    /// under the row.
    var readSpeedTesting: String?

    var readSpeedNotes: [String: ModelCheck.Note] = [:]

    /// A model whose compress is being confirmed: its alert open
    /// (Capabilities), at that width.
    var compressAsk: (member: CapabilityTree.Member, bits: Int)?

    /// A copy kept beside its original: which of the two to keep, the
    /// other deleted -- asked (`compressed`: the copy kept).
    var compressKeepAsk: (member: CapabilityTree.Member, compressed: Bool)?

    /// A download whose cancel is being confirmed (Capabilities): its
    /// alert open -- what came down would be deleted.
    var downloadCancelAsk: CapabilityTree.Member?

    /// Downloads asked to stop and not stopped yet, by model id: true
    /// cancelled (its files to be deleted), false paused. Their rows say
    /// so until the job ends.
    var downloadStopping: [String: Bool] = [:]

    /// A token the snapshot hooks type into the gated sheet.
    @ObservationIgnored var snapshotGatedToken: String?

    // MARK: Finding a layer

    /// What a drag of a layer's row carries: this, and its id (a clip's
    /// layer has no file to carry); a still's carries its file, matched
    /// back to it here.
    static let layerPrefix = "valtz-layer:"

    @ObservationIgnored var layerDrag: (id: String, url: URL?)?

    // MARK: A clip's stack, played

    /// The plan the player draws the clip's stack with: the core's
    /// (media::StackRenderer), made again when a layer, the canvas, the
    /// timeline or the selected layer's tracks change.
    var stackPlayback: StackPlayback?

    @ObservationIgnored var stackPlanning = false

    @ObservationIgnored var stackPlanAgain = false

    /// A sound's values were written: its poster (a composition of sound
    /// alone: its mix's waveform) drawn again with the next plan.
    @ObservationIgnored var stackPosterAgain = false

    /// A poster was asked for and has not been put on the stage yet: the
    /// next plan to land asks again (refreshStackPlan).
    @ObservationIgnored var stackPosterOwed = false

    /// Dev and snapshot aid: the stack plans made, the last one's making
    /// (ms, its mix's or shaped sound's included) and when one was last
    /// put on the stage.
    @ObservationIgnored var stackPlanStats = (made: 0, lastMs: 0.0,
                                              appliedAt: 0.0)

    /// The source frame the player goes to once the plan of the marks
    /// just set lands (holdPlayer(onSource:)).
    @ObservationIgnored var trimSeekSource: Int?

    /// A change soon after the last -- a slider dragged, the target tool
    /// -- is drawn at the size the viewport shows the picture (a 48 MP
    /// picture shown at a quarter: a sixteenth of its pixels drawn, and
    /// of the surface the screen takes); once the look rests, at its
    /// own. A change alone (a click, Reset) is drawn at its own at once.
    static let lookRest = 0.25

    /// VALTZ_LIVE_DRAWS=0: every draw at the picture's size (a run timed
    /// without the live draws).
    static let liveDrawsOff =
        ProcessInfo.processInfo.environment["VALTZ_LIVE_DRAWS"] == "0"

    // MARK: Favor's Custom

    /// What `start` found left out, said by `began`.
    @ObservationIgnored var startLeftOut: [String] = []

    static let customTuningsKey = "favor.custom"

    // MARK: - Generation

    /// The size field's and the generation card's typed fields' width:
    /// one, so they line up.
    static let typedFieldWidth: CGFloat = 150

    /// WHERE A START RUNS in a fleet (DESIGN §11): the wedge beside Start
    /// opens a menu of them -- this Mac alone, a member alone, split with
    /// the paired Mac -- each starting there at once; Start itself runs
    /// as the offload policy says. The request's `run_on`, set for the one
    /// Start it is chosen for (every request start() sends is built before
    /// it returns).
    @ObservationIgnored var startDestination = ""

    /// Counted at each ⌘↩ Start: the Start buttons light up once.
    var startFlash = 0

    /// What is being TYPED in the generation card's Size and Length
    /// fields and not yet taken -- Return, or the keyboard elsewhere,
    /// takes it. A click on Start (or ⌘↩) leaves the field with the
    /// keyboard, so Start takes it itself: a clip was made at the size
    /// shown before 1344 × 768 was typed (Valtz-122).
    @ObservationIgnored var typedSize: String?

    @ObservationIgnored var typedLength: String?

    /// The active composition while the stage watches a task.
    @ObservationIgnored var watchReturn: String?

    /// The watched task's first frame still to be fitted: a preview takes
    /// the stage at FIT, whatever the stage was zoomed to before it.
    @ObservationIgnored var liveFitPending = false

    // MARK: The prompt's staged media

    /// The box's own undo steps (Clear's) are registered for this on the
    /// window's undo manager, beside its text's -- which are its
    /// storage's -- so either can go without the other fields'.
    @ObservationIgnored let promptUndoTarget = NSObject()

    /// The revision the last of them left the box at. Its words drawn
    /// keep the steps; words put in at any other (Use in Prompt, a tab,
    /// a suggestion applied) drop them (dropStalePromptUndo).
    @ObservationIgnored var promptUndoRevision = -1

    @ObservationIgnored var stageAtStart: StageAtStart?

    var stageBeforeBase: StageBeforeBase?

    /// The row item the stage shows to adjust (`stagedItem`).
    var stagedItemId: UUID?

    // MARK: - The project as a document (DESIGN §5b)

    var document = DocumentState() {
        // (a timer started or stopped, nothing observed set)
        didSet {
            if document.autosave != oldValue.autosave { syncAutoSave() }
            if oldValue.agent && !document.agent && autoSaveOwed {
                autoSaveSoon()
            }
        }
    }

    /// AUTO SAVE (the title panel's, ProjectFile.swift): the timer of a
    /// timed one, a save owed (asked while the agent held the project),
    /// one coming (a generation landed), and when it last saved.
    @ObservationIgnored var autoSaveTimer: Task<Void, Never>?
    @ObservationIgnored var autoSaveOwed = false
    @ObservationIgnored var autoSaveComing: Task<Void, Never>?
    var lastAutoSave: Date?

    /// The title's panel (Preview's): open, and the file it shows.
    var titlePanelOpen = false

    /// The window's width and the name's, for the title bar's groups to
    /// fit (TitleBarControls: those without room fold into its ">>").
    var titleBarWidth: CGFloat = 1126

    var titleFieldWidth: CGFloat = 200

    /// Each title-bar group's width as laid out.
    var titleGroupWidths: [TitleBarFold: CGFloat] = [:]

    /// The groups the title bar SHOWS, settled after layout
    /// (`settleTitleBar`), never worked out inside it: a fold read live
    /// from widths its own fold changes re-keyed the toolbar item during
    /// AppKit's constraints pass, and a window flipping between two folds
    /// crashed AppKit's layout-loop guard (a report on macOS 27.2.1, two
    /// seconds after an export). `titleFitFor` is the groups it was
    /// settled for.
    var titleFitShown: [TitleBarFold] = []
    @ObservationIgnored var titleFitFor: [TitleBarFold] = []
    @ObservationIgnored var titleMeasures: [() -> Void] = []
    @ObservationIgnored var titleSettleAsked = false
    @ObservationIgnored var titleFitChanges: [Date] = []
    @ObservationIgnored var titleFitHeldUntil = Date.distantPast

    /// The title bar's ">>" panel open.
    var titleMoreOpen = false

    var projectFile: ProjectFileInfo?

    /// A refused change's words, said by the lock's alert (not flashed).
    @ObservationIgnored var lockRefusedText: String?

    @ObservationIgnored var lockAlertUp = false

    /// The window's frame before a double-click on its title bar filled
    /// the screen (TitleBarZoom), for the next to put it back.
    @ObservationIgnored var unzoomedFrame: NSRect?

    /// "Don't Save" chosen for the project going: its working copy, with
    /// its unsaved changes, goes with it.
    @ObservationIgnored var discardOnClose = false

    // MARK: Closing a project with tasks under way

    var closingTasks: ClosingTasks?

    // MARK: The window's size, per project

    /// The editor's window (RootView's WindowReader): a project opened
    /// before it was there is sized once it is.
    @ObservationIgnored weak var editorWindow: NSWindow? {
        didSet {
            guard let w = editorWindow else { return }
            editorWasShown = true
            // Its drops read the drag's own pasteboard (DragBoard).
            DragBoard.watch(w)
            // Its close asks about the project while it is still there.
            if closeGuard?.window !== w {
                closeGuard = WindowCloseGuard(window: w) { [weak self] in
                    self?.confirmWindowClose() ?? true
                }
                closeGuard?.onPaste = { [weak self] in
                    self?.pasteMarkupAnywhere()
                }
                closeGuard?.canPaste = { [weak self] in
                    self?.markupCan(.paste) ?? false
                }
            }
            // Auto-update starts once the editor is there: its prompt over
            // the editor, never before it.
            updater.start()
            // The first window where it was left; the windows after it
            // cascade from the one in front. (Not by a scripted run: it
            // saves no view state.)
            if Self.keepsViewState,
               EditorWindows.shared.models.first === self,
               w.frameAutosaveName.isEmpty {
                w.setFrameAutosaveName("Valtz Editor")
            }
            EditorWindows.shared.shown(self)
            // Unsaved changes: the dot in its close button (RootView keeps
            // it as they come and go).
            w.isDocumentEdited = document.dirty && !isAnonymous
            if let size = pendingWindowSize {
                pendingWindowSize = nil
                applyWindowSize(size)
            }
            // The inspector open from the first: room for it.
            fitWindowToInspector()
        }
    }

    /// The editor's window has been there: closing the last window quits
    /// Valtz from now on (AppDelegate).
    @ObservationIgnored var editorWasShown = false

    @ObservationIgnored var closeGuard: WindowCloseGuard?

    /// The project already asked about as the editor's window closed:
    /// the quit that follows does not ask again.
    @ObservationIgnored var closeConfirmed = false

    /// A scripted run's answer to the next close alert, over
    /// VALTZ_SNAPSHOT_CLOSE (VALTZ_SNAPSHOT_CLOSE_WINDOW's).
    @ObservationIgnored var snapshotCloseAnswer: String?

    /// The intro's tour project (Onboarding): closed without a question.
    @ObservationIgnored var isTourDemo = false

    @ObservationIgnored var pendingWindowSize: CGSize?

    /// Its top left where it is; within the screen, and no smaller than
    /// the window may be.
    /// The window widened for the inspector -- by how much, to what -- so
    /// shutting it gives that back while the window is still as it was
    /// left.
    @ObservationIgnored var widenedForInspector:
        (by: CGFloat, to: CGFloat)?

    var textUndo: TextUndo?

    @ObservationIgnored var textWatch: Any?

    @ObservationIgnored var eventMonitors: [Any] = []

    // MARK: - Anonymous session

    /// Where anonymous sessions live, and the files made to share or drag
    /// an adjusted image: both removed at exit (and at the next launch,
    /// after a crash). Sessions are kept in Valtz's own support folder,
    /// NOT the temporary directory: macOS deletes what is there and has
    /// not been read for some days, and a session's media nobody looks at
    /// -- a stale generation -- went missing under a session left open.
    nonisolated static let sessionRoot = FileManager.default
        .urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        .appendingPathComponent(Bundle.main.bundleIdentifier
                                    ?? "com.tgous.valtz", isDirectory: true)
        .appendingPathComponent("Anonymous", isDirectory: true)

    /// This process's own: another Valtz running beside it -- a test run,
    /// a second copy -- has its own, and neither clears the other's.
    nonisolated static let shareRoot = FileManager.default
        .temporaryDirectory.appendingPathComponent("Valtz Share",
                                                   isDirectory: true)
        .appendingPathComponent(String(getpid()), isDirectory: true)

    // MARK: - Title bar

    nonisolated static let animals = [
        "axolotl", "badger", "capybara", "dormouse", "egret", "fennec",
        "gecko", "heron", "ibis", "jackal", "kestrel", "lemur", "lynx",
        "manatee", "marten", "narwhal", "ocelot", "okapi", "otter",
        "pangolin", "puffin", "quokka", "quail", "raccoon", "salamander",
        "tapir", "toucan", "urchin", "vole", "walrus", "wombat", "yak",
        "zebra", "meerkat", "koala", "bison", "crane", "dingo", "gibbon",
        "hedgehog",
    ]
}


extension UTType {
    /// A Valtz project: a PACKAGE (Info.plist's exported type, which
    /// conforms to com.apple.package). Looked up by its extension among
    /// packages -- `UTType(filenameExtension:)` alone looks among data
    /// files, finds none, and makes up a dynamic type no project
    /// conforms to: the open panel greyed out every project.
    static let valtzProject = UTType(filenameExtension: "valtz",
                                     conformingTo: .package) ?? .package
}
