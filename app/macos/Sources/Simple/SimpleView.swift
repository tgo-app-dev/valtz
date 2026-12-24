import SwiftUI
import AppKit

/// Simple mode: a prompt in the middle of the window, nothing else until
/// there is something to show.
///
///   idle        the Valtz mark above the prompt, both centred
///   generating  the mark breathes until the first preview frame
///   showing     the live preview / result in a framed card above the
///               prompt, with glass compare controls beneath it
///   immersive   the Prompt Editor (DESIGN §10c): the prompt card grown
///               to the window's height at its own width, its tabs down
///               its left side; the stage small at the top left
///
/// Every change of state is one animated layout change (AppModel.motion).
/// The stage is ONE view, drawn behind the column where a slot says --
/// above the prompt, or at the top left -- so going into the editor moves
/// it there (its canvas and player carry on) rather than making another.
struct SimpleView: View {
    @Bindable var model: AppModel
    /// Where this view is in the window: the stage's drag ring stays in
    /// it, out of the title bar and the markup toolbar above.
    @State private var area: CGRect = .null
    /// A tile dragged over Gen's mark (its empty stage).
    @State private var genMarkTargeted = false
    @State private var sceneDropTargeted = false

    /// The most the composer stands in a short window: the stage keeps
    /// 58% of the editor's height on Gen -- its picture, the scrubber
    /// and the tool row under it -- and 45% in the editor; the box's words
    /// give way first, never below three rows (ComposerStack's
    /// `maxComposerHeight`).
    private func composerBound(_ size: CGSize) -> CGFloat {
        size.height * (model.genMode ? 0.42 : 0.55)
    }

    /// The prompt column's width: the card's, in either mode.
    static let columnWidth: CGFloat = 680

    var body: some View {
        let immersive = model.promptImmersive
        // Sizes from the view's own geometry, in the same layout pass: the
        // card's width, the stage's place, change together and animate
        // together (a measured size would come a pass late).
        GeometryReader { geo in
            ZStack(alignment: .topLeading) {
                // The whole view, the column centred in it: the editor's
                // top left is the window's, not the column's.
                column(immersive, size: geo.size)
                    .frame(width: geo.size.width, height: geo.size.height)
                if immersive {
                    topLeft(geo.size)
                    editorSeamHint(geo.size)
                    editorEdge(geo.size)
                    // A notice, over the card's foot: here too -- the
                    // editor drew none, and a refused Make said nothing.
                    if let n = model.notice {
                        NoticeCapsule(notice: n,
                                      dismiss: model.dismissNotice)
                            .frame(maxWidth: Self.columnWidth)
                            .frame(width: geo.size.width,
                                   height: max(0, geo.size.height
                                                - StatusBar.height - 12),
                                   alignment: .bottom)
                            .transition(.move(edge: .bottom)
                                .combined(with: .opacity))
                            .id(n.text)
                    }
                }
            }
        }
        .backgroundPreferenceValue(StageSlotKey.self) { slot in
            GeometryReader { proxy in
                let reel = model.planReelShown
                if let slot, model.editorStageShown || reel {
                    let r = proxy[slot]
                    Group {
                        // Gen (DESIGN §10a Gen): its own stage -- but a
                        // picture marked up, which the editor's draws on.
                        if model.sceneOnStage && !immersive
                            && !model.genMode {
                            // A 3-D composition: the viewport, the stage's
                            // whole room (DESIGN §6c).
                            SceneStage(model: model,
                                       topClear: model.genMode ? 44 : 0)
                                // A mesh or a cloud dropped in: an object
                                // of the scene (StageDrop).
                                .onDrop(of: DroppedMedia.dropTypes,
                                        delegate: StageDrop(
                                            model: model,
                                            targeted: $sceneDropTargeted))
                                .overlay {
                                    if sceneDropTargeted {
                                        RoundedRectangle(
                                            cornerRadius:
                                                model.stageCornerRadius,
                                            style: .continuous)
                                            .strokeBorder(Color.accentColor,
                                                          lineWidth: 3)
                                            .allowsHitTesting(false)
                                    }
                                }
                        } else if model.genMode && model.genMarkupCopy == nil
                                    && !model.genReferencePreview {
                            GenStage(model: model)
                        } else {
                            ResultStage(model: model, area: area,
                                        small: immersive)
                        }
                    }
                        // The plan played over it: one movie of its takes.
                        .opacity(reel ? 0 : 1)
                        .allowsHitTesting(!reel)
                        .overlay { if reel { reelStage(r.size) } }
                        .frame(width: r.width, height: r.height)
                        .offset(x: r.minX, y: r.minY)
                        .transition(.asymmetric(
                            insertion: .scale(scale: 0.94)
                                .combined(with: .opacity),
                            removal: .opacity))
                }
            }
        }
        .animation(AppModel.motion, value: model.stageVisible)
        .animation(AppModel.motion, value: model.genStageShown)
        .animation(AppModel.motion, value: model.openPanel)
        .animation(AppModel.motion, value: model.timelineOpen)
        .animation(AppModel.motion, value: model.viewOnly)
        .onGeometryChange(for: CGRect.self) {
            $0.frame(in: .global)
        } action: {
            area = $0
            model.editorRoom = $0.height
            model.roomMeasured()
        }
        // The prompt row's first picture, in an image prompt: its pencil
        // suggested -- the picture to edit, if it is one. Watched here:
        // the row itself comes with its first item.
        .onChange(of: model.promptAttachments.filter {
            $0.kind == "image"
        }.map(\.id)) { was, now in
            model.suggestBase(was: was, now: now)
        }
        .onChange(of: model.activeModality) { _, _ in
            model.baseHint = nil
        }
        // The planner chosen, or left, by any way.
        .onChange(of: model.isPlanner) { _, _ in model.syncPlannerSide() }
        // Something else put on the stage: the plan's movie goes.
        .onChange(of: model.stageHolds) { _, _ in
            if !model.planner.keepsReel { model.planner.hideReel() }
        }
        // Gen: the planner's take on its stage, or -- the planner or the
        // editor gone -- the stage's own items back, their players made.
        .onChange(of: model.genPlanPreviewing) { _, _ in
            model.syncGenPlayback()
        }
    }

    /// The prompt's column: the stage's slot (or the mark) above the
    /// composer -- or, in the editor, the composer alone, the window's
    /// height, a status bar's height short of its foot. There the
    /// Multi-shot Planner's card reaches right to the window's edge, or the inspector's, a status
    /// bar's height from it as from the foot, its left edge where it was.
    /// (It stayed its own width beside the inspector, which left it a
    /// column of empty room.) Words keep the card's own width.
    private func column(_ immersive: Bool, size: CGSize) -> some View {
        let base = min(Self.columnWidth, size.width - 80)
        let wide = immersive && model.isPlanner
        // The card after the stage's column (editorLayout): Gen's editor,
        // or either's once its edge was dragged.
        let gen = immersive ? editorLayout(size) : nil
        let card = gen?.card
            ?? (wide ? max(base, size.width - StatusBar.height
                                 - (size.width - base) / 2)
                     : base)
        // Wider, it grows to the right: its left edge stays -- or, in
        // Gen's editor, where the stage's column ends.
        let shift = gen.map { $0.cardX - (size.width - card) / 2 }
            ?? (card - base) / 2
        return VStack(spacing: 0) {
            if !immersive {
                if model.editorStageShown {
                    Color.clear
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                        .anchorPreference(key: StageSlotKey.self,
                                          value: .bounds) { $0 }
                        .onGeometryChange(for: CGFloat.self) {
                            $0.size.height
                        } action: {
                            model.stageRoom = $0
                            model.roomMeasured()
                        }
                        .padding(.bottom, 22)
                } else {
                    // The mark and the room around it: what the composer
                    // can grow into (AppModel.pictureRoom).
                    Spacer(minLength: 20)
                        .onGeometryChange(for: CGFloat.self) {
                            $0.size.height
                        } action: {
                            model.markRoom[0] = $0
                            model.roomMeasured()
                        }
                    // Ahead of the spacers for room, but it shrinks when a
                    // tall prompt (or open drawer) needs the height.
                    // The mark takes no drops: media go into the prompt,
                    // or onto a stage's layers.
                    HeroMark(sweep: model.markSweep,
                             replay: model.replaySweep)
                        // A fleet job's overlay shows the mark, in blue.
                        .opacity(model.fleetServing == nil ? 1 : 0)
                        .layoutPriority(1)
                        .onGeometryChange(for: CGFloat.self) {
                            $0.size.height
                        } action: {
                            model.markRoom[1] = $0
                            model.roomMeasured()
                        }
                        .padding(24)
                        .transition(.scale(scale: 0.8)
                            .combined(with: .opacity))
                        .padding(.bottom, 41 - 24)
                        .onAppear {
                            model.startupSweep(model.genMode ? "gen"
                                                             : "editor")
                        }
                        // Gen's empty stage: tiles dropped on the mark go
                        // on it (the editor's mark takes no drops).
                        .contentShape(Rectangle())
                        .onDrop(of: DroppedMedia.dropTypes,
                                delegate: GenStageDrop(
                                    model: model,
                                    targeted: $genMarkTargeted))
                    if model.genMode {
                        Text("Drag pictures, clips and sounds here from the Scratch Tray, the Asset Library or the Finder — or double-click one")
                            .font(.callout)
                            .foregroundStyle(genMarkTargeted
                                             ? Color.accentColor
                                             : Color.secondary)
                            .multilineTextAlignment(.center)
                            .frame(maxWidth: 320)
                            .contentShape(Rectangle())
                            .onDrop(of: DroppedMedia.dropTypes,
                                    delegate: GenStageDrop(
                                        model: model,
                                        targeted: $genMarkTargeted))
                            .padding(.bottom, 20)
                            .transition(.opacity)
                    }
                    // Before the first frame: what it is doing, at the
                    // width it has over the stage.
                    if model.isGenerating {
                        GenerationStatus(
                            model: model,
                            width: min(GenerationStatus.defaultWidth, base))
                            .padding(.bottom, 20)
                            .transition(.opacity)
                    }
                }
            }
            // The cards over the composer, and the composer: a notice
            // floats over the topmost of them.
            VStack(spacing: 0) {
                // View only: the stage alone (AppModel.viewOnly) -- the
                // notice still floats where the composer's top would be.
                if !immersive && !model.viewOnly {
                    if let f = model.memoryFailure, !model.suggesting {
                        MemoryFailureCard(model: model, failure: f)
                            .frame(maxWidth: Self.columnWidth)
                            .padding(.bottom, 14)
                            .transition(.move(edge: .bottom)
                                .combined(with: .opacity))
                    }
                    if !immersive, model.activeModality.isAgentic,
                       let a = model.agent, !model.suggesting {
                        AgentCard(model: model, shown: a)
                            .frame(maxWidth: Self.columnWidth)
                            .padding(.bottom, 14)
                            .transition(.move(edge: .bottom)
                                .combined(with: .opacity))
                    }
                    if model.suggesting {
                        SuggestionCard(prompt: model.enhanced?.prompt
                                           ?? model.enhanceDraft,
                                       writing: model.suggestionWriting,
                                       stats: model.agentShowsSpeed
                                           ? model.enhanced?.stats : nil,
                                       maxTextHeight: SuggestionCard.textCap(
                                           window: size.height),
                                       accept: model.acceptEnhanced,
                                       dismiss: model.dismissEnhanced,
                                       review: {
                                           withAnimation(AppModel.motion) {
                                               model.enterImmersivePrompt()
                                           }
                                       })
                            .frame(maxWidth: Self.columnWidth)
                            .padding(.bottom, 14)
                            .transition(.move(edge: .bottom)
                                .combined(with: .opacity))
                    }
                }
                if !model.viewOnly {
                ComposerStack(model: model, maxPromptHeight: size.height / 2,
                              maxComposerHeight: composerBound(size),
                              immersive: immersive, cardWidth: card)
                    .onGeometryChange(for: CGFloat.self) { $0.size.width } action: {
                        model.composerWidth = $0
                        model.composerColumn = base
                    }
                    .frame(width: immersive ? card : nil)
                    // The timeline is wide: the window's width but the
                    // margins, where its switch back sits.
                    .frame(maxWidth: immersive ? nil
                           : model.timelineOpen ? max(base, size.width - 80)
                           : Self.columnWidth)
                    .frame(maxHeight: immersive ? .infinity : nil,
                           alignment: .top)
                    .offset(x: immersive ? shift : 0)
                    .transition(.move(edge: .bottom).combined(with: .opacity))
                }
            }
            // A NOTICE, floating between the stage (or the mark) and the
            // prompt or the timeline -- over neither's layout: nothing
            // moves as it comes and goes. It went under the composer in
            // secondary text, where it was missed. Over the stage's own bar
            // (a clip's Loop / Grab Frame / Continue, the compare's) and a
            // generation's status, it stands above them.
            .overlay(alignment: .top) {
                if !immersive, let n = model.notice {
                    // Its foot on the group's top (a frame of no height, the
                    // capsule standing up out of it), a gap above.
                    NoticeCapsule(notice: n, dismiss: model.dismissNotice)
                        .frame(maxWidth: min(Self.columnWidth, base))
                        .frame(height: 0, alignment: .bottom)
                        .offset(y: -noticeLift)
                        .transition(.move(edge: .bottom)
                            .combined(with: .opacity))
                        .id(n.text)
                }
            }
            if !immersive {
                if !model.editorStageShown {
                    Spacer(minLength: 20)
                        .onGeometryChange(for: CGFloat.self) {
                            $0.size.height
                        } action: {
                            model.markRoom[2] = $0
                            model.roomMeasured()
                        }
                }
            }
        }
        .padding(.horizontal, 40)
        .padding(.top, immersive ? 0 : 12)
        .padding(.bottom, immersive ? StatusBar.height
                 : model.editorStageShown ? 28 : 0)
    }

