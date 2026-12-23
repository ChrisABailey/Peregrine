// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// MacWindow.swift — the Mac Catalyst window: packs in a sidebar, the map in
// the detail pane, and the three ways a pack is opened on a Mac.

#if targetEnvironment(macCatalyst)
import SwiftUI
import UniformTypeIdentifiers

/// The Mac window. The sidebar lists the bundled and installed packs and
/// switches through the map screen, with the open data's layer switches
/// below when it has layers; File ▸ Open Pack…, a drop on the window
/// and a double click in Finder (`onOpenURL` in the map screen) all install
/// through `PackInstaller`.
struct MacWindow: View {
    /// Shows the Open Pack panel; set by the File menu command.
    @Binding var importerShown: Bool

    @ObservedObject private var packs = PackSwitch.shared
    @ObservedObject private var installer = PackInstaller.shared
    @ObservedObject private var layers = MapLayerState.shared

    var body: some View {
        NavigationSplitView {
            MapPacksList(switchBlockedReason: nil,
                         onSwitch: { PackSwitch.shared.requested = $0 },
                         reportsOutcome: false,
                         footer: "Open a .pippinpack with File ▸ Open Pack… or drop one on the window. "
                             + "Each pack keeps its own route and points.",
                         trailing: layers.layers.isEmpty ? nil : AnyView(
                             Section("Layers") { MapLayerToggles() }))
                .navigationTitle("Map Packs")
                .navigationSplitViewColumnWidth(min: 200, ideal: 240, max: 360)
                .toolbar {
                    ToolbarItem(placement: .primaryAction) {
                        Button("Open Pack…", systemImage: "plus") { importerShown = true }
                            .disabled(installer.progress != nil)
                    }
                }
        } detail: {
            SafeAreaBoundary(content: MapScreen().id(packs.generation))
                .ignoresSafeArea(edges: .vertical)
        }
        .frame(minWidth: 820, minHeight: 560)
        .fileImporter(isPresented: $importerShown,
                      allowedContentTypes: [PackInstaller.contentType, .zip]) { result in
            if case .success(let url) = result { installer.install(url) }
        }
        .onDrop(of: [.fileURL], isTargeted: nil, perform: install(dropped:))
    }

    /// Installs the first dropped file. Anything that is not a valid pack is
    /// refused by the import with its reason.
    private func install(dropped providers: [NSItemProvider]) -> Bool {
        guard let provider = providers.first(where: {
            $0.hasItemConformingToTypeIdentifier(UTType.fileURL.identifier)
        }) else { return false }
        _ = provider.loadObject(ofClass: URL.self) { url, _ in
            guard let url else { return }
            Task { @MainActor in PackInstaller.shared.install(url) }
        }
        return true
    }
}

/// Hosts `content` with no safe-area insets of its own. The map screen
/// ignores the safe area to fill an iPhone; here that would put the map and
/// its controls under the sidebar, so the map gets the detail pane's frame.
private struct SafeAreaBoundary<Content: View>: UIViewControllerRepresentable {
    let content: Content

    func makeUIViewController(context: Context) -> UIHostingController<Content> {
        let host = UIHostingController(rootView: content)
        host.safeAreaRegions = []
        return host
    }

    func updateUIViewController(_ host: UIHostingController<Content>, context: Context) {
        host.rootView = content
    }
}

/// File ▸ Open Pack… (⌘O).
struct PackCommands: Commands {
    @Binding var importerShown: Bool

    var body: some Commands {
        CommandGroup(after: .newItem) {
            Button("Open Pack…") { importerShown = true }
                .keyboardShortcut("o", modifiers: .command)
        }
    }
}
#endif
