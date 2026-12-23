// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// Tests for the pack builder as a shell sees it through `DeskHost`.

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>

#include "fv_desk_host.h"
#include "pack_test_util.h"

namespace {

namespace fs = std::filesystem;
using fv::desk::DeskHost;
using fv::pack::test::Kiawah;
using fv::pack::test::ScratchDir;
using fv::pack::test::WriteFile;

struct HostRef {
  DeskHost* host = DeskHost::Create();
  ~HostRef() { fv_desk_host_release(host); }
  DeskHost* operator->() { return host; }
};

/** The bundle layout `EnablePackBuilder` reads, staged from the repo copies. */
std::string StageDefaults(const ScratchDir& dir) {
  const std::string d = dir / "pack-builder";
  fs::create_directories(d + "/fonts");
  const auto keep = fs::copy_options::skip_existing;
  fs::copy_file(FV_PIPPIN_INI_TEMPLATE, d + "/pippin.ini", keep);
  fs::copy_file(FV_PIPPIN_INI_SCHEMA, d + "/pippin-ini.schema.json", keep);
  fs::copy_file(FV_ROUTE_RULES_FILE, d + "/bike-weights-city.json", keep);
  fs::copy_file(FV_PACK_FONT, d + "/fonts/DejaVuSans.ttf", keep);
  fs::copy_file(FV_PACK_FONT_LICENCE, d + "/fonts/LICENSE_DEJAVU", keep);
  fs::copy_file(FV_TILEMAKER_CONFIG, d + "/config-peregrine.json", keep);
  fs::copy_file(FV_TILEMAKER_PROCESS, d + "/process-peregrine.lua", keep);
  const std::string styles = dir / "osm-styles";
  fs::create_directories(styles);
  fs::copy_file(FV_PACK_STYLE_LIGHT, styles + "/osm-bike-style.json", keep);
  fs::copy_file(FV_PACK_STYLE_DARK, styles + "/osm-bike-style-dark.json", keep);
  return d;
}

/** Two points inside Kiawah and one outside: an overlay that may be the pack's Points. */
std::string KiawahPointsGeoJson() {
  return R"({"type":"FeatureCollection","features":[
    {"type":"Feature","properties":{"Name":"Beach Access 12"},"geometry":{"type":"Point","coordinates":[-80.1097,32.5957]}},
    {"type":"Feature","properties":{"Name":"Night Heron Park"},"geometry":{"type":"Point","coordinates":[-80.0999,32.6013]}},
    {"type":"Feature","properties":{"Name":"Charleston"},"geometry":{"type":"Point","coordinates":[-79.93,32.78]}}
  ]})";
}

/** Fills a buildable job through the host's fields, with an open overlay as the Points. */
void FillJob(DeskHost* h, const ScratchDir& dir) {
  fv::pack::test::MakeMbtiles(dir / "src/region.mbtiles", Kiawah(), 10, 12);
  WriteFile(dir / "src/roads.osm", R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="32.6000000" lon="-80.1000000"/>
 <node id="2" lat="32.6000000" lon="-80.0900000"/>
 <way id="1"><nd ref="1"/><nd ref="2"/><tag k="highway" v="residential"/></way>
</osm>
)");
  WriteFile(dir / "src/light.json", R"({"version":8,"layers":[]})");
  WriteFile(dir / "src/dark.json", R"({"version":8,"layers":[]})");
  WriteFile(dir / "src/pts.geojson", KiawahPointsGeoJson());
  EXPECT_EQ(h->SetPackField(fv::desk::kPackName, "Kiawah Island"), "");
  EXPECT_EQ(h->SetPackField(fv::desk::kPackTiles, dir / "src/region.mbtiles"), "");
  EXPECT_EQ(h->SetPackField(fv::desk::kPackGraph, dir / "src/roads.osm"), "");
  EXPECT_EQ(h->SetPackField(fv::desk::kPackStyleLight, dir / "src/light.json"), "");
  EXPECT_EQ(h->SetPackField(fv::desk::kPackStyleDark, dir / "src/dark.json"), "");
  const fv::pack::PackBounds k = Kiawah();
  EXPECT_EQ(h->SetPackBounds(k.west, k.south, k.east, k.north), "");
  ASSERT_EQ(h->OpenOverlayFile(dir / "src/pts.geojson"), "");
  (void)h->Tick();
  ASSERT_EQ(h->PackOverlayCount(), 1);
  EXPECT_TRUE(h->SetPackOverlayRole(0, fv::desk::kPackPoints));
}

