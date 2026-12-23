// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// Tests for the pack builder model, the AOI editor and the build job.

#include "fv_desk_pack_builder.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

#include "fv_desk_fake.h"
#include "fv_desk_route_key.h"
#include "fv_desk_user_settings.h"
#include "dem_fixture.h"
#include "fv_pack_manifest.h"
#include "fvkit/catalog/catalog.h"
#include "fvkit/formats/registry.h"
#include "fvkit/canvas/cpu_canvas.h"
#include "fvkit/feature/geopackage.h"
#include "fvkit/feature/style.h"
#include "fvkit/overlay/feature_overlay.h"
#include "fvkit/overlay/point_overlay.h"
#include "noaa_fixture.h"
#include "pack_test_util.h"

namespace {

namespace fs = std::filesystem;
using fv::GeoPoint;
using fv::MapProjection;
using fv::desk::AoiOverlay;
using fv::desk::FakeDesk;
using fv::desk::PackBuilderModel;
using fv::desk::PackBuildJob;
using fv::desk::PackOverlayOffer;
using fv::desk::PackOverlayRow;
using fv::desk::PackRole;
using fv::desk::PackElevationCover;
using fv::pack::PackBounds;
using fv::pack::PackJob;
using fv::pack::test::Kiawah;
using fv::pack::test::ScratchDir;
using fv::pack::test::WriteFile;

fv::pack::PackDefaults RepoDefaults() {
  fv::pack::PackDefaults d;
  d.ini_template = FV_PIPPIN_INI_TEMPLATE;
  d.ini_schema = FV_PIPPIN_INI_SCHEMA;
  d.rules = FV_ROUTE_RULES_FILE;
  d.font = FV_PACK_FONT;
  d.font_licence = FV_PACK_FONT_LICENCE;
  return d;
}

/** A buildable job over synthetic tiles, a one-road OSM file, GeoJSON points and one style pair. */
PackJob MakeJob(const ScratchDir& dir) {
  fv::pack::test::MakeMbtiles(dir / "src/region.mbtiles", Kiawah(), 10, 12);
  WriteFile(dir / "src/roads.osm", R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="32.6000000" lon="-80.1000000"/>
 <node id="2" lat="32.6000000" lon="-80.0900000"/>
 <way id="1"><nd ref="1"/><nd ref="2"/><tag k="highway" v="residential"/></way>
</osm>
)");
  WriteFile(dir / "src/pts.geojson", fv::pack::test::KiawahGeoJson());
  WriteFile(dir / "src/light.json", R"({"version":8,"layers":[]})");
  WriteFile(dir / "src/dark.json", R"({"version":8,"layers":[]})");
  PackJob job;
  job.name = "Kiawah Island";
  job.bounds = Kiawah();
  job.tiles_source = dir / "src/region.mbtiles";
  job.graph_sources = {dir / "src/roads.osm"};
  job.points = {fv::pack::PointSource{dir / "src/pts.geojson", "", {}}};
  job.style_light = dir / "src/light.json";
  job.style_dark = dir / "src/dark.json";
  return job;
}

bool SameBounds(const PackBounds& a, const PackBounds& b, double tol = 1e-9) {
  return std::fabs(a.west - b.west) < tol && std::fabs(a.south - b.south) < tol &&
         std::fabs(a.east - b.east) < tol && std::fabs(a.north - b.north) < tol;
}

TEST(PackBuilderModel, JobRoundTripsThroughAPpjob) {
  ScratchDir dir;
  PackBuilderModel a(RepoDefaults());
  PackJob job = MakeJob(dir);
  job.tiles_max_zoom = 12;
  job.elevation = {dir / "dem/lidar"};
  job.ini_set["search.initial_text"] = "\"Boardwalk\"";
  job.ini_drop = {"tides"};
  a.SetJob(job);
  EXPECT_TRUE(a.dirty());
  ASSERT_TRUE(a.Save(dir / "kiawah.ppjob").ok());
  EXPECT_FALSE(a.dirty());
  EXPECT_EQ(a.job_path(), dir / "kiawah.ppjob");

  PackBuilderModel b(RepoDefaults());
  ASSERT_TRUE(b.Open(dir / "kiawah.ppjob").ok());
  EXPECT_FALSE(b.dirty());
  EXPECT_EQ(fv::pack::PackJobToJson(b.job()), fv::pack::PackJobToJson(a.job()));
  EXPECT_TRUE(SameBounds(b.bounds(), Kiawah(), 1e-6));

  // A failed open leaves the model as it was.
  WriteFile(dir / "bad.ppjob", "{ not json");
  EXPECT_FALSE(b.Open(dir / "bad.ppjob").ok());
  EXPECT_EQ(b.job_path(), dir / "kiawah.ppjob");
  EXPECT_EQ(b.job().name, "Kiawah Island");
}

TEST(PackBuilderModel, OverlayRolesRoundTripThroughAPpjob) {
  ScratchDir dir;
  PackBuilderModel a(RepoDefaults());
  PackJob job = MakeJob(dir);
  job.points.clear();
  a.SetJob(job);
  fv::pack::test::WriteLayerFixture(dir / "src/things.gpkg", "");
  WriteFile(dir / "src/cafes.geojson", fv::pack::test::KiawahGeoJson());
  WriteFile(dir / "src/mine.fvpoints", "");
  const std::vector<PackOverlayOffer> offers = {
      PackOverlayOffer{dir / "src/things.gpkg", "things", "Things to See", true, false},
      PackOverlayOffer{dir / "src/cafes.geojson", "", "Cafes", true, true},
      PackOverlayOffer{dir / "src/things.gpkg", "roads", "Roads", true, false},
      PackOverlayOffer{dir / "src/mine.fvpoints", "", "Mine", false, true}};
  a.SetOverlayOffers(offers);
  ASSERT_EQ(a.OverlayRows().size(), 4u);
  for (const PackOverlayRow& r : a.OverlayRows()) {
    EXPECT_EQ(r.role, PackRole::kNotInPack);
    EXPECT_TRUE(r.open);
  }
  EXPECT_TRUE(a.SetOverlayRole(0, PackRole::kLayerOn).ok());
  EXPECT_TRUE(a.SetOverlayRole(2, PackRole::kLayerOff).ok());
  EXPECT_TRUE(a.SetOverlayRole(1, PackRole::kPoints).ok());
  // A second Points, Points on a layer that holds more, a .fvpoints as a layer: refused, no change.
  EXPECT_EQ(a.SetOverlayRole(3, PackRole::kPoints).code, fv::kInvalidArg);
  EXPECT_EQ(a.SetOverlayRole(0, PackRole::kPoints).code, fv::kInvalidArg);
  EXPECT_EQ(a.SetOverlayRole(3, PackRole::kLayerOn).code, fv::kInvalidArg);
  EXPECT_EQ(a.OverlayRows()[3].role, PackRole::kNotInPack);
  ASSERT_EQ(a.job().points.size(), 1u);
  EXPECT_EQ(a.job().points[0].path, dir / "src/cafes.geojson");
  ASSERT_EQ(a.job().layers.size(), 2u);
  EXPECT_TRUE(a.job().layers[0].visible);
  EXPECT_FALSE(a.job().layers[1].visible);
  ASSERT_TRUE(a.Save(dir / "roles.ppjob").ok());

  PackBuilderModel b(RepoDefaults());
  ASSERT_TRUE(b.Open(dir / "roles.ppjob").ok());
  EXPECT_EQ(fv::pack::PackJobToJson(b.job()), fv::pack::PackJobToJson(a.job()));
  // Not open: the job's entries, with their roles, after the open ones.
  std::vector<PackOverlayRow> rows = b.OverlayRows();
  ASSERT_EQ(rows.size(), 3u);
  EXPECT_EQ(rows[0].label, "cafes.geojson");
  EXPECT_EQ(rows[0].role, PackRole::kPoints);
  EXPECT_EQ(rows[1].label, "things.gpkg (things)");
  EXPECT_EQ(rows[1].role, PackRole::kLayerOn);
  EXPECT_EQ(rows[2].role, PackRole::kLayerOff);
  for (const PackOverlayRow& r : rows) EXPECT_FALSE(r.open);
  EXPECT_TRUE(b.Problems().empty());

  b.SetOverlayOffers(offers);
  rows = b.OverlayRows();
  ASSERT_EQ(rows.size(), 4u);
  EXPECT_EQ(rows[0].role, PackRole::kLayerOn);
  EXPECT_EQ(rows[1].role, PackRole::kPoints);
  EXPECT_EQ(rows[2].role, PackRole::kLayerOff);
  EXPECT_EQ(rows[3].role, PackRole::kNotInPack);
  // Switching on and off at first keeps the layer's place; Not in pack drops it.
  EXPECT_TRUE(b.SetOverlayRole(0, PackRole::kLayerOff).ok());
  EXPECT_EQ(b.job().layers[0].table, "things");
  EXPECT_FALSE(b.job().layers[0].visible);
  EXPECT_TRUE(b.SetOverlayRole(1, PackRole::kNotInPack).ok());
  EXPECT_TRUE(b.job().points.empty());
  EXPECT_TRUE(b.SetOverlayRole(3, PackRole::kPoints).ok());
  EXPECT_EQ(b.job().points[0].path, dir / "src/mine.fvpoints");

  // A layer file that is not there is a problem.
  b.SetOverlayOffers({});
  PackJob gone = b.job();
  gone.layers.push_back(fv::pack::LayerSource{dir / "src/gone.gpkg", "", "", true});
  b.SetJob(gone);
  const auto problems = b.Problems();
  ASSERT_EQ(problems.size(), 1u);
  EXPECT_NE(problems[0].find("gone.gpkg"), std::string::npos);
}

// A job from the CLI may merge several points sources; the dialog shows each as Points.
TEST(PackBuilderModel, SeveralPointsFromAJobFileAreKept) {
  ScratchDir dir;
  PackBuilderModel m(RepoDefaults());
  PackJob job = MakeJob(dir);
  WriteFile(dir / "src/more.geojson", fv::pack::test::KiawahGeoJson());
  job.points.push_back(fv::pack::PointSource{dir / "src/more.geojson", "", {}});
  m.SetJob(job);
  const std::vector<PackOverlayRow> rows = m.OverlayRows();
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[0].role, PackRole::kPoints);
  EXPECT_EQ(rows[1].role, PackRole::kPoints);
  EXPECT_TRUE(m.Problems().empty());
  m.SetOverlayOffers({PackOverlayOffer{dir / "src/other.geojson", "", "Other", true, true}});
  EXPECT_EQ(m.SetOverlayRole(0, PackRole::kPoints).code, fv::kInvalidArg);
  EXPECT_TRUE(m.SetOverlayRole(1, PackRole::kNotInPack).ok());
  EXPECT_EQ(m.job().points.size(), 1u);
}

