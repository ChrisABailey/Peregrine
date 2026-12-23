// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

import Charts
import PippinKit
import SwiftUI

/// The route sheet, the draft behind it, and the crosshair it dismisses into.
///
/// The draft is not the route. `PPRoute` is what the map draws; `RouteDraft`
/// is what the user is typing and may be incomplete or abandoned. OK turns one
/// into the other; Cancel discards the draft. Where the flavor plans in place
/// (`AppFlavor.searchFirst`) the draft reaches the map as soon as it is
/// complete and Cancel puts back the route the sheet opened on. The draft is
/// owned by `MapScreen` because "Pick on map" dismisses the sheet.

// MARK: - Draft

/// One stop being edited. `id` is the identity while it is a draft; the
/// positional label becomes the identity once it reaches the document
/// (`fv::RouteDoc` selects and deletes by label).
struct RouteStop: Identifiable, Equatable {
    let id = UUID()
    var coordinate: PPGeoPoint?

    /// The name the rider chose when the stop came from a search, or nil.
    /// Display only: document labels stay positional ("Start", "Via 1" or
    /// "WP 1", "End") because two waypoints sharing a label would delete as
    /// a pair.
    /// Filling the row any other way clears this.
    var name: String?

    /// The Start is the rider's position rather than a place. `coordinate`
    /// then holds the fix the draft was planned from, or nil before a fix.
    /// Only the first stop carries it; filling the row any other way clears it.
    var isCurrentLocation = false

    static func == (a: RouteStop, b: RouteStop) -> Bool { a.id == b.id }
}

/// What the sheet edits: an ordered list of stops and a profile. Start is the
/// first and End is the last; both always exist.
@MainActor
final class RouteDraft: ObservableObject {
    /// Which of the two sheets is showing. The dialog opens as a search box
    /// and becomes the stops form once it has a destination. Lives on the
    /// draft because "Pick on map" destroys the sheet.
    enum Phase {
        case search
        case stops
    }

    @Published var phase: Phase = RouteDraft.emptyPhase
    @Published var stops: [RouteStop] = [RouteStop(), RouteStop()]
    @Published var profile: String = "bicycle"
    @Published var beachUse: PPBeachUse = RouteDraft.lastBeachUse
    @Published var avoidHills: Bool = RouteDraft.lastAvoidHills

    /// The phase an empty draft opens on.
    static var emptyPhase: Phase { AppFlavor.current.appendsStops ? .stops : .search }

    /// The "Use beach:" setting a new route starts with: the last one chosen.
    static var lastBeachUse: PPBeachUse {
        get {
            PPBeachUse(rawValue: UserDefaults.standard.integer(forKey: beachUseKey)) ?? .never
        }
        set { UserDefaults.standard.set(newValue.rawValue, forKey: beachUseKey) }
    }
    private static let beachUseKey = "routeBeachUse"

    /// The "Avoid hills" setting a new route starts with: the last one chosen.
    static var lastAvoidHills: Bool {
        get { UserDefaults.standard.bool(forKey: avoidHillsKey) }
        set { UserDefaults.standard.set(newValue, forKey: avoidHillsKey) }
    }
    private static let avoidHillsKey = "routeAvoidHills"

    /// Every stop has a position and there are at least two. Enables OK.
    var isRoutable: Bool {
        stops.count >= 2 && stops.allSatisfy { $0.coordinate != nil }
    }

    var hasAnything: Bool { stops.contains { $0.coordinate != nil } }

    /// The Start is the rider's position.
    var startsAtRider: Bool { stops.first?.isCurrentLocation == true }

    /// The Start is the rider's position and no fix has filled it yet.
    var awaitsFix: Bool { startsAtRider && stops.first?.coordinate == nil }

    /// Fills stop `index` with a place: a search result, a pick or a tap.
    func place(at index: Int, coordinate: PPGeoPoint, named name: String?) {
        guard stops.indices.contains(index) else { return }
        stops[index].coordinate = coordinate
        stops[index].name = name
        stops[index].isCurrentLocation = false
    }

    /// Fills stop `index` from the fix. Where the flavor plans in place the
    /// Start becomes the rider's position rather than this coordinate.
    func useCurrentLocation(at index: Int, fix: PPGeoPoint) {
        place(at: index, coordinate: fix, named: nil)
        if index == 0 && AppFlavor.current.searchFirst {
            stops[0].isCurrentLocation = true
        }
    }

    /// Fills a Start at the rider's position that has no fix yet. Once filled
    /// the Start keeps the fix it was planned from; later fixes are ignored.
    func riderFixArrived(_ fix: PPGeoPoint) {
        guard awaitsFix else { return }
        stops[0].coordinate = fix
    }

    /// The positional label a stop reaches the document under. Must be unique.
    func label(at index: Int) -> String {
        if index == 0 { return "Start" }
        if index == stops.count - 1 { return "End" }
        return "\(AppFlavor.current.intermediateStopPrefix) \(index)"
    }

    /// Inserts a via before the End.
    func addVia() {
        stops.insert(RouteStop(), at: max(1, stops.count - 1))
    }

    /// Adds an empty stop after the End; the old End becomes the last via.
    func appendStop() {
        stops.append(RouteStop())
    }

    /// Places a tapped coordinate: it fills the first stop with no position,
    /// or becomes a new End when every stop has one.
    func appendTapped(_ coordinate: PPGeoPoint, named name: String?) {
        if let empty = stops.firstIndex(where: { $0.coordinate == nil }) {
            place(at: empty, coordinate: coordinate, named: name)
        } else {
            stops.append(RouteStop(coordinate: coordinate, name: name))
        }
    }

