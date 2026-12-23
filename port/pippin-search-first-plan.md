<!-- SPDX-License-Identifier: LGPL-3.0-or-later
     Copyright (C) 2026 Chris Bailey
     Part of Peregrine, a cross-platform port of FalconView(tm).
     See COPYING.LESSER and NOTICE.md for the full licensing picture. -->

# Pippin search-first route flow plan (SF)

New riders did not find the Route button and so never made a route. This plan replaces it
with the Apple Maps / Google Maps flow: a search box at the top of the map, a route card
with a Go Now button, and a route chip in the search box's place while a route exists.
Status: planned 2026-12-21, decisions settled with Chris the same day. SF1–SF3 done 2026-12-21, SF4–SF5 2026-12-22 (simulator-checked), SF6 2026-12-22 (iPad simulator and Mac).

## 1. Where things stand

- `MapScreen.controls` has a bottom-left Route `CircleButton` that loads the live route into
  `RouteDraft` and opens `RouteSheet`. The sheet has two phases: `.search` (`SearchView`,
  Cancel, Pick on Map) and `.stops` (stop rows, mode, beach, hills, legs, Clear, OK).
- The route is planned only on OK (`MapModel.setRoute`). The draft never reaches the
  document before then. The iPad tool card (`usesToolCard`) already applies in place.
- `RouteDraft.accept(destination:named:start:)` writes the current fix's coordinate into the
  Start stop. The route document (`current.fvrte`, `fv_route_doc`) holds coordinates only.
- `MapModel.arrivedRide` marks a reached destination: background GPS stops and the route
  stays on the map. GPS mode stays on.
- The search box opens on `lastSearchText`.
- The compass sits top right in GPS mode or when the chart is turned.

## 2. Decisions

| Id | Decision |
|---|---|
| SF-D1 | Top slot, one of three: **search box** (no route, GPS off; empty, magnifying glass), **route chip** (route exists, GPS off: destination, distance, ✕), **ride bar** (GPS mode, unchanged). |
| SF-D2 | The Route button is removed. New routes come only from search (or Pick on Map from the search sheet, or long-press directions); the chip opens the route card for editing; ✕ on the chip deletes the route. |
| SF-D3 | Tapping the search box opens today's search sheet at full height, keyboard up, empty text. Cancel returns to the box; Pick on Map goes to the route form. |
| SF-D4 | Choosing a place plans the route at once and draws it behind the card, as the iPad panel does. The card shows a full-width green **Go Now · distance** button. Go Now: keep the route, close the card, GPS mode on. OK: keep the route, close the card (chip shows). Cancel: remove a new route or restore the route being edited, keep the map centred on the searched place. |
| SF-D5 | **Current Location is symbolic.** A start chosen as Current Location is stored as "the rider's position", not a coordinate. It is drawn from the fix at planning time and re-planned from the fix when the ride starts (Go Now or the GPS button). |
| SF-D6 | The GPS button wears a steady green ring while a planned route has not been started: it pulses a few times when the route is set, then holds until GPS mode starts. Green is not the only cue: Go Now is labelled, the ring is checked against the dusk and night palettes. |
| SF-D7 | Arrival shows an "Arrived" banner with a chime (`AlertTone`), then clears the route; the top slot returns to the search box. |
| SF-D8 | Osprey keeps the Route button: the flow is a per-flavor switch (`AppFlavor`), on for Pippin only. |
| SF-D9 | iPad: search box and chip at the top of the side-panel column, not floating over the map. |
| SF-D10 | Fixed start: when the start is changed from Current Location to a place, there is no Go Now and no ring; the GPS button follows the rider along the route as today. |
| SF-D11 | Resume: a ride left mid-route (GPS off, route kept) counts as started. No ring; turning GPS back on resumes guidance without re-planning from the fix. The RR off-route detour covers a rider who has wandered. |
| SF-D12 | After arrival GPS mode stays on and keeps following; only the route is cleared. |
| SF-D13 | The symbolic start is a Pippin-side flag beside `current.fvrte`; the shared `fv_route_doc` format, which Peregrine desktop and the Linux shell also read, is unchanged. |
| SF-D14 | Sharing is unchanged: the payload carries the start and end coordinates as today. Sharing is an explicit user step. |
| SF-D15 | No fix: a Current Location route shows "Waiting for location" in place of Go Now and plans when the first fix arrives. |
| SF-D16 | Recent searches are listed under the empty search box. |

## 4. Steps

