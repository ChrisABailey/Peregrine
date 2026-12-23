// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// RouteKit/fv_route_planner.h — waypoints in, drawable legs out (P5).
//
// THIS IS WHY RouteKit EXISTS AS A MODULE. The ledger's invariant, stated
// twice, is that fvkit does not link `port/Routing` — it is what keeps the map
// engine out of `fvgraph` and the router out of every shell that only draws.
// A route overlay needs both, so it lives HERE, beside fvkit and Routing
// rather than under either, exactly as `pippin_core_deps` already links them.
//
// The semantics are route.py's `follow_roads`, moved verbatim rather than
// improved, because the two shells have to agree about what a route IS:
//
//   * ONE route through the ordered waypoints (`RouteVia`, O5d), so a turn
//     restriction at a stop binds and the route does not drive out to a
//     waypoint, turn round and come back unless there is genuinely no other
//     way out;
//   * falling back to routing the consecutive PAIRS independently when the
//     through route cannot be had at all — a waypoint dropped in the sea, two
//     that are not connected. Half a drawn route is more use than none, and it
//     is what this did before O5d; the result SAYS it is the lesser answer;
//   * a pair that will not route at all stays a STRAIGHT leg, which is the
//     honest picture rather than a hole;
//   * `kOutOfCoverage` is the only per-leg failure. Anything else — above all a
//     profile the rule file does not define — is about the REQUEST, would fail
//     identically on every leg, and is reported ONCE instead of hidden as a
//     screenful of straight lines.
//
// The graph is loaded LAZILY and once: a `.fvroad` is a build artifact that
// costs minutes and gigabytes to make and a moment to load, and a route
// overlay that never routes should not pay even the moment.

#pragma once

#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "fv_route_doc.h"
#include "fv_route_legend.h"
#include "fv_route_rules.h"
#include "fv_road_graph.h"
#include "fv_route_maneuvers.h"
#include "fv_router.h"
#include "fvkit/geo.h"
#include "fvkit/nav/beach.h"

namespace fv {

/// One contiguous run of kBeach arcs along a planned route. Access arcs are
/// not part of it: they cross the dunes and are not covered by the tide.
struct RouteBeachStretch {
  /// Indices into the through route's geometry, which is `plan.legs` joined
  /// end to end with the shared joint vertices dropped.
  uint32_t geometry_begin = 0;
  uint32_t geometry_end = 0;
  /// Distance along the route where the stretch starts, and its length.
  double start_m = 0.0;
  double length_m = 0.0;
  /// Seconds from the route's start, on the route's own per-arc clock.
  double enter_s = 0.0;
  double exit_s = 0.0;
};

/// Why a plan that admitted the beach came back without it.
enum class BeachDropped {
  kNone,
  kHigh,     ///< The water is above the threshold when the rider reaches the sand.
  kRising,   ///< Below it on arrival, above it before the stretch and its margin end.
  kNoTable,  ///< No tide table, or the stretch falls outside its span, and
             ///< the gate was told to drop an unknown stretch.
};

/// The tide check on a plan's beach stretches. Off by default, so a caller
/// that knows nothing of tides plans as before.
struct BeachTideGate {
  bool enabled = false;
  /// Null while enabled judges every stretch unknown.
  const nav::TideTable* table = nullptr;
  /// What an unknown stretch (no table, or outside its span) does: kept by
  /// default, so a pack whose table has lapsed still routes on the sand and
  /// the shell warns instead; false drops it as kNoTable.
  bool keep_unknown = true;
  /// Departure time, Unix seconds.
  double depart_s = 0.0;
  nav::BeachTideLimits limits;
  /// Limits for a walking profile; `limits` applies when unset.
  std::optional<nav::BeachTideLimits> foot_limits;
};

// What a plan came out as. Every field is meaningful when `found` is false —
// that is the case the status line exists for.
struct RoutePlan {
  // A through route was computed over every waypoint in order. False for the
  // per-pair fallback AND for a total failure; `legs` says which.
  bool found = false;

