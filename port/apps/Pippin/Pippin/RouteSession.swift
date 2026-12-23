// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

import Foundation

/// A stop position as the route flow compares it: six decimals, about a
/// tenth of a metre.
struct StopKey: Hashable {
    let lat: Int64
    let lon: Int64

    init(latitude: Double, longitude: Double) {
        lat = Int64((latitude * 1e6).rounded())
        lon = Int64((longitude * 1e6).rounded())
    }
}

/// One opening of the route tool when routes are planned in place: the route
/// on the map when the tool opened, and the stops last sent to the planner.
/// `Route` is the snapshot Cancel restores.
struct RouteSession<Route> {
    /// What Cancel does to the map.
    enum CancelAction: Equatable {
        case none
        /// The tool opened on no route; the one planned since goes.
        case clear
        /// The tool opened on `original`; its stops go back.
        case restore
    }

    /// What becomes of an open route tool when its route is cleared on arrival.
    enum ArrivalAction: Equatable {
        /// The tool lists only the arrived route's stops; it closes.
        case close
        /// The rider is mid-edit; the tool and its draft stay.
        case keep
    }

    /// The route on the map when the tool opened, or nil when there was none.
    private(set) var original: (stops: [StopKey], route: Route)?
    /// The stops of the last plan, or nil when none is on the map. Plans run
    /// in order, so this is what the map shows once the planner is idle.
    private(set) var planned: [StopKey]?

    init(opening route: Route?, stops: [StopKey]) {
        if let route, !stops.isEmpty {
            original = (stops, route)
            planned = stops
        }
    }

    /// Whether a complete draft with `stops` differs from the last plan.
    func needsPlan(_ stops: [StopKey]) -> Bool { stops != planned }

    /// Records stops sent to the planner, or a route that reached the map
    /// another way (a waypoint drag).
    mutating func didPlan(_ stops: [StopKey]) { planned = stops }

    /// The rider cleared the route; Cancel does not bring it back.
    mutating func didClear() {
        original = nil
        planned = nil
    }

    /// Judged against the last plan, not the published route: a plan may
    /// still be in flight when Cancel is pressed.
    var cancelAction: CancelAction {
        guard let original else { return planned == nil ? .none : .clear }
        return planned == original.stops ? .none : .restore
    }

    /// The rule for an arrived route's clear. `stops` is empty while the draft
    /// is incomplete; `picking` is a stop being placed on the map.
    func arrivalAction(stops: [StopKey], picking: Bool) -> ArrivalAction {
        !picking && !stops.isEmpty && stops == planned ? .close : .keep
    }
}