    /// Takes back the last placed stop: it is removed while more than two
    /// stops remain, otherwise its position is cleared.
    func removeLastPlaced() {
        guard let last = stops.lastIndex(where: { $0.coordinate != nil }) else { return }
        if stops.count > 2 {
            stops.remove(at: last)
        } else {
            stops[last].coordinate = nil
            stops[last].name = nil
            stops[last].isCurrentLocation = false
        }
    }

    /// Reverses the stops, so the route runs from the End back to the Start.
    /// Names travel with their stops; labels follow position. A stop at the
    /// rider's position that is no longer the Start keeps its coordinate as a
    /// place.
    func reverse() {
        stops.reverse()
        for index in stops.indices.dropFirst() { stops[index].isCurrentLocation = false }
    }

    /// Only vias can be removed.
    func canRemove(at index: Int) -> Bool {
        index > 0 && index < stops.count - 1
    }

    func remove(at index: Int) {
        guard canRemove(at: index) else { return }
        stops.remove(at: index)
    }

    /// The waypoints for the document. Stops with no position are dropped.
    func waypoints() -> [PPWaypoint] {
        stops.enumerated().compactMap { index, stop in
            guard let coordinate = stop.coordinate else { return nil }
            return PPWaypoint(label: label(at: index), coordinate: coordinate)
        }
    }

    /// Loads the draft from the route on the map. An existing route opens on
    /// the stops form; nothing to edit opens on the search box. `startsAtRider`
    /// marks the Start as the rider's position and `destination` names the
    /// End (`RouteStartState`).
    func load(from route: PPRoute?, startsAtRider: Bool = false,
              destination: String? = nil) {
        guard let route, route.waypoints.count > 0 else {
            stops = [RouteStop(), RouteStop()]
            beachUse = Self.lastBeachUse
            avoidHills = Self.lastAvoidHills
            phase = Self.emptyPhase
            return
        }
        stops = route.waypoints.map { RouteStop(coordinate: $0.coordinate) }
        if stops.count == 1 { stops.append(RouteStop()) }
        stops[0].isCurrentLocation = startsAtRider
        // A single waypoint is a Start; the End appended for it has no place.
        if route.waypoints.count >= 2 { stops[stops.count - 1].name = destination }
        if !route.profile.isEmpty { profile = route.profile }
        beachUse = route.beachUse
        avoidHills = route.avoidHills
        phase = .stops
    }

    /// Accepts a searched destination: it becomes the End, the phone's fix
    /// (if any) becomes the Start, and the phase moves to the form. Writes
    /// the last stop rather than `stops[1]` so a draft with vias is handled.
    /// A nil name lets the row name the road under the destination. Where the
    /// flavor plans in place an empty Start becomes the rider's position,
    /// with or without a fix.
    func accept(destination: PPGeoPoint, named name: String?,
                start: PPGeoPoint?) {
        if stops.count < 2 { stops = [RouteStop(), RouteStop()] }
        place(at: stops.count - 1, coordinate: destination, named: name)
        if AppFlavor.current.searchFirst {
            if stops[0].coordinate == nil || stops[0].isCurrentLocation {
                stops[0].isCurrentLocation = true
                stops[0].name = nil
                if let start { stops[0].coordinate = start }
            }
        } else if let start, stops[0].coordinate == nil {
            stops[0].coordinate = start
            // From the phone, not the list: the row names the road under it.
            stops[0].name = nil
        }
        phase = .stops
    }
}

// MARK: - Sheet

struct RouteSheet: View {
    @ObservedObject var draft: RouteDraft

    /// The live route, for the status line and for whether Clear is offered.
    let route: PPRoute?
    let isPlanning: Bool

    /// Observed directly because a `.sheet` inherits none of the map screen's
    /// environment. See `DisplayUnits`.
    @ObservedObject private var display = DisplayUnits.shared
    /// Nil when no fix has arrived; "Current location" is then offered disabled.
    let currentLocation: PPGeoPoint?
    let profileNames: [String]
    /// The pack's graph has a beach; without one "Use beach:" is not shown.
    let beachAvailable: Bool
    /// The pack's graph has elevation; without it "Avoid hills" is not shown.
    let elevationAvailable: Bool
    /// The pack's tide table, or nil.
    let tide: PPTide?
    /// The pack joins stops with rhumb lines; there is no mode to pick.
    let straightLegs: Bool

    /// The beach controls need a beach in the graph and a flavor that rides it.
    private var showsBeach: Bool { beachAvailable && AppFlavor.current.showsBeach }
    private var showsHills: Bool { elevationAvailable && AppFlavor.current.showsHills }

    /// The phone sheet's height, so a caller can open it at full height.
    /// Nil leaves the choice to the sheet.
    var detent: Binding<PresentationDetent>? = nil

    /// Search callback, handed in so this view never sees `MapModel`.
    let search: (String) async -> [PPSearchResult]
    /// What the first phase's box opens on.
    let initialSearchText: String
    /// Reports a term that produced an accepted result. Only the first
    /// phase's box records; a stop's search sheet does not.
    let onSearched: (String) -> Void

    let onPick: (Int) -> Void
    /// Dismisses into tapping stops onto the end of the route; nil hides it.
    var onAddOnMap: (() -> Void)? = nil
    /// A search result was chosen. The sheet has already written the
    /// coordinate into the draft; the caller moves the camera.
    let onFrame: (PPSearchResult) -> Void
    let onSubmit: () -> Void
    /// Starts the ride on the planned route; nil hides Go Now.
    let onGoNow: (() -> Void)?

