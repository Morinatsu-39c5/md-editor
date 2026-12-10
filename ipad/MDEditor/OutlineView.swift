// OutlineView.swift — the sidebar outline: the document's headings, the current
// section highlighted as you scroll, tap to jump.
import SwiftUI

struct OutlineView: View {
    let sync: SyncController
    private static let selectionAnchor = UnitPoint(x: 0.5, y: 0.618)

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            Text(L("大纲"))
                .font(.footnote.weight(.semibold))
                .foregroundStyle(.secondary)
                .padding(.horizontal, 16)
                .padding(.vertical, 10)
            if sync.headings.isEmpty {
                Text(L("没有标题"))
                    .font(.subheadline)
                    .foregroundStyle(.tertiary)
                    .padding(.horizontal, 16)
                Spacer()
            } else {
                ScrollViewReader { proxy in
                    ScrollView {
                        LazyVStack(alignment: .leading, spacing: 2) {
                            ForEach(Array(sync.headings.enumerated()), id: \.offset) { i, h in
                                row(i, h)
                            }
                        }
                        .padding(.horizontal, 8)
                        .padding(.bottom, 12)
                    }
                    .onGeometryChange(for: CGFloat.self, of: { $0.size.height }) { height in
                        // Wait for the new sidebar to have a viewport before restoring its selection.
                        guard height > 0, sync.headings.indices.contains(sync.activeHeading) else { return }
                        withAnimation(nil) {
                            proxy.scrollTo(sync.activeHeading, anchor: Self.selectionAnchor)
                        }
                    }
                    .onChange(of: sync.activeHeading) { _, current in
                        guard sync.headings.indices.contains(current) else { return }
                        withAnimation(.easeOut(duration: 0.15)) {
                            proxy.scrollTo(current, anchor: Self.selectionAnchor)
                        }
                    }
                }
            }
        }
        .frame(maxHeight: .infinity, alignment: .top)
    }

    private func row(_ i: Int, _ h: Markdown.Heading) -> some View {
        let active = i == sync.activeHeading
        let accent = AppSettings.shared.tint ?? .accentColor
        return Button {
            sync.goTo(heading: i)
        } label: {
            Text(h.text.isEmpty ? " " : h.text)
                .font(h.level == 1 ? .subheadline.weight(.semibold) : .subheadline)
                .foregroundStyle(active ? accent : h.level <= 2 ? .primary : .secondary)
                .lineLimit(2)
                .frame(maxWidth: .infinity, alignment: .leading)
                .padding(.leading, CGFloat(h.level - 1) * 12 + 8)
                .padding(.trailing, 8)
                .padding(.vertical, 6)
                .background(active ? accent.opacity(0.12) : .clear,
                            in: RoundedRectangle(cornerRadius: 6))
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(active ? .isSelected : [])
        .id(i)
    }
}
