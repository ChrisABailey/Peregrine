// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// osm_tiles_test.cpp — the background build of `.mbtiles` from catalogued
/// `.osm.pbf` files: output placement, provenance, cancel, failure, and the
/// automatic start after Generate Coverage. Most tests drive a fake tilemaker
/// that copies a fixture; one runs the real one on Kiawah.

#ifndef _WIN32

#include "fv_desk_osm_tiles.h"

#include <gtest/gtest.h>
#include <sys/stat.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "fv_desk_desk.h"
#include "fv_desk_fake.h"
#include "fv_desk_host.h"
#include "fv_desk_options.h"
#include "fv_desk_user_settings.h"
#include "fv_desk_pack_builder.h"
#include "fv_desk_vector_map.h"
#include "fv_osm_format.h"
#include "fv_osm_provenance.h"
#include "fvkit/catalog/catalog.h"
#include "fvkit/formats/registry.h"
#include "scratch.h"

namespace {

namespace fs = std::filesystem;
using fv::desk::Desk;
using fv::desk::DeskHost;
using fv::desk::FakeDesk;
using fv::desk::test::Scratch;

std::string TestData(const std::string& rel) {
  const char* root = std::getenv("FVW_TESTDATA_DIR");
  if (root == nullptr) return std::string();
  const std::string p = std::string(root) + "/" + rel;
  return fs::exists(p) ? p : std::string();
}

/// The working tilemaker: $FV_TILEMAKER, else ~/Documents/Source/tilemaker.
/// PATH is not searched; the Homebrew build there is broken.
std::string RealTilemaker() {
  if (const char* env = std::getenv("FV_TILEMAKER")) return env;
  const char* home = std::getenv("HOME");
  if (home == nullptr) return std::string();
  const std::string p = std::string(home) + "/Documents/Source/tilemaker/tilemaker";
  return fs::is_regular_file(p) ? p : std::string();
}

/// A shell script standing in for tilemaker, with `body` run after the
/// arguments are parsed into $out.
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

/// Copies `fixture` to the output, as a successful tilemaker run would.
std::string CopyingTilemaker(const std::string& path, const std::string& fixture) {
  return WriteScript(path, "cp '" + fixture + "' \"$out\"\n");
}

std::string ReadAll(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

/// Restores a folder's permissions when the test ends.
struct ReadOnlyDir {
  explicit ReadOnlyDir(std::string d) : dir(std::move(d)) { ::chmod(dir.c_str(), 0555); }
  ~ReadOnlyDir() { ::chmod(dir.c_str(), 0755); }
  std::string dir;
};

class OsmTiles : public ::testing::Test {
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
  }
  void TearDown() override {
    fv::SetOsmTileCacheDir(std::string());
    fv::SetOsmTileProfileNames(fv::OsmTileProfileNames());
  }

  /// A copy of the tracked profile or config under another name, so builds
  /// with it record a different `fv_profile` or `fv_config`.
  std::string CustomFile(const char* tracked, const std::string& name) {
    const std::string path = scratch_.Path("custom/" + name);
    fs::create_directories(fs::path(path).parent_path());
    fs::copy_file(tracked, path, fs::copy_options::overwrite_existing);
    return path;
  }

  /// The provenance of the built Kiawah set beside the pbf.
  fv::TileProvenance Provenance() {
    fv::TileProvenance prov;
    bool has = false;
    EXPECT_TRUE(fv::ReadTileProvenance(osm_ + "/kiawah.mbtiles", &prov, &has).ok());
    EXPECT_TRUE(has);
    return prov;
  }

  /// A desk over a catalog of `root_` with the repo's tilemaker config and
  /// profile and `tilemaker` as the binary; coverage generated, tile build
  /// not yet picked up.
  void OpenDesk(const std::string& tilemaker) {
    Desk& desk = fd_.desk();
    fv::pack::PackDefaults d;
    d.tilemaker_config = FV_TILEMAKER_CONFIG;
    d.tilemaker_process = FV_TILEMAKER_PROCESS;
    desk.SetPackDefaults(d);
    desk.PackBuilder()->SetTilemaker(tilemaker);
    {
      fv::Catalog c;
      ASSERT_TRUE(c.Open(catalog_).ok());
    }
    ASSERT_TRUE(desk.OpenCatalog(catalog_).ok());
    ASSERT_TRUE(desk.AddScanRoot(root_).ok());
    ASSERT_TRUE(desk.GenerateCoverage().ok());
    desk.WaitForCatalogBuild();
  }

  /// The catalog's one OSM row with a pbf source.
  fv::CoverageRow Row() {
    std::vector<fv::CoverageRow> rows;
    EXPECT_TRUE(fd_.desk().catalog()->SelectByGeoRect(fv::GeoRect::World(), &rows).ok());
    for (const fv::CoverageRow& r : rows)
      if (r.format == "osm" && !r.source_path.empty()) return r;
    ADD_FAILURE() << "no osm row";
    return fv::CoverageRow();
  }

  Scratch scratch_;
  FakeDesk fd_;
  std::string pbf_, tiles_, root_, osm_, catalog_;
};

// Generate Coverage finds the pbf with no tiles and starts the build by
// itself; the set lands beside the pbf with provenance and reads current.
TEST_F(OsmTiles, CoverageStartsTheBuildAndTheRowBecomesCurrent) {
  ASSERT_NO_FATAL_FAILURE(OpenDesk(CopyingTilemaker(scratch_.Path("tm/tilemaker"), tiles_)));
  Desk& desk = fd_.desk();
  ASSERT_NE(desk.osm_tile_build(), nullptr) << "the tile build did not start";
  EXPECT_TRUE(desk.Building());
  desk.WaitForOsmTiles();
  EXPECT_FALSE(desk.Building());

  const std::string out = osm_ + "/kiawah.mbtiles";
  ASSERT_TRUE(fs::exists(out));
  EXPECT_FALSE(fs::exists(out + ".partial"));
  EXPECT_FALSE(fs::exists(osm_ + "/.kiawah.tilemaker"));
  fv::TileProvenance prov;
  bool has = false;
  ASSERT_TRUE(fv::ReadTileProvenance(out, &prov, &has).ok());
  ASSERT_TRUE(has);
  EXPECT_EQ(fs::path(prov.source).filename(), "kiawah.osm.pbf");
  EXPECT_EQ(prov.profile, "process-peregrine.lua");
  EXPECT_EQ(prov.config, "config-peregrine.json");
  EXPECT_EQ(prov.source_size, static_cast<int64_t>(fs::file_size(osm_ + "/kiawah.osm.pbf")));

  const fv::CoverageRow row = Row();
  EXPECT_EQ(row.tile_status, "current");
  EXPECT_EQ(fs::path(row.path).filename(), "kiawah.mbtiles");
  ASSERT_EQ(fd_.shell().notices.size(), 2u);
  EXPECT_EQ(fd_.shell().notices[1], "Built OSM tiles for 1 of 1 set.");

  // Everything current: a second request starts nothing.
  ASSERT_TRUE(desk.BuildOsmTiles().ok());
  EXPECT_EQ(desk.osm_tile_build(), nullptr);
}

// The real tilemaker on Kiawah: the built set opens as the OSM series' source.
TEST_F(OsmTiles, BuildsKiawahWithTilemaker) {
  const std::string tm = RealTilemaker();
  if (tm.empty()) GTEST_SKIP() << "needs tilemaker (FV_TILEMAKER or ~/Documents/Source/tilemaker)";
  const auto start = std::chrono::steady_clock::now();
  ASSERT_NO_FATAL_FAILURE(OpenDesk(tm));
  Desk& desk = fd_.desk();
  desk.WaitForOsmTiles();
  const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::printf("kiawah tiles built and catalogued in %.1f s\n", secs);
  ASSERT_EQ(fd_.shell().notices.size(), 2u);
  EXPECT_EQ(fd_.shell().notices[1], "Built OSM tiles for 1 of 1 set.");

  const fv::CoverageRow row = Row();
  EXPECT_EQ(row.tile_status, "current");
  fv::TileProvenance prov;
  bool has = false;
  ASSERT_TRUE(fv::ReadTileProvenance(row.path, &prov, &has).ok());
  EXPECT_TRUE(has);

  fv::view::LadderProduct product;
  product.series_id = row.series_id;
  product.format = "osm";
  product.series_key = row.series_key;
  product.scale_denom = 50000;
  std::shared_ptr<fv::IVectorSource> source;
  const fv::Status s = fv::desk::OpenVectorProductSource(*desk.catalog(), product, "", &source);
  EXPECT_TRUE(s.ok()) << s.message;
  EXPECT_NE(source, nullptr);
}

// Cancel kills tilemaker and leaves neither the set nor its .partial.
TEST_F(OsmTiles, CancelLeavesNoTiles) {
  const std::string tm =
      WriteScript(scratch_.Path("tm/tilemaker"), "cp '" + tiles_ + "' \"$out\"\nexec sleep 30\n");
  ASSERT_NO_FATAL_FAILURE(OpenDesk(tm));
  Desk& desk = fd_.desk();
  ASSERT_NE(desk.osm_tile_build(), nullptr);
  for (int i = 0; i < 200 && desk.osm_tile_build()->Progress().current.empty(); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  const auto start = std::chrono::steady_clock::now();
  desk.CancelCatalogBuild();
  desk.WaitForOsmTiles();
  EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 5.0);

  for (const auto& e : fs::recursive_directory_iterator(scratch_.Path(""))) {
    const std::string name = e.path().filename().string();
    EXPECT_EQ(name.find(".partial"), std::string::npos) << e.path();
    EXPECT_EQ(name.find(".tilemaker"), std::string::npos) << e.path();
    if (e.path().parent_path().filename() != "tm") {
      EXPECT_NE(e.path().extension(), ".mbtiles") << e.path();
    }
  }
  EXPECT_EQ(Row().tile_status, "missing");
  ASSERT_EQ(fd_.shell().notices.size(), 2u);
  EXPECT_NE(fd_.shell().notices[1].find("Cancelled."), std::string::npos) << fd_.shell().notices[1];
}

// A read-only pbf folder sends the set to the cache folder beside the catalog.
TEST_F(OsmTiles, ReadOnlyFolderWritesToTheCache) {
  ReadOnlyDir guard(osm_);
  ASSERT_NO_FATAL_FAILURE(OpenDesk(CopyingTilemaker(scratch_.Path("tm/tilemaker"), tiles_)));
  Desk& desk = fd_.desk();
  desk.WaitForOsmTiles();
  const std::string cached = scratch_.Path("osm-tiles/kiawah.mbtiles");
  EXPECT_TRUE(fs::exists(cached));
  EXPECT_FALSE(fs::exists(osm_ + "/kiawah.mbtiles"));
  const fv::CoverageRow row = Row();
  EXPECT_EQ(row.tile_status, "current");
  EXPECT_EQ(fs::path(row.path).filename(), "kiawah.mbtiles");
  EXPECT_EQ(fs::path(row.path).parent_path().filename(), "osm-tiles");
}

// A stale set survives a failed build byte for byte and is replaced by a good one.
TEST_F(OsmTiles, StaleSetReplacedOnlyOnSuccess) {
  const std::string old_tiles = osm_ + "/kiawah.mbtiles";
  fs::copy_file(tiles_, old_tiles);
  fv::TileProvenance prov;
  ASSERT_TRUE(fv::MakeTileProvenance(osm_ + "/kiawah.osm.pbf", "process-peregrine.lua",
                                     "config-peregrine.json", &prov).ok());
  prov.source_size += 1;
  prov.source_hash = "0123456789abcdef";
  ASSERT_TRUE(fv::WriteTileProvenance(old_tiles, prov).ok());
  const std::string before = ReadAll(old_tiles);

  ASSERT_NO_FATAL_FAILURE(
      OpenDesk(WriteScript(scratch_.Path("tm/tilemaker"), "echo boom >&2\nexit 3\n")));
  Desk& desk = fd_.desk();
  ASSERT_NE(desk.osm_tile_build(), nullptr);
  desk.WaitForOsmTiles();
  EXPECT_EQ(ReadAll(old_tiles), before);
  EXPECT_FALSE(fs::exists(old_tiles + ".partial"));
  EXPECT_EQ(Row().tile_status, "stale");
  ASSERT_EQ(fd_.shell().notices.size(), 2u);
  EXPECT_NE(fd_.shell().notices[1].find("kiawah: tilemaker"), std::string::npos) << fd_.shell().notices[1];
  EXPECT_NE(fd_.shell().notices[1].find("boom"), std::string::npos) << fd_.shell().notices[1];

  desk.PackBuilder()->SetTilemaker(CopyingTilemaker(scratch_.Path("tm2/tilemaker"), tiles_));
  ASSERT_TRUE(desk.BuildOsmTiles().ok());
  ASSERT_NE(desk.osm_tile_build(), nullptr);
  desk.WaitForOsmTiles();
  bool has = false;
  ASSERT_TRUE(fv::ReadTileProvenance(old_tiles, &prov, &has).ok());
  EXPECT_EQ(prov.source_size, static_cast<int64_t>(fs::file_size(osm_ + "/kiawah.osm.pbf")));
  EXPECT_EQ(Row().tile_status, "current");
}

// Without tilemaker the build ends with a line naming what is missing.
TEST_F(OsmTiles, NoTilemakerReportsAndLeavesRowsMissing) {
  ASSERT_NO_FATAL_FAILURE(OpenDesk(scratch_.Path("absent/tilemaker")));
  Desk& desk = fd_.desk();
  ASSERT_NE(desk.osm_tile_build(), nullptr);
  desk.WaitForOsmTiles();
  ASSERT_EQ(fd_.shell().notices.size(), 2u);
  const std::string& text = fd_.shell().notices[1];
  EXPECT_EQ(text.rfind("OSM tiles not built.", 0), 0u) << text;
  EXPECT_NE(text.find("tilemaker not found at " + scratch_.Path("absent/tilemaker")), std::string::npos)
      << text;
  EXPECT_EQ(Row().tile_status, "missing");
  EXPECT_FALSE(fs::exists(osm_ + "/kiawah.mbtiles"));
}

// Through the host: the tile build follows Generate Coverage on the job
// surface, names the set it builds, and the OSM group draws afterwards.
TEST_F(OsmTiles, HostShowsTheTileBuildAsTheJob) {
  struct HostRef {
    DeskHost* host = DeskHost::Create();
    ~HostRef() { fv_desk_host_release(host); }
    DeskHost* operator->() { return host; }
  } h;
  const std::string defaults = scratch_.Path("pack-builder");
  fs::create_directories(defaults);
  fs::copy_file(FV_TILEMAKER_CONFIG, defaults + "/config-peregrine.json");
  fs::copy_file(FV_TILEMAKER_PROCESS, defaults + "/process-peregrine.lua");
  h->EnablePackBuilder(defaults);
  h->SetPackTilemaker(WriteScript(scratch_.Path("tm/tilemaker"),
                                  "sleep 1\ncp '" + tiles_ + "' \"$out\"\n"));
  h->Resize(400, 300, 1.0, 0.25);
  {
    fv::Catalog c;
    ASSERT_TRUE(c.Open(catalog_).ok());
  }
  ASSERT_EQ(h->OpenCatalog(catalog_), "");
  ASSERT_EQ(h->AddScanRoot(root_), "");
  ASSERT_EQ(h->GenerateCoverage(), "");
  std::vector<std::string> texts;
  for (int i = 0; i < 2000 && h->JobActive(); ++i) {
    h->Tick();
    const std::string t = h->JobText();
    if (texts.empty() || texts.back() != t) texts.push_back(t);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_FALSE(h->JobActive());
  bool named = false;
  for (const std::string& t : texts) named |= t == "Building OSM tiles: kiawah (1 of 1)";
  EXPECT_TRUE(named) << "job texts seen: " << ::testing::PrintToString(texts);
  EXPECT_TRUE(h->IsEnabled("map.group.osm"));
  EXPECT_TRUE(fs::exists(osm_ + "/kiawah.mbtiles"));
}

// The chosen profile and config reach tilemaker; empty ones fall back.
TEST(OsmTileBuildRun, UsesTheChosenProfileAndConfig) {
  fv::pack::PackDefaults d;
  d.tilemaker_config = "/app/config-peregrine.json";
  d.tilemaker_process = "/app/process-peregrine.lua";
  fv::pack::TilemakerRun run =
      fv::desk::OsmTileBuildRun("/bin/tm", "/res", "/me/p.lua", "/me/c.json", d);
  EXPECT_EQ(run.binary, "/bin/tm");
  EXPECT_EQ(run.resources_dir, "/res");
  EXPECT_EQ(run.process, "/me/p.lua");
  EXPECT_EQ(run.config, "/me/c.json");
  run = fv::desk::OsmTileBuildRun("/bin/tm", "/res", "", "", d);
  EXPECT_EQ(run.process, d.tilemaker_process);
  EXPECT_EQ(run.config, d.tilemaker_config);
}

/// A DeskHost released at scope exit.
struct HostRef {
  DeskHost* host = DeskHost::Create();
  ~HostRef() { fv_desk_host_release(host); }
  DeskHost* operator->() { return host; }
};

// The two files persist through the user settings file; "" is the default.
TEST(OsmTileFiles, RoundTripThroughUserSettings) {
  Scratch scratch;
  const std::string user_file = scratch.Path("user-settings.json");
  {
    HostRef h;
    ASSERT_EQ(h->LoadSettings(user_file), "");
    EXPECT_EQ(h->OsmTileProfile(), "");
    EXPECT_EQ(h->OsmTileConfig(), "");
    EXPECT_FALSE(h->TakeOsmTileFilesChange());
    h->SetOsmTileProfile("/data/process-custom.lua");
    h->SetOsmTileConfig("/data/config-custom.json");
    EXPECT_TRUE(h->TakeOsmTileFilesChange());
    EXPECT_FALSE(h->TakeOsmTileFilesChange()) << "reported once";
    h->SetOsmTileConfig("/data/config-custom.json");
    EXPECT_FALSE(h->TakeOsmTileFilesChange()) << "the same value is no change";
    ASSERT_EQ(h->SaveUserSettings(), "");
  }
  {
    HostRef h;
    ASSERT_EQ(h->LoadSettings(user_file), "");
    EXPECT_EQ(h->OsmTileProfile(), "/data/process-custom.lua");
    EXPECT_EQ(h->OsmTileConfig(), "/data/config-custom.json");
    EXPECT_FALSE(h->TakeOsmTileFilesChange()) << "loading is not a change";
    EXPECT_EQ(fv::GetOsmTileProfileNames().profile, "process-custom.lua");
    EXPECT_EQ(fv::GetOsmTileProfileNames().config, "config-custom.json");
    h->SetOsmTileProfile("");
    h->SetOsmTileConfig("");
    ASSERT_EQ(h->SaveUserSettings(), "");
  }
  {
    HostRef h;
    ASSERT_EQ(h->LoadSettings(user_file), "");
    EXPECT_EQ(h->OsmTileProfile(), "");
    EXPECT_EQ(h->OsmTileConfig(), "");
  }
  EXPECT_EQ(ReadAll(user_file).find("osm_tiles."), std::string::npos)
      << "a default is not stored: " << ReadAll(user_file);
  fv::SetOsmTileProfileNames(fv::OsmTileProfileNames());
}

// Map Options carries both rows; applying a change records it in the user
// settings and reports it once, so the shell can ask.
TEST_F(OsmTiles, MapOptionsChangeIsReported) {
  Desk& desk = fd_.desk();
  fv::desk::UserSettings user;
  desk.SetUserSettings(&user);
  auto model = desk.MapOptions();
  fv::desk::OptionsPage* page = model->Page("osm");
  ASSERT_NE(page, nullptr);
  ASSERT_NE(page->Field("osm_tiles.profile"), nullptr);
  ASSERT_NE(page->Field("osm_tiles.config"), nullptr);
  EXPECT_TRUE(page->Field("osm_tiles.profile")->shipped_default);
  EXPECT_TRUE(page->Field("osm_tiles.config")->shipped_default);
  EXPECT_FALSE(page->Field("osm.style")->shipped_default) << "only the tile rows offer Default";
  ASSERT_TRUE(
      page->Set("osm_tiles.profile", fv::app::PropertyValue::Path("/x/process-custom.lua")).ok());
  ASSERT_TRUE(desk.ApplyMapOptions(*model).ok());
  EXPECT_EQ(desk.OsmTileProfile(), "/x/process-custom.lua");
  EXPECT_EQ(user.Get("osm_tiles.profile"), "/x/process-custom.lua");
  EXPECT_EQ(fv::GetOsmTileProfileNames().profile, "process-custom.lua");
  EXPECT_TRUE(desk.TakeOsmTileFilesChange());
  EXPECT_FALSE(desk.TakeOsmTileFilesChange());

  // Applying another field's change asks nothing.
  auto again = desk.MapOptions();
  ASSERT_TRUE(again->Page("osm")->Set("osm.style", fv::app::PropertyValue::Path("/x/s.json")).ok());
  ASSERT_TRUE(desk.ApplyMapOptions(*again).ok());
  EXPECT_FALSE(desk.TakeOsmTileFilesChange());
}

// The tilemaker program is an OpenStreetMap map option, not a pack builder
// one: choosing it there builds the sets the scan left missing.
TEST_F(OsmTiles, TilemakerChosenInMapOptionsBuildsMissingSets) {
  ASSERT_NO_FATAL_FAILURE(OpenDesk(scratch_.Path("absent/tilemaker")));
  Desk& desk = fd_.desk();
  desk.WaitForOsmTiles();
  ASSERT_EQ(Row().tile_status, "missing");

  fv::desk::UserSettings user;
  desk.SetUserSettings(&user);
  auto model = desk.MapOptions();
  fv::desk::OptionsPage* page = model->Page("osm");
  ASSERT_NE(page, nullptr);
  ASSERT_NE(page->Field("osm_tiles.tilemaker"), nullptr);
  ASSERT_NE(page->Field("osm_tiles.tilemaker_dir"), nullptr);
  EXPECT_FALSE(page->Field("osm_tiles.tilemaker")->shipped_default);
  const std::string tilemaker = CopyingTilemaker(scratch_.Path("tm/tilemaker"), tiles_);
  ASSERT_TRUE(page->Set("osm_tiles.tilemaker", fv::app::PropertyValue::Path(tilemaker)).ok());
  ASSERT_TRUE(desk.ApplyMapOptions(*model).ok());
  EXPECT_EQ(user.Get("osm_tiles.tilemaker"), tilemaker);
  EXPECT_EQ(desk.PackBuilder()->tilemaker(), tilemaker) << "the pack builder uses the same setting";
  EXPECT_FALSE(desk.TakeOsmTileFilesChange()) << "a new program is not a regenerate question";
  ASSERT_NE(desk.osm_tile_build(), nullptr);
  desk.WaitForOsmTiles();
  EXPECT_EQ(Row().tile_status, "current");
}

// A build with a chosen profile records its name; changing the profile makes
// the set stale on rescan, Regenerate rebuilds it, and a hand-built set in
// the same folder is left alone.
TEST_F(OsmTiles, ProfileChangeMarksStaleAndRegenerateRebuilds) {
  const std::string hand = osm_ + "/hand.mbtiles";
  fs::copy_file(tiles_, hand);
  const std::string hand_bytes = ReadAll(hand);
  ASSERT_NO_FATAL_FAILURE(OpenDesk(CopyingTilemaker(scratch_.Path("tm/tilemaker"), tiles_)));
  Desk& desk = fd_.desk();
  desk.WaitForOsmTiles();
  ASSERT_EQ(Row().tile_status, "current");
  EXPECT_EQ(Provenance().profile, "process-peregrine.lua");

  desk.SetOsmTileFiles(CustomFile(FV_TILEMAKER_PROCESS, "process-custom.lua"), "");
  EXPECT_TRUE(desk.TakeOsmTileFilesChange());
  // Later: nothing happens until a scan.
  EXPECT_EQ(desk.osm_tile_build(), nullptr);
  EXPECT_EQ(Row().tile_status, "current");

  ASSERT_TRUE(desk.RegenerateOsmTiles().ok());
  ASSERT_NE(desk.osm_tile_build(), nullptr) << "the rescan found the set stale";
  desk.WaitForOsmTiles();
  EXPECT_EQ(Row().tile_status, "current");
  EXPECT_EQ(Provenance().profile, "process-custom.lua");
  EXPECT_EQ(Provenance().config, "config-peregrine.json");
  EXPECT_EQ(ReadAll(hand), hand_bytes) << "a hand-built set is never rebuilt";

  // Nothing changed since: Regenerate starts nothing.
  ASSERT_TRUE(desk.RegenerateOsmTiles().ok());
  EXPECT_EQ(desk.osm_tile_build(), nullptr);
}

// A config change does the same, and with "Later" the next Generate Coverage
// finds the stale set and rebuilds it by itself.
TEST_F(OsmTiles, ConfigChangeIsRebuiltByTheNextCoverageScan) {
  ASSERT_NO_FATAL_FAILURE(OpenDesk(CopyingTilemaker(scratch_.Path("tm/tilemaker"), tiles_)));
  Desk& desk = fd_.desk();
  desk.WaitForOsmTiles();
  ASSERT_EQ(Provenance().config, "config-peregrine.json");

  desk.SetOsmTileFiles("", CustomFile(FV_TILEMAKER_CONFIG, "config-custom.json"));
  ASSERT_TRUE(desk.GenerateCoverage().ok());
  desk.WaitForCatalogBuild();
  ASSERT_NE(desk.osm_tile_build(), nullptr) << "the scan found the set stale";
  desk.WaitForOsmTiles();
  EXPECT_EQ(Row().tile_status, "current");
  EXPECT_EQ(Provenance().config, "config-custom.json");
  EXPECT_EQ(Provenance().profile, "process-peregrine.lua");
}

// Regenerate cancels a tile build still running with the old files and
// starts again with the new ones.
TEST_F(OsmTiles, RegenerateReplacesARunningBuild) {
  ASSERT_NO_FATAL_FAILURE(OpenDesk(
      WriteScript(scratch_.Path("tm/tilemaker"), "sleep 1\ncp '" + tiles_ + "' \"$out\"\n")));
  Desk& desk = fd_.desk();
  ASSERT_NE(desk.osm_tile_build(), nullptr);
  desk.SetOsmTileFiles(CustomFile(FV_TILEMAKER_PROCESS, "process-custom.lua"), "");
  ASSERT_TRUE(desk.RegenerateOsmTiles().ok());
  ASSERT_NE(desk.osm_tile_build(), nullptr);
  desk.WaitForOsmTiles();
  EXPECT_EQ(Row().tile_status, "current");
  EXPECT_EQ(Provenance().profile, "process-custom.lua");
}

// The real tilemaker builds with a chosen profile and config and records both.
TEST_F(OsmTiles, RegenerateWithTilemaker) {
  const std::string tm = RealTilemaker();
  if (tm.empty()) GTEST_SKIP() << "needs tilemaker (FV_TILEMAKER or ~/Documents/Source/tilemaker)";
  ASSERT_NO_FATAL_FAILURE(OpenDesk(tm));
  Desk& desk = fd_.desk();
  desk.WaitForOsmTiles();
  ASSERT_EQ(Row().tile_status, "current");
  desk.SetOsmTileFiles(CustomFile(FV_TILEMAKER_PROCESS, "process-custom.lua"),
                       CustomFile(FV_TILEMAKER_CONFIG, "config-custom.json"));
  ASSERT_TRUE(desk.RegenerateOsmTiles().ok());
  ASSERT_NE(desk.osm_tile_build(), nullptr);
  desk.WaitForOsmTiles();
  EXPECT_EQ(fd_.shell().notices.back(), "Built OSM tiles for 1 of 1 set.");
  EXPECT_EQ(Row().tile_status, "current");
  EXPECT_EQ(Provenance().profile, "process-custom.lua");
  EXPECT_EQ(Provenance().config, "config-custom.json");
}

// Through the host: the tile build is flagged so the shell shows it without
// a modal sheet, and Regenerate starts one after a profile change.
TEST_F(OsmTiles, HostFlagsTheTileBuild) {
  HostRef h;
  const std::string defaults = scratch_.Path("pack-builder");
  fs::create_directories(defaults);
  fs::copy_file(FV_TILEMAKER_CONFIG, defaults + "/config-peregrine.json");
  fs::copy_file(FV_TILEMAKER_PROCESS, defaults + "/process-peregrine.lua");
  h->EnablePackBuilder(defaults);
  h->SetPackTilemaker(WriteScript(scratch_.Path("tm/tilemaker"),
                                  "sleep 1\ncp '" + tiles_ + "' \"$out\"\n"));
  h->Resize(400, 300, 1.0, 0.25);
  {
    fv::Catalog c;
    ASSERT_TRUE(c.Open(catalog_).ok());
  }
  ASSERT_EQ(h->OpenCatalog(catalog_), "");
  ASSERT_EQ(h->AddScanRoot(root_), "");
  ASSERT_EQ(h->GenerateCoverage(), "");
  EXPECT_FALSE(h->JobIsOsmTiles()) << "the catalog scan is not a tile build";
  bool flagged = false;
  for (int i = 0; i < 2000 && h->JobActive(); ++i) {
    h->Tick();
    flagged |= h->JobIsOsmTiles();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_FALSE(h->JobActive());
  EXPECT_TRUE(flagged);

  h->SetOsmTileProfile(CustomFile(FV_TILEMAKER_PROCESS, "process-custom.lua"));
  EXPECT_TRUE(h->TakeOsmTileFilesChange());
  ASSERT_EQ(h->RegenerateOsmTiles(), "");
  EXPECT_TRUE(h->JobIsOsmTiles());
  for (int i = 0; i < 2000 && h->JobActive(); ++i) {
    h->Tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_FALSE(h->JobActive());
  EXPECT_EQ(Provenance().profile, "process-custom.lua");
}

}  // namespace

#endif  // _WIN32