    /// How far over the composer a notice floats: clear of the stage's
    /// bar under the picture and of a generation's status.
    private var noticeLift: CGFloat {
        let clip = model.stage.video != nil && model.stage.clip == nil
        let bar = model.stageVisible && (clip || model.compareOn
            || model.stagePagesShown)
        // A clip's scrubber over its bar, but while the timeline is open.
        let scrubber = model.stageVisible && clip && !model.timelineOpen
        return 12 + (bar ? 40 : 0) + (scrubber ? 28 : 0)
            + (model.isGenerating ? 52 : 0)
    }

    /// In the editor, the space left of the card and its tabs: the stage
    /// there, at that width -- or, with nothing on it, a generation's
    /// progress. Too narrow a space, and it stays away.
    @ViewBuilder
    private func topLeft(_ size: CGSize) -> some View {
        let card = min(Self.columnWidth, size.width - 80)
        let room = (size.width - card) / 2 - railRoom - 28
        let laid = editorLayout(size)
        if model.genMode {
            if let g = laid { genColumn(size, room: g.stage) }
        } else if (laid?.stage ?? room) >= 72 {
            let reel = model.planReelShown
            let aspect = max(0.2, reel ? model.planner.aspect
                                       : model.stage.layoutAspect)
            // Its column dragged wider: as tall as the editor lets it.
            let tall = laid == nil ? size.height * 0.45
                : size.height - Self.smallInset - StatusBar.height
                  - max(0, model.editorToolbarBottom - area.minY) - 40
            let w = min(laid?.stage ?? room, tall * aspect)
            // Its own transport under the picture, when it plays or has
            // pages: too small for a player's over it.
            let bar = model.stageHasTransport && !reel ? Self.smallBar : 0
            Group {
                if model.stageVisible || reel {
                    Color.clear
                        .frame(width: w, height: w / aspect + bar)
                        .anchorPreference(key: StageSlotKey.self,
                                          value: .bounds) { $0 }
                } else if model.isGenerating {
                    CompactStatus(model: model)
                        .frame(width: room)
                        .transition(.opacity)
                }
            }
            .padding(.leading, Self.smallInset)
            // As far under the editor's toolbar as from the window's left
            // edge -- measured, so it never lies over the toolbar.
            .padding(.top, Self.smallInset
                     + max(0, model.editorToolbarBottom - area.minY))
        }
    }

    /// Gen's (DESIGN §10a Gen): the whole column left of the card is its
    /// STAGE -- reshaped to the column, its tools and transport under the
    /// picture as on Gen's own screen -- its items, or the planner's take
    /// previewed there; nothing on it, a generation's progress.
    @ViewBuilder
    private func genColumn(_ size: CGSize, room: CGFloat) -> some View {
        let top = Self.smallInset
            + max(0, model.editorToolbarBottom - area.minY)
        let height = max(0, size.height - top - StatusBar.height)
        Group {
            if model.genStageShown || model.planReelShown
                || model.genReferencePreview {
                Color.clear
                    .frame(width: room, height: height)
                    .anchorPreference(key: StageSlotKey.self,
                                      value: .bounds) { $0 }
            } else if model.isGenerating {
                CompactStatus(model: model)
                    .frame(width: room)
                    .transition(.opacity)
            }
        }
        .padding(.leading, Self.smallInset)
        .padding(.top, top)
    }

    /// The editor laid out as a STAGE COLUMN at the left and the card
    /// after it: (the column's width, the card's, the card's left edge).
    /// Gen's editor always -- about a third of the window, 240-560
    /// points, at least 200, the card narrowed for it to 480 -- and
    /// either mode's once the card's left edge was dragged (its width
    /// kept per mode: AppModel.editorStageWidths). nil: no room for both
    /// (a card under 480 points), or Edit's editor not dragged -- laid out
    /// as Edit's, the card centred, its small stage at the top left -- but
    /// while a reference is previewed with no room for it beside the card.
    private func editorLayout(_ size: CGSize)
        -> (stage: CGFloat, card: CGFloat, cardX: CGFloat)? {
        guard model.promptImmersive else { return nil }
        let base = min(Self.columnWidth, size.width - 80)
        let wide = model.isPlanner
        let around = editorAround(wide)
        let most = size.width - around - leastCard(size)
        let stage: CGFloat
        if let w = model.editorStageWidths[editorModeKey] {
            let least = model.genMode ? Self.leastGenStage
                                      : Self.leastEditStage
            guard most >= least else { return nil }
            // A SHARE of the room the two split (a dragged edge's since
            // 2026-12-18: the window widened or narrowed, both keep their
            // proportion); a width in points, as kept before.
            let want = w <= 1 ? CGFloat(w) * (size.width - around)
                              : CGFloat(w)
            stage = min(max(want, least), most)
        } else if model.genMode {
            // At least 200 points of stage, the card narrowed for it to
            // 480; short of that, no stage column.
            stage = max(Self.leastGenStage,
                        wide ? min(max(size.width * 0.36, 240), 560,
                                   size.width - around - base)
                             : size.width - around - base)
            guard size.width - around - stage >= leastCard(size) else {
                return nil
            }
        } else if model.focusedReference != nil {
            // A REFERENCE PREVIEWED -- a click on the row, the prompt's or
            // the planner's: the stage shows it. Where the card, centred,
            // leaves it less than a preview's width (a window of the
            // default size, the inspector open: none at all), the card
            // narrows for it, to its least; given back as it is let go.
            let free = (size.width - base) / 2 - railRoom - 28
            guard free < Self.previewStage else { return nil }
            let room = size.width - around - leastCard(size)
            guard room >= Self.leastEditStage else { return nil }
            stage = min(Self.previewStage, room)
        } else {
            return nil
        }
        return (stage, size.width - around - stage,
                Self.smallInset + stage + Self.editorGap
                    + railRoom)
    }

    /// Room round the stage column and the card: the stage's inset, the
    /// gap, the tab rail, the margin at the right (a status bar's height
    /// for a card made wide).
    private func editorAround(_ wide: Bool) -> CGFloat {
        Self.smallInset + Self.editorGap + railRoom
            + (wide ? StatusBar.height : 40)
    }

    /// Left of the card, its tabs' rail.
    private var railRoom: CGFloat { PromptTabRail.outset }

    /// The plan's takes as one movie, the plan's shape in the stage's
    /// place.
    private func reelStage(_ size: CGSize) -> some View {
        PlanReelView(player: model.planner.reel.player)
            .aspectRatio(model.planner.aspect, contentMode: .fit)
            .clipShape(RoundedRectangle(
                cornerRadius: model.roundStageCorners ? 14 : 0,
                style: .continuous))
            .shadow(color: .black.opacity(0.18), radius: 10, y: 4)
            .frame(width: size.width, height: size.height)
            .accessibilityLabel(Text("The plan's takes, played"))
    }

    /// The narrowest the card goes: the Multi-shot Planner's page wants
    /// more -- its rows wrapped as far as they do -- where the window has
    /// it beside the least stage.
    private func leastCard(_ size: CGSize) -> CGFloat {
        guard model.isPlanner else { return Self.leastCard }
        let room = size.width - editorAround(true)
            - (model.genMode ? Self.leastGenStage : Self.leastEditStage)
        return max(Self.leastCard, min(Self.leastPlanCard, room))
    }

    private var editorModeKey: String { model.genMode ? "gen" : "edit" }

