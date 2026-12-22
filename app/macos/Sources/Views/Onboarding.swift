import AppKit
import AVFoundation
import SwiftUI

/// THE INTRO (DESIGN §10e): Valtz's first launch on a Mac -- this Mac as
/// Valtz sees it, what the person wants to make, the models for it
/// downloaded, and a TOUR of the controls for it (TourEngine), in a
/// project of its own. Shown once a macOS user, on a fresh install;
/// replayed from Help › Replay Intro or Settings › Intro. One
/// session at a time across the editor windows and Settings; its
/// lifecycle -- shown, completed, dismissed -- kept in the preferences,
/// and said, with the uses chosen and the steps skipped, in the Log.
@MainActor @Observable
final class Onboarding {
    static let shared = Onboarding()

    enum Screen { case welcome, uses, downloads }

    /// What the person wants to make: the cards, in the tour's order.
    enum UseCase: String, CaseIterable, Identifiable {
        case image, video, voice, music, agent
        var id: String { rawValue }

        var title: String {
            switch self {
            case .image: String(localized: "Image Generation")
            case .video: String(localized: "Video Generation")
            case .voice: String(localized: "Voice Generation")
            case .music: String(localized: "Music Generation")
            case .agent: String(localized: "Agent Mode")
            }
        }

        var blurb: String {
            switch self {
            case .image: String(localized: "Pictures from words, and edits of your own")
            case .video: String(localized: "Clips with their sound, from words or pictures")
            case .voice: String(localized: "Speech in a voice you choose, or one you record")
            case .music: String(localized: "Songs from a style and lyrics")
            case .agent: String(localized: "A helper that works on the document for you")
            }
        }

        var symbol: String {
            switch self {
            case .image: "photo"
            case .video: "video"
            case .voice: "waveform"
            case .music: "music.note"
            case .agent: "sparkles.rectangle.stack"
            }
        }
    }

    // MARK: launch and lifecycle

    /// The preference the lifecycle is kept in: "shown", "completed",
    /// "dismissed" -- or "existing", an install from before the intro.
    static let stateKey = "onboarding.state"
    /// When the intro was last begun -- shown or replayed (Settings ›
    /// Intro).
    static let playedKey = "onboarding.lastPlayed"
    /// A fresh install: shown at this launch, once its window is there.
    @ObservationIgnored private(set) static var fresh = false

    /// At launch, before anything of Valtz's is written: a Mac with no
    /// Valtz folder and no intro record is a fresh install. One with a
    /// folder and no record had Valtz before: never shown by itself
    /// (Replay Intro is there). A scripted run is neither, unless asked
    /// (VALTZ_SNAPSHOT_ONBOARDING), and records nothing.
    static func noteLaunch() {
        let env = ProcessInfo.processInfo.environment
        if env["VALTZ_SNAPSHOT"] != nil {
            fresh = env["VALTZ_SNAPSHOT_ONBOARDING"] != nil
            return
        }
        let d = UserDefaults.standard
        guard d.string(forKey: stateKey) == nil else { return }
        let support = FileManager.default.urls(
            for: .applicationSupportDirectory, in: .userDomainMask)
            .first?.appendingPathComponent("com.tgous.valtz")
        let had = support.map {
            FileManager.default.fileExists(atPath: $0.path)
        } ?? false
        if had {
            d.set("existing", forKey: stateKey)
        } else {
            fresh = true
        }
    }

    private var keeps: Bool {
        ProcessInfo.processInfo.environment["VALTZ_SNAPSHOT"] == nil
    }

    private func record(_ state: String) {
        if keeps { UserDefaults.standard.set(state, forKey: Self.stateKey) }
        log("intro \(state)")
    }

    /// A line in Valtz's Log: what happened, never a credential or a
    /// project's content.
    func log(_ text: String) {
        EditorWindows.shared.core?.noteLog("intro", text)
    }

    /// The first editor window is there: a fresh install's intro.
    func editorShown() {
        guard Self.fresh, !open, tour == nil else { return }
        Self.fresh = false
        Task { @MainActor in
            try? await Task.sleep(for: .milliseconds(700))
            begin(replay: false)
        }
    }

    // MARK: the session

    /// The intro's window is open.
    private(set) var open = false
    var screen: Screen = .welcome
    /// The uses chosen, in the cards' order.
    var uses: [UseCase] = []
    var plan: OnboardingPlan?
    /// The models the intro asked to download, in order.
    private(set) var batch: [String] = []
    /// When the batch's first download began running.
    @ObservationIgnored private var runningSince: Date?
    /// "Keep downloading while we show you around?" asked, and answered.
    var askKeep = false
    @ObservationIgnored private var askedKeep = false
    /// The downloads as a chip in the editor's lower right; its details
    /// open.
    var chip = false
    var chipOpen = false
    /// The tour under way, and its project's window.
    private(set) var tour: TourEngine?
    @ObservationIgnored private(set) weak var demo: AppModel?
    /// The demo timeline's clip's layer: selected for the scissors' step.
    @ObservationIgnored private(set) var demoClipLayer: String?
    /// The demo's two pictures in the Scratch Tray: the Gen stage's steps
    /// -- export, markup, a second picture put on, the compare -- work on
    /// them.
    @ObservationIgnored private(set) var demoTrayPictures: [String] = []
    @ObservationIgnored private var window: NSWindow?
    @ObservationIgnored private var poll: Timer?
    @ObservationIgnored private var replay = false

    /// Where the intro's downloads come from and go: the window in
    /// front's model (downloads are in no project) -- the one that asked
    /// for them, while it is open: a window made after (the tour's) never
    /// heard of their jobs.
    var host: AppModel {
        if let o = owner, EditorWindows.shared.models.contains(where: {
            $0 === o }) { return o }
        return EditorWindows.shared.menuModel
    }
    @ObservationIgnored private weak var owner: AppModel?

    /// Begun -- at a fresh install's first launch, or replayed: a new
    /// session from the first screen; the models here, the downloads
    /// under way, used as they are.
    func begin(replay: Bool) {
        if let t = tour { t.stop(completed: false) }
        self.replay = replay
        screen = .welcome
        uses = []
        plan = nil
        askKeep = false
        askedKeep = false
        chipOpen = false
        record(replay ? "replayed" : "shown")
        if keeps {
            UserDefaults.standard.set(Date(), forKey: Self.playedKey)
        }
        lastPlayed = Date()
        showWindow()
    }

    /// Skip Intro, or its window closed: the session ends, nothing more
    /// shown by itself.
    func dismiss() {
        record("dismissed")
        closeWindow()
    }

    private func showWindow() {
        if let w = window {
            w.makeKeyAndOrderFront(nil)
            return
        }
        let host = NSHostingController(
            rootView: OnboardingView(intro: self).capsuleControls())
        let w = NSWindow(contentViewController: host)
        w.styleMask = [.titled, .closable, .fullSizeContentView]
        w.titlebarAppearsTransparent = true
        w.titleVisibility = .hidden
        w.isMovableByWindowBackground = true
        w.isReleasedWhenClosed = false
        w.title = String(localized: "Welcome to Valtz")
        w.setContentSize(CGSize(width: 760, height: 580))
        w.delegate = OnboardingWindowDelegate.shared
        if let e = self.host.editorWindow {
            let f = e.frame
            w.setFrameOrigin(CGPoint(x: f.midX - 380, y: f.midY - 290))
        } else {
            w.center()
        }
        window = w
        open = true
        w.makeKeyAndOrderFront(nil)
        NSApp.activate()
        startPolling()
    }

    private func closeWindow() {
        open = false
        window?.delegate = nil
        window?.orderOut(nil)
        window = nil
        if !chip { stopPolling() }
    }

    /// Its close button: the session dismissed, unless what follows took
    /// it (the tour).
    fileprivate func windowClosed() {
        window = nil
        open = false
        if tour == nil { record("dismissed") }
        if !chip { stopPolling() }
    }

    // MARK: screens

    func continueFromWelcome() {
        screen = .uses
        refreshPlan()
    }

    func skipWelcome() {
        log("skipped step welcome")
        continueFromWelcome()
    }

    func toggle(_ u: UseCase) {
        if uses.contains(u) {
            uses.removeAll { $0 == u }
        } else {
            uses = UseCase.allCases.filter { $0 == u || uses.contains($0) }
        }
        refreshPlan()
    }

    func refreshPlan() {
        guard let core = EditorWindows.shared.core else { return }
        plan = DTO.decode(OnboardingPlan.self,
                          core.onboardingPlan(uses.map(\.rawValue)))
    }

    /// Download Required Files: the plan read again (the room, the
    /// destination), then each model asked -- a gated one through its
    /// license and token, asked one at a time.
    func downloadRequired() {
        refreshPlan()
        guard let p = plan, !p.destination.short else { return }
        owner = EditorWindows.shared.menuModel
        log("uses chosen: \(uses.map(\.rawValue).joined(separator: ","))")
        batch = p.toDownload
        log("downloads asked: \(batch.joined(separator: ","))")
        for id in p.toDownload where !p.gated.contains(id) {
            host.download(model: id)
        }
        gatedQueue = p.gated
        askNextGated()
        runningSince = nil
        screen = .downloads
    }

    /// Continue to Tour / Skip Step on the setup: the tour, nothing
    /// downloaded by it.
    func continueToTour(skipped: Bool) {
        if skipped { log("skipped step setup") }
        log("uses chosen: \(uses.map(\.rawValue).joined(separator: ","))")
        startTour(collapse: false)
    }

    // MARK: gated models

    /// Gated models of the batch not yet asked about.
    @ObservationIgnored private var gatedQueue: [String] = []

    /// The next gated model: its license and the person's token, the
    /// sheet Capabilities shows.
    private func askNextGated() {
        guard !gatedQueue.isEmpty else { return }
        let id = gatedQueue.removeFirst()
        if let m = member(id) {
            host.gatedDownload = m
        } else {
            askNextGated()
        }
    }

    /// The gated sheet closed -- downloaded, cancelled or skipped: the
    /// next.
    func gatedClosed(skipped: Bool) {
        if skipped, let m = host.gatedDownload {
            log("skipped step gated \(m.model)")
            host.gatedDownload = nil
        }
        askNextGated()
    }

