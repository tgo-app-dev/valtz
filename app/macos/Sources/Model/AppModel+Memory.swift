import AVFoundation
import AppKit
import CoreGraphics
import ImageIO
import Observation
import SwiftUI
import UniformTypeIdentifiers

// MARK: - The generation card's MEMORY (M 1 2 3)

/// One slot of a generation card's memory: the card's settings for its
/// target, as they were when M and the slot's number were clicked --
/// the model, Favor and Custom's values (Tune), the shape and size, a
/// clip's length and its rows, a song's or a voice's, the seed; or
/// Procedural's size, length and where it thinks. Every field is
/// optional in a save, so a later field reads an older slot as unset.
struct GenerationMemory: Codable, Equatable, Sendable {
    var model: String = ""
    /// Favor; "custom" with `customBase` the preset Custom starts from.
    var preference: String = Preference.balanced.rawValue
    var customBase: String?
    /// Custom's values (the Tune panel's) and the model they are of.
    var tuningModel: String?
    var tuning: Tuning?
    var orientation: String?
    var aspectRatio: String?
    var sizeClass: Int?
    var customWidth: Int?
    var customHeight: Int?
    /// The size as made, and a length in seconds: what a generate node
    /// takes (its own settings are those).
    var width: Int?
    var height: Int?
    var seconds: Double?
    var clipSeconds: Int?
    var clipCustomFrames: Int?
    var regenerateHighRes: Bool?
    var keepLatents: Bool?
    var keepSongSound: Bool?
    var songPlan: String?
    var songSeconds: Int?
    var speechSeconds: Int?
    var seed: String?
    var proceduralWidth: Int?
    var proceduralHeight: Int?
    var proceduralSeconds: Double?
    var proceduralScene: Bool?
    var backend: String?
}

extension AppModel {
    /// The slots kept, by target ("video", "image", "audio",
    /// "procedural") and number: the person's own -- this Mac user's
    /// defaults, across projects and windows; a scripted snapshot run's
    /// in memory alone.
    private static let generationMemoryKey = "generation.memory"

    static func loadGenerationMemory() -> [String: [String: GenerationMemory]] {
        guard keepsCustomTunings,
              let d = UserDefaults.standard.data(forKey: generationMemoryKey),
              let m = try? JSONDecoder().decode(
                  [String: [String: GenerationMemory]].self, from: d)
        else { return [:] }
        return m
    }

    /// What slot `n` of `target` holds; nil before it is set.
    func generationMemorySlot(_ target: Modality, _ n: Int)
        -> GenerationMemory? {
        generationMemory[target.rawValue]?[String(n)]
    }

    /// The card's settings now kept in slot `n` of its target.
    func storeGenerationMemory(_ n: Int) {
        let t = activeModality
        // A plan is not a card's settings: nothing kept (M is greyed).
        guard t != .agent, !isPlanner else { return }
        keepGenerationMemory(captureGenerationMemory(), t, n)
    }

    /// Slot `n` of the card's target put back; before it is set, nothing.
    /// On the Multi-shot Planner a slot is a MODEL's settings: asked
    /// first, then the planner left for them (the plan kept, in Assets).
    func recallGenerationMemory(_ n: Int) {
        guard let m = generationMemorySlot(activeModality, n) else { return }
        if isPlanner {
            guard confirmLeavingPlan(n) else { return }
            withAnimation(Self.motion) {
                plannerOn = false
                syncPlannerSide()
            }
        }
        applyGenerationMemory(m)
    }

    /// Leave the plan for memory `n`'s settings? A scripted run takes
    /// VALTZ_SNAPSHOT_LEAVE_PLAN's answer -- "leave" (the default) or
    /// "cancel".
    private func confirmLeavingPlan(_ n: Int) -> Bool {
        let title = String(localized: "Leave the Multi-shot Planner for memory \(n)?")
        let info = String(localized: "Memory \(n) holds a model's settings: the card leaves the plan for them. The plan is kept in Assets -- open it again, or choose Multi-shot Planner in the model field.")
        let env = ProcessInfo.processInfo.environment
        if env["VALTZ_SNAPSHOT"] != nil {
            let answer = env["VALTZ_SNAPSHOT_LEAVE_PLAN"] ?? "leave"
            FileHandle.standardError.write(Data(
                "snapshot: leave-plan memory=\(n) answer=\(answer)\n".utf8))
            return answer != "cancel"
        }
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = info
        alert.addButton(withTitle: String(localized: "Leave the Plan"))
        alert.addButton(withTitle: String(localized: "Cancel"))
        return alert.runModal() == .alertFirstButtonReturn
    }

