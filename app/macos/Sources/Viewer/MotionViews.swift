import AVKit
import QuartzCore
import SwiftUI

/// A video's live preview: the TAE's decode of the WHOLE clip at one
/// step of the denoise, looped at its rate until the next step replaces
/// it -- the motion is what a clip's preview is for.
struct PreviewClip {
    var frames: [CGImage]
    var fps: Double
    /// The step it shows; a new step is a new clip.
    var step: Int
    /// A regenerated clip's draft, decoded (DESIGN §4q): what the low
    /// resolution pass made, shown while the high resolution one runs.
    var draft = false
}

/// Plays a PreviewClip by Core Animation: the frames are the keyframes of
/// one discrete `contents` animation that repeats, so nothing runs per
/// frame on the main thread. A new clip replaces the animation.
struct ClipView: NSViewRepresentable {
    let clip: PreviewClip
    /// Filling its frame, cut, on no ground (Gen's tile); else fitted on
    /// black (the stage).
    var fill = false

    final class Coordinator {
        var step = -1
        var count = 0
        var draft = false
    }

    func makeCoordinator() -> Coordinator { Coordinator() }

    func makeNSView(context: Context) -> NSView {
        let v = NSView()
        v.wantsLayer = true
        let layer = CALayer()
        layer.contentsGravity = fill ? .resizeAspectFill : .resizeAspect
        layer.backgroundColor = fill ? nil : NSColor.black.cgColor
        layer.masksToBounds = fill
        v.layer = layer
        return v
    }

    func updateNSView(_ v: NSView, context: Context) {
        guard let layer = v.layer, !clip.frames.isEmpty,
              context.coordinator.step != clip.step
                || context.coordinator.count != clip.frames.count
                || context.coordinator.draft != clip.draft
        else { return }
        context.coordinator.step = clip.step
        context.coordinator.count = clip.frames.count
        context.coordinator.draft = clip.draft
        layer.removeAnimation(forKey: "clip")
        // Underneath, when the animation is not running: the last frame.
        layer.contents = clip.frames.last
        guard clip.frames.count > 1 else { return }
        let n = clip.frames.count
        let a = CAKeyframeAnimation(keyPath: "contents")
        a.values = clip.frames
        a.calculationMode = .discrete
        // Discrete: one more key time than values, from 0 to 1.
        a.keyTimes = (0...n).map { NSNumber(value: Double($0) / Double(n)) }
        a.duration = Double(n) / max(1, clip.fps)
        a.repeatCount = .infinity
        a.isRemovedOnCompletion = false
        layer.add(a, forKey: "clip")
    }
}

/// A finished clip on the stage: AVKit's player -- its controls floating
/// over the picture as in QuickTime Player (play, the scrubber, volume,
/// full screen) where `controls` asks for them; the stage's transport is
/// its own, under the picture (StageTransport). It starts by itself only
/// where `autoplay` asks, as it first shows that asset (`identity`) --
/// with its sound: the soundtrack was made with the picture -- and stops
/// on the last frame; `loops` plays it again and again. Made again for
/// the same asset (its file changed, a canvas, a length) it stays where
/// it was, playing or paused; a player made anew (the stage made again)
/// takes no play asked of the one before. It says which frame it shows
/// (`onFrame`, by `rate`) as it plays and as it is scrubbed, and goes to a
/// frame exactly when asked (`seek`: the Trim panel's jumps).
///
/// A clip with a LOOK (its adjustment and crop keyframes) is drawn with
/// it, frame by frame, at each frame's own values: a Core Image video
/// composition that asks `look` for every frame. A changed look draws
/// the frame on screen again, paused or playing.
struct VideoPlayerView: NSViewRepresentable {
    let url: URL
    var loops = false
    /// Starts by itself as it first shows `identity` (DESIGN §10a): only
    /// what the stage asks to play -- a generated clip landing, an asset
    /// previewed -- and once: the ask used up as it is seen (`onAutoplay`).
    var autoplay = false
    /// What it shows (the stage's asset): made again for the same one it
    /// stays where it was, playing or paused, whatever its file.
    var identity: String? = nil
    /// Its sound off as it starts (a generated clip played by itself,
    /// Settings say so); the player's own volume turns it on.
    var muted = false
    /// The player last attached (the snapshot summary's `videoMuted=`).
    @MainActor static weak var shownPlayer: AVPlayer?
    /// VALTZ_SNAPSHOT_REDRAW_PLAYING=1: a stack's plan swapped while it
    /// plays sets its composition again, as before 2026-11-07 -- the A of
    /// an A/B of the picture that stood still under its sound.
    static let redrawPlaying = ProcessInfo.processInfo
        .environment["VALTZ_SNAPSHOT_REDRAW_PLAYING"] == "1"
    var rate = FrameRate.fallback
    var command: VideoCommand? = nil
    /// Drawn on every frame; a change draws the frame on screen again.
    var look: ClipLook? = nil
    /// A clip with a stack: played as its composition, drawn by the core.
    var stack: StackPlayback? = nil
    /// A sound's picture (its waveform), over the player's empty frame.
    var artwork: CGImage? = nil
    /// AVKit's own controls over the picture. The stage asks for none: its
    /// floating bar came and went unsteadily and lay over the picture, so
    /// the stage's transport is a row under it (StageTransport).
    var controls = true
    var core: CoreService? = nil
    var onFrame: (Int) -> Void = { _ in }
    /// Its last frame, once known: what Grab Frame goes no further than.
    var onLastFrame: (Int) -> Void = { _ in }
    var onRate: (Float) -> Void = { _ in }
    /// Its sound off or on, as the player has it (a clip started muted,
    /// the transport's mute).
    var onMuted: (Bool) -> Void = { _ in }
    /// A cued start's host time (VideoCommand.cued), seconds of the host
    /// clock: where a voice-over's take is lined up with the picture.
    var onCue: (Double) -> Void = { _ in }
    /// `autoplay` seen -- played as it first showed `identity`, or shown
    /// already: asked no more.
    var onAutoplay: () -> Void = {}
    /// Taken out of the window (the Log, the Atlas, the Prompt Editor's
    /// stage in its place), showing `identity` at that frame: where a
    /// player made for it again is put, paused.
    var onGone: (String?, Int) -> Void = { _, _ in }
    /// The title bar's zoom asked so far (ClipZoomView); nil, no zoom:
    /// the Prompt Editor's small stage.
    var zoom: ZoomRequests? = nil
    /// The stage's card, grown with the zoom (ClipZoomView.growth).
    var growth: StageGrowth? = nil
    var onViewport: (CompareCanvas.Viewport) -> Void = { _ in }
    /// Where the zoomed clip lies (points from the player's top left);
    /// nil while it is fitted.
    var onShown: (CGRect?) -> Void = { _ in }