    private func member(_ id: String) -> CapabilityTree.Member? {
        host.capabilityTree?.families.flatMap(\.members)
            .first { $0.model == id }
    }

    // MARK: downloads

    /// Each model of the batch as it is now.
    struct Row: Identifiable {
        enum State { case queued, downloading, paused, failed, ready }
        let id: String
        let name: String
        let bytes: Int64
        var state: State
        var fraction: Double?
        var detail: String
    }

    var rows: [Row] {
        guard let p = plan else { return [] }
        let jobs = host.jobs.values.filter { $0.purpose == "download" }
        return batch.compactMap { id in
            guard let it = p.items.first(where: { $0.id == id }) else {
                return nil
            }
            let job = jobs.first { $0.model == id && $0.live }
                ?? jobs.first { $0.model == id }
            var state: Row.State
            switch it.state {
            case "here": state = .ready
            case "downloading":
                state = job?.state == "running" ? .downloading : .queued
            case "partial": state = .paused
            default: state = .queued
            }
            if host.downloadFailures[id] != nil
                || (job?.state == "failed" && it.state != "here") {
                state = .failed
            }
            let f: Double? = job?.state == "running" && (job?.progress ?? 0) > 0
                ? job?.progress : nil
            let detail = job?.phase?.detail ?? ""
            return Row(id: id, name: it.name, bytes: it.bytes, state: state,
                       fraction: state == .ready ? 1 : f, detail: detail)
        }
    }

    /// The batch as one: its bytes done of all, nil while nothing is
    /// counted.
    var overall: Double? {
        let r = rows
        let total = r.reduce(Int64(0)) { $0 + $1.bytes }
        guard total > 0 else { return nil }
        guard r.contains(where: { $0.fraction != nil }) else { return nil }
        let done = r.reduce(0.0) {
            $0 + Double($1.bytes) * ($1.fraction ?? 0)
        }
        return done / Double(total)
    }

    var batchDone: Bool {
        !batch.isEmpty && rows.allSatisfy { $0.state == .ready }
    }

    var batchFailed: Int { rows.filter { $0.state == .failed }.count }

    /// Every download of the batch cancelled (the snapshot hooks'
    /// clean-up).
    func cancelBatch() {
        for id in batch { host.cancelDownload(model: id) }
    }

    func pause(_ id: String) { host.pauseDownload(model: id) }
    func resume(_ id: String) { host.download(model: id) }
    func cancel(_ id: String) { host.cancelDownload(model: id) }
    func retry(_ id: String) {
        log("download retried: \(id)")
        host.download(model: id)
    }

    private func startPolling() {
        guard poll == nil else { return }
        poll = Timer.scheduledTimer(withTimeInterval: 1,
                                    repeats: true) { _ in
            MainActor.assumeIsolated { Onboarding.shared.tick() }
        }
    }

    private func stopPolling() {
        poll?.invalidate()
        poll = nil
    }

    private func tick() {
        guard screen == .downloads || chip else { return }
        refreshPlanKeepingBatch()
        // Three seconds after the first one runs, still going: asked
        // whether to look round meanwhile.
        if runningSince == nil,
           rows.contains(where: { $0.state == .downloading }) {
            runningSince = Date()
        }
        if let since = runningSince, !askedKeep, open,
           screen == .downloads, !batchDone,
           Date().timeIntervalSince(since) >= 3 {
            askedKeep = true
            withAnimation { askKeep = true }
        }
    }

    /// The plan read again for the batch's states: the batch kept.
    private func refreshPlanKeepingBatch() {
        guard let core = EditorWindows.shared.core else { return }
        if let p = DTO.decode(OnboardingPlan.self,
                              core.onboardingPlan(uses.map(\.rawValue))) {
            plan = p
        }
    }

    /// Keep Watching / Skip Step on the question: progress stays.
    func keepWatching(skipped: Bool) {
        if skipped { log("skipped step keep-downloading question") }
        withAnimation { askKeep = false }
    }

    /// Yes, Show Me Around -- or Skip Step on the progress: the card
    /// becomes the chip, the downloads going on, and the tour begins.
    func showAround(skipped: Bool = false) {
        if skipped { log("skipped step downloads") }
        askKeep = false
        startTour(collapse: !batch.isEmpty && !batchDone)
    }

    // MARK: the chip

    func toggleChip() {
        withAnimation(AppModel.motion) { chipOpen.toggle() }
    }

    /// The chip let go (its details' ×, the batch finished).
    func closeChip() {
        withAnimation(AppModel.motion) {
            chipOpen = false
            chip = false
        }
        if !open { stopPolling() }
    }

    // MARK: the tour

    private func startTour(collapse: Bool) {
        let reduce = NSWorkspace.shared.accessibilityDisplayShouldReduceMotion
        if collapse, let w = window, let e = host.editorWindow {
            // The card flies into the chip's corner (faded, under Reduce
            // Motion).
            let f = e.frame
            let to = CGRect(x: f.maxX - 236, y: f.minY + 16,
                            width: 220, height: 40)
            NSAnimationContext.runAnimationGroup { c in
                c.duration = reduce ? 0.2 : 0.45
                c.timingFunction = CAMediaTimingFunction(name: .easeInEaseOut)
                if !reduce { w.animator().setFrame(to, display: true) }
                w.animator().alphaValue = 0
            } completionHandler: {
                MainActor.assumeIsolated {
                    Onboarding.shared.closeWindow()
                    w.alphaValue = 1
                }
            }
            withAnimation(AppModel.motion) { chip = true }
        } else {
            if !batch.isEmpty && !batchDone {
                withAnimation(AppModel.motion) { chip = true }
            }
            closeWindow()
        }
        if chip { startPolling() }
        openDemo(collapsed: collapse && chip)
    }

    /// The tour's project: a window of its own, an anonymous session
    /// set up with sample media -- a timeline of three stills -- and a
    /// prompt, gone without a question when the tour ends.
    private func openDemo(collapsed: Bool) {
        let before = Set(EditorWindows.shared.models.map(ObjectIdentifier.init))
        EditorWindows.shared.newWindow(.anonymous)
        Task { @MainActor in
            var m: AppModel?
            for _ in 0..<100 {
                m = EditorWindows.shared.models.first {
                    !before.contains(ObjectIdentifier($0))
                        && $0.editorWindow != nil && $0.projectId != nil
                }
                if m != nil { break }
                try? await Task.sleep(for: .milliseconds(100))
            }
            guard let m else {
                log("tour not started: its window did not open")
                record("dismissed")
                return
            }
            m.isTourDemo = true
            demo = m
            await seed(m)
            let steps = TourScript.steps(uses: uses, collapsed: collapsed,
                                         demo: m)
            log("tour began: \(steps.count) steps")
            let t = TourEngine(steps: steps, editor: m.editorWindow) {
                completed in
                MainActor.assumeIsolated {
                    Onboarding.shared.tourEnded(completed: completed)
                }
            }
            tour = t
            m.bringToFront()
            t.start()
        }
    }

    /// The demo project's media, made here, on a timeline -- a still, a
    /// clip of two seconds (what the scissors cut, its layer noted), a
    /// still -- and a prompt in the box.
    private func seed(_ m: AppModel) async {
        let dir = FileManager.default.temporaryDirectory
            .appendingPathComponent("Valtz Intro", isDirectory: true)
        try? FileManager.default.createDirectory(
            at: dir, withIntermediateDirectories: true)
        let colours: [(NSColor, NSColor)] = [
            (.systemOrange, .systemPink), (.systemTeal, .systemBlue),
            (.systemYellow, .systemGreen)
        ]
        var files: [URL] = []
        for (i, c) in colours.enumerated() {
            if i == 1 {
                let u = dir.appendingPathComponent("Sample 2.mov")
                if await Self.writeClip(u, c.0, c.1, n: 2) { files.append(u) }
                continue
            }
            let u = dir.appendingPathComponent("Sample \(i + 1).png")
            if Self.writeSample(u, c.0, c.1, n: i + 1) { files.append(u) }
        }
        let job = m.importFiles(files, placement: "copy")
        let ids = await m.importedAssets(files, job: job)
        guard let core = m.core, let pid = m.projectId,
              let tl = m.newBlankAsset(.timeline) else { return }
        // A still a second, the clip its two: end to end.
        var at = 0
        var clipLayer: String?
        for (f, id) in zip(files, ids) {
            guard let id else { continue }
            let r = core.assetOp(project: pid, "instantiate",
                                 ["asset": id, "onto": tl, "offset": at])
            let clip = f.pathExtension == "mov"
            if clip { clipLayer = r["layer"] as? String }
            at += clip ? Self.clipFrames : 24
        }
        m.reloadAssets()
        if let a = m.asset(id: tl) { m.setActive(a) }
        demoClipLayer = clipLayer
        // Two pictures in the Scratch Tray, as if Gen had made them.
        var tray: [URL] = []
        for (i, c) in [(NSColor.systemPurple, NSColor.systemIndigo),
                       (NSColor.systemRed, NSColor.systemOrange)]
            .enumerated() {
            let u = dir.appendingPathComponent("Sample \(i + 4).png")
            if Self.writeSample(u, c.0, c.1, n: i + 4) { tray.append(u) }
        }
        demoTrayPictures = await m.importIntoTray(tray).compactMap { $0 }
        m.setPrompt(String(localized: "A lighthouse on a cliff at dusk, waves breaking below, the beam sweeping through sea mist"))
    }

    /// The sample clip's frames: two seconds at 24.
    static let clipFrames = 48

