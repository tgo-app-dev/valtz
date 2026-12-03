import AVFoundation
import AppKit
import SwiftUI

/// The Assets thumbnails' own player: a clip or a sound played on its
/// tile, its play / pause at the tile's middle (AssetRow's tile). One at a
/// time in a window. A click anywhere outside the tile playing -- another
/// tile, the stage, another window -- or the tile going (scrolled away, a
/// folder opened, the list shown) lets it go: its place is forgotten, the
/// next play starts from the beginning. It ends where it ends: back to
/// its start, paused.
@MainActor @Observable
final class TilePlayer {
    /// The asset playing -- or paused -- on its tile.
    private(set) var asset: String?
    private(set) var playing = false
    /// How far through it is, 0...1.
    private(set) var progress: Double = 0
    @ObservationIgnored private(set) var player: AVPlayer?
    /// Each tile's probes, by asset: what a click is measured against
    /// (SwiftUI may lay a tile out more than once).
    @ObservationIgnored private var probes: [String: [WeakView]] = [:]
    @ObservationIgnored private var monitor: Any?
    @ObservationIgnored private var timeObserver: Any?
    @ObservationIgnored private var endObserver: NSObjectProtocol?

    private final class WeakView {
        weak var view: NSView?
        init(_ view: NSView) { self.view = view }
    }

    /// The tile's button: plays, pauses, plays on; another asset's lets
    /// the one before go first.
    func toggle(_ id: String, url: URL) {
        if asset == id, let player {
            if playing { player.pause() } else { player.play() }
            playing.toggle()
            return
        }
        stop()
        let p = AVPlayer(url: url)
        p.actionAtItemEnd = .pause
        timeObserver = p.addPeriodicTimeObserver(
            forInterval: CMTime(value: 1, timescale: 30), queue: .main
        ) { [weak self] t in
            MainActor.assumeIsolated { self?.tick(t) }
        }
        endObserver = NotificationCenter.default.addObserver(
            forName: AVPlayerItem.didPlayToEndTimeNotification,
            object: p.currentItem, queue: .main
        ) { [weak self] _ in
            MainActor.assumeIsolated { self?.ended() }
        }
        player = p
        asset = id
        progress = 0
        playing = true
        p.play()
        watchClicks()
    }

    /// Let go: paused, its place forgotten.
    func stop() {
        if let monitor { NSEvent.removeMonitor(monitor) }
        monitor = nil
        if let timeObserver { player?.removeTimeObserver(timeObserver) }
        timeObserver = nil
        if let endObserver {
            NotificationCenter.default.removeObserver(endObserver)
        }
        endObserver = nil
        player?.pause()
        player = nil
        guard asset != nil else { return }
        asset = nil
        playing = false
        progress = 0
    }

    /// Where its tile is, as a probe behind it reports it.
    func register(_ id: String, _ view: NSView) {
        var list = (probes[id] ?? []).filter { $0.view != nil }
        if !list.contains(where: { $0.view === view }) {
            list.append(WeakView(view))
        }
        probes[id] = list
    }

    /// The asset's tile in a window, if it has one.
    private func tile(_ id: String) -> NSView? {
        probes[id]?.lazy.compactMap(\.view).first { $0.window != nil }
    }

    /// A tile's probe gone: the tile with it, and what played there.
    func unregister(_ id: String, _ view: NSView) {
        let left = (probes[id] ?? []).filter {
            $0.view != nil && $0.view !== view
        }
        probes[id] = left.isEmpty ? nil : left
        if left.isEmpty, asset == id { stop() }
    }

    /// The playing tile's frame in its window, from the window's top
    /// left (the hooks').
    func tileFrame() -> CGRect? {
        guard let id = asset, let v = tile(id), let w = v.window
        else { return nil }
        let r = v.convert(v.bounds, to: nil)
        return CGRect(x: r.minX, y: w.frame.height - r.maxY,
                      width: r.width, height: r.height)
    }

    private func tick(_ t: CMTime) {
        guard let item = player?.currentItem else { return }
        let d = item.duration.seconds
        guard d.isFinite, d > 0 else { return }
        progress = min(1, max(0, t.seconds / d))
    }

    private func ended() {
        player?.seek(to: .zero)
        playing = false
        progress = 0
    }

    /// A click outside the tile -- in its window or another -- lets it
    /// go. A local monitor: it sees the click before any view takes it,
    /// another tile's play button's included.
    private func watchClicks() {
        monitor = NSEvent.addLocalMonitorForEvents(
            matching: [.leftMouseDown, .rightMouseDown, .otherMouseDown]
        ) { [weak self] e in
            MainActor.assumeIsolated { self?.clicked(e) }
            return e
        }
    }

    private func clicked(_ e: NSEvent) {
        guard let id = asset else { return }
        if let v = tile(id), let w = v.window, e.window === w,
           v.bounds.contains(v.convert(e.locationInWindow, from: nil)) {
            return
        }
        stop()
    }
}

/// Behind a tile: where it is, for the player's clicks outside it (its
/// bounds -- a view SwiftUI hosts reports the window as its visibleRect).
struct TileProbe: NSViewRepresentable {
    let player: TilePlayer
    let asset: String

    final class Probe: NSView {
        var asset = ""
        weak var player: TilePlayer?
        override func hitTest(_ point: NSPoint) -> NSView? { nil }
    }

    func makeNSView(context: Context) -> Probe {
        let v = Probe()
        v.asset = asset
        v.player = player
        player.register(asset, v)
        return v
    }

    func updateNSView(_ v: Probe, context: Context) {
        if v.asset != asset {
            player.unregister(v.asset, v)
            v.asset = asset
        }
        player.register(asset, v)
    }

    static func dismantleNSView(_ v: Probe, coordinator: ()) {
        v.player?.unregister(v.asset, v)
    }
}

/// A clip playing on its tile, fitted in its square.
struct TileVideo: NSViewRepresentable {
    let player: AVPlayer

    final class Host: NSView {
        let layerView = AVPlayerLayer()
        override init(frame: NSRect) {
            super.init(frame: frame)
            wantsLayer = true
            layerView.videoGravity = .resizeAspect
            layer?.addSublayer(layerView)
        }
        required init?(coder: NSCoder) { nil }
        override func layout() {
            super.layout()
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            layerView.frame = bounds
            CATransaction.commit()
        }
        override func hitTest(_ point: NSPoint) -> NSView? { nil }
    }

    func makeNSView(context: Context) -> Host {
        let v = Host()
        v.layerView.player = player
        return v
    }

    func updateNSView(_ v: Host, context: Context) {
        if v.layerView.player !== player { v.layerView.player = player }
    }
}