    /// The mode picker changed. The caller replans the live route's waypoints
    /// with the new profile, never the draft's. Not a submit: Cancel leaves a
    /// mode change standing.
    let onProfileChange: (String) -> Void
    /// The beach control changed; handled like `onProfileChange`.
    let onBeachChange: (PPBeachUse) -> Void
    /// The "Avoid hills" toggle changed; handled like `onProfileChange`.
    let onHillsChange: (Bool) -> Void
    /// What the route is colored by; the choice is offered with "Avoid hills".
    let routeColoring: RouteColoringChoice
    let onRouteColoringChange: (RouteColoringChoice) -> Void
    let onClear: () -> Void
    let onCancel: () -> Void
    /// True in the side panel of a flavor that does not plan in place: the
    /// confirm button reads Apply and the caller keeps the panel open after
    /// it, so Cancel reads Close.
    var appliesInPlace = false
    /// Map-key settings adjusted on the draft's profile; the chip shows when
    /// above zero.
    var adjustedCount = 0
    /// Opens the map key on its Adjusted rows; nil hides the chip.
    var onOpenPreferences: (() -> Void)? = nil
    /// The route on the map as a share-sheet payload, or nil when it cannot
    /// be shared. Nil hides the Share row.
    var shareRoute: (() -> SharePayload?)? = nil

    @ObservedObject private var windFeed = WindFeed.shared
    /// The tide card, presented over this sheet.
    @State private var tidesShown = false
    @State private var sharing: SharePayload?

    var body: some View {
        Group {
            switch draft.phase {
            case .search:
                searchPhase
            case .stops:
                stopsPhase
            }
        }
        // On the group, not per branch: a sheet has one presentation, and
        // detents applied inside one branch do not resize a sheet presented
        // on the other.
        .modifier(RouteSheetDetents(selection: detent))
        // Only a pack with a beach has anything for the wind to say here.
        .onAppear { if showsBeach { windFeed.refresh() } }
    }

    // MARK: - Phase one: search

    /// The search box, given the whole sheet. "Pick on Map" skips to the form.
    private var searchPhase: some View {
        NavigationStack {
            SearchView(
                prompt: "Where to?",
                initialText: initialSearchText,
                search: search,
                onChoose: { result in
                    draft.accept(destination: result.coordinate,
                                 named: result.title,
                                 start: currentLocation)
                    onFrame(result)
                },
                onSearched: onSearched)
                .toolBar("Search") {
                    Button("Cancel", action: onCancel)
                } trailing: {
                    Button("Pick on Map") { draft.phase = .stops }
                }
        }
    }

    // MARK: - Phase two: stops

