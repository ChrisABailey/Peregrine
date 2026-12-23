// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// Tests for Arrival: when the banner shows, when the arrived route is cleared,
// and when its timer runs.

import Foundation

var failures = 0

func expect<T: Equatable>(_ got: T, _ want: T, _ what: String) {
    if got != want {
        FileHandle.standardError.write("FAIL \(what): got \(got), want \(want)\n".data(using: .utf8)!)
        failures += 1
    }
}

let name = "Beachwalker Park"
let shown: ArrivalBanner? = ArrivalBanner(destination: name)
let hidden: ArrivalBanner? = nil

func arrived(foreground: Bool) -> (Arrival, [Arrival.Action]) {
    var arrival = Arrival()
    let actions = arrival.handle(.arrived(destination: name, foreground: foreground))
    return (arrival, actions)
}

// Nothing arrived: no event does anything.
var idle = Arrival()
for event in [Arrival.Event.sceneActive, .sceneBackground, .timerFired, .gpsOff,
              .anotherRoute, .routeCleared] {
    expect(idle.handle(event), [], "idle, \(event): no action")
    expect(idle, Arrival(), "idle, \(event): still idle")
}

// Foreground: banner with the route kept, then both go.
var (arrival, actions) = arrived(foreground: true)
expect(actions, [.startTimer], "foreground: timer only")
expect(arrival.banner, shown, "foreground: banner")
expect(arrival.hidesGuidance, true, "foreground: guidance hidden")
expect(arrival.isClearing, false, "foreground: route kept")
expect(arrival.handle(.sceneActive), [], "foreground, active again: nothing")
expect(arrival.handle(.timerFired), [.clearRoute], "foreground, timer: clear")
expect(arrival.banner, hidden, "foreground, timer: banner gone")
expect(arrival.hidesGuidance, true, "clear in flight: guidance still hidden")
expect(arrival.isClearing, true, "clear in flight")
expect(arrival.handle(.timerFired), [], "second timer: no second clear")
expect(arrival.handle(.sceneBackground), [], "background, clearing: no second clear")
expect(arrival.handle(.gpsOff), [], "GPS off, clearing: no second clear")
expect(arrival.handle(.routeCleared), [], "clear landed: no action")
expect(arrival, Arrival(), "clear landed: idle")

// Background: cleared at once, banner on the next active scene.
(arrival, actions) = arrived(foreground: false)
expect(actions, [.clearRoute], "background: clear, no timer")
expect(arrival.banner, hidden, "background: no banner")
expect(arrival.isClearing, true, "background: receiver held for the clear")
expect(arrival.handle(.routeCleared), [], "background, cleared: no action")
expect(arrival.isClearing, false, "background, cleared: receiver released")
expect(arrival.handle(.sceneBackground), [], "background again: still owed")
expect(arrival.handle(.sceneActive), [.startTimer], "active: timer")
expect(arrival.banner, shown, "active: banner")
expect(arrival.hidesGuidance, false, "active: no route to hide")
expect(arrival.handle(.timerFired), [], "active, timer: nothing left to clear")
expect(arrival, Arrival(), "active, timer: idle")
expect(arrival.handle(.sceneActive), [], "active later: shown once")

// The scene returns before the clear lands.
(arrival, _) = arrived(foreground: false)
expect(arrival.handle(.sceneActive), [.startTimer], "active, clearing: timer")
expect(arrival.hidesGuidance, true, "active, clearing: guidance hidden")
_ = arrival.handle(.routeCleared)
expect(arrival.banner, shown, "active, cleared: banner stays")

// Leaving the screen or GPS mode under the foreground banner.
for event in [Arrival.Event.sceneBackground, .gpsOff] {
    (arrival, _) = arrived(foreground: true)
    expect(arrival.handle(event), [.cancelTimer, .clearRoute], "\(event): clear now")
    expect(arrival.banner, hidden, "\(event): banner gone")
    _ = arrival.handle(.routeCleared)
    expect(arrival.handle(.sceneActive), [], "\(event), active: banner not repeated")
}

// The same under the banner shown after a background arrival: nothing to clear.
for event in [Arrival.Event.sceneBackground, .gpsOff] {
    (arrival, _) = arrived(foreground: false)
    _ = arrival.handle(.routeCleared)
    _ = arrival.handle(.sceneActive)
    expect(arrival.handle(event), [.cancelTimer], "\(event), route gone: timer only")
    expect(arrival, Arrival(), "\(event), route gone: idle")
}

// Another route: the arrived one is no longer there to clear.
(arrival, _) = arrived(foreground: true)
expect(arrival.handle(.anotherRoute), [.cancelTimer], "another route: no clear")
expect(arrival, Arrival(), "another route: idle, guidance back")
expect(arrival.handle(.timerFired), [], "another route, late timer: no clear")

(arrival, _) = arrived(foreground: false)
_ = arrival.handle(.routeCleared)
expect(arrival.handle(.anotherRoute), [], "another route, owed: no timer to cancel")
expect(arrival.handle(.sceneActive), [], "another route, owed: banner dropped")

// GPS mode left with the banner owed.
(arrival, _) = arrived(foreground: false)
expect(arrival.handle(.gpsOff), [], "GPS off, owed: no action")
expect(arrival.isClearing, true, "GPS off, owed: clear still in flight")
expect(arrival.handle(.sceneActive), [], "GPS off, owed: banner dropped")

// Arriving again under the banner restarts the timer with the new name.
(arrival, _) = arrived(foreground: true)
expect(arrival.handle(.arrived(destination: nil, foreground: true)),
       [.cancelTimer, .startTimer], "second arrival: timer restarted")
expect(arrival.banner, ArrivalBanner(destination: nil), "second arrival: its own name")

// What VoiceOver says.
expect(ArrivalBanner(destination: name).spokenText, "Arrived at Beachwalker Park", "spoken, named")
expect(ArrivalBanner(destination: nil).spokenText, "Arrived", "spoken, unnamed")

if failures > 0 {
    FileHandle.standardError.write("\(failures) failure(s)\n".data(using: .utf8)!)
    exit(1)
}
print("arrival_test: all passed")
