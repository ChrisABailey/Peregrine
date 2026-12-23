// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

import Foundation

/// The "Arrived" banner: the name of the place reached, when it has one.
struct ArrivalBanner: Equatable {
    /// How long the banner stays up.
    static let seconds = 6.0

    /// The End's search name at the moment of arrival.
    let destination: String?

    /// What VoiceOver says when the banner appears.
    var spokenText: String {
        destination.map { "Arrived at \($0)" } ?? "Arrived"
    }
}

/// What follows reaching the route's end: when the banner shows and when the
/// route that was arrived at is cleared.
///
/// In the foreground the banner comes first and the route goes with it; in
/// the background the route goes at once and the banner waits for the screen.
/// The caller performs the returned actions in order.
struct Arrival: Equatable {
    enum Event: Equatable {
        case arrived(destination: String?, foreground: Bool)
        case sceneActive
        case sceneBackground
        case timerFired
        case gpsOff
        /// A route change was requested: planned, imported, edited or cleared.
        case anotherRoute
        /// The clear asked for by `clearRoute` has been carried out.
        case routeCleared
    }

    enum Action: Equatable {
        case startTimer
        case cancelTimer
        case clearRoute
    }

    private enum Phase: Equatable {
        case idle
        /// Banner up, its timer running, the route still there.
        case routeKept(ArrivalBanner)
        /// Route cleared in the background; the banner waits for the screen.
        case owed(ArrivalBanner)
        /// Banner up, its timer running, no route behind it.
        case routeGone(ArrivalBanner)
    }

    private var phase = Phase.idle

    /// A clear has been asked for and has not landed. The receiver must keep
    /// the app running until it has.
    private(set) var isClearing = false

    /// The banner to draw, or nil.
    var banner: ArrivalBanner? {
        switch phase {
        case .routeKept(let banner), .routeGone(let banner): return banner
        case .idle, .owed: return nil
        }
    }

    /// The route on the map has been arrived at and is about to go, so its
    /// guidance is not shown.
    var hidesGuidance: Bool {
        if case .routeKept = phase { return true }
        return isClearing
    }

    mutating func handle(_ event: Event) -> [Action] {
        switch event {
        case .arrived(let destination, let foreground):
            let stop = dropBanner()
            let banner = ArrivalBanner(destination: destination)
            if foreground {
                phase = .routeKept(banner)
                return stop + [.startTimer]
            }
            phase = .owed(banner)
            return stop + clear()

        case .sceneActive:
            guard case .owed(let banner) = phase else { return [] }
            phase = .routeGone(banner)
            return [.startTimer]

        case .sceneBackground:
            // An owed banner has not been seen yet and stays owed.
            if case .owed = phase { return [] }
            return endBanner()

        case .gpsOff:
            return endBanner()

        case .timerFired:
            switch phase {
            case .routeKept:
                phase = .idle
                return clear()
            case .routeGone:
                phase = .idle
                return []
            case .idle, .owed:
                return []
            }

        case .anotherRoute:
            return dropBanner()

        case .routeCleared:
            isClearing = false
            return []
        }
    }

    /// Ends the banner early, clearing the route if it is still there.
    private mutating func endBanner() -> [Action] {
        guard case .routeKept = phase else { return dropBanner() }
        return dropBanner() + clear()
    }

    /// Ends the banner, shown or owed, and leaves any route alone.
    private mutating func dropBanner() -> [Action] {
        let timerRuns = banner != nil
        phase = .idle
        return timerRuns ? [.cancelTimer] : []
    }

    private mutating func clear() -> [Action] {
        isClearing = true
        return [.clearRoute]
    }
}
