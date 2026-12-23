// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.
//
// Pippin — offline cycling and walking navigation on Kiawah Island, the
// third shell over the Peregrine core. Plan: port/pippin-plan.md.

import SwiftUI

@main
struct PippinApp: App {
    @ObservedObject private var packs = PackSwitch.shared

    init() {
        #if DEBUG
        MetricsArchive.shared.start()
        #endif
    }

    /// Which measurement screen to show, or nil for the map. Each is a
    /// screen rather than a log line so the answer can be photographed, and
    /// each is behind a launch argument rather than a button so the shipping
    /// app keeps the one screen the UI design describes.
    ///
    ///   -PPPixelProbe YES     PixelBuffer to CGImage, the alpha question
    ///   -PPViewportProbe YES  gestures to PPViewport, the drift question
    ///
    /// DEBUG only: a shipping build cannot reach these, so it does not carry
    /// them. Under this guard the Release app is `MapScreen` alone.
    #if DEBUG
    private var probe: String? {
        if UserDefaults.standard.bool(forKey: "PPPixelProbe") { return "pixel" }
        if UserDefaults.standard.bool(forKey: "PPViewportProbe") { return "viewport" }
        return nil
    }
    #endif

    #if targetEnvironment(macCatalyst)
    /// The Open Pack panel, shown from the File menu.
    @State private var packImporterShown = false
    #endif

    var body: some Scene {
        WindowGroup {
            #if DEBUG
            switch probe {
            case "pixel": PixelProbeScreen()
            case "viewport": ViewportProbeScreen()
            default: mainScreen
            }
            #else
            mainScreen
            #endif
        }
        // A chart download that finished or failed while the app was suspended.
        .backgroundTask(.urlSession(ChartDownloader.sessionIdentifier)) {
            await ChartDownloader.shared.handleBackgroundEvents()
        }
        #if targetEnvironment(macCatalyst)
        .defaultSize(width: 1280, height: 860)
        .commands { PackCommands(importerShown: $packImporterShown) }
        #endif
    }

    /// The map, rebuilt on a pack switch; on the Mac, inside the window with
    /// the pack sidebar.
    @ViewBuilder private var mainScreen: some View {
        #if targetEnvironment(macCatalyst)
        MacWindow(importerShown: $packImporterShown)
        #else
        MapScreen().id(packs.generation)
        #endif
    }
}