    /// The stage column's width as laid out now -- Edit's editor not
    /// dragged: the room left of its centred card -- where a drag of the
    /// edge starts from.
    private func editorStageNow(_ size: CGSize) -> CGFloat {
        if let g = editorLayout(size) { return g.stage }
        let base = min(Self.columnWidth, size.width - 80)
        return (size.width - base) / 2 - Self.smallInset - Self.editorGap
            - railRoom
    }

    /// The editor's LEFT EDGE, in the gap between the stage column and
    /// the card's tabs: dragged, the stage column and the card share the
    /// width anew (rightward a wider stage), kept per mode; a
    /// double-click puts the mode's own layout back.
    private func editorEdge(_ size: CGSize) -> some View {
        let x = editorLayout(size).map { $0.cardX - railRoom }
            ?? (size.width - min(Self.columnWidth, size.width - 80)) / 2
                - railRoom
        let top = max(0, model.editorToolbarBottom - area.minY)
        let key = editorModeKey
        let around = editorAround(model.isPlanner)
        let least = model.genMode ? Self.leastGenStage
                                  : Self.leastEditStage
        return EdgeGrip(
            start: { editorStageNow(size) },
            drag: { start, dx in
                let most = size.width - around - leastCard(size)
                let w = min(max(start + dx, least), max(least, most))
                // Kept as its share of the room, so a window resized
                // after keeps the stage and the editor in proportion.
                let room = max(1, size.width - around)
                model.editorStageWidths[key] =
                    (Double(w.rounded() / room) * 10_000).rounded() / 10_000
            },
            reset: {
                withAnimation(AppModel.motion) {
                    model.editorStageWidths[key] = nil
                }
            },
            role: .editor)
            // In the gap before the tabs.
            .frame(width: Self.edgeWidth,
                   height: max(0, size.height - top - StatusBar.height))
            .offset(x: x - Self.editorGap / 2 - Self.edgeWidth / 2,
                    y: top)
    }

    /// A HAIRLINE down the seam between the stage column and the card,
    /// fading in as the pointer nears it -- from as soon as it is over the
    /// card's tab rail, full at the seam -- so the edge reads as one to
    /// drag. A visual aid alone: it takes no click (the grip does).
    private func editorSeamHint(_ size: CGSize) -> some View {
        let x = editorLayout(size).map { $0.cardX - railRoom }
            ?? (size.width - min(Self.columnWidth, size.width - 80)) / 2
                - railRoom
        let top = max(0, model.editorToolbarBottom - area.minY)
        let seam = x - Self.editorGap / 2
        // From a little on the stage's side of the seam to the rail's
        // far edge (the card's left edge).
        let left = seam - Self.seamHintBefore
        let width = Self.seamHintBefore + Self.editorGap / 2 + railRoom
        return SeamHint(seam: seam - left)
            .frame(width: max(0, width),
                   height: max(0, size.height - top - StatusBar.height))
            .offset(x: left, y: top)
    }

    /// How far on the stage's side of the seam the hairline fades in.
    static let seamHintBefore: CGFloat = 24

    /// The gap between the stage column and the card's tabs; the edge's
    /// grip in it; the least of each.
    static let editorGap: CGFloat = 20
    static let edgeWidth: CGFloat = 10
    static let leastCard: CGFloat = 480
    static let leastPlanCard: CGFloat = 580
    static let leastGenStage: CGFloat = 200
    static let leastEditStage: CGFloat = 120
    /// A reference previewed in the full editor: its stage at least so
    /// wide, the card narrowed for it.
    static let previewStage: CGFloat = 200

    /// The small stage's margin, left and top.
    static let smallInset: CGFloat = 16
    /// Its transport's row, under the picture.
    static let smallBar: CGFloat = 30
}

/// Where the stage goes: the slot above the prompt, or the editor's top
/// left.
/// Media dropped on the stage are INSTANTIATED in its work: in the
/// selected layer when it is blank, else in a new one right above it --
/// an asset of the list, a file (imported first), or what a drag from
/// outside makes a file of (a browser's or Photos' picture, an app's
/// bytes, a link: DroppedMedia, imported as a copy). A project opens, as
/// anywhere in the window. The stage's own drag is not taken back.
/// Read off the drag's pasteboard (an onDrop closure is handed
/// providers, promises received, before it runs).
struct StageDrop: DropDelegate {
    let model: AppModel
    @Binding var targeted: Bool

    /// The drag's own pasteboard (DragBoard: a Dock stack's is not the
    /// named drag pasteboard).
    private var pasteboard: NSPasteboard { DragBoard.pasteboard }

    func validateDrop(info: DropInfo) -> Bool {
        let pb = pasteboard
        if DroppedMedia.isStage(pb) { return false }
        let p = DroppedMedia.peek(pb)
        // View only, or an agent at work holding the project: a project
        // still opens; nothing else is taken.
        if model.viewOnly || model.agentHolds {
            return p.files.contains(where: AppModel.isProjectFile)
        }
        if !DroppedMedia.rows(pb).isEmpty { return true }
        return p.made > 0 || p.files.contains {
            AppModel.isProjectFile($0)
                || AppModel.stageDropKind($0) != "file"
        }
    }

    func dropEntered(info: DropInfo) { targeted = true }
    func dropExited(info: DropInfo) { targeted = false }

    func performDrop(info: DropInfo) -> Bool {
        targeted = false
        let pb = pasteboard
        if model.viewOnly || model.agentHolds {
            let p = DroppedMedia.peek(pb)
            guard let project = p.files.first(where: AppModel.isProjectFile)
            else { return false }
            model.openDropped(project)
            return true
        }
        if let id = DroppedMedia.rows(pb).first {
            return model.dropAssetOnStage(id)
        }
        let intake = DroppedMedia.take(pb)
        if let project = intake.files.first(where: AppModel.isProjectFile) {
            model.openDropped(project)
            return true
        }
        if model.dropFilesOnStage(intake.files) { return true }
        guard intake.makes else { return false }
        Task { @MainActor in
            let made = await intake.made()
            if let e = intake.failed.first {
                model.flash(e, level: made.isEmpty ? .error : .warning)
            }
            // The first one, as a file dropped there; the rest into Assets.
            model.importMade(made) { ids in
                if let first = ids.first { model.dropAssetOnStage(first) }
            }
        }
        return true
    }
}

struct StageSlotKey: PreferenceKey {
    static let defaultValue: Anchor<CGRect>? = nil
    static func reduce(value: inout Anchor<CGRect>?,
                       nextValue: () -> Anchor<CGRect>?) {
        value = nextValue() ?? value
    }
}

/// The Prompt Editor's small stage's transport, under its picture: a
/// clip, a timeline or a sound { |<, play / pause, >| } (Space too); a
/// still with pages { ‹, › }.
private struct SmallTransport: View {
    @Bindable var model: AppModel

    var body: some View {
        HStack(spacing: 4) {
            if model.clipOnStage {
                let playing = model.videoRate != 0
                button("backward.end.fill", "Go to the start") {
                    model.seekStage(end: false)
                }
                button(playing ? "pause.fill" : "play.fill",
                       playing ? "Pause (Space)" : "Play (Space)") {
                    model.playVideo(rate: playing ? 0 : 1)
                }
                .shortcutHint(String(localized: "Space"))
                button("forward.end.fill", "Go to the end") {
                    model.seekStage(end: true)
                }
            } else {
                button("chevron.backward", "Previous page") {
                    model.goToPage(model.stagePage - 1)
                }
                .disabled(model.stagePage <= 0)
                button("chevron.forward", "Next page") {
                    model.goToPage(model.stagePage + 1)
                }
                .disabled(model.stagePage >= model.stagePages - 1)
            }
        }
        .frame(maxWidth: .infinity)
        .padding(.top, 4)
    }

    private func button(_ symbol: String, _ help: LocalizedStringKey,
                        action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: symbol)
                .font(.system(size: 11, weight: .semibold))
                .frame(width: 28, height: 22)
                .contentShape(Rectangle())
        }
        .buttonStyle(.borderless)
        .foregroundStyle(.secondary)
        .help(help)
        .accessibilityLabel(Text(help))
    }
}

/// A still's PAGES under the stage, where a clip's transport is, while
/// the timeline that steps them is not shown -- editing or VIEW ONLY: ‹,
/// which page of how many, › (← → too; ⌘← ⌘→ or Home and End the first
/// and the last: AppModel.trimKey).
private struct StagePages: View {
    @Bindable var model: AppModel

    var body: some View {
        HStack(spacing: 2) {
            TitleBarButton(symbol: "chevron.backward", title: "Previous Page",
                           help: "The page before") {
                model.goToPage(model.stagePage - 1)
            }
            .disabled(model.stagePage <= 0)
            .shortcutHint("←")
            Text("Page \(String(model.stagePage + 1)) of \(String(model.stagePages))")
                .monospacedDigit()
                .padding(.horizontal, 6)
            TitleBarButton(symbol: "chevron.forward", title: "Next Page",
                           help: "The page after") {
                model.goToPage(model.stagePage + 1)
            }
            .disabled(model.stagePage >= model.stagePages - 1)
            .shortcutHint("→")
        }
        .titleBarCapsule()
    }
}

/// A NOTICE (AppModel.flash) as it floats over the composer: its words
/// in a Liquid Glass capsule -- an error's tinted a mild red, a warning's
/// a mild yellow, its sign beside the words. A click lets it go.
private struct NoticeCapsule: View {
    let notice: Notice
    let dismiss: () -> Void

    private var symbol: String {
        switch notice.level {
        case .info: "info.circle.fill"
        case .warning: "exclamationmark.triangle.fill"
        case .error: "xmark.octagon.fill"
        }
    }

    /// The level's colour; nil for a plain notice.
    private var accent: Color? {
        switch notice.level {
        case .info: nil
        case .warning: Color(red: 0.95, green: 0.72, blue: 0.10)
        case .error: Color(red: 0.92, green: 0.26, blue: 0.24)
        }
    }

    var body: some View {
        HStack(alignment: .firstTextBaseline, spacing: 8) {
            Image(systemName: symbol)
                .foregroundStyle(accent ?? .secondary)
            Text(notice.text)
                .foregroundStyle(.primary)
                .multilineTextAlignment(.leading)
                .lineLimit(3)
                .fixedSize(horizontal: false, vertical: true)
        }
        .font(.callout.weight(.medium))
        .padding(.horizontal, 18)
        .padding(.vertical, 10)
        // The glass BEHIND the words, not around them: content inside a
        // glass effect waits for the glass's own appearance, and a notice
        // comes and goes in seconds.
        .background {
            Capsule()
                .fill(.clear)
                .glassEffect(.regular.tint(accent?.opacity(0.22)),
                             in: Capsule())
        }
        // Its rim: the level's colour, or -- a plain notice, whose glass
        // over a white window all but vanishes -- a hairline.
        .overlay {
            Capsule().strokeBorder(accent?.opacity(0.5)
                                       ?? Color.primary.opacity(0.14),
                                   lineWidth: 1)
        }
        .shadow(color: .black.opacity(0.12), radius: 8, y: 2)
        .contentShape(Capsule())
        .onTapGesture(perform: dismiss)
        .help("Click to dismiss")
        .accessibilityElement(children: .combine)
    }
}

