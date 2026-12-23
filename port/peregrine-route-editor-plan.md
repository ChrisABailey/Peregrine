<!-- SPDX-License-Identifier: LGPL-3.0-or-later
     Copyright (C) 2026 Chris Bailey
     Part of Peregrine, a cross-platform port of FalconView(tm).
     See COPYING.LESSER and NOTICE.md for the full licensing picture. -->

# Peregrine route editor like Pippin's (RE)

**Status: APPROVED, 2026-12-11.** Asked for and decided by Chris 2026-12-11 (RE-D2 window and toolbar
button, RE-D6 packs take the current weights, RE-D5 pause fallback).

## Goal

Editing a route in Peregrine works the way it does in Pippin:

1. a **route key** (legend) where the user tunes the routing weights, as Pippin's map key does (RW);
2. **color by slope** and **color by path type** (the routing preferences), chosen from the route
   editor, not only from the route's Properties;
3. on a route that **follows roads**, dragging a waypoint **replans live** while the pointer moves.

## Starting point

- `RouteOverlay` (`port/RouteKit/fv_route_overlay.*`) already draws `RouteColoring` kPlain/kSlope/kPathType
  (slope ramp, `kTierColors` by legend tier). In Peregrine the choice is reachable only as the
  "Color route by" property in the route's Properties.
- RW1–RW5 (`port/route-weights-key-plan.md`): `fv_route_legend` prices legend rows, gives tier words,
  sentences and the slider stop↔value facade; `ApplyOverrides` applies per-profile adjustments to a
  copy of the rules. The key rows themselves are built in Pippin's `PPMap.mm` legend loop, and the sheet,
  persistence (`RouteStore`, per-profile `key_locks`) and the re-plan notice are Pippin-only. Peregrine
  has no key.
- Dragging: `RouteEditSession::DragTo` → `MoveTo` → `SetWaypoints`, which drops the plan. After a drag
  a followed route is uncalculated until Follow Roads is run again. `RoutePlanner` plans
  synchronously; the router has no contraction hierarchies, so a query costs a Dijkstra/A* over the graph.

## Decisions

| Id | Topic | Proposal |
|---|---|---|
| RE-D1 | One key, two shells | The code that builds the key's rows (specimens priced with `CostOfTags`, tiers, sentences, which setting each row adjusts) moves from `PPMap.mm` into C++ shared by Pippin and Peregrine (`port/Routing` or `port/RouteKit`). Pippin switches to it with identical output. Two shells must not grow two answers, as with the waypoint gestures. |
| RE-D2 | Where the key lives in Peregrine | A floating **Route Key** window (Chris, 2026-12-11), shown and hidden by a new button in the route editor toolbar, for the current route overlay, with Pippin's layout: road types (class weights, tier slider) and lanes/routes/surfaces (modifiers, Much better…Much worse slider), accordion sections, default mark, adjusted dot, Reset all. A colour swatch per row matches the route's halo when coloring is Path type; the slope ramp is shown when coloring is Slope. |
| RE-D3 | Adjustments | Per profile, in Peregrine's user settings (`routing.adjustments.<profile>`, the same stop values Pippin stores). A change applies to the next Follow Roads and replans every route on screen that follows roads with that profile (RW5 semantics, without Pippin's ghosted old line in v1). Peregrine's and Pippin's adjustments are separate. |
| RE-D4 | Color by | A "Color by: Plain · Slope · Path type" control at the top of the Route Key window sets the current route's `route_coloring`; the property stays in Properties too. Slope with a graph without heights is disabled with the reason, as Pippin hides it. |
| RE-D5 | Live drag | While a waypoint of a route that follows roads is dragged, only the legs touching it (previous→dragged, dragged→next) are replanned; the other legs keep their road geometry. Queries run on a worker, latest wins: at most one in flight; when it returns, if the pointer has moved, the next starts from the newest position, and a result for a stale position is dropped. Until a leg's result arrives it is drawn as a ghost straight line. Release commits the final position's legs (one undo entry for the drag, as today); Escape restores the position and the previous plan. A route that does not follow roads drags as today. If RE3's bench misses the target (≤100 ms for a 10 km leg) on large graphs, the replan runs when the pointer pauses (~150 ms) instead of on every move (Chris, 2026-12-11). |
| RE-D6 | Weights in packs | **A pack takes the weights in use when it is built** (Chris, 2026-12-11; PB-D24, the pack is what Peregrine shows). The builder's build-time snapshot applies the current per-profile adjustments (`ApplyOverrides`) to the job's rules file and writes the result as the pack's `route-weights.json`; the `.ppjob` keeps naming the rules file, not the adjustments. Untouched adjustments leave the rules byte-identical. |

