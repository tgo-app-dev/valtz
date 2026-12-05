import SwiftUI

/// Settings › Experimental: what is still being built, switched on here to
/// try it -- off until it is. PROCEDURAL (DESIGN §4t): the prompt's
/// Procedural tab, programs written and drawn; the LoRA TRAINER (DESIGN
/// §8c). The Agent (DESIGN §9b) was here until 2026-12-02: always there
/// now, its settings on Agentic Helper (AgentSettingsSection).
struct ExperimentalView: View {
    @Bindable var model: AppModel

    var body: some View {
        Form {
            Section { SettingsHeader(page: .experimental) }
            Section {
                Toggle(isOn: Binding(
                    get: { model.proceduralEnabled },
                    set: { model.setProceduralEnabled($0) })) {
                    Label {
                        Text("Procedural")
                    } icon: {
                        Image(systemName: Modality.procedural.symbol)
                    }
                }
                .settingsMark(String(localized: "Procedural"))
            } footer: {
                Text("The Procedural tab over the prompt (⌘4): say what to draw, and a model writes a program — JavaScript with a canvas, SVG, WebGL, three.js or Babylon.js — that Valtz draws as a picture or a clip, then looks at and puts right. Programs run in a sandboxed page with no network and no files; each drawing lands in Assets beside its program. It thinks where the Agent does: the Agentic Helper, or the cloud.")
                    .foregroundStyle(.secondary)
            }
            Section {
                Toggle(isOn: Binding(
                    get: { model.trainerEnabled },
                    set: { model.setTrainerEnabled($0) })) {
                    Label {
                        Text("LoRA Trainer")
                    } icon: {
                        Image(systemName: AppScreen.trainer.symbol)
                    }
                }
                .settingsMark(String(localized: "LoRA Trainer"))
            } footer: {
                Text("A LoRA Trainer in the navigation bar, above the Log: drop pictures, clips or folders of them, set a trigger word, and train a LoRA on this Mac for MiniMax H3 (FL2VA or Ref2VA: clips with their sound, or pictures), MiniMax-H3-Image or Qwen-Image 2.1. Its checkpoints and previews are kept in the models folder; a stopped training resumes where it stopped. Switched off, the trainer goes; a training at work goes on.")
                    .foregroundStyle(.secondary)
            }
        }
        .formStyle(.grouped)
    }
}
