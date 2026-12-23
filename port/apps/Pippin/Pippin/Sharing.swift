// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// Sharing.swift — everything that leaves the app: the share sheet wrapper,
// the library of recorded rides, a single point on its way out, and the
// problem-report library.
//
// A ride is a file that already exists and is shared by URL; a point is a
// document row that has to be written to a temporary file first. Both go out
// as GPX, which a watch, a bike computer, Strava, Garmin Connect, Gaia and
// Organic Maps all read. A shared point also carries an Apple Maps link, so a
// recipient with no mapping app still gets somewhere to tap.

import PippinKit
import SwiftUI
import UIKit

// MARK: - Share sheet

/// `UIActivityViewController`, wrapped. Not `ShareLink`, which shares one
/// item: a shared point is deliberately two, a `.gpx` and a link.
struct ShareSheet: UIViewControllerRepresentable {
    let items: [Any]
    /// The mail subject line, where the target has one.
    var subject: String = ""

    func makeUIViewController(context: Context) -> UIActivityViewController {
        // The subject travels via `UIActivityItemSource`, not
        // `setValue(_:forKey: "subject")`: that is KVC against a property
        // `UIActivityViewController` does not publish, and would raise
        // `NSUnknownKeyException` on any release that stops tolerating it.
        let wrapped = subject.isEmpty
            ? items
            : items.map { TitledItem(item: $0, subject: subject) as Any }
        return UIActivityViewController(activityItems: wrapped,
                                        applicationActivities: nil)
    }

    func updateUIViewController(_ controller: UIActivityViewController,
                                context: Context) {}
}

/// One shared item carrying a subject line.
private final class TitledItem: NSObject, UIActivityItemSource {
    private let item: Any
    private let subject: String

    init(item: Any, subject: String) {
        self.item = item
        self.subject = subject
    }

    /// Returns the real item, not an empty stand-in: the sheet types the
    /// share off the placeholder, so the wrong type here would offer the
    /// wrong targets.
    func activityViewControllerPlaceholderItem(_ controller: UIActivityViewController) -> Any {
        item
    }

    func activityViewController(_ controller: UIActivityViewController,
                                itemForActivityType type: UIActivity.ActivityType?) -> Any? {
        item
    }

    func activityViewController(_ controller: UIActivityViewController,
                                subjectForActivityType type: UIActivity.ActivityType?) -> String {
        subject
    }
}

/// A `.sheet(item:)` payload. A fresh id per presentation, so sharing the
/// same ride twice presents twice.
struct SharePayload: Identifiable {
    let id = UUID()
    let items: [Any]
    let subject: String
}

// MARK: - Recorded rides

/// One recorded ride on disk.
struct RecordedRide: Identifiable, Hashable {
    let url: URL
    /// The file's creation date, which is when the rider pressed record.
    /// Reading it costs a stat rather than parsing every file's stamps.
    let recordedAt: Date
    let byteCount: Int

    var id: URL { url }

    /// An energy log, not a track. Listed beside the rides so it can be
    /// shared and deleted the same way.
    var isEnergyLog: Bool { url.pathExtension.lowercased() == "csv" }

    var title: String {
        let date = RideLibrary.titleFormatter.string(from: recordedAt)
        if isEnergyLog { return "Energy log, " + date }
        return RecordingMarker.isInterrupted(url.lastPathComponent)
            ? date + " (interrupted)" : date
    }

    var subtitle: String {
        ByteCountFormatter.string(fromByteCount: Int64(byteCount),
                                  countStyle: .file)
    }
}

/// `Documents/trips/` and its contents. `Documents/` rather than `Caches/`
/// because it belongs to the user, survives an update, and is visible over
/// the USB cable.
enum RideLibrary {
    static let directoryName = "trips"

    /// The list row's title. The file name uses the same date so a rider sees
    /// one string in both places.
    static let titleFormatter: DateFormatter = {
        let formatter = DateFormatter()
        formatter.dateStyle = .medium
        formatter.timeStyle = .short
        return formatter
    }()

