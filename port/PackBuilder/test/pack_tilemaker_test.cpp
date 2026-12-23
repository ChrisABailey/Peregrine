// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/**
 * Tiles from .osm.pbf: tilemaker found and run as build_region.py runs it,
 * then cut like any .mbtiles. Most tests drive a fake tilemaker (a shell
 * script); Kiawah runs the real one when it and the test data are present.
 */
#include "fv_pack_tilemaker.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <set>
#include <sstream>

#include "fv_mvt.h"
#include "fv_pack_build.h"
#include "fv_pack_process.h"
#include "pack_test_util.h"

#ifndef _WIN32

namespace fv {
namespace pack {
namespace {

namespace fs = std::filesystem;
using test::Kiawah;
using test::ReadFile;
using test::ScratchDir;
using test::WriteFile;

/** Sets or unsets an environment variable for one test and restores it after. */
class EnvGuard {
 public:
  EnvGuard(const char* name, const std::optional<std::string>& value) : name_(name) {
    if (const char* old = std::getenv(name)) old_ = old;
    if (value) {
      setenv(name, value->c_str(), 1);
    } else {
      unsetenv(name);
    }
  }
  ~EnvGuard() {
    if (old_) {
      setenv(name_.c_str(), old_->c_str(), 1);
    } else {
      unsetenv(name_.c_str());
    }
  }

