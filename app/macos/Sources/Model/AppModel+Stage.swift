import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: A clip's stack played; the viewers, layer looks, canvas and
// timeline, history on the stage.

extension AppModel {
    // MARK: A clip's stack, played

    /// A new plan for the clip on the stage -- with the selected layer's
    /// tracks as the panels hold them, less what a held Bypass leaves out
    /// -- or none when the clip is just itself. One at a time; changes
    /// meanwhile make one more, the newest. The old plan is let go a
    /// moment later, once frames in flight are drawn.
    func refreshStackPlan() {
        guard let core, let projectId, clipComposed,
              let clip = currentClip else {
            dropStackPlan()
            return
        }
        if stackPlanning {
            stackPlanAgain = true
            return
        }
        stackPlanning = true
        let rate = stageFrameRate
        let layer = activeLayer
        // The panels' look is the layer's they were read from
        // (loadClipTracks), as their sound is (trimLayer): laid on another
        // -- a plan made as a selected voice-over was removed, before the
        // panels read the layer then active -- that one was drawn as the
        // removed one looked, a zoomed clip at 1 (2026-11-12).
        let look = clipTracksLayer == layer ? stageClipLook : nil
        let id = clip.id
        let firstPoster = stackPlayback == nil
        // The markup objects being changed are drawn live, over it.
        let hidden = markupHiddenIds
        let painted = markup.painted
        // The selected layer's sound as the Audio panel holds it.
        let sound: Keyframes<LayerSound>? = trimLayer == layer
            && !layerSound.isEmpty ? layerSound : nil
        let started = CACurrentMediaTime()
        Task { @MainActor [weak self] in
            let made = await Task.detached {
                let live = look.map {
                    (layer: layer,
                     adjust: $0.adjust.json(rate: rate) { $0.json } as Any,
                     crop: $0.crop.json(rate: rate) as Any)
                }
                let liveSound = sound.map {
                    (layer: layer,
                     sound: $0.json(rate: rate) { $0.json } as Any)
                }
                return core.stackPlan(project: projectId, asset: id,
                                      live: live, liveSound: liveSound,
                                      hidden: hidden)
            }.value
            guard let self else {
                if let made { core.releaseStackPlan(made.plan) }
                return
            }
            self.stackPlanning = false
            self.stackPlanStats.made += 1
            self.stackPlanStats.lastMs = (CACurrentMediaTime() - started) * 1000
            if let made, self.currentClip?.id == id, self.clipComposed {
                self.stackPlanStats.appliedAt = CACurrentMediaTime()
                let old = self.stackPlayback
                // A sound's waveform drawn again for what changes it
                // (not each live volume: its mix made each time), and
                // once its values are written.
                let reshaped = old?.soundlessShape != made.soundlessShape
                    || self.stackPosterAgain
                self.stackPosterAgain = false
                self.stackPlayback = made
                if let old { self.releaseLater(old.plan) }
                // And whenever the poster asked for is still owed, or the
                // stage's picture is not of the plan's shape. A poster is
                // dropped as stale when a newer plan lands before it --
                // a clip landing on an empty stage, a canvas resized, a
                // clip placed: two plans in a row -- and the newer one,
                // of the same shape, asked for none: the card stayed laid
                // out square, posterless, or as the composition shown
                // before (the project's wide canvas over a portrait one).
                if firstPoster || reshaped || self.stackPosterOwed
                    || !self.stagePosterFits(made) {
                    // (A sound's waveform as before: its mix rendered.)
                    self.stackPosterOwed = !made.soundOnly
                    self.stackPoster(made, id)
                }
            } else if let made {
                core.releaseStackPlan(made.plan)
            }
            if self.stackPlanAgain {
                self.stackPlanAgain = false
                self.refreshStackPlan()
            } else {
                self.placeOnTrimSource()
                // A stroke painted into it is in the frames now.
                if made != nil { self.markupComposited(painted: painted) }
            }
        }
    }

    /// The stack's first frame, as the clip's poster (the layout, a drag)
    /// -- a composition of sound alone, its mix's waveform.
    func stackPoster(_ s: StackPlayback, _ id: String) {
        guard let core else { return }
        if s.soundOnly {
            guard let projectId else { return }
            Task { @MainActor [weak self] in
                let mix = await Task.detached {
                    core.renderedPath(project: projectId, asset: id)
                }.value
                guard let mix,
                      let img = await AudioWaveform.image(mix, width: 1600,
                                                          height: 400),
                      let self, self.currentClip?.id == id,
                      self.stackPlayback?.plan == s.plan else { return }
                self.stage.a = img
                self.stackPosterOwed = false
            }
            return
        }
        Task { @MainActor [weak self] in
            // Nothing on it yet (a timeline just set up): its frame, black,
            // so the stage takes the timeline's shape -- it was square.
            let img = await Task.detached {
                core.stackStill(plan: s.plan, frame: 0)
            }.value ?? Self.blankPoster(width: s.width, height: s.height)
            guard let self, let img, self.currentClip?.id == id,
                  self.stackPlayback?.plan == s.plan else { return }
            self.stage.a = img
            self.stackPosterOwed = false
        }
    }