    func keepGenerationMemory(_ m: GenerationMemory, _ t: Modality,
                                      _ n: Int) {
        generationMemory[t.rawValue, default: [:]][String(n)] = m
        saveGenerationMemory()
        flash(String(localized: "The settings are kept in memory \(n)."),
              level: .info)
    }

    /// Slot `n` of `target` emptied (MC, then the number): a recall of it
    /// does nothing again. An empty one stays as it is, unsaid.
    func clearGenerationMemory(_ target: Modality, _ n: Int) {
        guard generationMemorySlot(target, n) != nil else { return }
        generationMemory[target.rawValue]?[String(n)] = nil
        saveGenerationMemory()
        flash(String(localized: "Memory \(n) is cleared."), level: .info)
    }

    private func saveGenerationMemory() {
        guard Self.keepsCustomTunings,
              let d = try? JSONEncoder().encode(generationMemory)
        else { return }
        UserDefaults.standard.set(d, forKey: Self.generationMemoryKey)
    }

    /// The card as it is, for its target.
    func captureGenerationMemory() -> GenerationMemory {
        var m = GenerationMemory()
        let t = activeModality
        if t == .procedural {
            m.proceduralWidth = proceduralWidth
            m.proceduralHeight = proceduralHeight
            m.proceduralSeconds = proceduralSeconds
            m.proceduralScene = proceduralScene
            m.backend = agentSettings?.backend
            return m
        }
        m.model = modelChoice
        m.preference = preference.rawValue
        m.customBase = customBase.rawValue
        // Custom's values of the model Start runs -- kept whether or not
        // Favor is Custom now: Tune's panel is the card's too.
        if !runningModel.isEmpty, let tu = customTunings[tuningKey] {
            m.tuningModel = runningModel
            m.tuning = tu
        }
        m.seed = seedText
        if t != .audio {
            m.orientation = orientation.rawValue
            m.aspectRatio = aspectRatio.rawValue
            m.sizeClass = sizeClass.rawValue
            // A size taken from a picture in the prompt is that picture's,
            // not a choice to keep.
            if let c = customSize, !sizeIsBase {
                m.customWidth = c.width
                m.customHeight = c.height
            }
            let d = dimensions
            m.width = d.width
            m.height = d.height
        }
        switch t {
        case .video:
            m.clipSeconds = clipSeconds
            m.clipCustomFrames = clipCustomFrames
            m.seconds = Double(clipFrames) / clipFPS
            m.regenerateHighRes = regenerateHighRes
            m.keepLatents = keepLatents
            m.keepSongSound = keepSongSound
        case .audio:
            m.songPlan = songPlan.rawValue
            m.songSeconds = songSeconds
            m.speechSeconds = speechSeconds
            m.seconds = Double(speaks ? speechSeconds ?? 0
                                      : songSeconds ?? 0)
        default:
            break
        }
        return m
    }

