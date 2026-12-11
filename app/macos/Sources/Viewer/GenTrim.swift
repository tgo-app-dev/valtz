import AppKit
import SwiftUI

/// The Gen stage's TRIM (DESIGN §10a Gen): the one clip or sound on the
/// stage marked in and out where the clock is -- the marks shown on the
/// scrubber, |< and >| stopping at them before the start and the end --
/// a clip stepped a frame at a time, a sound a frame of the rate chosen
/// for it. The tick makes the span a clip or a sound of its own: the
/// source's edited copy, its layer's marks set, flattened -- into the
/// Scratch Tray and onto the stage.

/// A trim being set: the marks in the source's own units -- a clip's
/// frames, a sound's milliseconds -- inclusive, as the core counts a
/// layer's marks (project::LayerTime).
struct GenTrim: Equatable, Sendable {
    let asset: String
    let kind: String
    /// What the marks count in: the clip's frame rate, or milliseconds.
    let rate: FrameRate
    /// The source's length in those units.
    let length: Int
    var markIn: Int?
    var markOut: Int?

    /// When mark `n` is, in seconds.
    func seconds(_ n: Int) -> Double { Double(n) / rate.fps }

    /// The span kept: its first and last unit.
    var span: (first: Int, last: Int) {
        (markIn ?? 0, markOut ?? max(0, length - 1))
    }

    /// Nothing cut off either way.
    var isWhole: Bool {
        span.first <= 0 && span.last >= length - 1
    }

    /// How long the kept span lasts, in seconds.
    var keptSeconds: Double {
        Double(max(0, span.last - span.first + 1)) / rate.fps
    }
}

/// The frame rates a sound is stepped at while trimmed (◁| |▷): a
/// clip's, or finer.
enum GenTrimStep {
    static let rates = [24, 25, 30, 50, 60, 100, 1000]
}

extension AppModel {
    /// The trim being set, while its clip or sound is still the stage's
    /// one item.
    var genTrimShown: GenTrim? {
        guard let t = genTrim, genToolAsset?.id == t.asset else { return nil }
        return t
    }

    /// The one clip or sound on the stage can be trimmed.
    var genCanTrim: Bool {
        guard let a = genToolAsset, !a.isComposition,
              a.kind == "video" || a.kind == "audio" else { return false }
        return genPlayback.duration > 0
    }

    func beginGenTrim() {
        guard genCanTrim, let a = genToolAsset else { return }
        let rate = genFrameRate
        let n = max(1, Int((genPlayback.duration * rate.fps).rounded()))
        genResolveOpen = false
        genGuideOpen = false
        genCrop = nil
        withAnimation(Self.motion) {
            genTrim = GenTrim(asset: a.id, kind: a.kind, rate: rate,
                              length: a.info?.frames.flatMap {
                                  a.kind == "video" && $0 > 0 ? $0 : nil
                              } ?? n)
        }
    }

    func endGenTrim() {
        guard genTrim != nil else { return }
        withAnimation(Self.motion) { genTrim = nil }
    }

    /// Mark In (or Out) where the clock is: the frame shown -- a sound's
    /// millisecond -- held to the source. A mark past the other clears
    /// that one.
    func markGenTrim(in isIn: Bool) {
        guard var t = genTrimShown else { return }
        let n = min(t.rate.frame(at: genPlayback.time), max(0, t.length - 1))
        if isIn {
            t.markIn = n
            if let o = t.markOut, o < n { t.markOut = nil }
        } else {
            t.markOut = n
            if let i = t.markIn, i > n { t.markIn = nil }
        }
        withAnimation(.smooth(duration: 0.15)) { genTrim = t }
    }

    /// |<: back to the mark-in, then to the start -- two steps.
    func genPrevious() {
        let now = genPlayback.time
        var to = 0.0
        if let t = genTrimShown, let i = t.markIn {
            let at = t.seconds(i)
            if at < now - 1e-3 { to = at }
        }
        genPlayback.seek(to)
    }

    /// >|: on to the mark-out, then to the end.
    func genNext() {
        let now = genPlayback.time
        var to = genPlayback.duration
        if let t = genTrimShown, let o = t.markOut {
            let at = t.seconds(o)
            if at > now + 1e-3 { to = at }
        }
        genPlayback.seek(to)
    }

    /// A sound's step while trimmed: one frame of the rate chosen.
    var genTrimStepSeconds: Double? {
        guard let t = genTrimShown, t.kind == "audio" else { return nil }
        return 1 / Double(max(1, genTrimAudioRate))
    }