TEST(HostPackBuilder, ToolIsOfferedOnceTheAppSuppliesDefaults) {
  HostRef h;
  EXPECT_FALSE(h->IsEnabled("tools.pack_builder"));
  ScratchDir dir;
  h->EnablePackBuilder(StageDefaults(dir));
  EXPECT_TRUE(h->IsEnabled("tools.pack_builder"));
  EXPECT_EQ(h->Execute("tools.pack_builder"), "");
  EXPECT_TRUE(h->Tick().pack_builder_requested);
  EXPECT_TRUE(h->TakePackBuilderRequest());
  EXPECT_FALSE(h->TakePackBuilderRequest());
}

// Without an area no station lookup starts, so this needs no network.
TEST(HostPackBuilder, TidesFromNoaaFlagAndStationEditTheJob) {
  HostRef h;
  ScratchDir dir;
  h->EnablePackBuilder(StageDefaults(dir));
  (void)h->Tick();
  EXPECT_FALSE(h->PackTidesNoaa());
  h->SetPackTidesNoaa(true);
  EXPECT_TRUE(h->PackTidesNoaa());
  EXPECT_TRUE(h->Tick().pack_builder_changed);
  h->SetPackTideStation("8667062");
  EXPECT_EQ(h->PackTideStation(), "8667062");
  EXPECT_TRUE(h->PackJobDirty());
  EXPECT_EQ(h->PackTideStationText(), "");
  EXPECT_EQ(h->PackTideStationId(), "");
  EXPECT_EQ(h->PackTideStationName(), "");
  h->SetPackTidesNoaa(false);
  EXPECT_FALSE(h->PackTidesNoaa());
}

TEST(HostPackBuilder, FieldsBoundsAndSourcesEditTheJob) {
  HostRef h;
  ScratchDir dir;
  h->EnablePackBuilder(StageDefaults(dir));
  (void)h->Tick();
  EXPECT_FALSE(h->Tick().pack_builder_changed);
  EXPECT_NE(h->PackProblems(), "");

  FillJob(h.host, dir);
  EXPECT_TRUE(h->Tick().pack_builder_changed);
  EXPECT_FALSE(h->Tick().pack_builder_changed);
  EXPECT_EQ(h->PackProblems(), "");
  EXPECT_EQ(h->PackField(fv::desk::kPackName), "Kiawah Island");
  EXPECT_EQ(h->PackField(fv::desk::kPackMinZoom), "");
  EXPECT_NE(h->SetPackField(fv::desk::kPackMaxZoom, "fifteen"), "");
  EXPECT_EQ(h->SetPackField(fv::desk::kPackMaxZoom, "14"), "");
  EXPECT_EQ(h->PackField(fv::desk::kPackMaxZoom), "14");
  EXPECT_GT(h->PackEstimatedTiles(), 0);

  // An inverted box is put in order; an empty one is refused.
  EXPECT_EQ(h->SetPackBounds(-79.97, 32.67, -80.17, 32.55), "");
  EXPECT_DOUBLE_EQ(h->PackBound(0), -80.17);
  EXPECT_DOUBLE_EQ(h->PackBound(3), 32.67);
  EXPECT_NE(h->SetPackBounds(-80, 32, -80, 33), "");

  ASSERT_EQ(h->PackOverlayCount(), 1);
  fv::desk::HostPackOverlay row = h->PackOverlayAt(0);
  EXPECT_EQ(row.path, dir / "src/pts.geojson");
  EXPECT_EQ(row.role, fv::desk::kPackPoints);
  EXPECT_TRUE(row.open && row.can_layer && row.can_points);
  EXPECT_FALSE(h->SetPackOverlayRole(0, 7));
  EXPECT_TRUE(h->SetPackOverlayRole(0, fv::desk::kPackLayerOff));
  EXPECT_EQ(h->PackOverlayAt(0).role, fv::desk::kPackLayerOff);
  EXPECT_TRUE(h->SetPackOverlayRole(0, fv::desk::kPackNotInPack));
  ASSERT_EQ(h->PackOverlayCount(), 1);  // still open
  EXPECT_EQ(h->PackOverlayAt(0).role, fv::desk::kPackNotInPack);
  EXPECT_EQ(h->PackStylesText(),
            "Light: Peregrine default (osm-bike-style.json) \u00b7 Dark: Peregrine default (osm-bike-style-dark.json)");
  EXPECT_EQ(h->PackRulesAdjustmentText(), "Route weights: as shipped");

  // No catalogued elevation over the area: the box starts off and says why.
  EXPECT_FALSE(h->PackIncludeElevation());
  EXPECT_EQ(h->PackElevationText(), "No elevation over the area");
  EXPECT_EQ(h->PackWarningCount(), 0);
  h->SetPackIncludeElevation(true);
  EXPECT_TRUE(h->PackIncludeElevation());
  ASSERT_EQ(h->PackWarningCount(), 1);
  EXPECT_EQ(h->PackWarningAt(0), "No elevation covers the area; Include elevation in routes has no effect.");
  EXPECT_EQ(h->PackWarningAt(1), "");
  EXPECT_EQ(h->PackProblems(), "");
}