    /// A clip of the sample's picture, its gradient turning, written as
    /// H.264 -- for the scissors to cut.
    private static func writeClip(_ url: URL, _ a: NSColor, _ b: NSColor,
                                  n: Int) async -> Bool {
        try? FileManager.default.removeItem(at: url)
        let w = 832, h = 480
        guard let writer = try? AVAssetWriter(outputURL: url,
                                              fileType: .mov) else {
            return false
        }
        let input = AVAssetWriterInput(mediaType: .video, outputSettings: [
            AVVideoCodecKey: AVVideoCodecType.h264,
            AVVideoWidthKey: w, AVVideoHeightKey: h
        ])
        input.expectsMediaDataInRealTime = false
        let adaptor = AVAssetWriterInputPixelBufferAdaptor(
            assetWriterInput: input, sourcePixelBufferAttributes: [
                kCVPixelBufferPixelFormatTypeKey as String:
                    kCVPixelFormatType_32BGRA,
                kCVPixelBufferWidthKey as String: w,
                kCVPixelBufferHeightKey as String: h
            ])
        guard writer.canAdd(input) else { return false }
        writer.add(input)
        guard writer.startWriting() else { return false }
        writer.startSession(atSourceTime: .zero)
        for i in 0..<clipFrames {
            while !input.isReadyForMoreMediaData {
                try? await Task.sleep(for: .milliseconds(5))
            }
            guard let pool = adaptor.pixelBufferPool else { break }
            var pb: CVPixelBuffer?
            CVPixelBufferPoolCreatePixelBuffer(nil, pool, &pb)
            guard let pb else { break }
            CVPixelBufferLockBaseAddress(pb, [])
            let t = CGFloat(i) / CGFloat(clipFrames)
            if let ctx = CGContext(
                data: CVPixelBufferGetBaseAddress(pb), width: w, height: h,
                bitsPerComponent: 8,
                bytesPerRow: CVPixelBufferGetBytesPerRow(pb),
                space: CGColorSpace(name: CGColorSpace.sRGB)!,
                bitmapInfo: CGImageAlphaInfo.premultipliedFirst.rawValue
                    | CGBitmapInfo.byteOrder32Little.rawValue),
               let g = CGGradient(colorsSpace: nil,
                                  colors: [a.cgColor, b.cgColor] as CFArray,
                                  locations: [0, 1]) {
                // The gradient's axis turning: the clip moves.
                let ang = t * .pi
                let c = CGPoint(x: CGFloat(w) / 2, y: CGFloat(h) / 2)
                let d = CGPoint(x: cos(ang) * CGFloat(w) / 2,
                                y: sin(ang) * CGFloat(h) / 2)
                ctx.drawLinearGradient(
                    g, start: CGPoint(x: c.x - d.x, y: c.y - d.y),
                    end: CGPoint(x: c.x + d.x, y: c.y + d.y),
                    options: [.drawsBeforeStartLocation,
                              .drawsAfterEndLocation])
                let text = NSAttributedString(string: "\(n)", attributes: [
                    .font: NSFont.systemFont(ofSize: 160, weight: .bold),
                    .foregroundColor: NSColor.white.withAlphaComponent(0.85)
                ])
                let line = CTLineCreateWithAttributedString(text)
                let bounds = CTLineGetBoundsWithOptions(line,
                                                        .useOpticalBounds)
                ctx.textPosition = CGPoint(
                    x: (CGFloat(w) - bounds.width) / 2,
                    y: (CGFloat(h) - bounds.height) / 2)
                CTLineDraw(line, ctx)
            }
            CVPixelBufferUnlockBaseAddress(pb, [])
            adaptor.append(pb, withPresentationTime:
                CMTime(value: CMTimeValue(i), timescale: 24))
        }
        input.markAsFinished()
        await writer.finishWriting()
        return writer.status == .completed
    }

    private static func writeSample(_ url: URL, _ a: NSColor, _ b: NSColor,
                                    n: Int) -> Bool {
        let w = 832, h = 480
        guard let ctx = CGContext(
            data: nil, width: w, height: h, bitsPerComponent: 8,
            bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue),
              let g = CGGradient(colorsSpace: nil,
                                 colors: [a.cgColor, b.cgColor] as CFArray,
                                 locations: [0, 1]) else { return false }
        ctx.drawLinearGradient(g, start: .zero,
                               end: CGPoint(x: w, y: h), options: [])
        let text = NSAttributedString(string: "\(n)", attributes: [
            .font: NSFont.systemFont(ofSize: 160, weight: .bold),
            .foregroundColor: NSColor.white.withAlphaComponent(0.85)
        ])
        let line = CTLineCreateWithAttributedString(text)
        let bounds = CTLineGetBoundsWithOptions(line, .useOpticalBounds)
        ctx.textPosition = CGPoint(x: (CGFloat(w) - bounds.width) / 2,
                                   y: (CGFloat(h) - bounds.height) / 2)
        CTLineDraw(line, ctx)
        guard let img = ctx.makeImage(),
              let dest = CGImageDestinationCreateWithURL(
                url as CFURL, "public.png" as CFString, 1, nil)
        else { return false }
        CGImageDestinationAddImage(dest, img, nil)
        return CGImageDestinationFinalize(dest)
    }

    /// The tour over -- every step, or Escape / its ×: the person back in
    /// their own window, the tour's project gone.
    private func tourEnded(completed: Bool) {
        tour = nil
        record(completed ? "completed" : "dismissed")
        if let m = demo, let w = m.editorWindow {
            w.performClose(nil)
        }
        demo = nil
        demoTrayPictures = []
        if let back = EditorWindows.shared.models.first(where: {
            !$0.isTourDemo }) {
            back.bringToFront()
        }
        if batchDone { closeChip() }
    }

    /// Settings › Intro's Replay Intro, Help › Replay Intro: at the
    /// tour's last step it finishes the tour; else a new session --
    /// Settings closed first, as its tour begins by opening them.
    func replayAsked() {
        if tour != nil { return }
        TourScript.settingsWindow?.performClose(nil)
        begin(replay: true)
    }

    /// When the intro was last begun on this Mac, nil if never (an
    /// install from before it). Read again as it is begun.
    var lastPlayed: Date? = UserDefaults.standard.object(
        forKey: Onboarding.playedKey) as? Date

    /// How it ended last time, in words (Settings › Intro).
    var lastOutcome: String? {
        if open || tour != nil {
            return String(localized: "Playing now.")
        }
        switch UserDefaults.standard.string(forKey: Self.stateKey) {
        case "completed": return String(localized: "Finished.")
        case "dismissed": return String(localized: "Closed before the end.")
        default: return nil
        }
    }
}

final class OnboardingWindowDelegate: NSObject, NSWindowDelegate {
    @MainActor static let shared = OnboardingWindowDelegate()

    func windowWillClose(_ notification: Notification) {
        MainActor.assumeIsolated { Onboarding.shared.windowClosed() }
    }
}

/// The core's plan of the setup (Controller::onboarding_plan).
struct OnboardingPlan: Decodable {
    struct Use: Decodable {
        var use: String
        var model: String
        var name: String?
        var ready: Bool?
        var gated: Bool?
        var about: String?
    }

    struct Item: Decodable, Identifiable {
        var id: String
        var name: String
        var role: String?
        var state: String
        var bytes: Int64
        var needsBytes: Int64
        var gated: Bool?
        var linked: Bool?
        var uses: [String]
    }

    struct Destination: Decodable {
        var path: String
        var drive: String
        var `internal`: Bool
        var network: Bool
        var freeBytes: Int64
        var afterBytes: Int64
        var keepBytes: Int64
        var short: Bool
    }

    var uses: [Use]
    var items: [Item]
    var toDownload: [String]
    var gated: [String]
    var downloadBytes: Int64
    var creditedBytes: Int64
    var estimated: Bool
    var destination: Destination
}

// MARK: - The intro's window

struct OnboardingView: View {
    @Bindable var intro: Onboarding

    var body: some View {
        ZStack {
            switch intro.screen {
            case .welcome:
                WelcomeScreen(intro: intro)
                    .transition(.opacity)
            case .uses:
                UsesScreen(intro: intro)
                    .transition(.opacity)
            case .downloads:
                DownloadsScreen(intro: intro)
                    .transition(.opacity)
            }
        }
        .frame(width: 760, height: 580)
        .animation(AppModel.motion, value: intro.screen)
        .tint(Color.valtzAccent)
        .sheet(item: Binding(
            get: { intro.host.gatedDownload },
            set: { intro.host.gatedDownload = $0 })) { m in
            GatedDownloadSheet(model: intro.host, member: m) {
                intro.gatedClosed(skipped: true)
            }
            .onDisappear { intro.gatedClosed(skipped: false) }
        }
    }
}

/// A screen's foot: its buttons, Skip Step always among them.
private struct ScreenFoot<Leading: View, Trailing: View>: View {
    @ViewBuilder let leading: Leading
    @ViewBuilder let trailing: Trailing

    var body: some View {
        HStack(spacing: 10) {
            leading
            Spacer()
            trailing
        }
        .padding(.horizontal, 28)
        .padding(.vertical, 18)
    }
}

private struct WelcomeScreen: View {
    let intro: Onboarding
    @State private var at = 0
    /// Each showing's own order (runnable).
    @State private var seed = UInt64.random(in: 1...UInt64.max)
    @Environment(\.accessibilityReduceMotion) private var still

    private var hw: HardwareInfo? { intro.host.hardware }

    /// The models this Mac runs: what makes something, offered from its
    /// memory -- each name once -- the kinds TAKING TURNS, a clip model,
    /// a picture model, a sound one, a helper, ..., each kind in an order
    /// of its own: in the catalog's, the helpers came first, many of
    /// them, and pictures and clips are what most come for.
    private var runnable: [String] {
        let ram = hw?.ramGb ?? 0
        let kinds = [["video"], ["image"], ["audio", "speech"],
                     ["assistant"]]
        var seen = Set<String>()
        var rng = SplitMix(seed)
        var lists: [[String]] = kinds.map { roles in
            intro.host.catalog.filter {
                !$0.capabilities.isEmpty && $0.minRamGb <= ram
                    && roles.contains($0.role)
            }.map(\.name).filter { seen.insert($0).inserted }
                .shuffled(using: &rng)
        }
        var out: [String] = []
        while lists.contains(where: { !$0.isEmpty }) {
            for i in lists.indices where !lists[i].isEmpty {
                out.append(lists[i].removeFirst())
            }
        }
        return out
    }

    /// A small seeded generator: the order kept while the screen is up.
    private struct SplitMix: RandomNumberGenerator {
        var state: UInt64
        init(_ seed: UInt64) { state = seed }
        mutating func next() -> UInt64 {
            state &+= 0x9E37_79B9_7F4A_7C15
            var z = state
            z = (z ^ (z >> 30)) &* 0xBF58_476D_1CE4_E5B9
            z = (z ^ (z >> 27)) &* 0x94D0_49BB_1331_11EB
            return z ^ (z >> 31)
        }
    }

