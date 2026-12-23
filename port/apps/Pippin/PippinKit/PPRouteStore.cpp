// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "PPRouteStore.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <filesystem>
#include <utility>

// The editor itself. `fv_route_overlay.h` only forward-declares the
// session it owns, so the one call site that drives a drag is also the one
// place that needs the whole class.
#include "fv_route_edit.h"
#include "fvkit/nav/wind.h"

namespace pippin {
namespace {

using Clock = std::chrono::steady_clock;

}  // namespace

RouteStore::RouteStore(std::string graph_path, std::string rules_path,
                       std::string document_path)
    : document_path_(std::move(document_path)),
      planner_(new fv::RoutePlanner(std::move(graph_path),
                                    std::move(rules_path))),
      overlay_(std::make_shared<fv::RouteOverlay>("Route")) {
  overlay_->SetPlanner(planner_.get());

  // The overlay's status line is off. `RouteOverlay::OnDraw` writes the
  // planner's sentence on the canvas at (10, 20), which is route.py's spot in
  // a desktop window and is underneath the Dynamic Island on a phone. The
  // words are worth keeping, so `RouteSnapshot::status` carries them to
  // SwiftUI to be laid out in the safe area. Drawing them into the map bitmap
  // would also put them in the preview transform, sliding about with the
  // chart under a finger.
  overlay_->SetShowStatus(false);
}

void RouteStore::PlanNow() {
  const Clock::time_point t0 = Clock::now();
  if (straight_legs_) {
    overlay_->ClearRoads();
    std::vector<fv::GeoPoint> stops;
    stops.reserve(overlay_->waypoints().size());
    for (const fv::RouteWaypoint& w : overlay_->waypoints()) stops.push_back(w.position);
    straight_path_.SetPoints(std::move(stops));
    last_plan_ms_ =
        std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    return;
  }
  ++generation_;
  depart_s_ = Now();
  overlay_->FollowRoads(PlanOptions(depart_s_));
  detour_stops_.clear();
  last_plan_ms_ =
      std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

double RouteStore::Now() const {
  return now_ ? now_()
              : std::chrono::duration<double>(
                    std::chrono::system_clock::now().time_since_epoch())
                    .count();
}

fv::RoutePlanOptions RouteStore::PlanOptions(double depart_s) const {
  fv::RoutePlanOptions options;
  // The document's own settings, which `FollowRoads` would fill in anyway; a
  // detour is planned outside the overlay and needs them spelled out.
  options.profile = overlay_->profile();
  options.beach = fv::ToBeachUse(overlay_->beach());
  options.avoid_hills = overlay_->avoid_hills();
  options.tide.enabled = true;
  options.tide.table = tide_.get();
  options.tide.depart_s = depart_s;
  options.tide.limits = tide_limits_;
  options.tide.foot_limits = tide_foot_limits_;
  options.avoid_hills_penalty = avoid_hills_penalty_;
  options.overrides = OverridesFor(overlay_->profile());
  return options;
}

DetourOffer RouteStore::PlanDetour(const fv::GeoPoint& position, double heading_deg,
                                   double last_along_m) {
  pending_detour_ = fv::DetourPlan{};
  pending_offer_ = DetourOffer{};
  pending_offer_.position = position;
  pending_generation_ = generation_;
  if (straight_legs_ || !overlay_->has_plan()) return pending_offer_;

  std::vector<fv::GeoPoint> stops;
  const fv::RoutePlan* guided = &overlay_->plan();
  if (overlay_->has_detour()) {
    stops = detour_stops_;
    guided = &overlay_->detour();
  } else {
    for (const fv::RouteWaypoint& w : overlay_->waypoints()) stops.push_back(w.position);
  }
  fv::DetourRequest request;
  request.position = position;
  request.heading_deg = heading_deg;
  request.last_along_m = last_along_m;
  request.u_turn_seconds = detour_u_turn_seconds_;
  request.turn_around_margin_m = detour_turn_around_margin_m_;
  const Clock::time_point t0 = Clock::now();
  pending_detour_ = planner_->PlanDetour(request, stops, *guided, PlanOptions(Now()));
  last_plan_ms_ = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();

  const fv::DetourPlan& d = pending_detour_;
  pending_offer_.pick = d.pick;
  const fv::RoutePlan* picked = d.pick == fv::DetourPick::kReroute      ? &d.reroute
                                : d.pick == fv::DetourPick::kTurnAround ? &d.turn_around
                                                                        : nullptr;
  if (picked != nullptr) {
    pending_offer_.length_m = picked->length_m;
    pending_offer_.seconds = picked->seconds;
    pending_offer_.extra_m = picked->length_m - d.remaining_m;
    pending_offer_.back_m = d.back_m;
  }
  return pending_offer_;
}

bool RouteStore::ApplyDetour() {
  if (pending_generation_ != generation_ || !overlay_->has_plan()) return false;
  fv::DetourPlan& d = pending_detour_;
  fv::RoutePlan* picked = d.pick == fv::DetourPick::kReroute      ? &d.reroute
                          : d.pick == fv::DetourPick::kTurnAround ? &d.turn_around
                                                                  : nullptr;
  if (picked == nullptr || picked->legs.empty()) return false;
  std::vector<fv::GeoPoint> stops{pending_offer_.position};
  stops.insert(stops.end(), d.stops_ahead.begin(), d.stops_ahead.end());
  overlay_->SetDetour(std::move(*picked));
  overlay_->ClearGhost();
  detour_stops_ = std::move(stops);
  pending_detour_ = fv::DetourPlan{};
  ++generation_;
  return true;
}

bool RouteStore::CancelDetour() {
  pending_detour_ = fv::DetourPlan{};
  if (!overlay_->has_detour()) return false;
  overlay_->ClearDetour();
  detour_stops_.clear();
  ++generation_;
  return true;
}

void RouteStore::Persist() {
  last_write_error_.clear();
  if (document_path_.empty()) return;

  std::error_code ec;
  if (overlay_->waypoints().empty()) {
    // Nothing to save means nothing on disk. An empty document reloads as an
    // empty route, which is the same state as no document at all, and of two
    // spellings of one state a phone should hold the one that is not a file.
    std::filesystem::remove(document_path_, ec);
    // A failed remove is reported, exactly as a failed write is: the same
    // defect with the opposite sign, where the user cleared their route, the
    // screen agrees, and the next launch reads the file back. `remove`
    // returning false with no error is a file that was not there, which is
    // success, because the state asked for is the state on disk.
    if (ec) last_write_error_ = "could not delete " + document_path_ + ": " +
                                ec.message();
    return;
  }

  const fv::Status s = overlay_->FileSaveAs(document_path_, 0);
  if (!s.ok()) last_write_error_ = s.message;
}

fv::Status RouteStore::LoadAtLaunch() {
  if (document_path_.empty()) return fv::Status::Ok();

  std::error_code ec;
  if (!std::filesystem::exists(document_path_, ec)) {
    // A first launch. Not an error, and deliberately not reported as one:
    // there is no user action this could be about.
    return fv::Status::Ok();
  }

  const fv::Status s = overlay_->FileOpen(document_path_);
  if (!s.ok()) {
    // A file that exists and will not read is worth saying out loud — but the
    // overlay is untouched by a failed `Read` (RouteDoc's own contract), so
    // the app still comes up, with no route on it.
    return s;
  }

  // AND REPLAN, which is the half a caller would forget. `FileOpen` drops the
  // plan because the road geometry is not in the document; without this the
  // user who computed a route yesterday relaunches to straight red legs and
  // reads it as the app having lost it.
  PlanNow();
  return fv::Status::Ok();
}

fv::Status RouteStore::Import(const std::string& path) {
  // Read into a document of its own first, so a bad file is refused before
  // the overlay or the saved route is touched.
  fv::RouteDoc doc;
  const fv::Status s = doc.Read(path);
  if (!s.ok()) return s;
  if (doc.waypoints().empty()) {
    return fv::Status::Error(fv::kInvalidArg, path + ": the route has no stops");
  }
  SetWaypoints(doc.waypoints(), doc.profile(), doc.beach(), doc.avoid_hills());
  return fv::Status::Ok();
}

RouteSnapshot RouteStore::SetWaypoints(std::vector<fv::RouteWaypoint> waypoints,
                                       const std::string& profile,
                                       std::optional<fv::RouteBeach> beach,
                                       std::optional<bool> avoid_hills) {
  // The profile FIRST: `SetWaypoints` drops the plan, and planning has to see
  // the profile this route is now priced with.
  if (!profile.empty() && profile != overlay_->profile()) {
    overlay_->SetProfile(profile);
  }
  if (beach.has_value() && *beach != overlay_->beach()) overlay_->SetBeach(*beach);
  if (avoid_hills.has_value() && *avoid_hills != overlay_->avoid_hills()) {
    overlay_->SetAvoidHills(*avoid_hills);
  }
  overlay_->SetWaypoints(std::move(waypoints));
  PlanNow();
  Persist();
  return Snapshot();
}

void RouteStore::SetTide(std::shared_ptr<const fv::nav::TideTable> table,
                         fv::nav::BeachTideLimits limits,
                         std::optional<fv::nav::BeachTideLimits> foot) {
  tide_ = std::move(table);
  tide_limits_ = limits;
  tide_foot_limits_ = foot;
}

void RouteStore::SetStraightLegs(bool on) {
  straight_legs_ = on;
  straight_path_ = fv::analysis::GeoPath({}, fv::analysis::LineType::kRhumb);
  overlay_->SetLegKind(on ? fv::LineKind::kRhumb : fv::LineKind::kGreatCircle);
  PlanNow();
}

bool RouteStore::BeachAvailable() const {
  if (straight_legs_) return false;
  if (!planner_->EnsureGraph().ok()) return false;
  const std::shared_ptr<const fv::routing::RoadGraph> graph = planner_->graph();
  if (graph == nullptr) return false;
  for (uint32_t a = 0; a < graph->arc_count(); ++a) {
    if (graph->arc(a).klass == fv::routing::RoadClass::kBeach) return true;
  }
  return false;
}

bool RouteStore::ElevationAvailable() const {
  if (straight_legs_) return false;
  if (!planner_->EnsureGraph().ok()) return false;
  const std::shared_ptr<const fv::routing::RoadGraph> graph = planner_->graph();
  return graph != nullptr && graph->has_elevation();
}

fv::routing::ProfileOverrides RouteStore::OverridesFor(const std::string& profile) const {
  fv::routing::ProfileOverrides out;
  const auto it = adjustments_.find(profile);
  if (profile.empty() || it == adjustments_.end()) return out;
  const std::shared_ptr<const fv::routing::RouteRules> rules = this->rules();
  const fv::routing::RouteProfile* shipped = rules ? rules->Find(profile) : nullptr;
  // A rejected map leaves `out` empty: the shipped profile, not a partial one.
  if (shipped != nullptr) fv::routing::OverridesFromStops(*shipped, it->second, &out);
  return out;
}

RouteSnapshot RouteStore::Replan() {
  PlanNow();
  return Snapshot();
}

RouteSnapshot RouteStore::ReplanShowingPrevious(ReplanChange* change) {
  *change = ReplanChange{};
  if (straight_legs_ || !overlay_->has_plan()) return Snapshot();
  const fv::RoutePlan before = overlay_->plan();
  PlanNow();
  const fv::RoutePlan& after = overlay_->plan();
  change->before_m = before.length_m;
  change->after_m = after.length_m;
  change->road_dropped = fv::RoadDropped(before, after);
  const auto same = [](const fv::GeoPoint& a, const fv::GeoPoint& b) {
    return a.lat == b.lat && a.lon == b.lon;
  };
  change->line_changed =
      before.legs.size() != after.legs.size() ||
      !std::equal(before.legs.begin(), before.legs.end(), after.legs.begin(),
                  [&](const std::vector<fv::GeoPoint>& a, const std::vector<fv::GeoPoint>& b) {
                    return std::equal(a.begin(), a.end(), b.begin(), b.end(), same);
                  });
  if (change->line_changed) overlay_->SetGhost(before.legs);
  return Snapshot();
}

RouteSnapshot RouteStore::Clear() {
  ++generation_;
  detour_stops_.clear();
  overlay_->FileNew();
  straight_path_.SetPoints({});
  Persist();  // with no waypoints left, this is the remove
  last_plan_ms_ = 0.0;
  return Snapshot();
}

RouteSnapshot RouteStore::Snapshot() const {
  RouteSnapshot out;
  out.waypoints = overlay_->waypoints();
  out.exists = !out.waypoints.empty();
  out.profile = overlay_->profile();
  out.beach = overlay_->beach();
  out.avoid_hills = overlay_->avoid_hills();

  const fv::RoutePlan& plan = overlay_->plan();
  out.calculated = overlay_->has_plan();
  out.complete = plan.found;
  out.straight_legs = plan.straight_legs;
  out.is_bicycle = plan.is_bicycle;
  out.length_m = plan.length_m;
  out.seconds = plan.seconds;
  out.status = plan.status;
  out.depart_s = depart_s_;
  out.detouring = overlay_->has_detour();
  if (straight_legs_) {
    out.straight = true;
    // The planner's "no road graph" sentence does not describe this route.
    out.status.clear();
    out.length_m = straight_path_.TotalLength();
    out.legs.reserve(straight_path_.LegCount());
    for (size_t i = 0; i < straight_path_.LegCount(); ++i) {
      const fv::analysis::PathLeg& leg = straight_path_.Leg(i);
      out.legs.push_back(RouteLeg{leg.bearing_deg, leg.range_m, leg.ok});
    }
    return out;
  }
  if (out.calculated) {
    out.beach_stretches = plan.beach;
    out.beach_verdicts = plan.beach_verdicts;
    const std::vector<fv::GeoPoint> path = PathOf(plan);
    for (const fv::RouteBeachStretch& b : plan.beach) {
      const bool inside = b.geometry_begin < b.geometry_end && b.geometry_end < path.size();
      out.beach_headings_deg.push_back(
          inside ? fv::nav::TrueBearingDeg(path[b.geometry_begin], path[b.geometry_end])
                 : NAN);
    }
    out.beach_dropped = plan.beach_dropped;
    out.beach_dropped_verdict = plan.beach_dropped_verdict;
    out.has_elevation = plan.has_elevation;
    out.climb_m = plan.climb_m;
    out.descent_m = plan.descent_m;
    out.elevation = plan.elevation;
  }
  return out;
}

const std::vector<fv::nav::Maneuver>& RouteStore::RouteManeuvers() const {
  static const std::vector<fv::nav::Maneuver> kNone;
  if (overlay_->has_detour()) return overlay_->detour().maneuvers;
  return overlay_->has_plan() ? overlay_->plan().maneuvers : kNone;
}

const std::vector<fv::RouteBeachStretch>& RouteStore::RouteBeach() const {
  static const std::vector<fv::RouteBeachStretch> kNone;
  if (straight_legs_) return kNone;
  if (overlay_->has_detour()) return overlay_->detour().beach;
  return overlay_->has_plan() ? overlay_->plan().beach : kNone;
}

fv::GpxDocument RouteStore::ExportGpx(const std::string& name) const {
  fv::GpxDocument doc;
  const std::vector<fv::RouteWaypoint>& stops = overlay_->waypoints();
  if (stops.size() < 2) return doc;
  if (!straight_legs_ && !overlay_->has_plan()) return doc;
  doc.name = name;

  auto fix_at = [](const fv::GeoPoint& p) {
    fv::PositionFix fix;
    fix.SetPosition(p.lat, p.lon);
    return fix;
  };

  fv::GpxTrack line;
  line.name = name;
  fv::GpxTrackSegment segment;
  if (straight_legs_) {
    // A chartplotter's route is its waypoints; it draws and steers the legs.
    for (const fv::RouteWaypoint& w : stops) {
      segment.points.push_back(fix_at(w.position));
      line.point_names.push_back(w.label);
    }
    line.segments.push_back(std::move(segment));
    doc.routes.push_back(std::move(line));
    return doc;
  }

  // A <trk>, not a dense <rte>: watches and bike computers follow a track as
  // drawn, while many recompute a route between its points on their own maps.
  line.type = Snapshot().is_bicycle ? "cycling" : "walking";
  for (const fv::GeoPoint& p : PathOf(overlay_->plan())) segment.points.push_back(fix_at(p));
  line.segments.push_back(std::move(segment));
  doc.tracks.push_back(std::move(line));
  for (const fv::RouteWaypoint& w : stops) {
    doc.waypoints.push_back(fix_at(w.position));
    doc.waypoint_names.push_back(w.label);
    doc.waypoint_descriptions.emplace_back();
  }
  return doc;
}

std::vector<fv::GeoPoint> RouteStore::RoutePath() const {
  return PathOf(overlay_->has_detour() ? overlay_->detour() : overlay_->plan());
}

std::vector<fv::GeoPoint> RouteStore::PathOf(const fv::RoutePlan& plan) const {
  if (straight_legs_) {
    // Densified so a consumer measuring along great-circle segments stays on
    // the rhumb line to within metres.
    return straight_path_.PointCount() >= 2 ? straight_path_.Densify(250.0, 4000)
                                            : std::vector<fv::GeoPoint>();
  }
  std::vector<fv::GeoPoint> out;
  if (!overlay_->has_plan()) return out;

  std::size_t total = 0;
  for (const std::vector<fv::GeoPoint>& leg : plan.legs) {
    total += leg.size();
  }
  out.reserve(total);

  for (const std::vector<fv::GeoPoint>& leg : plan.legs) {
    for (const fv::GeoPoint& p : leg) {
      // The joint between two legs, and any repeated vertex inside one.
      // Compared exactly rather than within a tolerance: these are the same
      // double, copied — the last point of one leg IS the first point of the
      // next — and a tolerance here would start deleting real road geometry
      // where a route doubles back on a cul-de-sac.
      if (!out.empty() && out.back().lat == p.lat && out.back().lon == p.lon) {
        continue;
      }
      out.push_back(p);
    }
  }
  return out;
}

std::vector<std::string> RouteStore::ProfileNames() const {
  return planner_->profile_names();
}

std::shared_ptr<const fv::routing::RoadGraphNetwork> RouteStore::EnsureRoadNetwork(
    fv::Status* status) {
  // The graph is the planner's, loaded by whichever of the two asks first: a
  // rider who routes before pressing GPS has already paid for it, and a rider
  // who does not pays here. Either way there is one graph.
  const fv::Status s = planner_->EnsureGraph();
  if (status != nullptr) *status = s;
  if (!s.ok()) {
    network_.reset();
    return nullptr;
  }
  const std::shared_ptr<const fv::routing::RoadGraph> graph = planner_->graph();
  if (graph == nullptr) {
    if (status != nullptr) {
      *status = fv::Status::Error(fv::kInvalidArg, "no road graph loaded");
    }
    network_.reset();
    return nullptr;
  }
  // Rebuilt only when the graph underneath has actually been replaced — a
  // `SetGraphPath` on the planner. Comparing the pointers is what makes this
  // cheap enough to call on every entry into GPS mode.
  if (network_ != nullptr && network_->graph() == graph) return network_;

  fv::routing::RoadNetworkOptions options;
  options.filter = fv::routing::RoadSnapFilter::kAll;  // see the header
  network_ = std::make_shared<fv::routing::RoadGraphNetwork>(graph, options);
  return network_;
}

// ---------------------------------------------------------------------------
// P11 — where a point is, in words
// ---------------------------------------------------------------------------

namespace {

// `RoadClassName` hands back the OSM tag value, which is how the class is
// spelled in a file: underscored. `living_street` on a button is a tag leaking
// into a sentence, so the underscores become spaces and nothing else changes —
// no capitalisation, because "Cycleway" would read as a road called Cycleway
// beside the real names this sits among.
std::string PrettyClassName(fv::routing::RoadClass klass) {
  const char* raw = fv::routing::RoadClassName(klass);
  if (raw == nullptr) return std::string();
  std::string out(raw);
  for (char& c : out) {
    if (c == '_') c = ' ';
  }
  return out;
}

}  // namespace

PlaceDescription RouteStore::DescribePoint(const fv::GeoPoint& p, double max_m,
                                           const std::string& profile,
                                           bool remember) {
  PlaceDescription out;

  // A pack with no graph, or one that will not load. Not an error here: the
  // caller is labelling a button, and "No usable path" is the truthful label
  // for a phone that has no roads to offer.
  const std::shared_ptr<const fv::routing::RoadGraphNetwork> network =
      EnsureRoadNetwork();
  if (network == nullptr) return out;
  const std::shared_ptr<const fv::routing::RoadGraph> graph = network->graph();
  if (graph == nullptr) return out;

  // The options the NEXT REPLAN would use, built by the planner rather than
  // assembled here — see the header. An empty profile is the document's own,
  // which is what the point editor asks with.
  fv::RoutePlanOptions request;
  request.profile = profile.empty() ? overlay_->profile() : profile;
  request.overrides = OverridesFor(request.profile);
  fv::routing::RouteOptions options;
  if (!planner_->BuildOptions(request, &options).ok()) {
    // A profile the rule file does not define. The router reports this on the
    // route itself (once, per P5), and a label is not the place to say it a
    // second time — but naming a road the rules cannot price would be a
    // guess, so this answers "nothing usable" instead.
    return out;
  }

  std::vector<fv::RoadCandidate> candidates;
  network->QueryNear(p, max_m, &candidates);

  const fv::RoadCandidate* best = nullptr;
  const fv::RoadCandidate* remembered = nullptr;
  for (const fv::RoadCandidate& c : candidates) {
    if (c.arc > 0xFFFFFFFFull) continue;  // not an index this graph could hold
    if (!fv::routing::ArcUsable(graph->arc(static_cast<uint32_t>(c.arc)),
                                options)) {
      continue;
    }
    if (best == nullptr || c.distance_m < best->distance_m) best = &c;
    if (remember && c.arc == described_arc_) remembered = &c;
  }
  if (best == nullptr) {
    // Nothing in range clears the memory: a rider who drags out over the
    // water and back onto a different street should get that street, not the
    // one they left. The margin is for a wobble, not a journey.
    if (remember) described_arc_ = fv::kNoRoadArc;
    return out;
  }

  // The road named last wins ties and near-ties, so the button does not blink
  // while it is being read.
  const fv::RoadCandidate& chosen =
      (remembered != nullptr &&
       remembered->distance_m <= best->distance_m + describe_stay_bonus_m_)
          ? *remembered
          : *best;

  out.usable = true;
  out.arc = chosen.arc;
  out.distance_m = chosen.distance_m;
  if (!chosen.name.empty()) {
    out.name = chosen.name;
    out.named = true;
  } else {
    out.name = PrettyClassName(
        graph->arc(static_cast<uint32_t>(chosen.arc)).klass);
    // A usable arc of a class with no name at all is not a case this graph
    // has — every routable class has a tag value — but an empty label on a
    // button is worse than the numbers were, so it falls all the way back.
    if (out.name.empty()) out.usable = false;
  }
  if (remember) described_arc_ = out.usable ? out.arc : fv::kNoRoadArc;
  return out;
}


RoadInfo RouteStore::DescribeRoad(const fv::GeoPoint& p, double max_m) {
  RoadInfo out;
  const std::shared_ptr<const fv::routing::RoadGraphNetwork> network = EnsureRoadNetwork();
  if (network == nullptr) return out;
  const std::shared_ptr<const fv::routing::RoadGraph> graph = network->graph();
  if (graph == nullptr) return out;

  std::vector<fv::RoadCandidate> candidates;
  network->QueryNear(p, max_m, &candidates);
  // A sidewalk or footpath beside a street is a few metres nearer the finger
  // than the street's centre line; the street is what was tapped.
  auto walkway = [&](const fv::RoadCandidate& c) {
    switch (graph->arc(static_cast<uint32_t>(c.arc)).klass) {
      case fv::routing::RoadClass::kFootway:
      case fv::routing::RoadClass::kPath:
      case fv::routing::RoadClass::kPedestrian:
      case fv::routing::RoadClass::kSteps:
        return true;
      default:
        return false;
    }
  };
  constexpr double kWalkwayYieldM = 15.0;
  auto key = [&](const fv::RoadCandidate& c) {
    return c.distance_m + (walkway(c) ? kWalkwayYieldM : 0.0);
  };
  const fv::RoadCandidate* best = nullptr;
  for (const fv::RoadCandidate& c : candidates) {
    if (c.arc > 0xFFFFFFFFull) continue;
    if (best == nullptr || key(c) < key(*best)) best = &c;
  }
  if (best == nullptr) return out;

  const uint32_t index = static_cast<uint32_t>(best->arc);
  const fv::routing::RoadArc& arc = graph->arc(index);
  out.found = true;
  out.arc = arc;
  out.arc_index = index;
  out.name = best->name;
  out.class_name = PrettyClassName(arc.klass);
  out.distance_m = best->distance_m;
  out.bearing_deg = best->bearing_deg;
  if (graph->has_elevation() && arc.length_m > 0.0f) {
    const double rise = graph->node_elevation_m(arc.target) -
                        graph->node_elevation_m(graph->ArcSource(index));
    out.has_elevation = true;
    out.grade_pct = 100.0 * rise / arc.length_m;
  }
  return out;
}

namespace {

/// Elevation at `along_m` on a profile ordered by distance; clamps at the ends.
double ElevationAt(const std::vector<fv::routing::ElevationPoint>& profile, double along_m) {
  if (along_m <= profile.front().along_m) return profile.front().elev_m;
  if (along_m >= profile.back().along_m) return profile.back().elev_m;
  const auto hi = std::lower_bound(
      profile.begin(), profile.end(), along_m,
      [](const fv::routing::ElevationPoint& e, double d) { return e.along_m < d; });
  const auto lo = hi - 1;
  const double span = hi->along_m - lo->along_m;
  if (span <= 0.0) return hi->elev_m;
  return lo->elev_m + (along_m - lo->along_m) / span * (hi->elev_m - lo->elev_m);
}

}  // namespace

RouteSpot RouteStore::RouteSpotNear(const fv::GeoPoint& p, double max_m) const {
  RouteSpot out;
  if (straight_legs_ || !overlay_->has_plan()) return out;
  const fv::RoutePlan& plan = overlay_->plan();
  const std::vector<fv::GeoPoint> path = PathOf(plan);
  if (path.size() < 2 || !(plan.length_m > 0.0)) return out;

  // Local flat metres about the tap: a route spans kilometres, not degrees.
  constexpr double kMPerDegLat = 111320.0;
  const double m_per_deg_lon = kMPerDegLat * std::cos(p.lat * M_PI / 180.0);
  auto x_of = [&](const fv::GeoPoint& g) { return (g.lon - p.lon) * m_per_deg_lon; };
  auto y_of = [&](const fv::GeoPoint& g) { return (g.lat - p.lat) * kMPerDegLat; };

  double walked = 0.0;
  double best_d2 = max_m * max_m;
  double best_along = -1.0;
  fv::GeoPoint best_point;
  for (size_t i = 0; i + 1 < path.size(); ++i) {
    const double ax = x_of(path[i]), ay = y_of(path[i]);
    const double dx = x_of(path[i + 1]) - ax, dy = y_of(path[i + 1]) - ay;
    const double len2 = dx * dx + dy * dy;
    double t = len2 > 0.0 ? -(ax * dx + ay * dy) / len2 : 0.0;
    t = std::clamp(t, 0.0, 1.0);
    const double qx = ax + t * dx, qy = ay + t * dy;
    const double d2 = qx * qx + qy * qy;
    const double len = std::sqrt(len2);
    // Strictly nearer: where a route doubles back, the first pass wins a tie.
    if (d2 < best_d2) {
      best_d2 = d2;
      best_along = walked + t * len;
      best_point = fv::GeoPoint{path[i].lat + t * (path[i + 1].lat - path[i].lat),
                                path[i].lon + t * (path[i + 1].lon - path[i].lon)};
    }
    walked += len;
  }
  if (best_along < 0.0 || !(walked > 0.0)) return out;

  out.found = true;
  out.length_m = plan.length_m;
  out.seconds = plan.seconds;
  // The flat measure and the router's length agree to a rounding; the router's
  // is what the sheet shows, so the spot is scaled onto it.
  out.along_m = best_along / walked * plan.length_m;
  out.distance_m = std::sqrt(best_d2);
  out.point = best_point;

  double road_start = 0.0, secs = 0.0;
  out.seconds_from_start = plan.seconds * (out.along_m / plan.length_m);
  if (!plan.roads.empty()) {
    for (const fv::routing::RouteLeg& road : plan.roads) {
      if (out.along_m <= road_start + road.length_m || &road == &plan.roads.back()) {
        const double f =
            road.length_m > 0.0 ? std::clamp((out.along_m - road_start) / road.length_m, 0.0, 1.0)
                                : 1.0;
        out.seconds_from_start = std::min(secs + f * road.seconds, plan.seconds);
        break;
      }
      road_start += road.length_m;
      secs += road.seconds;
    }
  }

  if (plan.has_elevation && plan.elevation.size() >= 2) {
    constexpr double kHalfWindowM = 25.0;
    const double a = std::max(0.0, out.along_m - kHalfWindowM);
    const double b = std::min(plan.length_m, out.along_m + kHalfWindowM);
    if (b > a) {
      out.has_elevation = true;
      out.grade_pct = 100.0 * (ElevationAt(plan.elevation, b) - ElevationAt(plan.elevation, a)) /
                      (b - a);
    }
  }
  return out;
}


// ---------------------------------------------------------------------------
// Dragging a waypoint
// ---------------------------------------------------------------------------

RouteStore::WaypointHit RouteStore::WaypointNear(fv::PixelPoint p,
                                                 double tolerance_px) const {
  WaypointHit out;
  if (!overlay_->has_projection()) return out;

  std::vector<fv::app::HitItem> hits;
  overlay_->HitTestPoint(overlay_->last_projection(), p,
                         tolerance_px > 0.0 ? tolerance_px : 0.0, hits);
  if (hits.empty()) return out;

  // Nearest wins with no ambiguity question, the same rule the point set's
  // tap follows. Two waypoints close enough to sit under one thumb are a
  // route the rider is about to zoom into, and a dialog asking which they
  // meant is a dialog in the middle of a gesture.
  const fv::app::HitItem* best = &hits.front();
  for (const fv::app::HitItem& h : hits) {
    if (h.distance_px < best->distance_px) best = &h;
  }
  out.found = true;
  // The overlay puts the waypoint's own label in the tool tip; the feature id
  // beside it is a number minted for search, and a label is what every edit in
  // `RouteEditSession` is addressed by.
  out.label = best->hint.tool_tip;
  out.distance_px = best->distance_px;
  return out;
}

void RouteStore::SetDragSnapTolerancePx(double px) {
  overlay_->edit().SetSnapTolerancePx(px);
}

namespace {

// Where a labelled waypoint is right now, or `false` if it is not there.
bool PositionOf(const fv::RouteOverlay& ov, const std::string& label,
                fv::GeoPoint* out) {
  for (const fv::RouteWaypoint& w : ov.waypoints()) {
    if (w.label != label) continue;
    *out = w.position;
    return true;
  }
  return false;
}

}  // namespace

bool RouteStore::BeginWaypointDrag(const std::string& label,
                                   fv::PixelPoint at) {
  if (!overlay_->edit().BeginDrag(label, at)) return false;
  // The halo is the only acknowledgement this gesture can give: a long press
  // that grabs something and looks identical to one that missed is a gesture
  // nobody trusts. G4 already draws a selected waypoint with a halo, so
  // selecting it is the acknowledgement at no cost in new drawing code. It is
  // dropped again on release.
  overlay_->SetSelected(label);
  drag_follows_roads_ = drag_replan_budget_ms_ > 0.0;
  drag_label_ = label;
  drag_moved_ = false;
  return true;
}

bool RouteStore::DragWaypointTo(fv::PixelPoint at) {
  if (!overlay_->edit().dragging()) return false;

  // Whether anything moved is asked of the document, not the gesture.
  // `RouteEditSession` has a click/drag threshold of its own, and a `DragTo`
  // off the projection holds position deliberately, so both arrive here as
  // the waypoint being where it was, which is what a replan cares about.
  fv::GeoPoint before{};
  const bool had = PositionOf(*overlay_, drag_label_, &before);
  if (!overlay_->edit().DragTo(at)) return false;
  fv::GeoPoint now{};
  if (!had || !PositionOf(*overlay_, drag_label_, &now)) return true;
  if (now.lat == before.lat && now.lon == before.lon) return true;
  drag_moved_ = true;

  if (!drag_follows_roads_) return true;
  PlanNow();
  if (last_plan_ms_ > drag_replan_budget_ms_) {
    // One overrun ends live following for this drag, not retried on the next
    // move: a plan too slow once will be too slow three pixels away, and a
    // drag alternating between road geometry and straight legs is worse to
    // watch than one that stays straight.
    drag_follows_roads_ = false;
  }
  return true;
}

RouteSnapshot RouteStore::EndWaypointDrag(fv::PixelPoint at) {
  if (!overlay_->edit().dragging()) return Snapshot();

  // The release position is committed by `EndDrag` itself, which calls back
  // into `DragTo`, so this goes through this class's own move and the
  // did-it-move bookkeeping catches a release that landed where the press
  // did.
  fv::GeoPoint before{};
  const bool had = PositionOf(*overlay_, drag_label_, &before);
  overlay_->edit().EndDrag(at);
  fv::GeoPoint now{};
  if (had && PositionOf(*overlay_, drag_label_, &now) &&
      (now.lat != before.lat || now.lon != before.lon)) {
    drag_moved_ = true;
  }
  overlay_->SetSelected(std::string());

  // A press that grabbed and let go is not an edit. Nothing moved, so nothing
  // is replanned and nothing is written: a document rewritten on every touch
  // has an mtime that lies about when the route last changed.
  if (!drag_moved_) return Snapshot();

  // Otherwise, always, whatever the drag showed. This is the frame that
  // decides what the rider is left looking at and what goes on disk, and it is
  // the one plan in the whole gesture that is not allowed to be skipped for
  // being slow.
  PlanNow();
  Persist();
  return Snapshot();
}

RouteSnapshot RouteStore::CancelWaypointDrag() {
  if (!overlay_->edit().dragging()) return Snapshot();
  overlay_->edit().CancelDrag();
  overlay_->SetSelected(std::string());
  if (!drag_moved_) return Snapshot();
  drag_moved_ = false;

  // The waypoints are back where they started, but the PLAN is not: every
  // `MoveTo` on the way out dropped it, and a cancel that left the route drawn
  // as straight legs would look exactly like a cancel that failed. Nothing is
  // written — the document on disk was never touched.
  PlanNow();
  return Snapshot();
}

bool RouteStore::dragging_waypoint() const {
  return overlay_->edit().dragging();
}

std::string RouteStore::dragged_waypoint() const {
  return overlay_->edit().drag_label();
}

}  // namespace pippin
