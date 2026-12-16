import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// AppModel: Adjustments: the look of what is on the stage.

extension AppModel {
    // MARK: - Adjustments

    /// There is a picture on the stage to adjust: a finished result, or
    /// the picture about to be edited.
    var canAdjust: Bool {
        (stageOriginal != nil || adjustsBase || clipOnStage) && !isGenerating
    }

    /// The Adjust panel works on the picture to edit, before the model
    /// sees it (rather than on a result).
    var adjustsBase: Bool { stageBaseURL != nil && stageBaseOriginal != nil }

    /// The Adjust tab is there once the stage has a picture of its own:
    /// a result, or the picture to edit -- and stays (locked) while a
    /// generation that came from one runs.
    var showsAdjust: Bool {
        // Gen: the generation card alone.
        !genMode && (stageOriginal != nil || adjustsBase
            || (clipOnStage && !stageIsAudio)
            || (isGenerating && watchedTask?.base != nil))
    }

    /// What the stage shows can be dragged out: a finished result on
    /// file, or the picture dropped there to edit.
    var canDragStage: Bool {
        stageVisible && !isGenerating
            && (canExportStage || stageBaseURL != nil)
            // The whole picture: with a layer hidden, there is none.
            && !(stageLayered && stageHasHiddenLayer)
    }

    /// The file a drag from the stage carries: the result (adjusted, a
    /// PNG of what is shown; a stack flattened), else the picture dropped
    /// there.
    func stageDragFile() -> URL? {
        let url = stageComposed && !adjustsBase ? flattenedFile()
            : shownFile() ?? stageBaseURL
        lastStageDrag = url?.standardizedFileURL
        return url
    }

    /// The file a drag from the stage carried last: dropped in the prompt
    /// -- on its text or its row -- the stage is CAPTURED instead
    /// (addStageToPrompt), its edits and what it shows an asset the
    /// generation records, never a loose copy of its pixels.
    func isStageDrag(_ url: URL) -> Bool {
        lastStageDrag != nil && url.standardizedFileURL == lastStageDrag
    }

    /// Reset: a still's adjustments; a clip's whole track, back to one
    /// key at its first frame.
    /// The Adjust panel's Reset: its sliders at rest -- on a clip, in every
    /// key -- the color mixer's and the grade's kept (the Color and Grade
    /// panels').
    func resetAdjustments() {
        let rest = { (a: ImageAdjustments) -> ImageAdjustments in
            var o = ImageAdjustments()
            o.mix = a.mix
            o.grade = a.grade
            return o
        }
        if keyedStage {
            clipAdjustKeys = clipAdjustKeys.collapsingValues(rest)
            clipTracksChanged()
            return
        }
        adjustments = rest(adjustments)
    }

    /// The asset the Adjust panel is working on: the picture to edit, or
    /// the result on the stage.
    var adjustedAssetId: String? {
        if adjustsBase, let url = stageBaseURL {
            if let item = stagedItem { return assetId(of: item) }
            return asset(forFile: url)?.id
        }
        return stageOriginal != nil ? stageAssetId : nil
    }

    /// The row item the stage shows to adjust: the picture to edit, or a
    /// picture clicked in the row.
    var stagedItem: PromptAttachment? {
        stagedItemId.flatMap { id in promptAttachments.first { $0.id == id } }
    }

    /// Where a change to the staged row item is written: its own MODIFIED
    /// copy (core derive_modified) -- made the first time it is changed,
    /// the original left as it was; changed in place after. nil: written
    /// to `fallback` (no row item, or not imported yet).
    func writeTarget(_ fallback: String) -> String {
        guard adjustsBase, let id = stagedItemId,
              let i = promptAttachments.firstIndex(where: { $0.id == id })
        else { return composedTarget(fallback) }
        let item = promptAttachments[i]
        if item.ownCopy, let a = item.asset { return a }
        guard let core, let projectId, let src = assetId(of: item),
              let source = asset(id: src) else {
            return fallback
        }
        let r = core.assetOp(project: projectId, "modify", [
            "asset": src,
            "name": String(localized: "\(source.name), edited"),
        ])
        guard r.ok, let made = r["asset"] as? String else {
            note("error", r.message)
            return fallback
        }
        promptAttachments[i].asset = made
        promptAttachments[i].ownCopy = true
        reloadAssets()
        return made
    }

    /// The staged row item's thumbnail, as it now looks (its copy's look).
    func refreshStagedThumb() {
        guard let core, let projectId, let item = stagedItem,
              item.ownCopy, let a = item.asset else { return }
        let id = item.id
        Task { [weak self] in
            let cg = await Task.detached(priority: .utility) {
                core.thumbnail(project: projectId, asset: a, maxPixels: 240)
                    .flatMap { AppModel.loadImage($0) }
            }.value
            guard let self, let cg else { return }
            self.referenceThumbs[id] = cg
        }
    }

