// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * Live replan while a waypoint of a calculated route is dragged: the leg
 * planner and splice, the worker's latest-wins rule, the preview, release
 * and Escape. The Kiawah tests skip without testdata/OSM/kiawah.fvroad; the
 * Atlanta bench is disabled by default and skips without atlanta.fvroad.
 */

#include "fv_route_edit.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <thread>

#include "fvkit/canvas/cpu_canvas.h"

namespace {

using fv::GeoPoint;
using fv::MapProjection;
using fv::PixelPoint;
using fv::RouteOverlay;
using fv::RoutePlan;
using fv::RoutePlanner;
using fv::RoutePlanOptions;
using fv::RouteWaypoint;
using Legs = std::vector<std::vector<GeoPoint>>;

std::string GraphPath(const char* name) {
  const char* env = std::getenv("FVW_TESTDATA_DIR");
  const std::filesystem::path p =
      std::filesystem::path(env != nullptr ? env : "testdata") / "OSM" / name;
  return std::filesystem::exists(p) ? p.string() : std::string();
}

MapProjection KiawahProj() {
  MapProjection p;
  p.SetSurfaceSize(800, 600);
  p.SetCenter({32.5987, -80.1130});
  p.SetScale(50000.0);
  return p;
}

std::vector<RouteWaypoint> ThreeWaypoints() {
  return {{"A", {32.6044007, -80.1083007}},
          {"B", {32.5985000, -80.1120000}},
          {"C", {32.5930000, -80.1180000}}};
}

void DrawOnce(RouteOverlay& ov, const MapProjection& proj) {
  ov.SetShowLabels(false);
  ov.SetShowStatus(false);  // text needs a font
  fv::CpuCanvas canvas(proj.SurfaceSize().width, proj.SurfaceSize().height);
  ASSERT_TRUE(ov.OnDraw(proj, canvas).ok());
}

PixelPoint PixelOf(const MapProjection& proj, const GeoPoint& g) {
  double x = 0, y = 0;
  EXPECT_TRUE(proj.GeoToSurface(g, &x, &y).ok());
  return PixelPoint{static_cast<int>(x + 0.5), static_cast<int>(y + 0.5)};
}

std::vector<GeoPoint> Stops(const RouteOverlay& ov) {
  std::vector<GeoPoint> out;
  for (const RouteWaypoint& w : ov.waypoints()) out.push_back(w.position);
  return out;
}

bool SameLegs(const Legs& a, const Legs& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i].size() != b[i].size()) return false;
    for (size_t k = 0; k < a[i].size(); ++k)
      if (a[i][k].lat != b[i][k].lat || a[i][k].lon != b[i][k].lon) return false;
  }
  return true;
}

/// A three-waypoint Kiawah route followed by bicycle and drawn once.
struct KiawahRoute {
  explicit KiawahRoute(const std::string& graph) : planner(graph, FV_ROUTE_RULES_FILE) {
    ov.SetPlanner(&planner);
    ov.SetWaypoints(ThreeWaypoints());
    ov.edit().FollowRoadsByBicycle();
    ov.set_dirty(false);
  }
  RoutePlanner planner;
  RouteOverlay ov{"Route1"};
  MapProjection proj = KiawahProj();
};

#define KIAWAH_OR_SKIP(r)                                              \
  const std::string graph_path = GraphPath("kiawah.fvroad");           \
  if (graph_path.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.fvroad"; \
  KiawahRoute r(graph_path);                                           \
  ASSERT_TRUE(r.ov.has_plan()) << r.ov.status();                       \
  ASSERT_EQ(r.ov.plan().legs.size(), 2u);                              \
  DrawOnce(r.ov, r.proj)

/// Waits for the query in flight and takes its result.
bool Settle(RouteOverlay& ov) {
  ov.edit().WaitForDragQuery();
  return ov.edit().PollDrag();
}

}  // namespace

TEST(RouteLegSplice, ReplacesInPlaceAndKeepsTheRest) {
  const GeoPoint a{0, 0}, b{1, 1}, c{2, 2}, d{3, 3};
  const Legs base{{a, b}, {b, c}, {c, d}};
  const Legs out = fv::SpliceLegs(base, 1, {{b, d, c}});
  ASSERT_EQ(out.size(), 3u);
  EXPECT_TRUE(SameLegs({out[0]}, {base[0]}));
  EXPECT_EQ(out[1].size(), 3u);
  EXPECT_TRUE(SameLegs({out[2]}, {base[2]}));
  EXPECT_EQ(fv::SpliceLegs(base, 2, {{c, d}, {d, a}}).size(), 4u);
}