  // Per-leg polylines, one per consecutive pair of waypoints, in order.
  // Empty only when nothing could be drawn at all. Road geometry is already
  // dense — it IS the road — so these are drawn as SIMPLE lines: there is
  // nothing to interpolate between two points a few metres apart, and asking
  // for a great circle between them would cost the geodesy and return the
  // same line.
  std::vector<std::vector<GeoPoint>> legs;

  double length_m = 0.0;
  double seconds = 0.0;

  /// The through route's climb, descent and elevation profile
  /// (`routing::Route`'s fields). Zero and empty on a graph without
  /// elevation and on the per-pair fallback.
  bool has_elevation = false;
  double climb_m = 0.0;
  double descent_m = 0.0;
  std::vector<routing::ElevationPoint> elevation;

  /// The through route's runs of one map-key tier (`routing::Route::tiers`),
  /// indexing `legs` joined end to end. Empty on the per-pair fallback.
  std::vector<routing::RouteTierRun> tiers;

  // How many legs came back straight because the pair would not route. 0 for a
  // through route by construction.
  int straight_legs = 0;

  // The stops the through route had to turn round at (`Route::u_turn_stops`).
  std::vector<uint32_t> u_turn_stops;

  /// The through route sets off more than 90 degrees from
  /// `RoutePlanOptions::start_heading_deg` (`Route::start_u_turn`).
  bool start_u_turn = false;

  // Which consecutive pair the through route could not connect, or
  // `routing::Route::kNoLeg`. Reported by the router, not derived here.
  uint32_t unreachable_leg = routing::Route::kNoLeg;

  // Was this priced as a BICYCLE route? The line says so (route.py draws a
  // cycle route dashed and everything else solid), and the answer is matched
  // on the profile NAME rather than on a flag out of the router, because the
  // rule file owns the profiles and a user may well call theirs
  // "bicycle-winter". §2c's standing note applies: deriving the style from the
  // name is right for the two modes the apps have keys for and silent about a
  // third.
  bool is_bicycle = false;

  /// The profile's travel mode is kFoot. Taken from the resolved profile, so
  /// it picks the walking tide limits whatever the profile is called.
  bool is_foot = false;

  /// The rule-file profile the plan was priced with (`RoutePlanOptions::profile`);
  /// empty when it was priced without one.
  std::string profile;

  // The one line of map a route gets to explain itself on. Same wording as
  // route.py's `_road_status_line`, so a user moving between the two shells
  // reads the same sentence.
  std::string status;

  // The turn list (GD1), in travel order. Filled ONLY on a through route:
  // the per-pair fallback draws straight legs between stops it could not
  // connect, and instructions along a line the rider cannot follow would be
  // worse than none. Empty is therefore a supported state and means "no
  // guidance", which is what `fv::nav::Guidance` does with it.
  //
  // The distances are along `legs` joined end to end, which is what
  // `pippin::RouteStore::RoutePath()` produces.
  std::vector<nav::Maneuver> maneuvers;

  /// The through route's runs of one road, in travel order, with their
  /// lengths. Empty on the per-pair fallback.
  std::vector<routing::RouteLeg> roads;

  /// The beach stretches, in travel order. Filled only on a through route,
  /// for the same reason as `maneuvers`.
  std::vector<RouteBeachStretch> beach;

  /// The tide's verdict on each of `beach`, when the gate was enabled.
  std::vector<nav::BeachStretchVerdict> beach_verdicts;

  /// Set when the gate found a stretch poor or unknown and the route was
  /// planned again without the beach; `beach_dropped_verdict` is that
  /// stretch's verdict, timed on the first plan.
  BeachDropped beach_dropped = BeachDropped::kNone;
  nav::BeachStretchVerdict beach_dropped_verdict;