    /// What the composition draws with: read on AVFoundation's thread.
    final class LookBox: @unchecked Sendable {
        private let lock = NSLock()
        private var look: ClipLook?
        private var core: CoreService?

        func set(_ look: ClipLook?, _ core: CoreService?) {
            lock.withLock {
                self.look = look
                self.core = core
            }
        }

        func render(_ image: CIImage, at time: CMTime) -> CIImage {
            let (look, core) = lock.withLock { (self.look, self.core) }
            guard let look, let core, !look.isIdentity else { return image }
            return look.apply(image, frame: look.rate.frame(at: time.seconds),
                              core: core)
        }
    }

    @MainActor
    final class Coordinator {
        var url: URL?
        /// What it shows (VideoPlayerView.identity).
        var identity: String?
        var loops = false
        var commandToken: Int?
        /// The command waiting as it was made: asked of the player before
        /// it, so its play is not this one's (only where it puts it).
        var bornCommand: Int?
        var onGone: (String?, Int) -> Void = { _, _ in }
        var player: AVPlayer?
        var rateObservation: NSKeyValueObservation?
        var onRate: (Float) -> Void = { _ in }
        var muteObservation: NSKeyValueObservation?
        var onMuted: (Bool) -> Void = { _ in }
        var onCue: (Double) -> Void = { _ in }
        var ended: NSObjectProtocol?
        var timeObserver: Any?
        var onFrame: (Int) -> Void = { _ in }
        var onLastFrame: (Int) -> Void = { _ in }
        var lastFrame = -1
        /// The clip's last frame, from its PICTURE's length (a soundtrack
        /// may run longer); nil until the track has been read. The
        /// timeline ends where that frame ENDS, and a time there shows no
        /// frame at all -- a composition draws it black -- so the player
        /// is kept on the frames that exist.
        var lastIndex: Int?
        var rate = FrameRate.fallback
        let box = LookBox()
        var look: ClipLook?
        var lookKnown = false
        var hasLook = false
        var composing = false
        var recomposeAgain = false
        /// The stack on show: what its composition is made of, and the
        /// plan its frames are drawn with.
        var stackShape: Int?
        /// Its shape but the sound's volumes, and each sound's track: a
        /// gain changed alone is laid on the item (its audio mix).
        var stackSoundless: Int?
        var audioTracks: [Int: CMPersistentTrackID] = [:]
        var stackPlan: UInt64 = 0
        let stackBox = StackBox()
        /// The stack on show, and the view it plays in: its frames are
        /// drawn at the stage's pixels, again when the stage resizes.
        var stack: StackPlayback?
        weak var view: AVPlayerView?
        var resized: NSObjectProtocol?
        var resizeTask: Task<Void, Never>?
        /// The clip zoomed (none on the small stage), and the requests
        /// it has seen.
        var zoomView: ClipZoomView?
        var zoomSeen: ZoomRequests?