    var body: some View {
        VStack(spacing: 0) {
            Spacer(minLength: 28)
            Image(nsImage: NSApp.applicationIconImage)
                .resizable()
                .frame(width: 96, height: 96)
                .accessibilityHidden(true)
            Text("Welcome to Valtz")
                .font(.system(size: 30, weight: .bold))
                .padding(.top, 10)
            Text("Pictures, clips, voices and songs, made on this Mac.")
                .font(.title3)
                .foregroundStyle(.secondary)
                .padding(.top, 4)
            if let hw {
                HStack(spacing: 14) {
                    fact("cpu", hw.chip, String(localized: "Apple silicon"))
                    fact("memorychip", "\(hw.ramGb) GB",
                         String(localized: "Unified memory"))
                    fact("square.grid.3x3.fill",
                         String(localized: "\(hw.gpuCores) cores"),
                         hw.gpuMatrixCores
                         ? String(localized: "GPU, with matrix cores")
                         : String(localized: "GPU"))
                    fact("rectangle.stack",
                         Self.tier(hw.ramGb),
                         String(localized: "What it runs"))
                }
                .padding(.top, 26)
            }
            Spacer(minLength: 16)
            VStack(spacing: 6) {
                Text("Models this Mac can run")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                ZStack {
                    let names = runnable
                    if !names.isEmpty {
                        Text(verbatim: names[at % names.count])
                            .font(.system(size: 20, weight: .semibold))
                            .id(at)
                            .transition(still ? .opacity
                                : .asymmetric(
                                    insertion: .move(edge: .trailing)
                                        .combined(with: .opacity),
                                    removal: .move(edge: .leading)
                                        .combined(with: .opacity)))
                    }
                }
                .frame(height: 32)
                .frame(maxWidth: .infinity)
                .clipped()
                .accessibilityLabel(Text("Models this Mac can run: \(runnable.joined(separator: ", "))"))
            }
            .task {
                while !Task.isCancelled {
                    try? await Task.sleep(for: .seconds(1.6))
                    withAnimation(.easeInOut(duration: 0.45)) { at += 1 }
                }
            }
            ScreenFoot {
                Button("Skip Intro") { intro.dismiss() }
            } trailing: {
                Button("Skip Step") { intro.skipWelcome() }
                // On to the next screen ("继续"), not a clip's
                // continuation ("Continue" elsewhere: "续接").
                Button(String(localized: "intro.continue",
                              defaultValue: "Continue",
                              comment: "On to the intro's next screen"))
                {
                    intro.continueFromWelcome()
                }
                    .keyboardShortcut(.defaultAction)
            }
        }
    }

    private func fact(_ symbol: String, _ value: String,
                      _ label: String) -> some View {
        VStack(spacing: 6) {
            Image(systemName: symbol)
                .font(.system(size: 20))
                .foregroundStyle(.secondary)
            Text(verbatim: value)
                .font(.headline)
                .lineLimit(1)
                .minimumScaleFactor(0.7)
            Text(verbatim: label)
                .font(.caption)
                .foregroundStyle(.secondary)
                .lineLimit(2)
                .multilineTextAlignment(.center)
        }
        .frame(width: 150, height: 104)
        .background(Color.primary.opacity(0.05),
                    in: RoundedRectangle(cornerRadius: 12,
                                         style: .continuous))
    }

    /// The tier Valtz offers models by: its memory.
    static func tier(_ ram: Int) -> String {
        switch ram {
        case ..<24: String(localized: "Entry tier")
        case ..<64: String(localized: "Pro tier")
        case ..<192: String(localized: "Max tier")
        default: String(localized: "Ultra tier")
        }
    }
}

private struct UsesScreen: View {
    @Bindable var intro: Onboarding

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text("What would you like to make?")
                .font(.system(size: 24, weight: .bold))
                .padding(.top, 34)
            Text("Choose any. Valtz picks a model for each that runs on this Mac, and the tour shows what you chose.")
                .foregroundStyle(.secondary)
                .padding(.top, 4)
            HStack(spacing: 10) {
                ForEach(Onboarding.UseCase.allCases) { u in
                    card(u)
                }
            }
            .padding(.top, 16)
            setup
                .padding(.top, 14)
            Spacer(minLength: 0)
        }
        .padding(.horizontal, 28)
        .safeAreaInset(edge: .bottom) {
            ScreenFoot {
                Button("Back") { intro.screen = .welcome }
            } trailing: {
                Button("Skip Step") { intro.continueToTour(skipped: true) }
                Button("Continue to Tour") {
                    intro.continueToTour(skipped: false)
                }
                .keyboardShortcut(needs ? nil : .defaultAction)
                Button("Download Required Files") { intro.downloadRequired() }
                    .keyboardShortcut(needs ? .defaultAction : nil)
                    .disabled(!needs || (intro.plan?.destination.short ?? true))
            }
        }
    }

    private var needs: Bool { !(intro.plan?.toDownload.isEmpty ?? true) }

    private func card(_ u: Onboarding.UseCase) -> some View {
        let on = intro.uses.contains(u)
        return Button { intro.toggle(u) } label: {
            VStack(alignment: .leading, spacing: 6) {
                HStack {
                    Image(systemName: u.symbol)
                        .font(.system(size: 18))
                    Spacer()
                    Image(systemName: on ? "checkmark.circle.fill"
                                         : "circle")
                        .foregroundStyle(on ? Color.accentColor : .secondary)
                }
                Text(verbatim: u.title)
                    .font(.headline)
                    .lineLimit(2)
                    .fixedSize(horizontal: false, vertical: true)
                Text(verbatim: u.blurb)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                Spacer(minLength: 0)
            }
            .padding(10)
            .frame(maxWidth: .infinity, minHeight: 112, alignment: .topLeading)
            .background(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .fill(on ? Color.accentColor.opacity(0.10)
                             : Color.primary.opacity(0.04)))
            .overlay(
                RoundedRectangle(cornerRadius: 12, style: .continuous)
                    .strokeBorder(on ? Color.accentColor
                                     : Color.primary.opacity(0.1),
                                  lineWidth: on ? 2 : 1))
            .contentShape(RoundedRectangle(cornerRadius: 12))
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(on ? .isSelected : [])
    }

    @ViewBuilder
    private var setup: some View {
        if let p = intro.plan {
            VStack(alignment: .leading, spacing: 10) {
                if intro.uses.isEmpty {
                    Text("Nothing chosen: the tour shows the controls every kind of work shares -- Capabilities, the Prompt Editor and the inspector.")
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                } else {
                    ScrollView {
                        VStack(alignment: .leading, spacing: 4) {
                            ForEach(p.items) { it in itemRow(it) }
                        }
                    }
                    .frame(maxHeight: 190)
                }
                sourceRow
                DiskBar(plan: p)
            }
        }
    }

    /// Where the downloads come from (Capabilities' Download From, the
    /// core's): from mainland China Hugging Face may be out of reach, or
    /// slow -- a mirror chosen before anything comes down.
    @ViewBuilder
    private var sourceRow: some View {
        if let tree = intro.host.capabilityTree,
           let sources = tree.downloadSources, sources.count > 1 {
            HStack(alignment: .firstTextBaseline, spacing: 10) {
                Picker("Download From", selection: Binding(
                    get: { tree.downloadSource ?? "huggingface" },
                    set: { intro.host.setDownloadSource($0) })) {
                    ForEach(sources) { Text($0.title).tag($0.name) }
                }
                .fixedSize()
                Text("From mainland China, Hugging Face may be out of reach or slow: choose ModelScope or HF-Mirror. The files are the same either way.")
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
    }

    private func itemRow(_ it: OnboardingPlan.Item) -> some View {
        let style = ByteCountFormatStyle(style: .file)
        let state: String = switch it.state {
        case "here": it.linked == true ? String(localized: "Linked")
                                       : String(localized: "Ready")
        case "downloading": String(localized: "Downloading")
        case "partial": String(localized: "Partly downloaded")
        default: String(localized: "To download")
        }
        let uses = it.uses.compactMap { Onboarding.UseCase(rawValue: $0)?.title }
            .joined(separator: ", ")
        return HStack(spacing: 8) {
            Image(systemName: it.state == "here" ? "checkmark.circle.fill"
                  : "arrow.down.circle")
                .foregroundStyle(it.state == "here" ? .green : .secondary)
            VStack(alignment: .leading, spacing: 0) {
                HStack(spacing: 6) {
                    Text(verbatim: it.name)
                    if it.gated == true {
                        Image(systemName: "lock.fill")
                            .font(.caption)
                            .foregroundStyle(.secondary)
                            .help("Gated on Hugging Face: its license is accepted there first")
                    }
                }
                Text(verbatim: uses)
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
            Spacer()
            Text(verbatim: state)
                .font(.caption)
                .foregroundStyle(.secondary)
            Text(verbatim: it.needsBytes > 0
                 ? it.needsBytes.formatted(style) : "—")
                .font(.callout.monospacedDigit())
                .frame(width: 80, alignment: .trailing)
        }
    }
}

/// The destination drive's free space, split as the choice changes into
/// THIS DOWNLOAD and FREE AFTER DOWNLOAD.
private struct DiskBar: View {
    let plan: OnboardingPlan

    var body: some View {
        let d = plan.destination
        let style = ByteCountFormatStyle(style: .file)
        let free = max(Int64(1), d.freeBytes)
        let take = min(plan.downloadBytes, free)
        let about = plan.estimated ? String(localized: "about ") : ""
        VStack(alignment: .leading, spacing: 6) {
            HStack {
                Image(systemName: d.internal ? "internaldrive"
                                             : "externaldrive")
                Text(verbatim: d.drive.isEmpty
                     ? String(localized: "This Mac") : d.drive)
                    .font(.headline)
                Spacer()
                Text("\(d.freeBytes.formatted(style)) available")
                    .foregroundStyle(.secondary)
            }
            GeometryReader { g in
                let w = g.size.width
                let part = w * CGFloat(Double(take) / Double(free))
                HStack(spacing: 0) {
                    Rectangle().fill(Color.accentColor)
                        .frame(width: part)
                    Rectangle().fill(Color.green.opacity(0.55))
                }
                .clipShape(Capsule())
                .animation(.easeInOut(duration: 0.5), value: take)
            }
            .frame(height: 12)
            HStack(spacing: 14) {
                legend(Color.accentColor, String(localized: "This download: \(about)\(plan.downloadBytes.formatted(style))"))
                legend(Color.green.opacity(0.55), String(localized: "Free after download: \(about)\(d.afterBytes.formatted(style))"))
                Spacer()
            }
            .font(.caption)
            if plan.creditedBytes > 0 {
                Text("\(plan.creditedBytes.formatted(style)) already came down and is kept.")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
            if d.short {
                HStack(alignment: .top, spacing: 6) {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .foregroundStyle(.orange)
                    Text("Not enough room on \(d.drive): Valtz keeps \(d.keepBytes.formatted(style)) free beyond the download. Choose fewer uses, or put the models folder on another drive.")
                        .fixedSize(horizontal: false, vertical: true)
                    Button("Change Destination…") {
                        Onboarding.shared.host.openSettingsPage("general")
                    }
                }
                .font(.callout)
            }
        }
        .padding(12)
        .background(Color.primary.opacity(0.04),
                    in: RoundedRectangle(cornerRadius: 12,
                                         style: .continuous))
    }

    private func legend(_ c: Color, _ text: String) -> some View {
        HStack(spacing: 4) {
            Circle().fill(c).frame(width: 8, height: 8)
            Text(verbatim: text)
        }
    }
}

private struct DownloadsScreen: View {
    @Bindable var intro: Onboarding

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(intro.batchDone ? "Downloads ready" : "Downloading")
                .font(.system(size: 24, weight: .bold))
                .padding(.top, 34)
            OverallBar(intro: intro)
                .padding(.top, 12)
            ScrollView {
                VStack(alignment: .leading, spacing: 10) {
                    ForEach(intro.rows) { r in DownloadRowView(intro: intro, row: r) }
                }
                .padding(.vertical, 8)
            }
            .padding(.top, 10)
        }
        .padding(.horizontal, 28)
        .safeAreaInset(edge: .bottom) {
            VStack(spacing: 0) {
                if intro.askKeep {
                    HStack(spacing: 10) {
                        Image(systemName: "questionmark.circle.fill")
                            .font(.title2)
                            .foregroundStyle(Color.accentColor)
                        Text("Keep downloading while we show you around?")
                            .font(.headline)
                        Spacer()
                        Button("Skip Step") { intro.keepWatching(skipped: true) }
                        Button("Keep Watching") {
                            intro.keepWatching(skipped: false)
                        }
                        Button("Yes, Show Me Around") { intro.showAround() }
                            .keyboardShortcut(.defaultAction)
                    }
                    .padding(14)
                    .background(.regularMaterial,
                                in: RoundedRectangle(cornerRadius: 12))
                    .padding(.horizontal, 20)
                    .transition(.move(edge: .bottom).combined(with: .opacity))
                }
                ScreenFoot {
                    EmptyView()
                } trailing: {
                    Button("Skip Step") { intro.showAround(skipped: true) }
                    Button("Continue to Tour") { intro.showAround() }
                        .disabled(!intro.batchDone)
                        .keyboardShortcut(intro.batchDone && !intro.askKeep
                                          ? .defaultAction : nil)
                }
            }
        }
    }
}

private struct OverallBar: View {
    let intro: Onboarding

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            if let f = intro.overall {
                ProgressView(value: f)
                Text("\(Int(f * 100))% of everything")
                    .font(.caption.monospacedDigit())
                    .foregroundStyle(.secondary)
            } else if intro.batchDone {
                ProgressView(value: 1)
            } else {
                ProgressView()
                    .progressViewStyle(.linear)
                Text("Starting…")
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
        }
    }
}

private struct DownloadRowView: View {
    let intro: Onboarding
    let row: Onboarding.Row

    var body: some View {
        let style = ByteCountFormatStyle(style: .file)
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                Text(verbatim: row.name).font(.headline)
                Spacer()
                Text(verbatim: stateText)
                    .font(.caption)
                    .foregroundStyle(row.state == .failed ? .red : .secondary)
                Text(verbatim: row.bytes.formatted(style))
                    .font(.caption.monospacedDigit())
                    .foregroundStyle(.secondary)
                buttons
            }
            switch row.state {
            case .downloading:
                if let f = row.fraction {
                    ProgressView(value: f)
                } else {
                    ProgressView().progressViewStyle(.linear)
                }
            case .ready: ProgressView(value: 1)
            default: EmptyView()
            }
            if row.state == .downloading, !row.detail.isEmpty {
                Text(verbatim: row.detail)
                    .font(.caption)
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                    .truncationMode(.middle)
            }
        }
        .padding(10)
        .background(Color.primary.opacity(0.04),
                    in: RoundedRectangle(cornerRadius: 10))
    }

    private var stateText: String {
        switch row.state {
        case .queued: String(localized: "Queued")
        case .downloading: String(localized: "Downloading")
        case .paused: String(localized: "Paused")
        case .failed: String(localized: "Failed")
        case .ready: String(localized: "Ready")
        }
    }

    @ViewBuilder
    private var buttons: some View {
        switch row.state {
        case .downloading, .queued:
            Button("Pause") { intro.pause(row.id) }.controlSize(.small)
            Button("Cancel Download") { intro.cancel(row.id) }
                .controlSize(.small)
        case .paused:
            Button("Resume") { intro.resume(row.id) }.controlSize(.small)
            Button("Cancel Download") { intro.cancel(row.id) }
                .controlSize(.small)
        case .failed:
            Button("Retry") { intro.retry(row.id) }.controlSize(.small)
        case .ready:
            EmptyView()
        }
    }
}