    /// The stage's picture has the plan's frame's shape, to a pixel (the
    /// card is laid out by it: StageState.layoutAspect). A composition
    /// of sound alone's is its waveform, whatever its shape.
    func stagePosterFits(_ s: StackPlayback) -> Bool {
        guard let a = stage.a, a.width > 0, a.height > 0 else { return false }
        guard !s.soundOnly, s.width > 0, s.height > 0 else { return true }
        let want = Double(s.width) / Double(s.height)
        let w = Double(a.width), h = Double(a.height)
        return abs(h * want - w) <= 1 || abs(w / want - h) <= 1
    }

    /// A black picture of a frame's shape (its longer edge 256 pixels):
    /// what an empty timeline shows, and the stage's aspect.
    nonisolated static func blankPoster(width: Int, height: Int) -> CGImage? {
        guard width > 0, height > 0 else { return nil }
        let k = 256 / Double(max(width, height))
        let w = max(1, Int((Double(width) * k).rounded()))
        let h = max(1, Int((Double(height) * k).rounded()))
        guard let ctx = CGContext(
            data: nil, width: w, height: h, bitsPerComponent: 8,
            bytesPerRow: 0, space: CGColorSpace(name: CGColorSpace.sRGB)!,
            bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else {
            return nil
        }
        ctx.setFillColor(CGColor(gray: 0, alpha: 1))
        ctx.fill(CGRect(x: 0, y: 0, width: w, height: h))
        return ctx.makeImage()
    }

    func releaseLater(_ plan: UInt64) {
        guard let core else { return }
        Task {
            try? await Task.sleep(for: .seconds(2))
            core.releaseStackPlan(plan)
        }
    }

    /// The clip is itself again (or gone from the stage).
    func dropStackPlan() {
        guard let old = stackPlayback else { return }
        stackPlayback = nil
        releaseLater(old.plan)
        // Still on the stage: its own first frame is its poster again.
        guard clipOnStage, let url = stage.video else { return }
        Task { [weak self] in
            guard let poster = await Self.posterFrame(url) else { return }
            guard let self, self.stage.video == url,
                  self.stackPlayback == nil else { return }
            self.stage.a = poster
        }
    }

    /// The stage drawn again from the stack -- by the core, as a file is
    /// made of it, with the selected layer's values as the panels hold
    /// them (less what a held Bypass leaves out). One draw at a time;
    /// changes meanwhile make one more, the newest. `scale` < 1: at the
    /// size the viewport shows it, while the look moves (`liveScale`).
    func recomposite(scale: Double = 1) {
        guard let core, let projectId, let pic = stagePicture,
              stageComposed else { return }
        if compositing {
            compositeAgain = true
            compositeAgainScale = max(compositeAgainScale, scale)
            return
        }
        compositing = true
        let look = (layer: activeLayer,
                    adjust: shownAdjustments(adjustments),
                    crop: shownCrop)
        let id = pic.id
        // The markup objects being changed are drawn live, over it.
        let hidden = markupHiddenIds
        let page = pic.isPaged ? stagePage : 0
        let painted = markup.painted
        let began = CACurrentMediaTime()
        Task { @MainActor [weak self] in
            // Drawn by the core on the GPU into a surface the canvas shows
            // as it is; read in place where pixels are wanted.
            let made: (GPUPicture, Double)? = await Task.detached {
                let t0 = CACurrentMediaTime()
                guard let s = core.flattenSurface(
                          project: projectId, asset: id, look: look,
                          hidden: hidden, page: page, scale: scale),
                      let img = GPUPicture.cgImage(
                          over: s,
                          colorSpace: CGColorSpace(name: CGColorSpace.sRGB)!)
                else { return nil }
                return (GPUPicture(image: img, surface: s),
                        CACurrentMediaTime() - t0)
            }.value
            guard let self else { return }
            self.compositing = false
            if let (made, drew) = made, self.stagePicture?.id == id,
               self.stageComposed {
                if scale >= 1 {
                    self.showCurrent(made.image, surface: made.surface)
                    self.lookDraws.full += 1
                    self.lookDraws.shownAt = CACurrentMediaTime()
                } else if !self.showSmall(made.surface) {
                    // Not the picture it was made for: one at its size.
                    self.compositeAgain = true
                    self.compositeAgainScale = 1
                }
                self.markupComposited(painted: painted)
                // A snapshot run: each draw's time -- the core's, and
                // from the change until it is on the stage.
                if TimelineNSView.tracing {
                    print("snapshot: composite core=\(Int(drew * 1000))ms "
                          + "shown=\(Int((CACurrentMediaTime() - began) * 1000))ms "
                          + "size=\(made.image.width)x\(made.image.height)")
                }
            }
            if self.compositeAgain {
                self.compositeAgain = false
                let next = self.compositeAgainScale
                self.compositeAgainScale = 0
                self.recomposite(scale: next)
            }
        }
    }

    /// What the stage's picture is shown at -- screen pixels a picture
    /// pixel -- when under three quarters: a live draw's scale; else 1.
    /// Only for the current state in A, laid out without a crop of the
    /// stage's own.
    var liveScale: Double {
        guard !Self.liveDrawsOff, currentSlot == .a,
              stageCropPlacement == nil,
              let r = stageCanvasRect, let img = stage.a,
              img.width > 0, img.height > 0 else { return 1 }
        let backing = NSApp.keyWindow?.backingScaleFactor
            ?? NSScreen.main?.backingScaleFactor ?? 2
        let s = Double(max(r.width / CGFloat(img.width),
                           r.height / CGFloat(img.height)) * backing)
        return s > 0 && s < 0.75 ? max(s, 1.0 / 32) : 1
    }

    /// The look changed: the scale to draw it at now, and -- moving -- the
    /// draw at the picture's own size waited for as it rests.
    func lookChanged() -> Double {
        let now = CACurrentMediaTime()
        let moving = now - lookMovedAt < Self.lookRest
        lookMovedAt = now
        guard moving else { return 1 }
        lookRestTask?.cancel()
        lookRestTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(
                Int(Self.lookRest * 1000) + 50))
            guard !Task.isCancelled, let self, self.stageDrawnSmall else {
                return
            }
            self.redrawAdjusted()
        }
        return liveScale
    }

    /// A live draw shown in the current state's place: its surface alone,
    /// laid out by the current picture's own pixels (the canvas stretches
    /// it to them) until the draw at its size replaces both. False when
    /// the current picture is not the one it was drawn for (another
    /// shape): nothing shown.
    func showSmall(_ surface: IOSurface) -> Bool {
        guard currentSlot == .a, let img = stage.a, img.width > 0
        else { return false }
        let k = Double(surface.width) / Double(img.width)
        guard k < 1, abs(Double(surface.height)
                         - Double(img.height) * k) <= 1.5 else {
            return false
        }
        stage.aSurface = surface
        stageDrawnSmall = true
        lookDraws.small += 1
        lookDraws.shownAt = CACurrentMediaTime()
        return true
    }

    /// `original` a power of two smaller (1 / 2^level), kept while it is
    /// the picture drawn -- made once, the first live draw that needs it.
    func keptLevel(_ level: Int, of original: CGImage) -> CGImage? {
        guard let kept = originalLevels,
              kept.of == ObjectIdentifier(original) else { return nil }
        return kept.levels[level]
    }

    func keepLevel(_ img: CGImage, _ level: Int,
                           of original: CGImage) {
        let id = ObjectIdentifier(original)
        if originalLevels?.of != id { originalLevels = (id, [:]) }
        originalLevels?.levels[level] = img
    }

    /// The stack flattened to a file -- what a drag from the stage
    /// carries: the whole picture, as the stage shows it.
    func flattenedFile() -> URL? {
        guard let core, let projectId, let pic = stagePicture else {
            return nil
        }
        persistAdjustments()
        persistCrop()
        try? FileManager.default.createDirectory(
            at: Self.shareRoot, withIntermediateDirectories: true)
        let out = Self.shareRoot.appendingPathComponent(exportFileName)
        return core.flatten(project: projectId, asset: pic.id,
                            to: out.path,
                            page: pic.isPaged ? stagePage : 0).ok ? out : nil
    }

    /// One layer alone, as it shows (its look, on the canvas) -- what a
    /// layer dragged into the prompt carries, to edit by itself.
    func layerFile(_ id: String) -> URL? {
        guard let core, let projectId, let pic = stagePicture,
              let layer = pic.layerStack.first(where: { $0.id == id }),
              !layer.isEmpty else { return nil }
        persistAdjustments()
        persistCrop()
        try? FileManager.default.createDirectory(
            at: Self.shareRoot, withIntermediateDirectories: true)
        let base = (exportFileName as NSString).deletingPathExtension
        let out = Self.shareRoot.appendingPathComponent(
            "\(base) \(layer.title).png")
        return core.flatten(project: projectId, asset: pic.id, to: out.path,
                            only: id,
                            page: pic.isPaged ? stagePage : 0).ok ? out : nil
    }
}
