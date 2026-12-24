import SwiftUI
import UniformTypeIdentifiers

/// The prompt card, the tab above it, and the tray of cards tucked under
/// it.
///
///   modality tab  Video | Image, on a grey tab over the card's top-left
///                 corner: what Start makes, chosen before nearly every
///                 Start, so the generation card can stay shut
///   prompt card   the prompt: its staged media in a row on top
///                 (ReferenceRow), split from the text by a hairline, and
///                 the text, which mentions them; attach and the
///                 assistant sit in its bottom-right corner
///   tray          cards hanging from under the prompt card, each a
///                 header at its bottom edge -- Adjust, Crop (Trim, for
///                 a clip), and the generation brief (model · size ·
///                 speed) with Start -- on one row, docked right with a
///                 small gap between
///
/// A header's chevron pulls its card out like a drawer: the card's body
/// slides down from under the prompt card, pushing the header row down,
/// and the header stays joined to it by concave rounded corners. The
/// other card stays behind, its header riding along on the same row and
/// shaded by the open card. At most one is open.
///
/// The tray is narrower than the prompt card, so its edges start well
/// inside the card's rounded corners, and it casts a shallower shadow.
/// Its silhouettes are drawn in one layer behind the content, from the
/// headers' measured frames, so the open card, its header and the other
/// header can be stacked in the order a drawer implies. Each frame is
/// taken against the tray's own, measured the same way: while the
/// composer itself moves (the inspector opening, a result landing), an
/// anchor resolves in the layer's space with that move still to come --
/// a header read 150 pt right of where it showed, then slid back -- and
/// the tray's anchor carries the same offset, which cancels.
struct ComposerStack: View {
    @Bindable var model: AppModel
    /// How tall the prompt card may grow: half the window.
    var maxPromptHeight: CGFloat = 240
    /// The most the composer may stand, all of it: the box's words give
    /// way first (never below three rows), so a short window keeps room
    /// for the stage -- its picture and, on Gen, its tool row. Infinity:
    /// no bound but `maxPromptHeight`.
    var maxComposerHeight: CGFloat = .infinity
    /// The Prompt Editor (DESIGN §10c): the card alone, the height it is
    /// given, its top square against the prompt toolbar and its tabs
    /// down its left side; no modality tab, no tray.
    var immersive = false
    /// The card's width in the editor (SimpleView sets it: wider while it
    /// is split -- a suggestion beside the prompt -- to the window's or
    /// the inspector's edge).
    var cardWidth: CGFloat = 680
    @State private var promptHeight: CGFloat = 60
    /// Its height not compact: what a tray closing grows it back to.
    @State private var promptFullHeight: CGFloat = 60
    /// The composer's height as laid out, less the words': what the box's
    /// row, tab, footer and tray take whatever the words.
    @State private var chromeHeight: CGFloat = 0
    /// Each card's body as laid out, open or not: how much taller the
    /// composer stands with it open.
    @State private var panelHeights: [ComposerPanel: CGFloat] = [:]
    @State private var promptLines = 1
    /// The editor's room for the two prompts and their badges.
    @State private var paneRoom: CGFloat = 0
    /// The agent's chat input's own height, lines and whole height --
    /// apart from the box's: given the box's as the Prompt Editor opened
    /// out of it, it measured its own a pass later and sprang to it on a
    /// curve of its own inside the card's, the input and the status row
    /// over it shaking before they settled. The box keeps its own for the
    /// way back.
    @State private var chatHeight: CGFloat = PromptEditor.chatMinHeight
    @State private var chatLines = 1
    @State private var chatFullHeight: CGFloat = PromptEditor.chatMinHeight
    @State private var dropTargeted = false
    /// The attach capture's card, where it lies in the prompt card; and
    /// its GHOST flying into the thumbnail it became.
    @State private var captureGhost: CGRect?
    @State private var ghostFlying = false
    /// The prompt card's coordinates: the card and the row's thumbnails.
    nonisolated static let cardSpace = "promptCard"
    /// The card last opened: it stays in front while it closes.
    @State private var lastPanel: ComposerPanel = .generate
    /// The card closing: kept built while its drawer shuts.
    @State private var closingPanel: ComposerPanel?
    /// The cards' headers' scroll view (`headerStrip`): where it is
    /// scrolled to, as it says, and a glide to a header under way.
    @State private var headerScroll = ScrollPosition()
    @State private var headerScrolled = HeaderScroll()
    @State private var headerGlide: Task<Void, Never>?
    /// One header's width, each the same (`iconTab`): what the row
    /// counts whole headers by.
    @State private var headerWidth: CGFloat = 0

    private let radius: CGFloat = 20
    private let tabRadius: CGFloat = 18
    /// The concave corners where an open card's header meets its body.
    private let fillet: CGFloat = 12
    /// How far the tray tucks under the prompt card.
    private let tuck: CGFloat = 22
    /// The tray's inset from each side of the card: past its corner.
    private let trayInset: CGFloat = 30
    /// The height of a header.
    private let tabHeight: CGFloat = 37
    /// Between the two headers.
    private let tabGap: CGFloat = 8

    /// The timeline in the prompt's place (DESIGN §10a Timeline): no
    /// modality tab, no generation card -- the other cards tucked under it
    /// as under the prompt.
    private var timeline: Bool { !immersive && model.composerShowsTimeline }

    var body: some View {
        // The tab first: its foot, under the card, is drawn behind it.
        VStack(alignment: .leading, spacing: 0) {
            if !immersive && !timeline {
                ModalityTab(model: model)
                    .transition(.opacity)
            }
            ZStack(alignment: .top) {
                if !immersive {
                    tray
                        // Under the wide timeline, where it is under the
                        // prompt: its width, centred, its headers at the
                        // prompt's right -- not out at the timeline's.
                        .frame(maxWidth: timeline
                               ? SimpleView.columnWidth - 2 * trayInset
                               : .infinity)
                        .padding(.horizontal, trayInset)
                        .padding(.top, timeline
                                 ? TimelineCard.height(rows: model.timelineRows)
                                     - tuck
                                 : rowHeight + boxHeight - tuck)
                        .transition(.opacity)
                }
                // The prompt slides out to the left as the timeline comes
                // in from the right, and back.
                if timeline {
                    TimelineCard(model: model)
                        .overlay(alignment: .leading) {
                            TimelineSwitch(model: model, toTimeline: false) {
                                model.showTimeline(false)
                            }
                            .tourTarget("timeline.close")
                            // A few points off its edge: of a piece with
                            // the box it switches.
                            .offset(x: -29)
                        }
                        .transition(.move(edge: .trailing)
                            .combined(with: .opacity))
                } else {
                    promptCard
                        .tourTarget("prompt.box")
                        .overlay(alignment: .trailing) {
                            if !immersive && model.timelineAvailable {
                                TimelineSwitch(model: model,
                                               toTimeline: true) {
                                    model.showTimeline(true)
                                }
                                .tourTarget("timeline.open")
                                .offset(x: 29)
                                .transition(.opacity)
                            }
                        }
                        .transition(.move(edge: .leading)
                            .combined(with: .opacity))
                }
            }
        }
        .onGeometryChange(for: CGFloat.self) { $0.size.height } action: {
            let c = max(0, $0 - (timeline ? 0 : boxHeight))
            if !immersive, abs(c - chromeHeight) > 0.5 { chromeHeight = c }
        }
        .onChange(of: model.openPanel) { was, p in
            // Custom's panel belongs to the generation card.
            if p != .generate { model.showsTuning = false }
            if let p { lastPanel = p }
            // Its header in the row, should it be scrolled out.
            if let p, p != .generate { revealHeader(p) }
            // The Crop card shows the whole canvas.
            if p == .crop { model.stage.fitRequest += 1 }
            // What the composer gains: the card opened, less the one it
            // replaces -- and the box, should it grow back.
            let body = { (p: ComposerPanel?) in
                p.flatMap { panelHeights[$0] } ?? 0
            }
            model.panelChanged(to: p, grows: body(p) - body(was),
                               regrows: max(0, (planPreview
                                                ? planFullHeight
                                                : promptFullHeight)
                                               - boxHeight))
        }
        // The generation card goes with the prompt.
        .onChange(of: model.timelineOpen) { _, open in
            if open && model.openPanel == .generate {
                withAnimation(AppModel.motion) { model.openPanel = nil }
            }
            if !open { model.timelineCutting = false }
        }
        // The Adjust and Crop tabs go when the stage has nothing for them;
        // their cards go with them.
        .onChange(of: model.showsAdjust) { _, shows in
            if !shows && (model.openPanel == .adjust
                          || model.openPanel == .color
                          || model.openPanel == .grade) {
                withAnimation(AppModel.motion) { model.openPanel = nil }
            }
            if !shows && (lastPanel == .adjust || lastPanel == .color
                          || lastPanel == .grade) {
                lastPanel = .generate
            }
        }
        // The target tool works while its panel is open.
        .onChange(of: model.openPanel) { was, p in
            if p != .color { model.colorTargeting = false }
            // The card shutting stays built for its drawer's animation.
            closingPanel = was
            Task { @MainActor in
                try? await Task.sleep(for: .seconds(0.6 * AppModel.animationScale))
                if closingPanel == was { closingPanel = nil }
            }
        }
        .onChange(of: model.showsCrop) { _, shows in
            if !shows && model.openPanel == .crop {
                withAnimation(AppModel.motion) { model.openPanel = nil }
            }
            if !shows && lastPanel == .crop { lastPanel = .generate }
        }
        .onChange(of: model.showsTrim) { _, shows in
            if !shows && model.openPanel == .trim {
                withAnimation(AppModel.motion) { model.openPanel = nil }
            }
            if !shows && lastPanel == .trim { lastPanel = .generate }
        }
        .onChange(of: model.showsAudio) { _, shows in
            if !shows && model.openPanel == .audio {
                withAnimation(AppModel.motion) { model.openPanel = nil }
            }
            if !shows && lastPanel == .audio { lastPanel = .generate }
        }
        // A new base brings its size and takes the stage; none gives the
        // stage back. Run from here, not from a didSet on the attachments:
        // a change made inside another property's mutation may never
        // reach the views.
        .onChange(of: model.baseAttachment?.url) { _, url in
            withAnimation(AppModel.motion) { model.baseChanged(to: url) }
        }
    }

    // MARK: Prompt card

    /// The ghost on its way, once both ends are known -- the card it
    /// was (shown first, where it stood) and the thumbnail it became.
    private func flyGhost() {
        guard !ghostFlying, captureGhost != nil,
              let to = model.capturedThumbFrame else { return }
        ghostFlying = true
        DispatchQueue.main.async {
            withAnimation(AppModel.motion) {
                captureGhost = to
            } completion: {
                captureGhost = nil
                ghostFlying = false
                model.capturedItem = nil
                model.capturedThumbFrame = nil
            }
        }
    }

    /// The ghost: the captured thumbnail's picture, once it is read (a
    /// card's grey until then), its corners a thumbnail's.
    private var captureGhostView: some View {
        let thumb = model.capturedItem.flatMap { model.referenceThumbs[$0] }
        return RoundedRectangle(cornerRadius: 8, style: .continuous)
            .fill(Color.primary.opacity(0.08))
            .overlay {
                if let thumb {
                    Image(decorative: thumb, scale: 1)
                        .resizable()
                        .aspectRatio(contentMode: .fill)
                }
            }
            .clipShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
    }

    /// The staged media's row and its hairline, while there are any.
    private var rowHeight: CGFloat {
        model.promptRowEmpty && !planPreview ? 0 : ReferenceRow.height + 0.5
    }

    /// The shrunk box on the Multi-shot Planner: its row, then the plan's
    /// timeline to look at, where the words are for every other model.
    private var planPreview: Bool { !immersive && model.isPlanner }

    /// The words' height, or the plan's preview's: three of its rows
    /// compact, as the words are three lines.
    private var boxHeight: CGFloat {
        planPreview ? min(planFullHeight, model.promptCompact
                          ? planHeight(rows: 3) : .infinity)
                    : promptHeight
    }

    private var planFullHeight: CGFloat {
        max(planHeight(rows: 3),
            min(model.planner.timelineHeight + 2 * Self.planPad,
                promptCap))
    }

    private func planHeight(rows: CGFloat) -> CGFloat {
        PlannerTimelineView.rulerHeight
            + rows * PlannerTimelineView.rowHeight + 2 * Self.planPad
    }

    private static let planPad: CGFloat = 10

    /// The row of staged media over the text, which stays still while the
    /// text scrolls, and the text -- or, the agent's in the editor, its
    /// chat: the conversation, the status row, the input (AgentChat).
    private var promptCard: some View {
        VStack(spacing: 0) {
            if immersive && model.isPlanner && !agentChat {
                // The Multi-shot Planner's page (DESIGN §4aa).
                PlannerView(model: model)
                    .transition(.opacity)
            } else if agentChat {
                AgentChat(model: model)
                    .transition(.opacity)
                AgentStatusRow(model: model)
                    .padding(.horizontal, 18)
                chatInput
                    .padding(.horizontal, 14)
                    .padding(.top, 4)
                    .padding(.bottom, 14)
            } else {
                promptStack
            }
        }
        .frame(maxHeight: immersive ? .infinity : nil, alignment: .top)
        .coordinateSpace(.named(Self.cardSpace))
        // A capture's card flying into the thumbnail it became.
        .overlay(alignment: .topLeading) {
            if let g = captureGhost {
                captureGhostView
                    .frame(width: g.width, height: g.height)
                    .offset(x: g.minX, y: g.minY)
                    .allowsHitTesting(false)
            }
        }
        .onChange(of: model.capturedItem) { _, item in
            // Captured: the ghost where the card was.
            ghostFlying = false
            if item != nil, model.attachCardFrame.width > 0 {
                captureGhost = model.attachCardFrame
                flyGhost()
            } else if item == nil {
                captureGhost = nil
            }
        }
        .onChange(of: model.capturedThumbFrame) { _, _ in flyGhost() }
        .clipShape(cardShape)
        .background(cardShape
            .fill(Color(nsColor: .textBackgroundColor)))
        .overlay(
            cardShape
                .strokeBorder(dropTargeted && !agentChat
                              ? Color.accentColor
                              : Color.primary.opacity(0.08),
                              lineWidth: dropTargeted && !agentChat
                                  ? 2 : 0.5))
        .shadow(color: .black.opacity(0.13), radius: 18, y: 8)
        // The editor's tabs, behind the card's left edge: a tray stood on
        // its side -- the prompts', or beside the agent's chat its
        // conversations (AgentTabRail).
        .background(alignment: .topLeading) {
            if immersive && !agentChat {
                GeometryReader { g in
                    PromptTabRail(model: model, height: g.size.height)
                        .offset(x: -PromptTabRail.outset)
                }
                .transition(.opacity.combined(with: .offset(x: 30)))
            } else if agentChat {
                GeometryReader { g in
                    AgentTabRail(model: model, height: g.size.height)
                        .offset(x: -PromptTabRail.outset)
                }
                .transition(.opacity.combined(with: .offset(x: 30)))
            }
        }
        .animation(.smooth(duration: 0.2), value: dropTargeted)
    }

    /// The prompt's own card: its row, a capture's card, the text.
    private var promptStack: some View {
        VStack(spacing: 0) {
            if immersive {
                // The full editor's page: References, then Prompt. A text
                // looked at, or code, is its words alone.
                if !model.activeTabWordsAlone {
                    ReferencesSection(model: model, margin: Self.pageMargin)
                    FadingHairline()
                    PromptSectionHeader(model: model,
                                        margin: Self.pageMargin)
                }
            } else if !model.promptRowEmpty {
                ReferenceRow(model: model)
                    // Clear, at the card's top-right corner: the words
                    // and the row. Not in the editor: a new prompt is
                    // its tabs' +, the old one kept.
                    .overlay(alignment: .trailing) {
                        // A capture card has the (x) while it is there.
                        if model.attachCapture == nil {
                            clearButton.padding(.trailing, 12)
                        }
                    }
                    .transition(.opacity.combined(with: .move(edge: .top)))
            } else if planPreview {
                PlanEmptyRow()
                    .onDrop(of: DroppedMedia.dropTypes,
                            delegate: PromptRowDrop(
                                model: model, targeted: $dropTargeted))
            }
            // The attach menu's recorder or camera: a row of its own after
            // the references, which it joins when it has captured.
            if !immersive && model.attachCapture != nil {
                AttachCaptureCard(model: model)
                    .onGeometryChange(for: CGRect.self) {
                        $0.frame(in: .named(Self.cardSpace))
                    } action: { model.attachCardFrame = $0 }
                    .padding(.horizontal, 14)
                    .padding(.top, model.promptRowEmpty ? 14 : 2)
                    .padding(.bottom, 12)
                    // Captured, it goes at once: its ghost flies on.
                    .transition(.asymmetric(
                        insertion: .opacity,
                        removal: model.capturedItem != nil
                            ? .identity : .opacity))
            }
            if !immersive, !model.promptRowEmpty || planPreview
                || model.attachCapture != nil {
                Rectangle()
                    .fill(Color(nsColor: .separatorColor))
                    .frame(height: 0.5)
                    .padding(.horizontal, 14)
            }
            if planPreview {
                planBox
            } else {
                textArea
            }
        }
        .frame(maxHeight: immersive ? .infinity : nil, alignment: .top)
    }