    private var stopsPhase: some View {
        NavigationStack {
            Form {
                if let onGoNow, draft.startsAtRider,
                   route?.exists == true || isPlanning || draft.awaitsFix {
                    goNowSection(onGoNow)
                }
                Section {
                    ForEach(Array(draft.stops.enumerated()), id: \.element.id) {
                        index, stop in
                        stopRow(index: index, stop: stop)
                    }
                    // Borderless so each button takes its own taps; a Form row
                    // otherwise fires every button in it.
                    if let onAddOnMap {
                        Button(action: onAddOnMap) {
                            Label("Add Stops on Map", systemImage: "hand.tap")
                        }
                    }
                    HStack {
                        if AppFlavor.current.appendsStops {
                            Button {
                                draft.appendStop()
                            } label: {
                                Label("Add stop", systemImage: "plus.circle")
                            }
                            .buttonStyle(.borderless)
                        } else {
                            Button {
                                draft.addVia()
                            } label: {
                                Label("Add via", systemImage: "plus.circle")
                            }
                            .buttonStyle(.borderless)
                        }
                        Spacer()
                        Button {
                            draft.reverse()
                        } label: {
                            Label("Reverse", systemImage: "arrow.up.arrow.down")
                        }
                        .buttonStyle(.borderless)
                        .disabled(!draft.hasAnything)
                    }
                } header: {
                    Text("Stops")
                } footer: {
                    // A footer rather than its own section so it is above the
                    // fold at the medium detent.
                    VStack(alignment: .leading, spacing: 6) {
                        if let line = statusLine {
                            Text(line)
                        }
                        if let route, Self.showsProfile(route) {
                            Text(display.units.climbSummary(climb: route.climbMeters,
                                                            descent: route.descentMeters))
                            ElevationProfileChart(samples: route.elevationProfile,
                                                  units: display.units)
                        }
                    }
                }

                if let route, route.isStraight, !route.legs.isEmpty {
                    legsSection(route)
                }

                if !straightLegs || showsBeach || showsHills {
                    Section {
                        if !straightLegs {
                            Picker("Mode", selection: $draft.profile) {
                                ForEach(Self.offeredModes(profileNames), id: \.profile) { mode in
                                    Text(mode.title).tag(mode.profile)
                                }
                            }
                            .pickerStyle(.segmented)
                            // Inside the stops phase so it exists only while the
                            // control is on screen; `load(from:)` and `onAppear` also
                            // write `profile` and are not taps.
                            .onChange(of: draft.profile) { _, profile in
                                onProfileChange(profile)
                            }
                        }

                        // A menu rather than a segmented control: "Whenever
                        // Possible" truncates in a third of a phone's width.
                        if showsBeach {
                            Picker("Use beach", selection: $draft.beachUse) {
                                Text("Never").tag(PPBeachUse.never)
                                Text("To Save Time").tag(PPBeachUse.toSaveTime)
                                Text("Whenever Possible").tag(PPBeachUse.wheneverPossible)
                            }
                            .pickerStyle(.menu)
                            // Clear's `load(from: nil)` also writes `beachUse`,
                            // while the cleared route is still `model.route`.
                            .onChange(of: draft.beachUse) { _, beachUse in
                                guard draft.phase == .stops else { return }
                                onBeachChange(beachUse)
                            }
                        }

                        if showsHills {
                            Toggle("Avoid hills", isOn: $draft.avoidHills)
                                .onChange(of: draft.avoidHills) { _, avoidHills in
                                    guard draft.phase == .stops else { return }
                                    onHillsChange(avoidHills)
                                }
                            Picker("Color route by", selection: Binding(
                                get: { routeColoring },
                                set: { onRouteColoringChange($0) })) {
                                Text("Path type").tag(RouteColoringChoice.pathType)
                                Text("Slope").tag(RouteColoringChoice.slope)
                            }
                        }

                        if !straightLegs, adjustedCount > 0, let onOpenPreferences {
                            Button(action: onOpenPreferences) {
                                Label("Custom preferences (\(adjustedCount))",
                                      systemImage: "slider.horizontal.3")
                                    .font(.subheadline)
                            }
                            .buttonStyle(.bordered)
                            .buttonBorderShape(.capsule)
                            .controlSize(.small)
                        }
                    } footer: {
                        if showsBeach { beachFooter }
                    }
                }

                if let shareRoute, route?.exists == true {
                    Section {
                        Button {
                            sharing = shareRoute()
                        } label: {
                            Label("Share Route", systemImage: "square.and.arrow.up")
                        }
                    }
                }
            }
            .sheet(item: $sharing) { payload in
                ShareSheet(items: payload.items, subject: payload.subject)
            }
            .sheet(isPresented: $tidesShown) {
                if let tide {
                    TideCard(tide: tide, onClose: { tidesShown = false })
                        .chartDimmedSheet()
                }
            }
            // Clear is in the bar so it is reachable at the medium detent,
            // shown only when there is a route, and does not dismiss (clearing
            // is usually the first half of starting a different route).
            .toolBar("Route", leading: {
                Button(appliesInPlace ? "Close" : "Cancel", action: onCancel)
            }, showsSecondary: route?.exists == true, secondary: {
                Button(role: .destructive, action: onClear) {
                    Image(systemName: "trash")
                }
                .accessibilityLabel("Clear Route")
            }, trailing: {
                if isPlanning {
                    ProgressView()
                } else {
                    Button(appliesInPlace ? "Apply" : "OK", action: onSubmit)
                        .disabled(!draft.isRoutable)
                }
            })
        }
    }

    /// The full-width green Go Now button with the planned distance; a
    /// spinner while the draft is being planned, and "Waiting for location"
    /// while the Start is the rider's position and there is no fix.
    private func goNowSection(_ action: @escaping () -> Void) -> some View {
        Section {
            Button(action: action) {
                HStack(spacing: 8) {
                    if draft.awaitsFix {
                        Text("Waiting for location")
                    } else if isPlanning {
                        ProgressView().tint(.white)
                    } else {
                        Text("Go Now")
                        if let route, route.exists {
                            Text(display.units.distance(route.lengthMeters))
                                .fontWeight(.regular)
                        }
                    }
                }
                .font(.headline)
                .frame(maxWidth: .infinity, minHeight: 34)
            }
            .buttonStyle(.borderedProminent)
            .tint(.green)
            .controlSize(.large)
            .disabled(isPlanning || !draft.isRoutable)
            .accessibilityLabel(draft.awaitsFix ? "Waiting for location"
                                : isPlanning ? "Planning route" : "Go Now")
            .listRowInsets(EdgeInsets())
            .listRowBackground(Color.clear)
        }
    }

    /// One stop as a `LocationRow`, the same control the point editor uses,
    /// plus Remove for vias.
    private func stopRow(index: Int, stop: RouteStop) -> some View {
        LocationRow(
            title: draft.label(at: index),
            coordinate: stop.coordinate,
            chosenName: stop.isCurrentLocation ? "Current Location" : stop.name,
            currentLocation: currentLocation,
            // A menu outlives the tap that opened it; the draft checks the index.
            onUseCurrent: { fix in draft.useCurrentLocation(at: index, fix: fix) },
            onPickOnMap: { onPick(index) },
            onSearchResult: { result in
                guard draft.stops.indices.contains(index) else { return }
                draft.place(at: index, coordinate: result.coordinate, named: result.title)
                onFrame(result)
            }) {
                if draft.canRemove(at: index) {
                    Divider()
                    Button(role: .destructive) {
                        draft.remove(at: index)
                    } label: {
                        Label("Remove", systemImage: "trash")
                    }
                }
            }
    }

    /// The live route's legs, each with its course and distance.
    private func legsSection(_ route: PPRoute) -> some View {
        Section("Legs") {
            ForEach(Array(route.legs.enumerated()), id: \.offset) { index, leg in
                HStack {
                    Text("\(Self.waypointLabel(route, index)) → \(Self.waypointLabel(route, index + 1))")
                        .lineLimit(1)
                    Spacer()
                    Text(leg.isMeasured ? legCourseText(route, index, leg) : "—")
                        .monospacedDigit()
                    Text(display.units.distance(leg.distanceMeters))
                        .monospacedDigit()
                        .frame(minWidth: 64, alignment: .trailing)
                }
                .font(.subheadline)
            }
        }
    }