    /// The rides directory, created if absent.
    static func directory() -> URL? { DocumentFolder.directory(named: directoryName) }

    /// Where the ride starting now should be written. `ride-2026-08-21-1430.gpx`.
    static func newRideURL(at date: Date = Date()) -> URL? {
        guard let directory = directory() else { return nil }
        return DocumentFolder.uniqueURL(
            in: directory,
            stem: AppFlavor.current.trackNoun + "-" + DocumentFolder.fileNameFormatter.string(from: date),
            ext: "gpx")
    }

    /// Every recorded ride and energy log, newest first.
    static func rides() -> [RecordedRide] {
        let keys: [URLResourceKey] = [.creationDateKey, .fileSizeKey]
        return (DocumentFolder.entries(in: directory(), ext: "gpx", keys: keys)
                + DocumentFolder.entries(in: directory(), ext: "csv", keys: keys))
            .map { url, values in
                RecordedRide(url: url,
                             recordedAt: values?.creationDate ?? .distantPast,
                             byteCount: values?.fileSize ?? 0)
            }
            .sorted { $0.recordedAt > $1.recordedAt }
    }

    static func delete(_ ride: RecordedRide) {
        try? FileManager.default.removeItem(at: ride.url)
    }

    // MARK: Interrupted rides

    private static var markerURL: URL? {
        DocumentFolder.documents?.appendingPathComponent(RecordingMarker.fileName)
    }

    /// Records that `url` is being written, so a launch after a kill can find it.
    static func markRecording(_ url: URL, startedAt: Date) {
        guard let markerURL,
              let data = RecordingMarker.encode(
                InflightRecording(fileName: url.lastPathComponent, startedAt: startedAt))
        else { return }
        try? data.write(to: markerURL, options: .atomic)
    }

    /// Removes the marker: the ride ended, or never started.
    static func clearRecordingMarker() {
        guard let markerURL else { return }
        try? FileManager.default.removeItem(at: markerURL)
    }

    /// Applies the launch decision for a marker left by a killed recording.
    /// Returns the kept ride's start time, or nil when there was nothing to
    /// keep. The marker is removed either way. Call before recording can start.
    static func recoverInterruptedRide() -> Date? {
        guard let markerURL, let directory = directory() else { return nil }
        let marker = try? Data(contentsOf: markerURL)
        let decision = RecordingMarker.recovery(marker: marker) { name in
            FileManager.default.fileExists(
                atPath: directory.appendingPathComponent(name).path)
        }
        switch decision {
        case .none:
            return nil
        case .discardMarker:
            clearRecordingMarker()
            return nil
        case let .keep(from, to, startedAt):
            // A failed rename leaves the ride under its own name, still listed.
            try? FileManager.default.moveItem(
                at: directory.appendingPathComponent(from),
                to: directory.appendingPathComponent(to))
            clearRecordingMarker()
            return startedAt
        }
    }
}

// MARK: - A single point, leaving the app

/// A point on its way out, two ways: opened in Apple Maps on this phone, or
/// shared as a `.gpx` plus a link. The shared link is the https form, not
/// `maps:`, so it means something to a recipient who is not on an Apple
/// device.
enum PointShare {
    /// The link that opens Apple Maps on this phone.
    static func mapsAppURL(for point: PPMapPoint) -> URL? {
        url(scheme: "maps://", for: point)
    }

    /// The link a recipient can tap anywhere.
    static func mapsWebURL(for point: PPMapPoint) -> URL? {
        url(scheme: "https://maps.apple.com/", for: point)
    }

    private static func url(scheme: String, for point: PPMapPoint) -> URL? {
        // `ll` is where to look and `q` is what to call the pin. Without `q`
        // Maps labels the pin with the coordinate.
        var components = URLComponents(string: scheme)
        var items = [URLQueryItem(name: "ll",
                                  value: String(format: "%.6f,%.6f",
                                                point.coordinate.latitude,
                                                point.coordinate.longitude))]
        let name = point.name.isEmpty ? "Dropped pin" : point.name
        items.append(URLQueryItem(name: "q", value: name))
        components?.queryItems = items
        return components?.url
    }

