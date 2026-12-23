// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// Tests for RouteSession: when the route tool plans, what Cancel does, and
// whether the tool closes when an arrived route is cleared.

import Foundation

var failures = 0

func expect<T: Equatable>(_ got: T, _ want: T, _ what: String) {
    if got != want {
        FileHandle.standardError.write("FAIL \(what): got \(got), want \(want)\n".data(using: .utf8)!)
        failures += 1
    }
}

let home = StopKey(latitude: 32.6, longitude: -80.0)
let club = StopKey(latitude: 32.61, longitude: -80.05)
let pier = StopKey(latitude: 32.62, longitude: -80.1)

// Six decimals: a sub-decimetre difference is the same stop.
expect(StopKey(latitude: 32.6000001, longitude: -80.0), home, "rounding")

// Opened on no route.
var fresh = RouteSession<String>(opening: nil, stops: [])
expect(fresh.cancelAction, .none, "fresh: nothing planned")
expect(fresh.needsPlan([home, club]), true, "fresh: first draft plans")
fresh.didPlan([home, club])
expect(fresh.needsPlan([home, club]), false, "fresh: same draft does not replan")
expect(fresh.cancelAction, .clear, "fresh: cancel clears the new route")
fresh.didClear()
expect(fresh.cancelAction, .none, "fresh: cleared stays cleared")

// Opened on an existing route.
var edit = RouteSession<String>(opening: "old", stops: [home, club])
expect(edit.original?.route, "old", "edit: snapshot kept")
expect(edit.needsPlan([home, club]), false, "edit: unchanged draft does not plan")
expect(edit.cancelAction, .none, "edit: untouched cancel does nothing")
edit.didPlan([home, pier])
expect(edit.cancelAction, .restore, "edit: changed cancel restores")
edit.didPlan([home, club])
expect(edit.cancelAction, .none, "edit: changed back needs no restore")
edit.didClear()
expect(edit.cancelAction, .none, "edit: clear is not undone")
edit.didPlan([club, pier])
expect(edit.cancelAction, .clear, "edit: a route after clear is removed")

// Arrival clears the route under an open tool: it closes only when the draft
// is exactly what was last planned.
var arrived = RouteSession<String>(opening: "old", stops: [home, club])
expect(arrived.arrivalAction(stops: [home, club], picking: false), .close, "arrival: untouched closes")
expect(arrived.arrivalAction(stops: [home, club], picking: true), .keep, "arrival: a pick keeps")
expect(arrived.arrivalAction(stops: [home, pier], picking: false), .keep, "arrival: changed stop keeps")
expect(arrived.arrivalAction(stops: [], picking: false), .keep, "arrival: incomplete draft keeps")
arrived.didPlan([home, pier])
expect(arrived.arrivalAction(stops: [home, pier], picking: false), .close, "arrival: replanned edit closes")
expect(arrived.arrivalAction(stops: [home, club], picking: false), .keep, "arrival: original stops are an edit")
arrived.didClear()
expect(arrived.cancelAction, .none, "arrival: cancel does not bring the route back")
expect(arrived.needsPlan([home, pier]), true, "arrival: OK plans the kept draft")
expect(arrived.arrivalAction(stops: [home, pier], picking: false), .keep, "arrival: nothing planned keeps")
expect(arrived.arrivalAction(stops: [], picking: false), .keep, "arrival: empty tool stays")

// A route with no stops is no route.
let empty = RouteSession<String>(opening: "none", stops: [])
expect(empty.original == nil, true, "empty route: no snapshot")

if failures > 0 {
    FileHandle.standardError.write("\(failures) failure(s)\n".data(using: .utf8)!)
    exit(1)
}
print("route_session_test: all passed")