// Peregrine's OSM styles become the pack's; the shipped ones leave the job's fields empty.
TEST(PackBuilderModel, TheStylesInUseReachThePack) {
  ScratchDir dir;
  fv::pack::PackDefaults d = RepoDefaults();
  d.style_light = FV_PACK_STYLE_LIGHT;
  d.style_dark = FV_PACK_STYLE_DARK;
  PackBuilderModel m(d);
  m.SetJob(MakeJob(dir));
  fv::desk::UserSettings user;
  m.SetUserSettings(&user);
  EXPECT_EQ(m.StylesText(),
            "Light: Peregrine default (osm-bike-style.json) · Dark: Peregrine default (osm-bike-style-dark.json)");
  m.TakeAppState();
  EXPECT_EQ(m.job().style_light, "");
  EXPECT_EQ(m.job().style_dark, "");

  user.Set(fv::desk::kOsmStyleKey, FV_PACK_STYLE_LIGHT);
  m.TakeAppState();
  EXPECT_EQ(m.job().style_light, "");
  EXPECT_TRUE(m.Problems().empty());

  const std::string mine = dir / "styles/mine.json";
  WriteFile(mine, R"({"version":8,"name":"mine","layers":[]})");
  user.Set(fv::desk::kOsmStyleKey, mine);
  EXPECT_EQ(m.StylesText(), "Light: mine.json · Dark: Peregrine default (osm-bike-style-dark.json)");
  ASSERT_TRUE(m.StartBuild(dir / "out/kiawah", false).ok());
  const_cast<PackBuildJob*>(m.build())->Wait();
  ASSERT_TRUE(m.build()->result().ok()) << m.build()->Summary();
  EXPECT_EQ(m.job().style_light, mine);
  EXPECT_EQ(fv::pack::test::ReadFile(dir / "out/kiawah/style.json"), fv::pack::test::ReadFile(mine));
  EXPECT_EQ(fv::pack::test::ReadFile(dir / "out/kiawah/style-dark.json"),
            fv::pack::test::ReadFile(FV_PACK_STYLE_DARK));

  // A setting naming a file that is gone is a warning, not a problem; the
  // job then names none and the pack takes the shipped style.
  user.Set(fv::desk::kOsmStyleDarkKey, dir / "styles/gone.json");
  EXPECT_TRUE(m.Problems().empty());
  const auto warnings = m.Warnings();
  ASSERT_EQ(warnings.size(), 1u);
  EXPECT_EQ(warnings[0], "Dark map style not found: " + (dir / "styles/gone.json") +
                             ". The shipped style is used instead.");
  EXPECT_NE(m.StylesText().find("gone.json (not found)"), std::string::npos);
  ASSERT_TRUE(m.StartBuild(dir / "out/gone", false).ok());
  const_cast<PackBuildJob*>(m.build())->Wait();
  ASSERT_TRUE(m.build()->result().ok()) << m.build()->Summary();
  EXPECT_EQ(m.job().style_dark, "");
  EXPECT_EQ(fv::pack::test::ReadFile(dir / "out/gone/style-dark.json"),
            fv::pack::test::ReadFile(FV_PACK_STYLE_DARK));
}

// The route key's adjustments go into the pack's route weights and never into the saved job.
TEST(PackBuilderModel, TheRouteKeysAdjustmentsReachThePackButNotTheJob) {
  using fv::routing::CostTermKind;
  ScratchDir dir;
  fv::pack::PackDefaults d = RepoDefaults();
  d.style_light = FV_PACK_STYLE_LIGHT;
  PackBuilderModel m(d);
  m.SetJob(MakeJob(dir));
  fv::desk::UserSettings user;
  m.SetUserSettings(&user);
  EXPECT_EQ(m.RulesAdjustmentText(), "Route weights: as shipped");
  m.TakeAppState();
  EXPECT_TRUE(m.job().rule_adjustments.empty());
  ASSERT_TRUE(m.Save(dir / "plain.ppjob").ok());

  const int last_resort = fv::routing::LegendStopOf(CostTermKind::kClass, 8.0);
  const double last_resort_value = fv::routing::LegendStops(CostTermKind::kClass)[last_resort].value;
  const std::string bicycle_key = std::string(fv::desk::kRouteAdjustmentsPrefix) + "bicycle";
  user.Set(bicycle_key, fv::desk::FormatStopChoices({{"classes.tertiary", last_resort}}));
  // Positions on a profile the rules lack, or on the shipped stop, change nothing.
  user.Set(std::string(fv::desk::kRouteAdjustmentsPrefix) + "unicycle",
           fv::desk::FormatStopChoices({{"classes.path", last_resort}}));
  std::shared_ptr<const fv::routing::RouteRules> shipped;
  ASSERT_TRUE(fv::routing::RouteRules::Load(FV_ROUTE_RULES_FILE, &shipped).ok());
  double car_service = 0.0;
  ASSERT_TRUE(fv::routing::ProfileSetting(*shipped->Find("car"), "classes.service", &car_service));
  user.Set(std::string(fv::desk::kRouteAdjustmentsPrefix) + "car",
           fv::desk::FormatStopChoices(
               {{"classes.service", fv::routing::LegendStopOf(CostTermKind::kClass, car_service)}}));
  EXPECT_EQ(m.RulesAdjustmentText(), "Route weights: adjusted for bicycle");

  m.TakeAppState();
  ASSERT_EQ(m.job().rule_adjustments.size(), 1u);
  EXPECT_EQ(m.job().rule_adjustments.at("bicycle"),
            (fv::routing::ProfileOverrides{{"classes.tertiary", last_resort_value}}));
  ASSERT_TRUE(m.Save(dir / "adjusted.ppjob").ok());
  EXPECT_EQ(fv::pack::test::ReadFile(dir / "adjusted.ppjob"), fv::pack::test::ReadFile(dir / "plain.ppjob"));
  EXPECT_EQ(fv::pack::test::ReadFile(dir / "adjusted.ppjob").find("classes.tertiary"), std::string::npos);

  ASSERT_TRUE(m.StartBuild(dir / "out/kiawah", false).ok());
  const_cast<PackBuildJob*>(m.build())->Wait();
  ASSERT_TRUE(m.build()->result().ok()) << m.build()->Summary();
  std::shared_ptr<const fv::routing::RouteRules> packed;
  ASSERT_TRUE(fv::routing::RouteRules::Load(dir / "out/kiawah/bike-weights.json", &packed).ok());
  double w = 0.0;
  ASSERT_TRUE(fv::routing::ProfileSetting(*packed->Find("bicycle"), "classes.tertiary", &w));
  EXPECT_EQ(w, last_resort_value);

  user.Set(std::string(fv::desk::kRouteAdjustmentsPrefix) + "foot",
           fv::desk::FormatStopChoices({{"classes.residential", last_resort}}));
  EXPECT_EQ(m.RulesAdjustmentText(), "Route weights: adjusted for bicycle, foot");

  // With the positions reset the rules file is copied as is.
  user.ErasePrefix(fv::desk::kRouteAdjustmentsPrefix);
  EXPECT_EQ(m.RulesAdjustmentText(), "Route weights: as shipped");
  ASSERT_TRUE(m.StartBuild(dir / "out/plain", false).ok());
  const_cast<PackBuildJob*>(m.build())->Wait();
  ASSERT_TRUE(m.build()->result().ok()) << m.build()->Summary();
  EXPECT_TRUE(m.job().rule_adjustments.empty());
  EXPECT_EQ(fv::pack::test::ReadFile(dir / "out/plain/bike-weights.json"),
            fv::pack::test::ReadFile(FV_ROUTE_RULES_FILE));
}