        /// The stage's size in pixels -- zoomed, the clip's on screen;
        /// nil before it has one.
        var room: CGSize? {
            guard let v = view, v.bounds.width > 0 else { return nil }
            let scale = v.window?.backingScaleFactor
                ?? NSScreen.main?.backingScaleFactor ?? 2
            let size = zoomView?.zoomedSize ?? v.bounds.size
            return CGSize(width: size.width * scale,
                          height: size.height * scale)
        }

        var moveRelay: Any?

        /// AVKit's views over the clip take the pointer's moves and keep
        /// them, so SwiftUI around the player never heard the pointer come
        /// in. The stage's drag band stayed as it last heard -- armed, the
        /// open hand, the card lifted -- and SwiftUI went on handing presses
        /// over the clip to the band: the player's controls took no click,
        /// only a drag of the clip. Each move over the player is told to
        /// the window's SwiftUI too, as the canvas's are (its mouseMoved
        /// calls super).
        func relayMoves(_ v: AVPlayerView) {
            guard moveRelay == nil else { return }
            moveRelay = NSEvent.addLocalMonitorForEvents(
                matching: .mouseMoved, handler: { [weak v] e in
                    MainActor.assumeIsolated {
                        guard let v, let w = v.window, e.window === w,
                              let host = w.contentView, host !== v,
                              v.bounds.contains(v.convert(e.locationInWindow,
                                                          from: nil))
                        else { return }
                        host.mouseMoved(with: e)
                    }
                    return e
                })
        }

        /// Watched once: the stage resized, its frames drawn at the new
        /// size (a quarter second after the last change).
        func watchResize(_ v: AVPlayerView) {
            view = v
            guard resized == nil else { return }
            v.postsFrameChangedNotifications = true
            resized = NotificationCenter.default.addObserver(
                forName: NSView.frameDidChangeNotification, object: v,
                queue: .main
            ) { [weak self] _ in
                MainActor.assumeIsolated {
                    self?.refitStack()
                }
            }
        }

        /// The stack's frames drawn again at the size shown, a quarter
        /// second after the last change (the stage resized, the clip
        /// zoomed).
        func refitStack() {
            resizeTask?.cancel()
            resizeTask = Task { @MainActor [weak self] in
                try? await Task.sleep(for: .milliseconds(250))
                guard !Task.isCancelled else { return }
                self?.fitStack()
            }
        }

        /// The title bar's requests made since the last: each once.
        func applyZoom(_ z: ZoomRequests) {
            guard let zv = zoomView else { return }
            let seen = zoomSeen ?? z
            zoomSeen = z
            if z.fit != seen.fit { zv.fitNow() }
            if z.actual != seen.actual { zv.actualSize() }
            if z.zoomIn != seen.zoomIn { zv.zoom(by: 1.5) }
            if z.zoomOut != seen.zoomOut { zv.zoom(by: 1 / 1.5) }
            if z.unfit != seen.unfit { zv.stopFitting() }
        }

        /// The stack's frames drawn at the stage's pixels: a copy of the
        /// composition at the new size, when it changed by more than a
        /// little (drawn at once, paused or playing).
        func fitStack() {
            guard let stack, let item = player?.currentItem,
                  let vc = item.videoComposition,
                  let cls = vc.customVideoCompositorClass,
                  cls is StackCompositor.Type
            else { return }
            let want = StackCompositor.renderSize(stack, room: room)
            let have = vc.renderSize
            guard abs(want.width - have.width) > have.width * 0.08,
                  let comp = vc.mutableCopy() as? AVMutableVideoComposition
            else { return }
            comp.renderSize = want
            item.videoComposition = comp
        }

        /// The frame on screen drawn again with the new plan: a fresh copy
        /// of the composition is drawn at once, paused or playing.
        func redrawStack() {
            guard let item = player?.currentItem,
                  let comp = item.videoComposition?.mutableCopy()
                      as? AVVideoComposition else { return }
            item.videoComposition = comp
        }

        /// The item through a FRESH composition of the look. The box
        /// alone reaches only frames drawn from now on: a paused player
        /// keeps the frame it has (a seek to where it already is draws
        /// nothing), and adjusting is done paused. A new composition is
        /// drawn at once, paused or playing. One at a time; changes that
        /// land meanwhile make one more, so a slider drag shows its newest
        /// value without a queue of stale ones.
        func recompose() {
            guard hasLook, let item = player?.currentItem else { return }
            if composing {
                recomposeAgain = true
                return
            }
            composing = true
            let box = box
            Task { @MainActor [weak self] in
                let comp = await VideoPlayerView.composition(item.asset, box)
                guard let self else { return }
                self.composing = false
                if let comp, self.player?.currentItem === item {
                    item.videoComposition = comp
                }
                if self.recomposeAgain {
                    self.recomposeAgain = false
                    self.recompose()
                }
            }
        }