// MARK: - The chip

/// The intro's downloads in the editor's lower right while the tour runs
/// and after: their progress -- done, or a failure to retry -- the same
/// jobs as the card; a click opens their details.
struct OnboardingChip: View {
    @Bindable var intro: Onboarding

    var body: some View {
        if intro.chip {
            VStack(alignment: .trailing, spacing: 8) {
                if intro.chipOpen {
                    details
                        .transition(.move(edge: .bottom)
                            .combined(with: .opacity))
                }
                Button { intro.toggleChip() } label: {
                    HStack(spacing: 8) {
                        if intro.batchFailed > 0 {
                            Image(systemName: "exclamationmark.triangle.fill")
                                .foregroundStyle(.orange)
                        } else if intro.batchDone {
                            Image(systemName: "checkmark.circle.fill")
                                .foregroundStyle(.green)
                        } else if let f = intro.overall {
                            ProgressView(value: f)
                                .progressViewStyle(.circular)
                                .controlSize(.small)
                        } else {
                            ProgressView().controlSize(.small)
                        }
                        Text(verbatim: summary)
                            .font(.callout)
                            .lineLimit(1)
                    }
                    .padding(.horizontal, 12)
                    .frame(height: 34)
                    .background(.regularMaterial, in: Capsule())
                    .overlay(Capsule().strokeBorder(.quaternary))
                    .contentShape(Capsule())
                }
                .buttonStyle(.plain)
                .help("Your downloads")
                .tourTarget("intro.chip")
            }
            .padding(16)
        }
    }

    private var summary: String {
        if intro.batchFailed > 0 {
            return String(localized: "\(intro.batchFailed) download failed")
        }
        if intro.batchDone { return String(localized: "Downloads ready") }
        if let f = intro.overall {
            return String(localized: "Downloading · \(Int(f * 100))%")
        }
        return String(localized: "Downloading…")
    }

    private var details: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack {
                Text("Downloads").font(.headline)
                Spacer()
                Button { intro.toggleChip() } label: {
                    Image(systemName: "xmark.circle.fill")
                        .font(.system(size: 15))
                        .foregroundStyle(.secondary)
                }
                .buttonStyle(.plain)
                .help("Close download details")
                .tourTarget("intro.chip.close")
            }
            ForEach(intro.rows) { r in
                DownloadRowView(intro: intro, row: r)
            }
            if intro.batchDone && intro.tour == nil {
                Button("Done") { intro.closeChip() }
            }
        }
        .padding(12)
        .frame(width: 420)
        .background(.regularMaterial,
                    in: RoundedRectangle(cornerRadius: 14,
                                         style: .continuous))
        .shadow(color: .black.opacity(0.18), radius: 10, y: 4)
    }
}

// MARK: - The tour's script

/// The tour's steps for the uses chosen, in the plan's order: where the
/// downloads are (the chip), Capabilities; then GEN -- the prompt, the
/// generation card, each use's own rows, Tune, the Scratch Tray -- and
/// EDIT -- the Prompt Editor, the Agent, the Timeline, the inspector --
/// the card and Tune walked on Gen alone; Replay Intro to finish. Steps
/// that run something -- Start, Enhance, a download -- are DEMONSTRATED:
/// the click is the tour's, nothing is made.
@MainActor
enum TourScript {
    /// What each group of Custom's panel holds, in a few words.
    static func tuneWords(_ key: String) -> String? {
        switch key {
        case "steps": String(localized: "Steps: how many, and the methods that make a clip in a few -- HyperFlow, Pika H3 Flex, pi-H3, HyperFlow H3 Flash, TaoMate.")
        case "twoPass": String(localized: "Two passes: a smaller draft, enlarged and then refined at the size -- by the model itself, by NVIDIA's 2K refiners, or by DWD UltraFrame.")
        case "weights": String(localized: "LoRAs and checkpoints: drop your own LoRAs, or a DiT or VAE -- a community fine-tune, a Draw Things file -- on this panel, and choose which run and how strongly. Acceleration picks a few-step LoRA.")
        case "attention": String(localized: "Attention: faster ways to attend -- SageAttention, Sol, the VDN branch -- each a little less exact.")
        case "compute": String(localized: "Compute: int8 on the M5's matrix cores, a share for the Neural Engine -- faster, nearly the same result.")
        case "schedule": String(localized: "Schedule: the noise schedule's shifts, and the model's other numbers.")
        case "preview": String(localized: "Preview: the live preview while it works; off, a little faster.")
        default: nil
        }
    }

