// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

import Foundation

/// The ring on the GPS button that marks a planned route whose ride has not
/// begun.
enum StartRing {
    /// Shown for a route starting at the rider's position until GPS mode
    /// starts the ride. A fixed Start, a received route and a resumed ride
    /// have `awaitsRide` false and no ring.
    static func isShown(searchFirst: Bool, routeExists: Bool,
                        awaitsRide: Bool, gpsMode: Bool) -> Bool {
        searchFirst && routeExists && awaitsRide && !gpsMode
    }
}

/// What decides whether an owed pulse plays, waits or is dropped.
struct StartRingConditions: Equatable {
    var ringShown: Bool
    /// The GPS button is behind the route card or replaced by a placement.
    var buttonCovered: Bool
    /// A plan is in flight, so `ringShown` may describe the previous route.
    var planning: Bool
    var reduceMotion: Bool
}

/// The ring's pulse: owed when a route is planned from the route card, and
/// played once when the button is in view.
struct StartRingPulse: Equatable {
    private(set) var isOwed = false
    /// Pulse runs played so far; a change starts the animation.
    private(set) var runs = 0

    /// The route card sent a route to the planner. Repeated plans owe one run;
    /// a route that does not await the ride owes none.
    mutating func routePlanned(awaitsRide: Bool) { isOwed = awaitsRide }

    /// The rider cancelled what was planned.
    mutating func drop() { isOwed = false }

    /// Plays, keeps or drops an owed run. Without a ring once the planner is
    /// idle, or under Reduce Motion, the run is dropped.
    mutating func settle(_ now: StartRingConditions) {
        guard isOwed, !now.planning else { return }
        guard now.ringShown, !now.reduceMotion else {
            isOwed = false
            return
        }
        guard !now.buttonCovered else { return }
        isOwed = false
        runs += 1
    }
}