        /// Frame `n`, held to the clip's frames.
        func clamp(_ n: Int) -> Int { max(0, min(n, lastIndex ?? n)) }

        /// When frame `n` starts.
        func start(of n: Int) -> CMTime {
            let t = rate.time(of: n)
            return CMTime(value: t.value, timescale: t.timescale)
        }

        /// Play pressed while it rests at the end (`at`: where it was when
        /// it started) -- the floating controls' button as well as the
        /// Trim panel's: from the start again. The floating button plays
        /// the player directly, so from where it rested it played the
        /// last frame's sliver and stopped again.
        func startOverIfAtEnd(_ at: CMTime) {
            guard let p = player, let last = lastIndex, at.isNumeric,
                  rate.frame(at: at.seconds) >= last else { return }
            p.seek(to: .zero, toleranceBefore: .zero, toleranceAfter: .zero)
            p.play()
        }

        /// Frame `n`, exactly, said once there: a player just made for a
        /// new stack sits at 0:00, and a seek there moves no clock -- its
        /// time observer stayed silent, and the panel kept the old time.
        func seek(to n: Int) {
            player?.seek(to: start(of: n), toleranceBefore: .zero,
                         toleranceAfter: .zero) { [weak self] done in
                guard done else { return }
                Task { @MainActor [weak self] in
                    guard let self, self.lastFrame != n else { return }
                    self.lastFrame = n
                    self.onFrame(n)
                }
            }
        }

        /// On the last frame, exactly (not after it).
        func restOnLast() {
            guard let p = player, let last = lastIndex else { return }
            p.seek(to: start(of: last), toleranceBefore: .zero,
                   toleranceAfter: .zero)
        }

        /// A step's sound, apart from the player.
        let scrubber = AudioScrubber()

        /// A start waiting for its player to be ready.
        private var cueing: Task<Void, Never>?

        /// Prerolled and started once `p` can be: before it is ready a
        /// start on the host's clock RAISES, which ends the app. Five
        /// seconds at most; another command lets it go.
        func cueWhenReady(_ p: AVPlayer, _ r: Float) {
            dropCue()
            cueing = Task { @MainActor [weak self, weak p] in
                for _ in 0..<500 where p?.status == .unknown {
                    try? await Task.sleep(for: .milliseconds(10))
                    if Task.isCancelled { return }
                }
                guard let self, let p, self.player === p,
                      p.status == .readyToPlay else { return }
                // Broken off by a seek or not, it starts.
                _ = await p.preroll(atRate: r)
                guard !Task.isCancelled, self.player === p
                else { return }
                self.startCued(r)
            }
        }

        func dropCue() {
            cueing?.cancel()
            cueing = nil
        }

        /// At rate `r` from a tenth of a second ahead on the host's clock
        /// -- AVFoundation keeps to it -- the time said (onCue).
        func startCued(_ r: Float) {
            guard let p = player, p.status == .readyToPlay else { return }
            let at = CMTimeAdd(CMClockGetTime(CMClockGetHostTimeClock()),
                               CMTime(value: 1, timescale: 10))
            p.setRate(r, time: .invalid, atHostTime: at)
            onCue(at.seconds)
        }

        func stop() {
            dropCue()
            scrubber.stop()
            stackBox.set(clock: nil)
            player?.pause()
            if let ended { NotificationCenter.default.removeObserver(ended) }
            if let timeObserver { player?.removeTimeObserver(timeObserver) }
            rateObservation?.invalidate()
            rateObservation = nil
            muteObservation?.invalidate()
            muteObservation = nil
            ended = nil
            timeObserver = nil
            player = nil
            zoomView?.player = nil
        }
    }

    func makeCoordinator() -> Coordinator {
        let c = Coordinator()
        // Asked before this player: not for it.
        c.zoomSeen = zoom
        c.bornCommand = command?.token
        return c
    }

    /// AVKit's floating bar keeps its GLASS when the controls are taken
    /// off while it shows -- the pointer over the clip as the timeline
    /// opens, a project opened into its timeline: its controls go, its
    /// platter stays on the picture, an empty glass bar. Neither the
    /// player handed back, nor a round trip through .inline or .minimal
    /// (a 10-point speck of glass stayed), nor a layout pass clears it.
    /// So the glass under the player is hidden while the style is .none
    /// and shown again for .floating, whose bar AVKit builds on the same
    /// platter. Found by type: the public glass views, or a class named
    /// for glass; one AVKit names otherwise is left as it is.
    static func strayGlass(in v: AVPlayerView, hidden: Bool) {
        var queue: [NSView] = [v]
        while let u = queue.popLast() {
            if u is NSGlassEffectContainerView || u is NSGlassEffectView
                || String(describing: type(of: u)).contains("Glass") {
                if u.isHidden != hidden { u.isHidden = hidden }
                continue
            }
            queue += u.subviews
        }
    }