/// A generation's progress where the small stage would be: a bar and
/// its phase.
private struct CompactStatus: View {
    @Bindable var model: AppModel

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            PhaseBar(fraction: model.generationPhase?.fraction)
                .progressViewStyle(.linear)
            Text(model.generationCaption)
                .font(.caption)
                .monospacedDigit()
                .foregroundStyle(.secondary)
                .lineLimit(1)
        }
    }
}

/// The Valtz mark in glass with a soft shadow, rendered with Metal
/// (Mark/MarkView), about twice the size the painted mark was shown at.
/// A light sweeps across it at startup, when a generation is requested
/// and when it is clicked (`replay`); otherwise it is still. (The frame
/// is larger than the mark: it leaves room for the shadow; the mark
/// itself is ~245 x 192 pt.)
struct HeroMark: View {
    let sweep: Int
    var replay: () -> Void = {}

    var body: some View {
        Button(action: replay) {
            MarkView(animating: false, material: .glass, sweep: sweep,
                     shadow: true)
                .aspectRatio(294.0 / 253.0, contentMode: .fit)
                .frame(maxWidth: 294, maxHeight: 253)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel("Valtz")
    }
}

/// The preview / result, framed, with the compare controls under it --
/// or, `small` (the Prompt Editor's top left), what it shows alone: A, a
/// player with its own controls, a thin progress bar; no compare, no
/// zoom.
/// The stage's player: a view of its own, so what changes with each
/// step of a look or a sound -- the clip's look, its stack's plan -- is
/// read here alone. Read in the stage's body, a grade wheel's drag on a
/// clip evaluated and laid out the whole stage again at every step.
private struct StagePlayer: View {
    @Bindable var model: AppModel
    let url: URL
    let small: Bool
    let growth: StageGrowth?

    var body: some View {
        // A voice-over's take plays once to the end, never over again.
        VideoPlayerView(url: url,
                        loops: model.loopClips && !model.voiceOverRecording,
                        // Only a generated clip landing and a preview
                        // (DESIGN §10a); the rest is put there still.
                        autoplay: model.stageAutoplay,
                        identity: model.stageAssetId,
                        muted: model.stageMuted,
                        rate: model.stageFrameRate,
                        command: model.videoCommand,
                        look: model.stackPlayback == nil
                            ? model.stageClipLook : nil,
                        stack: model.stackPlayback,
                        artwork: model.stageIsAudio ? model.stage.a : nil,
                        // None over the picture: the stage's transport
                        // is in the row under it (StageTransport), the
                        // small stage's under it too.
                        controls: false,
                        core: model.core,
                        onFrame: { model.videoFrameChanged($0) },
                        onLastFrame: { model.videoLastFrame = $0 },
                        onRate: { model.videoRate = $0 },
                        onMuted: { model.videoMuted = $0 },
                        onCue: { model.voiceOverCued($0) },
                        onAutoplay: { model.stageAutoplayed() },
                        onGone: { model.stagePlayerGone($0, frame: $1) },
                        // The title bar's zoom (not the small stage's).
                        zoom: small ? nil : model.stage.zoomRequests,
                        growth: growth,
                        onViewport: { model.stage.setViewport($0) },
                        onShown: { model.stageVideoRect = $0 })
    }
}

struct ResultStage: View {
    @Bindable var model: AppModel
    /// The editor's own area, in the window (SimpleView): the drag ring
    /// reaches no further.
    let area: CGRect
    var small = false
    @State private var dropTargeted = false
    /// The compare (or clip) bar under the card, in the window: the ring
    /// leaves it out.
    @State private var barFrame: CGRect = .null
    /// The band's strips the pointer is over (dragRing).
    @State private var bandHovered: Set<Int> = []
    /// The card's width: the scrubber over the clip bar is as wide.
    @State private var cardWidth: CGFloat = 0

    /// How far outside the image the drag ring reaches.
    private let ringWidth: CGFloat = 28

    /// The guides' marks beside the card: guides shown over something of
    /// the project's they measure.
    /// The guides' marks set them by hand: not while view only (the
    /// lines still show).
    private var marksShown: Bool {
        model.showsGuides && !small && model.guideCanvas != nil
            && !model.viewOnly
    }
    private static let showsBand =
        ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT_RING"] != nil

    var body: some View {
        let ready = model.stageDragReady && model.canDragStage
        VStack(spacing: small ? 0 : 16) {
            GeometryReader { geo in
                // The guides' marks beside the card: room for them.
                let gutter = marksShown ? GuideMarks.gutter : .zero
                let room = CGSize(width: geo.size.width - 2 * gutter.width,
                                  height: geo.size.height - 2 * gutter.height)
                // Zoomed, the card grows with the picture (DESIGN §10)
                // -- not the small stage's, which is fitted.
                let fit = fitted(aspect: model.stage.layoutAspect, in: room)
                let growth = small ? nil
                    : StageGrowth(room: CGSize(width: max(0, room.width),
                                               height: max(0, room.height)),
                                  fit: fit)
                let size = growth.map { model.stage.card(in: $0) } ?? fit
                let lift = model.stageLift
                card(growth)
                    // Ready to drag: lifted -- a deeper, wider shadow --
                    // and a little faded.
                    .opacity((ready ? 0.82 : 1) * (1 - lift))
                    .shadow(color: .black.opacity(ready ? 0.36 : 0.22),
                            radius: (ready ? 40 : 24) + 30 * lift,
                            y: (ready ? 20 : 12) + 24 * lift)
                    // An asset viewed from the list is put down on the
                    // desk -- from above, larger -- and taken off again.
                    .scaleEffect(1 + 0.12 * lift)
                    .onGeometryChange(for: CGRect.self) {
                        $0.frame(in: .global)
                    } action: {
                        model.stageCardFrame = $0
                        cardWidth = $0.width
                    }
                    .tourTarget("stage")
                    // Media dropped on the stage are INSTANTIATED in its
                    // work: in the selected layer when it is blank, else
                    // in a new one right above it (StageDrop).
                    .overlay {
                        if dropTargeted {
                            RoundedRectangle(
                                cornerRadius: model.stageCornerRadius,
                                style: .continuous)
                                .strokeBorder(Color.accentColor, lineWidth: 3)
                                .allowsHitTesting(false)
                        }
                    }
                    .onDrop(of: DroppedMedia.dropTypes,
                            delegate: StageDrop(model: model,
                                                targeted: $dropTargeted))
                    // (none while the timeline is in the prompt's
                    // place: nowhere to drag the stage into)
                    .overlay { if !model.timelineOpen { dragRing } }
                    // Over the ring: a click on a mark is the mark's.
                    .overlay(alignment: .topLeading) {
                        if marksShown, let c = model.guideCanvas,
                           let g = model.stageGuides,
                           let r = model.stage.video != nil
                               ? model.stageVideoRect
                                   ?? CGRect(origin: .zero, size: size)
                               : model.stageCanvasRect {
                            GuideMarks(model: model, size: size, rect: r,
                                       canvas: c, guides: g)
                        }
                    }
                    .animation(.smooth(duration: 0.2), value: ready)
                    .frame(width: size.width, height: size.height)
                    // A generation's progress over the card's foot, at its
                    // own width, not the card's: a narrow picture -- a
                    // portrait in a short window -- squeezed it into a tall
                    // capsule, its caption cut, its time on two lines.
                    // Wider than the card it lies over the stage around it,
                    // bounded by the prompt box (or the timeline) alone.
                    .overlay(alignment: .bottom) {
                        if !small && model.isGenerating {
                            GenerationStatus(
                                model: model,
                                width: min(GenerationStatus.defaultWidth,
                                           statusRoom(geo.size.width)))
                                .padding(.bottom, 10)
                                .transition(.opacity)
                        }
                    }
                    .position(x: geo.size.width / 2, y: geo.size.height / 2)
            }
            if small && model.stageHasTransport {
                SmallTransport(model: model)
                    .frame(height: SimpleView.smallBar)
                    .transition(.opacity)
            }
            if !small {
            // One view whatever it holds, the one bar fading into the
            // other in place: its frame and its going are the bar's. (A
            // Group's modifiers are each branch's: the compare bar going as
            // a clip's came could clear the frame the clip's had just set.)
            ZStack(alignment: .bottom) {
            if model.stage.video != nil && model.stage.clip == nil {
                VStack(spacing: 6) {
                    // Where the player is, over its transport -- as wide as
                    // the clip, the transport's width at least; the
                    // timeline's ruler scrubs while it is open.
                    if !model.timelineOpen {
                        StageScrubber(model: model)
                            .frame(maxWidth: max(360, cardWidth))
                            .transition(.opacity)
                    }
                    ClipBar(loops: model.loopClips,
                            toggle: { model.loopClips.toggle() },
                            // The timeline's transport is the fuller one.
                            transport: model.timelineOpen
                                ? nil : StageTransport(model: model),
                            // View only: nothing made from it.
                            // View only, or an agent at work holding the
                            // project: nothing made from it.
                            canContinue: model.canContinueClip
                                && !model.viewOnly && !model.agentHolds,
                            options: { model.continueOptions },
                            referenceModel: model.modelName(
                                model.videoReferenceModel),
                            continueClip: {
                                model.continueClip(seconds: $0, method: $1)
                            },
                            menuRequest: model.continueMenuRequest,
                            canGrab: model.clipOnStage && !model.isGenerating
                                && !model.viewOnly && !model.agentHolds,
                            grabFrame: model.grabFrame)
                }
                .transition(.opacity)
            } else {
                VStack(spacing: 6) {
                // A still's pages, where a clip's transport would be,
                // while the timeline that steps them is not shown.
                if model.stagePagesShown {
                    StagePages(model: model)
                        .transition(.opacity)
                }
                HStack(spacing: 10) {
                CompareBar(
                    mode: model.stage.mode,
                    hasB: model.stage.b != nil,
                    wipeLine: model.stage.wipeLine,
                    // Shown while the compare is on (the title bar's
                    // button, or a result that changed what was there).
                    takesPictures: model.compareOn,
                    current: model.currentSlot,
                    setMode: model.setStageMode,
                    toggleWipeLine: model.toggleStageWipeLine,
                    swap: model.swapStage,
                    returnToCurrent: model.returnToCurrent,
                    drop: { model.dropOnCompare($1, in: $0) })
                // A picture's object made 3-D (DESIGN §6c), its result
                // into Assets.
                if model.to3DSource != nil && !model.compareOn
                    && !model.viewOnly && !model.agentHolds {
                    To3DButton(model: model)
                        .transition(.opacity)
                }
                }
                }
                .transition(.opacity)
            }
            }
            .onGeometryChange(for: CGRect.self) {
                $0.frame(in: .global)
            } action: {
                barFrame = $0
                model.stageBarFrame = $0
            }
            // Gone (the Prompt Editor's small stage has none): no click
            // kept by where it was.
            .onDisappear { model.stageBarFrame = .null }
            .transition(.opacity)
            }
        }
    }

