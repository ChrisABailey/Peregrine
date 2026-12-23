// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// pack_catalog_sources_test.cpp — the pack builder taking its tiles and roads
/// from the user's catalog (PB-D21): missing tiles offered for building, the
/// saved job's paths kept across a rescan, re-resolved when the area changes
/// or a file goes, and the user's catalog read during a pack session. A fake
/// tilemaker copies testdata's kiawah.mbtiles; the pbf is a copy of testdata's.

#ifndef _WIN32

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "fv_desk_desk.h"
#include "fv_desk_fake.h"
#include "fv_desk_host.h"
#include "fv_desk_pack_builder.h"
#include "fv_osm_format.h"
#include "fv_pack_build.h"
#include "fvkit/catalog/catalog.h"
#include "fvkit/formats/registry.h"
#include "pack_test_util.h"
#include "scratch.h"

namespace {

namespace fs = std::filesystem;
using fv::desk::Desk;
using fv::desk::FakeDesk;
using fv::desk::PackBuilderModel;
using fv::desk::test::Scratch;
using fv::pack::SourceResult;
using fv::pack::SourcesMode;
using fv::pack::test::Kiawah;

std::string TestData(const std::string& rel) {
  const char* root = std::getenv("FVW_TESTDATA_DIR");
  if (root == nullptr) return std::string();
  const std::string p = std::string(root) + "/" + rel;
  return fs::exists(p) ? p : std::string();
}

/// A stand-in tilemaker: `body` runs with the --output argument in $out.
std::string WriteScript(const std::string& path, const std::string& body) {
  fs::create_directories(fs::path(path).parent_path());
  std::ofstream f(path);
  f << "#!/bin/sh\nout=\n"
       "while [ $# -gt 0 ]; do\n"
       "  if [ \"$1\" = --output ]; then out=\"$2\"; fi\n"
       "  shift\n"
       "done\n"
    << body;
  f.close();
  fs::permissions(path, fs::perms::owner_all, fs::perm_options::add);
  return path;
}

class PackCatalogSources : public ::testing::Test {
 protected:
  void SetUp() override {
    pbf_ = TestData("OSM/kiawah.osm.pbf");
    tiles_ = TestData("OSM/kiawah.mbtiles");
    if (pbf_.empty() || tiles_.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.{osm.pbf,mbtiles}";
    fv::ClearFormatRegistryForTest();
    fv::RegisterBuiltinFormats();
    fv::RegisterOsmFormat();
    root_ = scratch_.Path("data");
    osm_ = root_ + "/OSM";
    fs::create_directories(osm_);
    fs::copy_file(pbf_, osm_ + "/kiawah.osm.pbf");
    catalog_ = scratch_.Path("catalog.sqlite");
    failing_ = WriteScript(scratch_.Path("tm/failing"), "exit 3\n");
    copying_ = WriteScript(scratch_.Path("tm/copying"), "cp '" + tiles_ + "' \"$out\"\n");
  }
  void TearDown() override { fv::SetOsmTileCacheDir(std::string()); }

  /// A desk over a catalog of `root_` whose first tile build fails, so the
  /// pbf's tiles stay missing until the test builds them.
  void OpenDesk() {
    Desk& desk = fd_.desk();
    fv::pack::PackDefaults d;
    d.tilemaker_config = FV_TILEMAKER_CONFIG;
    d.tilemaker_process = FV_TILEMAKER_PROCESS;
    desk.SetPackDefaults(d);
    desk.PackBuilder()->SetTilemaker(failing_);
    {
      fv::Catalog c;
      ASSERT_TRUE(c.Open(catalog_).ok());
    }
    ASSERT_TRUE(desk.OpenCatalog(catalog_).ok());
    ASSERT_TRUE(desk.AddScanRoot(root_).ok());
    Rescan();
  }

  /// Generates coverage and picks up the scan and the tile build it starts.
  void Rescan() {
    Desk& desk = fd_.desk();
    ASSERT_TRUE(desk.GenerateCoverage().ok());
    desk.WaitForCatalogBuild();
    desk.PollCatalogBuild();
    desk.WaitForOsmTiles();
    desk.PollCatalogBuild();
  }

  /// Builds the missing tiles with the copying tilemaker, as Build Tiles does.
  void BuildTiles() {
    Desk& desk = fd_.desk();
    desk.PackBuilder()->SetTilemaker(copying_);
    ASSERT_TRUE(desk.BuildOsmTiles().ok());
    ASSERT_NE(desk.osm_tile_build(), nullptr);
    desk.WaitForOsmTiles();
    desk.PollCatalogBuild();
  }

  Scratch scratch_;
  FakeDesk fd_;
  std::string pbf_, tiles_, root_, osm_, catalog_, failing_, copying_;
};

TEST_F(PackCatalogSources, ANewJobTakesTheCataloguedPbfAndOffersToBuildItsTiles) {
  ASSERT_NO_FATAL_FAILURE(OpenDesk());
  PackBuilderModel& m = *fd_.desk().PackBuilder();
  EXPECT_EQ(m.sources_mode(), SourcesMode::kCatalog);
  EXPECT_FALSE(m.dirty());
  EXPECT_EQ(m.SourcesText(), "");  // no area yet

  m.SetBounds(Kiawah());
  EXPECT_EQ(m.sources().result, SourceResult::kTilesMissing);
  EXPECT_TRUE(m.NeedsTileBuild());
  EXPECT_EQ(m.SourcesText(), "OpenStreetMap: kiawah.osm.pbf — tiles not built");
  const std::vector<std::string> problems = m.Problems();
  EXPECT_NE(std::find(problems.begin(), problems.end(), "Tiles for kiawah.osm.pbf are not built yet."),
            problems.end());
  EXPECT_EQ(m.job().graph_sources, std::vector<std::string>{osm_ + "/kiawah.osm.pbf"});

  ASSERT_NO_FATAL_FAILURE(BuildTiles());
  EXPECT_EQ(m.sources().result, SourceResult::kOk);
  EXPECT_FALSE(m.NeedsTileBuild());
  EXPECT_EQ(m.SourcesText(), "OpenStreetMap: kiawah.osm.pbf — tiles current");
  EXPECT_EQ(m.job().tiles_source, osm_ + "/kiawah.mbtiles");
  for (const std::string& p : m.Problems()) {
    EXPECT_EQ(p.find("kiawah.osm.pbf"), std::string::npos) << p;
    EXPECT_EQ(p.find("tiles"), std::string::npos) << p;
  }

  // Past the extract's north edge: partial cover, sources cleared.
  fv::pack::PackBounds north = Kiawah();
  north.north = 33.0;
  m.SetBounds(north);
  EXPECT_EQ(m.sources().result, SourceResult::kPartialCover);
  EXPECT_EQ(m.SourcesText(), "kiawah.osm.pbf covers only part of the area (north edge).");
  EXPECT_TRUE(m.job().tiles_source.empty());
}

TEST_F(PackCatalogSources, ASavedJobKeepsItsPathsUntilTheAreaChangesOrAFileIsGone) {
  ASSERT_NO_FATAL_FAILURE(OpenDesk());
  ASSERT_NO_FATAL_FAILURE(BuildTiles());
  Desk& desk = fd_.desk();
  PackBuilderModel& m = *desk.PackBuilder();
  m.SetBounds(Kiawah());
  ASSERT_EQ(m.sources().result, SourceResult::kOk);
  fv::pack::PackJob named = m.job();
  named.name = "Kiawah Island";
  m.SetJob(named);
  const std::string job = scratch_.Path("kiawah.ppjob");
  ASSERT_TRUE(m.Save(job).ok());

  // A rescan leaves the saved choice and the job clean.
  desk.PackBuilder()->SetTilemaker(copying_);
  ASSERT_NO_FATAL_FAILURE(Rescan());
  EXPECT_FALSE(m.dirty());
  EXPECT_TRUE(m.sources().kept);
  EXPECT_EQ(m.job().tiles_source, osm_ + "/kiawah.mbtiles");

  // Opened again, the job keeps its paths.
  PackBuilderModel b(fv::pack::PackDefaults{});
  b.SetExtractFinder([&desk] {
    std::vector<fv::pack::OsmExtract> out;
    EXPECT_TRUE(fv::pack::CatalogOsmExtracts(*desk.catalog(), &out).ok());
    return out;
  });
  ASSERT_TRUE(b.Open(job).ok());
  EXPECT_EQ(b.sources_mode(), SourcesMode::kCatalog);
  EXPECT_TRUE(b.sources().kept);
  EXPECT_FALSE(b.dirty());
  EXPECT_EQ(b.job().graph_sources, std::vector<std::string>{osm_ + "/kiawah.osm.pbf"});

  // A new area is resolved again.
  fv::pack::PackBounds smaller = Kiawah();
  smaller.north = 32.65;
  b.SetBounds(smaller);
  EXPECT_FALSE(b.sources().kept);
  EXPECT_EQ(b.sources().result, SourceResult::kOk);
  EXPECT_EQ(b.job().sources_bounds.ToString(), smaller.ToString());

  // Its tiles deleted: resolved again, and the tiles are missing.
  fs::remove(osm_ + "/kiawah.mbtiles");
  b.RefreshSources();
  EXPECT_FALSE(b.sources().kept);
  EXPECT_EQ(b.sources().result, SourceResult::kTilesMissing);
  EXPECT_EQ(b.SourcesText(), "OpenStreetMap: kiawah.osm.pbf — tiles not built");
}

TEST_F(PackCatalogSources, APackSessionStillReadsTheUsersCatalog) {
  ASSERT_NO_FATAL_FAILURE(OpenDesk());
  Desk& desk = fd_.desk();

  // A small pack to open as the session.
  fv::pack::test::WriteFile(scratch_.Path("src/light.json"), R"({"version":8,"layers":[]})");
  fv::pack::test::WriteFile(scratch_.Path("src/roads.osm"), R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="32.6000000" lon="-80.1000000"/>
 <node id="2" lat="32.6000000" lon="-80.0900000"/>
 <way id="1"><nd ref="1"/><nd ref="2"/><tag k="highway" v="residential"/></way>
</osm>
)");
  fv::pack::PackJob job;
  job.name = "Session";
  job.bounds = Kiawah();
  job.tiles_source = tiles_;
  job.graph_sources = {scratch_.Path("src/roads.osm")};
  job.style_light = scratch_.Path("src/light.json");
  fv::pack::PackDefaults d;
  d.ini_template = FV_PIPPIN_INI_TEMPLATE;
  d.rules = FV_ROUTE_RULES_FILE;
  d.font = FV_PACK_FONT;
  d.font_licence = FV_PACK_FONT_LICENCE;
  fv::pack::PackReport rep;
  ASSERT_TRUE(fv::pack::BuildPack(job, d, scratch_.Path("pack"), {}, &rep).ok());
  ASSERT_TRUE(desk.OpenPack(scratch_.Path("pack")).ok());
  ASSERT_NE(desk.catalog_path(), catalog_);

  PackBuilderModel& m = *desk.PackBuilder();
  m.SetBounds(Kiawah());
  EXPECT_EQ(m.sources().result, SourceResult::kTilesMissing);
  EXPECT_EQ(m.job().graph_sources, std::vector<std::string>{osm_ + "/kiawah.osm.pbf"});

  // Build Tiles during the session builds into the user's catalog.
  m.SetTilemaker(copying_);
  ASSERT_TRUE(desk.BuildOsmTiles().ok());
  ASSERT_NE(desk.osm_tile_build(), nullptr);
  desk.WaitForOsmTiles();
  desk.PollCatalogBuild();
  EXPECT_TRUE(fs::exists(osm_ + "/kiawah.mbtiles"));
  EXPECT_EQ(m.sources().result, SourceResult::kOk);
  desk.ClosePack();
  EXPECT_EQ(desk.catalog_path(), catalog_);
}

}  // namespace

#endif  // _WIN32