    func makeNSView(context: Context) -> AVPlayerView {
        let v = AVPlayerView()
        // Never shown, when not asked for: no bar, nor its glass, for a
        // moment.
        v.controlsStyle = controls ? .floating : .none
        v.showsFullScreenToggleButton = true
        v.videoGravity = .resizeAspect
        v.allowsVideoFrameAnalysis = false
        context.coordinator.relayMoves(v)
        // Over AVKit's picture, under its controls.
        if zoom != nil, let overlay = v.contentOverlayView {
            let zv = ClipZoomView(frame: overlay.bounds)
            zv.autoresizingMask = [.width, .height]
            overlay.addSubview(zv)
            context.coordinator.zoomView = zv
        }
        return v
    }

    func updateNSView(_ v: AVPlayerView, context: Context) {
        let c = context.coordinator
        let style: AVPlayerViewControlsStyle = controls ? .floating : .none
        if v.controlsStyle != style {
            v.controlsStyle = style
            Self.strayGlass(in: v, hidden: style == .none)
        }
        if let overlay = v.contentOverlayView {
            let iv = overlay.subviews.compactMap { $0 as? NSImageView }.first
                ?? {
                    let iv = NSImageView(frame: overlay.bounds)
                    iv.autoresizingMask = [.width, .height]
                    iv.imageScaling = .scaleProportionallyUpOrDown
                    // Artwork only: an image view registers for drops
                    // (refusing them, not editable), and AppKit hands a
                    // drag to it, in front of the stage's -- a file
                    // dropped on a clip was lost.
                    iv.unregisterDraggedTypes()
                    // Under the zoomed clip.
                    overlay.addSubview(iv, positioned: .below, relativeTo: nil)
                    return iv
                }()
            iv.image = artwork.map { NSImage(cgImage: $0, size: .zero) }
        }
        if let zv = c.zoomView {
            zv.onViewport = { vp in
                DispatchQueue.main.async { onViewport(vp) }
            }
            zv.onShown = { [weak c] r in
                c?.refitStack()
                DispatchQueue.main.async { onShown(r) }
            }
            zv.growth = growth
            if let zoom { c.applyZoom(zoom) }
        }
        c.loops = loops
        c.onFrame = onFrame
        c.onLastFrame = onLastFrame
        c.onRate = onRate
        c.onMuted = onMuted
        c.onCue = onCue
        c.onGone = onGone
        // Another asset in this player, or a player made anew: what the
        // stage asked of it -- to play -- is for now, and used up as seen.
        let fresh = c.identity != identity
        if fresh, autoplay {
            // A player of its own, from its start -- its file may be the
            // one here (a timeline's clip previewed), which is otherwise
            // kept where it is (an edited copy made of the clip shown).
            c.url = nil
        }
        defer {
            c.identity = identity
            if autoplay {
                // Not inside SwiftUI's update.
                let done = onAutoplay
                DispatchQueue.main.async { done() }
            }
        }
        defer { applyCommand(c) }
        let lookChanged = !c.lookKnown || c.look != look
        if lookChanged {
            c.look = look
            c.lookKnown = true
            c.hasLook = look != nil
            c.box.set(look, core)
        }
        // A clip with a STACK -- its layers, a canvas, a timeline of its
        // own -- plays as a composition of its clips, every frame drawn
        // by the core (StackCompositor).
        c.watchResize(v)
        c.stack = stack
        if let stack {
            c.zoomView?.pixels = stack.soundOnly ? nil
                : CGSize(width: stack.width, height: stack.height)
            if c.stackShape == stack.shape && c.url == url {
                if c.stackPlan != stack.plan {
                    c.stackPlan = stack.plan
                    c.stackBox.set(core: core, plan: stack.plan,
                                   rate: stack.rate)
                    // Paused, the frame shown is drawn again with it.
                    // Playing, the frames drawn from now on take it: a
                    // composition set on a playing item restarts its
                    // video -- every step of an agent at work made a
                    // plan, and the picture stood still while the sound
                    // played on.
                    if (c.player?.rate ?? 0) == 0
                        || Self.redrawPlaying {
                        c.redrawStack()
                    }
                }
                return
            }
            // Its sound's volumes alone changed (a gain, live): new ramps
            // on the playing item -- the player kept, playing on.
            if c.url == url, c.stackSoundless == stack.soundlessShape,
               let item = c.player?.currentItem, stack.mix == nil {
                item.audioMix = StackCompositor.audioMix(
                    stack, tracks: c.audioTracks)
                c.stackShape = stack.shape
                StackStats.relaid += 1
                if c.stackPlan != stack.plan {
                    c.stackPlan = stack.plan
                    c.stackBox.set(core: core, plan: stack.plan,
                                   rate: stack.rate)
                }
                return
            }
            // The same clip made again (a canvas, a length) -- or the same
            // asset's file another: it stays where it was, playing or
            // paused.
            let same = c.url == url
                || (identity != nil && c.identity == identity)
            let resume = same ? c.player?.currentTime() : nil
            let playing = (c.player?.rate ?? 0) != 0
            // Muted it stays so (a generated clip started muted).
            let wasMuted = c.player?.isMuted ?? false
            StackStats.rebuilds += 1
            c.stop()
            c.url = url
            c.stackShape = stack.shape
            c.stackSoundless = stack.soundlessShape
            c.audioTracks = [:]
            c.stackPlan = stack.plan
            c.stackBox.set(core: core, plan: stack.plan, rate: stack.rate)
            c.hasLook = false
            c.rate = stack.rate
            let box = c.stackBox
            box.resetCounts()
            StackBox.shown = box
            let autoplay = (autoplay && fresh) || (resume != nil && playing)
            let room = c.room
            Task { @MainActor [weak c] in
                guard let made = await StackCompositor.item(stack, box,
                                                            room: room),
                      let c, c.stackShape == stack.shape else { return }
                c.audioTracks = made.audioTracks
                let item = made.item
                attach(item, to: v, c, rate: stack.rate, autoplay: autoplay,
                       muted: resume == nil ? muted : wasMuted,
                       lastIndex: max(0, stack.frames - 1), at: resume)
                StackStats.attachedAt = CACurrentMediaTime()
                // A request that came with the new stack -- the player
                // was being made: it goes to the new one, not lost.
                applyCommand(c)
            }
            return
        }
        var resume: CMTime?
        var playing = false
        let wasMuted = c.player?.isMuted ?? false
        // The same file counted at another rate -- a sound's milliseconds,
        // known only once its asset is: its frames reported again at
        // that rate, from where it is.
        if c.stackShape == nil, c.url == url, c.rate != rate {
            resume = c.player?.currentTime()
            playing = (c.player?.rate ?? 0) != 0
            c.url = nil
        }
        if c.stackShape != nil {
            // Its stack gone: the clip alone again, where it was.
            if c.url == url {
                resume = c.player?.currentTime()
                playing = (c.player?.rate ?? 0) != 0
            }
            c.stackShape = nil
            c.stackSoundless = nil
            c.url = nil
        }
        guard c.url != url else {
            if lookChanged { c.recompose() }
            return
        }
        // The same asset's file another: where it was, playing or paused.
        if resume == nil, identity != nil, c.identity == identity,
           let p = c.player {
            resume = p.currentTime()
            playing = p.rate != 0
        }
        c.stop()
        c.url = url
        let item = AVPlayerItem(asset: AVURLAsset(url: url))
        c.lastIndex = nil
        attach(item, to: v, c, rate: rate,
               autoplay: (autoplay && fresh) || (resume != nil && playing),
               muted: resume == nil ? muted : wasMuted, lastIndex: nil,
               at: resume)
        // Every frame through the look (Core Image).
        c.recompose()
    }

