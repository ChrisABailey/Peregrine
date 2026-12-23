// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// Tests for RouteStartState: when turning GPS mode on replans the Start from
// the rider's fix, the End's search name, and the sidecar that keeps both
// beside the route.

import Foundation

var failures = 0

func expect<T: Equatable>(_ got: T, _ want: T, _ what: String) {
    if got != want {
        FileHandle.standardError.write("FAIL \(what): got \(got), want \(want)\n".data(using: .utf8)!)
        failures += 1
    }
}

// A Start at the rider, not yet ridden: GPS on with a fix replans, and the
// ride is then started.
let fresh = RouteStartState.planned(atRider: true)
expect(fresh.awaitsRide, true, "fresh: awaits the ride")
expect(fresh.actionOnGpsOn(hasFix: true), .replan, "fresh + fix: replan")
let ridden = fresh.afterReplan
expect(ridden, RouteStartState(start: .currentLocation, started: true), "after replan: started")
expect(ridden.awaitsRide, false, "after replan: no longer awaits")

// No fix yet: wait for one.
expect(fresh.actionOnGpsOn(hasFix: false), .waitForFix, "fresh, no fix: wait")

// Started (a resumed ride): no replan, fix or not.
expect(ridden.actionOnGpsOn(hasFix: true), .none, "resume: no replan")
expect(ridden.actionOnGpsOn(hasFix: false), .none, "resume, no fix: no wait")

// A fixed Start is created started and never replans.
let fixed = RouteStartState.planned(atRider: false)
expect(fixed, .fixed, "fixed start is started")
expect(fixed.actionOnGpsOn(hasFix: true), .none, "fixed: never replans")
expect(fixed.actionOnGpsOn(hasFix: false), .none, "fixed, no fix: no wait")

// Sidecar: name, form and round trip.
let document = URL(fileURLWithPath: "/data/pack/current.fvrte")
expect(RouteStartState.sidecarURL(for: document).path,
       "/data/pack/current.fvrte.start.json", "sidecar name")
expect(String(data: fresh.encoded(), encoding: .utf8)!,
       "{\"start\":\"current_location\",\"started\":false}", "sidecar form")
expect(RouteStartState.decode(fresh.encoded()), fresh, "round trip: unstarted")
expect(RouteStartState.decode(ridden.encoded()), ridden, "round trip: started")
expect(RouteStartState.decode(RouteStartState.fixed.encoded()), .fixed, "round trip: fixed")

// The End's search name rides with the state, survives the replan, and is
// absent from the file when there is none.
let named = RouteStartState.planned(atRider: true, destination: "Night Heron Park")
expect(named.destination, "Night Heron Park", "planned: destination kept")
expect(named.afterReplan.destination, "Night Heron Park", "after replan: destination kept")
expect(String(data: named.encoded(), encoding: .utf8)!,
       "{\"destination\":\"Night Heron Park\",\"start\":\"current_location\",\"started\":false}",
       "sidecar form with destination")
expect(RouteStartState.decode(named.encoded()), named, "round trip: destination")
let fixedNamed = RouteStartState.planned(atRider: false, destination: "Beachwalker Park")
expect(fixedNamed == .fixed, false, "fixed start with a name is not the no-file state")
expect(fixedNamed.actionOnGpsOn(hasFix: true), .none, "fixed with a name: never replans")
expect(RouteStartState.planned(atRider: false, destination: ""), .fixed, "empty name: no name")
expect(named.withFixedStart,
       RouteStartState(start: .fixed, started: true, destination: "Night Heron Park"),
       "start moved: name stays")
expect(named.withoutDestination, fresh, "end moved: name goes")

// A two-field file written before the name was kept decodes with none.
expect(RouteStartState.decode(Data("{\"start\":\"current_location\",\"started\":false}".utf8)),
       fresh, "two-field file: no destination")
expect(RouteStartState.decode(Data("{\"start\":\"current_location\",\"started\":false}".utf8)).destination,
       nil, "two-field file: destination nil")

let dir = FileManager.default.temporaryDirectory
    .appendingPathComponent("route_start_test-\(ProcessInfo.processInfo.processIdentifier)")
try! FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
let sidecar = RouteStartState.sidecarURL(for: dir.appendingPathComponent("current.fvrte"))
try! fresh.write(to: sidecar)
expect(RouteStartState.read(from: sidecar), fresh, "file round trip")

// Missing or unreadable sidecar: fixed and started.
try! FileManager.default.removeItem(at: sidecar)
expect(RouteStartState.read(from: sidecar), .fixed, "missing sidecar: fixed")
try! Data("not json".utf8).write(to: sidecar)
expect(RouteStartState.read(from: sidecar), .fixed, "unreadable sidecar: fixed")
expect(RouteStartState.decode(Data("{\"start\":\"elsewhere\",\"started\":false}".utf8)),
       .fixed, "unknown kind: fixed")
try? FileManager.default.removeItem(at: dir)

if failures > 0 {
    FileHandle.standardError.write("\(failures) failure(s)\n".data(using: .utf8)!)
    exit(1)
}
print("route_start_test: all passed")