    /// A leg's course in the chosen reference, magnetic at the leg's start.
    private func legCourseText(_ route: PPRoute, _ index: Int, _ leg: PPRouteLeg) -> String {
        let start = route.waypoints.indices.contains(index)
            ? route.waypoints[index].coordinate : nil
        return display.courseText(leg.courseDegrees, at: start)
    }

    private static func waypointLabel(_ route: PPRoute, _ index: Int) -> String {
        route.waypoints.indices.contains(index) ? route.waypoints[index].label : "?"
    }

    /// Under "Use beach:": why the tide took the beach off the route, the
    /// verdict on the stretch the route rides, and the tide now. Tapping it
    /// opens the tide card.
    @ViewBuilder private var beachFooter: some View {
        let lines = beachLines
        if !lines.isEmpty {
            Button {
                if tide != nil { tidesShown = true }
            } label: {
                VStack(alignment: .leading, spacing: 4) {
                    ForEach(lines, id: \.self) { Text($0) }
                }
                .multilineTextAlignment(.leading)
            }
            .buttonStyle(.plain)
        }
    }

    private var beachLines: [String] {
        let now = TideClock.now
        let zone = TimeZone.current
        let locale = Locale.current
        let units = display.units
        var lines: [String] = []

        // Only for the route on the map, and only if it still has the setting
        // the control shows.
        if let route, route.isCalculated, route.beachUse == draft.beachUse,
           draft.beachUse != .never {
            if let dropped = route.droppedStretch,
               let reason = Self.dropReason(route.beachDropped) {
                lines.append(TideText.beachNotUsed(
                    reason, enterHeightMeters: dropped.enterHeightMeters,
                    passableFrom: dropped.passableFrom, coveredAt: dropped.coveredTime,
                    now: now, units: units, zone: zone, locale: locale))
            } else if let worst = Self.worstStretch(route.beachStretches) {
                lines.append(TideText.beachVerdict(
                    Self.stretchVerdict(worst.verdict), peakMeters: worst.peakMeters,
                    peakAt: worst.peakTime, hasTable: tide != nil,
                    now: now, units: units, zone: zone, locale: locale,
                    walking: route.profile == "foot"))
                lines.append(contentsOf: windLines(route.beachStretches, units: units))
            }
        }
        if let tide, let line = Self.tideNow(tide, walking: draft.profile == "foot",
                                             now: now, zone: zone, locale: locale) {
            lines.append(line)
        }
        return lines
    }

    /// The wind on the route's beach stretches at the time each is reached:
    /// the strongest headwind and tailwind worth naming, and the onshore
    /// warning when any stretch meets it. Empty without a forecast for them.
    private func windLines(_ stretches: [PPBeachStretch], units: DistanceUnits) -> [String] {
        guard let settings = windFeed.settings, let forecast = windFeed.forecast else { return [] }
        var winds: [WindText.BeachWind] = []
        var onshore = -Double.infinity
        for stretch in stretches where stretch.headingDegrees.isFinite {
            guard let sample = forecast.sample(at: stretch.enterTime) else { continue }
            winds.append(WindText.BeachWind(
                heading: stretch.headingDegrees,
                along: sample.tailwind(heading: stretch.headingDegrees),
                speed: sample.speedMetersPerSecond, gust: sample.gustMetersPerSecond,
                fromDegrees: sample.fromDegrees))
            let seaward = settings.seaward(heading: stretch.headingDegrees)
            if seaward.isFinite { onshore = max(onshore, sample.onshore(seaward: seaward)) }
        }
        var lines = WindText.beachRide(winds, warnAt: settings.alongWarnMetersPerSecond,
                                       units: units)
        if let warning = WindText.onshore(onshore, warnAt: settings.onshoreWarnMetersPerSecond) {
            lines.append(warning)
        }
        return lines
    }

    /// "High tide is 8:40 pm, the beach should be rideable until about 5:13 pm.", or the
    /// best-walking window for a walking route; nil past the table's end.
    private static func tideNow(_ tide: PPTide, walking: Bool, now: TimeInterval,
                                zone: TimeZone, locale: Locale) -> String? {
        guard now < tide.validUntil else { return nil }
        let walk = walking && tide.walkEasyBelowMeters.isFinite
        let below = walk ? tide.walkEasyBelowMeters : tide.rideableBelowMeters
        let beach = TideCard.beachLine(tide, now: now, below: below,
                                       activity: walk ? .walk : .ride,
                                       zone: zone, locale: locale)
        guard let next = tide.extremes(from: now, to: now + 86_400).first else { return beach + "." }
        return TideText.nextTide(isHigh: next.isHigh, time: next.time, beach: beach,
                                 now: now, zone: zone, locale: locale)
    }

    private static func dropReason(_ dropped: PPBeachDropped) -> TideText.BeachDrop? {
        switch dropped {
        case .high: return .high
        case .rising: return .rising
        case .noTable: return .noTable
        case .none: return nil
        @unknown default: return nil
        }
    }

    private static func stretchVerdict(_ verdict: PPBeachVerdict) -> TideText.StretchVerdict {
        switch verdict {
        case .good: return .good
        case .marginal, .poor: return .marginal
        default: return .unknown
        }
    }

