import AppKit
import AVKit
import Carbon.HIToolbox
import ImageIO
import ScreenCaptureKit
import SwiftUI
import UniformTypeIdentifiers

// The snapshot run (VALTZ_SNAPSHOT_*), in parts: The summary line every run prints.

extension AppDelegate {
    @MainActor
    func snapshotSummary(env: [String: String], path: String,
                         delay: Double) async {
        if let m = model {
            // The focus's undo as it is now (no event may have come
            // since the last scripted step).
            m.refreshTextUndo()
            let ready = m.capabilities
                .filter { $0.availability == "ready" }
                .map(\.capability)
            let models = m.installedImageModels.map(\.model)
            // The tray's words, a clip's keyframes, Favor's hint and
            // Custom's values (the model's own).
            let trayLead = ComposerStack.summaryLead(m)
                .replacingOccurrences(of: " ", with: "_")
            var keyframes = "-"
            if let k = m.keyframes {
                keyframes = k.first?.url.lastPathComponent ?? ""
                if let l = k.last {
                    keyframes += ">" + l.url.lastPathComponent
                }
            }
            let preset = m.preferenceHint
                .replacingOccurrences(of: " ", with: "_")
            var tuneValues = "-"
            if let t = m.tuningInfo?.tuning {
                let nums: [String] = ["steps", "video_shift", "audio_shift",
                                      "sol_tau", "regenerate_sol_tau",
                                      "controlnet_scale"]
                    .compactMap { k in
                        t.numbers[k].map {
                            "\(k):\(String(format: "%g", $0))"
                        } ?? t.schedules[k].map {
                            "\(k):" + $0.replacingOccurrences(of: ",",
                                                              with: "/")
                        }
                    }
                // The switches on (the refine's among them).
                let on = t.flags.keys.filter { t.flags[$0] == true }.sorted()
                let loras: [String] = t.loras.filter(\.on).map {
                    URL(fileURLWithPath: $0.path).lastPathComponent
                }
                let picked: [String] = t.choices.keys.sorted().map {
                    "\($0):\(t.choices[$0] ?? "")"
                }
                tuneValues = (nums + picked).joined(separator: ",") + ";"
                    + loras.joined(separator: "+") + ";"
                    + on.joined(separator: "+")
            }
            // A zoomed clip's frame on the card.
            let videoShown: String = m.stageVideoRect.map { r in
                "\(Int(r.minX)),\(Int(r.minY)),\(Int(r.width))x\(Int(r.height))"
            } ?? "-"
            // What a stack's frames are drawn at (they follow the zoom).
            let videoRender: String = (ClipZoomView.shown?.player?
                .currentItem?.videoComposition?.renderSize).map {
                    "\(Int($0.width))x\(Int($0.height))"
                } ?? "-"
            let line = "snapshot: project=\(m.projectName) "
                + "assets=\(m.assets.count) imageModel=\(m.imageModel) "
                + "editModel=\(m.editModel) willEdit=\(m.willEdit) "
                + "modality=\(m.modality.rawValue) "
                + "modelChoice=\(m.modelChoice.isEmpty ? "auto" : m.modelChoice) "
                + "panel=\(String(describing: m.openPanel)) "
                + "compact=\(m.promptCompact) "
                + "title=\(m.windowTitle) inspector=\(m.inspectorOpen) "
                + "titlebarHover=\(m.titlebarHover) "
                + "anonymous=\(m.isAnonymous) projectPath=\(m.projectPath) "
                + "base=\(m.baseAttachment?.url.lastPathComponent ?? "-") refs=\(m.promptAttachments.filter { !$0.isBase }.count) "
                + "dragReady=\(m.stageDragReady && m.canDragStage) attachments=\(m.promptAttachments.count) "
                + "hits=\(m.searchHits.sorted()) "
                + "window=\(NSApp.windows.first { $0.isVisible }.map { "\(Int($0.frame.width))x\(Int($0.frame.height))" } ?? "-") "
                + "screen=\(NSScreen.main.map { "\(Int($0.visibleFrame.width))x\(Int($0.visibleFrame.height))" } ?? "-") "
                + "installed=\(models) ready=\(ready) "
                + "zoom=\(m.currentViewer.zoomText) fit=\(m.currentViewer.fitting) actual=\(m.currentViewer.isActualSize) canZoom=\(m.canZoom) videoShown=\(videoShown) videoRender=\(videoRender) \(Self.cardSummary(m)) \(Self.scrubberSummary()) "
                + "output=\(m.dimensions.width)x\(m.dimensions.height) "
                + "sizes=\(m.sizeClasses.map { "\($0)" }.joined(separator: ",")) "
                + "regenerate=\(m.regenerateDraft.map { "\($0.width)x\($0.height)>\(m.dimensions.width)x\(m.dimensions.height)" } ?? (m.regenerateMissing ? "missing" : "-")) "
                + "highRes=\(m.regenerateOffered == nil ? "-" : m.regenerateHighRes ? "on" : "off") tuneRegen=\(m.tuningInfo?.tuning.twoPassBy ?? "-") "
                + "leftOut=\(m.leftOutWeights(m.tuningInfo).joined(separator: "+").isEmpty ? "-" : m.leftOutWeights(m.tuningInfo).joined(separator: "+")) "
                + "composer=\(Int(m.composerWidth))/\(Int(m.composerColumn)) "
                + "drawers=\(m.drawerWidths.sorted { $0.key < $1.key }.map { "\($0.key):\(Int($0.value))" }.joined(separator: ",")) "
                + "headers=\(m.trayHeaders) headerScroll=\(m.trayScrollFrame.isNull ? "-" : "\(Int(m.trayScrollFrame.minX)),\(Int(m.trayScrollFrame.minY)),\(Int(m.trayScrollFrame.width))x\(Int(m.trayScrollFrame.height))") "
                + "sizeShown=\(m.sizeChoice.map { "\($0)" } ?? "custom") "
                + "custom=\(m.customSize != nil) customSize=\(m.customSize.map { "\($0.width)x\($0.height)" } ?? "-") typedMax=\(m.typedMaxEdge) orientation=\(m.shownOrientation.rawValue) "
                + "ratioShown=\(m.showsAspectRatio) "
                + "marked=\(m.promptMarked.replacingOccurrences(of: "\u{FFFC}", with: "[*]").replacingOccurrences(of: " ", with: "_")) "
                + "languages=\(L10n.available.joined(separator: ",")) "
                + "baseHint=\(m.baseHint.flatMap { h in m.promptAttachments.first { $0.id == h }?.url.lastPathComponent } ?? "-") "
                + "refs=\(m.promptAttachments.map { a in (a.isBase ? "*" : "") + (a.ownCopy ? "+" : "") + (m.cutsToLength(a) == false ? "~" : "") + (m.readsLatentsOnly(a) == true ? "^" : "") + a.url.lastPathComponent + (m.referenceNumber(a).map { "#\($0)" } ?? "") }.joined(separator: ",")) cutTo=\(String(format: "%.3f", m.referenceCutSeconds)) rowMissing=\(m.promptAttachments.filter { a in a.asset.map { id in !m.assets.contains { $0.id == id } } ?? false }.count) "
                + "active=\((m.stageAssetId.flatMap { m.asset(id: $0) }?.name ?? "-").replacingOccurrences(of: " ", with: "_")) "
                + "assets=\(m.assets.count) ops=\(Dictionary(grouping: m.assets, by: { $0.op ?? "import" }).map { "\($0.key):\($0.value.count)" }.sorted().joined(separator: ",")) stale=\(m.staleCount) folders=\(m.assetFolders.map { f in "\(f.name)\(m.closedFolders.contains(f.id) ? "-folded" : ""):\(m.assets.filter { $0.folder == f.id }.count)" }.joined(separator: "|").replacingOccurrences(of: " ", with: "_")) renaming=\(m.renamingAsset ?? "-") "
                + "mentions=\(m.promptMentions.count) focus=\(m.promptAttachments.firstIndex { $0.id == m.focusedReference }.map(String.init) ?? "-") "
                + "stack=\(m.stackPlayback.map { "\($0.width)x\($0.height)/\($0.frames)f/\($0.clips.count)clips" } ?? "-") "
                + "look=\(m.stageStack?.layerStack.map { l in let k = m.layerLook(l.id); return "\(l.id.isEmpty ? "0" : l.id):\(k.adjust ? "a" : "")\(k.place ? "p" : "")\(k.turn ? "t" : "")\(k.keyed ? "k" : "")" }.joined(separator: ",") ?? "-") "
                + "layers=\(m.stageStack?.layerStack.map { "\($0.id.isEmpty ? "0" : $0.id)\($0.visible ? "" : "-hidden")\($0.isEmpty ? "-empty" : "")\($0.isMarkup ? "-markup\($0.markup?.raster.isEmpty == false ? "+px" : "")\($0.markup.map { "+\($0.objects.count)obj" } ?? "")" : "")\($0.mask ? "-mask" : "")" }.joined(separator: ",") ?? "-") selectedLayer=\(m.activeLayer.isEmpty ? "0" : m.activeLayer) selectedLayers=\(m.selectedLayers.map { $0.isEmpty ? "0" : $0 }.sorted()) inspector=\(m.inspectorStacked ? "stacked" : "one"):\(InspectorTab.allCases.filter { !m.inspectorFolded.contains($0) }.map(\.rawValue).joined(separator: "+")) panels=\(Self.panelSummary(m)) tasks=\(Self.taskSummary(m)) projectOutput=\(m.projectOutput.color),\(m.projectOutput.fps.map(String.init).joined(separator: "/")),\(m.projectOutput.channels),\(m.projectOutput.sampleRate),\(m.projectOutput.intermediate) options=\(m.modelOptions(for: m.activeModality).map(\.name).joined(separator: "|").replacingOccurrences(of: " ", with: "_")) runningModel=\(m.runningModel) hint=\(String(m.promptHint.prefix(40)).replacingOccurrences(of: " ", with: "_")) promptCompact=\(m.promptCompact) pictureRoom=\(Int(m.pictureRoom))/\(Int(m.editorRoom)) framed=\(m.stageStack?.canvas.map { c in c.framed ? "\(c.fw ?? 0)x\(c.fh ?? 0)" + (c.resized ? "@\(c.w)x\(c.h)" : "") : "-" } ?? "-") "
                + "markup=\(m.markupOpen ? m.markup.tool.rawValue : "off"):sel[\(m.markup.selection.map(\.kind.rawValue).joined(separator: ","))\(m.markup.drawing ? "+drawing" : "")]@\(m.markup.selectionLayer ?? "-") "
                // The first selected object's style: a text's
                // alignment and spacing, its effects.
                + "markupStyle=\(m.markup.selection.first.map { o in [o.kind == .text ? (o.align ?? "left") : nil, o.lineSpacing.map { String(format: "x%.1f", $0) }, o.effects.isEmpty ? nil : o.effects.map(\.kind.rawValue).joined(separator: "+"), o.gradient.map { "\($0.kind.rawValue)\($0.stops.count)" }, o.kind == .polygon ? "corners\(o.points.count)" : nil, o.dash, o.arrows.map { "arrows-\($0)" }, o.rotate == 0 ? nil : String(format: "r%.0f", o.rotate), o.flipX ? "fx" : nil, o.flipY ? "fy" : nil].compactMap { $0 }.joined(separator: ":") } ?? "-") "
                + "favor=\(m.preference.rawValue) tuning=\(m.preference == .custom ? m.customSummary : "-") tunePanel=\(m.showsTuning) "
                + "tuneValues=\(tuneValues) "
                + "upscale=\(m.upscaleJob != nil ? "running" : m.canUpscaleLayer ? "offered" : m.upscaleNeedsFlatten ? "flatten-first" : "-") "
                + "capture=\(m.capture.recording ? "recording" : m.showsCapture ? "offered" : "-") captureSources=\(m.captureSources.map(\.kind).joined(separator: ",")) "
                + "viewed=\(m.viewedAsset.flatMap { id in m.asset(id: id)?.name.replacingOccurrences(of: " ", with: "_") } ?? "-") stageLift=\(String(format: "%.2f", m.stageLift)) "
                + "pages=\(m.stagePages) page=\(m.stagePage + 1) layerPages=\(m.stagePicture.map { p in p.layerStack.map { l in "\(l.id.isEmpty ? "0" : l.id):\(p.pageSpan(of: l).map { "\($0.lowerBound + 1)-\($0.upperBound + 1)" } ?? "none")" }.joined(separator: ",") } ?? "-") keyed=\(m.keyedStage) keys=\(m.keyFrames(.place).map(String.init).joined(separator: ",")) "
                + "memoryFailure=\(m.memoryFailure.map { f in "\(f.step):\(MemoryFailure.size(f.need)):\(f.gates.filter { !$0.ok }.map(\.name).joined(separator: "+")):parts=\(f.parts.map(\.name).joined(separator: "+")):plan=\(MemoryFailure.size(f.planPeak))" } ?? "-") "
                + "suggests=\([m.suggestsShorterClip ? "length" : nil, m.suggestsSmallerSize ? "size" : nil, m.suggestsFewerReferences ? "refs" : nil, m.suggestsReadingAQuarter ? "quarter" : nil].compactMap { $0 }.joined(separator: ",")) "
                + "bypassed=\(m.bypassed.map { "\($0)" }.sorted()) "
                + "statusBar=\(m.showsStatusBar) "
                + "statusItems=\(Self.statusItems(m)) "
                + "createTabs=\(m.modalities.map(\.rawValue).joined(separator: ",")) "
                + "agentSpeed=\(m.agentShowsSpeed ? "on" : "off") "
                // The stage player's own controls: floating, or none
                // (the timeline open).
                + "playerControls=\(NSApp.windows.first { $0.isVisible }?.contentView.flatMap { Self.find(AVPlayerView.self, in: $0) }.map { $0.controlsStyle == .none ? "none" : "floating" } ?? "-") "
                // The fleet: in one or not, its members reached, a
                // job served here.
                + "fleet=\(m.fleet?.config.map { $0.joined ? $0.fleet.replacingOccurrences(of: " ", with: "_") : "-" } ?? "off"):\((m.fleet?.members ?? []).filter { $0.state == "connected" }.map { $0.name.replacingOccurrences(of: " ", with: "_") }.joined(separator: ",")) "
                + "fleetServing=\(m.fleetServing.map { "\($0.from)/\($0.op)/\(Int(($0.progress ?? 0) * 100))%" } ?? "-") "
                + "fleetAsks=\(m.fleetAsks.count) "
                + "localNetwork=\(m.fleet?.localNetwork.flatMap { $0.isEmpty ? nil : $0 } ?? "-") "
                + "load=ane:\(m.monitor.load.ane.map { String(format: "%.1f", $0) } ?? "-"),gpu:\(m.monitor.load.gpu.map { String(format: "%.1f", $0) } ?? "-"),ram:\(m.monitor.load.footprint.map { String(format: "%.2fGB", $0 / 1e9) } ?? "-"),sys:\(m.monitor.load.systemUsed.map { String(format: "%.2fGB", $0 / 1e9) } ?? "-") "
                + "flops=\(Self.flopsSummary(m.monitor.load.flops)) "
                + "fleetFlops=\(Self.flopsSummary(m.monitor.load.fleet)) "
                + "thermal=\(m.monitor.thermal?.verdict ?? "-"):\(m.monitor.thermalLabel.replacingOccurrences(of: " ", with: "_")) "
                + "firstResponder=\(NSApp.windows.first { $0.isVisible }?.firstResponder.map { r in ((r as? NSTextView)?.delegate as? NSTextField).map { "field(\($0.placeholderString ?? $0.stringValue))" } ?? String(describing: type(of: r)) } ?? "-") "
                + "stageA=\(m.stage.aLabel.replacingOccurrences(of: " ", with: "_")) stageB=\(m.stage.bLabel.replacingOccurrences(of: " ", with: "_")) "
                + "history=\(m.history.count) current=\(m.currentSlot.map { "\($0)" } ?? "-") takesCompare=\(m.stageTakesCompare) compareOn=\(m.compareOn) compareB=\(m.stage.b.map { "\($0.width)x\($0.height)" } ?? "-")@\(String(format: "%.4f", m.stage.bFit.scale)),\(String(format: "%.1f", m.stage.bFit.origin.x)),\(String(format: "%.1f", m.stage.bFit.origin.y)) compareA=\(m.stage.a.map { "\($0.width)x\($0.height)" } ?? "-") mode=\(m.stage.mode) dirty=\(m.document.dirty) untitled=\(m.document.untitled) undoNext=\(m.document.undo ?? "-") redoNext=\(m.document.redo ?? "-") undoTitle=\(m.undoMenuTitle.replacingOccurrences(of: " ", with: "_")) textUndo=\(m.textUndo.map { "\($0.canUndo)" } ?? "-") compared=\(m.stage.aCompared.map { _ in "a" } ?? "")\(m.stage.bCompared.map { _ in "b" } ?? "") "
                + "stageMode=\(m.stage.mode.rawValue) "
                + "bFit=\(m.stage.bFit.scale)@\(m.stage.bFit.origin.x),\(m.stage.bFit.origin.y) "
                + "b=\(m.stage.b.map { "\($0.width)x\($0.height)" } ?? "-") "
                + "a=\(m.stage.a.map { "\($0.width)x\($0.height)" } ?? "-") "
                + "clip=\(m.stage.clip.map { "\($0.frames.count)f@\($0.fps)" } ?? "-") "
                + "video=\(m.stage.video?.lastPathComponent ?? "-") stageVisible=\(m.stageVisible) viewOnly=\(m.viewOnly) stageCorners=\(m.roundStageCorners ? "round" : "square") suggestion=\(m.enhanced != nil) "
                + "clipFrames=\(m.clipFrames) favorHint=\(m.preferenceHint.replacingOccurrences(of: " ", with: "_")) "
                + "wipeLine=\(m.stage.wipeLine) canDragStage=\(m.canDragStage) "
                + "lastError=\(m.log.last { $0.level == "error" }?.text ?? "-") "
                + "banner=\((m.banner ?? "-").replacingOccurrences(of: " ", with: "_")) "
                + "generating=\(m.isGenerating) exporting=\(m.exportShow != nil) "
                + "stackFrames=\(m.stackCounts.map { "\($0.drawn)/\($0.skipped)" } ?? "-") "
                + "promptText=\(m.prompt.replacingOccurrences(of: " ", with: "_").replacingOccurrences(of: "\n", with: "|")) "
                + "immersive=\(m.promptImmersive) editorEdited=\(m.editorEdited) tabs=\(m.promptTabs.count) activeTab=\(m.activePromptTab) tabTitles=\(m.promptTabs.indices.map { m.promptTabTitle($0).replacingOccurrences(of: " ", with: "_") }.joined(separator: "|")) markdown=\(m.promptMarkdown) "
                + "promptAsset=\(m.promptAssetId ?? "-") unbound=\(m.unboundRefTags.joined(separator: ",")) refTags=\(AppModel.refTags(in: m.prompt).count) prompts=\(m.assets.filter(\.isPrompt).count) "
                + "references=\(m.usesReferences) badges=\(m.promptAttachments.map { (m.referenceBadge($0) ?? "-") + ($0.continues ? ($0.fromLatents ? ($0.cleaned ? ">LC" : $0.through ? ">LT" : ">L") : ">") : "") }.joined(separator: ",")) canContinue=\(m.canContinueClip) latentRow=\(m.offersKeepLatents ? (m.keepLatents ? "on" : "off") : "-") guides=\(m.guideLengths.map { "\($0.asked):\($0.frames)" }.joined(separator: ",")) running=\(m.runningModel) clipRows=\(m.activeModality == .video) lengthStyle=\(m.clipLengthStyle.rawValue) lengthScale=\(m.clipLengthScale.lowest)-\(m.clipLengthScale.highest)/\(m.clipLengthScale.step) clipFrames=\(m.clipFrames) canStart=\(m.canStart) "
                + "trayLead=\(trayLead) keyframes=\(keyframes) preset=\(preset) "
                + "songPlan=\(m.songPlan.rawValue) songLength=\(m.songSeconds.map(String.init) ?? "auto") "
                + "lyrics=\(m.songWords.sections)s/\(m.songWords.lines)l style=\(m.songWords.style.replacingOccurrences(of: " ", with: "_")) "
                + "audio=\(m.stageIsAudio) rate=\(m.stageFrameRate.num)/\(m.stageFrameRate.den) timecode=\(m.stageFrameRate.timecode(m.videoFrame)) "
                + "crop=\(m.crop.json.keys.sorted().map { "\($0):\(m.crop.json[$0]!)" }.joined(separator: ",")) "
                + "guides=\(m.showsGuides) "
                + "cropPlaced=\(m.stageCropPlacement.map { "\(Int($0.canvas.width))x\(Int($0.canvas.height))" } ?? "-") "
                + "trim=\(m.trim.markIn.map(String.init) ?? "-")..\(m.trim.markOut.map(String.init) ?? "-") offset=\(m.trimOffset) "
                + "clipTime=\(m.clipEdge?.rawValue ?? m.trimRate.timecode(m.sourceFrameAtPlayhead)) clipEdge=\(m.clipEdge?.rawValue ?? "-") layerOff=\(m.layerOffStage?.rawValue ?? "-") canEditLayer=\(m.canEditLayerHere) layerEnd=\(m.layerClock.map { $0.end.isFinite ? String(format: "%.3f", $0.end) : "inf" } ?? "-") "
                + "speed=\(m.layerSpeed.keys.map { "\($0.frame):\(CropField.display($0.value.rate))" }.joined(separator: ",")) sound=\(m.layerSound.keys.map { "\($0.frame):\(CropField.display($0.value.volume))/\(CropField.display($0.value.pitch))" }.joined(separator: ",")) followSpeed=\(m.pitchFollowsSpeed) resampled=\(m.layerResampled) timedLayer=\(m.layerIsTimed) layerSound=\(m.layerHasSound) "
                + "viewing=\(m.stageViewingName.map { "\"\($0)\"" } ?? "-") project=\(m.projectViews.first.map { p in (p.kind == "audio" ? "sound" : p.isTimeline ? "timeline" : "still") + (p.ownFrame.map { ":\($0.w)x\($0.h)" } ?? "") + ":\(p.layerStack.count)layers" } ?? "-") "
                + "videoFrame=\(m.videoFrame) showsCrop=\(m.showsCrop) "
                + "showsTrim=\(m.showsTrim) showsAdjust=\(m.showsAdjust) "
                + "adjustKeys=\(m.keyFrames(.adjust)) placeKeys=\(m.keyFrames(.place)) turnKeys=\(m.keyFrames(.turn)) "
                + "cropHere=\(CropField.allCases.map { CropField.display($0.value(m.crop)) }.joined(separator: ",")) videoRate=\(m.videoRate) videoMuted=\(VideoPlayerView.shownPlayer.map { $0.isMuted ? "true" : "false" } ?? "-") "
                + "exposureHere=\(m.adjustments.exposure) rotateHere=\(m.crop.rotate) "
                + "\n"
            FileHandle.standardError.write(Data(line.utf8))
        }
    }
}