    /// Writes the point to a `.gpx` in the temporary directory and returns
    /// the share payload. The file is named after the point, since that name
    /// is what the recipient sees in Mail and Files; characters a file name
    /// cannot hold become dashes. A failed write still shares the link.
    static func payload(for point: PPMapPoint) -> SharePayload {
        let name = point.name.isEmpty ? "Pin" : point.name
        var items: [Any] = []

        let safe = name.map { $0.isLetter || $0.isNumber || $0 == " " || $0 == "-" ? $0 : "-" }
        let fileURL = FileManager.default.temporaryDirectory
            .appendingPathComponent(String(safe) + ".gpx")
        if (try? PPMap.writePoint(point, toGpxURL: fileURL)) != nil {
            items.append(fileURL)
        }
        if let web = mapsWebURL(for: point) { items.append(web) }

        return SharePayload(items: items, subject: name)
    }
}

// MARK: - A route, between devices

/// A route travels as its own `.fvrte` document: the stops and settings, not
/// the drawn line, so the receiving device plans it on its own graph and
/// gets a route it can edit and be guided along.
enum RouteShare {
    static let fileExtension = "fvrte"

    /// A copy of the saved route document, named for its destination, ready
    /// for the share sheet. Nil when there is nothing saved to send.
    static func payload(document: URL, destination: String?) -> SharePayload? {
        guard FileManager.default.fileExists(atPath: document.path) else { return nil }
        let title = title(destination: destination)
        let copy = temporaryURL(title: title, ext: fileExtension)
        try? FileManager.default.removeItem(at: copy)
        guard (try? FileManager.default.copyItem(at: document, to: copy)) != nil else {
            return nil
        }
        return SharePayload(items: [copy], subject: title)
    }

    /// "Route to Beach Club", or "Route" with no destination named.
    static func title(destination: String?) -> String {
        guard let destination, !destination.isEmpty else { return "Route" }
        return "Route to \(destination)"
    }

    /// `title.ext` in the temporary directory, with characters a file name or
    /// a receiving device might choke on replaced.
    static func temporaryURL(title: String, ext: String) -> URL {
        let safe = title.map { $0.isLetter || $0.isNumber || $0 == " " || $0 == "-" ? $0 : "-" }
        return FileManager.default.temporaryDirectory
            .appendingPathComponent(String(safe) + "." + ext)
    }

    static func isRouteFile(_ url: URL) -> Bool {
        url.isFileURL && url.pathExtension.lowercased() == fileExtension
    }

    /// Copies an incoming route file somewhere this app owns, so it can be
    /// read after the URL's access ends. A copy the system placed in
    /// `Documents/Inbox` is removed once taken.
    static func receive(_ url: URL) -> URL? {
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        let local = FileManager.default.temporaryDirectory
            .appendingPathComponent("received-\(UUID().uuidString).\(fileExtension)")
        guard (try? FileManager.default.copyItem(at: url, to: local)) != nil else {
            return nil
        }
        if let inbox = DocumentFolder.documents?.appendingPathComponent("Inbox"),
           url.standardizedFileURL.path.hasPrefix(inbox.standardizedFileURL.path) {
            try? FileManager.default.removeItem(at: url)
        }
        return local
    }
}

// MARK: - Rides sheet

/// The planned route's row in the export sheet.
struct RouteExport {
    let title: String
    /// NO while there is no line to follow: one stop, or nothing planned.
    let isReady: Bool
    /// Writes the GPX and hands back what to share; nil when the write failed.
    let write: (@escaping @MainActor (SharePayload?) -> Void) -> Void
}

/// The export sheet: the planned route as GPX, then the recorded rides with
/// start, stop, share and delete. Recording is normally started from the map
/// button in one tap; the stop control is here too so a rider who opened the
/// sheet mid-ride need not close it to finish.
struct RideSheet: View {
    /// Nil when the sheet opens as the saved-rides list rather than Export.
    let route: RouteExport?
    let rides: [RecordedRide]
    let isRecording: Bool
    let recordingPointCount: Int
    let onToggleRecording: () -> Void
    /// Asks the model to re-read the recorder's count. Polled from this sheet
    /// rather than the render loop; see `MapModel.refreshRecordedCount()`.
    let onPollCount: () -> Void
    let onDelete: (RecordedRide) -> Void
    let onClose: () -> Void