    /// The player for `item`, on `v`: its end, its frame and its rate
    /// reported, playing if asked. `lastIndex`: its last frame, when it
    /// is known (else read from the item's picture).
    private func attach(_ item: AVPlayerItem, to v: AVPlayerView,
                        _ c: Coordinator, rate: FrameRate, autoplay: Bool,
                        muted: Bool = false,
                        lastIndex: Int?, at resume: CMTime? = nil) {
        let asset = item.asset
        let player = AVPlayer(playerItem: item)
        player.actionAtItemEnd = .pause
        c.player = player
        c.zoomView?.player = player
        // Where the sound is: a stack's late frames are skipped by it.
        c.stackBox.set(clock: item.timebase)
        let rate = rate
        c.rate = rate
        c.lastIndex = nil
        // Its frames: the last is the one that starts before the picture
        // ends. Playback ends with the picture, too.
        if let known = lastIndex {
            // A stack's timeline: as long as it was made.
            c.lastIndex = known
            c.onLastFrame(known)
            item.forwardPlaybackEndTime = c.start(of: known + 1)
        } else { Task { @MainActor [weak c] in
            // A sound has no picture: its own track ends it.
            let picture = try? await asset.loadTracks(withMediaType: .video)
                .first
            let sound = picture == nil
                ? try? await asset.loadTracks(withMediaType: .audio).first
                : nil
            guard let track = picture ?? sound,
                  let range = try? await track.load(.timeRange),
                  range.end.isNumeric,
                  let c, c.player?.currentItem === item else { return }
            var last = max(0, rate.frame(
                at: range.end.seconds - 0.5 / rate.fps))
            // A picture's last frame by its own time, where the file
            // says it: a track a little longer than its frames held the
            // playhead on one that does not exist -- shown as the last,
            // grabbed as nothing.
            if let picture,
               (try? await picture.load(.canProvideSampleCursors)) == true,
               let cursor = picture.makeSampleCursor(
                   presentationTimeStamp: range.end) {
                let at = CMTimeSubtract(cursor.presentationTimeStamp,
                                        range.start).seconds
                if at.isFinite {
                    last = min(last, max(0, Int((at * rate.fps).rounded())))
                }
            }
            c.lastIndex = last
            c.onLastFrame(last)
            item.forwardPlaybackEndTime = range.end
            // Its frame upright, in pixels: what 1:1 is. A sound has
            // none to zoom.
            var pixels: CGSize?
            if let picture,
               let shape = try? await picture.load(.naturalSize,
                                                   .preferredTransform) {
                let r = CGRect(origin: .zero, size: shape.0)
                    .applying(shape.1)
                pixels = CGSize(width: abs(r.width), height: abs(r.height))
            }
            guard c.player?.currentItem === item else { return }
            c.zoomView?.pixels = pixels
        } }
        // At the end: again from the start while looping; otherwise it
        // rests on the last frame, and play starts it over.
        c.ended = NotificationCenter.default.addObserver(
            forName: AVPlayerItem.didPlayToEndTimeNotification,
            object: player.currentItem, queue: .main
        ) { [weak c] _ in
            MainActor.assumeIsolated {
                guard let c, let p = c.player else { return }
                if c.loops {
                    p.seek(to: .zero)
                    p.play()
                } else {
                    c.restOnLast()
                }
            }
        }
        // Which frame shows, twice a frame while it plays, and whenever
        // the time jumps (a scrub, a seek). A paused time past the last
        // frame -- the scrubber's far end -- goes back onto it.
        // (At most 60 times a second: a sound counts milliseconds, and the
        // screen shows no more than that.)
        let every = CMTimeMaximum(
            CMTime(value: Int64(rate.den), timescale: Int32(rate.num * 2)),
            CMTime(value: 1, timescale: 60))
        c.lastFrame = -1
        c.timeObserver = player.addPeriodicTimeObserver(
            forInterval: every, queue: .main
        ) { [weak c] t in
            MainActor.assumeIsolated {
                guard let c, t.isNumeric else { return }
                let n = rate.frame(at: t.seconds)
                if let last = c.lastIndex, n > last, c.player?.rate == 0 {
                    c.restOnLast()
                }
                let shown = c.clamp(n)
                if shown != c.lastFrame {
                    c.lastFrame = shown
                    c.onFrame(shown)
                }
            }
        }
        // Its rate, for the transport's pressed-in button -- and, played
        // from a stop at the end, from the start again.
        c.rateObservation = player.observe(\.rate,
                                           options: [.initial, .old, .new]) {
            [weak c] p, change in
            let rate = p.rate
            let started = (change.oldValue ?? 0) == 0 && rate > 0
            let at = p.currentTime()
            DispatchQueue.main.async {
                MainActor.assumeIsolated {
                    if started { c?.startOverIfAtEnd(at) }
                    c?.onRate(rate)
                }
            }
        }
        v.player = player
        if let resume {
            player.seek(to: resume, toleranceBefore: .zero,
                        toleranceAfter: .zero)
        }
        player.isMuted = muted
        // Its sound off or on, for the transport's mute button.
        c.muteObservation = player.observe(\.isMuted, options: [.initial]) {
            [weak c] p, _ in
            let muted = p.isMuted
            DispatchQueue.main.async {
                MainActor.assumeIsolated { c?.onMuted(muted) }
            }
        }
        Self.shownPlayer = player
        if autoplay { player.play() }
        if TimelineNSView.tracing {
            print("snapshot: player-attach autoplay=\(autoplay) "
                  + "muted=\(muted) resume=\(resume != nil)")
        }
    }

