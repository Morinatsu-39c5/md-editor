// InsertTableView.swift — 插入表格: columns and body rows, remembered for next
// time (the Mac app's sheet, with its limits and defaults keys).
import SwiftUI

struct InsertTableView: View {
    let sync: SyncController
    @AppStorage("TableColumns") private var columns = 3
    @AppStorage("TableRows") private var rows = 2
    @Environment(\.dismiss) private var dismiss

    static let maxColumns = 30, maxRows = 200

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    field(L("列数"), $columns, max: Self.maxColumns)
                    field(L("行数"), $rows, max: Self.maxRows)
                } footer: {
                    Text(L("第一行为表头，不计入行数。"))
                }
            }
            .navigationTitle(L("插入表格"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(L("取消")) { dismiss() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button(L("插入")) {
                        columns = min(max(columns, 1), Self.maxColumns)
                        rows = min(max(rows, 1), Self.maxRows)
                        dismiss()
                        sync.insertTable(columns: columns, rows: rows)
                    }
                    .keyboardShortcut(.defaultAction)
                }
            }
        }
        .presentationDetents([.height(300)])
    }

    /// A number field with a stepper.
    private func field(_ label: String, _ value: Binding<Int>, max: Int) -> some View {
        Stepper(value: value, in: 1...max) {
            HStack {
                Text(label)
                Spacer()
                TextField(label, value: value, format: .number)
                    .keyboardType(.numberPad)
                    .multilineTextAlignment(.trailing)
                    .frame(width: 64)
            }
        }
    }
}