    /// The tick: the marked span made a clip or sound of its own -- the
    /// source's edited copy (a scratch composition), its layer's marks
    /// set, flattened -- into the Scratch Tray and onto the stage.
    func genCommitTrim() {
        guard let t = genTrimShown, !genTrimBusy,
              let a = asset(id: t.asset), let core, let projectId else {
            return
        }
        if t.isWhole {
            flash(String(localized: "Nothing is cut off: mark where it should begin or end."),
                  level: .info)
            return
        }
        var time = LayerTimeDTO()
        time.in = t.span.first
        time.out = t.span.last
        time.rateNum = t.rate.num
        time.rateDen = t.rate.den
        let json = time.json
        let name = String(localized: "\(a.name), trimmed")
        let source = a.id
        genTrimBusy = true
        genLog.info("trim \(t.span.first)...\(t.span.last) at \(t.rate.num)/\(t.rate.den)")
        Task { @MainActor [weak self] in
            let r = await Task.detached { () -> CoreReply in
                let m = core.assetOp(project: projectId, "modify",
                                     ["asset": source, "name": name])
                guard m.ok, let copy = m["asset"] as? String else { return m }
                _ = core.assetOp(project: projectId, "mark-scratch",
                                 ["asset": copy])
                let s = core.setLayerTime(project: projectId, asset: copy,
                                          layer: "", json)
                guard s.ok else { return s }
                return core.assetOp(project: projectId, "flatten",
                                    ["asset": copy, "name": name])
            }.value
            guard let self else { return }
            self.genTrimBusy = false
            guard r.ok, let made = r["asset"] as? String else {
                self.flash(r.message, level: .error)
                self.reloadAssets()
                return
            }
            self.endGenTrim()
            self.putInTray([made], toStage: true)
        }
    }
}

/// The trim's row under the stage, beside the five-button transport:
/// Mark In and Mark Out, the span kept, a sound's step rate, then the
/// tick and the (x).
struct GenTrimTools: View {
    @Bindable var model: AppModel
    let trim: GenTrim

    var body: some View {
        let r = trim.rate
        let busy = model.genTrimBusy
        HStack(spacing: 10) {
            HStack(spacing: 2) {
                TitleBarButton(symbol: "arrow.right.to.line",
                               title: "Mark In",
                               help: "Where it begins: the frame shown (I)",
                               on: trim.markIn != nil, labeled: true) {
                    model.markGenTrim(in: true)
                }
                TitleBarButton(symbol: "arrow.left.to.line",
                               title: "Mark Out",
                               help: "Where it ends: the frame shown, kept (O)",
                               on: trim.markOut != nil, labeled: true) {
                    model.markGenTrim(in: false)
                }
            }
            .disabled(busy)
            .titleBarCapsule()
            Text(verbatim: "\(r.timecode(trim.span.first)) – \(r.timecode(trim.span.last)) · \(Self.seconds(trim.keptSeconds))")
                .font(.system(size: 12).monospacedDigit())
                .foregroundStyle(.secondary)
                .padding(.horizontal, 10)
                .titleBarCapsule()
                .help("What is kept: its first and last frame, and how long it lasts")
            if trim.kind == "audio" {
                Menu {
                    ForEach(GenTrimStep.rates, id: \.self) { n in
                        Button {
                            model.genTrimAudioRate = n
                        } label: {
                            if n == model.genTrimAudioRate {
                                Label(Self.rateText(n),
                                      systemImage: "checkmark")
                            } else {
                                Text(verbatim: Self.rateText(n))
                            }
                        }
                    }
                } label: {
                    Text(verbatim: Self.rateText(model.genTrimAudioRate))
                        .font(.system(size: 13).monospacedDigit())
                }
                .menuStyle(.borderlessButton)
                .fixedSize()
                .padding(.horizontal, 10)
                .titleBarCapsule()
                .help("The frame rate a sound is stepped at: how far ◁| and |▷ move it")
                .disabled(busy)
            }
            HStack(spacing: 2) {
                if busy {
                    ProgressView().controlSize(.small)
                        .frame(width: 28, height: 28)
                } else {
                    TitleBarButton(symbol: "checkmark", title: "Trim",
                                   help: "Trim: what lies between the marks, a new one into the Scratch Tray and onto the stage") {
                        model.genCommitTrim()
                    }
                }
                TitleBarButton(symbol: "xmark", title: "Cancel",
                               help: "Leave the trim, nothing cut") {
                    model.endGenTrim()
                }
                .disabled(busy)
            }
            .titleBarCapsule()
        }
        .fixedSize()
    }

    /// "30 fps"; a thousand a second "1 ms".
    static func rateText(_ n: Int) -> String {
        n >= 1000 ? String(localized: "1 ms")
            : String(localized: "\(String(n)) fps")
    }

    /// "1.375 s".
    static func seconds(_ s: Double) -> String {
        String(localized: "\(String(format: "%.3f", s)) s")
    }
}
