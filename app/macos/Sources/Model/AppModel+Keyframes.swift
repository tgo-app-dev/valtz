import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: Crop and trim; a clip's keyframes and the panels' tracks.

extension AppModel {
    // MARK: - Crop and trim

    /// The Crop / Trim tab: once the stage has a picture of its own (as
    /// the Adjust tab), or a finished clip.
    var showsCrop: Bool { showsAdjust }

    /// The Trim tab: a finished clip on the stage.
    var showsTrim: Bool { clipOnStage && !genMode }

    /// The Audio tab is there while the selected layer has a sound to
    /// shape: a sound, a clip with one, a timeline's mix.
    var showsAudio: Bool {
        clipOnStage && layerIsTimed && layerHasSound && !genMode
    }

    /// A finished clip is on the simple stage (not a preview).
    var clipOnStage: Bool {
        stage.video != nil && stage.clip == nil
            && stageAssetId != nil
    }

    // MARK: Keyframes (a clip)

    /// The frames a track has keys at.
    func keyFrames(_ track: KeyTrack) -> [Int] {
        switch track {
        case .adjust: clipAdjustKeys.keys.map(\.frame)
        case .place: clipCropKeys.place.keys.map(\.frame)
        case .turn: clipCropKeys.turn.keys.map(\.frame)
        case .clip: clipCropKeys.edge.keys.map(\.frame)
        // No keys yet: the layer's sound as it is, from its start.
        case .sound: layerSound.isEmpty ? [0] : layerSound.keys.map(\.frame)
        }
    }

    /// The player to the track's previous (or next) key.
    func goToKey(_ track: KeyTrack, forward: Bool) {
        let f = keyFrame
        let keys = keyFrames(track)
        let to = forward ? keys.first { $0 > f } : keys.last { $0 < f }
        guard let to else { return }
        // Keys count from the layer's start; the player and the pages
        // from the composition's.
        let start = f - (clipOnStage ? videoFrame : stagePage)
        if pagedOnStage {
            goToPage(to - start)
        } else {
            seekVideo(to: to - start)
        }
    }

    /// A key here, with the values the clip shows here -- or, on a key,
    /// none (the last one stays).
    func toggleKey(_ track: KeyTrack) {
        // None out of the layer's range: it does not show there.
        guard layerOffStage == nil else { return }
        func toggle<T>(_ k: inout Keyframes<T>) {
            let f = keyFrame
            if k.index(at: f) != nil {
                if k.keys.count > 1 { k.remove(at: f) }
            } else if let v = k.value(at: f) {
                k.set(v, at: f)
            }
        }
        switch track {
        case .adjust: toggle(&clipAdjustKeys)
        case .place: toggle(&clipCropKeys.place)
        case .turn: toggle(&clipCropKeys.turn)
        case .clip: toggle(&clipCropKeys.edge)
        case .sound:
            // Written with the Trim panel's values (its didSet).
            var k = layerSound.isEmpty ? Keyframes(start: LayerSound())
                                       : layerSound
            toggle(&k)
            layerSound = k
            return
        }
        clipTracksChanged()
    }

    /// The key the interpolation pop-up is about -- the one here, else the
    /// one before (the span the player is in) -- and how it goes on to
    /// the next; nil before the first key or off the layer.
    func keyInterp(_ track: KeyTrack) -> (frame: Int, interp: KeyInterp)? {
        guard layerOffStage == nil else { return nil }
        func of<T>(_ k: Keyframes<T>) -> (Int, KeyInterp)? {
            k.spanKey(at: keyFrame).map { (k.keys[$0].frame, k.keys[$0].interp) }
        }
        switch track {
        case .adjust: return of(clipAdjustKeys)
        case .place: return of(clipCropKeys.place)
        case .turn: return of(clipCropKeys.turn)
        case .clip: return of(clipCropKeys.edge)
        case .sound: return nil
        }
    }

    /// How that key goes on to the next: held, linear, a spline (`frame`:
    /// another key's, from the layer's start).
    func setKeyInterp(_ track: KeyTrack, _ how: KeyInterp,
                      at frame: Int? = nil) {
        guard frame != nil || layerOffStage == nil else { return }
        let f = frame ?? keyFrame
        switch track {
        case .adjust: clipAdjustKeys.setInterp(how, at: f)
        case .place: clipCropKeys.place.setInterp(how, at: f)
        case .turn: clipCropKeys.turn.setInterp(how, at: f)
        case .clip: clipCropKeys.edge.setInterp(how, at: f)
        // Linear, as the core reads a sound's keys.
        case .sound: return
        }
        clipTracksChanged()
    }

    /// The player shows another frame: the panels show its values.
    func videoFrameChanged(_ f: Int) {
        videoFrame = f
        refreshClipValues()
    }

    /// `adjustments` and `crop` as the clip has them at the frame on
    /// screen.
    func refreshClipValues() {
        guard keyedStage else { return }
        let a = clipAdjustKeys.value(at: keyFrame) ?? ImageAdjustments()
        let c = clipCropKeys.value(at: keyFrame)
        if adjustments != a { adjustments = a }
        if crop != c { crop = c }
    }