    /// The plan's timeline, and the box's buttons in a column beside it:
    /// its size and the editor at the top, attach at the foot.
    private var planBox: some View {
        HStack(alignment: .top, spacing: 4) {
            PlanTimelinePreview(model: model)
                .clipShape(RoundedRectangle(cornerRadius: 6,
                                            style: .continuous))
            VStack(spacing: 0) {
                editorButton
                if planFullHeight > planHeight(rows: 3) { sizeToggle }
                Spacer(minLength: 0)
                AttachMenu(model: model, size: 26)
                    .frame(width: 26, height: 26)
            }
        }
        .padding(.leading, 14)
        .padding(.trailing, 12)
        .padding(.vertical, Self.planPad)
        .frame(height: boxHeight)
        .onDrop(of: DroppedMedia.dropTypes,
                delegate: PromptRowDrop(model: model,
                                        targeted: $dropTargeted))
    }

    /// In the editor with an enhanced prompt, written or being written:
    /// the original over it, each under its badge (DESIGN §10c).
    private var splitting: Bool {
        immersive && model.showsEnhancedPane && !model.activeTabWordsAlone
    }

    /// Where the page's titles and the prompts' words begin.
    static let pageMargin: CGFloat = PromptEditor.inset.width + 5

    /// The original's share of the page while the enhanced one is under
    /// it: its words' height, under half.
    private var originalHeight: CGFloat {
        let room = max(0, paneRoom - 2 * PromptPaneHeader.height)
        return max(60, min(promptFullHeight, room * 0.45))
    }

    /// In the editor, the Agent tab is a CHAT (AppModel.agentChat): the
    /// conversation takes the card at its own width, the status row and
    /// the input -- a field of its own, the row of what is attached in it
    /// -- at its foot.
    private var agentChat: Bool { immersive && model.agentChat }