Each step ships on its own and is checked in the simulator before the next.

- **SF1 Plan on choose, Go Now.** `RouteSheet` phone sheet applies in place: choosing a
  place calls `setRoute`; Cancel restores the route held when the sheet opened (or clears);
  green full-width Go Now with the planned distance, disabled with "Waiting for location"
  and no fix. Go Now closes the sheet and calls `setGpsMode(true)`.
  *As built:* `RouteSession` (`Pippin/RouteSession.swift`, test `pippin_route_session`)
  holds the route the tool opened on and the stops last planned; Cancel is judged against
  the last plan, so a plan in flight is still undone. `MapScreen` opens a session at the
  Route button, directions and a received route, plans on any change to the complete draft's
  stops, and ends it on OK, Cancel, Go Now or a swipe-down (which keeps the map as it is).
  Gated by `AppFlavor.searchFirst` (Pippin only). The "waiting for location" label is left
  to SF2: without a fix the Start is empty, the draft is not routable, and Go Now is not
  shown. Reopening a route loses the destination's search name (`RouteDraft.load` keeps
  coordinates only); SF3's chip needs that name kept.
- **SF2 Symbolic Current Location.** `RouteStop` gains a current-location kind; the stop row
  reads "Current Location"; the flag is persisted (SF-D13); `setGpsMode(true)` on an
  unstarted symbolic route replaces the start with the fix and re-plans before guidance
  starts. Unit-test the replan-on-start rule in `MapModel` terms where it can be isolated.
  *As built (8bf25a1f):* `RouteStop.isCurrentLocation` (row reads "Current Location"). A
  searched destination makes an empty Start the rider's position; without a fix the card
  shows a disabled "Waiting for location" and the Start fills and plans at the first fix
  (later fixes do not replan the open draft). `RouteStartState` (`Pippin/RouteStart.swift`,
  kind current_location|fixed + started) lives in sidecar `current.fvrte.start.json` beside
  the route document; missing or unreadable = fixed and started, Osprey never writes it.
  `MapModel.setGpsMode(true)` on an unstarted rider-start route replaces waypoint 0 with the
  fix and replans with the route's own options (or at the first fix), then marks it started;
  resume and fixed starts never replan; a symbolic route planned with GPS mode already on
  begins at once. Editing a started rider-start route makes it unstarted again (replans from
  the fix); dragging the Start makes it fixed; received/imported routes are fixed. Test
  `pippin_route_start`; pippin tests 22/22 on macOS. Simulator 2026-12-21: Start -> Current
  location replanned from the fix, sidecar {"start":"current_location","started":false};
  after moving the simulated fix, Go Now moved waypoint 0 to it and the sidecar read started
  true. Open: the row's "Current location" menu item stays disabled without a fix
  (`LocationRow` is shared with the point editor); tap-pick Cancel restores the route but
  not its start state.
- **SF3 Top slot.** Search box and route chip in `MapScreen.controls`, the Route button
  removed, compass moved below the slot, long-press directions and opened `.fvrte` files
  land in the same card. Tapping the chip opens the card in `.stops`.
  *As built (6e60b753):* `Pippin/TopSlot.swift` holds the pure rules (`TopSlot.current`
  -> empty/searchBox/routeChip/rideBar, `showsRouteButton`, `compassClearsSlot`,
  `chipTitle`; test `pippin_top_slot`). `MapSearchBox` and `RouteChip` (private in
  MapScreen) head `controls` on the phone layout of the search-first flavor; iPad/Mac and
  Osprey keep the Route button (SF6/SF7). The box opens the sheet at the large detent,
  empty, keyboard up; choosing a place or Pick on Map drops it to medium. The chip shows
  destination and distance; its X deletes at once via `clearRoute`, no confirmation. The
  destination name is the optional `destination` in the `.start.json` sidecar (old
  two-field files decode), restored by `RouteDraft.load(..., destination:)`; a dragged End
  drops it, a dragged Start keeps it. Chip tap, Route button and imported `.fvrte` open the
  card through `openRouteCard()`; long-press directions opens at medium. Not checked: styling
  (simulator screenshots black), long-name chip, dusk/night palettes. Open: recent searches
  under the empty box (SF-D16) belongs to no step.