    /// The stretch whose verdict most needs saying: unknown, then marginal,
    /// then the highest water.
    private static func worstStretch(_ stretches: [PPBeachStretch]) -> PPBeachStretch? {
        func rank(_ s: PPBeachStretch) -> Int {
            switch s.verdict {
            case .unknown: return 3
            case .poor: return 2
            case .marginal: return 1
            default: return 0
            }
        }
        return stretches.max { a, b in
            rank(a) != rank(b) ? rank(a) < rank(b) : a.peakMeters < b.peakMeters
        }
    }

    private var statusLine: String? {
        if currentLocation == nil && !draft.isRoutable && !straightLegs {
            return "No position yet — pick both ends on the map."
        }
        guard let route, route.exists, route.isStraight || !route.statusText.isEmpty
        else { return nil }
        return Self.statusText(route, units: display.units)
    }

    /// The planner's status line in the rider's units. The core's line
    /// ("bicycle: 11.1 km, 45 min" plus any warnings) is metric and shared
    /// with every shell, so the head is rebuilt here from the route's own
    /// numbers and only the tail after " min" is kept, less its metric climb,
    /// which the footer shows in the rider's units. A line with no " min"
    /// is not a plan and is passed through untouched.
    static func statusText(_ route: PPRoute,
                                   units: DistanceUnits) -> String {
        if route.isStraight {
            let legs = route.legs.count
            guard legs > 0 else { return "Add another stop to make a leg." }
            return "\(legs) \(legs == 1 ? "leg" : "legs"), \(units.distance(route.lengthMeters))"
        }
        let text = route.statusText
        guard route.isCalculated,
              let minutes = text.range(of: " min") else { return text }
        let what = Self.modeName(route.profile)
        var head = "\(what): \(units.distance(route.lengthMeters)), "
            + String(format: "%.0f min", route.seconds / 60.0)
        if route.beachMeters > 0 {
            head += ", " + TideText.beachShare(route.beachMeters, units: units)
        }
        return head + DistanceUnits.withoutMetricClimb(String(text[minutes.upperBound...]))
    }

    /// The climb and the profile are shown for a road-following route on a
    /// graph with elevation; a flat pack shows nothing rather than a flat line.
    private static func showsProfile(_ route: PPRoute) -> Bool {
        route.isCalculated && route.hasElevation && route.elevationProfile.count >= 2
    }

    /// The status line's name for a profile: "Walking" and "Cycling" for the
    /// two modes with a control, otherwise the rule file's own name.
    static func modeName(_ profile: String) -> String {
        switch profile {
        case "": return "roads"
        case "foot": return "Walking"
        case "bicycle": return "Cycling"
        default: return profile
        }
    }

    /// The modes with a control, filtered by what the rule file defines.
    private static func offeredModes(_ names: [String]) -> [(profile: String, title: String)] {
        let known = [(profile: "foot", title: "Walk"), (profile: "bicycle", title: "Cycle")]
        let offered = known.filter { names.isEmpty || names.contains($0.profile) }
        return offered.isEmpty ? known : offered
    }
}

/// Medium and large, bound to the caller's selection when it has one.
private struct RouteSheetDetents: ViewModifier {
    let selection: Binding<PresentationDetent>?

    func body(content: Content) -> some View {
        if let selection {
            content.presentationDetents([.medium, .large], selection: selection)
        } else {
            content.presentationDetents([.medium, .large])
        }
    }
}

// MARK: - Elevation profile

/// The route's elevation against distance, in the rider's units. The y range
/// is at least `minimumSpanMeters` so a gentle route does not fill the chart
/// like a mountain.
struct ElevationProfileChart: View {
    let samples: [PPElevationSample]
    let units: DistanceUnits

    private static let minimumSpanMeters = 30.0

    var body: some View {
        let low = samples.map(\.elevationMeters).min() ?? 0
        let high = samples.map(\.elevationMeters).max() ?? 0
        let pad = max(0, Self.minimumSpanMeters - (high - low)) / 2
        let floor = units.heightUnits(low - pad)
        let ceiling = units.heightUnits(high + pad)
        Chart(samples.indices, id: \.self) { i in
            let s = samples[i]
            AreaMark(x: .value("Distance", units.longUnits(s.alongMeters)),
                     yStart: .value("Floor", floor),
                     yEnd: .value("Elevation", units.heightUnits(s.elevationMeters)))
                .foregroundStyle(Color.accentColor.opacity(0.2))
            LineMark(x: .value("Distance", units.longUnits(s.alongMeters)),
                     y: .value("Elevation", units.heightUnits(s.elevationMeters)))
                .foregroundStyle(Color.accentColor)
        }
        .chartXScale(domain: 0...max(units.longUnits(samples.last?.alongMeters ?? 0), 0.01))
        .chartYScale(domain: floor...ceiling)
        .chartXAxis { AxisMarks(values: .automatic(desiredCount: 4)) }
        .chartYAxis { AxisMarks(position: .leading, values: .automatic(desiredCount: 3)) }
        .frame(height: 72)
        .accessibilityLabel("Elevation profile")
    }
}

// MARK: - Location text (shared by route stops and points)

/// How a place is described in words. A row shows the nearest rideable road
/// ("Flyaway Drive", or "cycleway" when unnamed) because that is what a rider
/// can check; the coordinate is the fallback when no road is near. The
/// wording lives here rather than in C++ so the row and the button can share it.
enum LocationText {
    static func describe(_ coordinate: PPGeoPoint?,
                         place: PPPlace? = nil,
                         chosen: String? = nil) -> String {
        // The most specific known fact wins: a chosen name over the road. A
        // Start at the rider's position is named before it has a fix.
        if let chosen, !chosen.isEmpty { return chosen }
        guard let coordinate else { return "Not set" }
        if let place, place.isUsable { return place.name }
        return String(format: "%.5f, %.5f", coordinate.latitude,
                      coordinate.longitude)
    }

