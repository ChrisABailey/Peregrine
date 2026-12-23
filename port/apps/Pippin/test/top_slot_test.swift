// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// Tests for TopSlot: which of search box, route chip and ride bar the map
// shows on each layout, where the Route button stays, and the chip's title.

import Foundation

var failures = 0

func expect<T: Equatable>(_ got: T, _ want: T, _ what: String) {
    if got != want {
        FileHandle.standardError.write("FAIL \(what): got \(got), want \(want)\n".data(using: .utf8)!)
        failures += 1
    }
}

func slot(searchFirst: Bool = true, sidePanel: Bool = false, toolOpen: Bool = false,
          route: Bool = false, gps: Bool = false) -> TopSlot {
    TopSlot.current(searchFirst: searchFirst, sidePanel: sidePanel, toolOpen: toolOpen,
                    routeExists: route, gpsMode: gps)
}

// Search-first phone: box with no route, chip with one, ride bar in GPS mode.
expect(slot(), .searchBox, "phone, no route: search box")
expect(slot(route: true), .routeChip, "phone, route: chip")
expect(slot(route: true, gps: true), .rideBar, "phone, GPS mode: ride bar")
expect(slot(gps: true), .rideBar, "phone, GPS mode, no route: ride bar")

// A phone's sheet covers the slot, which stays as it is.
expect(slot(toolOpen: true), .searchBox, "phone, tool open: search box")
expect(slot(toolOpen: true, route: true), .routeChip, "phone, tool open, route: chip")

// The side panel has the same slot until the tool card takes its place.
expect(slot(sidePanel: true), .searchBox, "side panel, no route: search box")
expect(slot(sidePanel: true, route: true), .routeChip, "side panel, route: chip")
expect(slot(sidePanel: true, route: true, gps: true), .rideBar, "side panel, GPS mode: ride bar")
expect(slot(sidePanel: true, toolOpen: true), .empty, "side panel, tool open: empty")
expect(slot(sidePanel: true, toolOpen: true, route: true), .empty,
       "side panel, tool open, route: empty")
expect(slot(sidePanel: true, toolOpen: true, gps: true), .rideBar,
       "side panel, tool open, GPS mode: ride bar")

// A flavor without search-first keeps the empty top on both layouts.
expect(slot(searchFirst: false), .empty, "not search-first: empty")
expect(slot(searchFirst: false, sidePanel: true, route: true), .empty,
       "not search-first, side panel: empty")
expect(slot(searchFirst: false, route: true, gps: true), .rideBar,
       "not search-first, GPS mode: ride bar")

// The box and chip replace the Route button wherever the flavor has them.
expect(TopSlot.showsRouteButton(searchFirst: true), false, "search-first: no Route button")
expect(TopSlot.showsRouteButton(searchFirst: false), true, "not search-first: Route button")

// Only the box and chip take room at the top as the slot.
expect(TopSlot.searchBox.isBoxOrChip, true, "box takes room")
expect(TopSlot.routeChip.isBoxOrChip, true, "chip takes room")
expect(TopSlot.rideBar.isBoxOrChip, false, "ride bar measured elsewhere")
expect(TopSlot.empty.isBoxOrChip, false, "empty takes no room")

// The compass clears the phone's box and chip, not the side panel's, the ride
// bar or an empty top.
expect(TopSlot.searchBox.compassClearsSlot(sidePanel: false), true, "compass below box")
expect(TopSlot.routeChip.compassClearsSlot(sidePanel: false), true, "compass below chip")
expect(TopSlot.searchBox.compassClearsSlot(sidePanel: true), false, "compass beside box")
expect(TopSlot.routeChip.compassClearsSlot(sidePanel: true), false, "compass beside chip")
expect(TopSlot.rideBar.compassClearsSlot(sidePanel: false), false, "compass keeps ride bar rule")
expect(TopSlot.empty.compassClearsSlot(sidePanel: false), false, "compass at the top")

// Chip title: the search name, else what the End row shows.
expect(TopSlot.chipTitle(destination: "Night Heron Park", endText: "Kiawah Island Parkway"),
       "Night Heron Park", "chip: search name")
expect(TopSlot.chipTitle(destination: nil, endText: "Kiawah Island Parkway"),
       "Kiawah Island Parkway", "chip: no name, road")
expect(TopSlot.chipTitle(destination: "  ", endText: "32.60000, -80.10000"),
       "32.60000, -80.10000", "chip: blank name, coordinates")

if failures > 0 {
    FileHandle.standardError.write("\(failures) failure(s)\n".data(using: .utf8)!)
    exit(1)
}
print("top_slot_test: all passed")