## Steps

| Step | What | Done when |
|---|---|---|
| RE1 | **DONE 2026-12-11 (b87b1ba9).** **Shared key model** (RE-D1): extract the key-row builder from `PPMap.mm` into C++ with the RW facade; Pippin uses it. | gtests: rows, tiers and sentences for the Kiawah and Atlanta keys equal what Pippin listed before (recorded); `fv_pippin_test` unchanged; simulator: the key sheet looks the same. |
| RE2 | **DONE 2026-12-13 (3b15c982).** **DeskKit route key** (RE-D2–RE-D4): `RouteKeyModel` over RE1 for the current route's profile, adjustments in user settings, replan of following routes on change, color-by; additive DeskHost accessors. | gtests: an adjustment persists per profile and reaches `ApplyOverrides`; changing it replans a following route and leaves a straight one alone; Reset all clears it; color-by round-trips to `route_coloring`; Slope disabled without heights. |
| RE3 | **DONE 2026-12-13 (5e760bdc).** **Live drag replan** (RE-D5): leg-level planning in `RoutePlanner` (splice two legs into a calculated route), worker with latest-wins in `RouteEditSession`, ghost legs, Escape restores the plan. | gtests: a drag ending at P gives the same route as a full replan with the waypoint at P; a stale result is discarded; Escape restores waypoints and plan; one undo entry; a non-following route unchanged. Bench: leg replan time on the Atlanta graph recorded (target ≤100 ms for a 10 km leg on this Mac). |
| RE4 | **DONE 2026-12-13 (c114ee42); hand check on the Mac pending.** **Peregrine UI**: Route Key floating window and its route editor toolbar button, color-by control, live drag driven from `DeskHost::Tick`; LX-RE brief in `port/linux-plan.md`. | mac: tune a weight and the route on screen replans; switch coloring; drag a waypoint on a Kiawah route and watch the route follow. |

| RE5 | **DONE 2026-12-13 (4859c9b4).** **Weights into packs** (RE-D6): `PackBuilderModel::TakeAppState` writes the adjusted rules into the pack; a read-only dialog line says which profiles carry adjustments. | gtests: an adjustment made in the route key reaches the built pack's `route-weights.json` and `fvgraph route` over the pack prices it so; no adjustments → rules file copied byte-identical; the `.ppjob` holds no adjustments. |