    /// The pick button's label. Nil `place` is "no answer yet" and reads as
    /// the plain confirmation. A snap outranks the road: the button names the
    /// feature whose coordinate it is about to store.
    static func useButton(_ place: PPPlace?,
                          snap: PPSnapTarget? = nil) -> String {
        if let snap { return "Use \(snap.name)" }
        guard let place else { return "Use this point" }
        return place.isUsable ? "Use \(place.name)" : "No usable path"
    }
}

/// A place and the ways to set it: Search, Current location, Pick on map.
/// One control for both a route stop and a point. "Current location" is
/// offered disabled when there is no fix rather than hidden.
struct LocationRow<Extra: View>: View {
    /// Coordinate-to-road lookup, from the environment so the route sheet and
    /// point editor need not thread it through their initialisers. The
    /// default answers nil and the row falls back to the numbers.
    @Environment(\.describePlace) private var describePlace

    /// Search, from the environment for the same reason. The default finds
    /// nothing.
    @Environment(\.searchPlaces) private var searchPlaces

    /// Result of the lookup. Numbers are shown until it returns.
    @State private var place: PPPlace?

    /// The search sheet is up. A sheet over a sheet, so the draft need not
    /// survive a dismissal.
    @State private var searching = false

    let title: String
    let coordinate: PPGeoPoint?
    /// The name the rider chose, or nil. Non-nil replaces the road lookup.
    let chosenName: String?
    /// The last fix, or nil.
    let currentLocation: PPGeoPoint?
    /// Handed the fix, so a caller cannot act on a stale capture.
    let onUseCurrent: (PPGeoPoint) -> Void
    let onPickOnMap: () -> Void
    /// A place was found by name. Nil hides the Search item.
    let onSearchResult: ((PPSearchResult) -> Void)?
    /// Caller-specific menu items (the route's Remove).
    @ViewBuilder let extraItems: () -> Extra

    var body: some View {
        HStack {
            VStack(alignment: .leading, spacing: 2) {
                Text(title).font(.subheadline)
                Text(LocationText.describe(coordinate, place: place,
                                           chosen: chosenName))
                    .font(.caption)
                    .monospacedDigit()
                    .foregroundStyle(coordinate == nil ? .secondary : .primary)
            }
            Spacer()
            Menu {
                // Search first: the shortest question when the rider knows
                // the name.
                if onSearchResult != nil {
                    Button {
                        searching = true
                    } label: {
                        Label("Search", systemImage: "magnifyingglass")
                    }
                }

                Button {
                    if let currentLocation { onUseCurrent(currentLocation) }
                } label: {
                    Label("Current location", systemImage: "location")
                }
                .disabled(currentLocation == nil)

                Button(action: onPickOnMap) {
                    Label("Pick on map", systemImage: "mappin.and.ellipse")
                }

                extraItems()
            } label: {
                Image(systemName: "ellipsis.circle").font(.title3)
            }
        }
        .padding(.vertical, 2)
        // Keyed on the coordinate so the lookup reruns when the place
        // changes and not when the sheet merely redraws.
        .task(id: PlaceKey(coordinate)) {
            // A row with a chosen name skips the lookup; the answer would not
            // be shown and the hop may load the road graph.
            guard let coordinate, chosenName == nil else {
                place = nil
                return
            }
            place = await describePlace(coordinate)
        }
        .sheet(isPresented: $searching) {
            NavigationStack {
                SearchView(
                    prompt: title,
                    search: searchPlaces,
                    onChoose: { result in
                        searching = false
                        onSearchResult?(result)
                    })
                    .navigationTitle(title)
                    .navigationBarTitleDisplayMode(.inline)
                    .toolbar {
                        ToolbarItem(placement: .cancellationAction) {
                            Button("Cancel") { searching = false }
                        }
                    }
            }
            // `searchPlaces` was read in this view and captured, so nothing
            // needs to cross the sheet's environment boundary.
            .presentationDetents([.large])
            .chartDimmedSheet()
        }
    }
}

/// A coordinate as something `.task(id:)` can compare. `PPGeoPoint` is a C
/// struct and not `Equatable`. Six decimals is about a tenth of a metre.
private struct PlaceKey: Equatable {
    let lat: Int64
    let lon: Int64

    init(_ coordinate: PPGeoPoint?) {
        lat = Int64(((coordinate?.latitude ?? 0) * 1e6).rounded())
        lon = Int64(((coordinate?.longitude ?? 0) * 1e6).rounded())
    }
}

/// Environment key for the place namer. See `LocationRow.describePlace`.
private struct DescribePlaceKey: EnvironmentKey {
    static let defaultValue: (PPGeoPoint) async -> PPPlace? = { _ in nil }
}

extension EnvironmentValues {
    var describePlace: (PPGeoPoint) async -> PPPlace? {
        get { self[DescribePlaceKey.self] }
        set { self[DescribePlaceKey.self] = newValue }
    }
}

/// Environment key for search. See `LocationRow.searchPlaces`.
private struct SearchPlacesKey: EnvironmentKey {
    static let defaultValue: (String) async -> [PPSearchResult] = { _ in [] }
}

