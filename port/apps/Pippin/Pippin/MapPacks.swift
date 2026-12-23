// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

import PippinKit
import SwiftUI
import UniformTypeIdentifiers

/// Installs `.pippinpack` files into the pack store, one at a time, and holds
/// the outcome until the screen that shows it has done so.
@MainActor
final class PackInstaller: ObservableObject {
    static let shared = PackInstaller()

    /// `org.peregrine.pippinpack`, declared in Info.plist.
    static let contentType = UTType(exportedAs: "org.peregrine.pippinpack", conformingTo: .zip)

    static func isPackFile(_ url: URL) -> Bool {
        url.isFileURL && url.pathExtension.lowercased() == "pippinpack"
    }

    /// The fraction unpacked while an install runs; nil otherwise.
    @Published private(set) var progress: Double?
    /// A pack that has just installed, for the offer to switch to it.
    @Published var installed: PPPackInfo?
    /// Why the last install was refused, fit to show the rider.
    @Published var failure: String?

    /// Installs the pack at `url`, read in place under its security scope.
    /// Ignored while another install runs.
    func install(_ url: URL) {
        guard progress == nil else { return }
        progress = 0
        failure = nil
        installed = nil
        let store = ActivePack.store
        Task.detached(priority: .userInitiated) {
            let scoped = url.startAccessingSecurityScopedResource()
            defer { if scoped { url.stopAccessingSecurityScopedResource() } }
            let result: Result<PPPackInfo, Error>
            do {
                let pack = try store.importPack(at: url) { fraction in
                    Task { @MainActor in PackInstaller.shared.report(fraction) }
                    return true
                }
                result = .success(pack)
            } catch {
                result = .failure(error)
            }
            // A copy the system placed in Documents/Inbox is not the rider's file.
            if let inbox = DocumentFolder.documents?.appendingPathComponent("Inbox"),
               url.standardizedFileURL.path.hasPrefix(inbox.standardizedFileURL.path) {
                try? FileManager.default.removeItem(at: url)
            }
            await MainActor.run { PackInstaller.shared.finish(result) }
        }
    }

    private func report(_ fraction: Double) {
        if progress != nil { progress = fraction }
    }

    private func finish(_ result: Result<PPPackInfo, Error>) {
        progress = nil
        switch result {
        case .success(let pack):
            PippinLog.packs.notice("packs: installed \(pack.identifier, privacy: .public)")
            // A new copy of the open pack replaced the files under the map.
            if pack.identifier == ActivePack.current.identifier {
                ActivePack.reopen()
            } else {
                installed = pack
            }
        case .failure(let error):
            PippinLog.packs.error("packs: refused: \(error.localizedDescription, privacy: .public)")
            failure = error.localizedDescription
        }
    }
}

/// Map Packs: the bundled pack and the installed ones, which is active,
/// switching, deleting an installed pack, and importing one from Files.
struct MapPacksSheet: View {
    /// Why switching is not allowed right now (a ride is recording); nil allows it.
    let switchBlockedReason: String?
    /// Makes a pack active. The map is rebuilt, closing this sheet.
    let onSwitch: (String) -> Void
    let onClose: () -> Void

    @ObservedObject private var installer = PackInstaller.shared
    @State private var importerShown = false

    var body: some View {
        NavigationStack {
            MapPacksList(switchBlockedReason: switchBlockedReason, onSwitch: onSwitch)
                .navigationTitle("Map Packs")
                .navigationBarTitleDisplayMode(.inline)
                .toolbar {
                    ToolbarItem(placement: .cancellationAction) {
                        Button("Done", action: onClose)
                    }
                    ToolbarItem(placement: .primaryAction) {
                        Button("Import…") { importerShown = true }
                            .disabled(installer.progress != nil)
                    }
                }
        }
        .fileImporter(isPresented: $importerShown,
                      allowedContentTypes: [PackInstaller.contentType, .zip]) { result in
            if case .success(let url) = result { installer.install(url) }
        }
    }
}