    /// How wide the progress over the card may be: the prompt box's
    /// width -- the column's, at most -- or, while the timeline is open in
    /// its place, the timeline's (the stage's whole width).
    private func statusRoom(_ stage: CGFloat) -> CGFloat {
        model.timelineOpen ? stage : min(SimpleView.columnWidth, stage)
    }

    /// A clip's live preview loops; a finished clip plays; a picture is
    /// on the canvas (zoom, compare).
    @ViewBuilder
    private func media(_ growth: StageGrowth?) -> some View {
        if let clip = model.stage.clip {
            ClipView(clip: clip)
                .overlay {
                    if model.showsGuides && !small {
                        GuidesGrid(at: model.stageGuideFractions)
                    }
                }
                .overlay(alignment: .top) {
                    StageLabel(text: model.stage.aLabel)
                }
        } else if let url = model.stage.video {
            StagePlayer(model: model, url: url, small: small,
                        growth: growth)
                // The guides over the clip (View › Show Guides): the clip
                // fills the card, or lies where it is zoomed. Not over a
                // sound's waveform.
                .overlay {
                    if model.showsGuides && !small && !model.stageIsAudio {
                        GuidesGrid(at: model.stageGuideFractions,
                                   over: model.stageVideoRect)
                    }
                }
                // Markup on the clip (DESIGN §10a Markup): drawn at the
                // player's frame, the pointer in its canvas's pixels.
                // The Color panel's target tool takes the clip's pointer
                // the same way.
                .overlay {
                    let target = model.colorTargetReady
                    if !small && model.markupOnClip
                        && (model.markupReady || target) {
                        ClipMarkupView(
                            canvas: model.clipMarkupCanvas,
                            origin: model.clipMarkupOrigin,
                            shown: model.stageVideoRect,
                            overlay: model.markupOverlay,
                            cursor: target ? .crosshair
                                : model.markup.tool.cursor,
                            brushRadius: !target
                                && (model.markup.tool == .brush
                                    || model.markup.tool == .eraser)
                                ? model.markup.radius : 0,
                            brushSoftness: model.markup.softness,
                            onPointer: { e in
                                if model.colorTargetReady {
                                    model.colorTargetPointer(e)
                                } else {
                                    model.markupPointer(e)
                                }
                            },
                            onKey: { model.markupKey($0) },
                            canKey: { model.markupCan($0) })
                    }
                }
                // Not in the selected clip -- past its end, before its
                // start -- the timeline's black frames: a film's torn edge.
                .overlay {
                    if !small, let edge = model.clipEdge {
                        ClipEdgeMark(edge: edge)
                    }
                }
        } else {
            CompareCanvasView(
                imageA: model.stage.a, imageB: small ? nil : model.stage.b,
                surfaceA: model.stage.aSurface,
                surfaceB: small ? nil : model.stage.bSurface,
                fitA: model.stage.aFit, fitB: model.stage.bFit,
                wipeLine: model.stage.wipeLine,
                labelA: small ? "" : model.stage.aLabel,
                labelB: small ? "" : model.stage.bLabel,
                mode: small ? .a : model.stage.mode,
                fitRequest: model.stage.fitRequest,
                actualSizeRequest: model.stage.actualSizeRequest,
                zoomInRequest: model.stage.zoomInRequest,
                zoomOutRequest: model.stage.zoomOutRequest,
                unfitRequest: model.stage.unfitRequest,
                fitMargin: 1, growth: growth, background: nil,
                crop: model.stageCropPlacement,
                guides: model.showsGuides && !small,
                guidesAt: model.stageGuideFractions,
                onCanvasRect: { model.stageCanvasRect = $0 },
                // Markup's pointer -- or the Color panel's target tool's.
                markupActive: !small
                    && (model.markupReady || model.colorTargetReady),
                brushRadius: !model.colorTargetReady
                    && (model.markup.tool == .brush
                        || model.markup.tool == .eraser)
                    ? model.markup.radius : 0,
                brushSoftness: model.markup.softness,
                markupCursor: model.colorTargetReady ? .crosshair
                    : model.markup.tool.cursor,
                markupOverlay: model.markupOverlay,
                markupOrigin: model.stagePicture?.canvas.map {
                    CGPoint(x: $0.x, y: $0.y)
                } ?? .zero,
                onMarkupPointer: { e in
                    if model.colorTargetReady {
                        model.colorTargetPointer(e)
                    } else {
                        model.markupPointer(e)
                    }
                },
                // Inside the picture, past the band: the band let go
                // (CompareCanvas.onPointerOver -- its hover can miss it).
                // On the picture: the band (just outside it) let go
                // (CompareCanvas.onPointerOver -- its hover can miss it).
                onPointerOver: { _, _ in
                    guard model.stageDragReady else { return false }
                    model.stageDragReady = false
                    return true
                },
                onMarkupKey: { model.markupKey($0) },
                canMarkupKey: { model.markupCan($0) },
                onViewport: { model.stage.setViewport($0) },
                onModeFlip: { model.setStageMode($0) })
        }
    }

    private func card(_ growth: StageGrowth?) -> some View {
        media(growth)
            // What the stage shows when it is not the project's
            // composition (DESIGN §6a), named over its top left.
            .overlay(alignment: .topLeading) {
                if !small, let name = model.stageViewingName {
                    ViewingLabel(name: name)
                        .transition(.opacity)
                }
            }
            // An asset VIEWED from the list: ⓧ takes it off, the active
            // composition back (as Escape and a click elsewhere do).
            .overlay(alignment: .topTrailing) {
                if !small, model.temporaryPreviewOnStage {
                    CloseViewingButton { model.endTemporaryPreview() }
                        .transition(.opacity)
                }
            }
            // A clip's export, over the stage while it runs.
            .overlay {
                if model.exportShow != nil {
                    ExportOverlay(model: model, small: small)
                        .transition(.opacity)
                }
            }
            // A blank sound records into itself (DESIGN §7b).
            .overlay {
                if !small && model.showsCapture {
                    CaptureOverlay(model: model)
                        .transition(.opacity)
                }
            }
            // The small stage's progress: a thin bar in it. The stage's
            // is over the card, not in it (body).
            .overlay(alignment: .bottom) {
                if model.isGenerating && small {
                    PhaseBar(fraction: model.generationPhase?.fraction)
                        .progressViewStyle(.linear)
                        .padding(8)
                        .help(model.generationCaption)
                        .transition(.opacity)
                }
            }
            .background(Color(nsColor: .textBackgroundColor))
            // Rounded, or square to show the picture's own corners
            // (View › Round Stage Corners).
            .clipShape(RoundedRectangle(cornerRadius: model.stageCornerRadius,
                                        style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: model.stageCornerRadius,
                                 style: .continuous)
                    .strokeBorder(Color.primary.opacity(0.14), lineWidth: 0.5))
    }

    /// The band just outside the image: hovering it readies the image to
    /// be dragged (the hand cursor), and a drag from it carries it --
    /// into the prompt, as the picture to edit or a reference. The image
    /// is the result, or the picture dropped on the stage to edit (so a
    /// base taken out of the prompt can go back in). Inside the image
    /// the canvas keeps the pointer for panning and zooming: the band's
    /// shape leaves the image out.
    ///
    /// Only where nothing else is: the band is cut to the editor's own
    /// area and leaves the compare bar out. Reaching 28 pt past a card
    /// that fills the stage, it lay over the markup toolbar's lower edge
    /// (drawn after it, so on top) and under the title bar -- where a
    /// SwiftUI hover still fires, tracking being by geometry alone -- and
    /// readied the drag from there.
    private var dragRing: some View {
        GeometryReader { g in
            let o = g.frame(in: .global).origin
            let local = { (r: CGRect) -> CGRect in
                r.isNull ? r : r.offsetBy(dx: -o.x, dy: -o.y)
            }
            // The guides' marks to the right and below: theirs.
            let marks = marksShown ? [
                CGRect(x: g.size.width - ringWidth, y: 0,
                       width: ringWidth, height: g.size.height),
                CGRect(x: 0, y: g.size.height - ringWidth,
                       width: g.size.width, height: ringWidth),
            ] : []
            // The band as RECTANGLES -- its top, bottom, left and right
            // strips, each cut to the editor's area and around the
            // cut-outs -- never one view shaped by contentShape: on macOS
            // 26 (fullscreen, reported) SwiftUI hit-tested the shaped
            // view's drag and pointer style by its whole frame, the
            // picture's middle included: the grab hand over every markup
            // tool, a stroke dragging the picture. A rectangle's frame is
            // its hit region on every macOS.
            let pieces = bandPieces(size: g.size, inset: ringWidth,
                                    open: local(area),
                                    cutouts: [local(barFrame)] + marks)
            ZStack(alignment: .topLeading) {
                ForEach(pieces.indices, id: \.self) { i in
                    let r = pieces[i]
                    Color.clear
                        .frame(width: r.width, height: r.height)
                        .contentShape(Rectangle())
                        // VALTZ_SNAPSHOT_RING=1: the band drawn, to see
                        // where it reaches.
                        .overlay {
                            if Self.showsBand {
                                Color.red.opacity(0.35)
                                    .allowsHitTesting(false)
                            }
                        }
                        .onContinuousHover { phase in
                            // Over any strip, ready; off all of them, not
                            // (a strip's end and the next's start come in
                            // either order).
                            switch phase {
                            case .active:
                                bandHovered.insert(i)
                            case .ended:
                                bandHovered.remove(i)
                            }
                            model.stageDragReady = !model.timelineOpen
                                && !bandHovered.isEmpty
                        }
                        .pointerStyle(.grabIdle)
                        // What the band is for, said where it is.
                        .help("Drag the stage into the prompt box to make what it shows a reference")
                        .onDrag {
                            // Into the prompt, what it shows is CAPTURED
                            // -- every edit with it
                            // (AppModel.addStageToPrompt); anywhere else,
                            // the file of what it shows, flattened.
                            let provider = model.stageDragFile()
                                .map { NSItemProvider(object: $0 as NSURL) }
                                ?? NSItemProvider()
                            provider.registerObject(
                                AppModel.stagePrefix as NSString,
                                visibility: .ownProcess)
                            return provider
                        } preview: {
                            dragPreview
                        }
                        .offset(x: r.minX, y: r.minY)
                }
            }
            .frame(width: g.size.width, height: g.size.height,
                   alignment: .topLeading)
            .onChange(of: pieces) { bandHovered.removeAll() }
            // The timeline in the prompt's place: nowhere to drag the
            // stage into, so no band -- back with the prompt box.
            .onChange(of: model.timelineOpen) { _, open in
                if open {
                    bandHovered.removeAll()
                    model.stageDragReady = false
                }
            }
        }
        .padding(-ringWidth)
        .allowsHitTesting(model.canDragStage && !model.timelineOpen)
    }