    /// What a family of Capabilities does, in a few words -- those the
    /// tour stops at; nil the rest.
    static func familyWords(_ id: String) -> String? {
        switch id {
        case "minimax-h3": String(localized: "Generate and edit video and images.")
        case "qwen-image-21": String(localized: "Generate and edit images.")
        case "krea2": String(localized: "Generate images.")
        case "yue2": String(localized: "Make songs from prompts and lyrics.")
        case "moss-tts": String(localized: "Generate speech and match a voice.")
        case "helpers": String(localized: "Assist with prompts, agent work, and video summaries.")
        case "micro-agents": String(localized: "Run small tasks such as naming.")
        case "upscalers": String(localized: "Enlarge images and video.")
        case "rife": String(localized: "Add frames for smoother motion.")
        case "listen": String(localized: "Transcribe audio and detect sound events.")
        case "separate": String(localized: "Separate vocals, backing, and accompaniment.")
        // The rest are passed over: a stop each was too many.
        default: nil
        }
    }

    static func steps(uses: [Onboarding.UseCase], collapsed: Bool,
                      demo m: AppModel) -> [TourStep] {
        var s: [TourStep] = []
        // The chapter the steps added now are of: Skip Chapter passes
        // over what is left of it.
        var chapter = ("", "")
        func add(_ t: TourStep) {
            var t = t
            t.chapter = chapter.0
            t.chapterTitle = chapter.1
            s.append(t)
        }
        let closeSettings: @MainActor () -> Void = {
            settingsWindow?.performClose(nil)
        }
        // The navigation bar hidden (☰): Settings' button is in it --
        // shown again first. Done at once where it is shown.
        var navs = 0
        func showNav() {
            navs += 1
            add(TourStep(id: "nav.show.\(navs)", target: "title.nav",
                         text: String(localized: "The navigation bar is hidden. ☰ in the title bar shows it again (⌃⌘N): Edit, View, Atlas and Settings down the window's left. Click it."),
                         action: .until { m.navOpen }))
        }
        let settingsOpen: @MainActor @Sendable () -> Bool = {
            settingsWindow != nil
        }
        let page = { (raw: String) in
            EditorWindows.shared.menuModel.settingsHistory.current.raw == raw
        }

        // Where the downloads are.
        chapter = ("downloads", String(localized: "Your downloads"))
        if collapsed {
            add(TourStep(id: "chip", target: "intro.chip",
                              text: String(localized: "Click here to check your download."),
                              action: .until { Onboarding.shared.chipOpen }))
            add(TourStep(id: "chip.close", target: "intro.chip.close",
                              text: String(localized: "Close download details. The chip stays here while your models download."),
                              action: .until { !Onboarding.shared.chipOpen },
                              requires: ["chip"],
                              wrapUp: {
                                  if Onboarding.shared.chipOpen {
                                      Onboarding.shared.toggleChip()
                                  }
                              }))
        }

        // A. Capabilities.
        chapter = ("capabilities", String(localized: "Capabilities"))
        showNav()
        add(TourStep(id: "settings", target: "nav.settings",
                          text: String(localized: "Settings: every model Valtz runs, and how it runs them. Open it."),
                          action: .until(settingsOpen)))
        add(TourStep(id: "capabilities", target: "settings.capabilities",
                          text: String(localized: "Capabilities: the model families, what each makes on this Mac, and their files."),
                          action: .until { page("capabilities") },
                          requires: ["settings"]))
        let caps = ["settings", "capabilities"]
        if (m.capabilityTree?.downloadSources?.count ?? 0) > 1 {
            add(TourStep(id: "caps.source", target: "caps.source",
                              text: String(localized: "Download From: Hugging Face, or a mirror such as ModelScope. The files are the same either way."),
                              action: .demonstrate, requires: caps))
        }
        add(TourStep(id: "caps.rescan", target: "caps.rescan",
                          text: String(localized: "Rescan looks again for models you put in place yourself."),
                          action: .demonstrate, requires: caps))
        for f in m.capabilityTree?.families ?? [] {
            guard let words = familyWords(f.id) else { continue }
            add(TourStep(id: "family.\(f.id)",
                              target: "caps.family.\(f.id)",
                              text: "\(f.name) — \(words) " + String(localized: "Click to open or close it."),
                              requires: caps))
        }
        // A model's row, shown on the first use's starter.
        if let starter = Onboarding.shared.plan?.uses.first?.model,
           !starter.isEmpty {
            let installed = m.capabilityTree?.families.flatMap(\.members)
                .first { $0.model == starter }?.state == "installed"
            add(TourStep(id: "caps.download",
                              target: "caps.member.\(starter)."
                                  + (installed ? "finder" : "download"),
                              text: installed
                              ? String(localized: "Show in Finder: where a model's files are. The rows' Pause, Resume and Cancel appear while one downloads.")
                              : String(localized: "Download: a model's files, into the models folder. While it comes down, Pause, Resume and Cancel are here."),
                              action: .demonstrate, requires: caps))
            add(TourStep(id: "caps.link", target: "caps.member.\(starter).link",
                              text: String(localized: "Link: use a model from where it already is -- ComfyUI's, Draw Things', any folder -- its files checked first."),
                              action: .demonstrate, requires: caps))
        }
        add(TourStep(id: "settings.close", target: "settings.close",
                          text: String(localized: "Close Settings."),
                          action: .until { !settingsOpen() },
                          requires: ["settings"], wrapUp: closeSettings))

        // B. GEN (DESIGN §10a Gen): where things are made -- the prompt,
        // the generation card, each use's rows, Tune, the Scratch Tray.
        // The card and Tune are walked here alone: Edit's are the same.
        chapter = ("gen", String(localized: "Gen: Making"))
        showNav()
        let onGen: @MainActor @Sendable () -> Bool = {
            m.genMode && m.screen == .editor
        }
        add(TourStep(id: "gen.screen", target: "nav.gen",
                     text: String(localized: "Gen: where things are made. Try prompts, models, batches and seeds; what is made waits in the Scratch Tray until you accept it into the project. Click it."),
                     action: .until(onGen),
                     wrapUp: { if !onGen() { m.showGen() } }))
        add(TourStep(id: "attach", target: "prompt.attach",
                          text: String(localized: "The paperclip attaches pictures, clips and sounds: a file, the microphone, the system's audio, the camera."),
                          action: .demonstrate))
        add(TourStep(id: "enhance", target: "prompt.enhance",
                          text: String(localized: "Enhance: a helper writes your words out in full for the model, for you to apply or reject. On an empty prompt it lays out the model's template, if the model has one."),
                          action: .demonstrate))
        add(TourStep(id: "gen.open", target: "gen.header",
                          text: String(localized: "The generation settings: the model, the size, how fast or how fine."),
                          action: .until { m.openPanel == .generate }))
        let gen = ["gen.open"]
        add(TourStep(id: "gen.model", target: "gen.row.model",
                          text: String(localized: "Model: Auto picks the best one here; choose one yourself, or Add Model… to get another."),
                          action: .demonstrate, requires: gen))
        add(TourStep(id: "gen.favor", target: "gen.row.favor",
                          text: String(localized: "Favor: Fast, Med or Fine -- speed or quality -- or Tune, every setting yours: steps, attention, LoRAs, checkpoints."),
                          action: .demonstrate, requires: gen))
        add(TourStep(id: "gen.seed", target: "gen.row.seed",
                          text: String(localized: "Seed: the same seed and words make the same result; the dice pick a new one."),
                          action: .demonstrate, requires: gen))
        add(TourStep(id: "gen.start", target: "gen.start",
                          text: String(localized: "Start makes it; Stop beside it ends it. Its arrow makes a batch -- up to nine at once, each with its own seed -- and says where it runs. In the tour nothing is made."),
                          action: .demonstrate))

        // Each use's own, on Gen. Their rows are the generation card's:
        // opened again where it was shut -- a step done at once where it
        // is open.
        var reopened = 0
        func card() -> String {
            reopened += 1
            let id = "gen.again.\(reopened)"
            add(TourStep(id: id, target: "gen.header",
                              text: String(localized: "Open the generation settings again."),
                              action: .until { m.openPanel == .generate }))
            return id
        }
        var audioShown = false
        for u in uses {
            switch u {
            case .image:
                chapter = ("image", String(localized: "Image Generation"))
                add(TourStep(id: "image.tab", target: "tab.image",
                                  text: String(localized: "The Image tab: pictures from words -- or, with a picture in the row, an edit of it."),
                                  action: .until { m.modality == .image }))
                let open = card()
                add(TourStep(id: "image.size", target: "gen.row.size",
                                  text: String(localized: "Size: a preset, or your own width and height. Aspect Ratio above shapes it."),
                                  action: .demonstrate,
                                  requires: [open, "image.tab"]))
            case .video:
                chapter = ("video", String(localized: "Video Generation"))
                add(TourStep(id: "video.tab", target: "tab.video",
                                  text: String(localized: "The Video tab: a clip and its sound, from words, or opening and ending on pictures."),
                                  action: .until { m.modality == .video }))
                let open = card()
                add(TourStep(id: "video.length", target: "gen.row.length",
                                  text: String(localized: "Length: a preset, or seconds or frames of your own."),
                                  action: .demonstrate,
                                  requires: [open, "video.tab"]))
            case .voice, .music:
                chapter = u == .voice
                    ? ("voice", String(localized: "Voice Generation"))
                    : ("music", String(localized: "Music Generation"))
                if !audioShown {
                    audioShown = true
                    add(TourStep(id: "audio.tab", target: "tab.audio",
                                      text: String(localized: "The Audio tab: speech and songs."),
                                      action: .until { m.modality == .audio }))
                }
                let open = card()
                add(TourStep(
                    id: "audio.model.\(u.rawValue)", target: "gen.row.model",
                    text: u == .voice
                    ? String(localized: "For speech, choose a speech model here. A sound in the row is the voice it speaks in.")
                    : String(localized: "For a song, choose a song model here: the prompt is its style, then lyrics under [Verse] and [Chorus]."),
                    action: .demonstrate, requires: [open, "audio.tab"]))
            case .agent:
                // The Agent works on the project: Edit's (below).
                break
            }
        }

        // Tune: Custom's panel -- weights of one's own, how it is
        // accelerated -- shown on MiniMax H3 FL2VA's, downloaded or not
        // (the demo window's model for it alone, put back after).
        let tuneModel = "minimax-h3-fl2va"
        if let info = m.core?.tuning(model: tuneModel,
                                     preference: "balanced", edit: false,
                                     continues: false, overrides: [:]) {
            chapter = ("tune", String(localized: "Tune"))
            final class Before { var p: Preference?; var mod: Modality? }
            let before = Before()
            let restore: @MainActor () -> Void = {
                guard m.tourModel != nil else { return }
                m.showsTuning = false
                m.tourModel = nil
                if let p = before.p { m.preference = p }
                if let o = before.mod { m.setModality(o) }
            }
            var open = TourStep(id: "tune.card", target: "gen.header",
                                text: String(localized: "Open the generation settings again."),
                                action: .until { m.openPanel == .generate })
            open.enter = {
                if m.tourModel == nil {
                    before.p = m.preference
                    before.mod = m.modality
                }
                m.setModality(.video)
                m.tourModel = tuneModel
            }
            add(open)
            add(TourStep(id: "tune.open", target: "gen.favor.custom",
                         text: String(localized: "Tune: every setting of the model yours -- here MiniMax H3 FL2VA's, shown whether or not it is downloaded. Click Tune."),
                         action: .until { m.showsTuning },
                         requires: ["tune.card"]))
            for g in TuningPanel.groupKeys(info) {
                guard let words = tuneWords(g) else { continue }
                add(TourStep(id: "tune.\(g)", target: "tune.group.\(g)",
                             text: words, action: .demonstrate,
                             requires: ["tune.open"]))
            }
            add(TourStep(id: "tune.close", target: "gen.favor.custom",
                         text: String(localized: "Click Tune again to close it. Fast, Med and Fine are these settings chosen for you; the panel's Start from puts one back."),
                         action: .until {
                             guard !m.showsTuning else { return false }
                             restore()
                             return true
                         },
                         requires: ["tune.open"], wrapUp: restore))
        }

        // The card's MEMORY -- [ M | 1 | 2 | 3 ] at its top right -- after
        // Tune, whose values it keeps, before the card is left. Shown,
        // not done: the person's own slots are left as they are.
        chapter = ("memory", String(localized: "tour.memory",
                                    defaultValue: "Memory"))
        // Its own step to open the card: done at once where Tune left
        // it open; a Tune chapter skipped does not pass this one over.
        let memoryCard = card()
        add(TourStep(id: "gen.memory", target: "gen.memory",
                     text: String(localized: "Memory: three slots of this card's settings for each tab -- the model, Favor and Tune's values, the size, the length, the seed. They are yours, kept across projects and windows."),
                     action: .demonstrate, requires: [memoryCard]))
        add(TourStep(id: "gen.memory.store", target: "gen.memory.m",
                     text: String(localized: "To keep the settings: click M, then a number. M stays dark until you pick one."),
                     action: .demonstrate, requires: [memoryCard]))
        add(TourStep(id: "gen.memory.recall", target: "gen.memory.slot",
                     text: String(localized: "A number puts its settings back in one click; a slot drawn solid holds some, a dim one is empty. With ⌘ held over M it reads MC: MC, then a number, empties that slot."),
                     action: .demonstrate, requires: [memoryCard]))

        // What Gen makes: the Scratch Tray, the Asset Library behind it.
        chapter = ("tray", String(localized: "The Scratch Tray"))
        add(TourStep(id: "gen.tray", target: "gen.tray",
                     text: String(localized: "The Scratch Tray: what Gen makes lands here, for now. On a result, the tick accepts it into the project with its prompt and references, the eye puts it on the stage -- several at once, two compared -- and the trash removes it. Its Prompts view loads any prompt you used back into the box."),
                     action: .demonstrate, requires: ["gen.screen"]))
        add(TourStep(id: "gen.library", target: "gen.library",
                     text: String(localized: "Behind it, the Asset Library: the project's media, to look at or to use as references. Click its title."),
                     action: .until { m.genShelf == .library },
                     requires: ["gen.screen"],
                     wrapUp: { m.setGenShelf(.tray) }))
        add(TourStep(id: "gen.tray.back", target: "gen.tray",
                     text: String(localized: "Click the Scratch Tray's title to bring it to the front again."),
                     action: .until { m.genShelf == .tray },
                     requires: ["gen.library"],
                     wrapUp: { m.setGenShelf(.tray) }))

        // Gen's STAGE and its title bar, on the demo's two tray pictures:
        // Export, Markup and its tools, a second picture put on, the
        // compare and its modes, then Clear Stage.
        let pics = Onboarding.shared.demoTrayPictures
        if pics.count >= 2 {
            let first = pics[0], second = pics[1]
            chapter = ("stage", String(localized: "Gen's Stage"))
            var export = TourStep(
                id: "gen.export", target: "gen.title.export",
                text: String(localized: "A picture from the tray is on the stage. Export writes what is on the stage to files -- each picture, clip or sound."),
                action: .demonstrate, requires: ["gen.screen"])
            // The first picture alone on the stage.
            export.enter = {
                guard m.genStage != [first] else { return }
                m.clearGenStage()
                m.sendToGenStage(first)
            }
            add(export)
            let markupOff: @MainActor () -> Void = {
                if m.genMarkupCopy != nil { m.endGenMarkup() }
            }
            add(TourStep(id: "gen.markup", target: "gen.title.markup",
                         text: String(localized: "Markup draws on a copy of the picture on the stage; the original is kept. Click Markup."),
                         action: .until { m.genMarkupCopy != nil },
                         requires: ["gen.screen"]))
            add(TourStep(id: "gen.markup.tools", target: "markup.bar",
                         text: String(localized: "The markup tools: select, brush and eraser, lines and shapes, the pen, text, the eyedropper, colours and effects. What you draw goes on the copy."),
                         action: .demonstrate, requires: ["gen.markup"]))
            add(TourStep(id: "gen.markup.done", target: "gen.title.markup",
                         text: String(localized: "Click Markup again when you are done: the marked-up copy goes to the Scratch Tray. Nothing drawn, no copy."),
                         action: .until { m.genMarkupCopy == nil },
                         requires: ["gen.markup"], wrapUp: markupOff))
            add(TourStep(id: "gen.stage.add", target: "gen.tile.\(second)",
                         text: String(localized: "Put a second picture on the stage beside it: double-click it in the tray, or click the eye on it."),
                         action: .until { m.genStage.contains(second) },
                         requires: ["gen.screen"],
                         wrapUp: {
                             markupOff()
                             if !m.genStage.contains(second) {
                                 m.sendToGenStage(second)
                             }
                         }))
            let compareOff: @MainActor () -> Void = {
                if m.genCompare { m.toggleGenCompare() }
            }
            var compare = TourStep(
                id: "gen.compare", target: "gen.title.compare",
                text: String(localized: "Compare: two pictures alone on the stage, laid over each other. Click Compare."),
                action: .until { m.genCompare }, requires: ["gen.screen"])
            // The two on the stage, the step before skipped or not.
            compare.enter = {
                if m.genMarkupCopy != nil { m.endGenMarkup() }
                if !m.genStage.contains(second) { m.sendToGenStage(second) }
            }
            add(compare)
            add(TourStep(id: "gen.compare.tools", target: "gen.compare.bar",
                         text: String(localized: "The compare's modes: A or B alone, side by side, one over the other, a wipe to drag across -- either way, its line shown or hidden -- and the difference. A and B swap places too."),
                         action: .demonstrate, requires: ["gen.compare"]))
            add(TourStep(id: "gen.compare.off", target: "gen.title.compare",
                         text: String(localized: "Click Compare again to turn it off: the two pictures side by side again."),
                         action: .until { !m.genCompare },
                         requires: ["gen.compare"], wrapUp: compareOff))
            add(TourStep(id: "gen.stage.clear", target: "gen.title.clear",
                         text: String(localized: "Clear Stage takes everything off the stage. Nothing is deleted: the tray keeps it."),
                         action: .until { m.genStage.isEmpty },
                         requires: ["gen.screen"],
                         wrapUp: {
                             markupOff()
                             compareOff()
                             m.clearGenStage()
                         }))
        }

        // C. EDIT: the project itself -- the same prompt and settings,
        // what is made going into it.
        chapter = ("edit", String(localized: "Edit: The Project"))
        showNav()
        let onEdit: @MainActor @Sendable () -> Bool = {
            !m.genMode && m.screen == .editor && !m.viewOnly
        }
        add(TourStep(id: "edit.screen", target: "nav.edit",
                     text: String(localized: "Edit: the project itself -- timelines and pages, layers and markup, looks and keyframes. The prompt and its settings are Gen's; what is made here goes into the project. Click it."),
                     action: .until(onEdit),
                     wrapUp: { if !onEdit() { m.show(.editor) } }))
        add(TourStep(id: "editor", target: "prompt.editor",
                          text: String(localized: "The Prompt Editor: your prompt the window's height, several prompts in tabs."),
                          action: .until { m.promptImmersive },
                          requires: ["edit.screen"]))
        add(TourStep(id: "editor.back", target: "prompt.editor.back",
                          text: String(localized: "Back to the prompt."),
                          action: .until { !m.promptImmersive },
                          requires: ["editor"],
                          wrapUp: {
                              if m.promptImmersive {
                                  withAnimation(AppModel.motion) {
                                      m.exitImmersivePrompt()
                                  }
                              }
                          }))
        if uses.contains(.agent) {
            add(TourStep(id: "agent.tab", target: "tab.agent",
                         text: String(localized: "The Agent tab: ask for work on the document -- a deck, a cut of your clips -- and watch it, step by step."),
                         action: .until { m.modality == .agent },
                         requires: ["edit.screen"]))
        }

        // The Timeline, in the prompt's place, and back.
        chapter = ("timeline", String(localized: "Timeline"))
        add(TourStep(id: "timeline", target: "timeline.open",
                          text: String(localized: "This switch puts the Timeline in the prompt's place (⇧⌘T): your clips, pictures and sounds in time. Click it."),
                          action: .until { m.composerShowsTimeline }))
        let tl = ["timeline"]
        // The scissors taken up, the selected clip (the demo's two
        // seconds) cut where it is clicked, the scissors put away.
        final class Layers { var before = 0 }
        let layers = Layers()
        let count = { m.activeComposition?.layers?.count ?? 0 }
        add(TourStep(id: "timeline.scissors",
                          target: "timeline.scissors",
                          text: String(localized: "The scissors cut a clip in two. Click them to take them up."),
                          action: .until { m.timelineCutting },
                          requires: tl,
                          wrapUp: { m.timelineCutting = false }))
        var cut = TourStep(id: "timeline.cut", target: "timeline.selected",
                           text: String(localized: "The selected clip: click it where it should be cut. It becomes two parts, one on a layer of its own above."),
                           action: .until { count() > layers.before },
                           requires: ["timeline.scissors"],
                           wrapUp: { m.timelineCutting = false })
        cut.enter = {
            // The demo's clip the one selected; what it holds counted.
            if let l = Onboarding.shared.demoClipLayer, m.selectedLayer != l {
                m.selectLayer(l)
                // The player inside it (it starts a second in): the
                // stage shows the clip, not "before its start".
                m.seekVideo(to: 24 + Onboarding.clipFrames / 2)
            }
            layers.before = count()
        }
        add(cut)
        add(TourStep(id: "timeline.scissors.away",
                          target: "timeline.scissors",
                          text: String(localized: "Click the scissors again to put them away. Outside the tour, S takes them up and puts them away."),
                          action: .until { !m.timelineCutting },
                          requires: ["timeline.scissors"],
                          wrapUp: { m.timelineCutting = false }))
        add(TourStep(id: "timeline.tracks",
                          target: "timeline.tracks",
                          text: String(localized: "Track view: layers that follow one another in one track; again, a row each."),
                          requires: tl))
        add(TourStep(id: "timeline.zoom",
                          target: "timeline.zoomin",
                          text: String(localized: "Zoom in; beside it zoom out, and the whole timeline."),
                          requires: tl))
        add(TourStep(id: "timeline.play", target: "timeline.play",
                          text: String(localized: "Play. Around it: event to event, frame by frame, fast."),
                          requires: tl))
        add(TourStep(id: "timeline.back", target: "timeline.close",
                          text: String(localized: "This switch brings the prompt back in the Timeline's place (⇧⌘P). Click it."),
                          action: .until { !m.composerShowsTimeline },
                          requires: tl,
                          wrapUp: {
                              if m.composerShowsTimeline {
                                  m.showTimeline(false)
                              }
                          }))

        // D. The inspector.
        chapter = ("inspector", String(localized: "The Inspector"))
        add(TourStep(id: "inspector", target: "title.inspector",
                          text: String(localized: "The inspector: Information about what is on the stage, and Assets -- everything the project holds."),
                          action: .until { m.inspectorOpen }))
        // Assets in sight: picked -- or, the sections stacked, unfolded --
        // done at once where it shows already.
        let assetsShown: @MainActor @Sendable () -> Bool = {
            m.inspectorStacked ? !m.inspectorFolded.contains(.assets)
                               : m.inspectorTab == .assets
        }
        add(TourStep(id: "inspector.assets",
                          target: m.inspectorStacked
                              ? "inspector.header.assets" : "inspector.picker",
                          text: m.inspectorStacked
                          ? String(localized: "The sections are stacked, and Assets is folded: click its header to open it.")
                          : String(localized: "Choose Assets: everything the project holds -- what you import, and all that is made."),
                          action: .until(assetsShown),
                          requires: ["inspector"]))
        // Two drags shown by arrows, not done: two different things.
        add(TourStep(id: "inspector.drag.stage", target: "inspector.assets",
                          text: String(localized: "Drag an asset onto the stage -- or onto the Timeline -- and it goes INTO what you are working on: a new layer of the picture or the clip. No need to drag one now: click here to go on."),
                          action: .demonstrate,
                          requires: ["inspector", "inspector.assets"],
                          arrowsTo: ["stage"]))
        add(TourStep(id: "inspector.drag.prompt", target: "inspector.assets",
                          text: String(localized: "Drag an asset into the prompt box and it joins the REFERENCE ROW above your words: a picture to edit, or a picture, clip or sound the model draws on -- mention it in your words. No need to drag one now: click here to go on."),
                          action: .demonstrate,
                          requires: ["inspector", "inspector.assets"],
                          arrowsTo: ["prompt.box"]))

        // E. The end: Settings' Intro page, where it is played again.
        chapter = ("end", String(localized: "Replay Intro"))
        showNav()
        add(TourStep(id: "end.settings", target: "nav.settings",
                          text: String(localized: "One last thing: open Settings."),
                          action: .until(settingsOpen)))
        add(TourStep(id: "end.intro", target: "settings.intro",
                          text: String(localized: "Intro: when you last saw this tour."),
                          action: .until { page("intro") },
                          requires: ["end.settings"]))
        add(TourStep(id: "end", target: "intro.replay",
                          text: String(localized: "Replay Intro shows it all again, any time -- Help › Replay Intro too. Hover over a button to see what it does. Click here to finish."),
                          action: .demonstrate,
                          requires: ["end.settings", "end.intro"]))
        return s
    }