    @State private var sharing: SharePayload?
    @State private var writingRoute = false

    var body: some View {
        NavigationStack {
            List {
                if let route {
                    routeSection(route)
                }
                Section {
                    Button(action: onToggleRecording) {
                        Label {
                            VStack(alignment: .leading, spacing: 2) {
                                Text(isRecording ? "Stop Recording" : "Record a \(AppFlavor.current.trackTitle)")
                                if isRecording {
                                    Text(recordingPointCount == 1
                                         ? "1 point so far"
                                         : "\(recordingPointCount) points so far")
                                        .font(.caption)
                                        .foregroundStyle(.secondary)
                                }
                            }
                        } icon: {
                            Image(systemName: isRecording ? "stop.circle.fill" : "record.circle")
                                .foregroundStyle(.red)
                        }
                    }
                } footer: {
                    Text("A \(AppFlavor.current.trackNoun) is written to the file as you go, so it "
                         + "survives the app being closed partway through.")
                }

                if rides.isEmpty {
                    Section {
                        Text("No saved \(AppFlavor.current.trackNoun)s yet.")
                            .foregroundStyle(.secondary)
                    }
                } else {
                    Section {
                        ForEach(rides) { ride in
                            HStack {
                                VStack(alignment: .leading, spacing: 2) {
                                    Text(ride.title)
                                    Text(ride.subtitle)
                                        .font(.caption)
                                        .foregroundStyle(.secondary)
                                }
                                Spacer()
                                // `.borderless`, or the row takes the tap and
                                // a tap anywhere in it shares.
                                Button {
                                    sharing = SharePayload(items: [ride.url],
                                                           subject: ride.title)
                                } label: {
                                    Image(systemName: "square.and.arrow.up")
                                }
                                .buttonStyle(.borderless)
                                .accessibilityLabel("Share \(ride.title)")
                            }
                        }
                        .onDelete { offsets in
                            offsets.map { rides[$0] }.forEach(onDelete)
                        }
                    } header: {
                        Text("Saved \(AppFlavor.current.trackTitle)s")
                    } footer: {
                        Text("Swipe left to delete.")
                    }
                }
            }
            .navigationTitle(route != nil ? "Export" : "\(AppFlavor.current.trackTitle)s")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button("Done", action: onClose)
                }
            }
            .sheet(item: $sharing) { payload in
                ShareSheet(items: payload.items, subject: payload.subject)
            }
            // One second matches the receiver's cadence. The task is
            // cancelled with the sheet, which is why the poll lives here.
            .task(id: isRecording) {
                while isRecording && !Task.isCancelled {
                    onPollCount()
                    try? await Task.sleep(for: .seconds(1))
                }
            }
        }
    }

    /// The route row, and the note on which devices read a GPX.
    private func routeSection(_ route: RouteExport) -> some View {
        Section {
            HStack {
                VStack(alignment: .leading, spacing: 2) {
                    Text(route.isReady ? route.title : "No planned route")
                    Text(route.isReady
                         ? AppFlavor.current.routeGpxSubtitle
                         : "Plan one with the route tool, then export it here.")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
                Spacer()
                if writingRoute {
                    ProgressView()
                } else {
                    Button {
                        writingRoute = true
                        route.write { payload in
                            writingRoute = false
                            sharing = payload
                        }
                    } label: {
                        Image(systemName: "square.and.arrow.up")
                    }
                    .buttonStyle(.borderless)
                    .disabled(!route.isReady)
                    .accessibilityLabel("Export \(route.title) as GPX")
                }
            }
        } header: {
            Text("Planned Route")
        } footer: {
            Label(AppFlavor.current.gpxDevicesNote(appName: AppName.display), systemImage: AppFlavor.current.gpxDevicesSymbol)
        }
    }
}