// Empty style and rules fields show and build with the staged defaults.
TEST(HostPackBuilder, EmptyStyleAndRulesFieldsShowTheShippedDefaults) {
  HostRef h;
  ScratchDir dir;
  h->EnablePackBuilder(StageDefaults(dir));
  FillJob(h.host, dir);
  EXPECT_EQ(h->SetPackField(fv::desk::kPackStyleLight, ""), "");
  EXPECT_EQ(h->SetPackField(fv::desk::kPackStyleDark, ""), "");
  EXPECT_EQ(h->PackProblems(), "");
  EXPECT_EQ(h->PackFieldDefault(fv::desk::kPackStyleLight), "Peregrine default (osm-bike-style.json)");
  EXPECT_EQ(h->PackFieldDefault(fv::desk::kPackStyleDark), "Peregrine default (osm-bike-style-dark.json)");
  EXPECT_EQ(h->PackFieldDefault(fv::desk::kPackRules), "Peregrine default (bike-weights-city.json)");
  EXPECT_EQ(h->PackFieldDefault(fv::desk::kPackTides), "");

  ASSERT_EQ(h->StartPackBuild(dir / "out/kiawah", false), "");
  const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (h->PackBuildActive() && std::chrono::steady_clock::now() < give_up) {
    (void)h->Tick();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_TRUE(h->PackBuildSucceeded()) << h->PackBuildSummary();
  EXPECT_EQ(fv::pack::test::ReadFile(dir / "out/kiawah/style.json"),
            fv::pack::test::ReadFile(FV_PACK_STYLE_LIGHT));
  EXPECT_EQ(fv::pack::test::ReadFile(dir / "out/kiawah/style-dark.json"),
            fv::pack::test::ReadFile(FV_PACK_STYLE_DARK));
}

TEST(HostPackBuilder, SettingsPagesEditThePackIni) {
  HostRef h;
  ScratchDir dir;
  h->EnablePackBuilder(StageDefaults(dir));
  FillJob(h.host, dir);
  (void)h->Tick();

  ASSERT_EQ(h->PackSettingsPageCount(), 5);
  EXPECT_EQ(h->PackSettingsPageAt(2).title, "Routing");
  EXPECT_FALSE(h->PackSettingsPageAt(3).available);  // Beach, without beach arcs

  int legs = -1;
  for (int i = 0; i < h->PackSettingCount("routing"); ++i) {
    if (h->PackSettingAt("routing", i).key == "routing.legs") legs = i;
  }
  ASSERT_GE(legs, 0);
  fv::desk::HostPackSetting s = h->PackSettingAt("routing", legs);
  EXPECT_EQ(s.kind, "choice");
  EXPECT_EQ(s.text, "roads");
  EXPECT_EQ(s.choice_values, "roads\nrhumb");
  EXPECT_EQ(s.choice_labels, "Roads\nStraight lines");

  fv::desk::HostPackSetting size = h->PackSettingAt("map", 3);
  EXPECT_EQ(size.key, "movingmap.size_px");
  EXPECT_EQ(size.kind, "int");
  EXPECT_TRUE(size.has_min && size.has_max);
  EXPECT_EQ(size.unit, "px");
  EXPECT_NE(h->SetPackSetting("movingmap.size_px", "99"), "");
  EXPECT_EQ(h->SetPackSetting("movingmap.size_px", "24"), "");
  EXPECT_TRUE(h->Tick().pack_builder_changed);
  EXPECT_TRUE(h->PackSettingAt("map", 3).overridden);
  EXPECT_TRUE(h->PackJobDirty());
  h->ResetPackSetting("movingmap.size_px");
  EXPECT_EQ(h->PackSettingAt("map", 3).text, "20");
  EXPECT_FALSE(h->PackSettingAt("map", 3).overridden);

  h->SetPackBeach(true);
  EXPECT_TRUE(h->PackSettingsPageAt(3).available);
  int passable = -1;
  for (int i = 0; i < h->PackSettingCount("beach"); ++i) {
    if (h->PackSettingAt("beach", i).key == "beach.walk_passable_below_m") passable = i;
  }
  ASSERT_GE(passable, 0);
  EXPECT_FALSE(h->PackSettingAt("beach", passable).set);
  EXPECT_EQ(h->PackSettingAt("beach", passable).placeholder, "1.5");
}

TEST(HostPackBuilder, SavesReopensAndBuildsAPack) {
  ScratchDir dir;
  {
    HostRef h;
    h->EnablePackBuilder(StageDefaults(dir));
    FillJob(h.host, dir);
    EXPECT_TRUE(h->PackJobDirty());
    EXPECT_EQ(h->SavePackJob(dir / "kiawah.ppjob"), "");
    EXPECT_FALSE(h->PackJobDirty());
  }
  HostRef h;
  h->EnablePackBuilder(StageDefaults(dir));
  EXPECT_EQ(h->OpenPackJob(dir / "kiawah.ppjob"), "");
  EXPECT_EQ(h->PackJobPath(), dir / "kiawah.ppjob");
  EXPECT_EQ(h->PackField(fv::desk::kPackName), "Kiawah Island");
  // The overlay is not open in this session: the row keeps its role.
  ASSERT_EQ(h->PackOverlayCount(), 1);
  EXPECT_FALSE(h->PackOverlayAt(0).open);
  EXPECT_EQ(h->PackOverlayAt(0).role, fv::desk::kPackPoints);
  EXPECT_EQ(h->PackOverlayAt(0).label, "pts.geojson");

  EXPECT_EQ(h->PackBuildSummary(), "");
  ASSERT_EQ(h->StartPackBuild(dir / "out/kiawah", true), "");
  EXPECT_NE(h->StartPackBuild(dir / "out/again", false), "");  // one build at a time
  const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (h->PackBuildActive() && std::chrono::steady_clock::now() < give_up) {
    EXPECT_TRUE(h->Tick().pack_builder_changed);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_FALSE(h->PackBuildActive());
  EXPECT_TRUE(h->Tick().pack_builder_changed);  // the tick that sees it finish
  ASSERT_TRUE(h->PackBuildSucceeded()) << h->PackBuildSummary();
  EXPECT_DOUBLE_EQ(h->PackBuildFraction(), 1.0);
  EXPECT_EQ(h->PackBuildOutput(), dir / "out/kiawah");
  EXPECT_TRUE(fs::is_regular_file(dir / "out/kiawah/pack.json"));
  EXPECT_TRUE(fs::is_regular_file(dir / "out/kiawah/fonts/DejaVuSans.ttf"));
  EXPECT_TRUE(fs::is_regular_file(dir / "out/kiawah.pippinpack"));
  EXPECT_NE(h->PackBuildSummary().find("2 points"), std::string::npos) << h->PackBuildSummary();

  // Build and Open: the built pack opens as a session; Close Pippin Pack ends it.
  h->Tick();
  ASSERT_EQ(h->OpenPack(h->PackBuildOutput()), "");
  EXPECT_EQ(h->PackSessionName(), "Kiawah Island");
  EXPECT_TRUE(h->Tick().pack_session_changed);
  EXPECT_FALSE(h->Tick().pack_session_changed);
  EXPECT_EQ(h->Execute("file.close_pack"), "");
  EXPECT_TRUE(h->Tick().pack_session_changed);
  EXPECT_EQ(h->PackSessionName(), "");
  EXPECT_NE(h->OpenPack(dir / "src"), "");
}

#ifndef _WIN32
TEST(HostPackBuilder, TilemakerSettingsLiveInTheUserSettings) {
  ScratchDir dir;
  WriteFile(dir / "peregrine.ini", "");
  setenv("FVW_SETTINGS", (dir / "peregrine.ini").c_str(), 1);
  const std::string user_file = dir / "user-settings.json";
  WriteFile(dir / "tm/tilemaker", "#!/bin/sh\n");
  fs::permissions(dir / "tm/tilemaker", fs::perms::owner_all, fs::perm_options::add);
  {
    HostRef h;
    ASSERT_EQ(h->LoadSettings(user_file), "");
    h->EnablePackBuilder(StageDefaults(dir));
    FillJob(h.host, dir);
    WriteFile(dir / "src/kiawah.osm.pbf", "pbf");
    EXPECT_EQ(h->SetPackField(fv::desk::kPackTiles, dir / "src/kiawah.osm.pbf"), "");
    EXPECT_TRUE(h->PackTilesFromOsm());
    EXPECT_NE(h->PackEstimateText().find("tilemaker"), std::string::npos) << h->PackEstimateText();
    h->SetPackTilemaker(dir / "tm/tilemaker");
    h->SetPackTilemakerDir(dir / "tm");
    EXPECT_EQ(h->PackProblems(), "");
    EXPECT_EQ(h->SaveUserSettings(), "");
  }
  // A new session reads them back from the file.
  HostRef h;
  ASSERT_EQ(h->LoadSettings(user_file), "");
  h->EnablePackBuilder(StageDefaults(dir));
  EXPECT_EQ(h->PackTilemaker(), dir / "tm/tilemaker");
  EXPECT_EQ(h->PackTilemakerDir(), dir / "tm");
  unsetenv("FVW_SETTINGS");
}
#endif  // _WIN32

TEST(HostPackBuilder, OpenPippinPackAsksTheShellForAPack) {
  HostRef h;
  EXPECT_FALSE(h->IsEnabled("file.open_pack"));
  EXPECT_FALSE(h->IsEnabled("file.close_pack"));
  h->EnablePackSession();
  EXPECT_TRUE(h->IsEnabled("file.open_pack"));
  EXPECT_EQ(h->Execute("file.open_pack"), "");
  EXPECT_TRUE(h->Tick().open_pack_requested);
  EXPECT_TRUE(h->TakeOpenPackRequest());
  EXPECT_FALSE(h->TakeOpenPackRequest());
}

TEST(HostPackBuilder, APointerDragDrawsTheAreaWhileEditing) {
  HostRef h;
  ScratchDir dir;
  h->EnablePackBuilder(StageDefaults(dir));
  h->Resize(400, 300, 1.0, 0.25);
  h->GoTo(32.61, -80.07, 200000);
  ASSERT_EQ(h->EditPackArea(true), "");
  EXPECT_TRUE(h->EditingPackArea());
  // The overlay learns the projection when it is first drawn.
  (void)h->Tick();
  h->WaitForRender();
  (void)h->Tick();

  h->PointerDown(150, 100);
  h->PointerDrag(200, 150);
  h->PointerDrag(250, 200);
  h->PointerUp(250, 200);
  ASSERT_TRUE(h->PackBoundsValid());
  // A drag symmetric about the view centre draws a box centred on it.
  EXPECT_NEAR((h->PackBound(0) + h->PackBound(2)) / 2, -80.07, 1e-3);
  EXPECT_NEAR((h->PackBound(1) + h->PackBound(3)) / 2, 32.61, 1e-3);
  EXPECT_LT(h->PackBound(0), h->PackBound(2));

  h->ClosePackBuilder();
  EXPECT_FALSE(h->EditingPackArea());
  // With the editor closed the same drag pans and leaves the area alone.
  const double west = h->PackBound(0);
  h->PointerDown(150, 100);
  h->PointerDrag(250, 200);
  h->PointerUp(250, 200);
  EXPECT_DOUBLE_EQ(h->PackBound(0), west);
}

// A new job takes its sources from the catalog; naming tiles by hand makes it manual.
TEST(HostPackBuilder, SourcesComeFromTheCatalogUntilPickedByHand) {
  HostRef h;
  ScratchDir dir;
  h->EnablePackBuilder(StageDefaults(dir));
  EXPECT_TRUE(h->PackSourcesFromCatalog());
  EXPECT_EQ(h->PackSourcesText(), "");  // no area
  const fv::pack::PackBounds k = Kiawah();
  EXPECT_EQ(h->SetPackBounds(k.west, k.south, k.east, k.north), "");
  EXPECT_EQ(h->PackSourcesText(), "No OpenStreetMap extract (.osm.pbf) is in the map catalog.");
  EXPECT_NE(h->PackProblems().find("No OpenStreetMap extract"), std::string::npos);
  EXPECT_FALSE(h->PackCanBuildTiles());
  EXPECT_NE(h->BuildPackTiles(), "");  // no catalog file

  fv::pack::test::MakeMbtiles(dir / "src/region.mbtiles", Kiawah(), 10, 11);
  EXPECT_EQ(h->SetPackField(fv::desk::kPackTiles, dir / "src/region.mbtiles"), "");
  EXPECT_FALSE(h->PackSourcesFromCatalog());
  EXPECT_EQ(h->PackSourcesText(), "");
  EXPECT_EQ(h->PackField(fv::desk::kPackTiles), dir / "src/region.mbtiles");
  EXPECT_EQ(h->PackProblems().find("No OpenStreetMap extract"), std::string::npos);

  h->SetPackSourcesFromCatalog(true);
  EXPECT_TRUE(h->PackSourcesFromCatalog());
  EXPECT_EQ(h->PackField(fv::desk::kPackTiles), "");
}

}  // namespace