    @ViewBuilder
    private var dragPreview: some View {
        if let img = model.stage.a {
            Image(decorative: img, scale: 1)
                .resizable()
                .scaledToFit()
                .frame(width: 180, height: 180)
                .clipShape(RoundedRectangle(cornerRadius: 8,
                                            style: .continuous))
        }
    }

    private func fitted(aspect: CGFloat, in box: CGSize) -> CGSize {
        fittedSize(aspect: aspect, in: box)
    }
}

/// The largest size of `aspect` inside `box`.
private func fittedSize(aspect: CGFloat, in box: CGSize) -> CGSize {
    guard box.width > 0, box.height > 0, aspect > 0 else { return box }
    let w = min(box.width, box.height * aspect)
    return CGSize(width: w, height: w / aspect)
}


/// Continue's menu while it is open (a scripted snapshot reads and closes
/// it).
@MainActor
enum ClipBarMenu {
    static weak var opened: NSMenu?
}

/// What a finished clip offers under the stage, in the compare bar's
/// style: whether it plays once or loops, its TRANSPORT (StageTransport;
/// none while the timeline, whose own is the fuller one, is open), a
/// still of the frame shown, and -- where a model reads clips (Ref2VA),
/// or the clip kept its latents -- carrying it on, from a menu: its last
/// seconds read as a reference; for a clip that kept its latents, from
/// them too (DESIGN §4e).
private struct ClipBar: View {
    let loops: Bool
    let toggle: () -> Void
    var transport: StageTransport?
    var canContinue = false
    /// Asked as the menu opens: the core says what the latents cover.
    var options: () -> AppModel.ContinueOptions = { .init() }
    var referenceModel = ""
    var continueClip: (Int, AppModel.ContinueMethod) -> Void = { _, _ in }
    /// A scripted snapshot opening the menu (VALTZ_SNAPSHOT_CONTINUE_MENU).
    var menuRequest = 0
    var canGrab = false
    var grabFrame: () -> Void = {}
    @State private var anchor = MenuAnchor()

    var body: some View {
        HStack(spacing: 10) {
            // Loop goes with the transport -- its mute and its playback
            // -- shown with the prompt box, not the timeline's.
            if let transport {
                TitleBarButton(symbol: "repeat", title: "Loop",
                               help: loops ? "Play the clip once"
                                           : "Play the clip again and again",
                               on: loops, action: toggle)
                    .titleBarCapsule()
                    .transition(.opacity)
                transport
                    .transition(.opacity)
            }
            if canGrab {
                TitleBarButton(symbol: "camera.viewfinder",
                               title: "Grab Frame",
                               help: "Grab this frame as a still, into the prompt",
                               on: false, labeled: true,
                               action: grabFrame)
                    .titleBarCapsule()
            }
            if canContinue {
                TitleBarButton(symbol: "arrow.right.to.line",
                               title: "Continue",
                               help: "Continue the clip from its end: its picture and sound, or the latents it kept",
                               on: false, labeled: true,
                               action: openMenu)
                    .background(MenuAnchorView(anchor: anchor))
                    .titleBarCapsule()
                    .onChange(of: menuRequest) { openMenu() }
            }
        }
        .transition(.opacity.combined(with: .scale(scale: 0.95)))
    }

    /// Continue's menu (ContinueMenu), under the button.
    private func openMenu() {
        let o = options()
        guard !o.isEmpty else { return }
        let menu = ContinueMenu.make(o, referenceModel: referenceModel,
                                     continueClip: continueClip)
        ClipBarMenu.opened = menu
        if let v = anchor.view, v.window != nil {
            menu.popUp(positioning: nil,
                       at: NSPoint(x: 0, y: v.isFlipped ? v.bounds.maxY + 6
                                                        : -6),
                       in: v)
        }
    }
}

/// Continue's menu (DESIGN §4e), as the editor's row under a clip and
/// Gen's tool row open it: the guide's lengths -- what was asked, and
/// under it what the model takes ("2.3 s · 56 frames"); a clip that kept
/// its latents first what they carry -- through its end (FL2VA), its
/// last seconds (Ref2VA) -- then its last seconds read as a reference.
@MainActor
enum ContinueMenu {
    static func make(_ o: AppModel.ContinueOptions, referenceModel: String,
                     continueClip: @escaping (Int, AppModel.ContinueMethod)
                         -> Void) -> NSMenu {
        let menu = NSMenu()
        func head(_ title: String) {
            let item = NSMenuItem(title: title, action: nil,
                                  keyEquivalent: "")
            item.isEnabled = false
            menu.addItem(item)
        }
        func lengths(_ guides: [AppModel.GuideLength],
                     _ method: AppModel.ContinueMethod, named: Bool) {
            for g in guides {
                let item = MenuAction.item(
                    named ? String(localized: "Last \(String(g.asked)) Seconds")
                           : String(localized: "\(String(g.asked)) Seconds"),
                    symbol: "arrow.right.to.line") { [continueClip] in
                    continueClip(g.asked, method)
                }
                let s = String(format: "%.1f", g.seconds)
                let n = String(g.frames)
                item.subtitle = named
                    ? String(localized: "\(s) s · \(n) frames · \(referenceModel)")
                    : String(localized: "\(s) s · \(n) frames")
                menu.addItem(item)
            }
        }
        let latent = o.through != nil || !o.latentGuides.isEmpty
        if latent {
            head(String(localized: "From Its Kept Latents"))
            if let t = o.through {
                let item = MenuAction.item(
                    String(localized: "Through Its End"),
                    symbol: "arrow.right.to.line.compact") { [continueClip] in
                    continueClip(0, .through)
                }
                let n = String(t.frames)
                item.subtitle = String(localized: "\(n) frames redone · \(t.model)")
                menu.addItem(item)
                // ...its guide cleaned: each redone frame restored by an
                // image edit, a chain's noise fading out over them --
                // where the model's guide can be (FL2VA's).
                if t.cleans {
                    let clean = MenuAction.item(
                        String(localized: "Through Its End, Cleaned"),
                        symbol: "sparkles") { [continueClip] in
                        continueClip(0, .cleaned)
                    }
                    clean.subtitle = String(localized: "\(n) frames restored, the noise fading out · slower")
                    clean.toolTip = String(localized: "Each of the frames redone is restored by an image edit, its own tones kept, and they are shown in place of the clip's last frames, the noise built up over continuations fading out. Its sound carries on as before.")
                    menu.addItem(clean)
                }
            }
            lengths(o.latentGuides, .latents, named: true)
        }
        if !o.guides.isEmpty {
            if latent {
                menu.addItem(.separator())
                head(String(localized: "From Its Picture and Sound"))
                lengths(o.guides, .reference, named: true)
            } else {
                head(String(localized: "Continue from the Clip's Last"))
                lengths(o.guides, .reference, named: false)
            }
        }
        return menu
    }
}

/// The stage's transport, in the row under a finished clip (or a sound,
/// a timeline) -- in place of AVKit's floating controls, which came and
/// went over the picture unsteadily and lay in the way:
///
///   🔈    |<   <<   ◁|   ▶ / ‖   |▷   >>   >|
///
/// the timeline's nine (Timeline.transport) less its backward play, play
/// and pause one button in the middle, the player's sound off or on at
/// its left. |< and >| go from event to event of the composition worked
/// on, else to the clip's start and end; a sound steps 10 ms (⌥ 1 ms).
/// Their keys are Valtz's (AppModel.trimKey, playerKey): ⌘← ← Space → ⌘→,
/// Home and End the start and the end.
struct StageTransport: View {
    @Bindable var model: AppModel

    var body: some View {
        TransportButtons(
            rate: model.videoRate, muted: model.videoMuted,
            sound: model.stageIsAudio, events: model.timelineAsset != nil,
            act: .init(
                mute: act(model.videoMuted ? "unmute" : "mute",
                          model.toggleMute),
                previous: act("previous event") {
                    model.stageEvent(next: false)
                },
                rewind: act("fast rewind", model.fastRewind),
                stepBack: act("step back") { model.stepVideo(-1) },
                playPause: act(model.videoRate != 0 ? "pause" : "play") {
                    model.playVideo(rate: model.videoRate != 0 ? 0 : 1)
                },
                stepForward: act("step forward") { model.stepVideo(1) },
                forward: act("fast forward", model.fastForward),
                next: act("next event") { model.stageEvent(next: true) }))
        // A voice-over's take under way: the player plays on, muted.
        .disabled(model.voiceOverRecording)
    }

    /// A button's action, said in the system log as it runs (stage-bar).
    private func act(_ name: String,
                     _ f: @escaping () -> Void) -> () -> Void {
        { [model] in
            model.noteBar("transport: \(name)")
            f()
        }
    }
}

/// The transport's buttons, as the stage's row and the Atlas's player
/// show them: the sound off or on, then |< << ◁| ▶/‖ |▷ >> >| -- |< >|
/// from event to event (`events`), else the start and the end; a sound
/// steps 10 ms. Their keys are the ⌘? labels' (AppModel.trimKey,
/// playerKey; atlasKey).
struct TransportButtons: View {
    struct Actions {
        var mute: () -> Void
        var previous: () -> Void
        var rewind: () -> Void
        var stepBack: () -> Void
        var playPause: () -> Void
        var stepForward: () -> Void
        var forward: () -> Void
        var next: () -> Void
    }
    let rate: Float
    let muted: Bool
    let sound: Bool
    let events: Bool
    /// Five alone -- |< ◁| ▶ |▷ >| -- no mute (the sound as it was left)
    /// and no fast wind: Gen's crop row beside it.
    var compact = false
    /// Three alone -- |< ▶ >| -- where five do not fit (Gen's stage in a
    /// narrow column).
    var minimal = false
    /// The sound's button: none where nothing is heard (a 3-D scene).
    var mutes = true
    /// The mute button's MENU in its place (Gen's stage of several: the
    /// one heard chosen): a click opens it, under the button.
    var muteMenu: AnyView? = nil
    /// Its menu open (the owner's: a script opens it too).
    var muteMenuShown: Binding<Bool> = .constant(false)
    let act: Actions
    /// When its menu last closed: a click on the button while it is open
    /// first dismisses it (a click outside it), then reaches the button --
    /// which, toggling, opened it again.
    @State private var menuClosed = Date.distantPast