/// The file-library mechanics shared by the rides and the reports: where
/// `Documents/` is, a named subdirectory of it, a file name that does not
/// collide, and a listing with the resource values a row needs.
enum DocumentFolder {
    /// The app's `Documents/`. Nil only if Foundation cannot name it, in
    /// which case nothing is persisted.
    static var documents: URL? { appDirectory(.documentDirectory) }

    /// The app's `Library/Application Support/`, created if absent.
    static var support: URL? { appDirectory(.applicationSupportDirectory) }

    /// The app's `Library/Caches/`, created if absent.
    static var caches: URL? { appDirectory(.cachesDirectory) }

    /// A user-domain directory that belongs to this app alone.
    private static func appDirectory(_ kind: FileManager.SearchPathDirectory) -> URL? {
        guard let base = FileManager.default.urls(for: kind, in: .userDomainMask).first
        else { return nil }
        #if targetEnvironment(macCatalyst)
        // The Mac build is not sandboxed, so these are the user's own folders.
        let url = base.appendingPathComponent("Pippin", isDirectory: true)
        try? FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        return url
        #else
        return base
        #endif
    }

    /// A subdirectory of `Documents/`, created if absent.
    static func directory(named name: String) -> URL? {
        guard let documents else { return nil }
        let directory = documents.appendingPathComponent(name, isDirectory: true)
        try? FileManager.default.createDirectory(at: directory,
                                                 withIntermediateDirectories: true)
        return directory
    }

    /// `stem.ext`, or `stem-2.ext`, `stem-3.ext`… when that name is taken.
    /// Two files written in the same minute must not overwrite each other,
    /// which is what a stop-and-restart does.
    static func uniqueURL(in directory: URL, stem: String, ext: String) -> URL {
        var candidate = directory.appendingPathComponent("\(stem).\(ext)")
        var counter = 2
        while FileManager.default.fileExists(atPath: candidate.path) {
            candidate = directory.appendingPathComponent("\(stem)-\(counter).\(ext)")
            counter += 1
        }
        return candidate
    }

    /// The `ext` files in `directory`, each with the resource values `keys`
    /// asks for. Order is the file system's; callers sort.
    static func entries(in directory: URL?, ext: String,
                        keys: [URLResourceKey]) -> [(URL, URLResourceValues?)] {
        guard let directory,
              let urls = try? FileManager.default.contentsOfDirectory(
                at: directory, includingPropertiesForKeys: keys,
                options: [.skipsHiddenFiles]) else { return [] }
        return urls
            .filter { $0.pathExtension.lowercased() == ext }
            .map { ($0, try? $0.resourceValues(forKeys: Set(keys))) }
    }

    /// `yyyy-MM-dd-HHmm`: sortable, readable, and free of the colons an ISO
    /// time would put in a file name.
    static let fileNameFormatter: DateFormatter = {
        let formatter = DateFormatter()
        formatter.dateFormat = "yyyy-MM-dd-HHmm"
        formatter.locale = Locale(identifier: "en_US_POSIX")
        return formatter
    }()
}

// MARK: - Problem reports

/// One saved report on disk.
struct SavedReport: Identifiable, Hashable {
    let url: URL
    let savedAt: Date
    /// The first line of what the rider typed, which is the list's title.
    let summary: String

    var id: URL { url }

    var subtitle: String { RideLibrary.titleFormatter.string(from: savedAt) }
}

/// `Documents/reports/` and its contents.
///
/// A report is a file before it is a message. The moment a rider notices a
/// path is missing is the moment they are standing where it should be, which
/// is not reliably a moment with signal. Save only writes to `Documents/`,
/// which cannot fail for want of a network; sending is a separate act from
/// the list. The queue is a directory: no reachability check, no retry queue,
/// no background task.
enum ReportLibrary {
    static let directoryName = "reports"

    private static let stampFormatter: DateFormatter = {
        let formatter = DateFormatter()
        formatter.dateFormat = "yyyy-MM-dd HH:mm"
        formatter.locale = Locale(identifier: "en_US_POSIX")
        return formatter
    }()

    static func directory() -> URL? { DocumentFolder.directory(named: directoryName) }

