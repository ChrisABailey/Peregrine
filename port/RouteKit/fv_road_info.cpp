// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_road_info.h"

#include <cmath>
#include <cstdio>

namespace fv {

using routing::BikeProvision;
using routing::BikeRoute;
using routing::RoadArc;
using routing::RoadCrossing;
using routing::RoadGraph;
using routing::RoadSurface;

namespace {

std::string Fixed(double v, int places) {
  char buf[32];
  std::snprintf(buf, sizeof buf, "%.*f", places, v);
  return buf;
}

const char* ProvisionText(BikeProvision b) {
  switch (b) {
    case BikeProvision::kSharedLane: return "shared lane";
    case BikeProvision::kLane: return "painted lane";
    case BikeProvision::kTrack: return "protected track";
    case BikeProvision::kNone: break;
  }
  return "none";
}

const char* BikeRouteText(BikeRoute r) {
  switch (r) {
    case BikeRoute::kLocal: return "local";
    case BikeRoute::kRegional: return "regional";
    case BikeRoute::kNational: return "national";
    case BikeRoute::kNone: break;
  }
  return "";
}

const char* SurfaceText(RoadSurface s) {
  switch (s) {
    case RoadSurface::kPaved: return "paved";
    case RoadSurface::kCompacted: return "compacted";
    case RoadSurface::kRough: return "rough";
    case RoadSurface::kUnknown: break;
  }
  return "not tagged";
}

const char* CrossingText(RoadCrossing c) {
  switch (c) {
    case RoadCrossing::kSecondary: return "secondary";
    case RoadCrossing::kPrimary: return "primary";
    case RoadCrossing::kTrunk: return "trunk";
    case RoadCrossing::kNone: break;
  }
  return "";
}

std::string Access(bool allowed, bool is_private) {
  if (!allowed) return "no";
  return is_private ? "private" : "yes";
}

/// The arc stored at `from`'s mirror: leaves `to` for `from` along the same shape.
const RoadArc* Twin(const RoadGraph& g, uint32_t from, uint32_t to, const RoadArc& a) {
  for (uint32_t i = g.arc_begin(to); i < g.arc_end(to); ++i) {
    const RoadArc& b = g.arc(i);
    if (b.target == from && b.geom_begin == a.geom_begin && b.geom_count == a.geom_count &&
        b.name == a.name)
      return &b;
  }
  return nullptr;
}

std::string NodeText(const RoadGraph& g, uint32_t n) {
  std::string s = "#" + std::to_string(n);
  if (g.node(n).osm_id != 0) s += " (OSM node " + std::to_string(g.node(n).osm_id) + ")";
  s += ", " + app::FormatInfoPosition(g.location(n));
  if (g.has_elevation()) s += ", " + Fixed(g.node_elevation_m(n), 1) + " m";
  return s;
}

}  // namespace

void AppendRoadArcRows(const RoadGraph& g, const RoadGraph::ArcSnap& snap,
                       const std::string& section, std::vector<app::InfoRow>* rows) {
  if (rows == nullptr || snap.arc >= g.arc_count()) return;
  auto add = [&](std::string key, std::string value) {
    rows->push_back(app::InfoRow{section, std::move(key), std::move(value)});
  };
  const RoadArc& a = g.arc(snap.arc);
  add("Name", a.name != 0 ? g.name(a.name) : std::string("(unnamed)"));
  add("Class", routing::RoadClassName(a.klass));
  add("Length", Fixed(snap.length_m, 1) + " m");
  add("From the point", Fixed(snap.distance_m, 1) + " m, " + Fixed(100.0 * snap.t(), 0) +
                            "% along");
  add("Speed", std::to_string(a.speed_kph) + " km/h" + (a.speed_posted() ? " (posted)" : " (assumed)"));
  if (a.lanes != 0) add("Lanes", std::to_string(a.lanes));
  add("Surface", SurfaceText(a.surface));
  add("Bicycle", Access(a.bicycle_allowed(), a.bicycle_private()) +
                     (a.bicycle_designated() ? ", designated" : ""));
  add("Foot", Access(a.foot_allowed(), a.foot_private()));
  add("Motor vehicle", Access(a.motor_vehicle_allowed(), a.motor_vehicle_private()));
  if (a.tolled()) add("Toll", "yes");
  if (a.structure()) add("Structure", "bridge or tunnel");
  if (a.golf_cartpath()) add("Golf", "cart path");
  if (a.golf_path()) add("Golf", "golfers' path");

  // Per-direction facts: this arc runs from -> to, its twin to -> from.
  const RoadArc* back = Twin(g, snap.from, snap.to, a);
  auto direction = [&](const RoadArc& d, uint32_t start, uint32_t end, bool permitted) {
    const std::string key = "#" + std::to_string(start) + " \xE2\x86\x92 #" + std::to_string(end);
    if (!permitted) {
      add(key, "no travel (one-way)");
      return;
    }
    std::string v = "bike " + std::string(ProvisionText(d.bike));
    if (d.bike_route != BikeRoute::kNone) v += ", " + std::string(BikeRouteText(d.bike_route)) + " bike route";
    if (g.has_elevation() && snap.length_m > 0) {
      const double rise = d.climb_m() - d.descent_m();
      v += ", climb " + Fixed(d.climb_m(), 1) + " m, descent " + Fixed(d.descent_m(), 1) +
           " m, grade " + Fixed(100.0 * rise / snap.length_m, 1) + "%";
    }
    if (d.signal) v += ", signal at the end";
    if (d.crossing != RoadCrossing::kNone) v += ", meets a " + std::string(CrossingText(d.crossing)) + " road";
    add(key, v);
  };
  direction(a, snap.from, snap.to, a.forward());
  if (back != nullptr) direction(*back, snap.to, snap.from, a.backward());
  else add("#" + std::to_string(snap.to) + " \xE2\x86\x92 #" + std::to_string(snap.from),
           a.backward() ? "permitted" : "no travel (one-way)");

  add("From node", NodeText(g, snap.from));
  add("To node", NodeText(g, snap.to));
  add("Arc", "#" + std::to_string(snap.arc));
}

}  // namespace fv
