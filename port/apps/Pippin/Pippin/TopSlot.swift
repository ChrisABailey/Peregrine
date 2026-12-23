// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

import Foundation

/// What sits at the top of the map: a search box with no route, a chip
/// naming the route while one exists, and the ride bar in GPS mode. Only the
/// search-first flavor has the box and chip; elsewhere the Route button opens
/// the route tool and the top is empty until GPS mode.
///
/// On the phone the box and chip span the width. On the side panel, the
/// iPad's floating tool card layout, they head the card's column.
enum TopSlot: Equatable {
    /// Nothing over the map: the flavor has a Route button instead, or the
    /// tool card stands in the slot's place.
    case empty
    case searchBox
    case routeChip
    case rideBar

    /// The slot for the current state. `toolOpen` is the route tool or the
    /// pin editor being open; on the side panel it takes the slot's place,
    /// while a phone's sheet covers the slot and leaves it alone.
    static func current(searchFirst: Bool, sidePanel: Bool, toolOpen: Bool,
                        routeExists: Bool, gpsMode: Bool) -> TopSlot {
        if gpsMode { return .rideBar }
        guard searchFirst, !(sidePanel && toolOpen) else { return .empty }
        return routeExists ? .routeChip : .searchBox
    }

    /// The bottom controls carry the Route button unless the search box and
    /// chip stand in for it.
    static func showsRouteButton(searchFirst: Bool) -> Bool { !searchFirst }

    /// The search box or route chip is showing.
    var isBoxOrChip: Bool { self == .searchBox || self == .routeChip }

    /// The compass drops below a box or chip that spans the width; beside the
    /// side panel's column and under the ride bar it keeps its own rule.
    func compassClearsSlot(sidePanel: Bool) -> Bool { isBoxOrChip && !sidePanel }

    /// The chip's title: the End's search name, else `endText`, which is what
    /// the End row shows (the road under it, else its coordinates).
    static func chipTitle(destination: String?, endText: String) -> String {
        let name = destination?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        return name.isEmpty ? endText : name
    }
}
