// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// Tests for opening a built Pippin pack as a session in the desk.

#include "fv_desk_pack_session.h"

#include <gtest/gtest.h>

#include <filesystem>

#include "fv_desk_fake.h"
#include "fv_osm_format.h"
#include "fv_pack_build.h"
#include "fvkit/catalog/catalog.h"
#include "fvkit/overlay/feature_overlay.h"
#include "fvkit/overlay/point_overlay.h"
#include "pack_test_util.h"

namespace {

namespace fs = std::filesystem;
using fv::desk::FakeDesk;
using fv::desk::PackContents;
using fv::pack::PackJob;
using fv::pack::test::Kiawah;
using fv::pack::test::ScratchDir;
using fv::pack::test::WriteFile;

fv::pack::PackDefaults RepoDefaults() {
  fv::pack::PackDefaults d;
  d.ini_template = FV_PIPPIN_INI_TEMPLATE;
  d.rules = FV_ROUTE_RULES_FILE;
  d.font = FV_PACK_FONT;
  d.font_licence = FV_PACK_FONT_LICENCE;
  return d;
}

/** Builds a Kiawah pack (and its .pippinpack) from synthetic sources; returns the pack dir.
 *  With `layers`, the fixture GeoPackage's "things" (on) and "roads" (off) go in as layers. */
std::string BuildKiawahPack(const ScratchDir& dir, bool layers = false) {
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
  if (layers) {
    fv::pack::test::WriteLayerFixture(dir / "src/layers.gpkg", "");
    fv::pack::LayerSource things;
    things.path = dir / "src/layers.gpkg";
    things.table = "things";
    fv::pack::LayerSource roads = things;
    roads.table = "roads";
    roads.name = "Roads";
    roads.visible = false;
    job.layers = {things, roads};
  }
  fv::pack::PackBuildOptions options;
  options.zip = true;
  fv::pack::PackReport report;
  const fv::Status st = fv::pack::BuildPack(job, RepoDefaults(), dir / "out/kiawah", options, &report);
  EXPECT_TRUE(st.ok()) << st.message;
  return dir / "out/kiawah";
}

/** A desk over a one-source catalog file, with user values for two of the overridden keys. */
struct DeskWithCatalog {
  explicit DeskWithCatalog(const ScratchDir& dir) {
    fv::RegisterOsmFormat();
    catalog_path = dir / "user.catalog";
    fs::create_directories(dir / "user-tiles");
    fv::pack::test::MakeMbtiles(dir / "user-tiles/elsewhere.mbtiles", Kiawah(), 8, 8);
    fv::Catalog c;
    EXPECT_TRUE(c.Open(catalog_path).ok());
    int64_t id = 0;
    int frames = 0;
    EXPECT_TRUE(c.AddDataSource(dir / "user-tiles", "osm", 0, &id).ok());
    EXPECT_TRUE(c.Scan(id, &frames).ok());
    fd.settings().Set("osm.style", "/user/style.json");
    fd.settings().Set("routing.rules", "/user/rules.json");
    EXPECT_TRUE(fd.desk().OpenCatalog(catalog_path).ok());
    fd.desk().GoTo(fv::GeoPoint{40.0, -100.0}, 5e6);
  }
  FakeDesk fd;
  std::string catalog_path;
};

TEST(PackSession, ReadPackAcceptsTheFolderItsManifestAndTheZip) {
  ScratchDir dir;
  const std::string pack = BuildKiawahPack(dir);
  for (const std::string& path : {pack, pack + "/pack.json", pack + ".pippinpack"}) {
    SCOPED_TRACE(path);
    fs::create_directories(dir / "x");
    PackContents c;
    ASSERT_TRUE(fv::desk::ReadPack(path, dir / "x", &c).ok());
    EXPECT_EQ(c.manifest.name, "Kiawah Island");
    EXPECT_TRUE(fs::is_regular_file(c.mbtiles));
    EXPECT_TRUE(fs::is_regular_file(c.graph));
    EXPECT_TRUE(fs::is_regular_file(c.points));
    EXPECT_EQ(fs::path(c.style).filename(), "style.json");
    EXPECT_EQ(fs::path(c.style_dark).filename(), "style-dark.json");
    EXPECT_NEAR(c.home.west, Kiawah().west, 1e-6);
    fs::remove_all(dir / "x");
  }
  PackContents c;
  EXPECT_EQ(fv::desk::ReadPack(dir / "nowhere", dir / "y", &c).code, fv::kNotFound);
  EXPECT_FALSE(fv::desk::ReadPack(dir / "src/light.json", dir / "y", &c).ok());
  EXPECT_FALSE(fv::desk::ReadPack(dir / "src", dir / "y", &c).ok());
}

TEST(PackSession, OpeningAPackSetsMapPointsGraphRulesAndView) {
  ScratchDir dir;
  const std::string pack = BuildKiawahPack(dir);
  DeskWithCatalog w(dir);
  fv::desk::Desk& d = w.fd.desk();

  ASSERT_TRUE(d.OpenPack(pack).ok());
  ASSERT_NE(d.open_pack(), nullptr);
  const PackContents& p = *d.open_pack();
  EXPECT_NE(d.catalog_path(), w.catalog_path);
  ASSERT_NE(d.CurrentGroup(), nullptr);
  EXPECT_EQ(d.CurrentGroup()->id, "osm");
  EXPECT_EQ(d.settings().GetString("osm.style"), p.style);
  EXPECT_EQ(d.settings().GetString("routing.graph"), p.graph);
  EXPECT_EQ(d.settings().GetString("routing.rules"), p.rules);
  EXPECT_NE(d.route_planner(), nullptr);
  EXPECT_EQ(d.overlays().OfType(fv::PointOverlay::kTypeId).size(), 1u);
  const fv::GeoPoint c = d.map_view().View().Center();
  EXPECT_NEAR(c.lat, Kiawah().Center().lat, 1e-6);
  EXPECT_NEAR(c.lon, Kiawah().Center().lon, 1e-6);
  EXPECT_LT(d.map_view().View().ScaleDenom(), 1e6);

  d.SetDarkAppearance(true);
  EXPECT_EQ(d.settings().GetString("osm.style"), p.style_dark);
  d.SetDarkAppearance(false);
  EXPECT_EQ(d.settings().GetString("osm.style"), p.style);
}

TEST(PackSession, ClosingRestoresThePreviousSettingsExactly) {
  ScratchDir dir;
  const std::string pack = BuildKiawahPack(dir);
  DeskWithCatalog w(dir);
  fv::desk::Desk& d = w.fd.desk();
  const auto catalog = d.catalog();
  const std::string group = d.CurrentGroup()->id;
  const fv::view::Viewport before = d.map_view().View();
  const std::vector<std::string> keys = w.fd.settings().Keys();

  ASSERT_TRUE(d.OpenPack(pack + ".pippinpack").ok());
  const std::string extracted = d.open_pack()->dir;
  EXPECT_TRUE(fs::exists(extracted));
  EXPECT_TRUE(d.commands().IsEnabled("file.close_pack"));
  d.ClosePack();

  EXPECT_EQ(d.open_pack(), nullptr);
  EXPECT_FALSE(d.commands().IsEnabled("file.close_pack"));
  EXPECT_FALSE(fs::exists(extracted));
  EXPECT_EQ(d.catalog(), catalog);
  EXPECT_EQ(d.catalog_path(), w.catalog_path);
  EXPECT_EQ(d.CurrentGroup()->id, group);
  EXPECT_EQ(w.fd.settings().Keys(), keys);
  EXPECT_EQ(d.settings().GetString("osm.style"), "/user/style.json");
  EXPECT_EQ(d.settings().GetString("routing.rules"), "/user/rules.json");
  EXPECT_FALSE(d.settings().Has("routing.graph"));
  EXPECT_EQ(d.route_planner(), nullptr);
  EXPECT_TRUE(d.overlays().OfType(fv::PointOverlay::kTypeId).empty());
  EXPECT_NEAR(d.map_view().View().Center().lat, before.Center().lat, 1e-9);
  EXPECT_NEAR(d.map_view().View().Center().lon, before.Center().lon, 1e-9);
  EXPECT_NEAR(d.map_view().View().ScaleDenom(), before.ScaleDenom(), 1e-6);
}

TEST(PackSession, AFailedOpenChangesNothingAndTheMenuOffersIt) {
  ScratchDir dir;
  DeskWithCatalog w(dir);
  fv::desk::Desk& d = w.fd.desk();
  EXPECT_FALSE(d.commands().IsEnabled("file.open_pack"));
  w.fd.shell().provides_pack_session = true;
  ASSERT_TRUE(d.commands().IsEnabled("file.open_pack"));
  ASSERT_TRUE(d.Execute("file.open_pack").ok());
  EXPECT_EQ(w.fd.shell().pack_choices, 1);

  WriteFile(dir / "bad/pack.json", "{}");
  EXPECT_FALSE(d.OpenPack(dir / "bad").ok());
  EXPECT_EQ(d.open_pack(), nullptr);
  EXPECT_EQ(d.catalog_path(), w.catalog_path);
  EXPECT_EQ(d.settings().GetString("osm.style"), "/user/style.json");
}

TEST(PackSession, LayersOpenReadOnlyInFileOrderAndClosingRestoresTheStack) {
  ScratchDir dir;
  const std::string pack = BuildKiawahPack(dir, true);
  DeskWithCatalog w(dir);
  fv::desk::Desk& d = w.fd.desk();
  const std::string rivers = dir / "rivers.geojson";
  fs::copy_file(FV_FEATURE_RIVERS, rivers);
  d.session().OpenFile(fv::app::TypeId(), rivers);
  const std::vector<std::shared_ptr<fv::Overlay>> before = d.overlays().Overlays();
  const fv::Overlay* current = d.overlays().current();
  ASSERT_NE(current, nullptr);

  ASSERT_TRUE(d.OpenPack(pack).ok());
  ASSERT_EQ(d.open_pack()->layers.size(), 2u);
  EXPECT_TRUE(d.pack_problems().empty());
  // Top-down: the points, then the layers in reverse file order, then the user's own.
  const auto features = d.overlays().OfType(fv::FeatureOverlay::kTypeId);
  ASSERT_EQ(features.size(), 3u);
  auto* roads = dynamic_cast<fv::FeatureOverlay*>(features[0].get());
  auto* things = dynamic_cast<fv::FeatureOverlay*>(features[1].get());
  ASSERT_NE(roads, nullptr);
  ASSERT_NE(things, nullptr);
  EXPECT_EQ(roads->Name(), "Roads");
  EXPECT_EQ(things->Name(), "Things to See");
  EXPECT_TRUE(roads->read_only());
  EXPECT_TRUE(things->read_only());
  EXPECT_FALSE(roads->IsVisible());
  EXPECT_TRUE(things->IsVisible());
  EXPECT_EQ(things->AsEditTarget(), nullptr);
  EXPECT_EQ(things->layer()->Count(), fv::pack::test::ThingsInsideKiawah().size());
  const auto& stack = d.overlays().Overlays();
  EXPECT_EQ(stack.back()->type_id(), fv::PointOverlay::kTypeId);

  // Attributes are shown in a view-only form; the layer cannot be changed through it.
  std::vector<fv::Feature> all;
  ASSERT_TRUE(things->layer()->All(&all).ok());
  ASSERT_TRUE(d.EditFeature(things, all[0].id).ok());
  ASSERT_NE(d.feature_form(), nullptr);
  EXPECT_TRUE(d.feature_form()->view_only());
  EXPECT_FALSE(d.feature_form()->fields().empty());
  EXPECT_EQ(d.feature_form()->SetText(0, "renamed").code, fv::kUnsupported);
  EXPECT_FALSE(d.ApplyFeatureForm().ok());
  d.CloseFeatureForm();
  ASSERT_TRUE(d.overlays().MakeCurrent(features[1]).ok());
  EXPECT_FALSE(d.commands().IsEnabled("overlay.fields"));

  d.ClosePack();
  EXPECT_EQ(d.overlays().Overlays(), before);
  EXPECT_EQ(d.overlays().current(), current);
}

TEST(PackSession, ALayerThatFailsIsSkippedAndNamed) {
  ScratchDir dir;
  const std::string pack = BuildKiawahPack(dir, true);
  fv::pack::PackManifest m;
  ASSERT_TRUE(fv::pack::ReadManifest(pack, &m).ok());
  std::string removed;
  for (const auto& f : m.files)
    if (f.path.rfind("layers/", 0) == 0 && f.path.find("roads") != std::string::npos) removed = f.path;
  ASSERT_FALSE(removed.empty());
  fs::remove(fs::path(pack) / removed);

  DeskWithCatalog w(dir);
  fv::desk::Desk& d = w.fd.desk();
  ASSERT_TRUE(d.OpenPack(pack).ok());
  ASSERT_EQ(d.open_pack()->layers.size(), 1u);
  EXPECT_EQ(d.overlays().OfType(fv::FeatureOverlay::kTypeId).size(), 1u);
  ASSERT_FALSE(d.pack_problems().empty());
  for (const std::string& p : d.pack_problems()) EXPECT_NE(p.find(removed), std::string::npos) << p;
  EXPECT_EQ(d.overlays().OfType(fv::PointOverlay::kTypeId).size(), 1u);
  d.ClosePack();
  EXPECT_TRUE(d.overlays().OfType(fv::FeatureOverlay::kTypeId).empty());
}

}  // namespace