    /// Settings' window, when it is on screen.
    static var settingsWindow: NSWindow? {
        NSApp.windows.first {
            $0.isVisible && ($0.identifier?.rawValue
                .contains("Settings") ?? false)
        }
    }
}

extension Onboarding {
    /// The snapshot hooks' line after each intro step (VALTZ_SNAPSHOT_
    /// INTRO): the session, the tour's step, its target and the bubble
    /// where they lie (screen points), the steps skipped, the chip.
    func hookSummary(_ step: String) -> String {
        let t: TourEngine? = TourEngine.active
        var target = "-"
        var bubble = "-"
        if let t, let st = t.current {
            if let found = TourTargets.shared.find(st.target,
                                                   editor: t.editor) {
                let r: CGRect = found.0.convertToScreen(found.1)
                target = "\(st.target)@\(Int(r.minX)),\(Int(r.minY)),"
                    + "\(Int(r.width))x\(Int(r.height))#"
                    + "\(found.0.windowNumber)"
            } else {
                target = "\(st.target):missing"
            }
        }
        if let b = NSApp.windows.first(where: {
            $0 is TourBubblePanel && $0.isVisible }) {
            let f: CGRect = b.frame
            bubble = "\(Int(f.minX)),\(Int(f.minY)),"
                + "\(Int(f.width))x\(Int(f.height))"
        }
        var tour = "-"
        if let t {
            tour = "\(t.index + 1)/\(t.count):\(t.current?.id ?? "-")"
        }
        var todo = "-"
        if let p = plan {
            let gb = Double(p.downloadBytes) / 1e9
            todo = "\(p.toDownload.count):"
                + String(format: "%.1f", gb) + "GB"
                + (p.destination.short ? ":short" : "")
        }
        let skipped: String = t?.skipped.sorted()
            .joined(separator: ",") ?? "-"
        let usesText: String = uses.map(\.rawValue)
            .joined(separator: ",")
        return "snapshot: intro \(step) open=\(open) screen=\(screen) "
            + "uses=\(usesText) todo=\(todo) tour=\(tour) "
            + "target=\(target) bubble=\(bubble) skipped=\(skipped) "
            + "chip=\(chip)/\(chipOpen) "
            + "settings=\(TourScript.settingsWindow != nil) "
            + "editors=\(EditorWindows.shared.models.count) "
            + "demo=\(demo != nil) state=\(UserDefaults.standard.string(forKey: Self.stateKey) ?? "-")"
    }
}