TEST(RouteLegSplice, PlanLegsAroundPlansTheLegsBesideAStop) {
  const std::string graph = GraphPath("kiawah.fvroad");
  if (graph.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.fvroad";
  RoutePlanner planner(graph, FV_ROUTE_RULES_FILE);
  std::vector<GeoPoint> stops;
  for (const RouteWaypoint& w : ThreeWaypoints()) stops.push_back(w.position);
  RoutePlanOptions options;
  options.profile = "bicycle";

  EXPECT_EQ(planner.PlanLegsAround(stops, 0, options).legs.size(), 1u);
  EXPECT_EQ(planner.PlanLegsAround(stops, 1, options).legs.size(), 2u);
  const RoutePlan last = planner.PlanLegsAround(stops, 2, options);
  ASSERT_EQ(last.legs.size(), 1u);
  EXPECT_TRUE(SameLegs(last.legs, planner.Plan({stops[1], stops[2]}, options).legs));
  EXPECT_FALSE(planner.PlanLegsAround(stops, 3, options).error.ok());
}

TEST(RouteLegSplice, ThePlannerServesTwoThreadsAtOnce) {
  const std::string graph = GraphPath("kiawah.fvroad");
  if (graph.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.fvroad";
  RoutePlanner planner(graph, FV_ROUTE_RULES_FILE);
  std::vector<GeoPoint> stops;
  for (const RouteWaypoint& w : ThreeWaypoints()) stops.push_back(w.position);
  RoutePlanOptions options;
  options.profile = "bicycle";

  // Both threads race to load the graph and poll the rules.
  RoutePlan on_worker;
  std::thread worker([&] { on_worker = planner.PlanLegsAround(stops, 1, options); });
  const RoutePlan here = planner.Plan(stops, options);
  (void)planner.rules_error();
  worker.join();
  ASSERT_TRUE(here.found);
  ASSERT_TRUE(on_worker.found);
  EXPECT_TRUE(SameLegs(on_worker.legs, planner.PlanLegsAround(stops, 1, options).legs));
}

TEST(RouteDragReplan, LegsShowAsGhostsUntilTheirResultArrives) {
  KIAWAH_OR_SKIP(r);
  const Legs before = r.ov.plan().legs;
  const PixelPoint at = PixelOf(r.proj, r.ov.waypoints()[1].position);
  fv::MouseEvent press;
  press.x = at.x;
  press.y = at.y;
  ASSERT_TRUE(r.ov.OnMouseDown(press));
  EXPECT_EQ(r.ov.selected(), "B");
  ASSERT_TRUE(r.ov.edit().DragTo({at.x + 15, at.y + 10}));

  ASSERT_TRUE(r.ov.has_drag_preview());
  EXPECT_FALSE(r.ov.has_plan());
  const fv::RouteDragPreview& ghost = r.ov.drag_preview();
  ASSERT_EQ(ghost.legs.size(), 2u);
  EXPECT_TRUE(ghost.is_bicycle);
  const GeoPoint dragged = r.ov.waypoints()[1].position;
  for (size_t i = 0; i < 2; ++i) {
    EXPECT_TRUE(ghost.pending[i]);
    EXPECT_EQ(ghost.legs[i].size(), 2u);  // straight between the stops
  }
  EXPECT_EQ(ghost.legs[0].back().lat, dragged.lat);
  EXPECT_EQ(ghost.legs[1].front().lon, dragged.lon);

  EXPECT_TRUE(Settle(r.ov));
  const fv::RouteDragPreview& road = r.ov.drag_preview();
  ASSERT_EQ(road.legs.size(), 2u);
  EXPECT_FALSE(road.pending[0]);
  EXPECT_FALSE(road.pending[1]);
  EXPECT_GT(road.legs[0].size(), 2u);
  RoutePlanOptions options = r.ov.PlanOptionsFor(r.ov.edit().BicycleOptions());
  EXPECT_TRUE(SameLegs(road.legs, r.planner.PlanLegsAround(Stops(r.ov), 1, options).legs));
  EXPECT_FALSE(r.ov.edit().drag_replan_pending());
  // The committed plan's legs are not the preview.
  EXPECT_FALSE(SameLegs(road.legs, before));
  r.ov.edit().EndDrag({at.x + 15, at.y + 10});
}

TEST(RouteDragReplan, AnEndWaypointReplansItsOneLegAndKeepsTheOther) {
  KIAWAH_OR_SKIP(r);
  const Legs before = r.ov.plan().legs;
  const PixelPoint at = PixelOf(r.proj, r.ov.waypoints()[2].position);
  ASSERT_TRUE(r.ov.edit().BeginDrag("C", at));
  ASSERT_TRUE(r.ov.edit().DragTo({at.x - 12, at.y + 8}));
  const fv::RouteDragPreview& ghost = r.ov.drag_preview();
  ASSERT_EQ(ghost.legs.size(), 2u);
  EXPECT_FALSE(ghost.pending[0]);
  EXPECT_TRUE(ghost.pending[1]);
  EXPECT_TRUE(SameLegs({ghost.legs[0]}, {before[0]}));
  EXPECT_TRUE(Settle(r.ov));
  EXPECT_FALSE(r.ov.drag_preview().pending[1]);
  EXPECT_TRUE(SameLegs({r.ov.drag_preview().legs[0]}, {before[0]}));
  r.ov.edit().CancelDrag();
}

TEST(RouteDragReplan, AResultForAPositionThePointerHasLeftIsDropped) {
  KIAWAH_OR_SKIP(r);
  const PixelPoint at = PixelOf(r.proj, r.ov.waypoints()[1].position);
  ASSERT_TRUE(r.ov.edit().BeginDrag("B", at));
  ASSERT_TRUE(r.ov.edit().DragTo({at.x + 10, at.y}));  // starts the first query
  ASSERT_TRUE(r.ov.edit().DragTo({at.x + 25, at.y + 15}));

  // The first query's result is for the earlier position: not shown, and the
  // next query starts from the newest one.
  EXPECT_FALSE(Settle(r.ov));
  EXPECT_TRUE(r.ov.drag_preview().pending[0]);
  EXPECT_TRUE(r.ov.edit().drag_replan_pending());

  EXPECT_TRUE(Settle(r.ov));
  EXPECT_FALSE(r.ov.drag_preview().pending[0]);
  const RoutePlanOptions options = r.ov.PlanOptionsFor(r.ov.edit().BicycleOptions());
  EXPECT_TRUE(SameLegs(r.ov.drag_preview().legs,
                       r.planner.PlanLegsAround(Stops(r.ov), 1, options).legs));
  r.ov.edit().EndDrag({at.x + 25, at.y + 15});
}

TEST(RouteDragReplan, ADragEndingAtAPointGivesTheFullReplanThere) {
  KIAWAH_OR_SKIP(r);
  const std::vector<RouteWaypoint> start = r.ov.waypoints();
  const PixelPoint at = PixelOf(r.proj, r.ov.waypoints()[1].position);
  ASSERT_TRUE(r.ov.edit().BeginDrag("B", at));
  for (int step = 5; step <= 30; step += 5) {
    r.ov.edit().DragTo({at.x + step, at.y + step / 2});
    r.ov.edit().PollDrag();
  }
  // Released with a query possibly still running: its result is discarded.
  ASSERT_TRUE(r.ov.edit().EndDrag({at.x + 30, at.y + 15}));
  EXPECT_FALSE(r.ov.has_drag_preview());
  ASSERT_TRUE(r.ov.has_plan());
  EXPECT_FALSE(Settle(r.ov));
  EXPECT_FALSE(r.ov.has_drag_preview());

  RouteOverlay fresh("Fresh");
  fresh.SetPlanner(&r.planner);
  fresh.SetWaypoints(r.ov.waypoints());
  fresh.edit().FollowRoadsByBicycle();
  EXPECT_TRUE(SameLegs(r.ov.plan().legs, fresh.plan().legs));
  EXPECT_EQ(r.ov.plan().status, fresh.plan().status);
  EXPECT_TRUE(r.ov.is_dirty());

  // One undo entry for the whole drag.
  ASSERT_TRUE(r.ov.edit().CanUndo());
  r.ov.Undo();
  EXPECT_FALSE(r.ov.edit().CanUndo());
  EXPECT_EQ(r.ov.waypoints()[1].position.lat, start[1].position.lat);
  EXPECT_EQ(r.ov.waypoints()[1].position.lon, start[1].position.lon);
}

TEST(RouteDragReplan, EscapeRestoresTheWaypointsAndThePlan) {
  KIAWAH_OR_SKIP(r);
  const std::vector<RouteWaypoint> start = r.ov.waypoints();
  const RoutePlan plan = r.ov.plan();
  const PixelPoint at = PixelOf(r.proj, r.ov.waypoints()[1].position);
  ASSERT_TRUE(r.ov.edit().BeginDrag("B", at));
  r.ov.edit().DragTo({at.x + 20, at.y + 20});
  Settle(r.ov);
  r.ov.edit().DragTo({at.x + 30, at.y + 20});

  fv::KeyEvent esc;
  esc.key = fv::Key::kEscape;
  EXPECT_TRUE(r.ov.OnKeyDown(esc));
  EXPECT_FALSE(r.ov.edit().dragging());
  EXPECT_EQ(r.ov.waypoints()[1].position.lat, start[1].position.lat);
  EXPECT_EQ(r.ov.waypoints()[1].position.lon, start[1].position.lon);
  ASSERT_TRUE(r.ov.has_plan());
  EXPECT_FALSE(r.ov.has_drag_preview());
  EXPECT_TRUE(SameLegs(r.ov.plan().legs, plan.legs));
  EXPECT_EQ(r.ov.plan().status, plan.status);
  EXPECT_EQ(r.ov.plan().maneuvers.size(), plan.maneuvers.size());
  EXPECT_FALSE(r.ov.edit().CanUndo());
  EXPECT_FALSE(r.ov.is_dirty());
  // The query in flight at Escape is discarded.
  EXPECT_FALSE(Settle(r.ov));
  EXPECT_TRUE(r.ov.has_plan());
}

TEST(RouteDragReplan, AStraightRouteDragsWithoutAPlan) {
  const std::string graph = GraphPath("kiawah.fvroad");
  if (graph.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.fvroad";
  RoutePlanner planner(graph, FV_ROUTE_RULES_FILE);
  RouteOverlay ov("Route1");
  ov.SetPlanner(&planner);
  ov.SetWaypoints(ThreeWaypoints());
  const MapProjection proj = KiawahProj();
  DrawOnce(ov, proj);

  const PixelPoint at = PixelOf(proj, ov.waypoints()[1].position);
  ASSERT_TRUE(ov.edit().BeginDrag("B", at));
  ov.edit().DragTo({at.x + 20, at.y + 20});
  EXPECT_FALSE(ov.has_drag_preview());
  EXPECT_FALSE(ov.edit().drag_replan_pending());
  EXPECT_FALSE(Settle(ov));
  ASSERT_TRUE(ov.edit().EndDrag({at.x + 20, at.y + 20}));
  EXPECT_FALSE(ov.has_plan());
  EXPECT_FALSE(ov.has_drag_preview());
  EXPECT_NE(ov.waypoints()[1].position.lat, ThreeWaypoints()[1].position.lat);
  EXPECT_FALSE(planner.graph_loaded());
}

TEST(RouteDragReplan, PauseModeWaitsForThePointerToRest) {
  KIAWAH_OR_SKIP(r);
  r.ov.edit().SetDragReplanPauseMs(60000);
  const PixelPoint at = PixelOf(r.proj, r.ov.waypoints()[1].position);
  ASSERT_TRUE(r.ov.edit().BeginDrag("B", at));
  r.ov.edit().DragTo({at.x + 20, at.y + 20});
  EXPECT_FALSE(Settle(r.ov));
  EXPECT_FALSE(Settle(r.ov));
  EXPECT_TRUE(r.ov.drag_preview().pending[0]);

  r.ov.edit().SetDragReplanPauseMs(1);
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  EXPECT_FALSE(r.ov.edit().PollDrag());  // starts the query
  EXPECT_TRUE(Settle(r.ov));
  EXPECT_FALSE(r.ov.drag_preview().pending[0]);
  r.ov.edit().EndDrag({at.x + 20, at.y + 20});
}

// Leg replan time on the Atlanta graph, City Rules, bicycle avoiding hills:
// one ~10 km leg, and a dragged middle stop with two ~5 km legs.
TEST(RouteDragReplanBench, DISABLED_AtlantaLegReplan) {
  const std::string graph = GraphPath("atlanta.fvroad");
  if (graph.empty()) GTEST_SKIP() << "no testdata/OSM/atlanta.fvroad";
  RoutePlanner planner(graph, FV_ROUTE_CITY_RULES_FILE);
  ASSERT_TRUE(planner.EnsureGraph().ok());
  RoutePlanOptions options;
  options.profile = "bicycle";
  options.avoid_hills = true;

  const GeoPoint south{33.7490, -84.3880}, north{33.8180, -84.3650};
  const GeoPoint middle{33.7840, -84.3770};
  auto time_ms = [&](const std::vector<GeoPoint>& stops, size_t index, double* km) {
    RoutePlan plan = planner.PlanLegsAround(stops, index, options);  // warm
    const int runs = 10;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < runs; ++i) plan = planner.PlanLegsAround(stops, index, options);
    const auto t1 = std::chrono::steady_clock::now();
    *km = plan.length_m / 1000.0;
    EXPECT_TRUE(plan.found) << plan.status;
    return std::chrono::duration<double, std::milli>(t1 - t0).count() / runs;
  };
  double km1 = 0, km2 = 0;
  const double one = time_ms({south, north}, 1, &km1);
  const double two = time_ms({south, middle, north}, 1, &km2);
  std::printf("[ bench    ] one leg %.1f km: %.1f ms; two legs around a stop %.1f km: %.1f ms\n",
              km1, one, km2, two);
}