    /// A slot's settings on the card.
    func applyGenerationMemory(_ m: GenerationMemory) {
        let t = activeModality
        if t == .procedural {
            if let w = m.proceduralWidth, let h = m.proceduralHeight {
                setProceduralSize(w, h)
            }
            if let s = m.proceduralSeconds { proceduralSeconds = s }
            if let s = m.proceduralScene { proceduralScene = s }
            if let b = m.backend, b != agentSettings?.backend {
                setAgentSettings(["backend": b])
            }
            return
        }
        withAnimation(Self.motion) {
            // A model no longer offered here: the card's own kept, said.
            if m.model.isEmpty
                || modelOptions(for: t).contains(where: { $0.model == m.model }) {
                modelChoice = m.model
            } else {
                flash(String(localized: "\(modelName(m.model)) is not here: the rest of the settings are recalled."),
                      level: .warning)
            }
            if t != .audio {
                if let o = m.orientation.flatMap(Orientation.init) {
                    orientation = o
                }
                if let r = m.aspectRatio.flatMap(AspectRatio.init) {
                    aspectRatio = r
                }
                if let c = m.sizeClass.flatMap(SizeClass.init) {
                    sizeClass = c
                }
                if let w = m.customWidth, let h = m.customHeight {
                    customSize = PixelSize(width: w, height: h)
                } else if m.sizeClass != nil {
                    customSize = nil
                }
                sizeIsBase = false
            }
            switch t {
            case .video:
                if m.clipSeconds != nil || m.clipCustomFrames != nil {
                    clipSeconds = m.clipSeconds
                    clipCustomFrames = m.clipCustomFrames
                } else if let s = m.seconds {
                    // A node's length: a preset where it is one.
                    if Self.clipLengths.contains(Int(s)),
                       Double(Int(s)) == s {
                        clipSeconds = Int(s)
                        clipCustomFrames = nil
                    } else {
                        clipSeconds = nil
                        clipCustomFrames = Int((s * clipFPS).rounded())
                    }
                }
                if let v = m.regenerateHighRes { regenerateHighRes = v }
                if let v = m.keepLatents { keepLatents = v }
                if let v = m.keepSongSound { keepSongSound = v }
            case .audio:
                if let p = m.songPlan.flatMap(SongPlan.init) { songPlan = p }
                if m.songSeconds != nil || m.speechSeconds != nil {
                    songSeconds = m.songSeconds
                    speechSeconds = m.speechSeconds
                } else if let s = m.seconds {
                    let v = s > 0 ? Int(s.rounded()) : nil
                    songSeconds = v
                    speechSeconds = v
                }
            default:
                break
            }
            if let s = m.seed { seedText = s }
            // Custom's values back for the model they are of.
            if let tm = m.tuningModel, let tu = m.tuning {
                customTunings[baseModel(tm)] = tu
                saveCustomTunings()
            }
            let p = Preference(rawValue: m.preference) ?? .balanced
            if p == .custom {
                customBase = m.customBase.flatMap(Preference.init)
                    ?? .balanced
                preference = .custom
            } else {
                preference = p
                showsTuning = false
            }
            refreshTuning()
        }
    }

    // ---- a generate node's (the Atlas)

    /// Slot `n` of the node's target set to the node's settings.
    func storeNodeMemory(_ node: GenerateNodeDTO, _ n: Int) {
        guard let t = Modality(rawValue: node.target),
              [.video, .image, .audio].contains(t) else { return }
        var m = GenerationMemory()
        m.model = node.model
        m.preference = node.custom ? Preference.custom.rawValue
                                   : node.preference
        m.customBase = node.preference
        if node.width > 0, node.height > 0 {
            m.width = node.width
            m.height = node.height
            m.customWidth = node.width
            m.customHeight = node.height
        }
        if node.seconds > 0 { m.seconds = node.seconds }
        m.seed = node.seed >= 0 ? String(node.seed) : ""
        let tm = atlasNodeModel(node)
        if let core, let projectId, !tm.isEmpty {
            let r = core.generateNode(project: projectId, "get",
                                      ["node": node.id])
            let raw = (r.payload["node"] as? [String: Any])?["tuning"]
                as? [String: Any] ?? [:]
            if !raw.isEmpty,
               let info = core.tuning(
                   model: tm, preference: node.preference,
                   edit: t == .image && !node.refs.isEmpty, overrides: raw) {
                m.tuningModel = tm
                m.tuning = info.tuning
            }
        }
        keepGenerationMemory(m, t, n)
    }

    /// Slot `n` of the node's target laid on the node (not one run).
    func recallNodeMemory(_ node: GenerateNodeDTO, _ n: Int) {
        guard let t = Modality(rawValue: node.target),
              let m = generationMemorySlot(t, n), node.started == nil
        else { return }
        let p = Preference(rawValue: m.preference) ?? .balanced
        var s: [String: Any] = [
            "model": m.model,
            "custom": p == .custom,
            "preference": p == .custom
                ? (m.customBase ?? Preference.balanced.rawValue)
                : p.rawValue,
        ]
        if t != .audio, let w = m.width, let h = m.height, w > 0, h > 0 {
            s["width"] = w
            s["height"] = h
        }
        if let sec = m.seconds, sec > 0 { s["seconds"] = sec }
        if let seed = m.seed {
            s["seed"] = Int64(seed) ?? -1
        }
        // Custom's values where they are of the model the node runs.
        if let tu = m.tuning, let tm = m.tuningModel,
           baseModel(tm) == baseModel(m.model.isEmpty
                                      ? atlasNodeModel(node) : m.model) {
            s["tuning"] = tu.json
        }
        atlasNodeFields[node.id] = [:]
        atlasSetNode(node.id, s)
    }
}
