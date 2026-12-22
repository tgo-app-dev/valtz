import AVFoundation
import SwiftUI

/// The plan's chosen takes as ONE MOVIE (DESIGN §4aa): each where its
/// segment is, past its redone head, cut as the plan is put together --
/// composed by AVFoundation from the files, nothing written. Played by one
/// player, a segment's end runs into the next as it does in the saved
/// composition: the stage was given take after take, each a player made
/// and sought as the playhead crossed over, and stood still there
/// (2026-12-16). Takes alternate over two tracks, so the next is decoded
/// ahead; a segment with no take is black.
@MainActor @Observable
final class PlanReel {
    /// A segment's take: its file, and where it goes, in plan frames.
    struct Part: Equatable, Sendable {
        var url: URL
        var start: Int
        var end: Int
        var guide: Int
    }

    /// What it is made of.
    struct Cut: Equatable, Sendable {
        var parts: [Part]
        var width: Int
        var height: Int
        var fps: [Int]

        func time(_ frame: Int) -> CMTime {
            CMTime(value: CMTimeValue(frame * max(1, fps[1])),
                   timescale: CMTimeScale(max(1, fps[0])))
        }
    }

    @ObservationIgnored let player = AVPlayer()
    /// Composed, its player on it.
    private(set) var ready = false
    /// The last take's end, in seconds: past it there is nothing to show.
    private(set) var content: Double = 0
    @ObservationIgnored private(set) var cut: Cut?
    @ObservationIgnored private var building: Task<Void, Never>?
    @ObservationIgnored private var seeks = 0
    /// What was asked of it before it was ready.
    @ObservationIgnored private var asked: (frame: Int, rate: Float)?

    init() {
        player.actionAtItemEnd = .pause
        // The tracks are files here: nothing to wait for.
        player.automaticallyWaitsToMinimizeStalling = false
    }

    /// Made of `c`, unless it is already.
    func prepare(_ c: Cut) {
        guard c != cut else { return }
        cut = c
        ready = false
        building?.cancel()
        building = Task { [weak self] in
            let made = await Self.compose(c)
            guard let self, !Task.isCancelled, self.cut == c else { return }
            self.player.replaceCurrentItem(with: made.item)
            self.content = made.content
            self.ready = true
            if let a = self.asked {
                self.asked = nil
                self.go(to: a.frame, rate: a.rate)
            }
        }
    }