extension Onboarding {
    /// A click posted at the tour's current target (`onTarget`), or
    /// elsewhere in its window -- through the app's event queue, so the
    /// tour's gate sees it as a person's.
    func hookClick(onTarget: Bool) {
        guard let t = TourEngine.active, let st = t.current,
              let found = TourTargets.shared.find(st.target,
                                                  editor: t.editor) else {
            return
        }
        let w: NSWindow = found.0
        let r: CGRect = found.1
        let p = onTarget ? CGPoint(x: r.midX, y: r.midY)
                         : CGPoint(x: 30, y: w.frame.height / 2)
        // Real times: a SwiftUI tap gesture (the Gen panels' titles)
        // takes no press and release both at 0; a Button does.
        let now = ProcessInfo.processInfo.systemUptime
        for (i, type) in [NSEvent.EventType.leftMouseDown, .leftMouseUp]
            .enumerated() {
            if let ev = NSEvent.mouseEvent(
                with: type, location: p, modifierFlags: [],
                timestamp: now + Double(i) * 0.05,
                windowNumber: w.windowNumber, context: nil, eventNumber: 0,
                clickCount: 1, pressure: 1) {
                NSApp.postEvent(ev, atStart: false)
            }
        }
    }

    /// The intro's window if open, else the tour's target's window, drawn
    /// with its child windows to `path`.
    func hookDraw(_ path: String) {
        var w: NSWindow?
        if open {
            w = window
        } else if let t = TourEngine.active, let st = t.current {
            w = TourTargets.shared.find(st.target, editor: t.editor)?.0
                ?? demo?.editorWindow
        } else {
            w = demo?.editorWindow ?? host.editorWindow
        }
        if let w { Self.drawWithChildren(w, to: path) }
    }

    /// A window drawn by AppKit with its child windows over it, where
    /// they lie -- the tour's dimmed layer and bubble -- to a PNG.
    static func drawWithChildren(_ w: NSWindow, to path: String) {
        guard let root = w.contentView?.superview else { return }
        let size = root.bounds.size
        guard let rep = root.bitmapImageRepForCachingDisplay(
            in: root.bounds) else { return }
        root.cacheDisplay(in: root.bounds, to: rep)
        let img = NSImage(size: size)
        img.addRepresentation(rep)
        let out = NSImage(size: size)
        out.lockFocus()
        img.draw(in: CGRect(origin: .zero, size: size))
        for c in w.childWindows ?? [] where c.isVisible {
            guard let v = c.contentView,
                  let r = v.bitmapImageRepForCachingDisplay(in: v.bounds)
            else { continue }
            v.cacheDisplay(in: v.bounds, to: r)
            let ci = NSImage(size: v.bounds.size)
            ci.addRepresentation(r)
            let o = CGPoint(x: c.frame.minX - w.frame.minX,
                            y: c.frame.minY - w.frame.minY)
            ci.draw(in: CGRect(origin: o, size: c.frame.size))
        }
        out.unlockFocus()
        if let tiff = out.tiffRepresentation,
           let b = NSBitmapImageRep(data: tiff),
           let png = b.representation(using: .png, properties: [:]) {
            try? png.write(to: URL(fileURLWithPath: path))
        }
    }

}