/// The packs with the active one checked: tap to switch, swipe to delete an
/// installed pack, and the progress of a running install. The body of the
/// Map Packs sheet and of the Mac window's sidebar.
struct MapPacksList: View {
    /// Why switching is not allowed right now (a ride is recording); nil allows it.
    let switchBlockedReason: String?
    let onSwitch: (String) -> Void
    /// Whether the list reports an install's outcome itself: it shows a
    /// refusal and takes a new pack off `PackInstaller` once listed. Off where
    /// the map screen beside the list shows the outcome and offers the switch.
    var reportsOutcome = true
    var footer = "Import a .pippinpack from Files, AirDrop or the share sheet. "
        + "Each pack keeps its own route and points."
    /// Sections listed below the packs (the Mac sidebar's layer switches).
    var trailing: AnyView? = nil

    @ObservedObject private var installer = PackInstaller.shared
    @ObservedObject private var packSwitch = PackSwitch.shared
    @State private var packs: [PPPackInfo] = []
    @State private var pendingDelete: PPPackInfo?
    @State private var deleteFailure: String?

    var body: some View {
        List {
            Section {
                ForEach(packs, id: \.identifier) { pack in
                    row(pack)
                        .deleteDisabled(pack.isBundled)
                }
                .onDelete { offsets in
                    pendingDelete = offsets.first.map { packs[$0] }
                }
            } footer: {
                Text(switchBlockedReason ?? footer)
            }
            if let progress = installer.progress {
                Section {
                    ProgressView("Installing…", value: progress)
                }
            }
            if reportsOutcome, let failure = installer.failure {
                Section("Could not install the pack") {
                    Text(failure).foregroundStyle(.red)
                }
            }
            if let trailing { trailing }
        }
        .onAppear(perform: reload)
        .onChange(of: installer.installed) { _, pack in
            guard pack != nil else { return }
            // Listed here; the offer to switch is the map screen's.
            if reportsOutcome { installer.installed = nil }
            reload()
        }
        // The active pack changed, or the map reopened over a new copy.
        .onChange(of: packSwitch.generation) { _, _ in reload() }
        .confirmationDialog("Delete \(pendingDelete.map(Self.displayName) ?? "")?",
                            isPresented: Binding(get: { pendingDelete != nil },
                                                 set: { if !$0 { pendingDelete = nil } }),
                            titleVisibility: .visible,
                            presenting: pendingDelete) { pack in
            Button("Delete Pack", role: .destructive) { delete(pack) }
        } message: { _ in
            Text("Its route and points stay on the phone and come back if the pack is imported again.")
        }
        .alert("Could not delete the pack",
               isPresented: Binding(get: { deleteFailure != nil },
                                    set: { if !$0 { deleteFailure = nil } })) {
            Button("OK", role: .cancel) {}
        } message: {
            Text(deleteFailure ?? "")
        }
    }

    private func row(_ pack: PPPackInfo) -> some View {
        let active = pack.identifier == ActivePack.current.identifier
        return Button {
            guard !active, switchBlockedReason == nil else { return }
            onSwitch(pack.identifier)
        } label: {
            HStack {
                VStack(alignment: .leading) {
                    Text(Self.displayName(pack)).foregroundStyle(.primary)
                    if pack.isBundled {
                        Text("Built in").font(.caption).foregroundStyle(.secondary)
                    }
                }
                Spacer()
                if active {
                    Image(systemName: "checkmark").foregroundStyle(.tint)
                }
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(active ? .isSelected : [])
        #if targetEnvironment(macCatalyst)
        // A swipe is awkward with a mouse, so the Mac also deletes from a right click.
        .contextMenu {
            if !pack.isBundled {
                Button("Delete Pack…", role: .destructive) { pendingDelete = pack }
            }
        }
        #endif
    }

    /// The pack's name; a bundled pack staged without a manifest is called
    /// by the app's name.
    static func displayName(_ pack: PPPackInfo) -> String {
        pack.isBundled && pack.identifier == "bundled" ? AppName.display : pack.name
    }

    private func reload() {
        let store = ActivePack.store
        packs = [store.bundledPack] + store.installedPacks
    }

    private func delete(_ pack: PPPackInfo) {
        pendingDelete = nil
        do {
            try ActivePack.store.removePack(identifier: pack.identifier)
        } catch {
            deleteFailure = error.localizedDescription
        }
        reload()
        // Deleting the active pack falls back to the bundled one.
        ActivePack.refresh()
    }
}