TEST(PackBuilderModel, ProblemsNameWhatIsMissingAndBoundsAreOrdered) {
  ScratchDir dir;
  PackBuilderModel m(RepoDefaults());
  // Name, area, tiles and roads; empty styles mean the shipped ones.
  EXPECT_GE(m.Problems().size(), 4u);
  EXPECT_EQ(m.StartBuild(dir / "out", false).code, fv::kInvalidArg);
  m.SetJob(MakeJob(dir));
  EXPECT_TRUE(m.Problems().empty());
  m.SetBounds(PackBounds{-79.97, 32.67, -80.17, 32.55});
  EXPECT_TRUE(SameBounds(m.bounds(), Kiawah()));
  // z0–14 over Kiawah: a handful of tiles per low zoom, a few hundred at 14.
  EXPECT_GT(m.EstimatedTiles(), 100);
  EXPECT_LT(m.EstimatedTiles(), 1000);
}

// Unnamed styles and rules are not problems: the build takes the shipped files.
TEST(PackBuilderModel, EmptyStylesAndRulesAreTheShippedDefaults) {
  ScratchDir dir;
  fv::pack::PackDefaults d = RepoDefaults();
  d.style_light = FV_PACK_STYLE_LIGHT;
  d.style_dark = FV_PACK_STYLE_DARK;
  PackBuilderModel m(d);
  PackJob job = MakeJob(dir);
  job.style_light.clear();
  job.style_dark.clear();
  job.rules.clear();
  m.SetJob(job);
  EXPECT_TRUE(m.Problems().empty());
  EXPECT_EQ(PackBuilderModel::DefaultText(m.defaults().style_light), "Peregrine default (osm-bike-style.json)");
  EXPECT_EQ(PackBuilderModel::DefaultText(m.defaults().style_dark),
            "Peregrine default (osm-bike-style-dark.json)");
  EXPECT_EQ(PackBuilderModel::DefaultText(""), "");

  ASSERT_TRUE(m.Save(dir / "k.ppjob").ok());
  const std::string saved = fv::pack::test::ReadFile(dir / "k.ppjob");
  EXPECT_EQ(saved.find("\"styles\""), std::string::npos) << saved;
  EXPECT_EQ(saved.find("\"rules\""), std::string::npos) << saved;

  ASSERT_TRUE(m.StartBuild(dir / "out/kiawah", false).ok());
  const_cast<PackBuildJob*>(m.build())->Wait();
  ASSERT_TRUE(m.build()->result().ok()) << m.build()->Summary();
  const std::string pack = dir / "out/kiawah";
  EXPECT_EQ(fv::pack::test::ReadFile(pack + "/style.json"), fv::pack::test::ReadFile(FV_PACK_STYLE_LIGHT));
  EXPECT_EQ(fv::pack::test::ReadFile(pack + "/style-dark.json"),
            fv::pack::test::ReadFile(FV_PACK_STYLE_DARK));
  EXPECT_EQ(fv::pack::test::ReadFile(pack + "/bike-weights.json"),
            fv::pack::test::ReadFile(FV_ROUTE_RULES_FILE));
}

// MARK: Elevation

/** A cover of half of Kiawah by lidar and DTED west of -80.07, and none east of -80. */
PackElevationCover FakeCover(const PackBounds& b) {
  PackElevationCover c;
  if (!b.Valid() || b.west > -80.0) return c;
  c.sources = {"/dem/lidar", "/dem/dted"};
  c.lidar = c.dted = true;
  c.covered = 0.5;
  return c;
}

bool HasWarning(const PackBuilderModel& m, const std::string& text) {
  for (const std::string& w : m.Warnings())
    if (w.find(text) != std::string::npos) return true;
  return false;
}

// The box follows the area's cover until the user sets it; the snapshot
// takes the cover's sources with the box on and none with it off.
TEST(PackBuilderModel, IncludeElevationFollowsTheCoverUntilSet) {
  ScratchDir dir;
  int calls = 0;
  PackBuilderModel m(RepoDefaults(), [&](const PackBounds& b) {
    ++calls;
    return FakeCover(b);
  });
  m.NewJob(fv::pack::SourcesMode::kManual);
  EXPECT_EQ(m.ElevationText(), "Draw the area first");
  m.SetJob(MakeJob(dir));
  EXPECT_TRUE(m.include_elevation());
  EXPECT_EQ(m.ElevationText(), "Lidar and DTED cover 50% of the area");
  ASSERT_EQ(m.Warnings().size(), 1u);
  EXPECT_EQ(m.Warnings()[0], "50% of the area has no elevation; heights there are interpolated.");
  EXPECT_TRUE(m.Problems().empty());

  // An area with no cover turns the box off; no warning while it is off.
  const PackBounds east{-79.9, 32.55, -79.8, 32.67};
  m.SetBounds(east);
  EXPECT_FALSE(m.include_elevation());
  EXPECT_EQ(m.ElevationText(), "No elevation over the area");
  EXPECT_TRUE(m.Warnings().empty());
  m.SetBounds(Kiawah());
  EXPECT_TRUE(m.include_elevation());
  m.TakeAppState();
  EXPECT_EQ(m.job().elevation, (std::vector<std::string>{"/dem/lidar", "/dem/dted"}));

  // Once set, the box stays as the user left it.
  m.SetIncludeElevation(false);
  m.SetBounds(east);
  m.SetBounds(Kiawah());
  EXPECT_FALSE(m.include_elevation());
  EXPECT_TRUE(m.Warnings().empty());
  m.TakeAppState();
  EXPECT_TRUE(m.job().elevation.empty());
  m.SetIncludeElevation(true);
  m.SetBounds(east);
  EXPECT_TRUE(m.include_elevation());
  ASSERT_EQ(m.Warnings().size(), 1u);
  EXPECT_EQ(m.Warnings()[0], "No elevation covers the area; Include elevation in routes has no effect.");
  EXPECT_TRUE(m.Problems().empty());
  EXPECT_GE(calls, 6);

  // An opened job keeps the file's value wherever the area lies.
  m.SetBounds(Kiawah());
  m.SetIncludeElevation(false);
  ASSERT_TRUE(m.Save(dir / "k.ppjob").ok());
  const std::string saved = fv::pack::test::ReadFile(dir / "k.ppjob");
  EXPECT_NE(saved.find("\"include_elevation\": false"), std::string::npos) << saved;
  PackBuilderModel opened(RepoDefaults(), FakeCover);
  ASSERT_TRUE(opened.Open(dir / "k.ppjob").ok());
  EXPECT_FALSE(opened.include_elevation());
  opened.SetBounds(PackBounds{-80.16, 32.56, -79.98, 32.66});
  EXPECT_FALSE(opened.include_elevation());

  // A new job follows the cover again.
  opened.NewJob(fv::pack::SourcesMode::kManual);
  opened.SetBounds(Kiawah());
  EXPECT_TRUE(opened.include_elevation());
}