  // Set when the plan failed outright — no legs, nothing to draw. `status`
  // carries the same words; this is for a caller that wants the code.
  Status error;
};

// How a plan is asked for. Everything here has a default that routes.
/// The climb-cost multiplier "Avoid hills" applies when `[routing]
/// avoid_hills_penalty` is unset.
constexpr double kDefaultAvoidHillsPenalty = 4.0;

struct RoutePlanOptions {
  // Metres a stop may be from the nearest road before it is out of coverage.
  // route.py's own default, and much wider than the router's 500: a waypoint
  // dropped by hand on a chart is not on a road.
  double snap_meters = 2000.0;

  // The rule-file profile to price with. Empty = the router's default, and
  // then `cycle_only` decides. A profile OVERRIDES cycle_only, in the router
  // and in the bicycle test above.
  std::string profile;

  // The pre-O5c boolean: only classes a bike may ride, at a flat speed, with
  // cycleways and quiet streets preferred.
  bool cycle_only = false;

  // O5e, the two the apps have no UI for yet. Left at the profile's own
  // defaults, which is what `SelectProfile` mirrors onto the options.
  bool avoid_tolls = false;
  bool avoid_ferries = false;

  /// The "Use beach:" choice. kProfileDefault leaves the profile's
  /// `beach_penalty` in force, which excludes the beach unless the rule file
  /// says otherwise.
  routing::BeachUse beach = routing::BeachUse::kProfileDefault;

  /// The "Avoid hills" choice; unset leaves the route document's own.
  std::optional<bool> avoid_hills;

  /// The rider's adjustments to `profile`, applied to a copy before the
  /// query's own avoidances. Needs a profile; empty routes on the rule file
  /// exactly, or on the planner's own adjustments (`RoutePlanner::SetAdjustments`).
  routing::ProfileOverrides overrides;

  /// `RouteOptions::hill_penalty` when hills are avoided (`[routing]
  /// avoid_hills_penalty`); 1.0 otherwise.
  double avoid_hills_penalty = kDefaultAvoidHillsPenalty;

  /// Drops the beach when the tide would cover it on the way.
  BeachTideGate tide;

  /// The rider's direction of travel at the first stop, degrees true, and what
  /// setting off the other way costs (`RouteOptions::start_heading_deg`,
  /// `start_u_turn_seconds`). NaN plans either way at no cost.
  double start_heading_deg = std::numeric_limits<double>::quiet_NaN();
  double start_u_turn_seconds = 45.0;
};

/// An off-route rider asking to be routed on (`RoutePlanner::PlanDetour`).
struct DetourRequest {
  GeoPoint position;
  /// Direction of travel, degrees true. NaN plans the detour with no U-turn
  /// penalty, and it then never starts with a U-turn.
  double heading_deg = std::numeric_limits<double>::quiet_NaN();
  /// Metres along the guided line (`legs` joined) of the last on-route fix.
  double last_along_m = 0.0;
  /// The penalty on the detour's first arc when it sets off behind the rider.
  double u_turn_seconds = 45.0;
  /// Turning round is picked when it is this much shorter than the detour.
  double turn_around_margin_m = 200.0;
  /// The penalty on going ahead when pricing the turn-round: large enough
  /// that it turns round wherever it can.
  double turn_around_force_seconds = 3600.0;
  /// How near the original line the turn-round has to come to count as back
  /// on it (`GuidanceSettings::rejoin_m`).
  double rejoin_m = 15.0;
};

/// Which of the two plans in a `DetourPlan` the rider is offered.
enum class DetourPick {
  kNone,        ///< Neither plan routed.
  kReroute,     ///< `reroute`: on from here, not starting with a U-turn.
  kTurnAround,  ///< `turn_around`: back the way the rider came.
};

/// The two ways back onto a route for an off-route rider, and the pick.
struct DetourPlan {
  /// From the position, with the heading penalty, through the stops still
  /// ahead on the original route.
  RoutePlan reroute;
  /// From the position, setting off opposite the heading, through the same
  /// stops. Not found without a heading, or when no plan turns round.
  RoutePlan turn_around;
  /// The stops still ahead, ending with the destination.
  std::vector<GeoPoint> stops_ahead;
  /// The original line's metres from `last_along_m` to its end.
  double remaining_m = 0.0;
  /// `reroute.length_m - remaining_m`, the "+0.3 mi" on the button. Negative
  /// when the detour is shorter than what was left of the route.
  double extra_m = 0.0;
  /// Metres along `turn_around` until it is within `rejoin_m` of the
  /// original line, the "250 ft back".
  double back_m = 0.0;
  /// The reroute sets off more than 90 degrees from the heading.
  bool reroute_starts_with_u_turn = false;
  DetourPick pick = DetourPick::kNone;
};

/// The named road `after` rides least of what `before` rode: the road a
/// re-plan now avoids. A candidate must lose at least half its metres and at
/// least `min_drop_m`; the largest loss wins, ties to the first in `before`.
/// Empty when no named road qualifies or either plan has no `roads`.
std::string RoadDropped(const RoutePlan& before, const RoutePlan& after,
                        double min_drop_m = 100.0);

/// The router's reading of a document's beach setting.
routing::BeachUse ToBeachUse(RouteBeach v);

// Is `profile` (or `cycle_only` when it is empty) a bicycle request? Public
// because the OVERLAY needs the same answer to style a line it did not plan —
// a route reloaded from disk, drawn before anyone has pressed route.
bool IsBicycleRequest(const std::string& profile, bool cycle_only);

/// `base` with `legs` in place of `base[first]` onward, one for one. Legs
/// past the end of `base` are appended; `base` legs after the replaced ones
/// are kept.
std::vector<std::vector<GeoPoint>> SpliceLegs(const std::vector<std::vector<GeoPoint>>& base,
                                              size_t first,
                                              std::vector<std::vector<GeoPoint>> legs);

/// The planner is safe to share between threads: its const entry points and
/// setters serialize on one internal lock, so a worker may plan while the UI
/// thread plans or polls the rules. Planning calls therefore wait for one
/// another.
class RoutePlanner {
 public:
  // Neither path has to exist yet. A missing graph is reported by the first
  // `Plan` that needs it (and only then); a missing or invalid rule file is
  // not an error at all — `RouteRulesFile` keeps the builtin weights in force
  // and says why on `rules_error()`, so a bad edit warns on an answer rather
  // than replacing one.
  RoutePlanner(std::string graph_path, std::string rules_path = std::string());