    /// Writes one report and returns it, or nil if the write failed. The
    /// version and the map centre are captured rather than asked for: they
    /// are what the reader needs and the rider cannot supply.
    @discardableResult
    static func save(text: String, coordinateText: String,
                     at date: Date = Date()) -> SavedReport? {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, let directory = directory() else { return nil }

        let url = DocumentFolder.uniqueURL(
            in: directory,
            stem: "report-" + DocumentFolder.fileNameFormatter.string(from: date),
            ext: "txt")

        let contents = """
            \(AppName.display) problem report
            Saved: \(stampFormatter.string(from: date))
            Version: \(AppVersion.marketing) (\(AppVersion.build))
            Map center: \(coordinateText)

            \(trimmed)

            """
        guard (try? contents.write(to: url, atomically: true,
                                   encoding: .utf8)) != nil else { return nil }
        return SavedReport(url: url, savedAt: date, summary: firstLine(of: trimmed))
    }

    /// Every saved report, newest first.
    static func reports() -> [SavedReport] {
        DocumentFolder
            .entries(in: directory(), ext: "txt", keys: [.creationDateKey])
            .map { url, values in
                SavedReport(url: url,
                            savedAt: values?.creationDate ?? .distantPast,
                            summary: summary(of: url))
            }
            .sorted { $0.savedAt > $1.savedAt }
    }

    /// The whole file, which is what goes in the mail body.
    static func body(of report: SavedReport) -> String {
        (try? String(contentsOf: report.url, encoding: .utf8)) ?? ""
    }

    static func delete(_ report: SavedReport) {
        try? FileManager.default.removeItem(at: report.url)
    }

    /// The rider's first line, recovered from a saved file. The header is
    /// four lines and a blank one. A file that does not match that shape
    /// falls back to its own first line.
    private static func summary(of url: URL) -> String {
        guard let contents = try? String(contentsOf: url, encoding: .utf8) else { return "" }
        let parts = contents.components(separatedBy: "\n\n")
        return firstLine(of: parts.count > 1 ? parts[1] : contents)
    }

    private static func firstLine(of text: String) -> String {
        text.split(separator: "\n", omittingEmptySubsequences: true)
            .first.map(String.init)?
            .trimmingCharacters(in: .whitespaces) ?? ""
    }
}

/// Where a report is sent. The address lives in `Info.plist`
/// (`PPReportAddress`) so it can be changed without rebuilding Swift, and is
/// expected to be an iCloud Hide My Email alias that can be rotated. The
/// transport is the rider's own mail app, so there is no credential in the
/// binary. An unset key is handled: the sheet says so and offers the share
/// sheet instead.
enum ReportMail {
    static let address: String? = {
        let value = Bundle.main
            .object(forInfoDictionaryKey: "PPReportAddress") as? String
        let trimmed = value?.trimmingCharacters(in: .whitespaces) ?? ""
        return trimmed.isEmpty ? nil : trimmed
    }()

    /// A `mailto:` with the subject and whole report already filled in.
    ///
    /// Built by hand rather than with `URLComponents`, whose `queryItems`
    /// setter leaves `+ ? , / :` literal. A literal `+` in a body is read as
    /// a space by mail clients following the form-encoding convention, so
    /// "a 2+ foot washout" would arrive as "a 2 foot washout": a report
    /// quietly altered rather than visibly broken. Encoding against the RFC
    /// 3986 unreserved set over-encodes slightly and cannot be misread.
    static func mailURL(for report: SavedReport) -> URL? {
        guard let address else { return nil }
        let subject = escape("\(AppName.display) report \(report.subtitle)")
        let body = escape(ReportLibrary.body(of: report))
        return URL(string: "mailto:\(address)?subject=\(subject)&body=\(body)")
    }

    private static let unreserved: CharacterSet = {
        var set = CharacterSet.alphanumerics
        set.insert(charactersIn: "-._~")
        return set
    }()

    private static func escape(_ text: String) -> String {
        text.addingPercentEncoding(withAllowedCharacters: unreserved) ?? ""
    }
}