RE1 and RE3 are independent of each other. RE2 needs RE1. RE4 needs RE2 and RE3. RE5 needs RE2 (and PB15a's snapshot, landed).

## RE1 as built (2026-12-11)

- `fv::BuildRouteKey(legend, profile, shipped, app)` in `port/RouteKit/fv_route_key.*` returns `RouteKeyGroup{title,
  subtitle,rows}`. `RouteKeyRow`: id, label, detail, sentence, terms, tier_word, tier_rank, factor, setting_id, optional
  setting_kind (from the shipped profile), locked, lock_reason, term_setting_ids, stop_words, stop, default_stop,
  on_roads (`RouteKeyOnRoad`). Null `shipped` = the profile is the shipped one; null `profile` = id/label/detail only.
- `PPMap.mm -legendForViewport:` builds its rows from it. Swatches, on-map/duplicate detection, minZoom, the
  `PPLegendSettingKind` mapping and `keyProfileWithRules:` stay in Pippin; the tap path (`MatchLegendRows`/`CostOfArc`)
  is unchanged.
- Goldens `port/RouteKit/test/data/route_key_{kiawah,atlanta,atlanta_adjusted}.txt` (`FV_UPDATE_GOLDENS=1` rewrites),
  verified byte-equal to the old PPMap loop by a harness compiling the old body.
- Tests: fv_routekit_test +4 (208); fv_pippin_test unchanged (236); simulator Map Key sheet the same before and after.
  Suite on main 3676/3676.

## RE2 as built (2026-12-13)

- `fv::desk::RouteKeyModel` in `port/DeskKit/fv_desk_route_key.{h,cpp}`. `RouteKeyInputs`: has_route, profile, rules, style,
  coloring, slope_reason. `Update` rebuilds rows only on change; rows from `BuildRouteKey(style->legend(), adjusted-or-shipped,
  shipped, "Peregrine")`. `RouteKeyEntry` = row + adjusted + swatch (`RouteOverlay::TierColor(tier_rank)`, none when the profile
  excludes the way). Generation counter. `SetStop` refuses no route/no row (kNotFound), locked or slider-less (kUnsupported,
  lock reason), out of range (kInvalidArg); the default stop removes the position. `Reset`. Persistence: UserSettings
  `routing.adjustments.<profile>` = JSON `{setting id: stop}` (`ParseStopChoices`/`FormatStopChoices`), key erased when empty.
- Profile shown: the route's `plan().profile` when it has a plan, else the document profile, else the rules' default. Deviates
  from RE-D2's literal "document, else default" (accepted): the planner prices an empty profile with no profile and Follow Roads
  by Bicycle with "bicycle" whatever the document says, so the key must adjust what is on screen. A route followed with no
  profile has an empty plan.profile and is not replanned by the default profile's adjustments.
- RouteKit (additive): `RoutePlanner::SetAdjustments(map<profile, LegendStopChoices>)` + `adjustments()`; applied in
  `BuildOptions` via `OverridesFromStops` against the rules in force when `options.overrides` is empty; rejected positions plan
  on the shipped profile; explicit overrides win (Pippin never calls it, unchanged). `RoutePlan::profile` records the profile
  priced with, also on the per-pair fallback.
- Desk owns `route_key_`. `UpdateRouteKey()`: edited route, else the current overlay if a route; rules from the planner or
  builtin; style from `osm.style` else `DefaultOsmStyle()`, cached by path and `osm_style_generation`; slope reason "The road
  graph has no heights." / "No road graph is set.". `SetRouteKeyStop`/`ResetRouteKey` push positions to the planner and replan
  every RouteOverlay with has_plan() and plan().profile == P (bicycle if is_bicycle, else plain FollowRoads); straight routes
  untouched. `SetRouteKeyColoring` goes through `SetProperty("route_coloring")` (as Properties does) and refuses Slope with the
  reason. `SetUserSettings` loads and pushes; `ResolveRoutePlanner` seeds new planners.
- DeskHost (additive, `// MARK: Route key`): `RouteKeyGeneration()` refreshes and is the shell's poll (`DeskHost::Tick` does not),
  `RouteKeyHasRoute/Profile`, `RouteKeyGroupCount/Title/Subtitle`, `RouteKeyRowCount`, `RouteKeyRowLabel/Detail/Sentence/Tier/
  StopCount/StopWord/Stop/DefaultStop/Adjusted/Locked/LockReason/HasSwatch/Swatch` (0xRRGGBBAA), `SetRouteKeyStop` (error
  string), `RouteKeyAdjusted`, `ResetRouteKey`, `RouteKeyColoring`/`SetRouteKeyColoring`, `RouteKeySlopeEnabled/SlopeReason`.
- Tests: fv_routekit_test +3 (211), fv_deskkit_test +11 (RouteKeyModel 5, DeskRouteKey 5, HostRouteKey 1); fv_pippin_test
  unchanged. Suite green on macOS.
- Open for RE4: Peregrine Route Key window and toolbar button, shell polls `RouteKeyGeneration()`, LX-RE brief.

## Open questions

None. Answered by Chris 2026-12-11: a floating window toggled from the route editor toolbar (RE-D2); packs
take the weights in use at build time (RE-D6); replan on pause if the bench misses (RE-D5).

## RE3 as built (2026-12-13)

- `RoutePlanner::PlanLegsAround(stops, index, options)` plans the legs touching stop `index` as one Plan through the 2-3
  stops around it (prev->index, index->next); free `SpliceLegs(base, first, legs)`. An internal `mutable std::recursive_mutex`
  guards EnsureGraph, rules_error, profile_names, rules, BuildOptions, Plan, PlanDetour, graph(), graph_loaded(),
  SetGraphPath/SetRulesPath/SetAdjustments (recursive: the public entry points call each other). `adjustments()`,
  `graph_path()`, `rules_path()` are unguarded reads on the setter's thread. The class is now non-movable.
- `RouteOverlay` (additive): `RouteDragPreview {legs, pending, is_bicycle}`, `SetDragPreview`/`ClearDragPreview`/
  `has_drag_preview`/`drag_preview`; drawn when there is no plan: pending legs as straight 2-point lines in kGhostColor,
  arrived legs in road style (no slope/tier halo, no status line); `ClearRoads` drops it. `RestorePlan(RoutePlan)`.
  `PlanOptionsFor(options)` factored out of FollowRoads. `SetPlanner` waits for a leg query on the old planner.
- `RouteEditSession`: live mode only when the overlay has a plan and a planner at BeginDrag; options as ToggleAvoidHills
  (bicycle if plan.is_bicycle). Each move shows the touched legs straight/pending and starts a query if none is in flight
  (one std::thread per query, at most one). `PollDrag()` (UI tick; true when the preview changed) shows a result only if its
  drag generation and sequence match, else drops it and starts the newest. Also `drag_replan_pending()`,
  `WaitForDragQuery()`, `SetDragReplanPauseMs(ms)` (0 = every move, the default). Release (EndDrag) discards any in-flight
  result and runs one full synchronous FollowRoads, so the committed route equals a fresh full replan. Escape restores
  waypoints, the saved plan and dirty flag. One undo entry per drag. The destructor joins the worker.
- `Desk::~Desk` calls `SetPlanner(nullptr)` on every route overlay before `planner_` is destroyed (members destroy the
  planner before the overlays), so an in-flight leg query finishes on a live planner (7f89413c).
- Bench `RouteDragReplanBench.DISABLED_AtlantaLegReplan` (Release, 10 warm runs, Atlanta graph, City Rules, bicycle, avoid
  hills): one 11.7 km leg 13.7 ms; dragged middle stop, two legs 13.7 km total, 9.6 ms; a 14.4 km leg 21.0 ms. Under the
  100 ms target, so the RE-D5 pause fallback is not the default (option kept).
- Tests: fv_routekit_test 211 -> 221 (+1 disabled bench): RouteLegSplice (splice, PlanLegsAround counts incl. end leg = plain
  2-stop plan, two threads on one planner), RouteDragReplan (ghost until arrival, end waypoint one leg, stale dropped, drag
  ending at P equals full replan with one undo entry, Escape restores everything and discards in-flight, straight route has
  no preview and never loads the graph, pause mode). New tests 50/50 under --gtest_repeat; ThreadSanitizer build of
  fv_routekit_test 221/221, 0 warnings. fv_deskkit_test and fv_pippin_test unchanged. Suite on main 3718/3718.
- Open for RE4: `DeskHost::Tick` calls `PollDrag()` on the edited route and redraws when true; Route Key window, toolbar
  button, colour-by control; LX-RE brief. RE4 unblocked (RE2+RE3 done); RE5 needs RE2 (done).

## RE4 as built (2026-12-13)

- `port/apps/Peregrine/Peregrine/RouteKeyWindow.swift`: non-activating floating panel; rebuilds when `RouteKeyGeneration()`
  changes (polled each tick while open). Color by Plain/Slope/Path type (Slope disabled with the reason); slope ramp legend;
  profile line; collapsible groups; rows with adjusted dot, swatch for Path type, label/detail/sentence and lock; discrete
  sliders apply on release, with the default-stop mark and stop word; Reset all; error caption; "Select or edit a route to
  see its key." when there is none.
- Toolbar: `RouteEditor::Tools()` ends with a checkable "Route Key" tool (icon `route_key`, `slider.horizontal.3`) via
  additive `RouteKeyToggle{toggle, shown}`, a new RouteEditor ctor and a `RegisterRouteEditor(..., open_profile,
  RouteKeyToggle)` overload; `route.key` command under View > Route Key (menu reachability test).
- DeskKit (additive): `HostTick::route_key_requested/route_key_hide_requested`, `DeskHost::TakeRouteKeyRequest/
  TakeRouteKeyHideRequest/SetRouteKeyShown`, `RouteKeySlopeStopCount/Grade/Color` (`RouteOverlay::SlopeColor` thresholds
  -6, -1.5, 0, +1.5, +3, +8 %); Desk `ShowRouteKey/HideRouteKey` shell hooks, `ToggleRouteKey`, `SetRouteKeyShown/
  route_key_shown`, `RouteDragPending`, `PollRouteDrag`.
- Live drag: `DeskHost::Tick` polls the drag under StackEdit while `RouteDragPending`; it takes the overlay lock each tick
  only while a leg query is pending (accepted, ~14 ms queries; a try-lock is the alternative if it ever shows). The existing
  invalidate path sets redraw. Escape was already wired (`MapCanvasView.keyDown` -> `CancelDrag`).
- Tests: HostRouteKey.TheSlopeLegendIsTheRoutesRamp, HostRouteKey.TheToggleAsksTheShellAndFollowsTheWindow,
  DeskRouteDrag.PollingTakesTheLegQueryAndRequestsARedraw (skips without kiawah.fvroad),
  RouteEditor.TheRouteKeyToolTogglesTheWindow. Xcode build succeeded.
- Open: not checked by hand on the Mac (the computer-use access request timed out); the "mac:" done-when (tune a weight and
  the route replans, switch coloring, drag a Kiawah waypoint) is for Chris to confirm. LX-RE brief and Sessions row are in
  `port/linux-plan.md`.

## RE5 as built (2026-12-13)

- `routing::WriteAdjustedRules(rules_json, map<profile, ProfileOverrides>, out)` in `port/Routing/fv_route_rules.*` patches
  the rules JSON: grouped ids such as `classes.tertiary` are written inside the group object, other ids as profile keys,
  exclusion as "exclude". A profile that `extends` an adjusted one gets its shipped values for those settings (the planner
  adjusts only the named profile). It re-parses and checks every profile against `ApplyOverrides` (kInternal on mismatch).
  The output is reformatted (sorted keys, comments dropped); only packs with adjustments get it.
- `PackJob::rule_adjustments` is transient and never written to a .ppjob. `BuildPack`: empty copies the rules byte-identical
  (stage_data.py unchanged); otherwise the rules are patched before the long steps, so a bad adjustment fails early.
- `PackBuilderModel::RuleAdjustments()` reads UserSettings `routing.adjustments.*` (`ParseStopChoices`, then
  `OverridesFromStops` against the job's rules, else the defaults), skipping unknown profiles, rejected positions and no-op
  positions; `TakeAppState` sets it on each call. `RulesAdjustmentText()` gives "Route weights: as shipped" or "Route
  weights: adjusted for bicycle, foot" (sorted). `DeskHost::PackRulesAdjustmentText()`; Peregrine's PackBuilderWindow has a
  read-only "Route key" row after "Route rules" (refreshes with the window, not live).
- Tests: route_rules_write_test.cpp (4), PackBuild.WritesTheRouteKeysAdjustmentsIntoTheRules,
  PackBuilderModel.TheRouteKeysAdjustmentsReachThePackButNotTheJob, host_pack_builder assertion. GTK note in the LX-RE section
  of `port/linux-plan.md`.
- Suite on main after RE4+RE5: 3728/3728 (fv_routing +4, fv_pack +1, fv_deskkit +4, fv_routekit +1).