    /// Every frame of `asset` through `box`'s look.
    static func composition(_ asset: AVAsset,
                            _ box: LookBox) async -> AVVideoComposition? {
        // No picture, no composition: AVFoundation answers a sound's with
        // neither one nor an error, which traps.
        guard (try? await asset.loadTracks(withMediaType: .video).first)
                != nil else { return nil }
        return try? await AVVideoComposition(applyingFiltersTo: asset) { p in
            AVCIImageFilteringResult(
                resultImage: box.render(p.sourceImage, at: p.compositionTime))
        }
    }

    /// Frame `frame` of `url` as the player draws it with `look` (a dev
    /// and snapshot aid: the same composition, through an image
    /// generator).
    static func frame(_ url: URL, _ frame: Int, look: ClipLook,
                      core: CoreService) async -> CGImage? {
        let asset = AVURLAsset(url: url)
        let box = LookBox()
        box.set(look, core)
        guard let comp = await composition(asset, box) else { return nil }
        let gen = AVAssetImageGenerator(asset: asset)
        gen.videoComposition = comp
        gen.requestedTimeToleranceBefore = .zero
        gen.requestedTimeToleranceAfter = .zero
        let t = look.rate.time(of: frame)
        return try? await gen.image(
            at: CMTime(value: t.value, timescale: t.timescale)).image
    }

