// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// Tests for pack sources taken from the map catalog (PB-D21): the resolver,
/// the job's sources entry, and the build-time check that tiles and roads come
/// from one extract. testdata/ is only read; real extracts are symlinked.

#include "fv_pack_sources.h"

#include <gtest/gtest.h>

#include <filesystem>

#include "fv_osm_format.h"
#include "fv_osm_pbf_header.h"
#include "fv_osm_provenance.h"
#include "fv_pack_build.h"
#include "fvkit/catalog/catalog.h"
#include "pack_test_util.h"

namespace fv {
namespace pack {
namespace {

namespace fs = std::filesystem;
using test::Kiawah;
using test::ScratchDir;
using test::WriteFile;

std::string OsmTestData(const std::string& name) {
  const fs::path p = fs::path(FV_REPO_ROOT) / "testdata/OSM" / name;
  return fs::exists(p) ? p.string() : std::string();
}

OsmExtract Extract(const std::string& pbf, double w, double s, double e, double n,
                   const std::string& status = "current") {
  OsmExtract x;
  x.pbf = pbf;
  x.tiles = fs::path(pbf).replace_extension("").replace_extension(".mbtiles").string();
  x.bounds = GeoRect{{s, w}, {n, e}};
  x.tile_status = status;
  return x;
}

/** Catalogues `dir` as one OSM data source of an in-memory catalog. */
void ScanInto(Catalog* catalog, const std::string& dir) {
  RegisterOsmFormat();
  ASSERT_TRUE(catalog->Open(":memory:").ok());
  int64_t id = 0;
  int frames = 0;
  ASSERT_TRUE(catalog->AddDataSource(dir, "osm", 0, &id).ok());
  ASSERT_TRUE(catalog->Scan(id, &frames).ok());
}

void Rescan(Catalog* catalog) {
  std::vector<DataSourceRow> sources;
  ASSERT_TRUE(catalog->DataSources(&sources).ok());
  int frames = 0;
  for (const DataSourceRow& s : sources) ASSERT_TRUE(catalog->Scan(s.id, &frames).ok());
}

/** Writes a derived tile set for `pbf` at `tiles`, with provenance matching the pbf's bytes. */
void WriteDerivedTiles(const std::string& pbf, const std::string& tiles) {
  test::MakeMbtiles(tiles, Kiawah(), 10, 11);
  TileProvenance prov;
  ASSERT_TRUE(MakeTileProvenance(pbf, "process-peregrine.lua", "config-peregrine.json", &prov).ok());
  ASSERT_TRUE(WriteTileProvenance(tiles, prov).ok());
}

TEST(PackSources, JobSourcesEntryRoundTrips) {
  PackJob job;
  job.name = "Kiawah Island";
  job.bounds = Kiawah();
  EXPECT_EQ(PackJobToJson(job).find("\"sources\""), std::string::npos);

  job.sources_mode = SourcesMode::kCatalog;
  job.sources_bounds = Kiawah();
  job.tiles_source = "/data/kiawah.mbtiles";
  job.graph_sources = {"/data/kiawah.osm.pbf"};
  PackJob back;
  ASSERT_TRUE(ParsePackJob(PackJobToJson(job), "", &back).ok());
  EXPECT_EQ(back.sources_mode, SourcesMode::kCatalog);
  EXPECT_EQ(back.sources_bounds.ToString(), Kiawah().ToString());
  EXPECT_EQ(back.tiles_source, "/data/kiawah.mbtiles");
  EXPECT_EQ(PackJobToJson(back), PackJobToJson(job));

  const std::string manual = R"({"name":"x","bounds":[-80.17,32.55,-79.97,32.67],"sources":{"mode":"manual"}})";
  ASSERT_TRUE(ParsePackJob(manual, "", &back).ok());
  EXPECT_EQ(back.sources_mode, SourcesMode::kManual);
  const std::string bad = R"({"name":"x","bounds":[-80.17,32.55,-79.97,32.67],"sources":{"mode":"auto"}})";
  EXPECT_EQ(ParsePackJob(bad, "", &back).code, kInvalidArg);
}

TEST(PackSources, TrackedJobsStayManual) {
  for (const char* name : {"kiawah.ppjob", "atlanta.ppjob"}) {
    PackJob job;
    ASSERT_TRUE(ReadPackJob(std::string(FV_REPO_ROOT) + "/port/apps/Pippin/packs/" + name, &job).ok());
    EXPECT_EQ(job.sources_mode, SourcesMode::kManual) << name;
    EXPECT_EQ(PackJobToJson(job).find("\"sources\""), std::string::npos) << name;
  }
}

TEST(PackSources, SmallestContainingExtractWins) {
  const std::vector<OsmExtract> extracts = {
      Extract("/d/us-south.osm.pbf", -106.7, 24.4, -75.2, 40.7),
      Extract("/d/kiawah.osm.pbf", -80.24, 32.51, -79.91, 32.79),
      Extract("/d/atlanta.osm.pbf", -85.14, 33.27, -83.42, 34.28),
  };
  const SourceResolution r = ResolveOsmSources(extracts, Kiawah());
  EXPECT_EQ(r.result, SourceResult::kOk);
  EXPECT_EQ(r.pbf, "/d/kiawah.osm.pbf");
  EXPECT_EQ(r.tiles, "/d/kiawah.mbtiles");
  EXPECT_EQ(r.message, "");

  // An area only the big extract contains.
  const SourceResolution wide = ResolveOsmSources(extracts, PackBounds{-81.0, 32.0, -79.0, 33.5});
  EXPECT_EQ(wide.pbf, "/d/us-south.osm.pbf");
}

TEST(PackSources, EqualCoverageTakesTheSmallerFile) {
  ScratchDir dir;
  WriteFile(dir / "big.osm.pbf", std::string(2000, 'x'));
  WriteFile(dir / "small.osm.pbf", std::string(100, 'x'));
  const std::vector<OsmExtract> extracts = {Extract(dir / "big.osm.pbf", -81, 32, -79, 33),
                                            Extract(dir / "small.osm.pbf", -81, 32, -79, 33)};
  EXPECT_EQ(ResolveOsmSources(extracts, Kiawah()).pbf, dir / "small.osm.pbf");
}

TEST(PackSources, AreaPastAnEdgeIsPartialCoverNamingTheSide) {
  const std::vector<OsmExtract> extracts = {Extract("/d/kiawah.osm.pbf", -80.24, 32.51, -79.91, 32.79)};
  PackBounds north = Kiawah();
  north.north = 32.9;
  SourceResolution r = ResolveOsmSources(extracts, north);
  EXPECT_EQ(r.result, SourceResult::kPartialCover);
  EXPECT_TRUE(r.pbf.empty());
  EXPECT_EQ(r.message, "kiawah.osm.pbf covers only part of the area (north edge).");

  PackBounds corner = north;
  corner.east = -79.8;
  r = ResolveOsmSources(extracts, corner);
  EXPECT_EQ(r.message, "kiawah.osm.pbf covers only part of the area (north and east edges).");
}

TEST(PackSources, AreaAcrossTwoExtractsIsPartialCover) {
  const std::vector<OsmExtract> extracts = {Extract("/d/west.osm.pbf", -81.0, 32.0, -80.05, 33.0),
                                            Extract("/d/east.osm.pbf", -80.05, 32.0, -79.0, 33.0)};
  const SourceResolution r = ResolveOsmSources(extracts, Kiawah());
  EXPECT_EQ(r.result, SourceResult::kPartialCover);
  ASSERT_EQ(r.overlapping.size(), 2u);
  EXPECT_EQ(r.overlapping[0], "/d/west.osm.pbf");  // more of the area
  EXPECT_EQ(r.message, "The area spans west.osm.pbf and east.osm.pbf; no one extract covers all of it.");
}

TEST(PackSources, NoCoverAndNoExtracts) {
  EXPECT_EQ(ResolveOsmSources({}, Kiawah()).result, SourceResult::kNoExtracts);
  const std::vector<OsmExtract> atlanta = {Extract("/d/atlanta.osm.pbf", -85.14, 33.27, -83.42, 34.28)};
  const SourceResolution r = ResolveOsmSources(atlanta, Kiawah());
  EXPECT_EQ(r.result, SourceResult::kNoCover);
  EXPECT_EQ(r.message, "No OpenStreetMap extract in the catalog covers the area.");
  EXPECT_EQ(ResolveOsmSources(atlanta, PackBounds{}).result, SourceResult::kNoArea);
}

TEST(PackSources, MissingAndStaleTilesAreNamed) {
  std::vector<OsmExtract> extracts = {Extract("/d/us-south-261129.osm.pbf", -106.7, 24.4, -75.2, 40.7, "missing")};
  SourceResolution r = ResolveOsmSources(extracts, Kiawah());
  EXPECT_EQ(r.result, SourceResult::kTilesMissing);
  EXPECT_TRUE(r.NeedsTileBuild());
  EXPECT_EQ(r.pbf, "/d/us-south-261129.osm.pbf");
  EXPECT_EQ(r.message, "Tiles for us-south-261129.osm.pbf are not built yet.");
  extracts[0].tile_status = "stale";
  r = ResolveOsmSources(extracts, Kiawah());
  EXPECT_EQ(r.result, SourceResult::kTilesStale);
  EXPECT_EQ(r.message, "Tiles for us-south-261129.osm.pbf are out of date with the extract.");
}

TEST(PackSources, AppliedPathsAreKeptUntilTheAreaChangesOrAFileIsGone) {
  ScratchDir dir;
  WriteFile(dir / "region.osm.pbf", "region");
  WriteFile(dir / "region.mbtiles", "tiles");
  WriteFile(dir / "kiawah.osm.pbf", "kiawah");
  WriteFile(dir / "kiawah.mbtiles", "tiles");
  std::vector<OsmExtract> extracts = {Extract(dir / "region.osm.pbf", -81, 32, -79, 33)};
  PackJob job;
  job.name = "Kiawah Island";
  job.bounds = Kiawah();
  SourceResolution r = ApplyCatalogSources(extracts, &job);
  EXPECT_EQ(job.sources_mode, SourcesMode::kCatalog);
  EXPECT_FALSE(r.kept);
  EXPECT_EQ(job.graph_sources, std::vector<std::string>{dir / "region.osm.pbf"});
  EXPECT_EQ(job.tiles_source, dir / "region.mbtiles");
  EXPECT_EQ(job.sources_bounds.ToString(), Kiawah().ToString());

  // A smaller extract appears in the catalog: the saved choice stands.
  extracts.push_back(Extract(dir / "kiawah.osm.pbf", -80.24, 32.51, -79.91, 32.79));
  PackJob saved;
  ASSERT_TRUE(ParsePackJob(PackJobToJson(job), "", &saved).ok());
  r = ApplyCatalogSources(extracts, &saved);
  EXPECT_TRUE(r.kept);
  EXPECT_EQ(r.result, SourceResult::kOk);
  EXPECT_EQ(saved.graph_sources.front(), dir / "region.osm.pbf");

  // The area moves: resolved again.
  saved.bounds.north = 32.68;
  r = ApplyCatalogSources(extracts, &saved);
  EXPECT_FALSE(r.kept);
  EXPECT_EQ(saved.graph_sources.front(), dir / "kiawah.osm.pbf");
  EXPECT_EQ(saved.tiles_source, dir / "kiawah.mbtiles");

  // A file is gone: resolved again.
  fs::remove(dir / "kiawah.mbtiles");
  extracts[1].tile_status = "missing";
  extracts.erase(extracts.begin());
  r = ApplyCatalogSources(extracts, &saved);
  EXPECT_FALSE(r.kept);
  EXPECT_EQ(r.result, SourceResult::kTilesMissing);

  // No extract contains the area: the job's sources are cleared.
  saved.bounds = PackBounds{-85, 33.5, -84, 34};
  r = ApplyCatalogSources(extracts, &saved);
  EXPECT_EQ(r.result, SourceResult::kNoCover);
  EXPECT_TRUE(saved.tiles_source.empty());
  EXPECT_TRUE(saved.graph_sources.empty());
  EXPECT_FALSE(saved.sources_bounds.Valid());
}

// kiawah.osm.pbf has no header bbox, and the ways it keeps whole reach past
// its cut, so its catalogued coverage contains an area it has no data for.
TEST(PackSources, AnExtractWhoseDataStopsShortIsPassedOver) {
  const std::string kiawah = OsmTestData("kiawah.osm.pbf");
  if (kiawah.empty()) GTEST_SKIP() << "no kiawah.osm.pbf in testdata";
  bool declared = false;
  GeoRect header;
  ASSERT_TRUE(ReadPbfHeaderBounds(kiawah, &header, &declared).ok());
  if (declared) GTEST_SKIP() << "kiawah.osm.pbf declares its bounds";
  ScratchDir dir;
  WriteFile(dir / "region.osm.pbf", "region");
  WriteFile(dir / "region.mbtiles", "tiles");
  WriteFile(dir / "kiawah.mbtiles", "tiles");
  OsmExtract cut = Extract(kiawah, -80.2401359, 32.5089149, -79.9146445, 32.7859);
  cut.tiles = dir / "kiawah.mbtiles";
  const OsmExtract region = Extract(dir / "region.osm.pbf", -106, 24, -72, 40);
  const PackBounds wide{-80.15, 32.60, -79.92, 32.66};

  SourceResolution r = ResolveOsmSources({cut, region}, wide);
  EXPECT_EQ(r.pbf, region.pbf);
  EXPECT_TRUE(r.warning.empty()) << r.warning;
  // Inside the cut, the smaller extract still wins.
  r = ResolveOsmSources({cut, region}, PackBounds{-80.15, 32.60, -80.0, 32.66});
  EXPECT_EQ(r.pbf, kiawah);
  EXPECT_TRUE(r.warning.empty()) << r.warning;
  // With nothing better it is used, and says where it is thin.
  r = ResolveOsmSources({cut}, wide);
  EXPECT_EQ(r.pbf, kiawah);
  EXPECT_EQ(r.result, SourceResult::kOk);
  EXPECT_EQ(r.warning, "kiawah.osm.pbf has little or no data along the east edge of the area.");

  // A job saved with the short extract moves to the better one, and only then.
  PackJob job;
  job.bounds = wide;
  ApplyCatalogSources({cut}, &job);
  r = ApplyCatalogSources({cut}, &job);
  EXPECT_TRUE(r.kept);
  EXPECT_FALSE(r.warning.empty());
  r = ApplyCatalogSources({cut, region}, &job);
  EXPECT_FALSE(r.kept);
  EXPECT_EQ(job.graph_sources, std::vector<std::string>{region.pbf});
  EXPECT_EQ(job.tiles_source, region.tiles);
}

// An extract cut to an area's bounds as printed, to six places.
TEST(PackSources, RoundedBoundsStillContainTheArea) {
  const PackBounds area{-84.56496191198174, 33.613669185030574, -84.11032958674856, 33.93914789324902};
  const SourceResolution r =
      ResolveOsmSources({Extract("/d/atlanta.osm.pbf", -84.564962, 33.613669, -84.110330, 33.939148)}, area);
  EXPECT_EQ(r.pbf, "/d/atlanta.osm.pbf");
  EXPECT_EQ(r.result, SourceResult::kOk);
}

// us-south is 4 GB: it is symlinked, and its scan reads the header only.
TEST(PackSources, AreaInsideKiawahPicksKiawahOverUsSouthFromARealCatalog) {
  const std::string kiawah = OsmTestData("kiawah.osm.pbf");
  const std::string us_south = OsmTestData("us-south-261129.osm.pbf");
  if (kiawah.empty() || us_south.empty()) GTEST_SKIP() << "no kiawah/us-south .osm.pbf in testdata";
  ScratchDir dir;
  fs::create_directories(dir / "osm");
  fs::create_symlink(kiawah, dir / "osm/kiawah.osm.pbf");
  fs::create_symlink(us_south, dir / "osm/us-south-261129.osm.pbf");
  Catalog catalog;
  ScanInto(&catalog, dir / "osm");

  std::vector<OsmExtract> extracts;
  ASSERT_TRUE(CatalogOsmExtracts(catalog, &extracts).ok());
  ASSERT_EQ(extracts.size(), 2u);
  // The south edge of Kiawah() is open sea, where a cut without a header bbox
  // cannot be told from one that stops short, so the declared extract wins there.
  EXPECT_EQ(ResolveOsmSources(extracts, Kiawah()).pbf, dir / "osm/us-south-261129.osm.pbf");
  PackBounds land = Kiawah();
  land.south = 32.58;
  SourceResolution r = ResolveOsmSources(extracts, land);
  EXPECT_EQ(r.pbf, dir / "osm/kiawah.osm.pbf");
  EXPECT_EQ(r.result, SourceResult::kTilesMissing);
  EXPECT_EQ(r.tiles, dir / "osm/kiawah.mbtiles");

  // Tiles built from these bytes: current, and they record the pbf's hash.
  WriteDerivedTiles(dir / "osm/kiawah.osm.pbf", dir / "osm/kiawah.mbtiles");
  Rescan(&catalog);
  ASSERT_TRUE(CatalogOsmExtracts(catalog, &extracts).ok());
  PackJob job;
  job.bounds = land;
  r = ApplyCatalogSources(extracts, &job);
  EXPECT_EQ(r.result, SourceResult::kOk);
  EXPECT_EQ(job.tiles_source, dir / "osm/kiawah.mbtiles");
  EXPECT_EQ(job.graph_sources, std::vector<std::string>{dir / "osm/kiawah.osm.pbf"});
  TileProvenance recorded, actual;
  bool has = false;
  ASSERT_TRUE(ReadTileProvenance(job.tiles_source, &recorded, &has).ok());
  ASSERT_TRUE(has);
  ASSERT_TRUE(MakeTileProvenance(job.graph_sources.front(), "", "", &actual).ok());
  EXPECT_EQ(recorded.source_hash, actual.source_hash);
  EXPECT_TRUE(CheckCatalogSources(job).ok());

  // Provenance from other bytes: stale in the catalog and refused at build time.
  TileProvenance other = recorded;
  other.source_hash = "0000000000000000";
  other.source_size += 1;
  ASSERT_TRUE(WriteTileProvenance(job.tiles_source, other).ok());
  Rescan(&catalog);
  ASSERT_TRUE(CatalogOsmExtracts(catalog, &extracts).ok());
  r = ResolveOsmSources(extracts, land);
  EXPECT_EQ(r.result, SourceResult::kTilesStale);
  EXPECT_EQ(r.message, "Tiles for kiawah.osm.pbf are out of date with the extract.");
  const Status st = CheckCatalogSources(job);
  EXPECT_FALSE(st.ok());
  EXPECT_NE(st.message.find("out of date"), std::string::npos) << st.message;
}

TEST(PackSources, CatalogJobBuildsTilesAndGraphFromOneExtract) {
  const std::string kiawah = OsmTestData("kiawah.osm.pbf");
  if (kiawah.empty()) GTEST_SKIP() << "no kiawah.osm.pbf in testdata";
  ScratchDir dir;
  fs::create_directories(dir / "osm");
  fs::create_symlink(kiawah, dir / "osm/kiawah.osm.pbf");
  WriteDerivedTiles(dir / "osm/kiawah.osm.pbf", dir / "osm/kiawah.mbtiles");
  Catalog catalog;
  ScanInto(&catalog, dir / "osm");
  std::vector<OsmExtract> extracts;
  ASSERT_TRUE(CatalogOsmExtracts(catalog, &extracts).ok());

  PackJob job;
  job.name = "Kiawah Island";
  job.bounds = Kiawah();
  WriteFile(dir / "src/light.json", R"({"version":8,"layers":[]})");
  job.style_light = dir / "src/light.json";
  ASSERT_EQ(ApplyCatalogSources(extracts, &job).result, SourceResult::kOk);
  ASSERT_TRUE(WritePackJob(job, dir / "kiawah.ppjob").ok());
  PackJob saved;
  ASSERT_TRUE(ReadPackJob(dir / "kiawah.ppjob", &saved).ok());

  PackDefaults defaults;
  defaults.ini_template = FV_PIPPIN_INI_TEMPLATE;
  defaults.rules = FV_ROUTE_RULES_FILE;
  defaults.font = FV_PACK_FONT;
  defaults.font_licence = FV_PACK_FONT_LICENCE;
  PackReport rep;
  const Status st = BuildPack(saved, defaults, dir / "out/kiawah", PackBuildOptions{}, &rep);
  for (const std::string& p : rep.problems) ADD_FAILURE() << p;
  ASSERT_TRUE(st.ok()) << st.message;
  EXPECT_GT(rep.tiles.tiles, 0);
  EXPECT_GT(rep.graph.arcs, 0u);
  EXPECT_GT(rep.graph.build.ways_seen, 0);

  // Tiles that no longer match the pbf stop the build before anything is written.
  TileProvenance other;
  bool has = false;
  ASSERT_TRUE(ReadTileProvenance(saved.tiles_source, &other, &has).ok());
  other.source_hash = "0000000000000000";
  other.source_size += 1;
  ASSERT_TRUE(WriteTileProvenance(saved.tiles_source, other).ok());
  EXPECT_FALSE(BuildPack(saved, defaults, dir / "out/again", PackBuildOptions{}, &rep).ok());
  EXPECT_FALSE(fs::exists(dir / "out/again.partial"));
}

}  // namespace
}  // namespace pack
}  // namespace fv
