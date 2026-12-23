// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

import AppKit
import CxxStdlib
import PeregrineCore

/// The application: one map window and the menu bar DeskKit's model generates.
///
/// Command line: `--catalog <path>` opens a catalog at launch (otherwise the
/// last one opened is reopened at the last view); `--center lat,lon[,scale]`
/// moves the camera there; `--open <file>` (repeatable) opens an overlay
/// file; `--run <command-id>` (repeatable) executes a command after those;
/// `--shot <png>` writes the window once the first frame is drawn, then quits.
@main @MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    private var main: MapWindowController!
    /// .pgpkg files opened before the window existed.
    private var pendingPackages: [String] = []
    /// Files handed to the app before its window existed, opened once it does.
    private var pendingFiles: [String] = []

    static func main() {
        let app = NSApplication.shared
        let delegate = AppDelegate()
        app.delegate = delegate
        app.setActivationPolicy(.regular)
        app.run()
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        main = MapWindowController()
        NSApp.mainMenu = MainMenu.make(host: main.host, target: main)
        main.onMenusChanged = { [weak self] in
            guard let self else { return }
            NSApp.mainMenu = MainMenu.make(host: self.main.host, target: self.main)
        }
        main.window?.center()
        main.showWindow(nil)
        NSApp.activate()

        let args = Arguments(CommandLine.arguments)
        let opened: Bool
        if let path = args.catalog {
            opened = FileManager.default.fileExists(atPath: path)
                && main.openCatalog(URL(fileURLWithPath: path))
        } else {
            opened = main.openStartupCatalog()
        }
        var groupsRun = false
        if opened {
            groupsRun = true
            // A map group is chosen before the camera, so `--center`'s scale settles
            // on that group's ladder rather than the one open at launch.
            for id in args.run where id.hasPrefix("map.group.") { run(id) }
            if let c = args.center {
                main.goTo(lat: c.lat, lon: c.lon, scale: c.scale)
            } else if args.catalog != nil, args.catalog == String(main.host.LastCatalog()) {
                main.restoreView()
            }
        }
        for path in pendingPackages { DispatchQueue.main.async { [main] in main!.installPackage(path: path) } }
        pendingPackages = []
        for path in pendingFiles { _ = open(file: path, in: main) }
        pendingFiles = []
        for path in args.open {
            if isPack(path) {
                _ = open(file: path, in: main)
                continue
            }
            let error = String(main.host.OpenOverlayFile(std.string(path)))
            if !error.isEmpty { FileHandle.standardError.write(Data("--open \(path): \(error)\n".utf8)) }
        }
        // After --open, so a command can act on the overlay just opened.
        for id in args.run where !(groupsRun && id.hasPrefix("map.group.")) { run(id) }
        if let shot = args.shot {
            DispatchQueue.main.async { [main] in
                do {
                    try main!.writeSnapshot(to: URL(fileURLWithPath: shot))
                } catch {
                    FileHandle.standardError.write(Data("--shot: \(error)\n".utf8))
                }
                NSApp.terminate(nil)
            }
        }
    }

    /// Executes a `--run` command, reporting a failure on stderr.
    private func run(_ id: String) {
        let error = String(main.host.Execute(std.string(id)))
        if !error.isEmpty { FileHandle.standardError.write(Data("--run \(id): \(error)\n".utf8)) }
    }

    func applicationWillTerminate(_ notification: Notification) {
        if Arguments(CommandLine.arguments).shot == nil { main?.saveView() }
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    /// Quitting from anywhere (the Dock, logout) runs DeskKit's quit, which
    /// asks about each unsaved overlay; a cancel keeps the app running.
    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard let main, Arguments(CommandLine.arguments).shot == nil else { return .terminateNow }
        if !main.host.QuitRequested() { _ = main.host.Execute(std.string("app.quit")) }
        return main.host.QuitRequested() ? .terminateNow : .terminateCancel
    }

    func application(_ sender: NSApplication, openFile filename: String) -> Bool {
        if filename.lowercased().hasSuffix(".pgpkg") {
            // A launch by double-click delivers the file before the window exists.
            guard let main else {
                pendingPackages.append(filename)
                return true
            }
            DispatchQueue.main.async { main.installPackage(path: filename) }
            return true
        }
        guard let main else {
            pendingFiles.append(filename)
            return true
        }
        return open(file: filename, in: main)
    }

    /// True for a Pippin pack: a .pippinpack, a pack.json or a folder holding one.
    private func isPack(_ path: String) -> Bool {
        let url = URL(fileURLWithPath: path)
        return url.pathExtension.lowercased() == "pippinpack" || url.lastPathComponent == "pack.json"
            || FileManager.default.fileExists(atPath: url.appendingPathComponent("pack.json").path)
    }

    /// Opens `filename` as a pack session when it is a Pippin pack (a
    /// .pippinpack, a pack.json or a folder holding one), as an overlay when a
    /// file type claims it, else as a catalog.
    private func open(file filename: String, in main: MapWindowController) -> Bool {
        if isPack(filename) {
            main.openPack(filename)
            return main.host.PackSessionName().size() > 0
        }
        if main.host.OpensAsOverlay(std.string(filename)) {
            return String(main.host.OpenOverlayFile(std.string(filename))).isEmpty
        }
        return main.openCatalog(URL(fileURLWithPath: filename))
    }
}

/// The launch options this app reads; anything else is ignored.
struct Arguments {
    var catalog: String?
    var shot: String?
    var center: (lat: Double, lon: Double, scale: Double?)?
    var run: [String] = []
    var open: [String] = []

    init(_ argv: [String]) {
        var it = argv.dropFirst().makeIterator()
        while let a = it.next() {
            switch a {
            case "--catalog": catalog = it.next()
            case "--shot": shot = it.next()
            case "--run": if let id = it.next() { run.append(id) }
            case "--open": if let path = it.next() { open.append(path) }
            case "--center":
                let v = (it.next() ?? "").split(separator: ",").compactMap { Double($0) }
                if v.count >= 2 { center = (v[0], v[1], v.count > 2 ? v[2] : nil) }
            default: break
            }
        }
    }
}