/** A lidar GeoTIFF over the west half of Kiawah (west of -80.07), catalogued. */
struct KiawahLidar {
  explicit KiawahLidar(const ScratchDir& dir) {
    fs::create_directories(fs::path(dir / "data/lidar"));
    fv::test_dem::DemSpec dem;
    dem.width = 100;
    dem.height = 120;
    dem.scale = {0.001, 0.001, 0.0};
    dem.tiepoint = {0, 0, 0, Kiawah().west, Kiawah().north, 0};
    fv::test_dem::WriteDem(dir / "data/lidar/west.tif", dem);
    fv::ClearFormatRegistryForTest();
    fv::RegisterBuiltinFormats();
    int64_t id = 0;
    int frames = 0;
    EXPECT_TRUE(catalog.Open(":memory:").ok());
    EXPECT_TRUE(catalog.AddDataSource(dir / "data/lidar", "lidar", 0, &id).ok());
    EXPECT_TRUE(catalog.Scan(id, &frames).ok());
    EXPECT_EQ(frames, 1);
  }
  ~KiawahLidar() { fv::ClearFormatRegistryForTest(); }
  fv::Catalog catalog;
};

// Coverage comes from the catalog's rectangles over the area.
TEST(PackBuilderModel, CatalogElevationCoverMeasuresTheArea) {
  ScratchDir dir;
  KiawahLidar lidar(dir);
  const PackElevationCover half = fv::desk::CatalogElevationCover(lidar.catalog, Kiawah());
  EXPECT_EQ(half.sources, std::vector<std::string>{dir / "data/lidar"});
  EXPECT_TRUE(half.lidar);
  EXPECT_FALSE(half.dted);
  EXPECT_NEAR(half.covered, 0.5, 0.02);
  const PackElevationCover inside =
      fv::desk::CatalogElevationCover(lidar.catalog, PackBounds{-80.15, 32.57, -80.09, 32.65});
  EXPECT_EQ(inside.covered, 1.0);
  const PackElevationCover none =
      fv::desk::CatalogElevationCover(lidar.catalog, PackBounds{-80.0, 32.57, -79.98, 32.65});
  EXPECT_TRUE(none.sources.empty());
  EXPECT_EQ(none.covered, 0.0);
  EXPECT_FALSE(fv::desk::CatalogElevationCover(lidar.catalog, PackBounds{}).covered > 0);
}

// The box on builds heights from the catalog's lidar; off, the snapshot
// clears the sources and the manifest says the pack has no elevation.
TEST(PackBuilderModel, TheElevationBoxDecidesTheGraphsHeights) {
  ScratchDir dir;
  KiawahLidar lidar(dir);
  PackBuilderModel m(RepoDefaults(), [&](const PackBounds& b) {
    return fv::desk::CatalogElevationCover(lidar.catalog, b);
  });
  m.SetJob(MakeJob(dir));
  EXPECT_TRUE(m.include_elevation());
  EXPECT_EQ(m.ElevationText(), "Lidar covers 50% of the area");
  EXPECT_TRUE(HasWarning(m, "50% of the area has no elevation"));
  ASSERT_TRUE(m.StartBuild(dir / "out/on", false).ok());
  const_cast<PackBuildJob*>(m.build())->Wait();
  ASSERT_TRUE(m.build()->result().ok()) << m.build()->Summary();
  EXPECT_EQ(m.job().elevation, std::vector<std::string>{dir / "data/lidar"});
  EXPECT_TRUE(m.build()->report().graph.has_elevation);
  fv::pack::PackManifest manifest;
  ASSERT_TRUE(fv::pack::ReadManifest(dir / "out/on", &manifest).ok());
  EXPECT_TRUE(manifest.elevation);

  m.SetIncludeElevation(false);
  EXPECT_TRUE(m.Warnings().empty());
  ASSERT_TRUE(m.StartBuild(dir / "out/off", false).ok());
  const_cast<PackBuildJob*>(m.build())->Wait();
  ASSERT_TRUE(m.build()->result().ok()) << m.build()->Summary();
  EXPECT_TRUE(m.job().elevation.empty());
  EXPECT_FALSE(m.build()->report().graph.has_elevation);
  ASSERT_TRUE(fv::pack::ReadManifest(dir / "out/off", &manifest).ok());
  EXPECT_FALSE(manifest.elevation);
}

// With the box on over an area no elevation covers, the build still runs and has no heights.
TEST(PackBuilderModel, NoElevationOverTheAreaIsAWarningAndAFlatGraph) {
  ScratchDir dir;
  PackBuilderModel m(RepoDefaults(), [](const PackBounds&) { return PackElevationCover{}; });
  m.SetJob(MakeJob(dir));
  EXPECT_FALSE(m.include_elevation());
  m.SetIncludeElevation(true);
  EXPECT_TRUE(HasWarning(m, "No elevation covers the area"));
  EXPECT_TRUE(m.Problems().empty());
  ASSERT_TRUE(m.StartBuild(dir / "out/flat", false).ok());
  const_cast<PackBuildJob*>(m.build())->Wait();
  ASSERT_TRUE(m.build()->result().ok()) << m.build()->Summary();
  fv::pack::PackManifest manifest;
  ASSERT_TRUE(fv::pack::ReadManifest(dir / "out/flat", &manifest).ok());
  EXPECT_FALSE(manifest.elevation);
}

/** The repo's testdata, or "" when it is absent. */
std::string Testdata(const std::string& rel) {
  const char* root = std::getenv("FVW_TESTDATA_DIR");
  if (root == nullptr || !fs::exists(std::string(root) + "/" + rel)) return std::string();
  return std::string(root) + "/" + rel;
}

// The Atlanta pack's area lies wholly inside testdata/lidar; one half off its east edge is half covered.
TEST(PackBuilderModel, AtlantaLidarCoversTheAtlantaArea) {
  const std::string lidar_dir = Testdata("lidar");
  if (lidar_dir.empty()) GTEST_SKIP() << "no testdata/lidar";
  fv::ClearFormatRegistryForTest();
  fv::RegisterBuiltinFormats();
  fv::Catalog catalog;
  ASSERT_TRUE(catalog.Open(":memory:").ok());
  int64_t id = 0;
  int frames = 0;
  ASSERT_TRUE(catalog.AddDataSource(lidar_dir, "lidar", 0, &id).ok());
  ASSERT_TRUE(catalog.Scan(id, &frames).ok());
  fv::ClearFormatRegistryForTest();
  ASSERT_GE(frames, 1);

  // atlanta.ppjob's bounds.
  const PackElevationCover atlanta =
      fv::desk::CatalogElevationCover(catalog, PackBounds{-84.61, 33.67, -84.25, 33.97});
  EXPECT_EQ(atlanta.covered, 1.0);
  EXPECT_EQ(atlanta.sources, std::vector<std::string>{lidar_dir});

  // output_USGS10m.tif ends at -84.0404; this area runs 0.2 degrees either side of -84.04.
  const PackBounds half_off{-84.24, 33.7, -83.84, 33.9};
  PackBuilderModel m(RepoDefaults(), [&](const PackBounds& b) {
    return fv::desk::CatalogElevationCover(catalog, b);
  });
  m.SetBounds(half_off);
  EXPECT_NEAR(m.elevation_cover().covered, 0.5, 0.02);
  EXPECT_TRUE(m.include_elevation());
  EXPECT_EQ(m.Warnings(),
            std::vector<std::string>{"50% of the area has no elevation; heights there are interpolated."});
}

TEST(PackBuildJob, BuildsAPackAndCancels) {
  ScratchDir dir;
  PackBuilderModel m(RepoDefaults());
  m.SetJob(MakeJob(dir));
  ASSERT_TRUE(m.StartBuild(dir / "out/kiawah", true).ok());
  const_cast<PackBuildJob*>(m.build())->Wait();
  EXPECT_FALSE(m.Building());
  ASSERT_TRUE(m.build()->result().ok()) << m.build()->Summary();
  EXPECT_TRUE(m.build()->Progress().finished);
  EXPECT_TRUE(fs::is_regular_file(dir / "out/kiawah/pack.json"));
  EXPECT_TRUE(fs::is_regular_file(dir / "out/kiawah.pippinpack"));
  fv::pack::PackManifest manifest;
  ASSERT_TRUE(fv::pack::ReadManifest(dir / "out/kiawah", &manifest).ok());
  EXPECT_EQ(manifest.name, "Kiawah Island");
  const std::string summary = m.build()->Summary();
  EXPECT_NE(summary.find("Built "), std::string::npos) << summary;
  EXPECT_NE(summary.find("2 points"), std::string::npos) << summary;

  PackBuildJob job(m.job(), RepoDefaults(), dir / "out/cancelled", {});
  job.Cancel();
  job.Wait();
  EXPECT_EQ(job.result().code, fv::kInterrupted);
  EXPECT_EQ(job.Summary(), "Build cancelled.");
  EXPECT_FALSE(fs::exists(dir / "out/cancelled"));
  EXPECT_FALSE(fs::exists(dir / "out/cancelled.partial"));
}

