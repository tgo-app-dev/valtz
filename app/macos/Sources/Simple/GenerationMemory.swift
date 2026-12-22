import SwiftUI

/// The memory's slots, one store for the process: every window's card
/// and node reads and keeps the same ones (each AppModel is a window's).
@MainActor @Observable
final class GenerationMemoryStore {
    static let shared = GenerationMemoryStore()
    var slots: [String: [String: GenerationMemory]] =
        AppModel.loadGenerationMemory()
}

/// The generation card's MEMORY, at its top right -- [ M | 1 | 2 | 3 ] --
/// for the Video, Image, Audio and Procedural targets, and on a generate
/// node opened out in the Atlas: three slots of the card's settings per
/// target (GenerationMemory), the person's own, kept across projects and
/// windows. A number recalls its slot (one not set yet: nothing); M, then
/// a number, keeps the settings there -- M dark while it waits, plain
/// again once a number is clicked. With ⌘ held over it M reads MC: MC,
/// then a number, empties that slot. No slot is lit for settings that
/// match it.
struct GenerationMemoryButtons: View {
    @Bindable var model: AppModel
    let target: Modality
    /// A generate node's (the Atlas), else the card's.
    var node: GenerateNodeDTO? = nil
    /// A node already run: its settings are its own; it may be kept, not
    /// changed.
    var frozen = false
    /// The intro's targets on M and slot 1 (the card's group alone).
    var tour = false
    /// Another's settings kept and recalled in the target's slots -- the
    /// planner's segment -- in the card's place.
    var keep: ((Int) -> Void)? = nil
    var recall: ((Int) -> Void)? = nil

    /// What the next number does: recall (none), keep (M), empty (MC).
    private enum Armed { case none, store, clear }
    @State private var armed: Armed = .none
    /// The pointer over M, and ⌘ held meanwhile: M reads MC.
    @State private var overM = false
    @State private var command = false
    @State private var flagsWatch: Any?

    /// M's width: MC's, so it does not change as ⌘ is pressed.
    private static let mWidth: CGFloat = 30

    /// The card on the Multi-shot Planner: a plan is not settings a slot
    /// keeps, so M is greyed; a number still recalls a model's settings,
    /// asked first (AppModel.recallGenerationMemory).
    private var onPlan: Bool {
        node == nil && keep == nil && model.isPlanner
    }

    var body: some View {
        let clears = armed == .clear || (overM && command)
        HStack(spacing: 0) {
            button(Text(verbatim: clears ? "MC" : "M"),
                   width: Self.mWidth, lit: armed != .none,
                   filled: !onPlan) {
                pressM()
            }
            .disabled(onPlan)
            .tourTarget("gen.memory.m", if: tour)
            .onHover { inside in
                overM = inside
                command = NSEvent.modifierFlags.contains(.command)
                watchCommand(inside)
            }
            .help(onPlan
                  ? String(localized: "A multi-shot plan is not kept in memory: a number brings back a model's settings, leaving the plan")
                  : clears
                  ? String(localized: "Clear: click a number to empty that memory")
                  : armed == .store
                      ? String(localized: "Click a number to keep the settings there")
                      : String(localized: "Memory: click M, then a number, to keep these settings there; with ⌘ held, MC empties one"))
            .accessibilityLabel(clears ? Text("Clear Memory") : Text("Memory"))
            ForEach(1...3, id: \.self) { n in
                Divider().frame(height: 12)
                let set = model.generationMemorySlot(target, n) != nil
                button(Text(verbatim: String(n)), width: 22, lit: false,
                       filled: set) {
                    slot(n)
                }
                .tourTarget("gen.memory.slot", if: tour && n == 1)
                .disabled(armed == .none && frozen)
                .help(armed == .clear
                      ? String(localized: "Clear memory \(n)")
                      : armed == .store
                          ? String(localized: "Keep the settings in memory \(n)")
                          : set && onPlan ? String(localized: "Leave the plan for the settings kept in memory \(n)")
                          : set ? String(localized: "Recall the settings kept in memory \(n)")
                                : String(localized: "Memory \(n) is empty: click M, then \(n), to keep the settings there"))
                .accessibilityLabel(Text("Memory \(n)"))
            }
        }
        .background(Capsule().fill(.quaternary.opacity(0.6)))
        .overlay(Capsule().strokeBorder(.separator, lineWidth: 0.5))
        .fixedSize()
        // The planner chosen while M waited: it waits no more.
        .onChange(of: onPlan) { _, on in
            if on { armed = .none }
        }
        .onDisappear {
            armed = .none
            watchCommand(false)
        }
        // A snapshot run's look (VALTZ_SNAPSHOT_MEMORY_LOOK): "mc" ⌘ held
        // over M, "mc-armed" MC clicked, "m-armed" M clicked -- a held ⌘
        // under a real pointer no posted event gives.
        .onAppear {
            switch ProcessInfo.processInfo
                .environment["VALTZ_SNAPSHOT_MEMORY_LOOK"] {
            case "mc": overM = true; command = true
            case "mc-armed": armed = .clear
            case "m-armed": armed = .store
            default: break
            }
        }
    }

    /// M: keep, or -- ⌘ held over it, MC -- empty; the same again lets it
    /// go.
    private func pressM() {
        let clear = NSEvent.modifierFlags.contains(.command)
        let next: Armed = clear ? .clear : .store
        armed = armed == next ? .none : next
    }

    private func slot(_ n: Int) {
        let was = armed
        armed = .none
        switch was {
        case .store:
            if let keep {
                keep(n)
            } else if let node {
                model.storeNodeMemory(node, n)
            } else {
                model.storeGenerationMemory(n)
            }
        case .clear:
            model.clearGenerationMemory(target, n)
        case .none:
            if let recall {
                recall(n)
            } else if let node {
                model.recallNodeMemory(node, n)
            } else {
                model.recallGenerationMemory(n)
            }
        }
    }

    /// ⌘ followed while the pointer is over M (a modifier changes no
    /// hover): a local monitor of the modifier keys, gone as it leaves.
    private func watchCommand(_ on: Bool) {
        if on, flagsWatch == nil {
            flagsWatch = NSEvent.addLocalMonitorForEvents(
                matching: .flagsChanged
            ) { e in
                command = e.modifierFlags.contains(.command)
                return e
            }
        } else if !on, let w = flagsWatch {
            NSEvent.removeMonitor(w)
            flagsWatch = nil
            command = false
        }
    }

    /// A segment: M lit dark (the accent, near-black; near-white in the
    /// dark) while it waits; a number dim while its slot is empty.
    private func button(_ label: Text, width: CGFloat, lit: Bool,
                        filled: Bool,
                        action: @escaping () -> Void) -> some View {
        Button(action: action) {
            label
                .font(.system(size: 11, weight: .semibold).monospacedDigit())
                .foregroundStyle(lit ? AnyShapeStyle(Color(nsColor: .windowBackgroundColor))
                                 : filled ? AnyShapeStyle(.primary)
                                          : AnyShapeStyle(.tertiary))
                .frame(width: width, height: 18)
                .background {
                    if lit {
                        Capsule().fill(Color.accentColor)
                            .padding(1)
                    }
                }
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }
}


private extension View {
    @ViewBuilder
    func tourTarget(_ id: String, if on: Bool) -> some View {
        if on { tourTarget(id) } else { self }
    }
}