    /// At a frame of the plan, playing on from it at `rate` (0: still).
    func go(to frame: Int, rate: Float) {
        guard ready, let cut else {
            asked = (frame, rate)
            return
        }
        player.pause()
        seeks += 1
        let n = seeks
        player.seek(to: cut.time(frame), toleranceBefore: .zero,
                    toleranceAfter: .zero) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self, self.seeks == n else { return }
                self.seeks = 0
                if rate > 0 { self.player.playImmediately(atRate: rate) }
            }
        }
    }

    func pause() {
        if let a = asked { asked = (a.frame, 0) }
        player.pause()
    }

    /// A STEP's sound: a frame's (60 ms at least) at `frame`, as the
    /// stage's frame steps sound -- to find a place by ear.
    @ObservationIgnored private let scrubber = AudioScrubber()
    func sound(at frame: Int) {
        guard ready, let cut, let item = player.currentItem,
              !player.isMuted else { return }
        let fps = Double(max(1, cut.fps[0])) / Double(max(1, cut.fps[1]))
        scrubber.play(item, at: cut.time(frame), seconds: max(1 / fps, 0.06))
    }

    /// Where it is while it plays, in seconds; nil: not playing, or past
    /// its last take.
    var playing: Double? {
        guard ready, seeks == 0, player.rate != 0 else { return nil }
        let t = player.currentTime().seconds
        return t < content ? t : nil
    }

    /// Asked to play and not there yet.
    var pending: Bool { !ready || seeks > 0 }

    /// Played from `frame` for `seconds`, each frame that reached its
    /// output noted: how many, the longest wait between two and where --
    /// the plan frame after it -- and frames passed over (a scripted run's
    /// measure of how it plays); one drawn to `file`.
    func measure(from frame: Int, seconds: Double, file: String?) async
        -> String {
        guard let item = player.currentItem, let cut else { return "-" }
        let out = AVPlayerItemVideoOutput(pixelBufferAttributes: [
            kCVPixelBufferPixelFormatTypeKey as String:
                kCVPixelFormatType_32BGRA])
        item.add(out)
        defer { item.remove(out) }
        go(to: frame, rate: 1)
        let fps = Double(cut.fps[0]) / Double(max(1, cut.fps[1]))
        var last: (at: CFTimeInterval, frame: Int)?
        var shown = 0, passed = 0
        var longest = (wait: 0.0, frame: 0)
        let end = CACurrentMediaTime() + seconds
        while CACurrentMediaTime() < end {
            try? await Task.sleep(for: .milliseconds(2))
            let t = out.itemTime(forHostTime: CACurrentMediaTime())
            var at = CMTime.zero
            guard out.hasNewPixelBuffer(forItemTime: t),
                  let px = out.copyPixelBuffer(forItemTime: t,
                                               itemTimeForDisplay: &at)
            else { continue }
            let now = CACurrentMediaTime()
            let f = Int((at.seconds * fps + 0.01).rounded(.down))
            if let l = last, f != l.frame {
                if now - l.at > longest.wait { longest = (now - l.at, f) }
                passed += max(0, f - l.frame - 1)
            }
            if last?.frame != f { shown += 1; last = (now, f) }
            if let file {
                let ci = CIImage(cvPixelBuffer: px)
                try? CIContext().writePNGRepresentation(
                    of: ci, to: URL(fileURLWithPath: file + "-\(f).png"),
                    format: .RGBA8,
                    colorSpace: CGColorSpace(name: CGColorSpace.sRGB)!)
            }
        }
        player.pause()
        return "frames=\(shown) passed=\(passed) longest=\(String(format: "%.1f", longest.wait * 1000))ms@\(longest.frame) ended=\(last?.frame ?? -1)"
    }

    func drop() {
        building?.cancel()
        building = nil
        cut = nil
        asked = nil
        ready = false
        content = 0
        player.replaceCurrentItem(with: nil)
    }

    // MARK: composing

    private static func compose(_ c: Cut) async
        -> (item: AVPlayerItem?, content: Double) {
        let movie = AVMutableComposition()
        let invalid = kCMPersistentTrackID_Invalid
        let video = (0..<2).compactMap { _ in
            movie.addMutableTrack(withMediaType: .video,
                                  preferredTrackID: invalid)
        }
        let audio = (0..<2).compactMap { _ in
            movie.addMutableTrack(withMediaType: .audio,
                                  preferredTrackID: invalid)
        }
        guard video.count == 2, audio.count == 2 else { return (nil, 0) }
        let size = CGSize(width: c.width, height: c.height)
        var looks: [AVMutableVideoCompositionInstruction] = []
        var at = CMTime.zero
        func blank(to end: CMTime) {
            guard end > at else { return }
            let i = AVMutableVideoCompositionInstruction()
            i.timeRange = CMTimeRange(start: at, end: end)
            looks.append(i)
            at = end
        }
        for (n, p) in c.parts.enumerated() {
            let file = AVURLAsset(url: p.url, options: [
                AVURLAssetPreferPreciseDurationAndTimingKey: true])
            guard let vt = try? await file.loadTracks(withMediaType: .video)
                .first,
                let (step, rate, range, turn, natural) = try? await vt.load(
                    .minFrameDuration, .nominalFrameRate, .timeRange,
                    .preferredTransform, .naturalSize)
            else { continue }
            let start = c.time(p.start), end = c.time(p.end)
            let frame = step.isNumeric && step.value > 0 ? step
                : CMTime(value: 1, timescale: CMTimeScale(
                    max(1, rate.rounded())))
            let from = CMTimeAdd(range.start, CMTimeMultiply(
                frame, multiplier: Int32(p.guide)))
            let want = end - start
            let have = min(want, range.end - from)
            guard have > .zero else { continue }
            let track = video[n % 2]
            guard (try? track.insertTimeRange(
                CMTimeRange(start: from, duration: have), of: vt,
                at: start)) != nil else { continue }
            // A frame or so short of its segment: its last one held, not a
            // black one.
            if have < want, want - have < CMTimeMultiply(frame,
                                                         multiplier: 3) {
                track.scaleTimeRange(CMTimeRange(start: start,
                                                 duration: have),
                                     toDuration: want)
            }
            if let sound = try? await file.loadTracks(withMediaType: .audio)
                .first, let heard = try? await sound.load(.timeRange) {
                let long = min(want, heard.end - from)
                if long > .zero {
                    try? audio[n % 2].insertTimeRange(
                        CMTimeRange(start: from, duration: long),
                        of: sound, at: start)
                }
            }
            blank(to: start)
            // Filled to the plan's frame, centred: a preview is smaller.
            let shown = CGRect(origin: .zero, size: natural)
                .applying(turn)
            let scale = max(size.width / max(1, shown.width),
                            size.height / max(1, shown.height))
            let layer = AVMutableVideoCompositionLayerInstruction(
                assetTrack: track)
            layer.setTransform(
                turn.concatenating(CGAffineTransform(
                    translationX: -shown.midX, y: -shown.midY))
                    .concatenating(CGAffineTransform(scaleX: scale,
                                                     y: scale))
                    .concatenating(CGAffineTransform(
                        translationX: size.width / 2, y: size.height / 2)),
                at: .zero)
            let i = AVMutableVideoCompositionInstruction()
            i.timeRange = CMTimeRange(start: start, end: end)
            i.layerInstructions = [layer]
            looks.append(i)
            at = end
        }
        guard !looks.isEmpty else { return (nil, 0) }
        let look = AVMutableVideoComposition()
        look.renderSize = size
        look.frameDuration = c.time(1)
        look.instructions = looks
        let item = AVPlayerItem(asset: movie)
        item.videoComposition = look
        return (item, at.seconds)
    }
}

/// The reel in the stage's place, fitted to it.
struct PlanReelView: NSViewRepresentable {
    let player: AVPlayer

    final class View: NSView {
        let shown = AVPlayerLayer()
        override init(frame: NSRect) {
            super.init(frame: frame)
            wantsLayer = true
            layer?.backgroundColor = NSColor.black.cgColor
            shown.videoGravity = .resizeAspect
            layer?.addSublayer(shown)
        }
        required init?(coder: NSCoder) { fatalError("not used") }
        override func layout() {
            super.layout()
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            shown.frame = bounds
            CATransaction.commit()
        }
    }

    func makeNSView(context: Context) -> View {
        let v = View()
        v.shown.player = player
        return v
    }

    func updateNSView(_ v: View, context: Context) {
        if v.shown.player !== player { v.shown.player = player }
    }

    static func dismantleNSView(_ v: View, coordinator: ()) {
        v.shown.player = nil
    }
}