    var body: some View {
        HStack(spacing: 10) {
            // The player's sound, off or on: what plays heard or not, its
            // layers' own volumes as they are.
            if !compact && !minimal && mutes {
                TitleBarButton(
                    symbol: muted ? "speaker.slash.fill"
                                  : "speaker.wave.2.fill",
                    title: muted ? "Unmute" : "Mute",
                    help: muteMenu != nil
                        ? "Choose which one is heard"
                        : muted ? "Turn the sound on" : "Turn the sound off",
                    on: muted, action: {
                        if muteMenu != nil {
                            // Closed by this very click: it stays closed.
                            if Date().timeIntervalSince(menuClosed) < 0.3 {
                                return
                            }
                            muteMenuShown.wrappedValue.toggle()
                        } else {
                            act.mute()
                        }
                    })
                    .titleBarCapsule()
                    .popover(isPresented: muteMenuShown,
                             arrowEdge: .top) {
                        muteMenu
                    }
                    .onChange(of: muteMenuShown.wrappedValue) { _, open in
                        if !open { menuClosed = Date() }
                    }
            }
            buttons.titleBarCapsule()
        }
    }

    private var buttons: some View {
        let r = rate
        return HStack(spacing: 0) {
            TitleBarButton(
                symbol: "backward.end.fill", title: "Previous Event",
                help: events
                    ? "Previous event: a key, where a layer begins or ends, the start"
                    : "Go to the start",
                action: act.previous)
                .shortcutHint("⌘←")
            if !compact && !minimal {
                TitleBarButton(symbol: "backward.fill", title: "Fast Rewind",
                               help: "Fast rewind", on: r < -1,
                               action: act.rewind)
            }
            if !minimal {
                TitleBarButton(
                    symbol: "backward.frame.fill", title: "Step Back",
                    help: sound ? "Back 10 ms (with ⌥, 1 ms)"
                                : "Back one frame",
                    action: act.stepBack)
                    .shortcutHint("←")
            }
            TitleBarButton(
                symbol: r != 0 ? "pause.fill" : "play.fill",
                title: r != 0 ? "Pause" : "Play",
                help: r != 0 ? "Pause (Space)" : "Play (Space)",
                action: act.playPause)
                .shortcutHint(String(localized: "Space"))
            if !minimal {
                TitleBarButton(
                    symbol: "forward.frame.fill", title: "Step Forward",
                    help: sound ? "On 10 ms (with ⌥, 1 ms)"
                                : "On one frame",
                    action: act.stepForward)
                    .shortcutHint("→")
            }
            if !compact && !minimal {
                TitleBarButton(symbol: "forward.fill", title: "Fast Forward",
                               help: "Fast forward", on: r > 1,
                               action: act.forward)
            }
            TitleBarButton(
                symbol: "forward.end.fill", title: "Next Event",
                help: events
                    ? "Next event: a key, where a layer begins or ends, the end"
                    : "Go to the end",
                action: act.next)
                .shortcutHint("⌘→")
        }
    }
}

/// A caption over a clip's preview, as the canvas captions a picture
/// (which it draws itself): small white type on a dark plate, centred at
/// the top.
struct StageLabel: View {
    let text: String

    var body: some View {
        if !text.isEmpty {
            Text(verbatim: text)
                .font(.system(size: 11, weight: .medium))
                .foregroundStyle(.white)
                .padding(.horizontal, 7)
                .padding(.vertical, 3)
                .background(.black.opacity(0.55),
                            in: RoundedRectangle(cornerRadius: 4))
                .padding(.top, 8)
                .allowsHitTesting(false)
        }
    }
}

/// ⓧ over the stage's top right while an asset from the list is viewed:
/// back to the composition being edited.
private struct CloseViewingButton: View {
    let close: () -> Void

    var body: some View {
        Button(action: close) {
            Image(systemName: "xmark.circle.fill")
                .font(.system(size: 20))
                .symbolRenderingMode(.palette)
                .foregroundStyle(.white, .black.opacity(0.55))
        }
        .buttonStyle(.plain)
        .padding(8)
        .help(String(localized: "Close the preview: back to the composition being edited"))
        .accessibilityLabel(Text("Close the Preview"))
    }
}

/// "Viewing <name>": the stage shows an asset that is not the project's
/// composition -- a result of another kind, an asset set active, the
/// picture to edit. Small, over its top left, out of the pointer's way.
private struct ViewingLabel: View {
    let name: String

    var body: some View {
        HStack(spacing: 4) {
            Image(systemName: "eye")
                .font(.system(size: 10, weight: .semibold))
            Text("Viewing \(name)")
                .font(.system(size: 11, weight: .medium))
                .lineLimit(1)
                .truncationMode(.middle)
        }
        .foregroundStyle(.white)
        .padding(.horizontal, 7)
        .padding(.vertical, 3)
        .background(.black.opacity(0.55),
                    in: RoundedRectangle(cornerRadius: 4))
        .frame(maxWidth: 360, alignment: .leading)
        .padding(.top, 8)
        .padding(.leading, 8)
        .allowsHitTesting(false)
        .accessibilityLabel(Text("Viewing \(name)"))
    }
}

/// The drag band's rectangles: a strip of `inset` along each edge of a
/// view of `size` (the card padded out by it: the band lies just outside
/// the picture), each cut to `open` (the editor's area, in the view's
/// points; null: none) and around every `cutouts` rect.
func bandPieces(size: CGSize, inset: CGFloat = 28, open: CGRect,
                cutouts: [CGRect]) -> [CGRect] {
    guard !open.isNull, size.width > 2 * inset, size.height > 2 * inset
    else { return [] }
    let w = size.width, h = size.height
    var out = [
        CGRect(x: 0, y: 0, width: w, height: inset),
        CGRect(x: 0, y: h - inset, width: w, height: inset),
        CGRect(x: 0, y: inset, width: inset, height: h - 2 * inset),
        CGRect(x: w - inset, y: inset, width: inset, height: h - 2 * inset),
    ].map { $0.intersection(open) }.filter { !$0.isNull && !$0.isEmpty }
    for c in cutouts where !c.isNull && !c.isEmpty {
        out = out.flatMap { r -> [CGRect] in
            let x = r.intersection(c)
            guard !x.isNull, !x.isEmpty else { return [r] }
            // What is left of r around x: above, below, then the sides
            // between them.
            return [
                CGRect(x: r.minX, y: r.minY, width: r.width,
                       height: x.minY - r.minY),
                CGRect(x: r.minX, y: x.maxY, width: r.width,
                       height: r.maxY - x.maxY),
                CGRect(x: r.minX, y: x.minY, width: x.minX - r.minX,
                       height: x.height),
                CGRect(x: x.maxX, y: x.minY, width: r.maxX - x.maxX,
                       height: x.height),
            ].filter { $0.width > 0.5 && $0.height > 0.5 }
        }
    }
    return out
}

/// The assistant's rewrite, offered -- never applied without asking.
/// A generation refused for lack of memory: what vpipe asked for -- the
/// refused step part by part, each budget's need and room, the plan by
/// phase -- and what to change: a shorter clip, a smaller size, fewer
/// references, each also marked where it is set (the generation card's
/// rows, the reference row) while it is still as it failed.
struct MemoryFailureCard: View {
    @Bindable var model: AppModel
    let failure: MemoryFailure

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(alignment: .firstTextBaseline, spacing: 8) {
                Image(systemName: "exclamationmark.triangle.fill")
                    .foregroundStyle(.orange)
                Text(failure.message)
                    .font(.callout.weight(.medium))
                    .fixedSize(horizontal: false, vertical: true)
                Spacer(minLength: 8)
                Button {
                    model.dismissMemoryFailure()
                } label: {
                    Image(systemName: "xmark")
                }
                .buttonStyle(.borderless)
                .help("Dismiss")
            }
            breakdown
            if !suggestions.isEmpty {
                VStack(alignment: .leading, spacing: 6) {
                    Text("To make it fit")
                        .font(.caption.weight(.semibold))
                        .foregroundStyle(.secondary)
                    HStack(spacing: 8) {
                        ForEach(suggestions, id: \.title) { s in
                            Button(action: s.action) {
                                HStack(spacing: 5) {
                                    Image(systemName: s.done
                                          ? "checkmark.circle.fill" : s.symbol)
                                    VStack(alignment: .leading, spacing: 0) {
                                        Text(s.title)
                                        Text(s.now)
                                            .font(.caption2)
                                            .foregroundStyle(.secondary)
                                    }
                                }
                            }
                            .buttonStyle(.glass)
                            .tint(s.done ? .green : .orange)
                            .help(s.help)
                        }
                    }
                    .buttonBorderShape(.roundedRectangle(radius: 10))
                }
            }
        }
        .padding(16)
        .glassEffect(.regular, in: RoundedRectangle(cornerRadius: 18,
                                                    style: .continuous))
    }

    /// What the refused step asked for, and each budget against it; the
    /// plan, by phase, beneath.
    private var breakdown: some View {
        Grid(alignment: .leading, horizontalSpacing: 14, verticalSpacing: 3) {
            GridRow {
                Text(failure.step == "decode"
                     ? String(localized: "Decoding asked for")
                     : failure.step == "upscale"
                     ? String(localized: "Upscaling asked for")
                     : String(localized: "Denoising asked for"))
                    .foregroundStyle(.secondary)
                Text(MemoryFailure.size(failure.need))
                    .monospacedDigit()
                    .gridColumnAlignment(.trailing)
            }
            ForEach(failure.parts, id: \.name) { p in
                GridRow {
                    Text(MemoryFailure.partName(p.name))
                        .padding(.leading, 12)
                    Text(MemoryFailure.size(p.bytes)).monospacedDigit()
                }
            }
            ForEach(failure.gates, id: \.name) { g in
                GridRow {
                    Text(MemoryFailure.partName(g.name))
                    Text(String(localized: "\(MemoryFailure.size(g.have)) available"))
                        .monospacedDigit()
                    Text(g.ok ? String(localized: "enough")
                         : String(localized: "\(MemoryFailure.size(g.need)) wanted"))
                        .monospacedDigit()
                        .foregroundStyle(g.ok ? Color.secondary : .red)
                }
            }
            if failure.planPeak > 0 {
                GridRow {
                    Text("Planned before loading")
                        .foregroundStyle(.secondary)
                    Text(MemoryFailure.size(failure.planPeak)).monospacedDigit()
                    Text(String(localized: "of \(MemoryFailure.size(failure.ram))"))
                        .foregroundStyle(.secondary)
                }
                ForEach(failure.phases, id: \.name) { p in
                    GridRow {
                        Text(MemoryFailure.partName(p.name))
                            .padding(.leading, 12)
                            .fontWeight(p.name == failure.planPhase
                                        ? .semibold : .regular)
                        Text(MemoryFailure.size(p.bytes)).monospacedDigit()
                    }
                }
            }
        }
        .font(.caption)
    }

    private struct Suggestion {
        let title: String
        let now: String
        let symbol: String
        let help: String
        /// Lowered already: no longer as it failed.
        let done: Bool
        let action: () -> Void
    }

    private var suggestions: [Suggestion] {
        var out: [Suggestion] = []
        if let s = failure.seconds, model.activeModality == .video {
            out.append(Suggestion(
                title: String(localized: "A shorter clip"),
                now: String(localized: "was \(String(format: "%.1f", s)) s"),
                symbol: "timer",
                help: String(localized: "Length, in the generation card: the memory a clip needs grows with its frames"),
                done: !model.suggestsShorterClip,
                action: model.showMemorySuggestion))
        }
        if let w = failure.width, let h = failure.height {
            out.append(Suggestion(
                title: String(localized: "A smaller size"),
                now: String(localized: "was \(String(w)) × \(String(h))"),
                symbol: "arrow.down.right.and.arrow.up.left",
                help: String(localized: "Size, in the generation card: the memory grows with the pixels of each frame"),
                done: !model.suggestsSmallerSize,
                action: model.showMemorySuggestion))
        }
        if let id = failure.readQuarterOf {
            out.append(Suggestion(
                title: String(localized: "Read a quarter of the size"),
                now: String(localized: "was its own size"),
                symbol: "rectangle.compress.vertical",
                help: String(localized: "Settings › Upscaling › RelayVSR › Read At: the clip read at a quarter of the size shown, its 4x made at that size -- the memory grows with the frame read. Then Render Upscaled again."),
                done: !model.suggestsReadingAQuarter,
                action: { model.readAQuarter(id) }))
        }
        if let n = failure.references, n > 0 {
            out.append(Suggestion(
                title: String(localized: "Fewer references"),
                now: String(localized: "was \(String(n))"),
                symbol: "photo.stack",
                help: String(localized: "The row over the prompt: each reference is read alongside the clip"),
                done: !model.suggestsFewerReferences,
                action: {}))
        }
        return out
    }
}