    /// A track changed: the panels and the player follow, and it is
    /// recorded on the clip a moment later.
    func clipTracksChanged() {
        refreshClipValues()
        if clipComposed { refreshStackPlan() }
        // A still with pages keys its look as a clip does: drawn live at
        // the viewport's size while it moves.
        if pagedOnStage { recomposite(scale: lookChanged()) }
        clipKeysPersistTask?.cancel()
        clipKeysPersistTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(400))
            guard !Task.isCancelled else { return }
            self?.persistClipTracks()
        }
    }

    /// Record the clip's tracks (its "adjust" and "crop" modifiers), now.
    func persistClipTracks() {
        clipKeysPersistTask?.cancel()
        clipKeysPersistTask = nil
        guard let core, let projectId,
              let clip = pagedOnStage ? stagePicture
                  : clipOnStage ? currentClip : nil else { return }
        let rate = stageFrameRate
        let layer = activeLayer
        // Only onto the layer they were read from (persistTrim's reason).
        guard clipTracksLayer == layer else {
            loadClipTracks(clip, layer: layer)
            return
        }
        func same<T: Equatable>(_ a: Keyframes<T>, _ b: Keyframes<T>,
                                _ none: T) -> Bool {
            a == b || (a.isEmpty && b == Keyframes(start: none))
        }
        var changed = false
        // A flat clip is changed through its edited copy.
        var target: String?
        func into() -> String {
            if let target { return target }
            let t = composedTarget(clip.id)
            target = t
            return t
        }
        if !same(clip.adjustKeys(layer: layer), clipAdjustKeys,
                 ImageAdjustments()) {
            let r = core.setKeys(project: projectId, asset: into(),
                                 kind: "adjust", layer: layer,
                                 clipAdjustKeys.json(rate: rate) { $0.json })
            if !r.ok { note("error", r.message) }
            changed = true
        }
        let cc = clip.cropKeys(layer: layer)
        if cc != clipCropKeys
            && !(cc.isEmpty && clipCropKeys.isIdentity
                 && clipCropKeys.pad == ClipCrop.start.pad) {
            let r = core.setKeys(project: projectId, asset: into(),
                                 kind: "crop", layer: layer,
                                 clipCropKeys.json(rate: rate))
            if !r.ok { note("error", r.message) }
            changed = true
        }
        if changed { reloadAssets() }
    }

    /// The clip on the stage's look, for its player: less what a held
    /// Bypass leaves out.
    var stageClipLook: ClipLook? {
        // A sound has no picture to look any way.
        guard clipOnStage, !stageIsAudio else { return nil }
        var crop = clipCropKeys
        if bypassed.contains(.place) { crop.place = Keyframes(start: CropSpec()) }
        if bypassed.contains(.turn) { crop.turn = Keyframes(start: Turn()) }
        if bypassed.contains(.clip) {
            crop.edge = Keyframes(start: EdgeClip())
        }
        return ClipLook(adjust: bypassed.contains(.adjust) || mixBypassed
                                || gradeBypassed
                            ? clipAdjustKeys.mapValues(shownAdjustments)
                            : clipAdjustKeys,
                        crop: crop, rate: stageFrameRate)
    }

    /// Bypass, held (`on`) or let go: the stage shows the picture without
    /// that part of its look, or with it again.
    func setBypass(_ part: KeyTrack, _ on: Bool) {
        guard bypassed.contains(part) != on else { return }
        if on { bypassed.insert(part) } else { bypassed.remove(part) }
        // A still's adjustments are drawn into the stage's picture; its
        // crop and a clip's look follow on their own.
        if part == .adjust && !keyedStage { redrawAdjusted() }
        else if clipComposed { refreshStackPlan() }
        else if stageComposed { recomposite() }
    }

    /// The Color panel's Bypass, held or let go: the stage shows the
    /// selected layer without its color mixer, or with it again.
    func setMixBypass(_ on: Bool) {
        guard mixBypassed != on else { return }
        mixBypassed = on
        if !keyedStage { redrawAdjusted() }
        else if clipComposed { refreshStackPlan() }
        else if stageComposed { recomposite() }
    }

    /// The Grade panel's Bypass, held or let go: the stage shows the
    /// selected layer without its color grade, or with it again.
    func setGradeBypass(_ on: Bool) {
        guard gradeBypassed != on else { return }
        gradeBypassed = on
        if !keyedStage { redrawAdjusted() }
        else if clipComposed { refreshStackPlan() }
        else if stageComposed { recomposite() }
    }

    /// The mixer changes something to leave out.
    var canBypassMix: Bool {
        guard layerOffStage == nil else { return false }
        return keyedStage
            ? clipAdjustKeys.keys.contains { !$0.value.mix.isIdentity }
            : !adjustments.mix.isIdentity
    }

    /// Adjustments as the stage shows them: less what a held Bypass leaves
    /// out -- the Adjust panel's sliders (its Bypass), the mixer (the Color
    /// panel's), the grade (the Grade panel's).
    func shownAdjustments(_ a: ImageAdjustments) -> ImageAdjustments {
        var o = a
        if bypassed.contains(.adjust) {
            o = ImageAdjustments()
            o.mix = a.mix
            o.grade = a.grade
        }
        if mixBypassed { o.mix = ColorMix() }
        if gradeBypassed { o.grade = ColorGrade() }
        return o
    }

    /// The colour the stage would show at `p` (markup's canvas pixels)
    /// without the selected layer's colour mixer -- what the Color
    /// panel's target tool reads, so a hue it moved is found at its own
    /// points again: drawn for the press -- a still small (2048 pixels a
    /// side at most), a clip's frame. nil where it cannot be drawn.
    func unmixedColor(at p: CGPoint) async -> RGBA? {
        if markupOnClip { return await unmixedClipSample(at: p) }
        var look = shownAdjustments(adjustments)
        // The grade comes after the mixer: left out with it.
        look.mix = ColorMix()
        look.grade = ColorGrade()
        guard let drawn = await drawnStill(look) else { return nil }
        return CompareCanvas.shown(in: editorWindow)?
            .sampleColor(atCanvas: p, from: drawn)
    }

    /// The still on the stage drawn once more, small (2048 pixels a side
    /// at most), the selected layer's look `look`: a stack by the core, a
    /// picture alone by the app's own chain -- as the stage draws each.
    /// nil where it cannot be drawn.
    func drawnStill(_ look: ImageAdjustments) async -> CGImage? {
        guard let core, let shown = stage.a else { return nil }
        let scale = min(1, 2048 / Double(max(1, max(shown.width,
                                                    shown.height))))
        var drawn: CGImage?
        if stageComposed && !adjustsBase {
            guard let projectId, let pic = stagePicture else { return nil }
            let l = (layer: activeLayer, adjust: look, crop: shownCrop)
            let id = pic.id, hidden = markupHiddenIds
            let page = pic.isPaged ? stagePage : 0
            drawn = await Task.detached { () -> CGImage? in
                guard let s = core.flattenSurface(
                          project: projectId, asset: id, look: l,
                          hidden: hidden, page: page, scale: scale)
                else { return nil }
                return GPUPicture.cgImage(
                    over: s, colorSpace: CGColorSpace(name: CGColorSpace.sRGB)!)
            }.value
        } else {
            guard let original = adjustsBase ? stageBaseOriginal
                    : stageOriginal else { return nil }
            let chain = core.adjustmentChain(look)
            let level = scale < 1
                ? min(5, max(0, Int(floor(log2(1 / scale))))) : 0
            let kept = level > 0 ? keptLevel(level, of: original) : nil
            drawn = await Task.detached { () -> CGImage? in
                let source = kept ?? (level > 0
                    ? ImageAdjustments.level(level, of: original) : nil)
                    ?? original
                return chain.isEmpty ? source
                    : ImageAdjustments.render(chain, to: source)?.image
            }.value
        }
        return drawn
    }

    /// There is something of `part` to leave out.
    func canBypass(_ part: KeyTrack) -> Bool {
        // The layer not on the stage: nothing of it to see without.
        guard layerOffStage == nil else { return false }
        switch part {
        case .adjust:
            // The Adjust panel's own: the mixer is the Color panel's.
            return keyedStage
                ? clipAdjustKeys.keys.contains { !$0.value.toneIsIdentity }
                : !adjustments.toneIsIdentity
        case .place:
            if keyedStage { return !clipCropKeys.place.isIdentity }
            return crop.offsetX != 0 || crop.offsetY != 0
                || crop.scaleX != 1 || crop.scaleY != 1
        case .turn:
            return keyedStage ? !clipCropKeys.turn.isIdentity
                : crop.rotate != 0
        case .clip:
            return keyedStage ? !clipCropKeys.edge.isIdentity
                : crop.isClipped
        // Nothing to hear without: the sound has no Bypass.
        case .sound: return false
        }
    }

    /// The crop as the stage shows it: less what a held Bypass leaves out.
    var shownCrop: CropSpec {
        var c = crop
        if bypassed.contains(.place) {
            c.offsetX = 0
            c.offsetY = 0
            c.scaleX = 1
            c.scaleY = 1
        }
        if bypassed.contains(.turn) { c.rotate = 0 }
        if bypassed.contains(.clip) { c.clip = [0, 0, 0, 0] }
        return c
    }

    /// One adjustment, from the panel: on a still, its value; on a clip,
    /// the value at the frame on screen (Keyframes.edit).
    func setAdjustment(_ key: ImageAdjustments.Key, _ v: Double) {
        guard keyedStage else {
            adjustments[key] = v
            return
        }
        // Keys only where the layer shows.
        guard layerOffStage == nil else { return }
        clipAdjustKeys.edit(at: keyFrame) { $0[key] = v }
        clipTracksChanged()
    }

    /// `img` -- a picture, `spec` its crop -- on its canvas; `img` itself
    /// for no crop (or one that cannot be drawn).
    func cropped(_ img: CGImage, _ spec: CropSpec?) -> CGImage {
        guard let spec, !spec.isIdentity, let core,
              let p = core.cropPlacement(spec, width: img.width,
                                         height: img.height)
        else { return img }
        return p.render(img) ?? img
    }

    /// The picture the Crop panel works on, as read: its pixels are the
    /// content's.
    var cropSubject: CGImage? {
        clipOnStage ? stage.a : adjustsBase ? stageBaseOriginal : stageOriginal
    }

    /// The size of what the selected layer's crop places: its picture or
    /// clip (a markup layer's, the stack's own frame); the bottom one's,
    /// the picture or clip on the stage.
    var cropContent: (Int, Int)? {
        if let stack = stageStack, isPlacedLayer(activeLayer),
           let l = stack.layerStack.first(where: { $0.id == activeLayer }) {
            if let s = l.source, let a = asset(id: s),
               let f = a.info?.frame, f.w > 0, f.h > 0 {
                return (f.w, f.h)
            }
            let o = ownFrame(of: stack)
            return (o.width, o.height)
        }
        if clipComposed, let f = currentClip?.info?.frame, f.w > 0 {
            return (f.w, f.h)
        }
        return cropSubject.map { ($0.width, $0.height) }
    }

    /// The canvas a crop places its content on, in pixels: its own, or --
    /// an upper layer's -- the stack's own frame (core compose_images).
    func cropCanvas(_ c: CropSpec) -> CGSize {
        if c.canvasWidth == 0, isPlacedLayer(activeLayer),
           let s = stageStack {
            let o = ownFrame(of: s)
            return CGSize(width: o.width, height: o.height)
        }
        return c.canvasSize
    }

    /// The stage shows the picture the Crop panel works on (and no
    /// generation's preview): what the guides go over.
    var stageCropSubjectShown: Bool {
        !isGenerating && !stage.showsMotion
            && (adjustsBase || (stageOriginal != nil && currentSlot == .a))
    }

    /// What the stage's canvas lays out for the crop: where the core puts
    /// the picture on its canvas. None with no crop to show -- and while a
    /// generation's preview has the stage.
    var stageCropPlacement: CropPlacement? {
        // A stack's crops are drawn into its composite.
        guard stageCropSubjectShown, !stageComposed,
              crop != CropSpec(),
              let a = stage.a, let core else { return nil }
        var spec = shownCrop
        if spec.contentWidth == 0 {
            spec.contentWidth = a.width
            spec.contentHeight = a.height
        }
        return core.cropPlacement(spec, width: a.width, height: a.height)
    }

    /// The crop's placement (offsets and scales) changes from the panel
    /// and the stage go through here: the first change takes the
    /// picture's size as the content's. On a clip, the placement track's
    /// value at the frame on screen (Keyframes.edit).
    func changeCrop(_ change: (inout CropSpec) -> Void) {
        let content = cropContent
        func apply(_ c: inout CropSpec) {
            if c.contentWidth == 0, let (w, h) = content {
                c.contentWidth = w
                c.contentHeight = h
            }
            change(&c)
            c.scaleX = CropSpec.held(c.scaleX)
            c.scaleY = CropSpec.held(c.scaleY)
        }
        if keyedStage {
            guard layerOffStage == nil else { return }
            clipCropKeys.place.edit(at: keyFrame, apply)
            clipTracksChanged()
            return
        }
        var c = crop
        apply(&c)
        crop = c
    }

    /// The placement's text boxes: one value, relative to the frame. A
    /// zoom with X and Y locked takes the other along, their ratio kept.
    func setCropPlacement(_ field: CropField, _ v: Double) {
        changeCrop { c in
            switch field {
            case .offsetX: c.offsetX = v
            case .offsetY: c.offsetY = v
            // Locked, the other keeps its ratio to it -- by size: a flip
            // typed (its sign) flips that axis alone.
            case .scaleX:
                if cropZoomLocked, c.scaleX != 0 {
                    c.scaleY *= abs(v / c.scaleX)
                }
                c.scaleX = v
            case .scaleY:
                if cropZoomLocked, c.scaleY != 0 {
                    c.scaleX *= abs(v / c.scaleY)
                }
                c.scaleY = v
            }
        }
    }

    /// A jog on the Crop card: an offset moved by `d` frame widths (or
    /// heights); a zoom by a factor of e^`d` -- both, locked.
    func nudgeCropPlacement(_ field: CropField, by d: Double) {
        changeCrop { c in
            switch field {
            case .offsetX: c.offsetX = min(10, max(-10, c.offsetX + d))
            case .offsetY: c.offsetY = min(10, max(-10, c.offsetY + d))
            case .scaleX, .scaleY:
                let k = exp(d)
                if cropZoomLocked || field == .scaleX { c.scaleX *= k }
                if cropZoomLocked || field == .scaleY { c.scaleY *= k }
            }
        }
    }

    /// The rotation: a still's; on a clip, the turn track's value at the
    /// frame on screen.
    func setCropRotate(_ degrees: Double) {
        if keyedStage {
            guard layerOffStage == nil else { return }
            clipCropKeys.turn.edit(at: keyFrame) { $0.degrees = degrees }
            clipTracksChanged()
            return
        }
        changeCrop { $0.rotate = degrees }
    }

    /// One clipped edge, from its box: a still's; on a clip, the clip
    /// track's value at the frame on screen. More than leaves a pixel of
    /// the picture that way is held there: only less goes past it.
    func setCropClip(_ edge: CropEdge, _ v: Double) {
        changeClip { c, w, h in
            let most = edge.most(c, width: w, height: h)
            let now = c[edge.rawValue]
            let want = min(1, max(0, v))
            // Already past the most (a smaller picture now): only less.
            c[edge.rawValue] = want <= most ? want
                : max(most, min(now, want))
        }
    }

    /// A jog on a clipped edge: by `d` of the picture's height or width.
    func nudgeCropClip(_ edge: CropEdge, by d: Double) {
        let now = shownClip[edge.rawValue]
        setCropClip(edge, now + d)
    }

    /// The edges clipped as the panel shows them.
    var shownClip: [Double] { crop.clip }

    /// A clip change on a still's crop, or on the clip track's key at the
    /// frame on screen; `change` gets the edges and the picture's size.
    func changeClip(_ change: (inout [Double], Int, Int) -> Void) {
        let (w, h) = cropContent ?? (crop.contentWidth, crop.contentHeight)
        if keyedStage {
            guard layerOffStage == nil else { return }
            clipCropKeys.edge.edit(at: keyFrame) { change(&$0.edges, w, h) }
            clipTracksChanged()
            return
        }
        changeCrop { change(&$0.clip, w, h) }
    }

    /// The clip's reset: no edge clipped -- a clip's whole clip track,
    /// back to one key at its first frame.
    func resetCropClip() {
        if keyedStage {
            clipCropKeys.edge = Keyframes(start: EdgeClip())
            clipTracksChanged()
            return
        }
        changeCrop { $0.clip = [0, 0, 0, 0] }
    }

    var cropClipIsReset: Bool {
        if keyedStage {
            return clipCropKeys.edge == Keyframes(start: EdgeClip())
                || clipCropKeys.edge.isIdentity
                    && clipCropKeys.edge.keys.count == 1
        }
        return !crop.isClipped
    }

    /// The background, where the picture does not reach: a still's; a
    /// clip's, one colour for the whole clip.
    func setCropPad(_ color: CGColor) {
        let srgb = color.converted(
            to: CGColorSpace(name: CGColorSpace.sRGB)!,
            intent: .defaultIntent, options: nil) ?? color
        let c = srgb.components ?? [0, 0, 0, 1]
        let rgba = (c.count >= 4 ? Array(c.prefix(4))
            : [c[0], c[0], c[0], c.last ?? 1]).map { Double($0) }
        if keyedStage {
            clipCropKeys.pad = rgba
            clipTracksChanged()
            return
        }
        changeCrop { $0.pad = rgba }
    }

    /// The placement's reset: offsets 0, scales 1 -- a clip's whole
    /// placement track, back to one key at its first frame.
    func resetCropPlacement() {
        if keyedStage {
            clipCropKeys.place = Keyframes(start: CropSpec())
            clipTracksChanged()
            return
        }
        changeCrop { c in
            c.offsetX = 0
            c.offsetY = 0
            c.scaleX = 1
            c.scaleY = 1
        }
    }

    /// The rotation's reset: 0 -- a clip's whole turn track, back to one
    /// key at its first frame.
    func resetCropRotate() {
        if keyedStage {
            clipCropKeys.turn = Keyframes(start: Turn())
            clipTracksChanged()
            return
        }
        changeCrop { $0.rotate = 0 }
    }

    /// The placement is as the picture is (offsets 0, scales 1): on a
    /// clip, its whole track.
    var cropPlacementIsReset: Bool {
        if keyedStage {
            return clipCropKeys.place == Keyframes(start: CropSpec())
                || clipCropKeys.place.isIdentity
                    && clipCropKeys.place.keys.count == 1
        }
        return crop.offsetX == 0 && crop.offsetY == 0 && crop.scaleX == 1
            && crop.scaleY == 1
    }

    var cropRotateIsReset: Bool {
        if keyedStage {
            return clipCropKeys.turn == Keyframes(start: Turn())
        }
        return crop.rotate == 0
    }

    /// Reset: a still's crop; a clip's crop tracks, back to one key each.
    func resetCrop() {
        if keyedStage {
            clipCropKeys = ClipCrop.start
            clipTracksChanged()
            return
        }
        crop = CropSpec()
    }

    /// A picture to edit keeps its crop by file (Start sends it); the crop
    /// is recorded on the asset a moment after the last change.
    func cropChanged() {
        if adjustsBase, let url = stageBaseURL {
            baseCrops[Self.fileKey(url)] = crop
        }
        if stageComposed && !adjustsBase { recomposite(scale: lookChanged()) }
        cropPersistTask?.cancel()
        cropPersistTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(400))
            guard !Task.isCancelled else { return }
            self?.persistCrop()
        }
    }

    /// Record the crop on the picture (its modifier), now.
    func persistCrop() {
        cropPersistTask?.cancel()
        cropPersistTask = nil
        // A still with pages keys its crop (persistClipTracks).
        if pagedOnStage && !adjustsBase { return }
        let layer = adjustsBase ? "" : activeLayer
        guard let core, let projectId, let shown = adjustedAssetId,
              asset(id: shown)?.crop(layer: layer)
                != crop
        else { return }
        let id = writeTarget(shown)
        let r = core.setCrop(project: projectId, asset: id, layer: layer, crop)
        if !r.ok { note("error", r.message) }
        if adjustsBase { refreshStagedThumb() }
    }

    /// The clip on the stage's frame rate, exactly: a composition's own
    /// timeline's.
    var stageFrameRate: FrameRate {
        // A still's pages: one a "second" (its keys count pages).
        if pagedOnStage && !clipOnStage { return FrameRate(num: 1, den: 1) }
        // A sound is marked in milliseconds.
        if stageIsAudio { return .milliseconds }
        if let r = currentClip?.compositionRate { return r }
        return currentClip?.info?.frameRate ?? .fallback
    }

    /// What the marks count in: the selected layer's source's own frames
    /// (a sound's milliseconds; a clip's own rate).
    var trimRate: FrameRate {
        guard let c = currentClip, c.isComposition else {
            return stageFrameRate
        }
        if let r = c.time(of: activeLayer).rate { return r }
        // A composition of sound marks everything in milliseconds -- a
        // clip there is its sound.
        if c.kind == "audio" { return .milliseconds }
        guard let src = c.layers?.first(where: { $0.id == activeLayer })
                .flatMap({ source(of: $0) }) else { return stageFrameRate }
        if src.kind == "audio" { return .milliseconds }
        if let r = src.compositionRate { return r }
        return src.info?.frameRate ?? stageFrameRate
    }

    /// The selected layer's time into the panel: its marks and start, its
    /// speed and sound.
    func loadTrim(_ clip: AssetDTO) {
        let layer = activeLayer
        trimLayer = layer
        let v = trimValues(of: clip, layer: layer)
        trim = v.marks
        trimOffset = v.offset
        layerSpeed = v.speed
        layerSound = v.sound
        pitchFollowsSpeed = v.followsSpeed
        layerRoom = v.room
        layerField = v.field
        trimLoaded = v
    }

    /// A layer's time, speed and sound as the Trim panel holds them.
    func trimValues(of clip: AssetDTO, layer: String) -> TrimValues {
        var v = TrimValues()
        guard clip.isComposition else { return v }
        let t = clip.time(of: layer)
        v.marks = t.marks
        v.offset = t.offset
        let speed = clip.speedKeys(layer: layer)
        if !speed.isEmpty { v.speed = speed }
        let sound = clip.soundKeys(layer: layer)
        if !sound.isEmpty { v.sound = sound }
        v.followsSpeed = clip.pitchFollowsSpeed(layer: layer)
        v.room = clip.reverbRoom(layer: layer)
        v.field = clip.soundField(layer: layer)
        return v
    }

    /// What the Trim panel holds now.
    var trimShown: TrimValues {
        TrimValues(marks: trim, offset: trimOffset, speed: layerSpeed,
                   sound: layerSound, followsSpeed: pitchFollowsSpeed,
                   room: layerRoom, field: layerField)
    }

    /// The Trim panel follows the selected layer as the core has it now
    /// -- one the core moved itself (a blank given a markup starts where
    /// the player is) -- unless something is being changed in the panel,
    /// which its write then carries.
    func refreshTrim() {
        guard clipOnStage, let clip = currentClip,
              trimLayer == activeLayer, trimShown == trimLoaded,
              trimValues(of: clip, layer: activeLayer) != trimLoaded
        else { return }
        loadTrim(clip)
    }

    /// A sound plays on the stage (no picture to adjust or crop).
    var stageIsAudio: Bool { currentClip?.kind == "audio" }

    /// The clip on the stage, as an asset.
    var currentClip: AssetDTO? {
        guard stage.video != nil, let id = stageAssetId else { return nil }
        return asset(id: id)
    }

    /// Set the mark-in (or the mark-out) where the player is -- held to
    /// the clip's frames. A mark past the other one clears that one.
    func setMark(in isIn: Bool) {
        // The player outside the clip: no frame of it to mark.
        guard layerOffStage == nil else { return }
        var at = sourceFrameAtPlayhead
        if let len = sourceLength { at = min(at, max(0, len - 1)) }
        var t = trim
        if isIn {
            t.markIn = at
            if let o = t.markOut, o < at { t.markOut = nil }
        } else {
            t.markOut = at
            if let i = t.markIn, i > at { t.markIn = nil }
        }
        trim = t
        holdPlayer(onSource: at)
    }

    /// A mark just set: the player put ON it -- the mark-in where the
    /// kept clip now begins (0:00 on a layer that starts the timeline),
    /// the mark-out where it ends -- so play goes on from that point of
    /// the source. The marks move the clip on the timeline, and the
    /// player kept its timeline time: after a mark-in it stood that much
    /// further into the source, and played from there. Kept at once (the
    /// player plays what is kept), the player put there once the stack's
    /// new plan lands -- a player made again for it resumes at its old
    /// time.
    func holdPlayer(onSource n: Int) {
        trimSeekSource = n
        persistTrim()
        if !stackPlanning { placeOnTrimSource() }
    }

    func placeOnTrimSource() {
        guard let n = trimSeekSource else { return }
        trimSeekSource = nil
        let last = stageClipLength.map { $0 - 1 }
        let at = timelineFrame(ofSource: n)
        sendVideo(.place(max(0, min(at, last ?? at))))
    }

    /// The selected layer starts where the player is.
    func setStartAtPlayhead() {
        trimOffset = videoFrame
    }

    /// Its start typed as a time on the COMPOSITION's timeline -- a
    /// timecode ("00:00:01:12", as the field shows it), a frame ("#36"),
    /// or seconds ("1:23.456", "83.456"): false when it cannot be read.
    @discardableResult
    func setStart(typed text: String) -> Bool {
        guard let n = stageFrameRate.parseFrame(text) else { return false }
        trimOffset = n
        return true
    }

    func sendVideo(_ kind: VideoCommand.Kind) {
        // A voice-over's take under way: the player held as it plays --
        // no seek, step, scrub or rate of anyone's but the take's own.
        if voiceOverRecording, case .cued = kind {} else if voiceOverRecording {
            return
        }
        videoCommandSerial += 1
        videoCommand = VideoCommand(kind: kind, token: videoCommandSerial)
    }

    /// A clip put on the stage: the last command was the one shown
    /// before's. A player is made for the new clip, and a player made
    /// takes the command it is handed -- a play pressed on an earlier
    /// clip, or a scrub let go playing, started every generated clip as
    /// it landed whatever Settings › General › Generations said (and a
    /// step or seek put it at another's frame). What is asked from here
    /// on -- an opened project's playhead -- is the new clip's.
    func forgetVideoCommand() {
        videoCommand = nil
    }

    /// The clip (timeline, sound) on the stage at its first frame or its
    /// last: the editor's small stage's |< and >|.
    func seekStage(end: Bool) {
        seekVideo(to: end ? max(0, (stageClipLength ?? 1) - 1) : 0)
    }

    /// The stage transport's |< and >| (StageTransport): the previous or
    /// next EVENT of the composition worked on, as the timeline's go --
    /// a key, where a layer begins or ends -- else the clip's start or
    /// its last frame.
    func stageEvent(next: Bool) {
        if timelineAsset != nil {
            timelineEvent(next: next)
        } else {
            seekStage(end: next)
        }
    }

    /// The small stage has its own transport under it: something that
    /// plays, or a still's pages to turn.
    var stageHasTransport: Bool {
        clipOnStage || (pagedOnStage && stagePages > 1)
    }

    /// The selected layer's clip at its first frame on the timeline, or
    /// its last (the Trim panel's |< and >|): where it lies, its marks
    /// and speed taken -- a picture's span too, the way back onto a layer
    /// the playhead has left; a clip alone, its own first and last.
    func seekClipEdge(end: Bool) {
        if let c = currentClip, c.isComposition, let k = layerClock {
            let r = stageFrameRate
            let first = max(0, Int((k.start * r.fps - 1e-6).rounded(.up)))
            // A picture running on to the timeline's end: its end.
            let last = k.end.isFinite
                ? max(first, Int((k.end * r.fps - 1e-6).rounded(.up)) - 1)
                : max(first, (stageClipLength ?? 1) - 1)
            seekVideo(to: end ? last : first)
        } else {
            seekVideo(to: end ? max(0, (stageClipLength ?? 1) - 1) : 0)
        }
    }

    /// ← and → step what plays on the stage -- a clip, a timeline, a
    /// sound (⇧ ten steps; ⌥ a sound's millisecond) -- its sound heard at
    /// each; ⌘← and ⌘→ go to its previous or next EVENT, as the
    /// transport's |< and >| do (the timeline's, open); Home and End to
    /// its start and its last frame. A still's pages step too -- on the
    /// timeline open, or as its page row under the stage steps them
    /// (stagePagesShown). Handled -- true -- or left to go on (text, a list,
    /// a control, another window keep their keys). Valtz's own, not the
    /// player's: AVKit's took them only while its view had the keyboard,
    /// which a click on the transport gives the window.
    func trimKey(_ e: NSEvent) -> Bool {
        // The planner's page shown: its timeline's playback takes the
        // keys, never the clip left on the stage beneath its movie.
        if planOwnsPlayback, let w = e.window, !(w is NSPanel),
           editorWindow == nil || w === editorWindow {
            return planKey(e)
        }
        // The timeline steps too: a clip's frames, a still's pages.
        let timeline = timelineOpen && (clipOnStage || pagedOnStage)
        // A still's pages, the timeline not shown: as its page row
        // (stagePagesShown) steps them.
        let pages = stagePagesShown
        guard clipOnStage || timeline || pages, let w = e.window,
              !(w is NSPanel), editorWindow == nil || w === editorWindow
        else { return false }
        let fr = w.firstResponder
        if fr is NSText || fr is NSTableView || fr is NSOutlineView
            || fr is NSCollectionView || fr is NSControl
            // The planner's timeline plays the plan (its own keys).
            || fr is PlannerTimelineView { return false }
        let mods = e.modifierFlags.intersection(.deviceIndependentFlagsMask)
            .subtracting([.numericPad, .function, .capsLock])
        if pages {
            // ← → a page, ⌘← ⌘→ / Home End the first and the last.
            let k = e.keyCode
            guard [115, 119, 123, 124].contains(k),
                  mods.isEmpty || (mods == .command && k != 115 && k != 119)
            else { return false }
            switch (k, mods) {
            case (115, _), (123, .command): goToPage(0)
            case (119, _), (124, .command): goToPage(stagePages - 1)
            default: goToPage(stagePage + (k == 123 ? -1 : 1))
            }
            return true
        }
        // A voice-over's take under way: the player held, its keys taken
        // and let go.
        if voiceOverRecording && [115, 119, 123, 124].contains(e.keyCode) {
            return true
        }
        // Home, End.
        if e.keyCode == 115 || e.keyCode == 119 {
            guard clipOnStage, mods.isEmpty else { return false }
            seekStage(end: e.keyCode == 119)
            return true
        }
        guard e.keyCode == 123 || e.keyCode == 124 else { return false }
        if mods == .command {
            if timeline {
                timelineEvent(next: e.keyCode == 124)
            } else {
                stageEvent(next: e.keyCode == 124)
            }
            return true
        }
        guard mods.subtracting([.shift, .option]).isEmpty else {
            return false
        }
        let n = mods.contains(.shift) ? 10 : 1
        timelineStep(e.keyCode == 123 ? -n : n)
        return true
    }

    /// SPACE plays or pauses what plays on the stage -- a clip, a
    /// timeline, a sound -- as in any player: from the start again when
    /// it stands at the end. Wherever the keyboard is in the window but
    /// text (the prompt's space is a space), a list or a control (a
    /// focused button's space presses it); held, once. Before the
    /// player's own (AVKit takes Space when it has the keyboard), so the
    /// two never both toggle.
    func playerKey(_ e: NSEvent) -> Bool {
        if e.keyCode == 49, planOwnsPlayback, fleetServing == nil,
           let w = e.window, !(w is NSPanel),
           editorWindow == nil || w === editorWindow {
            return planKey(e)
        }
        guard e.keyCode == 49, clipOnStage, fleetServing == nil,
              let w = e.window, !(w is NSPanel),
              editorWindow == nil || w === editorWindow else { return false }
        let mods = e.modifierFlags.intersection(.deviceIndependentFlagsMask)
            .subtracting([.numericPad, .function, .capsLock])
        guard mods.isEmpty else { return false }
        let fr = w.firstResponder
        if fr is NSText || fr is NSTableView || fr is NSOutlineView
            || fr is NSCollectionView || fr is NSControl
            // The planner's timeline plays the plan (its own keys).
            || fr is PlannerTimelineView { return false }
        // A voice-over's take under way: the player plays on as it is.
        if !e.isARepeat && !voiceOverRecording {
            playVideo(rate: videoRate == 0 ? 1 : 0)
        }
        return true
    }

    /// Show frame `n` of the clip on the stage, exactly (paused): one it
    /// has.
    func seekVideo(to n: Int) {
        noteNavigation()
        let last = stageClipLength.map { $0 - 1 }
        sendVideo(.seek(max(0, min(n, last ?? n))))
    }

    /// The scrubber let go at frame `n`: there, playing on at `resume`
    /// (the rate it had when pressed; 0, paused).
    func scrubbed(to n: Int, resume: Float) {
        noteNavigation()
        let last = stageClipLength.map { $0 - 1 }
        sendVideo(.scrubbed(max(0, min(n, last ?? n)), resume: resume))
    }

    /// The frames the clip on the stage runs: its timeline's (Information
    /// › Canvas › Length), else its own. (Its own alone held the player
    /// off the frames a longer timeline adds.)
    var stageClipLength: Int? {
        guard let c = currentClip else { return nil }
        // A composition's: its timeline's, in its frames.
        if c.isComposition, let n = c.length { return c.timeline ?? n }
        // A sound's, in milliseconds: the units its marks count in.
        if stageIsAudio {
            return c.info?.seconds.flatMap {
                let n = ($0 * stageFrameRate.fps).rounded()
                return n.isFinite && abs(n) < 1e15 ? Int(n) : nil
            }
        }
        return c.timeline ?? c.info?.frames
    }

    /// The selected layer's source's length, in what its marks count.
    var sourceLength: Int? {
        guard let c = currentClip else { return nil }
        guard c.isComposition,
              let src = c.layers?.first(where: { $0.id == activeLayer })
                  .flatMap({ source(of: $0) }) else { return stageClipLength }
        if let n = src.length, src.isComposition { return n }
        // A clip's, counted over its picture.
        guard let secs = runSeconds(of: src, asSound: stageIsAudio)
        else { return nil }
        let n = (secs * trimRate.fps).rounded()
        return n.isFinite && abs(n) < 1e15 ? Int(n) : nil
    }

    /// The Trim panel's transport: play at 1× forward or backward, pause,
    /// step a frame, and fast-forward / fast-rewind -- 2×, then 4× and 8×
    /// on each press.
    func playVideo(rate: Float) {
        // The plan's movie playing over the stage: the clip beneath it
        // stays still (two soundtracks at once otherwise).
        if rate != 0, planOwnsPlayback,
           planReelShown || planner.playRate != 0 { return }
        sendVideo(.play(rate))
    }

    /// The planner's page is shown: Space, ← →, ⌘← ⌘→, Home and End are
    /// its timeline's -- the plan played, stepped -- wherever the
    /// keyboard is but text, a list or a control.
    var planOwnsPlayback: Bool { promptImmersive && isPlanner }

    /// A key for the plan's playback, as its timeline takes it with the
    /// keyboard. Handled -- true -- or left to go on.
    func planKey(_ e: NSEvent) -> Bool {
        guard let w = e.window else { return false }
        let fr = w.firstResponder
        // A button or a switch left with the keyboard by a click (the
        // playback row's Source Clip) does not keep the plan's keys: they
        // stopped working after the mouse had been used.
        if fr is NSText || fr is NSTableView || fr is NSOutlineView
            || fr is NSCollectionView
            || (fr is NSControl && !(fr is NSButton))
            || fr is PlannerTimelineView { return false }
        let mods = e.modifierFlags.intersection(.deviceIndependentFlagsMask)
            .subtracting([.numericPad, .function, .capsLock])
        let pl = planner
        let n = mods.contains(.shift) ? 10 : 1
        switch e.keyCode {
        case 49 where mods.isEmpty:
            if !e.isARepeat { pl.play(pl.playRate == 0 ? 1 : 0) }
        case 123 where mods == .command: pl.event(next: false)
        case 124 where mods == .command: pl.event(next: true)
        case 123 where mods.subtracting(.shift).isEmpty: pl.step(-n)
        case 124 where mods.subtracting(.shift).isEmpty: pl.step(n)
        case 115 where mods.isEmpty: pl.pause(); pl.seek(0)
        case 119 where mods.isEmpty:
            pl.pause(); pl.seek(pl.doc?.length ?? 0)
        default: return false
        }
        return true
    }

    /// A frame on or back; a sound steps 10 ms, and 1 ms with ⌥ held --
    /// its marks are milliseconds.
    func stepVideo(_ frames: Int) {
        guard stageIsAudio else {
            sendVideo(.step(frames))
            return
        }
        let fine = NSEvent.modifierFlags.contains(.option)
        sendVideo(.step(frames * (fine ? 1 : 10)))
    }

    /// A mark typed as a time ("1:23.456", "83.456", "00:01:23.456"):
    /// set where it says -- a sound's marks are milliseconds. False when
    /// it cannot be read.
    @discardableResult
    func setMark(in isIn: Bool, typed text: String) -> Bool {
        guard let seconds = FrameRate.parseTime(text) else { return false }
        var n = trimRate.frame(at: seconds)
        if let len = sourceLength { n = min(n, max(0, len - 1)) }
        var t = trim
        if isIn {
            t.markIn = n
            if let o = t.markOut, o < n { t.markOut = nil }
        } else {
            t.markOut = n
            if let i = t.markIn, i > n { t.markIn = nil }
        }
        trim = t
        holdPlayer(onSource: n)
        return true
    }

    func fastForward() {
        playVideo(rate: videoRate >= 2 ? min(videoRate * 2, 8) : 2)
    }

    /// The transport's mute button: the stage's player silent, or heard
    /// again -- as it plays, whatever the layers' own volumes say.
    func toggleMute() {
        sendVideo(.mute(!videoMuted))
    }

    func fastRewind() {
        playVideo(rate: videoRate <= -2 ? max(videoRate * 2, -8) : -2)
    }

    func resetTrim() {
        trim = TrimSpec()
        trimOffset = 0
    }

    /// The frames the marks keep, when either is set.
    /// Unknown without a mark-out while the source's length is (the
    /// stage between two clips): it counted from Int.max, which a
    /// mark-in at 0 took past the end -- a trap, Valtz 40.
    var trimmedFrames: Int? {
        guard !trim.isIdentity else { return nil }
        let first = max(0, trim.markIn ?? 0)
        let length = sourceLength
        let last: Int
        switch (trim.markOut, length) {
        case let (o?, n?): last = min(o, n - 1)
        case let (o?, nil): last = o
        case let (nil, n?): last = n - 1
        case (nil, nil): return nil
        }
        guard last >= first else { return nil }
        let (n, over) = (last - first).addingReportingOverflow(1)
        return over ? nil : n
    }

    /// "48 frames · 2.0 s"; a sound's "12.345 s".
    func trimLengthText(_ n: Int) -> String {
        let r = trimRate
        let secs = String(format: r.isMilliseconds ? "%.3f" : "%.1f",
                          Double(n) / r.fps) + " s"
        if r.isMilliseconds { return secs }
        let frames = String(n)
        return String(localized: "\(frames) frames · \(secs)")
    }

    func scheduleTrimPersist() {
        trimPersistTask?.cancel()
        trimPersistTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(300))
            guard !Task.isCancelled else { return }
            self?.persistTrim()
        }
    }

    /// Record the selected layer's time -- its marks and its start -- on
    /// the composition on the stage (a flat clip or sound there is first
    /// wrapped in its edited copy), now.
    func persistTrim() {
        trimPersistTask?.cancel()
        trimPersistTask = nil
        guard let core, let projectId, let clip = currentClip else { return }
        let layer = activeLayer
        // Only onto the layer they were read from: the selection on a
        // layer the stage's stack did not list yet reads layer 0's (the
        // stack's fallback), and a markup stretched on a timeline took the
        // clip's start -- 0 -- while the clip took the markup's.
        guard trimLayer == layer else {
            loadTrim(clip)
            return
        }
        // Only what has changed in the panel since it was loaded: what it
        // left alone is the layer as it WAS, and the core may have moved
        // it since -- a blank given a markup starts where the player is,
        // and its start, read as the blank's 0, went back over the
        // markup's at the next stretch or selection.
        let now = trimShown, base = trimLoaded
        let marksChanged = now.marks != base.marks
        let offsetChanged = now.offset != base.offset
        let speedChanged = now.speed != base.speed
        let soundChanged = now.sound != base.sound
            || now.followsSpeed != base.followsSpeed
            || now.room != base.room
            || now.field != base.field
        guard marksChanged || offsetChanged || speedChanged || soundChanged
        else {
            refreshTrim()
            return
        }
        let was = clip.isComposition ? clip.time(of: layer) : LayerTimeDTO()
        let id = composedTarget(clip.id)
        if (marksChanged && was.marks != trim)
            || (offsetChanged && was.offset != trimOffset) {
            let rate = trimRate
            var t = was
            if marksChanged {
                t.in = trim.markIn ?? -1
                t.out = trim.markOut ?? -1
                t.rateNum = trim.isIdentity ? 0 : rate.num
                t.rateDen = trim.isIdentity ? 1 : rate.den
            }
            if offsetChanged { t.offset = trimOffset }
            let r = core.setLayerTime(project: projectId, asset: id,
                                      layer: layer, t.json)
            if !r.ok { flash(r.message, level: .error) }
        }
        // Keyed in the composition's frames, from the layer's start.
        let rate = stageFrameRate
        if speedChanged {
            let keys = layerSpeed.json(rate: rate) { ["rate": $0.rate] }
            let r = core.layerOp(project: projectId, asset: id, "speed",
                                 layer: layer, extra: ["keys": keys])
            if !r.ok { flash(r.message, level: .error) }
        }
        if soundChanged {
            stackPosterAgain = true
            let keys = layerSound.json(rate: rate) { $0.json }
            let r = core.layerOp(project: projectId, asset: id, "sound",
                                 layer: layer,
                                 extra: ["keys": keys,
                                         "follow_speed": pitchFollowsSpeed,
                                         "reverb_pre_delay": layerRoom.preDelay,
                                         "reverb_size": layerRoom.size,
                                         "bass_mono": layerField.bassMono,
                                         "crossfeed": layerField.crossfeed])
            if !r.ok { flash(r.message, level: .error) }
        }
        // Written: the next write starts from here (one refused, the
        // panel goes back to the layer at its next refresh).
        trimLoaded = now
        reloadAssets()
        refreshStackPlan()
    }
}