 private:
  std::string name_;
  std::optional<std::string> old_;
};

/**
 * Writes an executable fake tilemaker to `path`. It writes its working
 * directory and then each argument, one per line, to `log`, runs `body`, and
 * copies `fixture` to the --output path.
 */
void WriteFakeTilemaker(const std::string& path, const std::string& log, const std::string& fixture,
                        const std::string& body = std::string()) {
  WriteFile(path, "#!/bin/sh\n"
                  "pwd > '" + log + "'\n"
                  "for a in \"$@\"; do echo \"$a\" >> '" + log + "'; done\n"
                  "out=\n"
                  "while [ $# -gt 0 ]; do\n"
                  "  if [ \"$1\" = --output ]; then out=\"$2\"; shift; fi\n"
                  "  shift\n"
                  "done\n" +
                  body + "\ncp '" + fixture + "' \"$out\"\n");
  fs::permissions(path, fs::perms::owner_all, fs::perm_options::add);
}

std::vector<std::string> Lines(const std::string& text) {
  std::vector<std::string> out;
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);) out.push_back(line);
  return out;
}

/** Paths as the OS reports them (/tmp and /private/tmp are one place on macOS). */
std::string Canonical(const std::string& p) { return fs::weakly_canonical(p).string(); }

PackDefaults Defaults() {
  PackDefaults d;
  d.ini_template = FV_PIPPIN_INI_TEMPLATE;
  d.rules = FV_ROUTE_RULES_FILE;
  d.font = FV_PACK_FONT;
  d.font_licence = FV_PACK_FONT_LICENCE;
  d.tilemaker_config = FV_TILEMAKER_CONFIG;
  d.tilemaker_process = FV_TILEMAKER_PROCESS;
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

/**
 * A scratch area with a fixture pyramid (z8–12 around Kiawah), a fake
 * tilemaker under tm/, and a job whose tiles source is a (dummy) .osm.pbf.
 */
struct FakeSetup {
  ScratchDir dir;
  std::string fixture, binary, log, resources;
  PackJob job;
  PackBuildOptions options;

  explicit FakeSetup(const std::string& body = std::string()) {
    fixture = dir / "src/fixture.mbtiles";
    test::MakeMbtiles(fixture, Kiawah(), 8, 12);
    binary = dir / "tm/tilemaker";
    log = dir / "tilemaker.log";
    resources = dir / "resources";
    fs::create_directories(resources);
    WriteFakeTilemaker(binary, log, fixture, body);
    WriteFile(dir / "src/kiawah.osm.pbf", "not really a pbf");
    WriteTinyGraph(dir / "src/kiawah.fvroad");
    WriteFile(dir / "src/light.json", R"({"version":8,"layers":[]})");
    job.name = "Kiawah";
    job.bounds = Kiawah();
    job.tiles_source = dir / "src/kiawah.osm.pbf";
    job.graph_sources = {dir / "src/kiawah.fvroad"};
    job.style_light = dir / "src/light.json";
    options.tilemaker = binary;
    options.tilemaker_dir = resources;
  }

  Status Build(PackReport* rep, const PackProgress& progress = nullptr) {
    return BuildPack(job, Defaults(), dir / "out/kiawah", options, rep, progress);
  }
};

TEST(PackTilemaker, JobKindFollowsTheExtension) {
  PackJob job;
  for (const char* p : {"a.osm.pbf", "a.PBF", "a.osm"}) {
    job.tiles_source = p;
    EXPECT_TRUE(job.TilesFromOsm()) << p;
  }
  for (const char* p : {"a.mbtiles", "a.MBTILES", ""}) {
    job.tiles_source = p;
    EXPECT_FALSE(job.TilesFromOsm()) << p;
  }
}

TEST(PackTilemaker, RunsWithBuildRegionArgumentsThenCutsWithTheJobZooms) {
  EnvGuard no_dir(kTilemakerDirEnv, std::nullopt);
  FakeSetup s;
  s.job.tiles_min_zoom = 9;
  s.job.tiles_max_zoom = 11;
  PackReport rep;
  std::vector<std::string> steps;
  Status st = s.Build(&rep, [&](double, const std::string& what) {
    if (steps.empty() || steps.back() != what) steps.push_back(what);
    return true;
  });
  ASSERT_TRUE(st.ok()) << st.message;
  EXPECT_EQ(steps.front(), "Building map tiles with tilemaker");
  EXPECT_EQ(steps[1], "Cutting map tiles");

  const std::vector<std::string> log = Lines(ReadFile(s.log));
  ASSERT_EQ(log.size(), 12u);
  EXPECT_EQ(Canonical(log[0]), Canonical(s.resources));
  const std::string scratch = s.dir / "out/kiawah.partial/.tilemaker";
  const std::vector<std::string> args(log.begin() + 1, log.end());
  const std::vector<std::string> want = {
      "--input",   s.job.tiles_source,
      "--output",  scratch + "/tiles.mbtiles",
      "--config",  fs::path(FV_TILEMAKER_CONFIG).lexically_normal().string(),
      "--process", fs::path(FV_TILEMAKER_PROCESS).lexically_normal().string(),
      "--bbox=-80.170000,32.550000,-79.970000,32.670000",
      "--store",   scratch + "/store"};
  EXPECT_EQ(args, want);

  // Zoom limits, metadata bounds and the tile report come from the cut.
  EXPECT_EQ(rep.tiles.min_zoom, 9);
  EXPECT_EQ(rep.tiles.max_zoom, 11);
  int64_t want_tiles = 0;
  for (int z = 9; z <= 11; ++z) {
    const TileRange r = TilesCovering(Kiawah(), z);
    want_tiles += int64_t(r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1);
  }
  EXPECT_EQ(rep.tiles.tiles, want_tiles);
  detail::SqliteDb db;
  ASSERT_TRUE(db.OpenReadOnly(s.dir / "out/kiawah/kiawah.mbtiles").ok());
  detail::SqliteStmt q;
  ASSERT_TRUE(q.Prepare(db, "SELECT value FROM metadata WHERE name='bounds'").ok());
  ASSERT_TRUE(q.Step());
  EXPECT_EQ(q.ColText(0), "-80.170000,32.550000,-79.970000,32.670000");

  // The tilemaker scratch is gone and the pack is valid without it.
  EXPECT_FALSE(fs::exists(s.dir / "out/kiawah/.tilemaker"));
  EXPECT_FALSE(fs::exists(s.dir / "out/kiawah.partial"));
  EXPECT_TRUE(rep.problems.empty());
}

TEST(PackTilemaker, ResourcesDirDefaultsToTheEnvThenTheBinarysDirectory) {
  EnvGuard no_dir(kTilemakerDirEnv, std::nullopt);
  FakeSetup s;
  s.options.tilemaker_dir.clear();
  PackReport rep;
  ASSERT_TRUE(s.Build(&rep).ok());
  EXPECT_EQ(Canonical(Lines(ReadFile(s.log))[0]), Canonical(s.dir / "tm"));

  EnvGuard dir(kTilemakerDirEnv, s.resources);
  ASSERT_TRUE(s.Build(&rep).ok());
  EXPECT_EQ(Canonical(Lines(ReadFile(s.log))[0]), Canonical(s.resources));
}

TEST(PackTilemaker, FindsTheOptionThenTheEnvThenPath) {
  ScratchDir dir;
  for (const char* d : {"opt", "env", "path"}) {
    WriteFile(dir / (std::string(d) + "/tilemaker"), "#!/bin/sh\n");
    fs::permissions(dir / (std::string(d) + "/tilemaker"), fs::perms::owner_all, fs::perm_options::add);
  }
  EnvGuard path("PATH", dir / "nothing-here" + ":" + dir / "path");
  std::string found;
  {
    EnvGuard env(kTilemakerEnv, dir / "env/tilemaker");
    ASSERT_TRUE(FindTilemaker(dir / "opt/tilemaker", &found).ok());
    EXPECT_EQ(found, dir / "opt/tilemaker");
    ASSERT_TRUE(FindTilemaker("", &found).ok());
    EXPECT_EQ(found, dir / "env/tilemaker");
  }
  EnvGuard no_env(kTilemakerEnv, std::nullopt);
  ASSERT_TRUE(FindTilemaker("", &found).ok());
  EXPECT_EQ(found, dir / "path/tilemaker");
}

TEST(PackTilemaker, MissingBinaryNamesTheOptionAndTheVariable) {
  ScratchDir dir;
  EnvGuard path("PATH", dir.str());
  EnvGuard no_env(kTilemakerEnv, std::nullopt);
  std::string found;
  Status st = FindTilemaker("", &found);
  EXPECT_EQ(st.code, kNotFound);
  EXPECT_NE(st.message.find("--tilemaker"), std::string::npos) << st.message;
  EXPECT_NE(st.message.find("FV_TILEMAKER"), std::string::npos) << st.message;

  st = FindTilemaker(dir / "no/tilemaker", &found);
  EXPECT_EQ(st.code, kNotFound);
  EXPECT_NE(st.message.find(dir / "no/tilemaker"), std::string::npos) << st.message;

  // Through BuildPack the error stands and nothing is left behind.
  FakeSetup s;
  s.options.tilemaker.clear();
  PackReport rep;
  st = s.Build(&rep);
  EXPECT_EQ(st.code, kNotFound);
  EXPECT_NE(st.message.find("FV_TILEMAKER"), std::string::npos) << st.message;
  EXPECT_FALSE(fs::exists(s.dir / "out/kiawah.partial"));
  EXPECT_FALSE(fs::exists(s.dir / "out/kiawah"));
}

TEST(PackTilemaker, NonZeroExitCarriesItsLastLines) {
  FakeSetup s("echo 'reading kiawah.osm.pbf'\n"
              "echo 'Lua error: process-peregrine.lua:12: boom' >&2\n"
              "exit 3");
  PackReport rep;
  Status st = s.Build(&rep);
  EXPECT_EQ(st.code, kIoError);
  EXPECT_NE(st.message.find("exit 3"), std::string::npos) << st.message;
  EXPECT_NE(st.message.find("Lua error: process-peregrine.lua:12: boom"), std::string::npos) << st.message;
  EXPECT_NE(st.message.find("reading kiawah.osm.pbf"), std::string::npos) << st.message;
  EXPECT_FALSE(fs::exists(s.dir / "out/kiawah.partial"));
}

TEST(PackTilemaker, CancelKillsTilemakerAndLeavesNoScratch) {
  FakeSetup s("exec sleep 30");
  PackReport rep;
  const auto start = std::chrono::steady_clock::now();
  Status st = s.Build(&rep, [&](double, const std::string&) {
    // Cancel once the fake is running (it has written its log).
    return !fs::exists(s.log);
  });
  const double secs =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  EXPECT_EQ(st.code, kInterrupted) << st.message;
  EXPECT_LT(secs, 10.0);
  EXPECT_FALSE(fs::exists(s.dir / "out/kiawah.partial"));
  EXPECT_FALSE(fs::exists(s.dir / "out/kiawah"));
}

TEST(PackTilemaker, MbtilesSourceStillTakesTheCut) {
  FakeSetup s;
  s.job.tiles_source = s.fixture;
  s.options.tilemaker = s.dir / "absent/tilemaker";  // would fail if run
  PackReport rep;
  std::vector<std::string> steps;
  Status st = s.Build(&rep, [&](double, const std::string& what) {
    steps.push_back(what);
    return true;
  });
  ASSERT_TRUE(st.ok()) << st.message;
  EXPECT_FALSE(fs::exists(s.log));
  EXPECT_EQ(steps.front(), "Cutting map tiles");
  EXPECT_EQ(rep.tiles.min_zoom, 8);
  EXPECT_EQ(rep.tiles.max_zoom, 12);
}

TEST(PackProcess, KeepsTheLastLinesAndTheExitCode) {
  ProcessResult r;
  Status st = RunProcess({"/bin/sh", "-c", "for i in 1 2 3 4 5; do echo line$i; done; exit 7"}, "",
                         nullptr, &r, 2);
  ASSERT_TRUE(st.ok()) << st.message;
  EXPECT_EQ(r.exit_code, 7);
  EXPECT_EQ(r.tail, (std::vector<std::string>{"line4", "line5"}));
  st = RunProcess({"/no/such/program"}, "", nullptr, &r);
  EXPECT_EQ(st.code, kNotFound);
}

// MARK: Real tilemaker on Kiawah

/** The vector layer names across every tile of an MBTiles file, and its zoom range. */
void LayersAndZooms(const std::string& path, std::set<std::string>* layers, int* zmin, int* zmax) {
  detail::SqliteDb db;
  ASSERT_TRUE(db.OpenReadOnly(path).ok());
  detail::SqliteStmt q;
  ASSERT_TRUE(q.Prepare(db, "SELECT zoom_level, tile_column, tile_row, tile_data FROM tiles").ok());
  *zmin = 99;
  *zmax = -1;
  while (q.Step()) {
    webmerc::TileId t;
    t.z = static_cast<int>(q.ColInt64(0));
    t.x = static_cast<int>(q.ColInt64(1));
    t.y = (1 << t.z) - 1 - static_cast<int>(q.ColInt64(2));
    *zmin = std::min(*zmin, t.z);
    *zmax = std::max(*zmax, t.z);
    MvtTile tile;
    ASSERT_TRUE(tile.Decode(q.ColBlob(3), static_cast<size_t>(q.ColBytes(3)), t).ok());
    for (const MvtLayer& l : tile.layers()) layers->insert(l.name);
  }
}

/** The bike-trail features of one zoom: paths and tracks that are a cycleway or signed for bicycles. */
int BikeTrailsAtZoom(const std::string& path, int zoom) {
  detail::SqliteDb db;
  EXPECT_TRUE(db.OpenReadOnly(path).ok());
  detail::SqliteStmt q;
  EXPECT_TRUE(q.Prepare(db, "SELECT zoom_level, tile_column, tile_row, tile_data FROM tiles").ok());
  int n = 0;
  while (q.Step()) {
    webmerc::TileId t;
    t.z = static_cast<int>(q.ColInt64(0));
    if (t.z != zoom) continue;
    t.x = static_cast<int>(q.ColInt64(1));
    t.y = (1 << t.z) - 1 - static_cast<int>(q.ColInt64(2));
    MvtTile tile;
    EXPECT_TRUE(tile.Decode(q.ColBlob(3), static_cast<size_t>(q.ColBytes(3)), t).ok());
    for (const MvtLayer& l : tile.layers()) {
      if (l.name != "transportation") continue;
      for (const MvtFeature& f : l.features) {
        bool path_class = false, bike = false;
        for (const auto& [k, v] : f.tags) {
          if (k == "class") path_class = v == "path" || v == "track";
          if ((k == "subclass" && v == "cycleway") || (k == "bicycle" && v == "designated")) bike = true;
        }
        if (path_class && bike) ++n;
      }
    }
  }
  return n;
}

std::string Join(const std::set<std::string>& s) {
  std::string out;
  for (const std::string& x : s) out += (out.empty() ? "" : " ") + x;
  return out;
}

TEST(PackTilemakerKiawah, BuildsTheSameLayersAsTheShippingTiles) {
  std::string binary;
  if (const char* env = std::getenv(kTilemakerEnv)) binary = env;
  if (binary.empty() && std::getenv("HOME")) {
    const std::string home = std::string(std::getenv("HOME")) + "/Documents/Source/tilemaker/tilemaker";
    if (fs::is_regular_file(home)) binary = home;
  }
  const std::string osm_dir = std::string(FV_REPO_ROOT) + "/testdata/OSM";
  const std::string pbf = osm_dir + "/kiawah.osm.pbf";
  const std::string shipped = osm_dir + "/kiawah.mbtiles";
  const std::string graph = osm_dir + "/kiawah.fvroad";
  if (binary.empty() || !fs::is_regular_file(pbf) || !fs::is_regular_file(shipped) ||
      !fs::is_regular_file(graph)) {
    GTEST_SKIP() << "needs tilemaker (FV_TILEMAKER or ~/Documents/Source/tilemaker) and "
                    "testdata/OSM/kiawah.{osm.pbf,mbtiles,fvroad}";
  }
  PackJob kiawah;
  ASSERT_TRUE(ReadPackJob(std::string(FV_REPO_ROOT) + "/port/apps/Pippin/packs/kiawah.ppjob", &kiawah).ok());

  ScratchDir dir;
  PackJob job;
  job.name = "Kiawah";
  job.bounds = kiawah.bounds;
  job.tiles_source = pbf;
  job.graph_sources = {graph};
  job.style_light = kiawah.style_light;
  job.style_dark = kiawah.style_dark;
  PackBuildOptions options;
  options.tilemaker = binary;
  PackReport rep;
  const auto start = std::chrono::steady_clock::now();
  Status st = BuildPack(job, Defaults(), dir / "kiawah", options, &rep);
  const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  ASSERT_TRUE(st.ok()) << st.message;

  MbtilesCutResult cut_rep;
  ASSERT_TRUE(CutMbtiles(shipped, dir / "cut.mbtiles", kiawah.bounds, MbtilesCutOptions{}, &cut_rep).ok());

  std::set<std::string> built, cut;
  int bz0, bz1, cz0, cz1;
  LayersAndZooms(dir / "kiawah/kiawah.mbtiles", &built, &bz0, &bz1);
  LayersAndZooms(dir / "cut.mbtiles", &cut, &cz0, &cz1);
  std::printf("built from pbf in %.1f s: %lld tiles z%d..%d\n  layers: %s\n", secs,
              static_cast<long long>(rep.tiles.tiles), bz0, bz1, Join(built).c_str());
  std::printf("cut from kiawah.mbtiles: %lld tiles z%d..%d\n  layers: %s\n",
              static_cast<long long>(cut_rep.tiles), cz0, cz1, Join(cut).c_str());
  // The shipping tiles were built from the full us-south extract, which keeps
  // the protected-area relations crossing the box; kiawah.osm.pbf has no
  // leisure=nature_reserve or boundary=national_park objects, so no `park` layer.
  std::set<std::string> expected = cut;
  if (!built.count("park")) expected.erase("park");
  EXPECT_EQ(built, expected);
  EXPECT_EQ(bz0, cz0);
  EXPECT_EQ(bz1, cz1);
  // osm-bike-style.json draws bike trails from z8.
  EXPECT_GT(BikeTrailsAtZoom(dir / "kiawah/kiawah.mbtiles", 8), 0);
  EXPECT_EQ(BikeTrailsAtZoom(dir / "kiawah/kiawah.mbtiles", 7), 0);
}

}  // namespace
}  // namespace pack
}  // namespace fv

#endif  // _WIN32