struct SuggestionCard: View {
    let prompt: String
    /// Still being written: its words as far as they have come.
    var writing = false
    /// What the helper read and wrote, how fast -- shown while Settings ›
    /// Agentic Helper › Show the Helper's Speed is on.
    var stats: AgentTurnStats?
    /// How tall its words stand before they scroll (`textCap`).
    var maxTextHeight: CGFloat = 160
    let accept: () -> Void
    let dismiss: () -> Void
    /// The Prompt Editor, the suggestion beside the prompt: read whole,
    /// edited, applied there.
    var review: (() -> Void)?

    /// The words' height in the box: whole lines, as many as a sixth of
    /// the window's height holds, three to ten. A long suggestion -- a
    /// clip's, in its model's sections -- scrolls rather than pushing the
    /// stage and the prompt out of the window.
    static func textCap(window: CGFloat) -> CGFloat {
        let line = SuggestionText.lineHeight
        let n = min(10, max(3, Int(window / 6 / line)))
        return CGFloat(n) * line
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 6) {
                Label("Suggested prompt", systemImage: "sparkles")
                if writing {
                    ProgressView().controlSize(.mini)
                    Text("Writing…")
                }
            }
            .font(.caption.weight(.semibold))
            .foregroundStyle(.secondary)
            if !prompt.isEmpty {
                SuggestionText(text: prompt, writing: writing,
                               maxHeight: maxTextHeight)
            }
            if let stats, !stats.isEmpty {
                AgentSpeedText(stats: stats)
            }
            HStack {
                if let review {
                    Button(action: review) {
                        Label("Prompt Editor",
                              systemImage: "rectangle.expand.vertical")
                    }
                    .buttonStyle(.glass)
                    .help("Read and edit the suggestion beside the prompt, in the Prompt Editor (⇧⌘E)")
                }
                Spacer()
                Button(writing ? "Stop" : "Dismiss", action: dismiss)
                    .buttonStyle(.glass)
                    .help(writing ? "Stop the assistant; the prompt stays as it is"
                                  : "Keep the prompt as it is")
                Button("Use Prompt", action: accept)
                    .buttonStyle(.glassProminent)
                    .disabled(writing)
            }
            .buttonBorderShape(.roundedRectangle(radius: 10))
        }
        .padding(16)
        .glassEffect(.regular, in: RoundedRectangle(cornerRadius: 18,
                                                    style: .continuous))
    }
}

/// The suggestion's words in the box's card: read only, selectable, as
/// tall as they wrap up to `maxHeight` -- past it they scroll, with the
/// compact prompt's scroll bar, there while they do. The assistant's
/// words are followed at the end as they come.
struct SuggestionText: NSViewRepresentable {
    let text: String
    var writing = false
    let maxHeight: CGFloat

    static let font = NSFont.preferredFont(forTextStyle: .callout)
    static let lineHeight = NSLayoutManager().defaultLineHeight(for: font)
    static var attributes: [NSAttributedString.Key: Any] {
        [.font: font, .foregroundColor: NSColor.labelColor]
    }

    @MainActor
    final class Coordinator {
        weak var textView: NSTextView?
        var shown = ""
        /// The words laid out apart, at the width SwiftUI offers: their
        /// height, as the text view will lay them.
        let storage = NSTextStorage()
        let layout = NSLayoutManager()
        let container = NSTextContainer(
            size: NSSize(width: 0, height: CGFloat.greatestFiniteMagnitude))

        init() {
            container.lineFragmentPadding = 0
            layout.addTextContainer(container)
            storage.addLayoutManager(layout)
        }

        func height(of text: String, width: CGFloat) -> CGFloat {
            if storage.string != text {
                storage.setAttributedString(NSAttributedString(
                    string: text, attributes: SuggestionText.attributes))
            }
            container.size = NSSize(width: width,
                                    height: CGFloat.greatestFiniteMagnitude)
            layout.ensureLayout(for: container)
            return ceil(layout.usedRect(for: container).height)
        }
    }

    func makeCoordinator() -> Coordinator { Coordinator() }

    func makeNSView(context: Context) -> SuggestionScrollView {
        // TextKit 1, as the measure's: the same lines.
        let storage = NSTextStorage()
        let layout = NSLayoutManager()
        storage.addLayoutManager(layout)
        let container = NSTextContainer(
            size: NSSize(width: 0, height: CGFloat.greatestFiniteMagnitude))
        container.widthTracksTextView = true
        container.lineFragmentPadding = 0
        layout.addTextContainer(container)
        let tv = NSTextView(frame: .zero, textContainer: container)
        tv.isEditable = false
        tv.isSelectable = true
        tv.isRichText = false
        tv.drawsBackground = false
        tv.isVerticallyResizable = true
        tv.isHorizontallyResizable = false
        tv.minSize = .zero
        tv.maxSize = NSSize(width: CGFloat.greatestFiniteMagnitude,
                            height: CGFloat.greatestFiniteMagnitude)
        tv.autoresizingMask = [.width]
        tv.textContainerInset = .zero
        tv.font = Self.font
        tv.textColor = .labelColor
        context.coordinator.textView = tv

        let scroll = SuggestionScrollView()
        scroll.documentView = tv
        scroll.drawsBackground = false
        scroll.automaticallyAdjustsContentInsets = false
        scroll.verticalScroller = KnobScroller()
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.scrollerStyle = .overlay
        return scroll
    }

    func updateNSView(_ scroll: SuggestionScrollView, context: Context) {
        let c = context.coordinator
        guard let tv = c.textView, text != c.shown else { return }
        let was = c.shown
        c.shown = text
        if !was.isEmpty && text.hasPrefix(was) {
            // Written on: what is new, at the end -- followed while the
            // assistant writes.
            tv.textStorage?.append(NSAttributedString(
                string: String(text.dropFirst(was.count)),
                attributes: Self.attributes))
            if writing { tv.scrollToEndOfDocument(nil) }
        } else {
            tv.textStorage?.setAttributedString(NSAttributedString(
                string: text, attributes: Self.attributes))
            tv.scrollRangeToVisible(NSRange(location: 0, length: 0))
        }
    }

    func sizeThatFits(_ proposal: ProposedViewSize,
                      nsView: SuggestionScrollView,
                      context: Context) -> CGSize? {
        guard let w = proposal.width, w > 0, w.isFinite else { return nil }
        let h = context.coordinator.height(of: text, width: w)
        return CGSize(width: w,
                      height: min(maxHeight, max(Self.lineHeight, h)))
    }
}

/// The suggestion's scroll view: cut short, a scroll bar that stays (the
/// legacy style, as the compact prompt's); whole, none. The legacy bar
/// narrows the text, which only makes it longer, so this settles --
/// between passes. WITHIN one it did not: a style set from tile() or
/// reflectScrolledClipView tiles again before the setter returns, the
/// text re-wrapping and the clip view reflected, which came back here
/// and set it again, and a suggestion being written (scrolled to its end
/// at each piece) crashed Valtz on a main thread out of stack, ~1,958
/// levels deep, as reported. So the fit never runs inside itself: the
/// outer one sets the style, what it sets off returns at once.
final class SuggestionScrollView: NSScrollView {
    private var fitting = false

    override func tile() {
        super.tile()
        fitScroller()
    }

    override func reflectScrolledClipView(_ clip: NSClipView) {
        super.reflectScrolledClipView(clip)
        fitScroller()
    }

    private func fitScroller() {
        guard !fitting, let doc = documentView else { return }
        fitting = true
        defer { fitting = false }
        let cut = doc.frame.height > contentView.bounds.height + 0.5
        let style: NSScroller.Style = cut ? .legacy : .overlay
        if scrollerStyle != style {
            scrollerStyle = style
            autohidesScrollers = !cut
        }
    }
}
