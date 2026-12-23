// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// Tests for StartRing: when the GPS button wears the ring, and when its pulse
// is owed, played and dropped.

import Foundation

var failures = 0

func expect<T: Equatable>(_ got: T, _ want: T, _ what: String) {
    if got != want {
        FileHandle.standardError.write("FAIL \(what): got \(got), want \(want)\n".data(using: .utf8)!)
        failures += 1
    }
}

func shown(searchFirst: Bool = true, routeExists: Bool = true,
           awaitsRide: Bool = true, gpsMode: Bool = false) -> Bool {
    StartRing.isShown(searchFirst: searchFirst, routeExists: routeExists,
                      awaitsRide: awaitsRide, gpsMode: gpsMode)
}

func conditions(ring: Bool = true, covered: Bool = false, planning: Bool = false,
                reduceMotion: Bool = false) -> StartRingConditions {
    StartRingConditions(ringShown: ring, buttonCovered: covered, planning: planning,
                        reduceMotion: reduceMotion)
}

// Visibility: every condition is needed.
expect(shown(), true, "unstarted route: ring")
expect(shown(searchFirst: false), false, "not search-first: no ring")
expect(shown(routeExists: false), false, "no route: no ring")
expect(shown(awaitsRide: false), false, "fixed start or resumed ride: no ring")
expect(shown(gpsMode: true), false, "GPS mode: no ring")

// A route restored at launch: steady ring, no pulse.
var pulse = StartRingPulse()
pulse.settle(conditions())
expect(pulse.runs, 0, "restored route: no pulse")

// Uncovered: plays when the plan lands, once.
pulse = StartRingPulse()
pulse.routePlanned(awaitsRide: true)
pulse.settle(conditions(ring: false, planning: true))
expect(pulse.isOwed, true, "uncovered, planning: owed")
pulse.settle(conditions())
expect(pulse.runs, 1, "uncovered, planned: plays")
pulse.settle(conditions())
expect(pulse.runs, 1, "uncovered, settled again: no second run")

// Covered: several plans owe one run, played when the card closes.
pulse = StartRingPulse()
for _ in 0..<3 {
    pulse.routePlanned(awaitsRide: true)
    pulse.settle(conditions(covered: true, planning: true))
    pulse.settle(conditions(covered: true))
}
expect(pulse.runs, 0, "covered: waits")
pulse.settle(conditions())
expect(pulse.runs, 1, "uncovered after three plans: one run")
expect(pulse.isOwed, false, "uncovered after three plans: nothing owed")

// A second route planned later pulses again.
pulse.routePlanned(awaitsRide: true)
pulse.settle(conditions())
expect(pulse.runs, 2, "next route: next run")

// The card closes before the plan lands.
pulse = StartRingPulse()
pulse.routePlanned(awaitsRide: true)
pulse.settle(conditions(ring: false, covered: true, planning: true))
pulse.settle(conditions(ring: false, planning: true))
expect(pulse.isOwed, true, "closed while planning: still owed")
pulse.settle(conditions())
expect(pulse.runs, 1, "closed while planning: plays on landing")

// Cancel, with the cancelled plan or the restored route landing afterwards.
pulse = StartRingPulse()
pulse.routePlanned(awaitsRide: true)
pulse.drop()
pulse.settle(conditions())
expect(pulse.runs, 0, "cancel: no pulse on the route that lands")

// The ring condition ending drops the run: a cleared route, or Go Now.
pulse = StartRingPulse()
pulse.routePlanned(awaitsRide: true)
pulse.settle(conditions(covered: true))
pulse.settle(conditions(ring: false, covered: true))
expect(pulse.isOwed, false, "ring gone while covered: dropped")
pulse.settle(conditions())
expect(pulse.runs, 0, "ring back later: no pulse")

// A fixed Start owes nothing and withdraws an earlier run.
pulse = StartRingPulse()
pulse.routePlanned(awaitsRide: true)
pulse.routePlanned(awaitsRide: false)
expect(pulse.isOwed, false, "fixed start: nothing owed")

// Reduce Motion: steady at once, and no late pulse if it is turned off.
pulse = StartRingPulse()
pulse.routePlanned(awaitsRide: true)
pulse.settle(conditions(covered: true, reduceMotion: true))
pulse.settle(conditions())
expect(pulse.runs, 0, "Reduce Motion: no pulse")

if failures > 0 {
    FileHandle.standardError.write("\(failures) failure(s)\n".data(using: .utf8)!)
    exit(1)
}
print("start_ring_test: all passed")