extension EnvironmentValues {
    var searchPlaces: (String) async -> [PPSearchResult] {
        get { self[SearchPlacesKey.self] }
        set { self[SearchPlacesKey.self] = newValue }
    }
}

extension LocationRow where Extra == EmptyView {
    init(title: String,
         coordinate: PPGeoPoint?,
         chosenName: String? = nil,
         currentLocation: PPGeoPoint?,
         onUseCurrent: @escaping (PPGeoPoint) -> Void,
         onPickOnMap: @escaping () -> Void,
         onSearchResult: ((PPSearchResult) -> Void)? = nil) {
        self.init(title: title, coordinate: coordinate, chosenName: chosenName,
                  currentLocation: currentLocation, onUseCurrent: onUseCurrent,
                  onPickOnMap: onPickOnMap, onSearchResult: onSearchResult,
                  extraItems: { EmptyView() })
    }
}

// MARK: - Tap pick

/// A route pick made by tapping the map instead of centring a crosshair.
enum TapPick: Equatable {
    /// The next tap fills this draft row and returns to the sheet.
    case stop(Int)
    /// Each tap adds a stop to the end of the route until Done. Holds what
    /// Cancel puts back: the route on the map and the draft's stops.
    case append(route: PPRoute?, stops: [RouteStop])
}

/// The banner and buttons over the map while a `TapPick` runs. The map keeps
/// its gestures; a tap places.
struct TapPickOverlay: View {
    let title: String
    /// The route as tapped so far, for the readout; nil for a single stop.
    let summary: String?
    let topMargin: CGFloat
    let bottomMargin: CGFloat
    /// Nil hides Undo and Done, which a single-stop pick does not have.
    let onUndo: (() -> Void)?
    let canUndo: Bool
    let onDone: (() -> Void)?
    let onCancel: () -> Void

    var body: some View {
        VStack {
            VStack(spacing: 2) {
                Text(title).font(.subheadline)
                if let summary { Text(summary).font(.caption).foregroundStyle(.secondary) }
            }
            .padding(.horizontal, 14)
            .padding(.vertical, 8)
            .background(.thinMaterial, in: Capsule())
            .padding(.top, topMargin)
            Spacer()
            HStack(spacing: 12) {
                Button("Cancel", action: onCancel)
                    .buttonStyle(.bordered)
                if let onUndo {
                    Button(action: onUndo) {
                        Label("Undo", systemImage: "arrow.uturn.backward")
                    }
                    .buttonStyle(.bordered)
                    .disabled(!canUndo)
                }
                if let onDone {
                    Button("Done", action: onDone)
                        .buttonStyle(.borderedProminent)
                }
            }
            .padding(.bottom, bottomMargin)
        }
    }
}

// MARK: - Pick on map

/// The picking state: a crosshair pinned at the screen centre while the map
/// moves under it, and two buttons. Knows only which row it is filling. The
/// pick is whatever is under the centre pixel, which `PPViewport` answers
/// exactly.
struct PickOverlay: View {
    let title: String
    let coordinate: PPGeoPoint?
    /// What is under the crosshair, or nil until the first answer.
    let place: PPPlace?
    /// The feature the pick has snapped to, or nil. Non-nil means
    /// `coordinate` is that feature's position, not the centre pixel's.
    let snap: PPSnapTarget?
    /// Safe-area margins, handed down from `MapScreen`.
    let topMargin: CGFloat
    let bottomMargin: CGFloat
    let onConfirm: () -> Void
    let onCancel: () -> Void

    var body: some View {
        ZStack {
            crosshair
            VStack {
                Text(title)
                    .font(.subheadline)
                    .padding(.horizontal, 14)
                    .padding(.vertical, 8)
                    .background(.thinMaterial, in: Capsule())
                    .padding(.top, topMargin)
                Spacer()
                HStack(spacing: 12) {
                    Button("Cancel", action: onCancel)
                        .buttonStyle(.bordered)
                    Button(action: onConfirm) {
                        Text(readout)
                    }
                    .buttonStyle(.borderedProminent)
                }
                .padding(.bottom, bottomMargin)
            }
        }
    }

    /// The confirm button's label. "No usable path" is a label, not a block:
    /// the button stays enabled.
    private var readout: String {
        guard coordinate != nil else { return "Use this point" }
        return LocationText.useButton(place, snap: snap)
    }

    /// Drawn in SwiftUI rather than by the map because it belongs to the
    /// screen centre regardless of the preview transform. The ring grows and
    /// takes the accent colour when snapped; a fill alone was invisible
    /// against a pale chart. It never moves to the feature, since the
    /// crosshair is pinned by construction.
    private var crosshair: some View {
        ZStack {
            Circle()
                .strokeBorder(isSnapped ? Color.accentColor : .white, lineWidth: 3)
                .background(Circle().strokeBorder(.black.opacity(0.6), lineWidth: 1))
                .frame(width: isSnapped ? 34 : 26, height: isSnapped ? 34 : 26)
            Rectangle().fill(.white).frame(width: 1.5, height: 44)
            Rectangle().fill(.white).frame(width: 44, height: 1.5)
            if isSnapped {
                Circle()
                    .fill(Color.accentColor)
                    .frame(width: 10, height: 10)
                    .transition(.scale.combined(with: .opacity))
            }
        }
        .animation(.easeOut(duration: 0.12), value: isSnapped)
        .shadow(color: .black.opacity(0.5), radius: 2)
        .allowsHitTesting(false)
    }

    private var isSnapped: Bool { snap != nil }
}
