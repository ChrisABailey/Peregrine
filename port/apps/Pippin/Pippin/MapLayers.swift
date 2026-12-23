// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// MapLayers.swift — the data's read-only feature layers: their switches,
// remembered per pack, the Layers sheet, and the sheet a tapped feature opens.

import PippinKit
import SwiftUI

/// One layer's switch.
struct MapLayerSwitch: Identifiable, Equatable {
    /// The pack-relative file from `layers.files`; the stored key.
    let file: String
    let name: String
    var visible: Bool
    var id: String { file }
}

/// The open map's layers and the user's switches for them.
///
/// Shared so the Mac sidebar and the map screen's sheet show the same
/// switches. The map model attaches when it opens a pack and receives every
/// change; the choices are stored per pack (`ActivePack.key`) as the files
/// turned off and the files turned on, so `layers.hidden` still decides a
/// layer the user never touched.
@MainActor
final class MapLayerState: ObservableObject {
    static let shared = MapLayerState()

    /// The layers in file (draw) order; empty when the data has none.
    @Published private(set) var layers: [MapLayerSwitch] = []
    private var apply: ((String, Bool) -> Void)?

    private static var offKey: String { ActivePack.key("PPLayersOff") }
    private static var onKey: String { ActivePack.key("PPLayersOn") }

    /// The active pack's stored choices: files turned off, files turned on.
    static func storedChoices() -> (off: [String], on: [String]) {
        let defaults = UserDefaults.standard
        return (defaults.stringArray(forKey: offKey) ?? [],
                defaults.stringArray(forKey: onKey) ?? [])
    }

    /// Shows a newly opened map's layers; `apply` carries each switch to it.
    func attach(_ layers: [MapLayerSwitch], apply: @escaping (String, Bool) -> Void) {
        self.layers = layers
        self.apply = apply
    }

    /// Turns the layer from `file` on or off, remembers it for this pack and
    /// passes it to the map.
    func set(_ file: String, visible: Bool) {
        guard let index = layers.firstIndex(where: { $0.file == file }),
              layers[index].visible != visible else { return }
        layers[index].visible = visible
        var (off, on) = Self.storedChoices()
        off.removeAll { $0 == file }
        on.removeAll { $0 == file }
        if visible { on.append(file) } else { off.append(file) }
        UserDefaults.standard.set(off, forKey: Self.offKey)
        UserDefaults.standard.set(on, forKey: Self.onKey)
        apply?(file, visible)
    }

    /// A binding for one layer's toggle.
    func binding(for layer: MapLayerSwitch) -> Binding<Bool> {
        Binding(get: { [weak self] in
                    self?.layers.first { $0.file == layer.file }?.visible ?? false
                },
                set: { [weak self] in self?.set(layer.file, visible: $0) })
    }
}

/// The switches, one per layer in file order. The sheet's form and the Mac
/// sidebar's section both use it.
struct MapLayerToggles: View {
    @ObservedObject private var state = MapLayerState.shared

    var body: some View {
        ForEach(state.layers) { layer in
            Toggle(layer.name, isOn: state.binding(for: layer))
        }
    }
}

/// Menu ▸ Layers.
struct MapLayersSheet: View {
    let onClose: () -> Void

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    MapLayerToggles()
                } footer: {
                    Text("Layers that are off are not drawn or searched. "
                         + "Each pack remembers its own.")
                }
            }
            .navigationTitle("Layers")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button("Done", action: onClose)
                }
            }
        }
    }
}

/// What a tap on a layer feature shows: its title, its layer and its
/// non-empty fields. Read-only; a phone, email or web field opens through
/// the system as a pin's do.
struct LayerFeatureSheet: View {
    let feature: PPLayerFeature
    let onClose: () -> Void
    /// Plans a route from the phone to the feature; nil hides the button.
    var onDirections: (() -> Void)? = nil

    var body: some View {
        NavigationStack {
            Form {
                if let onDirections { DirectionsButton(action: onDirections) }

                Section {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(feature.title).font(.headline)
                        Text(feature.layerName)
                            .font(.caption)
                            .foregroundStyle(.secondary)
                    }
                    .padding(.vertical, 2)
                }

                if !feature.fieldNames.isEmpty {
                    Section {
                        ForEach(feature.fieldNames.indices, id: \.self) { i in
                            fieldRow(i)
                        }
                    }
                }

                Section {
                    Text(LocationText.describe(feature.coordinate))
                        .font(.caption)
                        .monospacedDigit()
                        .foregroundStyle(.secondary)
                }
            }
            .navigationTitle(feature.title)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("Done", action: onClose)
                }
            }
        }
    }

    @ViewBuilder
    private func fieldRow(_ i: Int) -> some View {
        let name = feature.fieldNames[i]
        let value = feature.fieldValues[i]
        if let url = URL(string: feature.fieldActionURLs[i]), url.scheme != nil {
            Link(destination: url) {
                LabeledContent(name, value: value)
            }
        } else {
            LabeledContent(name, value: value)
        }
    }
}