// MARK: Tides from NOAA

bool HasProblem(const PackBuilderModel& m, const std::string& text) {
  for (const std::string& p : m.Problems())
    if (p.find(text) != std::string::npos) return true;
  return false;
}

TEST(PackBuilderModel, TidesFromNoaaResolveTheStationOffTheUiThread) {
  ScratchDir dir;
  fv::pack::test::NoaaFixture noaa(/*synthetic_hilo=*/true);
  PackBuilderModel m(RepoDefaults());
  m.SetTideOptions(noaa.Options());
  m.SetTideCacheFinder([&] { return dir / "cache/tides"; });
  PackJob job = MakeJob(dir);
  WriteFile(dir / "src/tides.json", "{}");
  job.tides = dir / "src/tides.json";
  m.SetJob(job);
  ASSERT_TRUE(m.Save(dir / "k.ppjob").ok());
  EXPECT_EQ(m.TideStationText(), "");

  const uint64_t gen = m.generation();
  m.SetTidesNoaa(true);
  EXPECT_TRUE(m.dirty());
  EXPECT_TRUE(m.TideStationPending());
  EXPECT_EQ(m.TideStationText(), "Finding the NOAA tide station…");
  m.WaitTideStation();
  EXPECT_FALSE(m.TideStationPending());
  EXPECT_GT(m.generation(), gen + 1);  // the lookup landing is a change
  ASSERT_TRUE(m.tide_station().has_value());
  EXPECT_EQ(m.tide_station()->station.id, "8667062");
  EXPECT_EQ(m.TideStationText(), "Kiawah River Bridge (8667062), 5.8 km from the area's centre");
  EXPECT_TRUE(m.Problems().empty());
  EXPECT_TRUE(fs::is_regular_file(dir / "cache/tides/noaa-stations-tidepredictions.json"));

  // Too far from any station: a problem naming the nearest.
  m.SetBounds(PackBounds{-84.61, 33.67, -84.25, 33.97});
  m.WaitTideStation();
  EXPECT_FALSE(m.tide_station().has_value());
  EXPECT_TRUE(HasProblem(m, "Purrysburg Landing, S.C. (8668701)"));
  // A station chosen by hand is used however far it is; one NOAA lacks is a problem.
  m.SetTidesStation(" 8667062 ");
  EXPECT_EQ(m.tides_station(), "8667062");
  m.WaitTideStation();
  EXPECT_TRUE(m.Problems().empty());
  m.SetTidesStation("123");
  m.WaitTideStation();
  EXPECT_TRUE(HasProblem(m, "no tide-prediction station 123"));
  m.SetTidesStation("");
  m.SetBounds(Kiawah());
  m.WaitTideStation();
  EXPECT_TRUE(m.Problems().empty());

  // The flag and station round trip through the .ppjob; the file stays for unchecking.
  m.SetTidesStation("8667062");
  ASSERT_TRUE(m.Save(dir / "k.ppjob").ok());
  PackBuilderModel reopened(RepoDefaults());
  reopened.SetTideOptions(noaa.Options());
  ASSERT_TRUE(reopened.Open(dir / "k.ppjob").ok());
  EXPECT_FALSE(reopened.dirty());
  EXPECT_TRUE(reopened.tides_noaa());
  EXPECT_EQ(reopened.tides_station(), "8667062");
  reopened.WaitTideStation();
  EXPECT_EQ(reopened.tide_station()->station.id, "8667062");
  reopened.SetTidesNoaa(false);
  EXPECT_EQ(reopened.TideStationText(), "");
  EXPECT_EQ(reopened.job().tides, dir / "src/tides.json");

  // The build fetches through the same transport and cache.
  ASSERT_TRUE(m.StartBuild(dir / "out/k", false).ok());
  const_cast<PackBuildJob*>(m.build())->Wait();
  ASSERT_TRUE(m.build()->result().ok()) << m.build()->Summary();
  EXPECT_EQ(m.build()->report().tide_station, "8667062");
  EXPECT_TRUE(fs::is_regular_file(dir / "out/k/tides.json"));
  EXPECT_TRUE(fs::is_regular_file(dir / "cache/tides/noaa-8667062-2026-2030.json"));
}

TEST(PackBuilderModel, TidesFromNoaaWithoutATransportIsAProblem) {
  ScratchDir dir;
  PackBuilderModel m(RepoDefaults());
  m.SetTideOptions(fv::pack::NoaaTideOptions{});
  m.SetJob(MakeJob(dir));
  m.SetTidesNoaa(true);
  EXPECT_FALSE(m.TideStationPending());
  EXPECT_TRUE(HasProblem(m, "network transport"));
  EXPECT_NE(m.TideStationText().find("No network transport"), std::string::npos);
}

// MARK: Tiles from .osm.pbf

#ifndef _WIN32
/**
 * Writes a fake tilemaker to `dir`/tm/tilemaker that records its working
 * directory in `dir`/cwd.txt and copies `fixture` to its --output.
 */
std::string WriteFakeTilemaker(const ScratchDir& dir, const std::string& fixture) {
  const std::string path = dir / "tm/tilemaker";
  WriteFile(path, "#!/bin/sh\n"
                  "pwd > '" + dir / "cwd.txt" + "'\n"
                  "while [ $# -gt 0 ]; do\n"
                  "  if [ \"$1\" = --output ]; then cp '" + fixture + "' \"$2\"; fi\n"
                  "  shift\n"
                  "done\n");
  fs::permissions(path, fs::perms::owner_all, fs::perm_options::add);
  return path;
}

fv::pack::PackDefaults OsmDefaults() {
  fv::pack::PackDefaults d = RepoDefaults();
  d.tilemaker_config = FV_TILEMAKER_CONFIG;
  d.tilemaker_process = FV_TILEMAKER_PROCESS;
  // With user settings the build takes the OSM styles in use, else these.
  d.style_light = FV_PACK_STYLE_LIGHT;
  d.style_dark = FV_PACK_STYLE_DARK;
  return d;
}

TEST(PackBuilderModel, AcceptsAnOsmPbfTilesSource) {
  ScratchDir dir;
  PackBuilderModel m(OsmDefaults());
  PackJob job = MakeJob(dir);
  WriteFile(dir / "src/kiawah.osm.pbf", "pbf");
  job.tiles_source = dir / "src/kiawah.osm.pbf";
  m.SetJob(job);
  EXPECT_TRUE(m.TilesFromOsm());

  m.SetTilemaker(dir / "absent/tilemaker");
  const std::vector<std::string> problems = m.Problems();
  ASSERT_EQ(problems.size(), 1u);
  EXPECT_NE(problems[0].find(dir / "absent/tilemaker"), std::string::npos) << problems[0];

  m.SetTilemaker(WriteFakeTilemaker(dir, dir / "src/region.mbtiles"));
  EXPECT_TRUE(m.Problems().empty());
  EXPECT_NE(m.EstimateText().find("built with tilemaker"), std::string::npos) << m.EstimateText();

  job.tiles_source = dir / "src/region.mbtiles";
  m.SetJob(job);
  EXPECT_FALSE(m.TilesFromOsm());
  EXPECT_EQ(m.EstimateText().find("tilemaker"), std::string::npos) << m.EstimateText();
  EXPECT_EQ(m.EstimateText().rfind("About ", 0), 0u) << m.EstimateText();
}

TEST(PackBuildJob, TilemakerSettingsReachTheBuild) {
  ScratchDir dir;
  PackBuilderModel m(OsmDefaults());
  fv::desk::UserSettings user;
  m.SetUserSettings(&user);
  PackJob job = MakeJob(dir);
  WriteFile(dir / "src/kiawah.osm.pbf", "pbf");
  job.tiles_source = dir / "src/kiawah.osm.pbf";
  job.tiles_max_zoom = 11;
  m.SetJob(job);
  fs::create_directories(dir / "resources");
  user.Set(fv::desk::kPackTilemakerKey, WriteFakeTilemaker(dir, dir / "src/region.mbtiles"));
  m.SetTilemakerDir(dir / "resources");
  EXPECT_EQ(user.Get(fv::desk::kPackTilemakerDirKey), dir / "resources");
  EXPECT_EQ(m.tilemaker(), dir / "tm/tilemaker");

  ASSERT_TRUE(m.StartBuild(dir / "out/kiawah", false).ok());
  const_cast<PackBuildJob*>(m.build())->Wait();
  ASSERT_TRUE(m.build()->result().ok()) << m.build()->Summary();
  EXPECT_EQ(fs::weakly_canonical(fv::pack::test::ReadFile(dir / "cwd.txt").substr(
                0, fv::pack::test::ReadFile(dir / "cwd.txt").find('\n'))),
            fs::weakly_canonical(dir / "resources"));
  EXPECT_EQ(m.build()->report().tiles.max_zoom, 11);

  // Clearing a setting removes the key, so the fallbacks apply again.
  m.SetTilemakerDir("");
  EXPECT_FALSE(user.Has(fv::desk::kPackTilemakerDirKey));
}
#endif  // _WIN32