    /// Record the panel's values on the image (its modifier), now. A
    /// picture to edit still importing is written when it lands
    /// (reloadAssets).
    func persistAdjustments() {
        persistTask?.cancel()
        persistTask = nil
        // A still with pages keys its look (persistClipTracks).
        if pagedOnStage && !adjustsBase { return }
        let layer = adjustsBase ? "" : activeLayer
        guard let core, let projectId, let shown = adjustedAssetId,
              asset(id: shown)?.adjustments(layer: layer)
                != adjustments else { return }
        // A picture of the prompt: through its own modified copy.
        let id = writeTarget(shown)
        let r = core.setAdjustments(project: projectId, asset: id,
                                    layer: layer, adjustments)
        if !r.ok { note("error", r.message) }
        if adjustsBase { refreshStagedThumb() }
    }

    /// Re-render what the stage shows -- the result, or the picture to
    /// edit -- with the current adjustments, off the main thread; a newer
    /// change cancels an older render. The picture to edit keeps its own.
    func renderAdjusted() {
        // What is adjusted is the current state: shown again if history
        // states held both sides.
        if currentSlot == nil { returnToCurrent() }
        if adjustsBase, let url = stageBaseURL {
            baseAdjustments[Self.fileKey(url)] = adjustments
        }
        persistTask?.cancel()
        persistTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(400))
            guard !Task.isCancelled else { return }
            self?.persistAdjustments()
        }
        redrawAdjusted(scale: lookChanged())
    }

    /// The stage's picture drawn again with the adjustments it shows --
    /// none while Bypass is held -- at `scale` of its size (a live draw,
    /// `lookChanged`). A picture without a stack is drawn here, on the
    /// GPU, one draw at a time: each tick of a slider had started one,
    /// and they queued on the GPU, the picture falling further behind
    /// the slider the longer it moved (a 48 MP one ~22 ms a draw).
    func redrawAdjusted(scale: Double = 1) {
        // A picture with a stack is drawn whole: every layer's look.
        if stageComposed && !adjustsBase {
            recomposite(scale: scale)
            return
        }
        let onBase = adjustsBase
        guard let original = onBase ? stageBaseOriginal : stageOriginal,
              let core else { return }
        let chain = core.adjustmentChain(shownAdjustments(adjustments))
        // Nothing to draw: the picture as read.
        if chain.isEmpty {
            adjustTask?.cancel()
            showCurrent(original)
            return
        }
        if adjustRendering {
            adjustAgainScale = max(adjustAgainScale, scale)
            return
        }
        adjustRendering = true
        // A live draw reads the picture a power of two smaller -- no
        // smaller than the scale -- kept once made.
        let level = scale < 1
            ? min(5, max(0, Int(floor(log2(1 / scale))))) : 0
        let kept = level > 0 ? keptLevel(level, of: original) : nil
        adjustTask = Task { [weak self] in
            // Drawn on the GPU into a surface the canvas shows as it is.
            let (out, made) = await Task.detached(priority: .userInitiated) {
                () -> (GPUPicture?, CGImage?) in
                var source = original
                var made: CGImage?
                if level > 0 {
                    if let kept {
                        source = kept
                    } else if let l = ImageAdjustments.level(level,
                                                             of: original) {
                        source = l
                        made = l
                    }
                }
                return (ImageAdjustments.render(chain, to: source), made)
            }.value
            guard let self else { return }
            self.adjustRendering = false
            if let made { self.keepLevel(made, level, of: original) }
            // A newer picture on the stage, or the stage cleared: not
            // shown; what was asked meanwhile is drawn next.
            if !Task.isCancelled, let out,
               (onBase ? self.stageBaseOriginal : self.stageOriginal)
                   === original {
                if level == 0 {
                    self.showCurrent(out.image, surface: out.surface)
                    self.lookDraws.full += 1
                    self.lookDraws.shownAt = CACurrentMediaTime()
                } else if !self.showSmall(out.surface) {
                    self.adjustAgainScale = 1
                }
            }
            if self.adjustAgainScale > 0 {
                let next = self.adjustAgainScale
                self.adjustAgainScale = 0
                self.redrawAdjusted(scale: next)
            }
        }
    }

    func setStageMode(_ m: CompareMode) {
        withAnimation(Self.motion) { stage.mode = m }
        stage.fitRequest += 1
    }

    func toggleStageWipeLine() {
        withAnimation(Self.motion) { stage.wipeLine.toggle() }
    }
}