    /// A new request: a frame exactly, paused; a rate (a backward or fast
    /// one only as far as the clip can play it); a step.
    private func applyCommand(_ c: Coordinator) {
        guard let command, command.token != c.commandToken,
              let p = c.player, let item = p.currentItem else {
            return
        }
        c.commandToken = command.token
        // Asked of the player before this one (the stage made again: the
        // Log left, the Prompt Editor opened): where it put the clip is
        // taken, never its play -- a play pressed long before started the
        // clip again as the editor came back.
        if command.token == c.bornCommand {
            switch command.kind {
            case .seek(let n), .place(let n), .scrubbed(let n, _):
                p.pause()
                c.seek(to: c.clamp(n))
            case .mute(let on):
                p.isMuted = on
            case .play, .step, .cued:
                break
            }
            return
        }
        if case .mute = command.kind {} else { c.dropCue() }
        switch command.kind {
        case .seek(let n):
            p.pause()
            c.seek(to: c.clamp(n))
        case .place(let n):
            c.seek(to: c.clamp(n))
        case .mute(let on):
            p.isMuted = on
        case .cued(let asked, let muted):
            p.isMuted = muted
            p.pause()
            guard asked != 0 else { return }
            let r = Self.playable(asked, item)
            // A host time is the player's to keep only when it does not
            // wait to fill its buffers itself; prerolled first, so the
            // first frames are there when the moment comes.
            p.automaticallyWaitsToMinimizeStalling = false
            c.cueWhenReady(p, r)
        case .step(let n):
            // From the frame on screen, to one that exists: a step past
            // either end stays on it -- and its sound heard, a frame's (at
            // least 60 ms, to be heard at all), to find a place by ear.
            p.pause()
            let now = c.clamp(rate.frame(at: p.currentTime().seconds))
            let to = c.clamp(now + n)
            c.seek(to: to)
            c.scrubber.play(item, at: c.start(of: to),
                            seconds: max(1 / rate.fps, 0.06))
        case .scrubbed(let n, let resume):
            p.pause()
            let to = c.clamp(n)
            c.seek(to: to)
            // On from there -- not from an end it would play past: let go
            // there, it rests on it (playing on would start it over).
            let r = Self.playable(resume, item)
            if (r > 0 && to < (c.lastIndex ?? .max)) || (r < 0 && to > 0) {
                p.rate = r
            }
        case .play(let asked):
            let r = Self.playable(asked, item)
            // At an end, playing on starts from the other.
            if let last = c.lastIndex {
                let now = rate.frame(at: p.currentTime().seconds)
                if r > 0, now >= last {
                    p.seek(to: .zero, toleranceBefore: .zero,
                           toleranceAfter: .zero)
                } else if r < 0, now <= 0 {
                    c.restOnLast()
                }
            }
            p.rate = r
        }
    }

    /// A rate as far as the clip can play it: backward or fast ones only
    /// where its item can.
    private static func playable(_ r: Float, _ item: AVPlayerItem) -> Float {
        if r < -1 && !item.canPlayFastReverse {
            return item.canPlayReverse ? -1 : 0
        } else if r < 0 && !item.canPlayReverse {
            return 0
        } else if r > 1 && !item.canPlayFastForward {
            return 1
        }
        return r
    }

    static func dismantleNSView(_ v: AVPlayerView, coordinator: Coordinator) {
        let gone = coordinator.onGone
        let shown = (coordinator.identity, coordinator.lastFrame)
        if coordinator.player != nil, shown.1 >= 0 {
            DispatchQueue.main.async { gone(shown.0, shown.1) }
        }
        coordinator.stop()
        coordinator.zoomView?.onShown?(nil)
        if let m = coordinator.moveRelay {
            NSEvent.removeMonitor(m)
            coordinator.moveRelay = nil
        }
        if let r = coordinator.resized {
            NotificationCenter.default.removeObserver(r)
            coordinator.resized = nil
        }
        coordinator.resizeTask?.cancel()
        v.player = nil
    }
}

/// Dev and snapshot aid: the stack player made again (its item rebuilt:
/// stopped, laid out, attached, resumed) and when one was last attached.
@MainActor
enum StackStats {
    static var rebuilds = 0
    static var attachedAt: CFTimeInterval = 0
    /// A gain's new ramps laid on the playing item, the player kept.
    static var relaid = 0
}