    /// The text -- and, in the editor with an enhanced prompt, that one
    /// under it.
    private var textArea: some View {
        VStack(spacing: 0) {
            if splitting {
                PromptPaneHeader(model: model, enhanced: false,
                                 margin: Self.pageMargin)
                    .transition(.opacity)
            }
            promptText
                // Its badge over it: no need of the box's own top margin.
                .padding(.top, splitting ? -12 : 0)
            if splitting {
                FadingHairline()
                PromptPaneHeader(model: model, enhanced: true,
                                 margin: Self.pageMargin)
                SuggestionEditor(model: model)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .transition(.opacity)
                // What the helper read and wrote, how fast (Settings ›
                // Agentic Helper › Show the Helper's Speed).
                if model.agentShowsSpeed, let st = model.enhanced?.stats,
                   !st.isEmpty {
                    AgentSpeedText(stats: st)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.leading, Self.pageMargin)
                        .padding(.trailing, 12)
                        .padding(.vertical, 6)
                }
            }
        }
        .onGeometryChange(for: CGFloat.self) { $0.size.height } action: {
            if immersive { paneRoom = $0 }
        }
    }

    // MARK: The agent's chat input

    /// The chat's input: a field at the card's foot -- what is attached in
    /// a row on top (pasted, dropped, from the paperclip), the words, the
    /// paperclip and Send. Return sends, ⇧Return a new line.
    private var chatInput: some View {
        let shape = RoundedRectangle(cornerRadius: 16, style: .continuous)
        return VStack(spacing: 0) {
            if !model.promptRowEmpty {
                ReferenceRow(model: model)
                    .transition(.opacity.combined(with: .move(edge: .bottom)))
                Rectangle()
                    .fill(Color(nsColor: .separatorColor))
                    .frame(height: 0.5)
                    .padding(.horizontal, 12)
            }
            if model.attachCapture != nil {
                AttachCaptureCard(model: model)
                    .onGeometryChange(for: CGRect.self) {
                        $0.frame(in: .named(Self.cardSpace))
                    } action: { model.attachCardFrame = $0 }
                    .padding(.horizontal, 12)
                    .padding(.vertical, 10)
                    .transition(.opacity)
            }
            HStack(alignment: .bottom, spacing: 2) {
                chatText
                // Side by side in one frame each: a menu sizes itself to
                // its glyph, whatever its label's frame says, and sat
                // lower than Send.
                AttachMenu(model: model, size: 26)
                    .frame(width: 26, height: 26)
                    .padding(.bottom, 7)
                sendButton
                    .frame(width: 26, height: 26)
                    .padding(.trailing, 6)
                    .padding(.bottom, 7)
            }
        }
        .background(shape.fill(Color.primary.opacity(0.035)))
        .clipShape(shape)
        .overlay(shape.strokeBorder(dropTargeted ? Color.accentColor
                                    : Color.primary.opacity(0.13),
                                    lineWidth: dropTargeted ? 2 : 1))
        // Clear, on its top-right corner: the words and what is attached
        // (undone by ⌘Z) -- over the edge, clear of the paperclip and
        // Send under it.
        .overlay(alignment: .topTrailing) {
            if hasPromptContent {
                chatClearButton
                    .offset(x: 7, y: -7)
                    .transition(.opacity)
            }
        }
        // A picture dropped on the field's edges goes in its row too.
        .onDrop(of: DroppedMedia.dropTypes,
                delegate: PromptRowDrop(model: model, targeted: $dropTargeted))
    }

    /// The input's words: as the box takes them, a line or two at first,
    /// growing to a quarter of the card.
    private var chatText: some View {
        PromptEditor(model: model, height: $chatHeight,
                     dropTargeted: $dropTargeted, lines: $chatLines,
                     compact: false,
                     minHeight: PromptEditor.chatMinHeight,
                     maxHeight: max(PromptEditor.chatMinHeight,
                                    maxPromptHeight / 2),
                     fullHeight: $chatFullHeight,
                     highlight: model.searchText,
                     inset: PromptEditor.chatInset, chat: true)
            .frame(height: chatHeight)
            .overlay(alignment: .topLeading) {
                if model.prompt.isEmpty {
                    Text(verbatim: model.promptHint)
                        .font(Font(PromptEditor.font))
                        .foregroundStyle(.tertiary)
                        .lineLimit(1)
                        .padding(.leading, PromptEditor.chatInset.width + 5)
                        .padding(.top, PromptEditor.chatInset.height)
                        .allowsHitTesting(false)
                }
            }
    }

    /// The input's Clear: a badge on its corner, the card's ground
    /// round it so it reads over the edge.
    private var chatClearButton: some View {
        Button {
            withAnimation(AppModel.motion) { model.clearPrompt() }
        } label: {
            Image(systemName: "xmark.circle.fill")
                .font(.system(size: 15))
                .foregroundStyle(.secondary)
                .background(Circle()
                    .fill(Color(nsColor: .textBackgroundColor))
                    .padding(1))
                .frame(width: 18, height: 18)
                .contentShape(Circle())
        }
        .buttonStyle(.plain)
        .help("Clear the message and its pictures")
        .accessibilityLabel(Text("Clear Message"))
    }

    /// Send: the words (and what is attached) to the agent -- a new
    /// conversation, or the one listening or at work (told at its next
    /// turn). ⌘↩ too. Beside the paperclip, as it is: the same glyph's
    /// size in the same frame, lit when there is something to send.
    private var sendButton: some View {
        Button(action: model.startPressed) {
            Image(systemName: "arrow.up.circle")
                .frame(width: 26, height: 26)
                .contentShape(Rectangle())
        }
        .buttonStyle(.borderless)
        .foregroundStyle(model.canStart ? Color.accentColor
                         : Color.secondary.opacity(0.5))
        .disabled(!model.canStart)
        .keyboardShortcut(.return, modifiers: .command)
        .startFlash(model.startFlash)
        .help(model.agent.map { !$0.ended && !$0.listening } == true
              ? "Send: it reads your words at its next turn (Return)"
              : "Send (Return; ⇧Return for a new line)")
        .accessibilityLabel(Text("Send"))
        .shortcutHint("↩")
    }

    /// The words' cap: half the window, and -- the window short -- what
    /// the composer's bound leaves beside the rest of it, three rows at
    /// least.
    private var promptCap: CGFloat {
        guard !immersive, maxComposerHeight.isFinite, chromeHeight > 0
        else { return maxPromptHeight }
        return min(maxPromptHeight,
                   max(0, maxComposerHeight
                           - chromeHeight))
    }

    private var promptText: some View {
        PromptEditor(model: model, height: $promptHeight,
                     dropTargeted: $dropTargeted, lines: $promptLines,
                     compact: model.promptCompact,
                     maxHeight: promptCap,
                     fullHeight: $promptFullHeight,
                     highlight: model.searchText)
            // A voice-over takes no prompt: its words greyed, not typed
            // into or dropped on.
            .opacity(model.inVoiceOver ? 0.35 : 1)
            .allowsHitTesting(!model.inVoiceOver)
            .frame(height: !immersive ? promptHeight
                   : splitting ? originalHeight : nil)
            .frame(maxHeight: immersive && !splitting ? .infinity : nil)
            // Text scrolled into the padding fades out at the card's edge.
            .mask(scrollFade)
            // The text wraps before the corner buttons: the editor's,
            // attach and the assistant on one row while the box is short
            // -- four with Clear. (Fixed while it is, so a wrap that moves
            // a button up or down cannot change the wrap again.) In the
            // editor, the editor's alone in the top corner.
            .padding(.trailing, immersive ? 44 : clearInText ? 130 : 100)
            // Beside the words, under the buttons: the text's too -- a
            // click, a drop.
            .background { PromptMargin(model: model) }
            .overlay(alignment: .topLeading) {
                if model.prompt.isEmpty && model.promptRowEmpty {
                    // How the model Start runs reads a prompt.
                    // Clear of the corner buttons, as the text is.
                    Text(verbatim: model.promptHint)
                        .font(Font(PromptEditor.font))
                        .foregroundStyle(.tertiary)
                        .lineLimit(2)
                        .padding(.leading, PromptEditor.inset.width + 5)
                        .padding(.trailing, (immersive ? 44
                                             : clearInText ? 130 : 100)
                                 + PromptEditor.inset.width)
                        .padding(.top, PromptEditor.inset.height)
                        .allowsHitTesting(false)
                }
            }
            .overlay(alignment: .bottomTrailing) {
                if !immersive {
                    cornerButtons
                        .padding(.trailing, 12)
                        .padding(.bottom, 13)
                        .transition(.opacity)
                }
            }
            // Past two lines, its size and the editor's -- and, with no
            // row of media above, Clear beside them: the top-right corner.
            // In the editor, a locked prompt's Duplicate and Edit: its way
            // back is the toolbar's Shrink Editor.
            .overlay(alignment: .topTrailing) {
                if immersive || promptLines > 2 {
                    HStack(spacing: 2) {
                        if !immersive { sizeToggle }
                        // A locked prompt: a copy of it to change.
                        if immersive && model.activeTabReadOnly {
                            duplicateButton
                        }
                        if !immersive { editorButton }
                        if clearInText { clearButton }
                    }
                    .padding(.trailing, 12)
                    .padding(.top, 13)
                    .transition(.opacity)
                }
            }
    }

    /// Something to clear: words, or media in the row.
    private var hasPromptContent: Bool {
        !model.prompt.isEmpty || !model.promptRowEmpty
    }

    /// Clear is in the text's corner (no row of media to hold it): at the
    /// top beside the size button past two lines; at the end of the
    /// corner buttons before -- a box that short has one right-hand row.
    /// Never in the Prompt Editor: there a new prompt is a new tab (its
    /// +), and the one written stays in its own.
    private var clearInText: Bool {
        !immersive && hasPromptContent && model.promptRowEmpty
            && model.attachCapture == nil
    }

    private var clearButton: some View {
        Button {
            withAnimation(AppModel.motion) { model.clearPrompt() }
        } label: {
            Image(systemName: "xmark.circle.fill")
                .font(.system(size: 14))
                .frame(width: 26, height: 26)
                .contentShape(Rectangle())
        }
        .buttonStyle(.borderless)
        .foregroundStyle(.tertiary)
        .help("Clear the prompt and its pictures")
        .accessibilityLabel(Text("Clear Prompt"))
        .transition(.opacity)
    }

    /// The card: its top-left corner square, where the modality tab
    /// stands on it and its left side runs on into the tab's. In the
    /// editor both top corners are square, against the prompt toolbar.
    private var cardShape: UnevenRoundedRectangle {
        UnevenRoundedRectangle(topLeadingRadius: 0,
                               bottomLeadingRadius: radius,
                               bottomTrailingRadius: radius,
                               topTrailingRadius: immersive ? 0 : radius,
                               style: .continuous)
    }

    /// A locked prompt -- something was made from it -- copied into a new
    /// tab, to edit.
    private var duplicateButton: some View {
        Button {
            withAnimation(AppModel.motion) {
                model.duplicatePromptTab(model.activePromptTab)
            }
        } label: {
            Image(systemName: "plus.square.on.square")
                .frame(width: 26, height: 26)
                .contentShape(Rectangle())
        }
        .buttonStyle(.borderless)
        .foregroundStyle(.secondary)
        .help("Duplicate and Edit: something was made from this prompt, so it stays as it is -- its words in a new tab, to change")
        .accessibilityLabel(Text("Duplicate and Edit"))
    }

    /// Into the Prompt Editor -- the card grown to the window's height
    /// (⇧⌘E); in it, the toolbar's Shrink Editor is the way back.
    private var editorButton: some View {
        Button {
            withAnimation(AppModel.motion) { model.enterImmersivePrompt() }
        } label: {
            Image(systemName: "rectangle.expand.vertical")
                .frame(width: 26, height: 26)
                .contentShape(Rectangle())
        }
        .buttonStyle(.borderless)
        // Black (white in the dark), as Attach: always there -- grey
        // reads as not available.
        .foregroundStyle(.primary)
        .help("Edit the prompt the window's height, several at once (⇧⌘E)")
        .accessibilityLabel(Text("Prompt Editor"))
        .shortcutHint("⇧⌘E")
        .tourTarget("prompt.editor")
    }

    private var scrollFade: some View {
        let f: CGFloat = 6
        return VStack(spacing: 0) {
            LinearGradient(colors: [.clear, .black], startPoint: .top,
                           endPoint: .bottom)
                .frame(height: f)
            Rectangle()
            LinearGradient(colors: [.black, .clear], startPoint: .top,
                           endPoint: .bottom)
                .frame(height: f)
        }
        .padding(.vertical, PromptEditor.inset.height - f)
    }

    /// Past two lines: the whole prompt (the box grows with it, to half
    /// the window), or three rows with a scroll bar.
    private var sizeToggle: some View {
        Button {
            model.togglePromptCompact()
        } label: {
            Image(systemName: model.promptCompact
                  ? "arrow.up.left.and.arrow.down.right"
                  : "arrow.down.right.and.arrow.up.left")
                .frame(width: 26, height: 26)
                .contentShape(Rectangle())
                .contentTransition(.symbolEffect(.replace))
        }
        .buttonStyle(.borderless)
        .foregroundStyle(.secondary)
        .help(model.promptCompact ? "Show the whole prompt"
                                  : "Show three lines, with a scroll bar")
    }

    /// Attach and the assistant, in the card's bottom-right corner -- the
    /// editor's ahead of them, and Clear after, while the box is short
    /// (one right-hand row).
    private var cornerButtons: some View {
        HStack(spacing: 4) {
            if promptLines <= 2 { editorButton }
            AttachMenu(model: model, size: 26)

            Button(action: model.assistantPressed) {
                Group {
                    if model.enhanceJob != nil {
                        ProgressView().controlSize(.small)
                    } else {
                        Image(systemName: "sparkles")
                    }
                }
                .frame(width: 26, height: 26)
                .contentShape(Rectangle())
            }
            .buttonStyle(.borderless)
            // Black (white in the dark), as Attach: grey reads as not
            // available -- which only `disabled` says, dimming it.
            .foregroundStyle(.primary)
            .disabled(!model.assistantEnabled)
            .help(model.assistantHelp)
            .tourTarget("prompt.enhance")
            if clearInText && promptLines <= 2 { clearButton }
        }
        .foregroundStyle(.secondary)
    }

    // MARK: Tray: two cards, headers at the bottom

    /// The content only -- the open card's body, then the header row;
    /// the cards themselves are drawn behind it (`cards`).
    private var tray: some View {
        let panels = headerPanels
        return VStack(spacing: 0) {
            drawer
            // The row keeps room on its left; short of room the brief
            // gives way first, then the cards' headers scroll.
            TrayHeaderRow(room: 72, gap: tabGap, header: headerWidth,
                          count: panels.count, brief: 120) {
                headerScrollControl
                headerStrip(panels)
                if !timeline {
                    generateTab
                        .transition(.opacity)
                }
            }
        }
        // Added to the headers' anchors, not in place of them.
        .transformAnchorPreference(key: TabFrameKey.self,
                                   value: .bounds) { $0[.tray] = $1 }
        .backgroundPreferenceValue(TabFrameKey.self) { frames in
            GeometryReader { proxy in cards(frames, proxy) }
        }
    }

    /// The cards whose headers share the row with the generation card's,
    /// in order: Adjust only once the stage has a picture of its own to
    /// adjust, and none while an agent at work holds the project.
    private var headerPanels: [ComposerPanel] {
        guard !model.agentHolds else { return [] }
        var panels: [ComposerPanel] = []
        if model.showsAdjust {
            panels.append(.adjust)
            // The color mixer and grade: a picture's or a clip's, as
            // Adjust is.
            if !model.stageIsAudio { panels += [.color, .grade] }
        }
        if model.showsCrop { panels.append(.crop) }
        if model.showsTrim { panels.append(.trim) }
        // The sound of the selected layer, when it has one.
        if model.showsAudio { panels.append(.audio) }
        return panels
    }

    @ViewBuilder
    private func header(_ p: ComposerPanel) -> some View {
        switch p {
        case .adjust: adjustTab
        case .color: colorTab
        case .grade: gradeTab
        case .crop: cropTab
        case .trim: trimTab
        case .audio: audioTab
        case .generate: EmptyView()
        }
    }

    /// The cards' headers in a scroll view, as wide as the row leaves
    /// them (TrayHeaderRow): whole headers, each as wide as the others, so
    /// a scroll that comes to rest on a header's edge shows whole ones
    /// alone. Their silhouettes are cut where the scroll view ends
    /// (`cards`).
    private func headerStrip(_ panels: [ComposerPanel]) -> some View {
        ScrollView(.horizontal) {
            HStack(spacing: tabGap) {
                ForEach(panels, id: \.self) { p in
                    header(p)
                        .fixedSize()
                        .transition(.opacity)
                }
            }
            .scrollTargetLayout()
        }
        .scrollIndicators(.never)
        .scrollTargetBehavior(.viewAligned)
        .scrollBounceBehavior(.basedOnSize, axes: .horizontal)
        .scrollPosition($headerScroll)
        .onScrollGeometryChange(for: HeaderScroll.self) {
            HeaderScroll(offset: $0.contentOffset.x,
                         content: $0.contentSize.width,
                         shown: $0.containerSize.width)
        } action: { was, s in
            headerScrolled = s
            model.trayHeaders = s.summary(header: headerWidth, gap: tabGap,
                                          count: panels.count)
            // The row narrowed (a window, the inspector, a header come):
            // the open card's header kept in it.
            if abs(was.shown - s.shown) > 0.5, let p = model.openPanel,
               p != .generate {
                revealHeader(p)
            }
        }
        .frame(height: tabHeight)
        .transformAnchorPreference(key: TabFrameKey.self,
                                   value: .bounds) { $0[.strip] = $1 }
    }

    /// ‹ › at the headers' left while some are scrolled out of the row:
    /// it says that they scroll -- outside every header, on the window's
    /// ground -- and steps them a header at a time (a trackpad scrolls
    /// them too).
    private var headerScrollControl: some View {
        let s = headerScrolled
        return HStack(spacing: 1) {
            headerStep(-1, on: s.before, symbol: "chevron.left",
                       help: "Show the cards before")
            headerStep(1, on: s.after, symbol: "chevron.right",
                       help: "Show the cards after")
        }
        .font(.caption.weight(.semibold))
        .opacity(s.scrolls ? 1 : 0)
        .allowsHitTesting(s.scrolls)
        .accessibilityHidden(!s.scrolls)
        .onGeometryChange(for: CGRect.self) {
            $0.frame(in: .global)
        } action: {
            model.trayScrollFrame = $0
        }
    }

    private func headerStep(_ by: Int, on: Bool, symbol: String,
                            help: LocalizedStringKey) -> some View {
        Button {
            stepHeaders(by)
        } label: {
            Image(systemName: symbol)
                .foregroundStyle(on ? .secondary : .quaternary)
                .frame(width: 15, height: tabHeight)
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .disabled(!on)
        .help(help)
    }

    /// The headers scrolled by `by` headers, gliding: a frame at a time,
    /// as `AppModel.atlasGlide` does -- set inside an animation a scroll
    /// position does not move SwiftUI's scroll view (macOS 27).
    private func stepHeaders(_ by: Int) {
        let stride = headerWidth + tabGap
        guard stride > tabGap else { return }
        let s = headerScrolled
        let first = (s.offset / stride).rounded()
        glideHeaders(to: (first + CGFloat(by)) * stride)
    }

    /// The open card's header brought into the row where it is scrolled
    /// out: a card opened by other means than its header (a hook, a
    /// key, the model).
    private func revealHeader(_ p: ComposerPanel) {
        let stride = headerWidth + tabGap
        guard stride > tabGap, let i = headerPanels.firstIndex(of: p)
        else { return }
        let s = headerScrolled
        let x = CGFloat(i) * stride
        if x < s.offset - 0.5 {
            glideHeaders(to: x)
        } else if x + headerWidth > s.offset + s.shown + 0.5 {
            // Its right edge at the row's: the header before the first
            // shown whole, at a header's edge.
            let shown = ((s.shown + tabGap) / stride).rounded(.down)
            glideHeaders(to: (CGFloat(i) - max(0, shown - 1)) * stride)
        }
    }

    private func glideHeaders(to x: CGFloat) {
        headerGlide?.cancel()
        let s = headerScrolled
        let to = min(max(0, x), max(0, s.content - s.shown))
        let from = s.offset
        guard abs(to - from) > 0.5 else { return }
        let span = 0.3 * AppModel.animationScale
        let start = Date()
        headerGlide = Task { @MainActor in
            while !Task.isCancelled {
                let u = min(1, Date().timeIntervalSince(start) / span)
                let e = u * u * (3 - 2 * u)
                headerScroll.scrollTo(x: from + (to - from) * e)
                if u >= 1 { return }
                try? await Task.sleep(for: .milliseconds(16))
            }
        }
    }

    /// The open card's body, its top behind the prompt card. Each panel
    /// sits at the bottom of its own box, clipped; opening one grows its
    /// box from nothing, so the panel rides down on the header row from
    /// under the prompt card (and back up as it closes) -- one layout
    /// animation, nothing to keep in step. Switching cards shrinks one
    /// box as the other grows.
    private var drawer: some View {
        VStack(spacing: 0) {
            drawerPanel(.adjust)
            drawerPanel(.color)
            drawerPanel(.grade)
            drawerPanel(.crop)
            drawerPanel(.trim)
            drawerPanel(.audio)
            drawerPanel(.generate)
        }
        .padding(.top, tuck)
    }

    private func drawerPanel(_ p: ComposerPanel) -> some View {
        let open = model.openPanel == p
        // Built while it shows or closes -- and the generation card, whose
        // height decides how the prompt makes room for it: a shut card was
        // evaluated and laid out (at no height) at every step of a drag on
        // another, its values reading the same look.
        let built = open || p == closingPanel || p == .generate
        return Group {
            if built {
                panel(p)
                    .onGeometryChange(for: CGFloat.self) {
                        $0.size.width
                    } action: {
                        model.drawerWidths["\(p)"] = $0
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 20)
                    .padding(.vertical, 18)
                    .fixedSize(horizontal: false, vertical: true)
                    .onGeometryChange(for: CGFloat.self) {
                        $0.size.height
                    } action: {
                        panelHeights[p] = $0
                    }
            }
        }
            .frame(height: open ? nil : 0, alignment: .bottom)
            .clipped()
            .allowsHitTesting(open)
            .accessibilityHidden(!open)
            // Shut, its buttons' keys are not shown (⌘? held).
            .environment(\.shortcutHintsHidden, !open)
            // Out of the Tab order too: a shut drawer's fields are still
            // laid out (at no height), and Tab would visit them unseen.
            .disabled(!open)
    }

    /// The cards: the open (or last opened) one in front of the others,
    /// each with its own shadow -- so the open card shades the headers
    /// behind it, and reads as pulled out in front of them. Each card
    /// keeps one identity and is raised, not moved to another list: a
    /// card re-inserted as it went behind faded in from the layer's final
    /// place -- a slab over the picture while a drawer opened.
    @ViewBuilder
    private func cards(_ frames: [TrayPart: Anchor<CGRect>],
                       _ proxy: GeometryProxy) -> some View {
        let front = model.openPanel ?? lastPanel
        // A header where it shows on the tray: against the tray's anchor,
        // not the layer's origin (see the type's comment).
        let origin = frames[.tray].map { proxy[$0].origin } ?? .zero
        let place = { (part: TrayPart) -> CGRect? in
            frames[part].map {
                proxy[$0].offsetBy(dx: -origin.x, dy: -origin.y)
            }
        }
        let strip = place(.strip)
        // A header in the scroll view shows within it alone: its card is
        // cut where the scroll view ends -- none where it is scrolled out
        // but an open card's body.
        let tab = { (p: ComposerPanel) -> CGRect? in
            guard let r = place(.tab(p)) else { return nil }
            guard p != .generate, let s = strip else { return r }
            let x0 = min(max(r.minX, s.minX), s.maxX)
            let x1 = max(min(r.maxX, s.maxX), x0)
            return CGRect(x: x0, y: r.minY, width: x1 - x0,
                          height: r.height)
        }
        ZStack(alignment: .topLeading) {
            ForEach(ComposerPanel.allCases, id: \.self) { p in
                if let r = tab(p) {
                    card(r, drawer: p == front)
                        .zIndex(p == front ? 1 : 0)
                }
            }
        }
    }

    private func card(_ tab: CGRect, drawer: Bool) -> some View {
        TrayCard(rowTop: tab.minY, tabMinX: tab.minX, tabMaxX: tab.maxX,
                 tabHeight: tab.height, shutRowTop: tuck, drawer: drawer,
                 radius: tabRadius, fillet: fillet)
            .fill(Self.trayFill)
            .shadow(color: .black.opacity(0.09), radius: 7, y: 3)
    }

    private func chevron(open: Bool) -> some View {
        Image(systemName: "chevron.down")
            .font(.caption.weight(.semibold))
            .rotationEffect(.degrees(open ? 180 : 0))
            .foregroundStyle(.tertiary)
    }

    /// The Adjust panel's own sliders change something.
    private static func adjustChanged(_ m: AppModel) -> Bool {
        m.keyedStage
            ? m.clipAdjustKeys.keys.contains { !$0.value.toneIsIdentity }
            : !m.adjustments.toneIsIdentity
    }

    private var adjustTab: some View {
        // Its dot its own sliders' (the mixer and the grade have tabs of
        // their own).
        iconTab(.adjust, symbol: "slider.horizontal.3", name: "Adjust",
                changed: Self.adjustChanged,
                dot: "Adjustments are applied",
                show: model.adjustsBase ? "Adjust the picture to edit"
                    : model.clipOnStage ? "Adjust the clip"
                    : "Adjust the result",
                hide: "Hide adjustments")
    }

    /// Crop and rotate (a picture, or a clip -- keyed). A dot while it
    /// changes what the picture or clip gives.
    /// The color mixer's: its curves of hue, saturation, luminance.
    private var colorTab: some View {
        iconTab(.color, symbol: "paintpalette", name: "Color",
                       changed: { m in
                           m.keyedStage
                               ? m.clipAdjustKeys.keys.contains {
                                   !$0.value.mix.isIdentity }
                               : !m.adjustments.mix.isIdentity
                       },
                       dot: "The colour mixer changes colours",
                       show: model.clipOnStage ? "Mix the clip's colours"
                                               : "Mix the picture's colours",
                       hide: "Hide the colour mixer")
    }

    /// The color grade's: its tints of the shadows, midtones, highlights.
    private var gradeTab: some View {
        iconTab(.grade, symbol: "camera.filters", name: "Grade",
                       changed: { m in
                           m.keyedStage
                               ? m.clipAdjustKeys.keys.contains {
                                   !$0.value.grade.isIdentity }
                               : !m.adjustments.grade.isIdentity
                       },
                       dot: "The colour grade tints the tones",
                       show: model.clipOnStage ? "Grade the clip's tones"
                                               : "Grade the picture's tones",
                       hide: "Hide the colour grade")
    }

    private var cropTab: some View {
        iconTab(.crop, symbol: "crop", name: "Crop",
                       changed: { m in
                           m.keyedStage ? !m.clipCropKeys.isIdentity
                                        : !m.crop.isIdentity
                       },
                       dot: "The picture is cropped or turned",
                       show: model.clipOnStage ? "Crop and rotate the clip"
                                               : "Crop and rotate the picture",
                       hide: "Hide the crop")
    }

    /// A clip's (or a sound's) mark-in and mark-out.
    private var trimTab: some View {
        let sound = model.stageIsAudio
        return iconTab(.trim, symbol: "timeline.selection", name: "Trim",
                       changed: { !$0.trim.isIdentity },
                       dot: sound ? "The sound is trimmed"
                                  : "The clip is trimmed",
                       show: sound ? "Trim the sound" : "Trim the clip",
                       hide: "Hide the trim")
    }

    /// The selected layer's sound: its gain, pitch and equalizer.
    private var audioTab: some View {
        iconTab(.audio, symbol: "speaker.wave.2", name: "Audio",
                changed: { !$0.layerSound.isIdentity },
                dot: "The sound is changed",
                show: "Shape the sound: gain, pitch, equalizer",
                hide: "Hide the audio panel")
    }

    /// A header's dot, a view of its own: what it reads -- a look's keys,
    /// a sound's -- changes with every step of a drag, and read in the
    /// composer's body it evaluated and laid out the whole prompt card and
    /// tray again at each (the prompt's model resolved each time).
    private struct TabDot: View {
        let model: AppModel
        let changed: (AppModel) -> Bool
        let help: LocalizedStringKey

        var body: some View {
            if changed(model) { ComposerStack.changedDot.help(help) }
        }
    }

    /// A header's dot while its card changes something: under its icon,
    /// at the header's foot -- out of its row, so a card does not widen
    /// as one comes or goes.
    static var changedDot: some View {
        Circle().fill(Color.accentColor)
            .frame(width: 5, height: 5)
            .offset(y: 10)
    }

    /// A card's header that is its icon alone (its name is its help and
    /// what VoiceOver says), and a dot while it changes something.
    private func iconTab(_ p: ComposerPanel, symbol: String,
                         name: LocalizedStringKey,
                         changed: @escaping (AppModel) -> Bool,
                         dot: LocalizedStringKey, show: LocalizedStringKey,
                         hide: LocalizedStringKey) -> some View {
        let open = model.openPanel == p
        return Button {
            toggle(p)
        } label: {
            // No wedge: the generation card's alone says open or shut --
            // these are told by their card standing open; the room goes
            // to more of them.
            HStack(spacing: 8) {
                Image(systemName: symbol)
                    .accessibilityLabel(Text(name))
                    .overlay(alignment: .bottom) {
                        TabDot(model: model, changed: changed, help: dot)
                    }
                    // One width for every icon, so every header is as
                    // wide as the others: the row scrolls by whole ones.
                    // (Trim's, 24 points, overhangs by two each side.)
                    .frame(width: Self.iconSlot)
            }
            .font(.callout)
            .foregroundStyle(.secondary)
            .padding(.horizontal, 15)
            .frame(height: tabHeight)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .help(open ? hide : show)
        .onGeometryChange(for: CGFloat.self) { $0.size.width } action: {
            headerWidth = $0
        }
        .anchorPreference(key: TabFrameKey.self, value: .bounds) {
            [.tab(p): $0]
        }
    }

    /// A header's icon's width: the symbols' at the callout size are 15
    /// to 18 points, Trim's 24.
    private static let iconSlot: CGFloat = 20

    private var generateTab: some View {
        let open = model.openPanel == .generate
        return HStack(spacing: 12) {
            Button {
                toggle(.generate)
            } label: {
                HStack(spacing: 10) {
                    chevron(open: open)
                    // Short of room, the model's name gives way; the size
                    // and the preference stay whole.
                    HStack(spacing: 0) {
                        Text(Self.summaryLead(model))
                            .lineLimit(1)
                            .truncationMode(.tail)
                        Text(verbatim: summaryTail)
                            .lineLimit(1)
                            .fixedSize()
                    }
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .contentTransition(.opacity)
                }
                .frame(height: tabHeight)
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .help(open ? "Hide options" : "Show options")
            .tourTarget("gen.header")

            StartButton(model: model)
        }
        .padding(.leading, 16)
        .padding(.trailing, 12)
        .frame(height: tabHeight)
        .anchorPreference(key: TabFrameKey.self, value: .bounds) {
            [.tab(.generate): $0]
        }
    }

    @ViewBuilder
    private func panel(_ p: ComposerPanel) -> some View {
        switch p {
        case .generate: DrawerSettings(model: model)
        case .adjust: AdjustPanel(model: model)
        case .color: ColorPanel(model: model)
        case .grade: GradePanel(model: model)
        case .crop: CropPanel(model: model)
        case .trim: TrimPanel(model: model)
        case .audio: AudioPanel(model: model)
        }
    }

    private func toggle(_ p: ComposerPanel) {
        // An agent at work: its own settings only.
        if p != .generate && model.agentHolds { return }
        withAnimation(AppModel.motion) {
            model.openPanel = model.openPanel == p ? nil : p
        }
    }

    /// The tray's fill: opaque, so a card hides what is behind it; a
    /// shade off the window in either appearance.
    static let trayFill = Color.valtzPanel

    /// What runs: "Edit · Qwen-Image 2.1", "Compose · …", "From picture ·
    /// MiniMax H3 FL2VA", "First and last frames · …" or the model.
    static func summaryLead(_ model: AppModel) -> String {
        if model.activeModality == .agent {
            return String(localized: "Agent · \(model.agentBackendLabel)")
        }
        if model.activeModality == .procedural {
            return String(localized: "Procedural · \(model.agentBackendLabel)")
        }
        // The Multi-shot Planner (DESIGN §4aa): its segments' models are
        // their own.
        if model.isPlanner {
            return String(localized: "Multi-shot Planner")
        }
        guard model.modalityRuns else {
            return model.activeModality == .audio
                ? String(localized: "Audio · not available yet")
                : String(localized: "Video · not available yet")
        }
        // A RefMod made of the row (DESIGN §4s), not a clip.
        if model.makesRefMod {
            return String(localized: "Make a RefMod · \(model.modelName(model.modelChoice))")
        }
        // Vidu S3 (DESIGN §4y): a picture made to speak, or a clip
        // edited -- the row read as the model reads it.
        if model.activeModality == .video,
           let task = model.runningModelInfo?.viduTask {
            let name = model.modelName(model.modelChoice)
            return task == "avatar"
                ? String(localized: "Talking picture · \(name)")
                : String(localized: "Edit a clip · \(name)")
        }
        // A clip from references (Ref2VA): continuing one, or drawing on
        // pictures, clips and sounds.
        if model.usesReferences {
            let name = model.modelName(model.videoReferenceModel)
            let cont = model.promptAttachments.first(where: \.continues)
            return cont?.through == true
                ? String(localized: "Continue through its end · \(name)")
                : cont?.fromLatents == true
                ? String(localized: "Continue from its latents · \(name)")
                : cont != nil
                ? String(localized: "Continue · \(name)")
                : String(localized: "References · \(name)")
        }
        // A clip continued through its tail (FL2VA's guide).
        if let g = model.guidedContinuation {
            return g.cleaned
                ? String(localized: "Continue through its end, cleaned · \(model.imageModelName)")
                : String(localized: "Continue through its end · \(model.imageModelName)")
        }
        // Sound: a song, or speech -- in the row's voice.
        if model.activeModality == .audio {
            let name = model.modelName(model.audioModel)
            return model.speaks && model.speechVoice != nil
                ? String(localized: "Voice · \(name)") : name
        }
        // A clip opening on a picture -- and ending on another (FL2VA),
        // or ending on one alone (L2VA).
        if let k = model.keyframes {
            return k.first == nil
                ? String(localized: "To last frame · \(model.imageModelName)")
                : k.last != nil
                ? String(localized: "First and last frames · \(model.imageModelName)")
                : String(localized: "From picture · \(model.imageModelName)")
        }
        guard model.willEdit else { return model.imageModelName }
        // The base fills the size set here (its own, unless changed);
        // pictures without one are composed into a picture of it.
        return model.baseAttachment != nil
            ? String(localized: "Edit · \(model.editModelName)")
            : String(localized: "Compose · \(model.editModelName)")
    }

    /// " · 1.95 mp · Balanced": the size as megapixels, to keep the tab
    /// short (the card shows it whole). Decimal megapixels (1e6, as camera
    /// makers count), two places, written as text: no digit grouping or
    /// locale separator gets into it. "mp" is a unit symbol, the same in
    /// every language, so it is not in the String Catalog.
    private var summaryTail: String {
        // A plan: its segments, its length.
        if model.isPlanner {
            guard let d = model.planner.doc else { return "" }
            return " · " + String(localized: "\(d.segments.count) segments")
                + " · " + model.planner.timecode(d.length)
        }
        // A RefMod: how many sources it is made of, as Favor makes it.
        if model.makesRefMod {
            let n = model.promptAttachments.filter {
                ["image", "video", "audio"].contains($0.kind)
            }.count
            return " · " + String(localized: "\(n) sources") + " · "
                + model.preference.label
        }
        // The agent: whether it asks first.
        if model.activeModality == .procedural {
            return model.proceduralSummary
        }
        if model.activeModality == .agent {
            return " · " + ((model.agentSettings?.review ?? true)
                ? String(localized: "Ask First")
                : String(localized: "Run on Their Own"))
        }
        // Speech: " · about 10 s · Med"; a script of voices (Drama 3),
        // " · 2 voices".
        if model.speaks {
            if model.speechSpeakers > 1 {
                return " · " + model.speechVoicesSummary
            }
            return " · " + model.speechLengthText + " · "
                + model.preference.label
        }
        // A song has no size: " · up to 2:00 · Med".
        if model.activeModality == .audio {
            return " · " + model.songLengthText + " · "
                + model.preference.label
        }
        let d = model.dimensions
        let mp = String(format: "%.2f", Double(d.width) * Double(d.height) / 1e6)
        // A clip's length too: " · 0.40 mp · 5.2 s · Balanced".
        let length = model.activeModality == .video
            ? " · " + model.clipDurationText : ""
        return " · \(mp) mp" + length + " · " + model.preference.label
    }

    /// Attach: media into the row -- or, for a song, lyrics from a text
    /// file. The prompt card's paperclip, and immersive editing's.
    /// `media`: files for the row whatever the target (an audio prompt's
    /// Browse… beside its Add Lyrics…).
    static func attach(_ model: AppModel, media: Bool = false) {
        let panel = NSOpenPanel()
        panel.directoryURL = model.panelFolder(.attach)
        // A song's: lyrics, a text file a song (vpipe's songs-from-lyrics),
        // into the prompt after its words.
        if model.activeModality == .audio && !media {
            panel.allowedContentTypes = [.plainText, .text]
            panel.message = String(localized: "Choose a lyrics file")
            if panel.runModal() == .OK, let url = panel.url {
                model.rememberPanel(.attach, chose: url)
                withAnimation(AppModel.motion) { model.addLyrics(from: url) }
            }
            return
        }
        panel.allowsMultipleSelection = true
        // A clip draws on sounds too (Ref2VA: a voice, a song).
        panel.allowedContentTypes = model.activeModality == .video
            ? [.image, .movie, .audio]
            : model.activeModality == .audio ? [.audio, .movie]
            : [.image, .movie]
        if panel.runModal() == .OK {
            model.rememberPanel(.attach, chose: panel.urls.first)
            model.addReferences(panel.urls)
        }
    }
}

/// The paperclip: a menu -- a file browsed for (a song's lyrics in the
/// Audio tab), or a sound recorded from the microphone or the system's
/// audio, or a still or a clip from the camera (AttachCapture), each
/// into the prompt's row. The prompt card's, and the Prompt Editor's.
struct AttachMenu: View {
    @Bindable var model: AppModel
    var size: CGFloat = 22

    var body: some View {
        Menu {
            Button(model.activeModality == .audio ? "Add Lyrics…"
                                                  : "Browse…") {
                ComposerStack.attach(model)
            }
            Divider()
            CaptureMenuItems(model: model)
        } label: {
            Image(systemName: "paperclip")
                .frame(width: size, height: size)
                .contentShape(Rectangle())
        }
        .menuStyle(.borderlessButton)
        .menuIndicator(.hidden)
        .fixedSize()
        // File › Attach Media…: its Browse….
        .shortcutHint("⇧⌘I")
        .tourTarget("prompt.attach")
        // An agent at work: its box's attachments still go in (an import
        // adds: the hold lets it through; while held the box is the
        // agent's).
        .disabled(model.attachCapture != nil
                  || (model.agentHolds && !model.activeModality.isAgentic))
        .help("Attach: a file, a sound recorded, a photo or a video from the camera")
    }
}

extension View {
    /// A composer row's label found by the title bar's search: marked as
    /// Find marks text, without moving the layout.
    /// A setting to change for a refused generation to fit (the memory
    /// card's suggestion): ringed in orange while it is as it failed.
    func suggestMark(_ on: Bool) -> some View {
        self
            .background {
                if on {
                    RoundedRectangle(cornerRadius: 4, style: .continuous)
                        .strokeBorder(Color.orange, lineWidth: 1.5)
                        .background(Color.orange.opacity(0.12),
                                    in: RoundedRectangle(cornerRadius: 4,
                                                         style: .continuous))
                        .padding(.horizontal, -4)
                        .padding(.vertical, -1)
                }
            }
            .help(on ? String(localized: "Lower this for the clip to fit in memory") : "")
    }

    func searchMark(_ level: SearchLevel) -> some View {
        self
            .foregroundStyle(level != .none ? AnyShapeStyle(Color.black)
                                            : AnyShapeStyle(.secondary))
            .background {
                if level != .none {
                    // The current match the find colour; the others a
                    // paler one, as a find in a document lights them.
                    RoundedRectangle(cornerRadius: 4, style: .continuous)
                        .fill(Color(nsColor: .findHighlightColor)
                            .opacity(level == .current ? 1 : 0.45))
                        .padding(.horizontal, -4)
                        .padding(.vertical, -1)
                }
            }
    }
}

/// What Start makes, Video, Image or Audio, on a tab above the prompt
/// card's top-left corner -- out of the generation card, so a Start needs no
/// card opened for it. Grey, as the tray's headers, and with no drawer:
/// rounded on top, its left side running straight down into the card's
/// (whose corner there is square), its right side joined to the card's
/// top edge by a concave corner. Its foot reaches a little under the
/// card, so no seam of the window shows between them.
private struct ModalityTab: View {
    @Bindable var model: AppModel
    @Namespace private var pill

    private let radius: CGFloat = 14
    private let fillet: CGFloat = 10
    /// How far it reaches under the card.
    private let tuck: CGFloat = 4

    var body: some View {
        HStack(spacing: 2) {
            ForEach(model.modalities) { segment($0) }
        }
        .padding(4)
        // Found by search: marked as Find marks text, inside the tab.
        .background {
            if model.searchHits.contains(SettingsRow.modality) {
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .fill(Color(nsColor: .findHighlightColor))
            }
        }
        .padding(.horizontal, 2)
        .padding(.top, 2)
        .padding(.bottom, 4)
        .background(alignment: .topLeading) {
            GeometryReader { g in
                ModalityTabShape(tabWidth: g.size.width,
                                 tabHeight: g.size.height,
                                 radius: radius, fillet: fillet)
                    .fill(ComposerStack.trayFill)
                    .frame(width: g.size.width + fillet,
                           height: g.size.height + tuck)
                    .shadow(color: .black.opacity(0.09), radius: 7, y: 3)
            }
        }
        .fixedSize()
        .accessibilityElement(children: .contain)
        .accessibilityLabel(Text("Create"))
    }

    /// One choice: its glyph and name, the chosen one on a white pill
    /// that slides to the other.
    private func segment(_ m: Modality) -> some View {
        let on = model.modality == m
        return Button {
            withAnimation(AppModel.motion) { model.setModality(m) }
        } label: {
            HStack(spacing: 6) {
                Image(systemName: m.symbol)
                Text(verbatim: m.label)
            }
            .font(.callout)
            .foregroundStyle(on ? AnyShapeStyle(.primary)
                                : AnyShapeStyle(.secondary))
            .padding(.horizontal, 12)
            .frame(height: 26)
            .background {
                if on {
                    RoundedRectangle(cornerRadius: 8, style: .continuous)
                        .fill(Color(nsColor: .textBackgroundColor))
                        .shadow(color: .black.opacity(0.1), radius: 1,
                                y: 0.5)
                        .matchedGeometryEffect(id: "pill", in: pill)
                }
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(on ? .isSelected : [])
        .shortcutHint(m.shortcut)
        .tourTarget("tab.\(m.rawValue)")
        .help(help(m))
        // An agent at work holds the project: its box alone, the others'
        // making waits.
        .disabled(model.agentHolds && !m.isAgentic)
    }

    private func help(_ m: Modality) -> LocalizedStringKey {
        switch m {
        case .video: "Create a video (⌘1)"
        case .image: "Create an image (⌘2)"
        case .audio: "Create a song (⌘3)"
        case .procedural: "Write a program that draws a picture or a clip (⌘4)"
        case .agent: "Ask the agent to work on the document (⌘5, ⇧⌘P)"
        }
    }
}

/// The modality tab's silhouette, in a box `fillet` wider than the tab
/// and reaching under the card: the tab (`tabWidth` x `tabHeight`, its
/// top corners rounded), the concave corner on its right where it meets
/// the card's top, and its foot behind the card.
private struct ModalityTabShape: Shape {
    var tabWidth: CGFloat
    var tabHeight: CGFloat
    var radius: CGFloat
    var fillet: CGFloat

    func path(in rect: CGRect) -> Path {
        roundedPolygon([
            (CGPoint(x: rect.maxX, y: rect.maxY), 0),
            (CGPoint(x: 0, y: rect.maxY), 0),
            (CGPoint(x: 0, y: 0), radius),
            (CGPoint(x: tabWidth, y: 0), radius),
            (CGPoint(x: tabWidth, y: tabHeight), fillet),
            (CGPoint(x: rect.maxX, y: tabHeight), 0),
        ])
    }
}

/// What the cards behind the content are drawn from: each header, and
/// the tray they are measured against.
private enum TrayPart: Hashable {
    case tray
    case tab(ComposerPanel)
    /// The headers' scroll view, where they show.
    case strip
}

private struct TabFrameKey: PreferenceKey {
    static var defaultValue: [TrayPart: Anchor<CGRect>] { [:] }
    static func reduce(value: inout [TrayPart: Anchor<CGRect>],
                       nextValue: () -> [TrayPart: Anchor<CGRect>]) {
        value.merge(nextValue()) { $1 }
    }
}

/// The headers' scroll view as it says (`onScrollGeometryChange`).
private struct HeaderScroll: Equatable {
    var offset: CGFloat = 0
    var content: CGFloat = 0
    var shown: CGFloat = 0
    /// Some are scrolled out of the row: the ‹ › shows.
    var scrolls: Bool { content > shown + 0.5 }
    var before: Bool { scrolls && offset > 0.5 }
    var after: Bool { scrolls && offset < content - shown - 0.5 }

    /// The snapshot summary's `headers=`: "<whole ones in sight>/<all>@<the
    /// first in sight, in headers from 0>" -- "2/6@1.00".
    func summary(header: CGFloat, gap: CGFloat, count: Int) -> String {
        guard header > 0, count > 0 else { return "\(count)/\(count)@0" }
        let stride = header + gap
        let whole = scrolls
            ? Int(((shown + gap) / stride + 0.01).rounded(.down)) : count
        return "\(whole)/\(count)@"
            + String(format: "%.2f", max(0, offset) / stride)
            + (scrolls ? "" : ":all")
    }
}

/// The tray's header row: room on its left, then -- docked right -- the
/// cards' headers and the generation card's. Its subviews: the ‹ ›, the
/// headers' scroll view, the generation header (none under the
/// timeline).
///
/// Short of room the brief gives way first, as it did, but keeps `brief`
/// points of its model's name; then the headers SCROLL -- as many whole
/// ones shown as fit, three at least, the ‹ › before them -- and past that
/// the brief gives way to its least. So the row's least width, which is
/// the composer's, holds two headers: it held them all, and beside an
/// open inspector on a small screen the prompt card ran past the window.
private struct TrayHeaderRow: Layout {
    /// The fewest headers shown beside the generation card's, the rest
    /// scrolled.
    static let leastHeaders = 3
    var room: CGFloat
    var gap: CGFloat
    /// One header's width, each the same; 0 until it is measured.
    var header: CGFloat
    var count: Int
    var brief: CGFloat

    /// The widths laid out: the ‹ › (0, not shown), the headers' scroll
    /// view, the generation header; and the row's own.
    private struct Plan {
        var control: CGFloat
        var strip: CGFloat
        var brief: CGFloat
        var width: CGFloat
    }

    private func plan(_ width: CGFloat?, _ subviews: Subviews) -> Plan {
        let control = subviews[0].sizeThatFits(.unspecified).width
        // Every header whole: the scroll view's content.
        let full = count > 0
            ? subviews[1].sizeThatFits(.unspecified).width : 0
        let briefs = subviews.count > 2
        let ideal = briefs ? subviews[2].sizeThatFits(.unspecified).width : 0
        let least = briefs
            ? subviews[2].sizeThatFits(ProposedViewSize(width: 0,
                                                        height: nil)).width
            : 0
        let kept = min(ideal, least + brief)
        let need = { (strip: CGFloat, scrolls: Bool, b: CGFloat) in
            room + (scrolls ? control + gap / 2 : 0) + strip
                + (strip > 0 && briefs ? gap : 0) + b
        }
        let made = { (strip: CGFloat, scrolls: Bool, w: CGFloat) in
            let b = max(least, min(ideal, w - need(strip, scrolls, 0)))
            return Plan(control: scrolls ? control : 0, strip: strip,
                        brief: b, width: max(w, need(strip, scrolls, b)))
        }
        guard let w = width, w.isFinite else {
            return made(full, false, need(full, false, ideal))
        }
        // Every header, the brief whole or giving way as far as `kept`.
        if header <= 0 || count <= Self.leastHeaders
            || need(full, false, kept) <= w {
            return made(full, false, w)
        }
        // As many whole headers as fit beside the kept brief, three at
        // least.
        let whole = { (k: Int) in
            CGFloat(k) * header + CGFloat(k - 1) * gap
        }
        var k = count - 1
        while k > Self.leastHeaders && need(whole(k), true, kept) > w {
            k -= 1
        }
        return made(whole(k), true, w)
    }

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews,
                      cache: inout ()) -> CGSize {
        let height = subviews.map {
            $0.sizeThatFits(.unspecified).height
        }.max() ?? 0
        return CGSize(width: plan(proposal.width, subviews).width,
                      height: height)
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize,
                       subviews: Subviews, cache: inout ()) {
        let p = plan(bounds.width, subviews)
        let h = bounds.height
        var x = bounds.maxX
        if subviews.count > 2 {
            x -= p.brief
            subviews[2].place(at: CGPoint(x: x, y: bounds.minY),
                              proposal: ProposedViewSize(width: p.brief,
                                                         height: h))
            if p.strip > 0 { x -= gap }
        }
        x -= p.strip
        subviews[1].place(at: CGPoint(x: x, y: bounds.minY),
                          proposal: ProposedViewSize(width: p.strip,
                                                     height: h))
        // The ‹ › before them, shown by the scroll view's word: placed
        // either way.
        let c = subviews[0].sizeThatFits(.unspecified)
        subviews[0].place(at: CGPoint(x: x - gap / 2 - c.width,
                                      y: bounds.minY),
                          proposal: ProposedViewSize(c))
    }
}

/// One card of the tray, in the tray's coordinates: a header from the
/// top of the tray down to the bottom of the header row, and -- for the
/// card in front, while its drawer is out -- the body above the row, the
/// tray's full width, joined to the header by concave corners.
///
/// Nothing in it animates: the frames it is given are where the headers
/// show, frame by frame, while the drawer slides or the composer moves
/// (`cards`) -- animating them again would trail the headers. The body's
/// bottom edge and the header stay joined, and switching cards moves the
/// join at once rather than sliding it across.
private struct TrayCard: Shape {
    var rowTop: CGFloat
    var tabMinX: CGFloat
    var tabMaxX: CGFloat
    var tabHeight: CGFloat
    /// `rowTop` with every drawer shut: the body has no height left.
    var shutRowTop: CGFloat
    var drawer: Bool
    var radius: CGFloat
    var fillet: CGFloat

    var animatableData: EmptyAnimatableData {
        get { EmptyAnimatableData() }
        set {}
    }

    func path(in rect: CGRect) -> Path {
        let bottom = rowTop + tabHeight
        let out = drawer ? rowTop - shutRowTop : 0
        // Clockwise from the top-right; the top is hidden behind the
        // prompt card, so its corners stay square.
        var c: [(CGPoint, CGFloat)]
        if tabMaxX - tabMinX < 0.5 {
            // Its header scrolled out of the row: the body alone, if out.
            guard out >= 0.5 else { return Path() }
            c = [(CGPoint(x: rect.maxX, y: 0), 0),
                 (CGPoint(x: rect.maxX, y: rowTop), radius),
                 (CGPoint(x: rect.minX, y: rowTop), radius),
                 (CGPoint(x: rect.minX, y: 0), 0)]
        } else if out < 0.5 {
            c = [(CGPoint(x: tabMaxX, y: 0), 0),
                 (CGPoint(x: tabMaxX, y: bottom), radius),
                 (CGPoint(x: tabMinX, y: bottom), radius),
                 (CGPoint(x: tabMinX, y: 0), 0)]
        } else {
            // The joins grow in with the body, from nothing.
            let f = min(fillet, out)
            c = [(CGPoint(x: rect.maxX, y: 0), 0)]
            // A header flush with the tray's right edge continues it
            // straight down; otherwise the body rounds off first.
            if tabMaxX < rect.maxX - 0.5 {
                c += [(CGPoint(x: rect.maxX, y: rowTop), radius),
                      (CGPoint(x: tabMaxX, y: rowTop), f)]
            }
            c += [(CGPoint(x: tabMaxX, y: bottom), radius),
                  (CGPoint(x: tabMinX, y: bottom), radius),
                  (CGPoint(x: tabMinX, y: rowTop), f),
                  (CGPoint(x: rect.minX, y: rowTop), radius),
                  (CGPoint(x: rect.minX, y: 0), 0)]
        }
        return roundedPolygon(c)
    }
}

/// A closed polygon with each corner rounded to its own radius, convex
/// or concave alike (a tangent arc sits on the inside of the turn). It
/// starts halfway along the last edge, which must have square ends.
private func roundedPolygon(_ c: [(CGPoint, CGFloat)]) -> Path {
    var p = Path()
    guard let first = c.first?.0, let last = c.last?.0 else { return p }
    p.move(to: CGPoint(x: (first.x + last.x) / 2, y: (first.y + last.y) / 2))
    for (i, (pt, r)) in c.enumerated() {
        if r > 0 {
            p.addArc(tangent1End: pt, tangent2End: c[(i + 1) % c.count].0,
                     radius: r)
        } else {
            p.addLine(to: pt)
        }
    }
    p.closeSubpath()
    return p
}

/// The adjustments panel: eight sliders over the picture on the stage,
/// applied live -- a result, or the picture to edit, which the model then
/// receives adjusted (on top of a RAW's development). The values are
/// recorded on the image, applied when a file is made from it; the
/// original is kept. Each value is a field too: type one, or clear it
/// with its x; Reset clears them all.
private struct AdjustPanel: View {
    @Bindable var model: AppModel

    private let columns: [[ImageAdjustments.Key]] = [
        [.exposure, .contrast, .highlights, .shadows],
        [.temperature, .tint, .vibrance, .saturation],
    ]

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack {
                if model.keyedStage {
                    // A clip (a still with pages): keyframes, the values
                    // between interpolated.
                    KeyframeBar(model: model, track: .adjust)
                } else {
                    Text(!model.canAdjust
                         ? "Adjustments wait for the image being made."
                         : model.adjustsBase
                         ? "Applied as the picture is edited and saved; the original is kept."
                         : "Applied when the image is saved; the original is kept.")
                        .font(.callout)
                        .foregroundStyle(.secondary)
                }
                Spacer()
                BypassButton(model: model, part: .adjust,
                             help: "Hold to see the picture without its adjustments")
                // Its own sliders: the mixer is the Color panel's.
                Button("Reset", action: model.resetAdjustments)
                    .disabled((model.keyedStage
                              ? !model.clipAdjustKeys.keys.contains {
                                  !$0.value.toneIsIdentity }
                                  || model.layerOffStage != nil
                              : model.adjustments.toneIsIdentity)
                              || model.selectedLayerLocked)
            }
            HStack(alignment: .top, spacing: 18) {
                // The layer's master alpha, up and down, as tall as the
                // sliders beside it.
                FaderColumn(
                    id: "alpha", name: ImageAdjustments.Key.alpha.label,
                    shown: ImageAdjustments.Key.alpha.display(
                        model.adjustments.alpha),
                    value: model.adjustments.alpha,
                    range: ImageAdjustments.Key.alpha.range, rest: 1,
                    step: 0.01, fine: 0.001, width: 34,
                    help: String(localized: "The layer's alpha: 100% as it is, lower to let what is under it show through, 0% clear. ⌥ for finer steps; double-click for 100%."),
                    onChange: { model.setAdjustment(.alpha, $0) })
                    .searchMark(model.searchLevel(
                        ImageAdjustments.Key.alpha.rawValue))
                Divider()
                HStack(alignment: .top, spacing: 28) {
                    ForEach(columns.indices, id: \.self) { c in
                        Grid(alignment: .leading, horizontalSpacing: 10,
                             verticalSpacing: 8) {
                            ForEach(columns[c]) { key in row(key) }
                        }
                        // Tab goes down a column, then on to the next.
                        .focusSection()
                    }
                }
            }
            .fixedSize(horizontal: false, vertical: true)
            // Greyed while the playhead is off the selected layer -- its
            // values would change unseen -- or it is locked.
            .disabled(!model.canEditLayerHere)
        }
        .controlSize(.small)
    }

    private func row(_ key: ImageAdjustments.Key) -> some View {
        GridRow {
            Text(key.label)
                .foregroundStyle(.secondary)
                .searchMark(model.searchLevel(key.rawValue))
                .gridColumnAlignment(.trailing)
                .onTapGesture(count: 2) { model.setAdjustment(key, 0) }
                .help("Double-click to reset")
            CenteredSlider(value: Binding(get: { model.adjustments[key] },
                                          set: { model.setAdjustment(key, $0) }),
                           range: key.range)
                .frame(minWidth: 110)
                .accessibilityLabel(Text(key.label))
            AdjustValueField(model: model, key: key)
        }
    }
}

/// One adjustment's value as a text box: typed values are taken on
/// Return or when the field is left (exposure in stops, the others
/// -100...+100), clamped to the slider's range; the x on its right clears
/// that value alone.
private struct AdjustValueField: View {
    @Bindable var model: AppModel
    let key: ImageAdjustments.Key
    @State private var text = ""
    /// What it last showed: text unlike it is being typed.
    @State private var shown = ""
    @FocusState private var focused: Bool

    var body: some View {
        let value = model.adjustments[key]
        HStack(spacing: 2) {
            // Named for VoiceOver by its row; the row shows the name.
            TextField(key.label, text: $text)
                .labelsHidden()
                .textFieldStyle(.plain)
                .multilineTextAlignment(.trailing)
                .font(.callout.monospacedDigit())
                .focused($focused)
                .onSubmit(commit)
                .frame(width: 42)
            Button {
                model.setAdjustment(key, 0)
            } label: {
                Image(systemName: "xmark.circle.fill")
                    .font(.caption)
            }
            .buttonStyle(.borderless)
            .foregroundStyle(.tertiary)
            .help("Reset \(key.label)")
            .opacity(value == 0 ? 0 : 1)
            .disabled(value == 0)
        }
        .padding(.leading, 6)
        .padding(.trailing, 3)
        .padding(.vertical, 2)
        .background(Capsule()
            .fill(Color(nsColor: .textBackgroundColor)))
        .overlay(Capsule()
            .strokeBorder(Color(nsColor: .separatorColor)))
        .onAppear { show(key.display(value)) }
        // It follows the slider and the frame a clip shows, focused or
        // not, unless a value is being typed in it.
        .onChange(of: value) { _, v in
            if text == shown { show(key.display(v)) }
        }
        .onChange(of: focused) { _, f in
            if !f { commit() }
        }
    }

    private func show(_ s: String) {
        text = s
        shown = s
    }

    private func commit() {
        if let v = key.parse(text) { model.setAdjustment(key, v) }
        show(key.display(model.adjustments[key]))
    }
}

extension View {
    /// Start's look -- prominent glass, a capsule, large: Start itself,
    /// and the capture card's Record, Take Photo, Stop and Attach.
    func startButtonStyle() -> some View {
        buttonStyle(.glassProminent)
            .buttonBorderShape(.capsule)
            .controlSize(.large)
    }

    /// Start pressed by ⌘↩ (`count`, AppModel.startFlash): the button
    /// lit up once, a lighter colour -- a key shows no press as a click
    /// does. A glass button's is laid over it in its `shape`, not a
    /// filter of it: a filter on a glass layer would draw its glass
    /// flattened. Without a shape, the button itself brightened.
    func startFlash(_ count: Int, in shape: AnyShape? = nil) -> some View {
        modifier(StartFlash(count: count, shape: shape))
    }
}

extension View {
    /// Start's own look and what goes with it -- a Button's or, in a
    /// fleet, the menu's holding it: prominent glass, a capsule, its ⌘↩
    /// label and flash, its help; off while nothing can start.
    /// `shortcut`: ⌘↩ on it (a Button's; a menu's main part takes none).
    fileprivate func startLook(_ model: AppModel, shortcut: Bool = true)
        -> some View {
        buttonStyle(.glassProminent)
            // A capsule: the rounder shape sits better inside the tab's
            // own rounded corner.
            .buttonBorderShape(.capsule)
            .keyboardShortcut(
                shortcut ? KeyboardShortcut(.return, modifiers: .command)
                         : nil)
            .shortcutHint("⌘↩")
            .tourTarget("gen.start")
            .disabled(!model.canStart)
            .startFlash(model.startFlash, in: AnyShape(Capsule()))
            .help(model.startDestinations.isEmpty
                  ? (model.tasks.isEmpty
                     ? "Start (⌘↩)"
                     : "Start (⌘↩): queued after the tasks before it")
                  : "Start (⌘↩) where the offload policy says; the arrow: on a Mac of the fleet you choose")
    }
}

private struct StartFlash: ViewModifier {
    let count: Int
    let shape: AnyShape?
    @State private var lit = false

    func body(content: Content) -> some View {
        Group {
            if let shape {
                content.overlay {
                    shape.fill(Color.white.opacity(lit ? 0.3 : 0))
                        .allowsHitTesting(false)
                }
            } else {
                content.brightness(lit ? 0.15 : 0)
            }
        }
        .onChange(of: count) {
            withAnimation(.easeOut(duration: 0.08)) {
                lit = true
            } completion: {
                withAnimation(.easeIn(duration: 0.3)) { lit = false }
            }
        }
    }
}

/// Start -- always: a task runs now, or after the tasks before it (the
/// TASK QUEUE, DESIGN §3a) -- and, while the stage watches a task, its
/// progress and Stop beside it.
private struct StartButton: View {
    @Bindable var model: AppModel
    /// Start's whole width: its menu opens under its left edge.
    @State private var startWidth: CGFloat = 100

    var body: some View {
        HStack(spacing: 0) {
            // Not the agent's shot: it stops with the agent.
            stop(shown: model.isGenerating && !model.watchingAgentShot)
            // In a fleet (DESIGN §11): where it runs, chosen -- the wedge
            // INSIDE Start, "Start | v": its main part Start itself, as
            // the offload policy says, its arrow the menu of places.
            let places = model.startDestinations
            if places.isEmpty && !model.offersBatch {
                Button(action: model.startPressed) {
                    Text("Start")
                        .frame(minWidth: 70)
                }
                .startLook(model)
            } else {
                Menu {
                    destinations(places)
                } label: {
                    Text("Start")
                        .frame(minWidth: 70)
                } primaryAction: {
                    model.startPressed()
                }
                .menuStyle(.button)
                .menuIndicator(.visible)
                .fixedSize()
                .startLook(model, shortcut: false)
                .onGeometryChange(for: CGFloat.self) { $0.size.width }
                    action: { startWidth = $0 }
                // The Gen screen's pictures: its arrow opens the menu
                // with the BATCH's rows over the places (an AppKit menu:
                // a SwiftUI one takes no row of controls).
                .overlay(alignment: .trailing) {
                    if model.offersBatch {
                        StartArrow(model: model, lead: startWidth - 30)
                            .frame(width: 30)
                            .help("Batch: several pictures at once; and where Start runs")
                    }
                }
                .accessibilityHint(Text("Start On: where it runs"))
                // ⌘↩ is Start's: a menu takes no shortcut for its main
                // part, so a hidden button carries it.
                .background {
                    Button("Start", action: model.startPressed)
                        .keyboardShortcut(.return, modifiers: .command)
                        .disabled(!model.canStart)
                        .opacity(0)
                        .allowsHitTesting(false)
                        .accessibilityHidden(true)
                }
            }
        }
        .controlSize(.large)
    }

    /// The places to run it, each item a Start there.
    @ViewBuilder
    private func destinations(_ places: [AppModel.StartDestination])
        -> some View {
        if places.isEmpty {
            // The Gen screen's menu is StartMenu's: this one is not shown.
            Text("Batch")
        }
        Text("Start On")
        ForEach(places) { d in
            if d.kind == .member, d.id == places.first(where: {
                $0.kind == .member })?.id {
                Divider()
            }
            if d.kind == .split { Divider() }
            Button {
                model.start(on: d)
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
    }

    /// Stop is always THERE, shown while the stage watches a task -- never
    /// put in and taken out. Taken out with a transition of its own, it
    /// was now and then left on screen after its task ended (refused for
    /// memory, something on the stage): its arc going round, a click on it
    /// doing nothing, the view a removal had not let go of. Its look, its
    /// place and whether it takes a click are now what the state says,
    /// whatever an animation does on the way.
    private func stop(shown: Bool) -> some View {
        Button(action: model.stop) {
            ZStack {
                ProgressPie(fraction: progress, running: shown)
                Image(systemName: "stop.fill")
                    .font(.system(size: 7))
            }
        }
        .buttonStyle(.glass)
        .buttonBorderShape(.circle)
        .keyboardShortcut(".", modifiers: .command)
        .help("Stop the task on the stage (⌘.)")
        .shortcutHint("⌘.")
        .disabled(!shown)
        .environment(\.shortcutHintsHidden, !shown)
        .scaleEffect(shown ? 1 : 0.02)
        .opacity(shown ? 1 : 0)
        .animation(shown ? Self.arrives : Self.goes, value: shown)
        .allowsHitTesting(shown)
        .accessibilityHidden(!shown)
        .padding(.trailing, 6)
        .fixedSize()
        // Hidden, it takes no room: the card's motion moves Start's
        // neighbours as it comes and goes.
        .frame(width: shown ? nil : 0)
    }

    /// The phase's count; a spinner while nothing is counted.
    private var progress: Double? { model.generationPhase?.fraction }

    /// Stop forms where it stands: magnified from a dot at its centre,
    /// a little past its size, settling -- quicker than the motion it
    /// arrives with, which moves the card around it. Going, it shrinks
    /// back into the dot, fading.
    private static let arrives = Animation.spring(
        duration: 0.32 * AppModel.animationScale, bounce: 0.35)
    private static let goes = Animation.easeIn(
        duration: 0.15 * AppModel.animationScale)
}

/// A task's progress as macOS draws a small determinate circle -- a pie
/// filling clockwise from twelve on a pale disc -- or, while nothing is
/// counted, an arc going round. Drawn by SwiftUI, not AppKit's spinner:
/// a platform view does not scale about its own centre, and in Stop's
/// arrival the spinner flew in, large, from the window's lower right.
private struct ProgressPie: View {
    var fraction: Double?
    var diameter: CGFloat = 16
    /// Off: the arc stands still (Stop hidden draws nothing to move).
    var running = true

    var body: some View {
        ZStack {
            Circle().fill(.quaternary)
            Circle().strokeBorder(.tertiary, lineWidth: 0.5)
            if let f = fraction {
                Pie(fraction: f)
                    .fill(.secondary)
                    .padding(1.5)
                    .animation(.linear(duration: 0.2), value: f)
            } else {
                TimelineView(.animation(minimumInterval: nil,
                                        paused: !running)) { ctx in
                    let t = ctx.date.timeIntervalSinceReferenceDate
                    Circle()
                        .trim(from: 0, to: 0.28)
                        .stroke(.secondary,
                                style: StrokeStyle(lineWidth: 2,
                                                   lineCap: .round))
                        .padding(2)
                        .rotationEffect(.degrees(
                            t.truncatingRemainder(dividingBy: 1) * 360))
                }
            }
        }
        .frame(width: diameter, height: diameter)
    }

    /// The wedge from twelve o'clock to `fraction` of the way round.
    private struct Pie: Shape {
        var fraction: Double

        var animatableData: Double {
            get { fraction }
            set { fraction = newValue }
        }

        func path(in rect: CGRect) -> Path {
            var p = Path()
            let f = min(max(fraction, 0), 1)
            guard f > 0 else { return p }
            let c = CGPoint(x: rect.midX, y: rect.midY)
            p.move(to: c)
            // Clockwise as seen: SwiftUI's y runs down.
            p.addArc(center: c, radius: min(rect.width, rect.height) / 2,
                     startAngle: .degrees(-90),
                     endAngle: .degrees(-90 + 360 * f), clockwise: false)
            p.closeSubpath()
            return p
        }
    }
}

/// The model field: AUTO first -- the core's pick for what Start does
/// (generate, or edit when pictures are attached), named beside it --
/// then the installed models for the modality. One field for both: a
/// chosen model generates, and edits if it can.
struct ModelPicker: View {
    @Bindable var model: AppModel
    /// A width to take (the generation card's selectors share one); its
    /// own when nil.
    var width: CGFloat? = nil

    /// The last item's tag: Add Model…, which opens Settings ›
    /// Capabilities rather than choosing anything (no model id starts
    /// with a control character).
    static let addModelTag = "\u{1}add-model"

    /// The model choice, but Add Model… opens Capabilities and leaves
    /// the choice as it was.
    private var choice: Binding<String> {
        Binding(get: { model.isPlanner ? PlannerModel.modelID
                                       : model.modelChoice },
                set: { [model] tag in
                    if tag == Self.addModelTag {
                        // after the menu has closed
                        DispatchQueue.main.async {
                            model.openCapabilities(family: nil)
                        }
                    } else if tag == PlannerModel.modelID {
                        // The Multi-shot Planner: the card's rows its own,
                        // the model field's choice kept beneath it.
                        withAnimation(AppModel.motion) {
                            model.openPlannerSide()
                            model.syncPlannerSide()
                        }
                    } else {
                        withAnimation(AppModel.motion) {
                            model.plannerOn = false
                            model.syncPlannerSide()
                        }
                        model.modelChoice = tag
                    }
                })
    }

    var body: some View {
        let options = model.modelOptions(for: model.activeModality)
        if let width {
            // The AppKit pop-up, set to fill the width it is given (as
            // FilledSegments, for the same reason).
            FilledPopUp(items: [("", autoLabel)]
                            + plannerItems
                            + (options.isEmpty ? [] : [(nil, "")])
                            + options.map { ($0.model, Self.label($0)) }
                            + [(nil, ""),
                               (Self.addModelTag,
                                String(localized: "Add Model…"))],
                        selection: choice, width: width)
                .accessibilityLabel(Text("Model"))
                .fixedSize()
        } else {
            Picker("Model", selection: choice) {
                Text(autoLabel).tag("")
                if model.activeModality == .video {
                    Text("Multi-shot Planner").tag(PlannerModel.modelID)
                }
                if !options.isEmpty { Divider() }
                ForEach(options, id: \.model) { o in
                    Text(verbatim: Self.label(o)).tag(o.model)
                }
                Divider()
                Text("Add Model…").tag(Self.addModelTag)
            }
            .labelsHidden()
            .fixedSize()
        }
    }

    /// The Video card's Multi-shot Planner (DESIGN §4aa), after Auto.
    private var plannerItems: [(tag: String?, label: String)] {
        model.activeModality == .video
            ? [(PlannerModel.modelID,
                String(localized: "Multi-shot Planner"))] : []
    }

    /// "Auto (Krea 2 Turbo)": what Auto would run for the prompt as it
    /// is -- its edit pick when pictures are attached, else its generate
    /// pick.
    private var autoLabel: String {
        // A clip from references: Auto's video edit pick (Ref2VA); sound
        // in a voice the row holds, its audio edit pick (speech).
        let edits = model.activeModality == .video ? model.usesReferences
            : model.activeModality == .audio ? model.speechVoice != nil
                && !model.autoPick("edit").isEmpty
            : model.hasEditPictures && !model.autoPick("edit").isEmpty
        let op = edits ? "edit" : "generate"
        let id = model.autoPick(op)
        // A quantized variant goes by its source's name.
        let name = model.modelName(model.baseModel(id))
        // Nothing here yet to make this kind of thing: said, not "Auto".
        if id.isEmpty && model.modelOptions(for: model.activeModality).isEmpty {
            return String(localized: "No Models Yet")
        }
        if id.isEmpty { return String(localized: "Auto") }
        return model.autoWaits(op)
            ? String(localized: "Auto (\(name) · Downloading)")
            : String(localized: "Auto (\(name))")
    }

    /// An option's name -- "Krea 2 Turbo · Downloading" while it downloads.
    static func label(_ o: ModelOption) -> String {
        o.downloading == true && o.state != "installed"
            ? String(localized: "\(o.name) · Downloading") : o.name
    }
}

/// The generation card's settings in the Prompt Editor (its toolbar's
/// button): the same rows in one popover. Tune's options open inside it,
/// between separators -- never a second popover -- and it scrolls past
/// the screen's room.
struct GenerationSettingsPopover: View {
    @Bindable var model: AppModel
    /// The popover holding it (appKitPopover(fitted:)), which takes the
    /// size it reports -- within what the screen leaves under the Prompt
    /// Editor's toolbar, where it hangs from -- as Tune's own panel does:
    /// a popover following its content's size, the content measuring
    /// itself, hung and crashed Valtz on macOS 27.2 (TuningPanel.panel).
    @Environment(\.popoverFit) private var fit

    var body: some View {
        ScrollView(.vertical) {
            // As tall as it lays out at its width: measured with none
            // proposed, Tune's wrapping notes were a line each.
            AtIdealWidth {
                DrawerSettings(model: model, tuneInline: true)
                    .padding(16)
            }
            // 680 points tall at most.
            .onGeometryChange(for: CGSize.self) { $0.size }
                action: { s in
                    fit?.fit(CGSize(width: s.width,
                                    height: min(s.height, 680)))
                }
        }
        .scrollBounceBehavior(.basedOnSize)
        .animation(AppModel.motion, value: model.showsTuning)
    }
}

/// The plan's shape, size and frame rate on the Multi-shot Planner's page
/// (DESIGN §4aa): the generation card's own rows, their labels from the
/// left.
struct PlanResolutionRows: View {
    @Bindable var model: AppModel
    var body: some View {
        DrawerSettings(model: model, resolutionOnly: true)
    }
}

/// The drawer: the settings that do not need to be seen every time.
private struct DrawerSettings: View {
    @Bindable var model: AppModel
    /// The plan's resolution alone (PlanResolutionRows).
    var resolutionOnly = false
    /// In a popover of its own (the Prompt Editor's): Tune's options open
    /// INSIDE it, under Favor between separators, not as a second one.
    var tuneInline = false
    /// The selectors' one width: the widest one's own.
    @State private var selectorWidth: CGFloat = 0
    /// The labels' one width, across the two grids: the widest one's.
    @State private var labelWidth: CGFloat = 0

    var body: some View {
        if resolutionOnly {
            // The size typed beside its presets, or -- the page too
            // narrow -- under them.
            ViewThatFits(in: .horizontal) {
                planGrid(narrow: false)
                planGrid(narrow: true)
            }
            .controlSize(.regular)
        // The Agent tab: its own few rows (DESIGN §9b).
        } else if model.activeModality == .agent {
            VStack(alignment: .leading, spacing: 12) {
                AgentSettingsRows(model: model)
            }
            .controlSize(.regular)
        } else if model.activeModality == .procedural {
            // Procedural's: the size and length it draws at (DESIGN §4t).
            VStack(alignment: .leading, spacing: 12) {
                ProceduralSettingsRows(model: model)
            }
            .controlSize(.regular)
        } else {
            // Its rows' width: the intro's row steps mark the whole row.
            generationBody.tourTarget("gen.rows")
        }
    }

    private var generationBody: some View {
        // Every control starts at the column's leading edge, and every
        // selector -- the segmented ones and the model's -- is as wide as
        // the widest of them needs (FilledSegments), so they and the
        // fields beside them line up in any language. (Fixed 300-pt
        // frames centred what they held, and short labels widened their
        // column.)
        // Two grids -- Seed apart, so Tune's options can come between --
        // their labels one width (the widest's), so they line up.
        VStack(alignment: .leading, spacing: 12) {
        Grid(alignment: .leading, horizontalSpacing: 14, verticalSpacing: 12) {
            GridRow {
                label("Model", row: SettingsRow.model)
                // The card's memory at its top right, on this first row.
                HStack(spacing: 12) {
                    ModelPicker(model: model,
                                width: selectorWidth > 0 ? selectorWidth : nil)
                    Spacer(minLength: 0)
                    GenerationMemoryButtons(model: model,
                                            target: model.activeModality,
                                            tour: true)
                        .tourTarget("gen.memory")
                }
                .gridCellColumns(2)
            }
            if !model.modalityRuns {
                GridRow {
                    Color.clear.gridCellUnsizedAxes([.horizontal, .vertical])
                    Text(model.activeModality == .audio
                         ? "Audio generation needs ACE Music, YuE2 or MiniMax-Music3 (songs), MOSS-SoundEffect (sound effects), or Drama 3 or MOSS-TTS (speech): download one in Settings › Capabilities."
                         : "Video generation needs MiniMax H3 FL2VA or Ref2VA: download one in Settings › Capabilities.")
                        .font(.callout)
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                        .gridCellColumns(2)
                }
            }
            if model.isPlanner {
                plannerRows
            } else if model.speaks {
                speechRows
            } else if model.activeModality == .audio {
                if model.makesEffect {
                    effectRows
                } else {
                    audioRows
                }
            } else if !model.makesRefMod {
                // A RefMod has no size, no length: its sources' own.
                pictureRows
            }
            // A script of voices (Drama 3) has nothing to favor: no steps,
            // no weights to choose.
            if !(model.speaks && model.speechSpeakers > 1)
                && !model.isPlanner {
                GridRow {
                    label("Favor", row: SettingsRow.favor)
                    selector("Favor", Preference.allCases.map { ($0, $0.label) },
                             tips: Preference.allCases.map(\.hint),
                             selection: optional(preference))
                    // Its Tune segment, for the intro's tour: the last of
                    // equal shares.
                    .overlay {
                        GeometryReader { g in
                            let n = CGFloat(Preference.allCases.count)
                            let i = CGFloat(Preference.allCases
                                .firstIndex(of: .custom) ?? 0)
                            Color.clear
                                .frame(width: g.size.width / n,
                                       height: g.size.height)
                                .tourTarget("gen.favor.custom")
                                .position(x: g.size.width / n * (i + 0.5),
                                          y: g.size.height / 2)
                        }
                        .allowsHitTesting(false)
                    }
                    // Custom's options, from the Custom segment itself (the
                    // segments are equal: the middle of its share) -- not in
                    // the Prompt Editor, whose popover shows them inside. AppKit's
                    // popover, semi-transient: it stays open while Valtz is
                    // left, for weights dragged in from the Finder.
                    .appKitPopover(isPresented: Binding(
                                       get: {
                                           !tuneInline && model.showsTuning
                                               && !model.promptImmersive
                                       },
                                       set: {
                                           if !tuneInline { model.showsTuning = $0 }
                                       }),
                                   anchor: customAnchor, arrowEdge: .top,
                                   fitted: true) {
                        TuningPanel(model: model)
                    }
                    .onAppear { model.watchTuningPresses() }
                    // What it runs, cut to the width the card's other
                    // rows give its column: a long Custom summary ("2
                    // steps · pi-H3 · HyperFlow H3 Flash · Sage · int8
                    // P·V") had widened the card, and the composer with
                    // it, out of line with the prompt box (2026-12-14).
                    Group {
                        if model.preference == .custom {
                            // What Custom is set to; a click opens it again
                            // (or shuts it, open).
                            Button {
                                model.toggleTuning()
                            } label: {
                                Text(model.preferenceHint)
                                    .font(.callout)
                                    .lineLimit(1)
                                    .truncationMode(.tail)
                            }
                            .buttonStyle(.link)
                            .help("Change the custom settings")
                        } else {
                            Text(model.preferenceHint)
                                .font(.callout)
                                .foregroundStyle(.secondary)
                                .lineLimit(1)
                                .truncationMode(.tail)
                        }
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .gridCellUnsizedAxes(.horizontal)
                }
            }
        }
        .controlSize(.regular)
        // Tune's options, in the Prompt Editor's popover: between the
        // rows, a section of their own (as wide as they need: the rows'
        // columns stay as they are), separators above and below.
        if tuneInline && model.showsTuning {
            Divider()
            TuningPanel(model: model, embedded: true)
            Divider()
        }
        // A RefMod is made the same each time: no seed to draw. A plan's
        // seeds are its segments'.
        if !model.makesRefMod && !model.isPlanner {
        Grid(alignment: .leading, horizontalSpacing: 14, verticalSpacing: 12) {
            GridRow {
                label("Seed", row: SettingsRow.seed)
                HStack(spacing: 6) {
                    TextField("Random", text: $model.seedText)
                        .capsuleTextField()
                        .frame(width: 120)
                    Button {
                        model.seedText = String(Int.random(in: 0..<2_147_483_647))
                    } label: { Image(systemName: "dice") }
                        .buttonStyle(.borderless)
                        .help("Pick a seed")
                }
                .gridCellColumns(2)
            }
        }
        .controlSize(.regular)
        }
        }
        // Custom follows the model Start runs: its family's options.
        .onChange(of: model.runningModel) { _, _ in model.refreshTuning() }
        .onChange(of: model.tuningPast) { _, _ in model.refreshTuning() }
    }

    /// The Multi-shot Planner's rows (DESIGN §4aa): the plan READ --
    /// "1376 × 768 @ 24 fps, 0:05.17" -- and Edit, into the plan's page,
    /// where its size and rate are set (2026-12-18: the card's own Aspect
    /// ratio, Size and Frame rate rows read as the card's, not the plan's).
    @ViewBuilder
    private var plannerRows: some View {
        let pl = model.planner
        let dim = model.dimensions
        let w = pl.doc?.width ?? dim.width
        let h = pl.doc?.height ?? dim.height
        GridRow {
            label("Plan", row: SettingsRow.size)
            Text(verbatim: "\(w) × \(h) @ \(pl.rateLabel) "
                 + String(localized: "fps") + ", "
                 + (pl.doc.map { pl.timecode($0.length) }
                    ?? String(localized: "length set by the plan")))
                .font(.callout.monospacedDigit())
                .foregroundStyle(.secondary)
                .help("The plan's size, frame rate and length: set them in the plan (Edit)")
                .gridCellColumns(2)
        }
        GridRow {
            HStack {
                Spacer()
                Button {
                    model.editPlan()
                } label: {
                    Label("Edit", systemImage:
                            "arrow.up.left.and.arrow.down.right")
                        .padding(.horizontal, 10)
                }
                .buttonStyle(.bordered)
                .buttonBorderShape(.capsule)
                .help("Open the plan in the Prompt Editor")
                Spacer()
            }
            .gridCellColumns(3)
        }
    }

    @ViewBuilder
    private func planSizeRows(narrow: Bool = false) -> some View {
        let pl = model.planner
        let dim = model.dimensions
        GridRow {
            label("Aspect ratio", row: SettingsRow.aspect)
            aspectRow
                .gridCellColumns(2)
        }
        GridRow {
            label("Size", row: SettingsRow.size)
            selector("Size", model.sizeClasses.map {
                         ($0, $0.label(model.activeModality))
                     },
                     tips: model.videoSizeTips,
                     selection: sizeChoice)
            if !narrow { SizeField(model: model) }
        }
        // The size changed on the card: the plan's.
        .onChange(of: "\(dim.width)x\(dim.height)") { _, _ in
            if pl.doc != nil { pl.syncCard() }
        }
        if narrow {
            GridRow {
                Color.clear.gridCellUnsizedAxes([.horizontal, .vertical])
                SizeField(model: model)
            }
        }
    }

    private func planGrid(narrow: Bool) -> some View {
        Grid(alignment: .leading, horizontalSpacing: 14,
             verticalSpacing: 12) {
            planSizeRows(narrow: narrow)
            planRateRow
        }
    }

    @ViewBuilder
    private var planRateRow: some View {
        let pl = model.planner
        GridRow {
            label("Frame rate", row: SettingsRow.length)
            Picker("Frame rate", selection: Binding(
                get: { pl.doc.map { [$0.fpsNum, $0.fpsDen] } ?? pl.rate },
                set: { r in
                    pl.rate = r
                    if pl.doc != nil {
                        pl.edit(["op": "set", "fields": ["fps": r]])
                    }
                })) {
                ForEach(PlannerModel.rates, id: \.label) { r in
                    Text(verbatim: r.label).tag(r.fps)
                }
            }
            .labelsHidden()
            .fixedSize()
            .help("The plan's rate: only models that make clips at it are offered for its segments")
            .gridCellColumns(2)
        }
    }

    /// A picture's or a clip's rows: its shape and size, a clip's length.
    @ViewBuilder
    private var pictureRows: some View {
        // The shape: its orientation's glyphs -- a square, a tall and a
        // wide rectangle -- then, not square, its ratio; a custom size
        // has its own. One row the width of the others, each half's
        // segments narrower.
        GridRow {
            label("Aspect ratio", row: SettingsRow.aspect)
            aspectRow
                .gridCellColumns(2)
        }
        GridRow {
            label("Size", row: SettingsRow.size)
            selector("Size", model.sizeClasses.map {
                         ($0, $0.label(model.activeModality))
                     },
                     tips: model.activeModality == .image
                        ? model.sizeClasses.map(\.tip)
                        : model.activeModality == .video
                        ? model.videoSizeTips : [],
                     selection: sizeChoice)
            SizeField(model: model)
        }
        // Past 768P with the refiner here (DESIGN §4q): drafted there and
        // regenerated at the size -- the default -- or made in one pass.
        if model.regenerateOffered != nil {
            GridRow {
                label("High-res pass", row: SettingsRow.highRes)
                selector("High-res pass",
                         [(true, String(localized: "Draft and Regenerate")),
                          (false, String(localized: "One Pass"))],
                         tips: [String(localized: "Drafted at 768P, then regenerated at the size by Open-H3-Regenerate-2K"),
                                String(localized: "Made at the size directly, as the model makes it")],
                         selection: optional($model.regenerateHighRes))
                    .gridCellColumns(2)
            }
            .transition(.opacity)
        }
        // Past 768P (DESIGN §4q): drafted there and regenerated at the
        // size, or made in one pass -- or, its refiner not here, what
        // would regenerate it.
        if let note = model.regenerateNote {
            GridRow {
                Color.clear.gridCellUnsizedAxes([.horizontal, .vertical])
                Text(note)
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                    .gridCellColumns(2)
            }
            .transition(.opacity)
        }
        // A clip from references with a song among them: its soundtrack
        // is the song as it is (a music video), or the one generated with
        // the picture.
        if model.hasSongReference {
            GridRow {
                label("Soundtrack", row: SettingsRow.soundtrack)
                selector("Soundtrack",
                         [(true, String(localized: "The song")),
                          (false, String(localized: "Generated"))],
                         tips: [String(localized: "The song in the prompt, as it is, under the clip"),
                                String(localized: "The sound made with the clip")],
                         selection: optional($model.keepSongSound))
                    .gridCellColumns(2)
            }
            .transition(.opacity)
        }
        // A clip's length: a preset in seconds -- or, as Settings ›
        // General › Prompt Box says, a slider stopping at the lengths
        // the model makes -- or one typed in the field beside them
        // (frames or seconds); each made as the nearest length the model
        // makes, which the field shows. Shown before any video model is
        // here, as the size is: chosen first, the model downloaded after.
        if model.activeModality == .video {
            GridRow {
                label("Length", row: SettingsRow.length)
                if model.clipLengthStyle == .slider {
                    ClipLengthSlider(model: model,
                                     width: selectorWidth > 0
                                         ? selectorWidth : 300)
                } else {
                    selector("Length",
                             AppModel.clipLengths.map {
                                 ($0, String(localized: "\($0) s"))
                             },
                             selection: clipChoice)
                }
                ClipLengthField(model: model)
            }
            .transition(.opacity)
        }
        // A picture on a transparent background (Qwen-Image 2.1's RGBA):
        // an object alone, ready for To 3D (DESIGN §6c).
        if model.offersTransparent {
            GridRow {
                label("Background", row: SettingsRow.background)
                selector("Background",
                         [(false, String(localized: "Opaque")),
                          (true, String(localized: "Transparent"))],
                         tips: [String(localized: "A picture as any other"),
                                String(localized: "The subject alone, its background clear -- a PNG with transparency, an object ready for To 3D")],
                         selection: optional($model.transparentBackground))
                    .gridCellColumns(2)
            }
            .transition(.opacity)
        }
        // Its latents kept with it (DESIGN §4e), asked for: Continue can
        // then carry it on from them, not only from its picture and sound.
        if model.offersKeepLatents {
            GridRow {
                label("Latents", row: SettingsRow.latents)
                Toggle("Keep for continuing", isOn: $model.keepLatents)
                    .toggleStyle(.checkbox)
                    .help("Keep the clip's latents with it in the project (a few MB): its Continue can then carry it on from them -- the model's own frames and sound -- as well as from its picture and sound read again")
                    .gridCellColumns(2)
            }
            .transition(.opacity)
        }
    }

    /// The Aspect Ratio row: the orientation -- wide, square, tall --
    /// then the ratio, its segments narrower than the other rows'. Its
    /// whole width (the ratio's half kept for a square or a custom size, shown
    /// empty) goes into the shared width, so the rows above and below it
    /// are as wide.
    private var aspectRow: some View {
        // Its least: glyphs 32, ratios 42 a segment; wider rows widen
        // both alike, so every row ends on one edge.
        let gap: CGFloat = 8, least: CGFloat = 3 * 32 + 3 * 42
        let room = selectorWidth - gap - 4
        let k = room > least ? room / least : 1
        return HStack(spacing: gap) {
            FilledSegments(
                items: Orientation.allCases.map { ($0, $0.label) },
                images: Orientation.allCases.map(\.glyph),
                selection: optional(orientation), width: .constant(0),
                segmentWidth: 32 * k)
                .accessibilityLabel(Text("Orientation"))
                .fixedSize()
            FilledSegments(
                items: AspectRatio.allCases.map {
                    ($0, $0.label(model.orientation))
                },
                selection: optional($model.aspectRatio),
                width: .constant(0), segmentWidth: 42 * k)
                .accessibilityLabel(Text("Aspect ratio"))
                .fixedSize()
                .opacity(model.showsAspectRatio ? 1 : 0)
                .allowsHitTesting(model.showsAspectRatio)
                .accessibilityHidden(!model.showsAspectRatio)
                .animation(AppModel.motion, value: model.showsAspectRatio)
        }
        .fixedSize()
        .onGeometryChange(for: CGFloat.self) { $0.size.width } action: {
            let w = ceil($0)
            if w > selectorWidth { selectorWidth = w }
        }
        .frame(minWidth: selectorWidth, alignment: .leading)
    }

    /// Speech's rows (MOSS-TTS, DESIGN §4g): whose voice it speaks in --
    /// the prompt's sound -- and about how long it runs. A script of
    /// several speakers (Drama 3): its voices, one a speaker; it decides
    /// its own length.
    @ViewBuilder
    private var speechRows: some View {
        if model.speechSpeakers > 1 {
            GridRow {
                label("Voices", row: SettingsRow.voice)
                Text(verbatim: model.speechVoiceText)
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .lineLimit(2)
                    .frame(maxWidth: 320, alignment: .leading)
                    .fixedSize(horizontal: false, vertical: true)
                    .help("Each sound (or clip) in the prompt is a speaker's voice, in order -- the first is the first name to speak. It is cloned from its first seconds and the words said in them, which Valtz hears first when it has no transcript")
                    .gridCellColumns(2)
            }
            GridRow {
                Color.clear.gridCellUnsizedAxes([.horizontal, .vertical])
                Text("Directions in brackets steer each line -- [sighs], [whispering], <emphasis>…</emphasis> -- and a scene's names are its speakers. The model decides the length")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .frame(maxWidth: 320, alignment: .leading)
                    .fixedSize(horizontal: false, vertical: true)
                    .gridCellColumns(2)
            }
        } else {
            mossSpeechRows
        }
    }

    @ViewBuilder
    private var mossSpeechRows: some View {
        GridRow {
            label("Voice", row: SettingsRow.voice)
            Text(verbatim: model.speechVoiceText)
                .font(.callout)
                .foregroundStyle(.secondary)
                .lineLimit(2)
                .frame(maxWidth: 320, alignment: .leading)
                .fixedSize(horizontal: false, vertical: true)
                .help("A sound (or a clip) in the prompt is the voice: up to its first 12 seconds are cloned")
                .gridCellColumns(2)
        }
        GridRow {
            label("Length", row: SettingsRow.speechLength)
            selector("Length",
                     [(0, String(localized: "Auto"))]
                        + AppModel.speechLengths.map {
                            ($0, String(localized: "\($0) s"))
                        },
                     tips: [String(localized: "As long as the words take")]
                        + AppModel.speechLengths.map {
                            String(localized: "About \($0) seconds: the model paces the words to it")
                        },
                     selection: speechLength)
            Text("The prompt's fields (Instruction, Quality, Language …) steer the whole of it")
                .font(.callout)
                .foregroundStyle(.secondary)
                .frame(maxWidth: 230, alignment: .leading)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    /// Speech's Length row: 0 is Auto.
    private var speechLength: Binding<Int?> {
        Binding {
            model.speechSeconds ?? 0
        } set: { s in
            guard let s else { return }
            model.speechSeconds = s == 0 ? nil : s
        }
    }

    /// A sound effect's row (MOSS-SoundEffect): how long it runs -- as
    /// long as asked, no song's score or lyrics.
    @ViewBuilder
    private var effectRows: some View {
        let auto = Int(model.effectDefaultSeconds.rounded())
        GridRow {
            label("Length", row: SettingsRow.songLength)
            selector("Length",
                     [(0, String(localized: "Auto"))]
                        + model.effectLengths.map {
                            ($0, String(localized: "\($0) s"))
                        },
                     tips: [String(localized: "Its own length: \(String(auto)) seconds")]
                        + model.effectLengths.map {
                            String(localized: "Exactly \(String($0)) seconds")
                        },
                     selection: songLength)
            Text("The sound runs as long as chosen; the words describe it -- what makes it, where, how it changes")
                .font(.callout)
                .foregroundStyle(.secondary)
                .frame(maxWidth: 230, alignment: .leading)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    /// A song's rows: the score it plans first, how long it may run, and
    /// what it will sing -- the prompt's lyrics, under section headers.
    @ViewBuilder
    private var audioRows: some View {
        // The score it plans first (YuE2); a model that plans none
        // (MiniMax-Music3) has no such row.
        if model.songPlansScore {
            GridRow {
                label("Score", row: SettingsRow.songPlan)
                selector("Score", model.songPlans.map { ($0, $0.label) },
                         tips: model.songPlans.map(\.hint),
                         selection: optional($model.songPlan))
                Text(model.songPlan.hint)
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .frame(maxWidth: 230, alignment: .leading)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        // The model decides the length; a choice here is the most it may
        // run (a song past it is cut there).
        GridRow {
            label("Length", row: SettingsRow.songLength)
            selector("Length",
                     [(0, String(localized: "Auto"))]
                        + AppModel.songLengths.map {
                            ($0, AppModel.songTime(Double($0)))
                        },
                     tips: [String(localized: "As long as the model makes it")]
                        + AppModel.songLengths.map {
                            let t = AppModel.songTime(Double($0))
                            return String(localized: "At most \(t): a song past it is cut there")
                        },
                     selection: songLength)
            Text(model.songLengthHint)
                .font(.callout)
                .foregroundStyle(.secondary)
        }
        GridRow {
            label("Lyrics", row: SettingsRow.lyrics)
            HStack(spacing: 8) {
                Text(verbatim: model.songLyricsText)
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                Button("Add Lyrics…", action: addLyrics)
                    .help("Add a lyrics file to the prompt: a text file, sectioned with [Verse] and [Chorus]")
            }
            .gridCellColumns(2)
        }
    }

    private func addLyrics() {
        let panel = NSOpenPanel()
        panel.allowedContentTypes = [.plainText, .text]
        panel.message = String(localized: "Choose a lyrics file")
        panel.directoryURL = model.panelFolder(.attach)
        if panel.runModal() == .OK, let url = panel.url {
            model.rememberPanel(.attach, chose: url)
            withAnimation(AppModel.motion) { model.addLyrics(from: url) }
        }
    }

    /// The Length row's choice: 0 is Auto.
    private var songLength: Binding<Int?> {
        Binding {
            model.songSeconds ?? 0
        } set: { s in
            guard let s else { return }
            model.songSeconds = s == 0 ? nil : s
        }
    }

    /// One of the card's selectors, at the width they share: its items'
    /// labels, or `symbols` in their place (the labels then their
    /// tooltips); `tips`, the tooltips of labelled ones.
    private func selector<T: Hashable>(
        _ name: LocalizedStringKey, _ items: [(T, String)],
        symbols: [String] = [], tips: [String] = [],
        selection: Binding<T?>
    ) -> some View {
        FilledSegments(items: items.map { (tag: $0.0, label: $0.1) },
                       symbols: symbols, tips: tips,
                       selection: selection, width: $selectorWidth)
            .accessibilityLabel(Text(name))
            .fixedSize()
    }

    private func optional<T>(_ b: Binding<T>) -> Binding<T?> {
        Binding { b.wrappedValue } set: { if let v = $0 { b.wrappedValue = v } }
    }

    /// Where the Custom segment is on the Favor selector.
    private var customAnchor: UnitPoint {
        let all = Preference.allCases
        let i = Double(all.firstIndex(of: .custom) ?? all.count - 1)
        return UnitPoint(x: (i + 0.5) / Double(all.count), y: 0)
    }

    private var preference: Binding<Preference> {
        Binding { model.preference } set: { model.choosePreference($0) }
    }

    private func label(_ s: LocalizedStringKey, row: String) -> some View {
        Text(s)
            .foregroundStyle(.secondary)
            .fixedSize()
            .onGeometryChange(for: CGFloat.self) { $0.size.width } action: {
                if $0 > labelWidth { labelWidth = $0 }
            }
            .frame(minWidth: labelWidth,
                   alignment: resolutionOnly ? .leading : .trailing)
            .searchMark(model.searchLevel(row))
            .suggestMark(model.memorySuggests(row))
            .tourTarget(resolutionOnly ? "plan.row.\(row)"
                                       : "gen.row.\(row)")
            .gridColumnAlignment(resolutionOnly ? .leading : .trailing)
    }

    /// Shown as chosen, or as a custom size is shaped; choosing one with a
    /// custom size turns it, or goes back to a preset.
    private var orientation: Binding<Orientation> {
        Binding {
            model.shownOrientation
        } set: { o in
            withAnimation(AppModel.motion) { model.setOrientation(o) }
        }
    }

    /// The preset in use; nil while the length is typed.
    private var clipChoice: Binding<Int?> {
        Binding {
            model.clipSeconds
        } set: { s in
            guard let s else { return }
            model.clipSeconds = s
            model.clipCustomFrames = nil
        }
    }

    private var sizeChoice: Binding<SizeClass?> {
        Binding {
            model.sizeChoice
        } set: { c in
            withAnimation(AppModel.motion) { model.sizeChoice = c }
        }
    }
}

/// A clip's length on a SLIDER (AppModel.clipLengthStyle): its stops the
/// lengths the model makes, a step of its frame grid apart -- 17 frames
/// for MiniMax H3 -- from its shortest to its longest (30 s at most: a
/// longer one is typed in the field); whole seconds while no video model
/// is here. The field beside it says the length as made.
private struct ClipLengthSlider: View {
    @Bindable var model: AppModel
    var width: CGFloat

    var body: some View {
        let scale = model.clipLengthScale
        let fps = model.clipFPS
        let lowest = Double(scale.lowest), highest = Double(scale.highest)
        Slider(value: Binding {
            min(max(Double(model.clipFrames), lowest), highest)
        } set: { f in
            model.setClipFrames(f)
        }, in: lowest...highest, step: Double(scale.step)) {
            Text("Length")
        } minimumValueLabel: {
            Text(verbatim: Self.seconds(lowest / fps))
        } maximumValueLabel: {
            Text(verbatim: Self.seconds(highest / fps))
        }
        .labelsHidden()
        .font(.caption.monospacedDigit())
        .frame(width: width)
        .help(model.runningModelInfo?.frameGrid == nil
              ? String(localized: "The clip's length, a second at a time: the video model makes it as the nearest length it can")
              : String(localized: "The clip's length: each stop is a length this model makes"))
    }

    /// "2.3 s": one decimal, no grouping.
    private static func seconds(_ s: Double) -> String {
        String(format: "%.1f", s) + " s"
    }
}

/// A clip's length, as it will be made ("124 frames · 5.2 s"); type
/// another -- "100 frames", "7.5 s" -- to make it custom. It shows the
/// length again on Return or when it loses focus, as the model makes it,
/// or as it was if it could not be read; and follows the presets unless
/// a length is being typed.
private struct ClipLengthField: View {
    @Bindable var model: AppModel
    @State private var text = ""
    @State private var lastShown = ""
    @FocusState private var focused: Bool

    var body: some View {
        TextField("Frames or seconds", text: $text)
            .capsuleTextField()
            .font(.callout.monospacedDigit())
            .multilineTextAlignment(.center)
            .frame(width: AppModel.typedFieldWidth)
            .focused($focused)
            .onSubmit(commit)
            .onChange(of: focused) { _, now in
                if !now { commit() }
            }
            .onAppear { show(model.clipLengthText) }
            .onChange(of: model.clipLengthText) { _, s in
                if text == lastShown { show(s) }
            }
            // What is typed, for a Start pressed before it is taken.
            .onChange(of: text) { _, t in
                model.typedLength = t == lastShown ? nil : t
            }
            .help("Type a length: frames (124 frames) or seconds (5 s)")
    }

    private func show(_ s: String) {
        text = s
        lastShown = s
    }

    private func commit() {
        model.typedLength = nil
        if text != lastShown {
            withAnimation(AppModel.motion) {
                if !model.setClipLength(text) { NSSound.beep() }
            }
        }
        show(model.clipLengthText)
    }
}

/// The output size, as it will be made; type another to make it custom:
/// "1200x800", "1200 × 800" or "1200*800" -- or one side and "?", the
/// other worked out from the shape (AppModel.setCustomSize). It shows the
/// size again on
/// Return or when it loses focus -- snapped to the model's grid, or as it
/// was if it could not be read -- and follows the other controls unless a
/// size is being typed.
private struct SizeField: View {
    @Bindable var model: AppModel
    @State private var text = ""
    /// What the field last showed: text that differs is being typed.
    @State private var lastShown = ""
    @FocusState private var focused: Bool

    var body: some View {
        TextField("Width × height", text: $text)
            .capsuleTextField()
            .font(.callout.monospacedDigit())
            .multilineTextAlignment(.center)
            .frame(width: AppModel.typedFieldWidth)
            .focused($focused)
            .onSubmit(commit)
            .onChange(of: focused) { _, now in
                if !now { commit() }
            }
            .onAppear { show(shown) }
            .onChange(of: shown) { _, s in
                if text == lastShown { show(s) }
            }
            // What is typed, for a Start pressed before it is taken.
            .onChange(of: text) { _, t in
                model.typedSize = t == lastShown ? nil : t
            }
            .help("Type a size: width × height, as 1200x800 or 1200*800 -- or one side and ?, as 1200 x ?: the other from the shape, on the model's grid")
    }

    private func show(_ s: String) {
        text = s
        lastShown = s
    }

    /// Pixel sizes are identifiers, not quantities: no digit grouping.
    private var shown: String {
        let d = model.dimensions
        return "\(d.width) × \(d.height)"
    }

    private func commit() {
        model.typedSize = nil
        if text != lastShown {
            withAnimation(AppModel.motion) {
                if !model.setCustomSize(text) { NSSound.beep() }
            }
        }
        show(shown)
    }
}

/// A segmented selector that FILLS the width it is given, its segments
/// equal. SwiftUI's segmented picker on macOS keeps its own width inside
/// a wider frame, so the generation card's selectors could not share one;
/// this is the same AppKit control, set to fill. Each reports the width
/// its labels need into `width`, which keeps the widest -- the width they
/// all take.
struct FilledSegments<T: Hashable>: NSViewRepresentable {
    let items: [(tag: T, label: String)]
    /// SF Symbols shown in place of the labels, which become the
    /// segments' tooltips and accessibility names.
    var symbols: [String] = []
    /// Images shown in place of the labels, as `symbols` are.
    var images: [NSImage] = []
    /// Tooltips for labelled segments.
    var tips: [String] = []
    @Binding var selection: T?
    @Binding var width: CGFloat
    /// Every segment this wide: the control as wide as its segments, not
    /// the shared width (which it does not report: its row does).
    var segmentWidth: CGFloat? = nil
    private var compact: Bool { segmentWidth != nil }

    func makeCoordinator() -> Coordinator { Coordinator() }

    @MainActor
    final class Coordinator: NSObject {
        var pick: (Int) -> Void = { _ in }
        @objc func changed(_ c: NSSegmentedControl) { pick(c.selectedSegment) }
    }

    func makeNSView(context: Context) -> NSSegmentedControl {
        let c = NSSegmentedControl(labels: items.map(\.label),
                                   trackingMode: .selectOne,
                                   target: context.coordinator,
                                   action: #selector(Coordinator.changed(_:)))
        c.segmentDistribution = segmentWidth == nil ? .fillEqually : .fit
        capsuleShaped(c)
        c.setContentHuggingPriority(.defaultLow, for: .horizontal)
        // Set before its first measure: a row's width is read from it.
        if let segmentWidth {
            for i in 0..<c.segmentCount {
                c.setWidth(segmentWidth, forSegment: i)
            }
        }
        return c
    }

    func updateNSView(_ c: NSSegmentedControl, context: Context) {
        if c.segmentCount != items.count {
            c.segmentCount = items.count
        }
        for (i, item) in items.enumerated() {
            if let segmentWidth, c.width(forSegment: i) != segmentWidth {
                c.setWidth(segmentWidth, forSegment: i)
            }
            if images.indices.contains(i) {
                if c.toolTip(forSegment: i) != item.label {
                    c.setLabel("", forSegment: i)
                    c.setImage(images[i], forSegment: i)
                    c.setToolTip(item.label, forSegment: i)
                }
            } else if symbols.indices.contains(i) {
                if c.toolTip(forSegment: i) != item.label {
                    c.setLabel("", forSegment: i)
                    c.setImage(NSImage(systemSymbolName: symbols[i],
                                       accessibilityDescription: item.label),
                               forSegment: i)
                    c.setToolTip(item.label, forSegment: i)
                }
            } else {
                if c.label(forSegment: i) != item.label {
                    c.setLabel(item.label, forSegment: i)
                }

                let tip = tips.indices.contains(i) ? tips[i] : nil
                if c.toolTip(forSegment: i) != tip {
                    c.setToolTip(tip, forSegment: i)
                }
            }
        }
        let sel = selection.flatMap { s in items.firstIndex { $0.tag == s } }
        c.selectedSegment = sel ?? -1
        let tags = items.map(\.tag)
        let binding = $selection
        context.coordinator.pick = { i in
            if tags.indices.contains(i) { binding.wrappedValue = tags[i] }
        }
        c.isEnabled = context.environment.isEnabled
        // The width the labels need, equal segments: the shared width is
        // the widest of these. A compact one reports none: its row does.
        let need = ceil(c.intrinsicContentSize.width)
        if !compact, need > width {
            let shared = $width
            DispatchQueue.main.async {
                if need > shared.wrappedValue { shared.wrappedValue = need }
            }
        }
    }

    func sizeThatFits(_ proposal: ProposedViewSize, nsView c: NSSegmentedControl,
                      context: Context) -> CGSize? {
        let own = c.intrinsicContentSize
        // Its segments' widths, not its intrinsic size: AppKit's ignores
        // a width set on a segment (measured: 227 for three of 42).
        if let segmentWidth {
            return CGSize(width: segmentWidth * CGFloat(items.count) + 2,
                          height: own.height)
        }
        return CGSize(width: max(width, ceil(own.width)), height: own.height)
    }
}

/// A pop-up selector that fills the width it is given: items by tag (nil
/// for a separator), `selection` the tag shown.
///
/// Its menu is built again only when its items change, never while it is
/// open, and each item reports ITSELF when picked. It had been made anew
/// at every update of the view: the first click on it takes the keyboard
/// from the prompt, which updates the card while the menu opens, so the
/// pick landed in a menu no longer the button's, and the action read the
/// new menu's selection -- the model before -- and wrote it back. The
/// second try found nothing to update and took.
struct FilledPopUp: NSViewRepresentable {
    let items: [(tag: String?, label: String)]
    @Binding var selection: String
    let width: CGFloat

    func makeCoordinator() -> Coordinator { Coordinator() }

    @MainActor
    final class Coordinator: NSObject, NSMenuDelegate {
        var pick: (String) -> Void = { _ in }
        /// The binding's item selected again (after a pick it did not
        /// take: an action item, Add Model…).
        var reselect: () -> Void = {}
        /// The items the menu was built from.
        var built: [(tag: String?, label: String)]? = nil
        var open = false
        /// An update that came while the menu was open, applied as it
        /// closes.
        var pending: (() -> Void)? = nil

        @objc func picked(_ item: NSMenuItem) {
            if let tag = item.representedObject as? String { pick(tag) }
            DispatchQueue.main.async { [weak self] in self?.reselect() }
        }

        func menuWillOpen(_ menu: NSMenu) { open = true }
        func menuDidClose(_ menu: NSMenu) {
            open = false
            // After the pick's action has run.
            DispatchQueue.main.async { [weak self] in
                guard let self, !self.open else { return }
                let p = self.pending
                self.pending = nil
                p?()
            }
        }
    }

    func makeNSView(context: Context) -> NSPopUpButton {
        let b = NSPopUpButton(frame: .zero, pullsDown: false)
        b.setContentHuggingPriority(.defaultLow, for: .horizontal)
        capsuleShaped(b)
        return b
    }

    func updateNSView(_ b: NSPopUpButton, context: Context) {
        let c = context.coordinator
        let binding = $selection
        c.pick = { binding.wrappedValue = $0 }
        c.reselect = { [weak b] in
            guard let b, let menu = b.menu else { return }
            let selection = binding.wrappedValue
            if let i = menu.items.firstIndex(where: {
                ($0.representedObject as? String) == selection
            }), b.indexOfSelectedItem != i {
                b.selectItem(at: i)
            }
        }
        b.isEnabled = context.environment.isEnabled
        let items = self.items
        let apply = { [weak b, weak c] in
            guard let b, let c else { return }
            let same = c.built.map { old in
                old.count == items.count
                    && zip(old, items).allSatisfy {
                        $0.tag == $1.tag && $0.label == $1.label
                    }
            } ?? false
            if !same {
                let menu = NSMenu()
                menu.delegate = c
                for item in items {
                    if let tag = item.tag {
                        let mi = NSMenuItem(title: item.label,
                                            action: #selector(
                                                Coordinator.picked(_:)),
                                            keyEquivalent: "")
                        mi.target = c
                        mi.representedObject = tag
                        menu.addItem(mi)
                    } else {
                        menu.addItem(.separator())
                    }
                }
                b.menu = menu
                c.built = items
            }
            // The binding as it is then: a pick made while the menu was
            // open has written it.
            let selection = binding.wrappedValue
            if let menu = b.menu,
               let i = menu.items.firstIndex(where: {
                   ($0.representedObject as? String) == selection
               }),
               b.indexOfSelectedItem != i {
                b.selectItem(at: i)
            }
        }
        if c.open {
            c.pending = apply
        } else {
            apply()
        }
    }

    func sizeThatFits(_ proposal: ProposedViewSize, nsView b: NSPopUpButton,
                      context: Context) -> CGSize? {
        let own = b.intrinsicContentSize
        return CGSize(width: max(width, ceil(own.width)), height: own.height)
    }
}
