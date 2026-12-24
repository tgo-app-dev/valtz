import SwiftUI

/// A movie of several AUDIO TRACKS being imported (a Matroska's languages,
/// a commentary): a floating card over the window asking which one to
/// keep -- the import a copy with that one alone (core import_files'
/// `audio_tracks`). Cancel: not imported.
struct AudioTrackChooser: View {
    @Bindable var model: AppModel
    let ask: AudioTrackAsk
    @State private var chosen = 0

    var body: some View {
        ZStack {
            Color.black.opacity(0.18)
                .ignoresSafeArea()
                .onTapGesture {}
            VStack(alignment: .leading, spacing: 12) {
                Text("Choose an Audio Track")
                    .font(.headline)
                Text("“\(ask.file.lastPathComponent)” has \(String(ask.tracks.count)) audio tracks. The one chosen is imported with its picture; the others are left out.")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                VStack(alignment: .leading, spacing: 4) {
                    ForEach(ask.tracks, id: \.index) { t in
                        row(t)
                    }
                }
                HStack {
                    Spacer()
                    Button("Cancel") { model.answerAudioTrack(nil) }
                        .keyboardShortcut(.cancelAction)
                        .buttonBorderShape(.capsule)
                    Button("Import") { model.answerAudioTrack(chosen) }
                        .keyboardShortcut(.defaultAction)
                        .buttonStyle(.glassProminent)
                        .buttonBorderShape(.capsule)
                }
            }
            .padding(20)
            .frame(width: 420)
            // Its words on the window's ground, the glass round them: read
            // over a picture or the mark as well.
            .background(Color(nsColor: .windowBackgroundColor)
                            .opacity(0.9),
                        in: RoundedRectangle(cornerRadius: 22,
                                             style: .continuous))
            .glassEffect(.regular, in: RoundedRectangle(cornerRadius: 22,
                                                        style: .continuous))
            .shadow(color: .black.opacity(0.25), radius: 30, y: 12)
        }
        .onAppear { chosen = ask.tracks.first?.index ?? 0 }
    }

    private func row(_ t: AudioTrackDTO) -> some View {
        Button {
            chosen = t.index
        } label: {
            HStack(spacing: 8) {
                Image(systemName: chosen == t.index
                      ? "largecircle.fill.circle" : "circle")
                    .foregroundStyle(chosen == t.index ? Color.accentColor
                                                       : .secondary)
                VStack(alignment: .leading, spacing: 1) {
                    Text(Self.name(t))
                    Text(verbatim: Self.detail(t))
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                Spacer()
            }
            .padding(.vertical, 5)
            .padding(.horizontal, 8)
            .contentShape(Rectangle())
            .background(chosen == t.index
                        ? Color.accentColor.opacity(0.12) : .clear,
                        in: RoundedRectangle(cornerRadius: 8))
        }
        .buttonStyle(.plain)
    }

    /// "Track 1 · English · Commentary": its number, language and name
    /// where the file says them.
    static func name(_ t: AudioTrackDTO) -> String {
        var parts = [String(localized: "Track \(String(t.index + 1))")]
        if !t.language.isEmpty {
            parts.append(Locale.current.localizedString(
                forIdentifier: t.language) ?? t.language)
        }
        if !t.title.isEmpty { parts.append(t.title) }
        return parts.joined(separator: " · ")
    }

    /// "AAC · stereo · 48 kHz · 1:32".
    static func detail(_ t: AudioTrackDTO) -> String {
        var parts: [String] = []
        if !t.codec.isEmpty { parts.append(t.codec) }
        switch t.channels {
        case 1: parts.append(String(localized: "mono"))
        case 2: parts.append(String(localized: "stereo"))
        case let n where n > 2:
            parts.append(String(localized: "\(String(n)) channels"))
        default: break
        }
        if t.rate > 0 {
            let k = t.rate / 1000
            parts.append(k == k.rounded() ? "\(Int(k)) kHz"
                         : String(format: "%.1f kHz", k))
        }
        if t.seconds > 0 {
            let s = Int(t.seconds.rounded())
            parts.append(String(format: "%d:%02d", s / 60, s % 60))
        }
        return parts.joined(separator: " · ")
    }
}