// MARK: pippin.ini settings

/** The choice values a setting offers, in order. */
std::vector<std::string> ChoiceValues(const fv::desk::PackSetting& s) {
  std::vector<std::string> v;
  for (const auto& c : s.choices) v.push_back(c.value);
  return v;
}

TEST(PackBuilderSettings, PagesFollowTheSchemaAndTheJob) {
  ScratchDir dir;
  PackBuilderModel m(RepoDefaults());
  ASSERT_TRUE(m.has_settings());
  m.SetJob(MakeJob(dir));
  const auto pages = m.SettingsPages();
  ASSERT_EQ(pages.size(), 5u);
  EXPECT_EQ(pages[0].id, "map");
  auto beach = [&] {
    for (const auto& p : m.SettingsPages()) {
      if (p.id == "beach") return p;
    }
    return fv::desk::PackSettingsPage{};
  };
  EXPECT_FALSE(beach().available);
  EXPECT_FALSE(beach().note.empty());
  PackJob j = m.job();
  j.graph_beach = true;
  m.SetJob(j);
  EXPECT_TRUE(beach().available);
  EXPECT_EQ(m.Settings("beach").size(), 7u);
}

TEST(PackBuilderSettings, OnlyAValueThatDiffersFromThePacksOwnIsKept) {
  ScratchDir dir;
  PackBuilderModel m(RepoDefaults());
  m.SetJob(MakeJob(dir));
  auto radius = m.Setting("routing.pick_radius_m");
  ASSERT_NE(radius.spec, nullptr);
  EXPECT_EQ(radius.text, "50");
  EXPECT_FALSE(radius.overridden);

  const uint64_t gen = m.generation();
  ASSERT_TRUE(m.SetSetting("routing.pick_radius_m", "80").ok());
  EXPECT_GT(m.generation(), gen);
  EXPECT_EQ(m.job().ini_set.at("routing.pick_radius_m"), "80");
  EXPECT_TRUE(m.Setting("routing.pick_radius_m").overridden);
  ASSERT_TRUE(m.SetSetting("routing.pick_radius_m", "50.0").ok());
  EXPECT_EQ(m.job().ini_set.count("routing.pick_radius_m"), 0u);

  fv::Status st = m.SetSetting("routing.pick_radius_m", "500");
  EXPECT_EQ(st.code, fv::kInvalidArg);
  EXPECT_NE(st.message.find("20 to 150 m"), std::string::npos) << st.message;
  EXPECT_FALSE(m.SetSetting("routing.pick_radius_m", "wide").ok());

  // Values the job derives: the search text starts empty, the wind point at the centre.
  EXPECT_EQ(m.Setting("search.initial_text").text, "");
  ASSERT_TRUE(m.SetSetting("search.initial_text", "Boardwalk").ok());
  EXPECT_EQ(m.job().ini_set.at("search.initial_text"), "\"Boardwalk\"");
  EXPECT_FALSE(m.SetSetting("search.initial_text", "say \"hi\"").ok());
  char centre[32];
  std::snprintf(centre, sizeof centre, "%.4f", m.job().bounds.Center().lat);
  EXPECT_EQ(m.Setting("wind.lat").text, centre);
  PackBuilderModel empty(RepoDefaults());
  EXPECT_EQ(empty.Setting("wind.lat").text, "");

  ASSERT_TRUE(m.SetSetting("points.show_labels", "false").ok());
  m.ResetSetting("points.show_labels");
  EXPECT_EQ(m.Setting("points.show_labels").text, "true");
  EXPECT_EQ(m.job().ini_set.count("points.show_labels"), 0u);
}

TEST(PackBuilderSettings, ChoicesFollowTheRulesAndTheJobsInputs) {
  ScratchDir dir;
  PackBuilderModel m(RepoDefaults());
  m.SetJob(MakeJob(dir));
  EXPECT_EQ(ChoiceValues(m.Setting("routing.legs")), (std::vector<std::string>{"roads", "rhumb"}));
  const auto profiles = ChoiceValues(m.Setting("routing.profile"));
  EXPECT_NE(std::find(profiles.begin(), profiles.end(), "foot"), profiles.end());
  ASSERT_TRUE(m.SetSetting("routing.profile", "foot").ok());
  EXPECT_FALSE(m.SetSetting("routing.profile", "skateboard").ok());
  EXPECT_EQ(m.Setting("movingmap.symbol").choices[1].label, "Aircraft");

  PackJob j = m.job();
  j.graph_sources.clear();
  m.SetJob(j);
  // The held "roads" stays listed, marked, but cannot be chosen again.
  const auto legs = m.Setting("routing.legs");
  EXPECT_EQ(ChoiceValues(legs), (std::vector<std::string>{"rhumb", "roads"}));
  EXPECT_EQ(legs.choices[1].label, "Roads (needs a road graph)");
  EXPECT_FALSE(m.SetSetting("routing.legs", "roads").ok());
  EXPECT_TRUE(m.SetSetting("routing.legs", "rhumb").ok());
}

TEST(PackBuilderSettings, OptionalKeysStartUnsetAndAppKeysAreNotSettings) {
  ScratchDir dir;
  PackBuilderModel m(RepoDefaults());
  m.SetJob(MakeJob(dir));
  auto passable = m.Setting("beach.walk_passable_below_m");
  ASSERT_NE(passable.spec, nullptr);
  EXPECT_FALSE(passable.set);
  ASSERT_TRUE(m.SetSetting("beach.walk_passable_below_m", "1.1").ok());
  EXPECT_TRUE(m.Setting("beach.walk_passable_below_m").set);
  ASSERT_TRUE(m.SetSetting("beach.walk_passable_below_m", "").ok());
  EXPECT_EQ(m.job().ini_set.count("beach.walk_passable_below_m"), 0u);

  EXPECT_EQ(m.Setting("display.follow_fps").spec, nullptr);
  EXPECT_FALSE(m.SetSetting("display.follow_fps", "30").ok());
  EXPECT_FALSE(m.SetSetting("pippin.mbtiles", "\"x.mbtiles\"").ok());
}

TEST(PackBuilderSettings, OverridesSurviveTheJobFileAndReachThePack) {
  ScratchDir dir;
  PackBuilderModel m(RepoDefaults());
  PackJob job = MakeJob(dir);
  job.graph_beach = true;
  m.SetJob(job);
  ASSERT_TRUE(m.SetSetting("routing.pick_radius_m", "80").ok());
  ASSERT_TRUE(m.SetSetting("points.show_labels", "false").ok());
  ASSERT_TRUE(m.SetSetting("beach.walk_passable_below_m", "1.1").ok());
  ASSERT_TRUE(m.Save(dir / "k.ppjob").ok());

  PackBuilderModel reopened(RepoDefaults());
  ASSERT_TRUE(reopened.Open(dir / "k.ppjob").ok());
  EXPECT_EQ(reopened.Setting("routing.pick_radius_m").text, "80");
  EXPECT_TRUE(reopened.Setting("routing.pick_radius_m").overridden);

  ASSERT_TRUE(reopened.StartBuild(dir / "out/k", false).ok());
  const_cast<PackBuildJob*>(reopened.build())->Wait();
  ASSERT_TRUE(reopened.build()->result().ok()) << reopened.build()->Summary();
  const std::string ini = fv::pack::test::ReadFile(dir / "out/k/pippin.ini");
  EXPECT_NE(ini.find("\npick_radius_m = 80\n"), std::string::npos);
  EXPECT_NE(ini.find("\nshow_labels = false\n"), std::string::npos);
  EXPECT_NE(ini.find("\nwalk_passable_below_m = 1.1\n"), std::string::npos);
}

// MARK: AOI editor

class AoiEditorTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fd_.shell().provides_pack_builder = true;
    auto& mv = fd_.desk().map_view();
    mv.SetViewport(mv.View().WithCamera(GeoPoint{32.61, -80.07}, 200000, 0));
    ASSERT_TRUE(fd_.Run({"tools.pack_builder"}).ok());
    ASSERT_NE(fd_.shell().pack_builder, nullptr);
    ASSERT_TRUE(fd_.desk().EditPackArea(true).ok());
    ASSERT_TRUE(fd_.desk().EditingPackArea());
    aoi_ = std::dynamic_pointer_cast<AoiOverlay>(
        fd_.desk().overlays().FirstOfType(fv::desk::kPackAoiTypeId));
    ASSERT_NE(aoi_, nullptr);
    Draw();
  }
  void Draw() {
    proj_ = fd_.desk().map_view().View().Projection();
    fv::CpuCanvas canvas(proj_.SurfaceSize().width, proj_.SurfaceSize().height);
    ASSERT_TRUE(aoi_->OnDraw(proj_, canvas).ok());
  }
  GeoPoint GeoAt(int x, int y) const {
    GeoPoint g;
    EXPECT_TRUE(proj_.SurfaceToGeo(x, y, &g).ok());
    return g;
  }
  fv::PixelPoint PixelOf(double lat, double lon) const {
    double x = 0, y = 0;
    EXPECT_TRUE(proj_.GeoToSurface({lat, lon}, &x, &y).ok());
    return {static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y))};
  }
  static fv::MouseEvent At(fv::PixelPoint p) {
    fv::MouseEvent e;
    e.x = p.x;
    e.y = p.y;
    return e;
  }
  void Drag(fv::PixelPoint from, fv::PixelPoint to) {
    auto& ov = fd_.desk().overlays();
    ASSERT_TRUE(ov.RouteMouseDown(At(from)));
    ov.RouteMouseMove(At({(from.x + to.x) / 2, (from.y + to.y) / 2}));
    ov.RouteMouseMove(At(to));
    ov.RouteMouseUp(At(to));
    EXPECT_FALSE(aoi_->dragging());
    EXPECT_EQ(ov.mouse_capture(), nullptr);
    Draw();
  }
  PackBuilderModel& model() { return *fd_.shell().pack_builder; }

  FakeDesk fd_;
  std::shared_ptr<AoiOverlay> aoi_;
  MapProjection proj_;
};

TEST_F(AoiEditorTest, DragOnAnEmptyMapDrawsTheBoxInGeoCoordinates) {
  EXPECT_FALSE(model().bounds().Valid());
  EXPECT_EQ(aoi_->EditHintAt({100, 100}), "Draw the pack area");
  Drag({500, 100}, {300, 400});
  const GeoPoint a = GeoAt(500, 100), b = GeoAt(300, 400);
  EXPECT_TRUE(SameBounds(model().bounds(), PackBounds{b.lon, b.lat, a.lon, a.lat}));
  EXPECT_TRUE(model().dirty());
}

TEST_F(AoiEditorTest, HandlesResizeAndTheInsideMoves) {
  model().SetBounds(Kiawah());
  Draw();
  const PackBounds k = Kiawah();

  // North-east corner: only north and east move.
  const fv::PixelPoint ne = PixelOf(k.north, k.east);
  EXPECT_EQ(aoi_->EditHintAt(ne), "Resize the pack area");
  Drag(ne, {ne.x + 40, ne.y - 30});
  const GeoPoint ne2 = GeoAt(ne.x + 40, ne.y - 30);
  EXPECT_TRUE(SameBounds(model().bounds(), PackBounds{k.west, k.south, ne2.lon, ne2.lat}));

  // West edge: only west moves.
  const PackBounds r = model().bounds();
  const fv::PixelPoint w = PixelOf((r.south + r.north) / 2, r.west);
  Drag(w, {w.x - 25, w.y + 10});
  EXPECT_NEAR(model().bounds().west, GeoAt(w.x - 25, w.y).lon, 1e-9);
  EXPECT_EQ(model().bounds().south, r.south);
  EXPECT_EQ(model().bounds().north, r.north);
  EXPECT_EQ(model().bounds().east, r.east);

  // Inside: the box moves by the drag and keeps its size in degrees.
  const PackBounds before = model().bounds();
  const fv::PixelPoint c = PixelOf((before.south + before.north) / 2, (before.west + before.east) / 2);
  EXPECT_EQ(aoi_->EditHintAt(c), "Move the pack area");
  Drag(c, {c.x + 60, c.y + 20});
  const GeoPoint g0 = GeoAt(c.x, c.y), g1 = GeoAt(c.x + 60, c.y + 20);
  const double dlat = g1.lat - g0.lat, dlon = g1.lon - g0.lon;
  EXPECT_TRUE(SameBounds(model().bounds(), PackBounds{before.west + dlon, before.south + dlat,
                                                      before.east + dlon, before.north + dlat},
                         1e-6));
}

TEST_F(AoiEditorTest, EscapeAndAClickLeaveTheBoxAlone) {
  model().SetBounds(Kiawah());
  Draw();
  auto& ov = fd_.desk().overlays();
  const fv::PixelPoint ne = PixelOf(Kiawah().north, Kiawah().east);
  ASSERT_TRUE(ov.RouteMouseDown(At(ne)));
  ov.RouteMouseMove(At({ne.x + 50, ne.y}));
  EXPECT_FALSE(SameBounds(model().bounds(), Kiawah()));
  fv::KeyEvent esc;
  esc.key = fv::Key::kEscape;
  EXPECT_TRUE(aoi_->OnKeyDown(esc));
  EXPECT_TRUE(SameBounds(model().bounds(), Kiawah()));
  EXPECT_EQ(ov.mouse_capture(), nullptr);

  // A click outside the box is not a zero-size box.
  Drag({20, 20}, {20, 20});
  EXPECT_TRUE(SameBounds(model().bounds(), Kiawah()));
}

TEST_F(AoiEditorTest, LeavingRemovesTheOverlayAndTheMapPansAgain) {
  ASSERT_TRUE(fd_.desk().EditPackArea(false).ok());
  EXPECT_FALSE(fd_.desk().EditingPackArea());
  EXPECT_EQ(fd_.desk().overlays().FirstOfType(fv::desk::kPackAoiTypeId), nullptr);
  // The model outlives the overlay; reopening edits the same box.
  model().SetBounds(Kiawah());
  ASSERT_TRUE(fd_.desk().EditPackArea(true).ok());
  auto again = std::dynamic_pointer_cast<AoiOverlay>(
      fd_.desk().overlays().FirstOfType(fv::desk::kPackAoiTypeId));
  ASSERT_NE(again, nullptr);
  EXPECT_TRUE(SameBounds(model().bounds(), Kiawah()));
}

TEST(PackBuilderTool, IsUnderToolsAndOffersOpenFeatureLayers) {
  FakeDesk fd;
  EXPECT_FALSE(fd.desk().commands().IsEnabled("tools.pack_builder"));
  fd.shell().provides_pack_builder = true;
  EXPECT_TRUE(fd.desk().commands().IsEnabled("tools.pack_builder"));
  bool listed = false;
  for (const fv::desk::MenuItem& item : fd.desk().menus().Find("tools")->items)
    listed = listed || item.command_id == "tools.pack_builder";
  EXPECT_TRUE(listed);

  ScratchDir dir;
  const std::string rivers = dir / "rivers.geojson";
  fs::copy_file(FV_FEATURE_RIVERS, rivers);
  fd.desk().session().OpenFile(fv::app::TypeId(), rivers);
  ASSERT_TRUE(fd.Run({"tools.pack_builder"}).ok());
  PackBuilderModel& m = *fd.shell().pack_builder;
  // Nothing is offered until there is an area.
  EXPECT_TRUE(m.overlay_offers().empty());
  m.SetBounds(PackBounds{-80.2, 32.7, -79.7, 33.1});
  fd.desk().RefreshPackOffers();
  const auto& offers = m.overlay_offers();
  ASSERT_EQ(offers.size(), 1u);
  EXPECT_EQ(offers[0].path, rivers);
  EXPECT_TRUE(offers[0].can_layer);
  EXPECT_FALSE(offers[0].can_points);  // lines
  EXPECT_EQ(m.SetOverlayRole(0, PackRole::kPoints).code, fv::kInvalidArg);
  EXPECT_TRUE(m.job().points.empty());
}