  const std::string& graph_path() const { return graph_path_; }
  const std::string& rules_path() const { return rules_path_; }

  // Replacing either path drops whatever was loaded. Setting the same path
  // again is a no-op, so a shell may call these per frame.
  void SetGraphPath(std::string path);
  void SetRulesPath(std::string path);

  // Loads the graph if it is not loaded. Called by `Plan`; exposed so a shell
  // can pay the cost at a moment of its choosing (a splash screen) rather than
  // on the first press of a button.
  Status EnsureGraph() const;

  bool graph_loaded() const;

  // The loaded graph, or null when nothing has loaded one yet (`EnsureGraph`
  // is what fills it). Handed out as a SHARED pointer, and P7 is why: the
  // moving map's `RoadSnapper` wants the same roads the router has
  // (`fv::routing::RoadGraphNetwork` takes a `shared_ptr<const RoadGraph>`),
  // and a phone loading Kiawah's graph a second time to answer "which road am
  // I on" would pay twice the memory for the identical tarmac. Sharing it is
  // also the only way the two can never disagree about what the roads ARE.
  //
  // It is const because a borrower may index it and must not edit it; the
  // planner still owns its lifetime in every sense that matters, since
  // `SetGraphPath` drops this pointer and any index built over it keeps the
  // old graph alive until its own owner lets go.
  std::shared_ptr<const routing::RoadGraph> graph() const;

  // Empty while the rules in force came from the file. Otherwise why they did
  // not, with the builtin or last-good weights still answering routes.
  std::string rules_error() const;

  // The profiles the rule file defines, for a UI that offers them.
  std::vector<std::string> profile_names() const;

  /// The rules in force (the file's, or the builtin ones), polled now.
  std::shared_ptr<const routing::RouteRules> rules() const;

