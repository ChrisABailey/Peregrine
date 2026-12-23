// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_build.h"

#include <gtest/gtest.h>

#include <filesystem>

#include "fv_pack_manifest.h"
#include "fvkit/settings.h"
#include "dem_fixture.h"
#include "fvkit/nav/tide.h"
#include "noaa_fixture.h"
#include "pack_test_util.h"

namespace fv {
namespace pack {
namespace {

namespace fs = std::filesystem;
using test::Kiawah;
using test::ScratchDir;
using test::WriteFile;

/** Repo defaults; the palette is left out so the test does not depend on testdata/. */
PackDefaults RepoDefaults() {
  PackDefaults d;
  d.ini_template = FV_PIPPIN_INI_TEMPLATE;
  d.rules = FV_ROUTE_RULES_FILE;
  d.font = FV_PACK_FONT;
  d.font_licence = FV_PACK_FONT_LICENCE;
  return d;
}

/** Writes a one-road graph to `path`, built from a two-node OSM file beside it. */
void WriteTinyGraph(const std::string& path) {
  const std::string osm = path + ".osm";
  WriteFile(osm, R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="32.6000000" lon="-80.1000000"/>
 <node id="2" lat="32.6000000" lon="-80.0900000"/>
 <way id="1"><nd ref="1"/><nd ref="2"/><tag k="highway" v="residential"/></way>
</osm>
)");
  routing::RoadGraph g;
  ASSERT_TRUE(routing::BuildRoadGraph({osm}, {}, &g, nullptr).ok());
  ASSERT_TRUE(g.Save(path).ok());
}

/** A job over synthetic tiles, a one-road graph, GeoJSON points and one style with a sheet. */
PackJob MakeJob(const ScratchDir& dir) {
  test::MakeMbtiles(dir / "src/region.mbtiles", Kiawah(), 10, 12);
  WriteTinyGraph(dir / "src/kiawah.fvroad");
  WriteFile(dir / "src/pts.geojson", test::KiawahGeoJson());
  WriteFile(dir / "src/light.json", R"({"version":8,"sprite":"sheet","layers":[]})");
  WriteFile(dir / "src/dark.json", R"({"version":8,"sprite":"sheet","layers":[]})");
  WriteFile(dir / "src/sheet.png", "png");
  WriteFile(dir / "src/sheet.json", "{}");
  PackJob job;
  job.name = "Kiawah Island";
  job.bounds = Kiawah();
  job.tiles_source = dir / "src/region.mbtiles";
  job.graph_sources = {dir / "src/kiawah.fvroad"};
  job.points = {PointSource{dir / "src/pts.geojson", "", {}}};
  job.style_light = dir / "src/light.json";
  job.style_dark = dir / "src/dark.json";
  job.ini_set["search.initial_text"] = "\"Boardwalk\"";
  return job;
}

TEST(PackBuild, BuildsAValidPackWithRegionKeys) {
  ScratchDir dir;
  PackJob job = MakeJob(dir);
  PackReport rep;
  std::vector<std::string> steps;
  Status st = BuildPack(job, RepoDefaults(), dir / "out/kiawah", PackBuildOptions{}, &rep,
                        [&](double, const std::string& s) {
                          if (steps.empty() || steps.back() != s) steps.push_back(s);
                          return true;
                        });
  for (const auto& p : rep.problems) ADD_FAILURE() << p;
  ASSERT_TRUE(st.ok()) << st.message;
  EXPECT_FALSE(fs::exists(dir / "out/kiawah.partial"));
  EXPECT_EQ(steps.back(), "Done");
  EXPECT_GT(rep.tiles.tiles, 0);
  EXPECT_EQ(rep.points.points, 2);

  const std::string pack = dir / "out/kiawah";
  for (const char* f : {"kiawah-island.mbtiles", "kiawah-island.fvroad", "kiawah-island.fvpoints",
                        "style.json", "style-dark.json", "symbols/sheet.png", "symbols/sheet.json",
                        "bike-weights.json", "fonts/DejaVuSans.ttf", "fonts/LICENSE_DEJAVU",
                        "pippin.ini", "pack.json"}) {
    EXPECT_TRUE(fs::is_regular_file(pack + "/" + f)) << f;
  }

  Settings ini;
  ASSERT_TRUE(ini.Load(pack + "/pippin.ini").ok());
  EXPECT_EQ(ini.GetString("pippin.mbtiles", ""), "kiawah-island.mbtiles");
  EXPECT_EQ(ini.GetString("pippin.home_bounds", ""), "-80.170000,32.550000,-79.970000,32.670000");
  EXPECT_EQ(ini.GetString("pippin.font", ""), "fonts/DejaVuSans.ttf");
  EXPECT_EQ(ini.GetString("points.seed", ""), "kiawah-island.fvpoints");
  EXPECT_EQ(ini.GetString("osm.style", ""), "style.json");
  EXPECT_EQ(ini.GetString("osm.style_dark", ""), "style-dark.json");
  EXPECT_EQ(ini.GetString("routing.graph", ""), "kiawah-island.fvroad");
  EXPECT_EQ(ini.GetString("routing.rules", ""), "bike-weights.json");
  EXPECT_EQ(ini.GetString("search.initial_text", ""), "Boardwalk");
  EXPECT_NEAR(ini.GetDouble("wind.lat", 0), 32.61, 1e-9);
  EXPECT_NEAR(ini.GetDouble("wind.lon", 0), -80.07, 1e-9);
  // No tide table, no beach graph, no demo ride in this job.
  EXPECT_FALSE(ini.Has("tides.file"));
  EXPECT_FALSE(ini.Has("beach.rideable_below_m"));
  EXPECT_FALSE(ini.Has("movingmap.demo_track"));
  // Settings the job does not touch keep the template's values.
  EXPECT_EQ(ini.GetString("routing.profile", ""), "bicycle");

  PackManifest m;
  ASSERT_TRUE(ReadManifest(pack, &m).ok());
  EXPECT_EQ(m.id, "org.peregrine.pack.kiawah-island");
  EXPECT_EQ(m.name, "Kiawah Island");
  EXPECT_FALSE(m.elevation);
  EXPECT_EQ(m.files.size(), rep.files.size());
}

// Empty style and rules fields build with the shipped files, and the saved job
// still names none of them.
TEST(PackBuild, EmptyStylesAndRulesUseTheShippedDefaults) {
  ScratchDir dir;
  PackJob job = MakeJob(dir);
  job.style_light.clear();
  job.style_dark.clear();
  job.rules.clear();
  PackDefaults defaults = RepoDefaults();
  defaults.style_light = FV_PACK_STYLE_LIGHT;
  defaults.style_dark = FV_PACK_STYLE_DARK;

  PackReport rep;
  const Status st = BuildPack(job, defaults, dir / "out/kiawah", PackBuildOptions{}, &rep);
  for (const auto& p : rep.problems) ADD_FAILURE() << p;
  ASSERT_TRUE(st.ok()) << st.message;
  const std::string pack = dir / "out/kiawah";
  EXPECT_EQ(test::ReadFile(pack + "/style.json"), test::ReadFile(FV_PACK_STYLE_LIGHT));
  EXPECT_EQ(test::ReadFile(pack + "/style-dark.json"), test::ReadFile(FV_PACK_STYLE_DARK));
  EXPECT_EQ(test::ReadFile(pack + "/bike-weights.json"), test::ReadFile(FV_ROUTE_RULES_FILE));
  Settings ini;
  ASSERT_TRUE(ini.Load(pack + "/pippin.ini").ok());
  EXPECT_EQ(ini.GetString("osm.style", ""), "style.json");
  EXPECT_EQ(ini.GetString("osm.style_dark", ""), "style-dark.json");

  const std::string saved = dir / "job.ppjob";
  ASSERT_TRUE(WritePackJob(job, saved).ok());
  const std::string text = test::ReadFile(saved);
  EXPECT_EQ(text.find("\"styles\""), std::string::npos) << text;
  EXPECT_EQ(text.find("\"rules\""), std::string::npos) << text;
  EXPECT_EQ(text.find("osm-bike-style"), std::string::npos) << text;
  PackJob reread;
  ASSERT_TRUE(ReadPackJob(saved, &reread).ok());
  EXPECT_TRUE(reread.style_light.empty());
  EXPECT_TRUE(reread.style_dark.empty());
  EXPECT_TRUE(reread.rules.empty());

  // Without a shipped style an unnamed light style is still refused.
  EXPECT_EQ(BuildPack(job, RepoDefaults(), dir / "out/k2", PackBuildOptions{}, &rep).code, kInvalidArg);
}

/** The cost of a route between the graph's two ends, summed arc by arc as the router prices it. */
double RideCost(const routing::RoadGraph& g, const routing::RouteOptions& o) {
  const routing::Router router(g);
  routing::Route r;
  EXPECT_TRUE(router.RouteNodes(0, g.node_count() - 1, o, &r).ok());
  EXPECT_TRUE(r.found);
  double c = 0.0;
  for (size_t i = 1; i < r.nodes.size(); ++i) {
    const routing::RoadArc& arc = g.arc(g.ArcBetween(r.nodes[i - 1], r.nodes[i]));
    c += routing::ArcCost(arc, o) + routing::NodeDelayCost(arc, o);
  }
  return c;
}

// The route key's adjustments reach the pack's bike-weights.json and price
// its roads; without them the rules file is copied byte for byte.
TEST(PackBuild, WritesTheRouteKeysAdjustmentsIntoTheRules) {
  ScratchDir dir;
  PackJob job = MakeJob(dir);
  PackReport rep;
  ASSERT_TRUE(BuildPack(job, RepoDefaults(), dir / "out/plain", PackBuildOptions{}, &rep).ok());
  EXPECT_EQ(test::ReadFile(dir / "out/plain/bike-weights.json"), test::ReadFile(FV_ROUTE_RULES_FILE));

  job.rule_adjustments["bicycle"] = {{"classes.residential", 3.0}};
  const Status st = BuildPack(job, RepoDefaults(), dir / "out/adjusted", PackBuildOptions{}, &rep);
  for (const auto& p : rep.problems) ADD_FAILURE() << p;
  ASSERT_TRUE(st.ok()) << st.message;
  const std::string pack = dir / "out/adjusted";

  std::shared_ptr<const routing::RouteRules> shipped, packed;
  ASSERT_TRUE(routing::RouteRules::Load(FV_ROUTE_RULES_FILE, &shipped).ok());
  ASSERT_TRUE(routing::RouteRules::Load(pack + "/bike-weights.json", &packed).ok());
  double w = 0.0;
  ASSERT_TRUE(routing::ProfileSetting(*packed->Find("bicycle"), "classes.residential", &w));
  EXPECT_EQ(w, 3.0);
  EXPECT_EQ(packed->names(), shipped->names());

  routing::RoadGraph g;
  ASSERT_TRUE(routing::RoadGraph::Load(pack + "/kiawah-island.fvroad", &g).ok());
  routing::RouteOptions from_pack, from_overrides, as_shipped;
  ASSERT_TRUE(routing::SelectProfile(packed, "bicycle", &from_pack).ok());
  ASSERT_TRUE(routing::SelectProfile(shipped, "bicycle", &as_shipped).ok());
  auto adjusted = std::make_shared<routing::RouteProfile>();
  ASSERT_TRUE(routing::ApplyOverrides(*shipped->Find("bicycle"), job.rule_adjustments["bicycle"],
                                      adjusted.get()).ok());
  routing::ApplyProfile(adjusted, &from_overrides);
  const double cost = RideCost(g, from_pack);
  EXPECT_DOUBLE_EQ(cost, RideCost(g, from_overrides));
  EXPECT_GT(cost, RideCost(g, as_shipped));

  // The saved job names the rules file and carries no adjustments.
  const std::string saved = dir / "job.ppjob";
  ASSERT_TRUE(WritePackJob(job, saved).ok());
  EXPECT_EQ(test::ReadFile(saved).find("classes.residential"), std::string::npos);
  PackJob reread;
  ASSERT_TRUE(ReadPackJob(saved, &reread).ok());
  EXPECT_TRUE(reread.rule_adjustments.empty());

  // An adjustment the rules cannot take fails the build before it starts.
  job.rule_adjustments["bicycle"] = {{"classes.nowhere", 3.0}};
  EXPECT_EQ(BuildPack(job, RepoDefaults(), dir / "out/bad", PackBuildOptions{}, &rep).code, kInvalidArg);
  EXPECT_FALSE(fs::exists(dir / "out/bad"));
}

TEST(PackBuild, ZipsAndReplacesAnEarlierPackButNotOtherFolders) {
  ScratchDir dir;
  PackJob job = MakeJob(dir);
  PackBuildOptions zip;
  zip.zip = true;
  PackReport rep;
  ASSERT_TRUE(BuildPack(job, RepoDefaults(), dir / "out/k", zip, &rep).ok());
  EXPECT_TRUE(fs::is_regular_file(dir / "out/k.pippinpack"));
  EXPECT_EQ(rep.zip_path, dir / "out/k.pippinpack");

  // A rebuild replaces the earlier pack.
  WriteFile(dir / "out/k/leftover.txt", "x");
  ASSERT_TRUE(BuildPack(job, RepoDefaults(), dir / "out/k", PackBuildOptions{}, &rep).ok());
  EXPECT_FALSE(fs::exists(dir / "out/k/leftover.txt"));

  // A folder that is not a pack is never replaced.
  WriteFile(dir / "docs/notes.txt", "mine");
  EXPECT_EQ(BuildPack(job, RepoDefaults(), dir / "docs", PackBuildOptions{}, &rep).code, kInvalidArg);
  EXPECT_TRUE(fs::is_regular_file(dir / "docs/notes.txt"));
}

TEST(PackBuild, KeepsTidesBeachAndDemoWhenTheJobCarriesThem) {
  ScratchDir dir;
  PackJob job = MakeJob(dir);
  WriteFile(dir / "src/tides.json", R"({"station":{"id":"8667062"},"extremes":[]})");
  WriteFile(dir / "src/ride.gpx", "<gpx/>");
  job.tides = dir / "src/tides.json";
  job.graph_beach = true;
  job.extras = {ExtraFile{dir / "src/ride.gpx", "kiawah_cycle.gpx"}};
  job.ini_set["movingmap.demo_track"] = "\"kiawah_cycle.gpx\"";
  PackReport rep;
  ASSERT_TRUE(BuildPack(job, RepoDefaults(), dir / "out/k", PackBuildOptions{}, &rep).ok());
  Settings ini;
  ASSERT_TRUE(ini.Load(dir / "out/k/pippin.ini").ok());
  EXPECT_EQ(ini.GetString("tides.file", ""), "tides.json");
  EXPECT_TRUE(ini.Has("beach.rideable_below_m"));
  EXPECT_EQ(ini.GetString("movingmap.demo_track", ""), "kiawah_cycle.gpx");
}

TEST(PackBuild, FetchesNoaaTidesForTheNearestStationAndCachesThem) {
  ScratchDir dir;
  PackJob job = MakeJob(dir);
  job.tides = dir / "src/never-read.json";  // ignored while tides_noaa is set
  job.tides_noaa = true;
  test::NoaaFixture noaa(/*synthetic_hilo=*/true);
  PackBuildOptions options;
  options.tides = noaa.Options(dir / "cache/tides");
  PackReport rep;
  Status st = BuildPack(job, RepoDefaults(), dir / "out/k", options, &rep);
  ASSERT_TRUE(st.ok()) << st.message;
  EXPECT_EQ(rep.tide_station, "8667062");
  nav::TideTable table;
  ASSERT_TRUE(table.Load(dir / "out/k/tides.json").ok());
  EXPECT_EQ(table.station().id, "8667062");
  EXPECT_DOUBLE_EQ(table.ValidFrom(), 1767225600.0);   // 2026-01-01
  EXPECT_DOUBLE_EQ(table.ValidUntil(), 1924992000.0);  // 2031-01-01
  Settings ini;
  ASSERT_TRUE(ini.Load(dir / "out/k/pippin.ini").ok());
  EXPECT_EQ(ini.GetString("tides.file", ""), "tides.json");
  EXPECT_EQ(ini.GetString("tides.station", ""), "8667062");
  EXPECT_FALSE(ini.Has("beach.rideable_below_m"));  // no beach arcs, no [beach]
  // Station list; 2025 and 2031 pad days and 2026-2030, one request a year; the station.
  EXPECT_EQ(noaa.requests(), 9u);

  // Offline, the rebuild takes the cached table.
  options.tides.http = test::Offline();
  st = BuildPack(job, RepoDefaults(), dir / "out/k", options, &rep);
  ASSERT_TRUE(st.ok()) << st.message;
  EXPECT_EQ(test::ReadFile(dir / "out/k/tides.json"),
            test::ReadFile(dir / "cache/tides/noaa-8667062-2026-2030.json"));
}

TEST(PackBuild, ANoaaJobFailsEarlyWithoutAStationOrATransport) {
  ScratchDir dir;
  PackJob job = MakeJob(dir);
  job.tides_noaa = true;
  job.bounds = PackBounds{-84.61, 33.67, -84.25, 33.97};  // Atlanta
  test::NoaaFixture noaa;
  PackBuildOptions options;
  options.tides = noaa.Options();
  PackReport rep;
  Status st = BuildPack(job, RepoDefaults(), dir / "out/a", options, &rep);
  EXPECT_EQ(st.code, kOutOfCoverage);
  EXPECT_NE(st.message.find("8668701"), std::string::npos) << st.message;
  EXPECT_FALSE(fs::exists(dir / "out/a.partial"));
  job.bounds = Kiawah();
  st = BuildPack(job, RepoDefaults(), dir / "out/a", PackBuildOptions{}, &rep);
  EXPECT_NE(st.message.find("no network transport"), std::string::npos) << st.message;
}

TEST(PackBuild, ClipsLayersListsThemInTheIniAndValidatesThem) {
  ScratchDir dir;
  PackJob job = MakeJob(dir);
  test::WriteLayerFixture(dir / "src/places.gpkg", "");
  WriteFile(dir / "src/cafes.geojson", test::KiawahGeoJson());
  job.layers = {LayerSource{dir / "src/places.gpkg", "", "", true},
                LayerSource{dir / "src/cafes.geojson", "", "Cafes", false}};
  PackReport rep;
  Status st = BuildPack(job, RepoDefaults(), dir / "out/k", PackBuildOptions{}, &rep);
  for (const auto& p : rep.problems) ADD_FAILURE() << p;
  ASSERT_TRUE(st.ok()) << st.message;

  ASSERT_EQ(rep.layers.size(), 3u);
  EXPECT_EQ(rep.layers[0].file, "layers/things-to-see.gpkg");
  EXPECT_EQ(rep.layers[1].file, "layers/roads.gpkg");
  EXPECT_EQ(rep.layers[2].file, "layers/cafes.gpkg");
  EXPECT_EQ(rep.layers[2].name, "Cafes");
  EXPECT_EQ(rep.layers[2].kept, 3);  // two points and the line; Charleston is outside
  EXPECT_EQ(rep.layers[2].dropped, 1);
  EXPECT_FALSE(rep.layers[2].visible);

  const std::string pack = dir / "out/k";
  const std::string ini_text = test::ReadFile(pack + "/pippin.ini");
  EXPECT_NE(ini_text.find("\nfiles = \"layers/things-to-see.gpkg, layers/roads.gpkg, layers/cafes.gpkg\"\n"),
            std::string::npos);
  EXPECT_NE(ini_text.find("\nhidden = \"layers/cafes.gpkg\"\n"), std::string::npos);
  Settings ini;
  ASSERT_TRUE(ini.Load(pack + "/pippin.ini").ok());
  EXPECT_EQ(SplitLayerList(ini.GetString("layers.files", "")).size(), 3u);

  // The manifest hashes the layer files like every other file.
  PackManifest m;
  ASSERT_TRUE(ReadManifest(pack, &m).ok());
  int layer_entries = 0;
  for (const auto& f : m.files) layer_entries += f.path.rfind("layers/", 0) == 0 ? 1 : 0;
  EXPECT_EQ(layer_entries, 3);
  ASSERT_TRUE(ValidatePack(pack, ValidateOptions{}, nullptr).ok());

  // Every layer visible: no hidden key.
  job.layers[1].visible = true;
  ASSERT_TRUE(BuildPack(job, RepoDefaults(), dir / "out/k", PackBuildOptions{}, &rep).ok());
  ASSERT_TRUE(ini.Load(pack + "/pippin.ini").ok());
  EXPECT_TRUE(ini.Has("layers.files"));
  EXPECT_FALSE(ini.Has("layers.hidden"));

  // A listed layer file removed after the build fails validation by name.
  fs::remove(pack + "/layers/roads.gpkg");
  std::vector<std::string> problems;
  EXPECT_FALSE(ValidatePack(pack, ValidateOptions{}, &problems).ok());
  EXPECT_NE(std::find(problems.begin(), problems.end(),
                      "layers.files names layers/roads.gpkg, not in the pack"),
            problems.end());
}

// A job without layers builds the same pack as before the layer keys entered
// the template: the [layers] section is dropped whole, so every file but the
// manifest's creation time is byte-identical to a build from the template
// without it.
TEST(PackBuild, AJobWithoutLayersBuildsTheSamePackAsBefore) {
  ScratchDir dir;
  PackJob job = MakeJob(dir);
  const std::string tmpl = test::ReadFile(FV_PIPPIN_INI_TEMPLATE);
  const size_t from = tmpl.find("[layers]\n");
  const size_t to = tmpl.find("[tides]\n");
  ASSERT_NE(from, std::string::npos);
  ASSERT_LT(from, to);
  WriteFile(dir / "src/pippin-before.ini", tmpl.substr(0, from) + tmpl.substr(to));

  PackReport now_rep, before_rep;
  ASSERT_TRUE(BuildPack(job, RepoDefaults(), dir / "out/now", PackBuildOptions{}, &now_rep).ok());
  PackJob before = job;
  before.ini_template = dir / "src/pippin-before.ini";
  ASSERT_TRUE(BuildPack(before, RepoDefaults(), dir / "out/before", PackBuildOptions{}, &before_rep).ok());

  EXPECT_TRUE(now_rep.layers.empty());
  EXPECT_FALSE(fs::exists(dir / "out/now/layers"));
  EXPECT_EQ(now_rep.files, before_rep.files);
  for (const std::string& rel : now_rep.files) {
    EXPECT_EQ(test::ReadFile(dir / "out/now/" + rel), test::ReadFile(dir / "out/before/" + rel)) << rel;
  }
  PackManifest now_m, before_m;
  ASSERT_TRUE(ReadManifest(dir / "out/now", &now_m).ok());
  ASSERT_TRUE(ReadManifest(dir / "out/before", &before_m).ok());
  ASSERT_EQ(now_m.files.size(), before_m.files.size());
  for (size_t i = 0; i < now_m.files.size(); ++i) {
    EXPECT_EQ(now_m.files[i].sha256, before_m.files[i].sha256) << now_m.files[i].path;
  }
  EXPECT_EQ(test::ReadFile(dir / "out/now/pippin.ini").find("[layers]"), std::string::npos);
}

TEST(PackBuild, RefusesIncompleteJobsAndCleansUpOnCancel) {
  ScratchDir dir;
  PackJob job = MakeJob(dir);
  PackReport rep;
  PackJob no_tiles = job;
  no_tiles.tiles_source.clear();
  EXPECT_EQ(BuildPack(no_tiles, RepoDefaults(), dir / "out/k", PackBuildOptions{}, &rep).code,
            kInvalidArg);
  PackJob shp = job;
  shp.graph_sources = {dir / "src/region.shp"};
  EXPECT_EQ(BuildPack(shp, RepoDefaults(), dir / "out/k", PackBuildOptions{}, &rep).code,
            kUnsupported);
  PackJob mixed = job;
  mixed.graph_sources.push_back(dir / "src/region.osm.pbf");
  EXPECT_EQ(BuildPack(mixed, RepoDefaults(), dir / "out/k", PackBuildOptions{}, &rep).code,
            kInvalidArg);

  int calls = 0;
  Status st = BuildPack(job, RepoDefaults(), dir / "out/k", PackBuildOptions{}, &rep,
                        [&](double, const std::string&) { return ++calls < 3; });
  EXPECT_EQ(st.code, kInterrupted);
  EXPECT_FALSE(fs::exists(dir / "out/k"));
  EXPECT_FALSE(fs::exists(dir / "out/k.partial"));
}

// A job naming OSM builds the graph over its area; heights from a DEM over
// the area are recorded in the manifest, and a copied graph without them is not.
TEST(PackBuild, BuildsTheGraphFromOsmAndRecordsElevation) {
  ScratchDir dir;
  PackJob job = MakeJob(dir);
  WriteFile(dir / "src/roads.osm", R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="32.6000000" lon="-80.1000000"/>
 <node id="2" lat="32.6000000" lon="-80.0900000"/>
 <node id="3" lat="32.7000000" lon="-80.3000000"/>
 <node id="4" lat="32.7000000" lon="-80.2900000"/>
 <way id="1"><nd ref="1"/><nd ref="2"/><tag k="highway" v="residential"/></way>
 <way id="2"><nd ref="3"/><nd ref="4"/><tag k="highway" v="residential"/></way>
</osm>
)");
  std::error_code ec;
  fs::create_directories(fs::path(dir / "dem"), ec);
  test_dem::DemSpec s;
  s.width = 200;
  s.height = 120;
  s.scale = {0.001, 0.001, 0.0};
  s.tiepoint = {0, 0, 0, Kiawah().west, Kiawah().north, 0};
  test_dem::WriteDem(dir / "dem/kiawah.tif", s);

  PackReport rep;
  ASSERT_TRUE(BuildPack(job, RepoDefaults(), dir / "out/copied", PackBuildOptions{}, &rep).ok());
  PackManifest m;
  ASSERT_TRUE(ReadManifest(dir / "out/copied", &m).ok());
  EXPECT_FALSE(m.elevation);

  job.graph_sources = {dir / "src/roads.osm"};
  job.elevation = {dir / "dem"};
  ASSERT_TRUE(BuildPack(job, RepoDefaults(), dir / "out/built", PackBuildOptions{}, &rep).ok());
  EXPECT_EQ(rep.graph.arcs, 2u);  // the second road lies outside the area
  EXPECT_EQ(rep.graph.build.ways_clipped, 1);
  EXPECT_TRUE(rep.graph.has_elevation);
  EXPECT_EQ(rep.graph.aoi_covered, 1.0);
  ASSERT_TRUE(ReadManifest(dir / "out/built", &m).ok());
  EXPECT_TRUE(m.elevation);

  // With elevation off the folders stay in the job and the graph has no heights.
  job.include_elevation = false;
  ASSERT_TRUE(BuildPack(job, RepoDefaults(), dir / "out/flat", PackBuildOptions{}, &rep).ok());
  EXPECT_FALSE(rep.graph.has_elevation);
  ASSERT_TRUE(ReadManifest(dir / "out/flat", &m).ok());
  EXPECT_FALSE(m.elevation);
}

}  // namespace
}  // namespace pack
}  // namespace fv
