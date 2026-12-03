import SwiftUI

/// Canvas Size: a width and a height, and the ANCHOR -- which of nine
/// points of the picture stays where it is while the canvas changes
/// around it. Own Size and ×2 apply at once: its own frame again, or
/// twice the canvas as it is, about the anchor chosen.
struct CanvasSizePopover: View {
    let size: (width: Int, height: Int)
    let own: (width: Int, height: Int)
    /// A timeline's frame rate, set from its pop-up as chosen (what it
    /// holds keeps its place in time); nil for a still.
    var rate: FrameRate? = nil
    var setRate: (([Int64]) -> Void)? = nil
    let apply: (Int, Int, Double, Double) -> Void
    let reset: () -> Void
    @State private var width = ""
    @State private var height = ""
    @State private var anchor = (x: 1, y: 1)  // 0, 1, 2 across and down
    @State private var fps: [Int64] = [24, 1]

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text("Canvas Size").font(.headline)
            Grid(alignment: .leadingFirstTextBaseline, horizontalSpacing: 8,
                 verticalSpacing: 8) {
                GridRow {
                    Text("Width").gridColumnAlignment(.trailing)
                    dimension($width)
                }
                GridRow {
                    Text("Height")
                    dimension($height)
                }
                GridRow(alignment: .top) {
                    Text("Anchor")
                    anchorGrid
                }
                if rate != nil, let setRate {
                    GridRow {
                        Text("Frame rate")
                        Picker("Frame rate", selection: Binding(
                            get: { fps },
                            set: { fps = $0; setRate($0) })) {
                            ForEach(OutputFields.rates, id: \.label) { r in
                                Text(verbatim: r.label + " fps").tag(r.fps)
                            }
                            if !OutputFields.rates.contains(where: {
                                $0.fps == fps }) {
                                Text(verbatim: OutputFields.rateLabel(fps)
                                     + " fps").tag(fps)
                            }
                        }
                        .labelsHidden()
                        .fixedSize()
                        .help("The timeline's frame rate: its layers and keys keep their place in time")
                    }
                }
            }
            HStack {
                Button("Own Size") { reset() }
                    .help("Back to its own frame: \(Self.pixels(own))")
                Button {
                    apply(size.width * 2, size.height * 2,
                          Double(anchor.x) / 2, Double(anchor.y) / 2)
                } label: {
                    Text(verbatim: "×2")
                }
                .help("Twice the canvas: \(Self.pixels((size.width * 2, size.height * 2))), about the anchor")
                .accessibilityLabel(Text("Twice the Size"))
                .disabled(size.width <= 0 || size.height <= 0)
                Spacer()
                Button("Apply") {
                    guard let w = Int(width), let h = Int(height),
                          w > 0, h > 0 else { return }
                    apply(w, h, Double(anchor.x) / 2, Double(anchor.y) / 2)
                }
                .keyboardShortcut(.defaultAction)
                .disabled(Int(width) == nil || Int(height) == nil)
            }
        }
        .padding(16)
        .frame(width: 260)
        .onAppear {
            width = "\(size.width)"
            height = "\(size.height)"
            if let rate { fps = [Int64(rate.num), Int64(rate.den)] }
        }
    }

    /// "2048 × 1536": pixels as text, never grouped ("2,048").
    private static func pixels(_ s: (Int, Int)) -> String {
        "\(s.0) × \(s.1)"
    }

    private func dimension(_ text: Binding<String>) -> some View {
        HStack(spacing: 4) {
            TextField("", text: text)
                .textFieldStyle(.roundedBorder)
                .frame(width: 70)
                .monospacedDigit()
            Text("px").foregroundStyle(.secondary)
        }
    }

    /// Nine points of the picture: the chosen one filled, arrows from it
    /// to the ones around, which way the canvas grows.
    private var anchorGrid: some View {
        Grid(horizontalSpacing: 3, verticalSpacing: 3) {
            ForEach(0..<3, id: \.self) { y in
                GridRow {
                    ForEach(0..<3, id: \.self) { x in
                        Button {
                            anchor = (x, y)
                        } label: {
                            anchorCell(x, y)
                                .frame(width: 22, height: 22)
                                .background(RoundedRectangle(cornerRadius: 4)
                                    .fill(Color.primary.opacity(0.06)))
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .help(Self.name(x, y))
                        .accessibilityLabel(Text(Self.name(x, y)))
                        .accessibilityAddTraits(anchor == (x, y)
                                                ? .isSelected : [])
                    }
                }
            }
        }
    }

    @ViewBuilder
    private func anchorCell(_ x: Int, _ y: Int) -> some View {
        let dx = x - anchor.x, dy = y - anchor.y
        if dx == 0 && dy == 0 {
            Image(systemName: "circle.fill").font(.system(size: 9))
        } else if abs(dx) <= 1 && abs(dy) <= 1 {
            Image(systemName: Self.arrow(dx, dy))
                .font(.system(size: 9, weight: .semibold))
                .foregroundStyle(.secondary)
        }
    }

    private static func arrow(_ dx: Int, _ dy: Int) -> String {
        switch (dx, dy) {
        case (-1, -1): "arrow.up.left"
        case (0, -1): "arrow.up"
        case (1, -1): "arrow.up.right"
        case (-1, 0): "arrow.left"
        case (1, 0): "arrow.right"
        case (-1, 1): "arrow.down.left"
        case (0, 1): "arrow.down"
        default: "arrow.down.right"
        }
    }

    private static func name(_ x: Int, _ y: Int) -> String {
        switch (x, y) {
        case (0, 0): String(localized: "Top left")
        case (1, 0): String(localized: "Top")
        case (2, 0): String(localized: "Top right")
        case (0, 1): String(localized: "Left")
        case (1, 1): String(localized: "Centre")
        case (2, 1): String(localized: "Right")
        case (0, 2): String(localized: "Bottom left")
        case (1, 2): String(localized: "Bottom")
        default: String(localized: "Bottom right")
        }
    }
}