/** A GeoPackage whose one table is declared GEOMETRY and holds only points inside Kiawah. */
void WritePointOnlyGeoPackage(const std::string& path) {
  std::shared_ptr<fv::GeoPackage> gpkg;
  ASSERT_TRUE(fv::GeoPackage::Create(path, &gpkg).ok());
  fv::FeatureSchema schema;
  fv::FieldDef name;
  name.name = "name";
  schema.fields = {name};
  ASSERT_EQ(schema.geometry_type, fv::GeometryType::kGeometry);
  std::shared_ptr<fv::GeoPackageFeatureLayer> layer;
  ASSERT_TRUE(gpkg->CreateLayer("stops", schema, fv::GeoPackageLayerOptions{}, &layer).ok());
  for (const GeoPoint p : {GeoPoint{32.60, -80.10}, GeoPoint{32.61, -80.05}}) {
    fv::Feature f;
    f.geometry = fv::Geometry::Point(p);
    f.values = {fv::FieldValue(std::string("stop"))};
    ASSERT_TRUE(layer->Insert(&f).ok());
  }
  ASSERT_TRUE(gpkg->Save().ok());
}

TEST(PackBuilderTool, OffersOpenOverlaysOverTheAreaWithTheRolesTheyAllow) {
  FakeDesk fd;
  fd.shell().provides_pack_builder = true;
  ScratchDir dir;
  const std::string things = dir / "things.gpkg";
  fv::pack::test::WriteLayerFixture(things, "");
  const std::string rivers = dir / "rivers.geojson";  // Charleston harbour, north of Kiawah
  fs::copy_file(FV_FEATURE_RIVERS, rivers);
  const std::string stops = dir / "stops.gpkg";
  WritePointOnlyGeoPackage(stops);
  const std::string mine = dir / "mine.fvpoints";
  {
    fv::PointOverlay p("Mine");
    fv::MapPoint pt;
    pt.name = "Gate";
    pt.position = GeoPoint{32.6, -80.1};
    p.AddPoint(pt);
    ASSERT_TRUE(p.FileSaveAs(mine, 0).ok());
  }
  for (const std::string& f : {rivers, things, stops, mine})
    ASSERT_EQ(fd.desk().session().OpenFile(fv::app::TypeId(), f), fv::app::FlowResult::kDone) << f;

  ASSERT_TRUE(fd.Run({"tools.pack_builder"}).ok());
  PackBuilderModel& m = *fd.shell().pack_builder;
  EXPECT_TRUE(m.OverlayRows().empty());

  m.SetBounds(Kiawah());
  fd.desk().RefreshPackOffers();
  // Top of the stack first; rivers lie outside the area.
  const std::vector<PackOverlayRow> rows = m.OverlayRows();
  ASSERT_EQ(rows.size(), 4u);
  EXPECT_EQ(rows[0].path, mine);
  EXPECT_FALSE(rows[0].can_layer);
  EXPECT_TRUE(rows[0].can_points);
  EXPECT_EQ(rows[1].path, stops);
  EXPECT_TRUE(rows[1].can_layer);
  EXPECT_TRUE(rows[1].can_points);  // GEOMETRY, every feature a point
  for (size_t i : {2u, 3u}) {
    EXPECT_EQ(rows[i].path, things);
    EXPECT_TRUE(rows[i].can_layer);
    EXPECT_FALSE(rows[i].can_points);  // mixed, or lines
  }
  EXPECT_NE(rows[2].table, rows[3].table);
  for (const PackOverlayRow& r : rows) {
    EXPECT_TRUE(r.open);
    EXPECT_EQ(r.role, PackRole::kNotInPack);
  }

  EXPECT_EQ(m.SetOverlayRole(0, PackRole::kLayerOn).code, fv::kInvalidArg);
  EXPECT_EQ(m.SetOverlayRole(2, PackRole::kPoints).code, fv::kInvalidArg);
  ASSERT_TRUE(m.SetOverlayRole(1, PackRole::kPoints).ok());
  EXPECT_EQ(m.SetOverlayRole(0, PackRole::kPoints).code, fv::kInvalidArg);  // one Points only
  ASSERT_TRUE(m.SetOverlayRole(2, PackRole::kLayerOn).ok());
  ASSERT_EQ(m.job().points.size(), 1u);
  EXPECT_EQ(m.job().points[0].path, stops);
  ASSERT_EQ(m.job().layers.size(), 1u);
  EXPECT_EQ(m.job().layers[0].table, rows[2].table);
  EXPECT_TRUE(m.job().layers[0].visible);
  ASSERT_TRUE(m.SetOverlayRole(2, PackRole::kNotInPack).ok());
  EXPECT_TRUE(m.job().layers.empty());
}

// Layers take the open overlay's name, unsaved style and stack order; no Points gives an empty .fvpoints.
TEST(PackBuilderTool, ABuildTakesTheOpenLayersAsTheyAreDrawn) {
  FakeDesk fd;
  fd.desk().SetPackDefaults(RepoDefaults());
  ScratchDir dir;
  const std::string things = dir / "things.gpkg";
  fv::pack::test::WriteLayerFixture(things, "");
  ASSERT_EQ(fd.desk().session().OpenFile(fv::app::TypeId(), things), fv::app::FlowResult::kDone);
  PackBuilderModel& m = *fd.desk().PackBuilder();
  PackJob job = MakeJob(dir);
  job.points.clear();
  m.SetJob(job);
  fd.desk().RefreshPackOffers();
  ASSERT_EQ(m.OverlayRows().size(), 2u);
  // Chosen top-down: the job lists them in that order until the build.
  ASSERT_TRUE(m.SetOverlayRole(0, PackRole::kLayerOn).ok());
  ASSERT_TRUE(m.SetOverlayRole(1, PackRole::kLayerOff).ok());

  const auto features = fd.desk().overlays().OfType(fv::FeatureOverlay::kTypeId);
  ASSERT_EQ(features.size(), 2u);
  // OfType lists the top of the stack first.
  auto* top = dynamic_cast<fv::FeatureOverlay*>(features[0].get());
  auto* bottom = dynamic_cast<fv::FeatureOverlay*>(features[1].get());
  ASSERT_NE(bottom, nullptr);
  ASSERT_NE(top, nullptr);
  fv::FeatureStyle edited = top->style();
  edited.symbol.marker = fv::FeatureMarker::kSquare;
  edited.symbol.marker_size_px = 14.0;
  edited.symbol.marker_fill = fv::FvColor{10, 120, 200, 255};
  top->SetStyle(edited);  // not saved

  ASSERT_TRUE(m.StartBuild(dir / "out/kiawah", false).ok());
  const_cast<PackBuildJob*>(m.build())->Wait();
  ASSERT_TRUE(m.build()->result().ok()) << m.build()->Summary();

  // `layers.files` lists the bottom layer first, as the stack does.
  ASSERT_EQ(m.job().layers.size(), 2u);
  EXPECT_EQ(m.job().layers[0].name, bottom->Name());
  EXPECT_FALSE(m.job().layers[0].visible);
  EXPECT_EQ(m.job().layers[1].name, top->Name());
  EXPECT_TRUE(m.job().layers[1].visible);
  const fv::pack::PackReport report = m.build()->report();
  ASSERT_EQ(report.layers.size(), 2u);
  EXPECT_EQ(report.layers[1].name, top->Name());
  EXPECT_TRUE(report.layers[1].style_carried);

  std::shared_ptr<fv::GeoPackage> gpkg;
  ASSERT_TRUE(fv::GeoPackage::Open((dir / "out/kiawah") + "/" + report.layers[1].file, false, &gpkg).ok());
  std::vector<fv::GeoPackageLayerInfo> infos;
  ASSERT_TRUE(gpkg->Layers(&infos).ok());
  ASSERT_EQ(infos.size(), 1u);
  std::string json;
  ASSERT_TRUE(gpkg->ReadLayerStyle(infos[0].table, &json).ok());
  fv::FeatureStyle carried;
  ASSERT_TRUE(fv::ReadFeatureStyleJson(json, &carried).ok());
  EXPECT_EQ(carried.symbol.marker, fv::FeatureMarker::kSquare);
  EXPECT_DOUBLE_EQ(carried.symbol.marker_size_px, 14.0);

  // No Points: an empty .fvpoints the rider adds to.
  EXPECT_EQ(report.points.points, 0);
  const std::string points = dir / "out/kiawah/kiawah-island.fvpoints";
  {
    fv::PointOverlay p;
    ASSERT_TRUE(p.FileOpen(points).ok());
    EXPECT_TRUE(p.points().empty());
    fv::MapPoint pt;
    pt.name = "Picnic";
    pt.position = GeoPoint{32.6, -80.1};
    EXPECT_GT(p.AddPoint(pt), 0);
    ASSERT_TRUE(p.FileSaveAs(points, 0).ok());
  }
  fv::PointOverlay again;
  ASSERT_TRUE(again.FileOpen(points).ok());
  ASSERT_EQ(again.points().size(), 1u);
  EXPECT_EQ(again.points()[0].name, "Picnic");
}

}  // namespace
