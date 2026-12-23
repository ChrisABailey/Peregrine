// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * @file route_key_model_test.cpp
 * The Route Key window's model and the Desk's wiring: slider positions per
 * profile in the user settings, the planner pricing with them, replanning
 * routes on the adjusted profile, the route's colour-by and slope legend,
 * and the UI tick's polling of a live waypoint drag.
 */
#include "fv_desk_route_key.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "fv_desk_desk.h"
#include "fv_desk_fake.h"
#include "fv_desk_host.h"
#include "fv_desk_user_settings.h"
#include "fv_route_edit.h"
#include "fv_route_overlay.h"
#include "fv_route_planner.h"
#include "fvkit/canvas/cpu_canvas.h"
#include "fvkit/settings.h"

namespace {

using fv::GeoPoint;
using fv::RouteColoring;
using fv::RouteOverlay;
using fv::desk::FakeDesk;
using fv::desk::RouteKeyEntryGroup;
using fv::desk::RouteKeyInputs;
using fv::desk::RouteKeyModel;
using fv::desk::UserSettings;

const GeoPoint kRuddyTurnstone{32.6044007, -80.1083007};
const GeoPoint kBeachClub{32.59297596527702, -80.11767417454368};

/// Kiawah's road graph from the test data; "" when it is absent.
std::string KiawahGraph() {
  const char* env = std::getenv("FVW_TESTDATA_DIR");
  const std::filesystem::path p =
      std::filesystem::path(env != nullptr ? env : "testdata") / "OSM" / "kiawah.fvroad";
  std::error_code ec;
  return std::filesystem::exists(p, ec) ? p.string() : std::string();
}

std::shared_ptr<const fv::routing::RouteRules> KiawahRules() {
  std::shared_ptr<const fv::routing::RouteRules> rules;
  EXPECT_TRUE(fv::routing::RouteRules::Load(FV_ROUTE_BEACH_RULES_FILE, &rules).ok());
  return rules;
}

std::shared_ptr<const fv::MapLibreStyleEngine> PeregrineStyle() {
  auto style = std::make_shared<fv::MapLibreStyleEngine>();
  std::string error;
  EXPECT_TRUE(style->LoadFile(FV_OSM_STYLE_JSON, &error).ok()) << error;
  return style;
}

/// The first row whose slider adjusts `setting`; false when there is none.
bool FindSetting(const std::vector<RouteKeyEntryGroup>& groups, const std::string& setting,
                 size_t* group, size_t* row) {
  for (size_t g = 0; g < groups.size(); ++g)
    for (size_t r = 0; r < groups[g].rows.size(); ++r)
      if (groups[g].rows[r].row.setting_id == setting && !groups[g].rows[r].row.locked) {
        *group = g;
        *row = r;
        return true;
      }
  return false;
}

/// The first unlocked row with a slider; false when there is none.
bool FindSlider(const std::vector<RouteKeyEntryGroup>& groups, size_t* group, size_t* row) {
  for (size_t g = 0; g < groups.size(); ++g)
    for (size_t r = 0; r < groups[g].rows.size(); ++r) {
      const fv::RouteKeyRow& k = groups[g].rows[r].row;
      if (!k.locked && !k.setting_id.empty() && k.stop_words.size() > 1) {
        *group = g;
        *row = r;
        return true;
      }
    }
  return false;
}

/// A stop on the row's slider other than its default.
int OtherStop(const fv::RouteKeyRow& r) { return r.default_stop == 0 ? 1 : 0; }

RouteKeyInputs Inputs(const std::string& profile) {
  RouteKeyInputs in;
  in.has_route = true;
  in.profile = profile;
  in.rules = KiawahRules();
  in.style = PeregrineStyle();
  return in;
}

bool SameLegs(const fv::RoutePlan& a, const fv::RoutePlan& b) {
  if (a.legs.size() != b.legs.size()) return false;
  for (size_t i = 0; i < a.legs.size(); ++i) {
    if (a.legs[i].size() != b.legs[i].size()) return false;
    for (size_t j = 0; j < a.legs[i].size(); ++j)
      if (a.legs[i][j].lat != b.legs[i][j].lat || a.legs[i][j].lon != b.legs[i][j].lon)
        return false;
  }
  return true;
}

TEST(RouteKeyModel, StopChoicesRoundTripAsJson) {
  const fv::routing::LegendStopChoices choices = {{"classes.cycleway", 5},
                                                  {"bike_lane_factor.lane", 0}};
  const std::string text = fv::desk::FormatStopChoices(choices);
  EXPECT_EQ(text, R"({"bike_lane_factor.lane":0,"classes.cycleway":5})");
  fv::routing::LegendStopChoices parsed;
  ASSERT_TRUE(fv::desk::ParseStopChoices(text, &parsed));
  EXPECT_EQ(parsed, choices);
  EXPECT_FALSE(fv::desk::ParseStopChoices("[1]", &parsed));
  EXPECT_FALSE(fv::desk::ParseStopChoices(R"({"a":"x"})", &parsed));
  EXPECT_EQ(parsed, choices);
}

TEST(RouteKeyModel, NoRouteIsAnEmptyKeyThatRefusesAdjustment) {
  RouteKeyModel model;
  EXPECT_FALSE(model.Update(RouteKeyInputs{}));
  EXPECT_FALSE(model.has_route());
  EXPECT_TRUE(model.groups().empty());
  EXPECT_EQ(model.SetStop(0, 0, 0).code, fv::kNotFound);
  EXPECT_EQ(model.Reset().code, fv::kNotFound);
}

TEST(RouteKeyModel, RowsCarryTheKeyAndTheTierSwatch) {
  RouteKeyModel model;
  const uint64_t gen = model.generation();
  ASSERT_TRUE(model.Update(Inputs("bicycle")));
  EXPECT_GT(model.generation(), gen);
  ASSERT_FALSE(model.groups().empty());
  bool any_swatch = false;
  for (const RouteKeyEntryGroup& g : model.groups()) {
    EXPECT_FALSE(g.title.empty());
    for (const fv::desk::RouteKeyEntry& e : g.rows) {
      EXPECT_FALSE(e.row.label.empty());
      EXPECT_FALSE(e.adjusted);
      EXPECT_EQ(e.has_swatch, e.row.tier_rank >= 0);
      if (!e.has_swatch) continue;
      any_swatch = true;
      const fv::FvColor want = RouteOverlay::TierColor(e.row.tier_rank);
      EXPECT_EQ(e.swatch.r, want.r);
      EXPECT_EQ(e.swatch.g, want.g);
      EXPECT_EQ(e.swatch.b, want.b);
    }
  }
  EXPECT_TRUE(any_swatch);
}

TEST(RouteKeyModel, AdjustmentsPersistPerProfile) {
  UserSettings user;
  RouteKeyModel model;
  model.SetStore(&user);
  ASSERT_TRUE(model.Update(Inputs("bicycle")));

  size_t g = 0, r = 0;
  ASSERT_TRUE(FindSetting(model.groups(), "classes.cycleway", &g, &r));
  const fv::RouteKeyRow bike_row = model.groups()[g].rows[r].row;
  const int bike_stop = OtherStop(bike_row);
  uint64_t gen = model.generation();
  ASSERT_TRUE(model.SetStop(g, r, bike_stop).ok());
  EXPECT_GT(model.generation(), gen);
  EXPECT_TRUE(model.adjusted());
  EXPECT_EQ(model.groups()[g].rows[r].row.stop, bike_stop);
  EXPECT_TRUE(model.groups()[g].rows[r].adjusted);
  EXPECT_EQ(user.Get("routing.adjustments.bicycle"),
            fv::desk::FormatStopChoices({{"classes.cycleway", bike_stop}}));

  // Another profile keeps its own positions.
  ASSERT_TRUE(model.Update(Inputs("foot")));
  EXPECT_FALSE(model.adjusted());
  size_t fg = 0, fr = 0;
  ASSERT_TRUE(FindSlider(model.groups(), &fg, &fr));
  const fv::RouteKeyRow foot_row = model.groups()[fg].rows[fr].row;
  ASSERT_TRUE(model.SetStop(fg, fr, OtherStop(foot_row)).ok());
  EXPECT_EQ(user.Get("routing.adjustments.foot"),
            fv::desk::FormatStopChoices({{foot_row.setting_id, OtherStop(foot_row)}}));
  EXPECT_EQ(user.Get("routing.adjustments.bicycle"),
            fv::desk::FormatStopChoices({{"classes.cycleway", bike_stop}}));

  // A second model reads both back.
  RouteKeyModel reread;
  reread.SetStore(&user);
  EXPECT_EQ(reread.adjustments(), model.adjustments());
  ASSERT_EQ(reread.adjustments().size(), 2u);

  // The default stop clears the setting, and with it the key.
  ASSERT_TRUE(model.SetStop(fg, fr, foot_row.default_stop).ok());
  EXPECT_FALSE(user.Has("routing.adjustments.foot"));
  EXPECT_FALSE(model.adjusted());

  // Reset all clears only the key's profile.
  ASSERT_TRUE(model.Update(Inputs("bicycle")));
  EXPECT_TRUE(model.adjusted());
  gen = model.generation();
  ASSERT_TRUE(model.Reset().ok());
  EXPECT_GT(model.generation(), gen);
  EXPECT_FALSE(user.Has("routing.adjustments.bicycle"));
  EXPECT_TRUE(model.adjustments().empty());
  EXPECT_EQ(model.groups()[g].rows[r].row.stop, bike_row.default_stop);
}

TEST(RouteKeyModel, LockedAndSliderlessRowsRefuseAStop) {
  RouteKeyModel model;
  ASSERT_TRUE(model.Update(Inputs("bicycle")));
  int refused = 0;
  for (size_t g = 0; g < model.groups().size(); ++g)
    for (size_t r = 0; r < model.groups()[g].rows.size(); ++r) {
      const fv::RouteKeyRow& k = model.groups()[g].rows[r].row;
      if (k.locked || k.setting_id.empty() || k.stop_words.empty()) {
        const fv::Status s = model.SetStop(g, r, 0);
        EXPECT_EQ(s.code, fv::kUnsupported) << k.label;
        EXPECT_FALSE(s.message.empty());
        if (k.locked && !k.lock_reason.empty()) EXPECT_EQ(s.message, k.lock_reason);
        ++refused;
      }
    }
  size_t g = 0, r = 0;
  ASSERT_TRUE(FindSlider(model.groups(), &g, &r));
  EXPECT_EQ(model.SetStop(g, r, 99).code, fv::kInvalidArg);
  EXPECT_EQ(model.SetStop(g, 999, 0).code, fv::kNotFound);
  EXPECT_TRUE(model.adjustments().empty());
  if (refused == 0) GTEST_SKIP() << "the style's legend has no locked or slider-less row";
}

// MARK: Desk

/// A desk with Kiawah's rules and the Peregrine style, its user settings in `user`.
void SetUpDesk(FakeDesk& fd, UserSettings* user, const std::string& graph) {
  fd.settings().Set("routing.graph", graph.empty() ? "/nonexistent/kiawah.fvroad" : graph);
  fd.settings().Set("routing.rules", FV_ROUTE_BEACH_RULES_FILE);
  fd.settings().Set("osm.style", FV_OSM_STYLE_JSON);
  fd.desk().SettingsLoaded();
  fd.desk().SetUserSettings(user);
}

std::shared_ptr<RouteOverlay> NewRoute(FakeDesk& fd, const std::string& profile) {
  const size_t before = fd.desk().overlays().Overlays().size();
  EXPECT_TRUE(fd.Run({std::string("overlay.new.") + RouteOverlay::kTypeId}).ok());
  EXPECT_EQ(fd.desk().overlays().Overlays().size(), before + 1);
  auto route = std::dynamic_pointer_cast<RouteOverlay>(fd.desk().overlays().current_ptr());
  EXPECT_NE(route, nullptr);
  if (route) route->SetProfile(profile);
  return route;
}

TEST(DeskRouteKey, TheKeyFollowsTheCurrentRoute) {
  FakeDesk fd(64, 64);
  UserSettings user;
  SetUpDesk(fd, &user, std::string());
  fv::desk::Desk& desk = fd.desk();
  desk.UpdateRouteKey();
  EXPECT_FALSE(desk.route_key().has_route());

  auto bike = NewRoute(fd, "bicycle");
  ASSERT_TRUE(desk.UpdateRouteKey());
  EXPECT_TRUE(desk.route_key().has_route());
  EXPECT_EQ(desk.route_key().profile(), "bicycle");
  EXPECT_FALSE(desk.route_key().groups().empty());

  // No profile on the route: the rule file's default.
  auto plain = NewRoute(fd, "");
  ASSERT_TRUE(desk.UpdateRouteKey());
  EXPECT_EQ(desk.route_key().profile(), "car");

  ASSERT_TRUE(desk.overlays().MakeCurrent(bike).ok());
  ASSERT_TRUE(desk.UpdateRouteKey());
  EXPECT_EQ(desk.route_key().profile(), "bicycle");
  EXPECT_FALSE(desk.UpdateRouteKey());
}

TEST(DeskRouteKey, AnAdjustmentReachesThePlannerAndTheUserSettings) {
  FakeDesk fd(64, 64);
  UserSettings user;
  SetUpDesk(fd, &user, std::string());
  fv::desk::Desk& desk = fd.desk();
  NewRoute(fd, "bicycle");
  desk.UpdateRouteKey();
  size_t g = 0, r = 0;
  ASSERT_TRUE(FindSetting(desk.route_key().groups(), "classes.residential", &g, &r));
  ASSERT_TRUE(desk.SetRouteKeyStop(g, r, 3).ok());
  EXPECT_EQ(user.Get("routing.adjustments.bicycle"), R"({"classes.residential":3})");
  ASSERT_NE(desk.route_planner(), nullptr);
  const fv::routing::LegendStopChoices want = {{"classes.residential", 3}};
  EXPECT_EQ(desk.route_planner()->adjustments().at("bicycle"), want);

  fv::RoutePlanOptions in;
  in.profile = "bicycle";
  fv::routing::RouteOptions out;
  ASSERT_TRUE(desk.route_planner()->BuildOptions(in, &out).ok());
  EXPECT_DOUBLE_EQ(
      out.profile->class_weight[static_cast<size_t>(fv::routing::RoadClass::kResidential)], 3.5);

  // A planner made for new routing settings starts with the adjustments.
  fd.settings().Set("routing.graph", "/nonexistent/other.fvroad");
  desk.SettingsLoaded();
  EXPECT_EQ(desk.route_planner()->adjustments().at("bicycle"), want);

  // A new window reads them from the user settings.
  FakeDesk again(64, 64);
  SetUpDesk(again, &user, std::string());
  EXPECT_EQ(again.desk().route_planner()->adjustments().at("bicycle"), want);

  ASSERT_TRUE(desk.ResetRouteKey().ok());
  EXPECT_FALSE(user.Has("routing.adjustments.bicycle"));
  EXPECT_TRUE(desk.route_planner()->adjustments().empty());
}

TEST(DeskRouteKey, AnAdjustmentReplansRoutesOnItsProfileOnly) {
  const std::string graph = KiawahGraph();
  if (graph.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.fvroad";
  FakeDesk fd(64, 64);
  UserSettings user;
  SetUpDesk(fd, &user, graph);
  fv::desk::Desk& desk = fd.desk();

  auto walk = NewRoute(fd, "foot");
  walk->SetWaypoints({{"A", kRuddyTurnstone}, {"B", kBeachClub}});
  ASSERT_TRUE(walk->edit().FollowRoads()) << walk->plan().status;
  auto straight = NewRoute(fd, "bicycle");
  straight->SetWaypoints({{"A", kRuddyTurnstone}, {"B", kBeachClub}});
  auto ride = NewRoute(fd, "bicycle");
  ride->SetWaypoints({{"A", kRuddyTurnstone}, {"B", kBeachClub}});
  ASSERT_TRUE(ride->edit().FollowRoads()) << ride->plan().status;
  EXPECT_EQ(ride->plan().profile, "bicycle");
  const fv::RoutePlan before = ride->plan();

  // A detour is dropped by a replan, so it marks which routes were replanned.
  walk->SetDetour(walk->plan());
  ride->SetDetour(ride->plan());
  ASSERT_TRUE(walk->has_detour());

  desk.UpdateRouteKey();
  ASSERT_EQ(desk.route_key().profile(), "bicycle");
  size_t g = 0, r = 0;
  ASSERT_TRUE(FindSetting(desk.route_key().groups(), "classes.cycleway", &g, &r));
  const int never = static_cast<int>(desk.route_key().groups()[g].rows[r].row.stop_words.size()) - 1;
  ASSERT_TRUE(desk.SetRouteKeyStop(g, r, never).ok());

  EXPECT_FALSE(ride->has_detour());
  ASSERT_TRUE(ride->has_plan());
  EXPECT_FALSE(SameLegs(ride->plan(), before));
  EXPECT_FALSE(straight->has_plan());
  EXPECT_TRUE(walk->has_detour());

  // The planner prices a plan the same way; explicit overrides still win.
  const fv::RoutePlan direct = desk.route_planner()->Plan({kRuddyTurnstone, kBeachClub},
                                                          [] {
                                                            fv::RoutePlanOptions o;
                                                            o.profile = "bicycle";
                                                            return o;
                                                          }());
  EXPECT_TRUE(SameLegs(direct, ride->plan()));
  fv::RoutePlanOptions explicit_options;
  explicit_options.profile = "bicycle";
  explicit_options.overrides = {{"classes.cycleway", 0.7}};
  EXPECT_TRUE(SameLegs(
      desk.route_planner()->Plan({kRuddyTurnstone, kBeachClub}, explicit_options), before));

  // Reset all replans it back.
  ride->SetDetour(ride->plan());
  ASSERT_TRUE(desk.ResetRouteKey().ok());
  EXPECT_FALSE(ride->has_detour());
  EXPECT_TRUE(SameLegs(ride->plan(), before));
  EXPECT_TRUE(walk->has_detour());
  EXPECT_FALSE(user.Has("routing.adjustments.bicycle"));
}

TEST(DeskRouteKey, ColorByRoundTripsToTheRouteProperty) {
  FakeDesk fd(64, 64);
  UserSettings user;
  SetUpDesk(fd, &user, std::string());
  fv::desk::Desk& desk = fd.desk();
  EXPECT_EQ(desk.SetRouteKeyColoring(RouteColoring::kPathType).code, fv::kNotFound);
  auto route = NewRoute(fd, "bicycle");
  desk.UpdateRouteKey();
  EXPECT_EQ(desk.route_key().coloring(), RouteColoring::kPlain);

  const uint64_t gen = desk.route_key().generation();
  ASSERT_TRUE(desk.SetRouteKeyColoring(RouteColoring::kPathType).ok());
  EXPECT_GT(desk.route_key().generation(), gen);
  fv::app::PropertyValue v;
  ASSERT_TRUE(route->GetProperty("route_coloring", &v).ok());
  EXPECT_EQ(v.i, static_cast<long long>(RouteColoring::kPathType));
  EXPECT_EQ(route->coloring(), RouteColoring::kPathType);

  ASSERT_TRUE(route->SetProperty("route_coloring", fv::app::PropertyValue::Choice(0)).ok());
  EXPECT_TRUE(desk.UpdateRouteKey());
  EXPECT_EQ(desk.route_key().coloring(), RouteColoring::kPlain);
}

TEST(DeskRouteKey, SlopeIsDisabledWithoutHeights) {
  // Without a road graph there is nothing to take heights from.
  {
    FakeDesk fd(64, 64);
    fd.settings().Set("osm.style", FV_OSM_STYLE_JSON);
    fd.desk().SettingsLoaded();
    NewRoute(fd, "");
    fd.desk().UpdateRouteKey();
    EXPECT_FALSE(fd.desk().route_key().slope_enabled());
    EXPECT_FALSE(fd.desk().route_key().slope_reason().empty());
    EXPECT_EQ(fd.desk().SetRouteKeyColoring(RouteColoring::kSlope).code, fv::kUnsupported);
  }

  const std::string graph = KiawahGraph();
  if (graph.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.fvroad";
  FakeDesk fd(64, 64);
  UserSettings user;
  SetUpDesk(fd, &user, graph);
  fv::desk::Desk& desk = fd.desk();
  auto route = NewRoute(fd, "bicycle");
  // Not loaded yet: the graph may have heights.
  desk.UpdateRouteKey();
  EXPECT_TRUE(desk.route_key().slope_enabled());
  ASSERT_TRUE(desk.route_planner()->EnsureGraph().ok());
  if (desk.route_planner()->graph()->has_elevation())
    GTEST_SKIP() << "kiawah.fvroad was built with --dem";
  desk.UpdateRouteKey();
  EXPECT_FALSE(desk.route_key().slope_enabled());
  EXPECT_EQ(desk.route_key().slope_reason(), "The road graph has no heights.");
  const fv::Status s = desk.SetRouteKeyColoring(RouteColoring::kSlope);
  EXPECT_EQ(s.code, fv::kUnsupported);
  EXPECT_EQ(s.message, "The road graph has no heights.");
  EXPECT_EQ(route->coloring(), RouteColoring::kPlain);
  EXPECT_TRUE(desk.SetRouteKeyColoring(RouteColoring::kPathType).ok());
}

TEST(HostRouteKey, AccessorsReadTheKeyAndSetColorBy) {
  fv::desk::DeskHost* h = fv::desk::DeskHost::Create();
  h->RouteKeyGeneration();
  EXPECT_FALSE(h->RouteKeyHasRoute());
  EXPECT_EQ(h->RouteKeyGroupCount(), 0);
  EXPECT_FALSE(h->SetRouteKeyStop(0, 0, 0).empty());
  EXPECT_FALSE(h->SetRouteKeyColoring(2).empty());

  ASSERT_EQ(h->Execute(std::string("overlay.new.") + RouteOverlay::kTypeId), "");
  const uint64_t gen = h->RouteKeyGeneration();
  EXPECT_TRUE(h->RouteKeyHasRoute());
  EXPECT_FALSE(h->RouteKeyProfile().empty());
  EXPECT_EQ(h->RouteKeyColoring(), 0);
  EXPECT_EQ(h->SetRouteKeyColoring(2), "");
  EXPECT_EQ(h->RouteKeyColoring(), 2);
  EXPECT_NE(h->RouteKeyGeneration(), gen);
  EXPECT_FALSE(h->SetRouteKeyColoring(7).empty());
  EXPECT_EQ(h->RouteKeyGroupTitle(-1), "");
  EXPECT_EQ(h->RouteKeyRowLabel(99, 0), "");
  EXPECT_EQ(h->RouteKeyRowStop(99, 0), -1);
  EXPECT_EQ(h->RouteKeyRowSwatch(99, 0), 0u);
  EXPECT_FALSE(h->RouteKeyAdjusted());
  EXPECT_EQ(h->ResetRouteKey(), "");
  fv_desk_host_release(h);
}

TEST(HostRouteKey, TheSlopeLegendIsTheRoutesRamp) {
  fv::desk::DeskHost* h = fv::desk::DeskHost::Create();
  const int n = h->RouteKeySlopeStopCount();
  ASSERT_GE(n, 3);
  for (int i = 0; i < n; ++i) {
    const double grade = h->RouteKeySlopeStopGrade(i);
    if (i > 0) EXPECT_GT(grade, h->RouteKeySlopeStopGrade(i - 1));
    const fv::FvColor c = RouteOverlay::SlopeColor(grade, fv::FvColor{0, 0, 0, 0});
    const uint32_t want =
        (uint32_t{c.r} << 24) | (uint32_t{c.g} << 16) | (uint32_t{c.b} << 8) | c.a;
    EXPECT_EQ(h->RouteKeySlopeStopColor(i), want) << grade;
  }
  EXPECT_EQ(h->RouteKeySlopeStopColor(n), 0u);
  fv_desk_host_release(h);
}

TEST(HostRouteKey, TheToggleAsksTheShellAndFollowsTheWindow) {
  fv::desk::DeskHost* h = fv::desk::DeskHost::Create();
  EXPECT_FALSE(h->IsChecked("route.key"));
  ASSERT_EQ(h->Execute("route.key"), "");
  EXPECT_TRUE(h->Tick().route_key_requested);
  EXPECT_TRUE(h->TakeRouteKeyRequest());
  EXPECT_FALSE(h->TakeRouteKeyRequest());
  h->SetRouteKeyShown(true);
  EXPECT_TRUE(h->IsChecked("route.key"));
  ASSERT_EQ(h->Execute("route.key"), "");
  EXPECT_TRUE(h->Tick().route_key_hide_requested);
  EXPECT_TRUE(h->TakeRouteKeyHideRequest());
  EXPECT_FALSE(h->Tick().route_key_hide_requested);
  fv_desk_host_release(h);
}

// MARK: Live drag

TEST(DeskRouteDrag, PollingTakesTheLegQueryAndRequestsARedraw) {
  const std::string graph = KiawahGraph();
  if (graph.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.fvroad";
  FakeDesk fd(64, 64);
  UserSettings user;
  SetUpDesk(fd, &user, graph);
  fv::desk::Desk& desk = fd.desk();
  auto route = NewRoute(fd, "bicycle");
  ASSERT_NE(route, nullptr);
  route->SetWaypoints({{"A", kRuddyTurnstone},
                       {"B", {32.5985000, -80.1120000}},
                       {"C", {32.5930000, -80.1180000}}});
  ASSERT_TRUE(route->edit().FollowRoadsByBicycle()) << route->plan().status;
  desk.editors().SetMode(RouteOverlay::kTypeId);
  ASSERT_EQ(desk.editors().edited(), route.get());
  EXPECT_FALSE(desk.RouteDragPending());
  EXPECT_FALSE(desk.PollRouteDrag());

  // The drag resolves pixels through the projection the route was last drawn with.
  fv::MapProjection proj;
  proj.SetSurfaceSize(800, 600);
  proj.SetCenter({32.5987, -80.1130});
  proj.SetScale(50000.0);
  route->SetShowLabels(false);
  route->SetShowStatus(false);
  fv::CpuCanvas canvas(800, 600);
  ASSERT_TRUE(route->OnDraw(proj, canvas).ok());
  double x = 0, y = 0;
  ASSERT_TRUE(proj.GeoToSurface(route->waypoints()[1].position, &x, &y).ok());
  const fv::PixelPoint at{static_cast<int>(x + 0.5), static_cast<int>(y + 0.5)};
  ASSERT_TRUE(route->edit().BeginDrag("B", at));
  ASSERT_TRUE(route->edit().DragTo({at.x + 15, at.y + 10}));
  ASSERT_TRUE(route->has_drag_preview());
  EXPECT_TRUE(desk.RouteDragPending());

  const int redraws = fd.shell().invalidate_calls;
  bool landed = false;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!landed && std::chrono::steady_clock::now() < deadline) {
    landed = desk.PollRouteDrag();
    if (!landed) std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  ASSERT_TRUE(landed);
  EXPECT_GT(fd.shell().invalidate_calls, redraws);
  EXPECT_FALSE(desk.RouteDragPending());
  for (bool pending : route->drag_preview().pending) EXPECT_FALSE(pending);
  EXPECT_GT(route->drag_preview().legs[0].size(), 2u);
  EXPECT_FALSE(desk.PollRouteDrag());

  ASSERT_TRUE(route->edit().EndDrag({at.x + 15, at.y + 10}));
  EXPECT_TRUE(route->has_plan());
  EXPECT_FALSE(desk.RouteDragPending());
}

}  // namespace
