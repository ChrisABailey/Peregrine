// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

import Foundation
import PippinKit

/// The data pack the map opens, and where its user data lives.
///
/// The pack chosen in the store (`Packs/` in the app's Application Support), else
/// the bundle's `Data/`. Read at launch and changed by `activate(_:)`, which
/// makes the app build a new map over the new pack.
/// The bundled pack's routes and points stay at the top of `Documents/`;
/// an installed pack's go under `Documents/Packs/<id>/`. Recorded rides
/// are the rider's, not the pack's, and stay in one folder.
enum ActivePack {
    /// The installed packs and the active choice.
    static let store: PPPackStore = {
        let support = DocumentFolder.support ?? FileManager.default.temporaryDirectory
        let root = support.appendingPathComponent("Packs", isDirectory: true)
        try? FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        let bundled = Bundle.main.url(forResource: "Data", withExtension: nil)
        let store = PPPackStore(directoryURL: root, bundledURL: bundled)
        #if DEBUG
        // `-PPPack <id>` makes an installed pack active before the map opens;
        // `-PPPack bundled` returns to the app's own.
        if let id = UserDefaults.standard.string(forKey: "PPPack") {
            do { try store.setActivePack(identifier: id) } catch {
                print("PPPack \(id): \(error.localizedDescription)")
            }
        }
        #endif
        return store
    }()

    /// The pack the map is open on. Written on the main thread only.
    static private(set) var current: PPPackInfo = store.activePack

    /// Makes the pack with `identifier` active and has the app rebuild the
    /// map over it. Throws, leaving the map as it is, when no installed pack
    /// has that id.
    @MainActor
    static func activate(_ identifier: String) throws {
        try store.setActivePack(identifier: identifier)
        current = store.activePack
        PackSwitch.shared.generation += 1
    }

    /// Rebuilds the map over the active pack, for when its files were replaced.
    @MainActor
    static func reopen() {
        current = store.activePack
        PackSwitch.shared.generation += 1
    }

    /// Re-reads the active pack after a removal; rebuilds the map if it changed.
    @MainActor
    static func refresh() {
        let active = store.activePack
        guard active.identifier != current.identifier else { return }
        current = active
        PackSwitch.shared.generation += 1
    }

    /// The pack's directory; nil when the bundled pack is missing.
    static var url: URL? { current.url }

    /// Where the pack's route and points documents live, created if absent.
    /// Nil only if Foundation cannot name `Documents/`.
    static var documents: URL? {
        guard let root = DocumentFolder.documents else { return nil }
        let dir = PPPackStore.dataDirectory(for: current, documents: root)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }

    /// A `UserDefaults` key for a setting that belongs to the pack: `base`
    /// for the bundled pack, so earlier values still apply, else `base.<id>`.
    static func key(_ base: String) -> String {
        current.isBundled ? base : base + "." + current.identifier
    }
}

/// Counts pack changes. `PippinApp` keys the map screen on it, so a change
/// tears down the map model and opens a new one over the new pack.
@MainActor
final class PackSwitch: ObservableObject {
    static let shared = PackSwitch()
    @Published fileprivate(set) var generation = 0
    /// A pack id chosen outside the map screen (the Mac sidebar). The map
    /// screen takes it and switches through its own path, which refuses
    /// while a ride is recording.
    @Published var requested: String?
}