  /// Slider positions per profile name, applied to every plan on that
  /// profile whose options carry no `overrides`. They are turned into
  /// overrides against the rules in force at each plan; a map
  /// `OverridesFromStops` rejects plans on the shipped profile.
  void SetAdjustments(std::map<std::string, routing::LegendStopChoices> per_profile);
  /// Read on the thread that calls `SetAdjustments`; the reference is not
  /// guarded.
  const std::map<std::string, routing::LegendStopChoices>& adjustments() const {
    return adjustments_;
  }

  // With `options.tide` enabled, a through route whose beach stretch the tide
  // judges poor (or unknown, when the gate does not keep unknown stretches) is
  // planned a second time with the beach excluded, and that route is returned
  // with `beach_dropped` saying why.
  //
  // Fewer than two waypoints is not an error to shout about — it is what a
  // half-built route looks like — so it comes back as a failed plan with the
  // status line saying so, exactly as route.py does.
  RoutePlan Plan(const std::vector<GeoPoint>& stops,
                 const RoutePlanOptions& options = RoutePlanOptions{}) const;

  /// The legs touching stop `index`: (index-1 -> index) when it has a
  /// predecessor, then (index -> index+1) when it has a successor, planned as
  /// one route through those two or three stops. The returned plan's `legs`
  /// are in that order, ready for `SpliceLegs` at `index - 1` (or 0); its
  /// other fields describe only these legs. A failed plan when `index` is out
  /// of range or `stops` has fewer than two.
  RoutePlan PlanLegsAround(const std::vector<GeoPoint>& stops, size_t index,
                           const RoutePlanOptions& options = RoutePlanOptions{}) const;

  // Fills `options` from the plan options plus the rules currently on disk.
  // The rule file is polled by THIS call, so every plan routes on the weights
  // that are there NOW, with nothing reopened and nothing restarted.
  //
  // PUBLIC SINCE P11, and for one reason: something that is not planning needs
  // to ask what THIS plan would consider usable. Pippin's pick button names
  // the nearest road a rider could actually ride on, and "could" has to mean
  // what the next replan means or the button promises a road the router then
  // refuses. Getting the options from the planner rather than rebuilding them
  // is what makes the two answers the same answer — the same rule file, the
  // same profile lookup, the same poll.
  Status BuildOptions(const RoutePlanOptions& in, routing::RouteOptions* out) const;

  /// Plans the way on for a rider off `route`, which was planned through
  /// `waypoints` with `options`. The waypoints already passed (at or before
  /// `request.last_along_m`) are dropped; the destination is always kept.
  /// Turning round is picked when the reroute starts with a U-turn or did
  /// not route, or when turning round is shorter by the request's margin.
  /// Plans the route twice; about 0.1 s each on the Atlanta graph. A tide
  /// gate in `options` should carry the current time as `depart_s`.
  DetourPlan PlanDetour(const DetourRequest& request,
                        const std::vector<GeoPoint>& waypoints, const RoutePlan& route,
                        const RoutePlanOptions& options) const;

 private:
  RoutePlan PlanOnce(const std::vector<GeoPoint>& stops,
                     const RoutePlanOptions& options) const;

  RoutePlan PlanPerPair(const std::vector<GeoPoint>& stops,
                        const routing::RouteOptions& options) const;

  std::string StatusLine(const RoutePlanOptions& in, double meters,
                         double seconds, const std::string& note) const;

  // Recursive because the public entry points call one another (`Plan` polls
  // the rules through `rules_error`, `PlanDetour` plans twice).
  mutable std::recursive_mutex mutex_;

  std::string graph_path_;
  std::string rules_path_;

  // Mutable because `Plan` is const: loading the graph is a cache fill, not a
  // change of what this planner IS, and a shell holding a `const RoutePlanner&`
  // should still be able to route.
  mutable std::shared_ptr<routing::RoadGraph> graph_;
  mutable std::unique_ptr<routing::Router> router_;
  mutable std::unique_ptr<routing::RouteRulesFile> rules_;
  std::map<std::string, routing::LegendStopChoices> adjustments_;
};

}  // namespace fv