- **SF4 GPS ring.** The unstarted-route state (`MapModel`), the pulse-then-hold ring on the
  GPS `CircleButton`, palette check.
  *As built (6eef4c42):* `Pippin/StartRing.swift` holds the pure rules (`StartRing.isShown`:
  search-first, route exists, awaits the ride, GPS off; `StartRingPulse`: a run owed by a
  plan from the route card plays once the button is uncovered and the planner idle; test
  `pippin_start_ring`). `MapModel.startRingShown`; `CircleButton` takes an optional
  `ButtonRing` (green with a background-colored casing, three pulses then steady, VoiceOver
  value "Route ready to start"). No pulse for a restored route or under Reduce Motion; no
  ring for a fixed start, a resumed ride or Osprey. Changing mode, beach or hills on a route
  already on the map does not pulse. Full suite on main 2026-12-22: 100% of 3737 passed.
  Simulator (iPhone 17 Pro, iOS 27.0) 2026-12-22: ring seen in light and dark; a route
  restored at launch holds steady; a searched route pulses three times once OK closes the
  card (checked frame by frame in a recording), then holds; the ring goes when GPS mode
  starts; VoiceOver value seen. Light and dark stood in for SF-D6's dusk/night check: only
  Osprey has those chart palettes and it never shows the ring. Not checked on screen:
  Reduce Motion, iPad. Open, belonging to no step: recent searches (SF-D16). Go Now
  is hidden for a fixed start (the other half of SF-D10) since fd96c31b.
- **SF5 Arrival.** Banner, chime, route cleared after the banner; `arrivedRide` keeps its
  background-GPS rule.
  *As built (547f5cfc):* `Pippin/Arrival.swift` holds the pure rules (`ArrivalBanner`, the
  `Arrival` event/action state machine; test `pippin_arrival`). In the foreground "Arrived" and
  the destination name replace the turn banner for 6 s, then the route and its sidecar are
  cleared; leaving GPS mode or the screen ends the banner and clears at once. Arriving off
  screen clears at once and the banner waits for the app to come forward; the receiver keeps
  running while the clear is in flight. A pending clear is dropped when a route change is
  requested, not when it lands, so it cannot delete the new route. GPS mode stays on,
  `arrivedRide` survives the clear, Osprey unchanged. The chime is the existing `TurnAlerts`
  one, unchanged. Full suite on main 2026-12-22: 100% of 3738 passed. Simulator (iPhone 17
  Pro, iOS 27.0) 2026-12-22, 132 m simulated ride: foreground arrival showed "Arrived / Night
  Heron Park" for about 6 s, then `current.fvrte` and its sidecar were gone, GPS mode on;
  arrival with Settings in front posted the "Arrived" notification, cleared both files while in
  the background, and showed the banner for about 6 s on reopening; leaving GPS mode during
  the banner cleared the route at once and the search box returned. Not checked: VoiceOver
  announcement, a recording in progress at arrival, long destination names, a real phone when
  locked, iPad.
  *Fixed (9823e4b6):* Go Now from Atlanta on a Kiawah route said Arrived and cleared the
  route. `nav::Guidance` treats a rider as on route during the 5 s off-route hold, and the
  route's end is the nearest point to anyone beyond it. Arrival now needs the rider within
  the off-route distance; turns and the banner wait until the rider has first been on the
  line. Distance to go and arrival show dashes in the same cases (fd96c31b:
  `GuidanceState::progress_known`, `PPTrip.offRoute`).
- **SF6 iPad and Mac** (SF-D9).
  *As built (4ceeceaf, 9ede752b):* the search box or route chip heads the tool card's column
  at card width; an open route card takes its place, pin info and map key sit below it, and
  it is hidden while a pin is edited. The compass stays top right. Pippin's side-panel route
  card has Cancel/OK and OK closes it; Osprey keeps its Route button and Close/Apply. The
  GPS button with a complete draft in the open card is Go Now; with an incomplete one it
  only turns GPS mode on and the card stays. Arrival closes a card that only lists the
  arrived route; a card with edits in progress keeps them. A ride start waits for a route
  change still in flight. On search the card has a fixed 440 pt height (the measured height
  is the results list's alone), the search field asks for focus again after 150 ms (the
  first request is dropped in the card), and the card's maximum height allows for its
  collapse strip. On the Mac, Catalyst shows the card's Cancel/trash/OK (and search's
  Cancel/Pick on Map) in the window title bar, not in the card; left as is. Full suite on
  macOS 3740/3740; Pippin simulator, Osprey simulator and Mac Catalyst builds succeed. Not
  checked: a physical iPad, a narrow (split view) iPad window, Osprey's open route card on
  iPad (only its Route button was seen on screen).
- **SF7 Osprey** (SF-D8).
