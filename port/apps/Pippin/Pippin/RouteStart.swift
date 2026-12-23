// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

import Foundation

/// Where the route's Start comes from, whether the ride on it has begun, and
/// the name the rider chose for its End.
///
/// A Start at the rider's position is planned from the fix held at planning
/// time and replaced by the fix when the ride starts. A fixed Start is a
/// place and is never replaced. Kept beside `current.fvrte` as a sidecar
/// (`{"destination":"…","start":"current_location"|"fixed","started":true|false}`,
/// `destination` absent when there is no name); the route document itself
/// carries coordinates only.
struct RouteStartState: Codable, Equatable {
    enum Kind: String, Codable {
        case currentLocation = "current_location"
        case fixed
    }

    var start: Kind
    var started: Bool
    /// The End's name from a search, or nil when the End was placed another
    /// way and is named by the road under it.
    var destination: String? = nil

    /// A place as the Start and no End name, or a route whose state is unknown.
    static let fixed = RouteStartState(start: .fixed, started: true)

    /// The state of a route just planned from the route card.
    static func planned(atRider: Bool, destination: String? = nil) -> RouteStartState {
        RouteStartState(start: atRider ? .currentLocation : .fixed, started: !atRider,
                        destination: destination?.isEmpty == false ? destination : nil)
    }

    var isAtRider: Bool { start == .currentLocation }

    /// A Start at the rider's position that has not yet been replaced by the
    /// fix the ride starts from.
    var awaitsRide: Bool { isAtRider && !started }

    /// What turning GPS mode on does to the route's Start.
    enum GpsOnAction: Equatable {
        /// Guidance follows the route as it is.
        case none
        /// Waypoint 0 becomes the fix and the route is planned again.
        case replan
        /// No fix yet: replan when the first one arrives.
        case waitForFix
    }

    /// Only an unstarted Start at the rider's position is replaced; a
    /// started one is a resumed ride and keeps its line.
    func actionOnGpsOn(hasFix: Bool) -> GpsOnAction {
        guard awaitsRide else { return .none }
        return hasFix ? .replan : .waitForFix
    }

    /// The state once the Start has been replaced by the ride's fix.
    var afterReplan: RouteStartState {
        RouteStartState(start: start, started: true, destination: destination)
    }

    /// The state once the Start has been moved to a place; the End's name stays.
    var withFixedStart: RouteStartState {
        RouteStartState(start: .fixed, started: true, destination: destination)
    }

    /// The state once the End has been moved; the Start is unchanged.
    var withoutDestination: RouteStartState {
        RouteStartState(start: start, started: started, destination: nil)
    }

    // MARK: - Sidecar

    /// `<document>.start.json` beside the route document.
    static func sidecarURL(for document: URL) -> URL {
        document.deletingLastPathComponent()
            .appendingPathComponent(document.lastPathComponent + ".start.json")
    }

    /// The state stored in `data`; nil or unreadable data is a fixed,
    /// started route.
    static func decode(_ data: Data?) -> RouteStartState {
        guard let data, let state = try? JSONDecoder().decode(RouteStartState.self, from: data)
        else { return .fixed }
        return state
    }

    func encoded() -> Data {
        let encoder = JSONEncoder()
        encoder.outputFormatting = .sortedKeys
        // Plain fields cannot fail to encode.
        return (try? encoder.encode(self)) ?? Data()
    }

    /// Reads the sidecar at `url`; a missing or unreadable file is fixed.
    static func read(from url: URL) -> RouteStartState {
        decode(try? Data(contentsOf: url))
    }

    /// Writes the sidecar atomically.
    func write(to url: URL) throws {
        try encoded().write(to: url, options: .atomic)
    }
}
