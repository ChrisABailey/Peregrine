// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// Map ▸ Options: the elevation colour breaks read as PythonView reads them,
// and a page applied through the Desk reaches the settings, the user settings
// and the DTED renderer.

#include "fv_desk_map_options.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "fv_desk_fake.h"
#include "fv_desk_user_settings.h"
#include "fv_desk_vector_map.h"
#include "fvkit/formats/dted_shaded.h"
#include "fvkit/settings.h"
#include "scratch.h"

using fv::app::PropertyValue;
using fv::desk::FormatElevationBands;
using fv::desk::ParseElevationBands;

namespace {

/// Restores FalconView's default breakpoints at scope exit.
struct BandsGuard {
  ~BandsGuard() { fv::SetDtedShadedElevationBands({}); }
};

TEST(ElevationBands, ParseLikePythonView) {
  EXPECT_EQ(ParseElevationBands("2500, 5000,7500"), (std::vector<int>{2500, 5000, 7500}));
  EXPECT_EQ(ParseElevationBands(""), std::vector<int>{});
  // Garbage is skipped; ';' separates too; halves round to even.
  EXPECT_EQ(ParseElevationBands("x, 100; 50.5, 200.5,, 0x10"), (std::vector<int>{50, 100, 200}));
  // Sorted first, then the lowest five kept.
  EXPECT_EQ(ParseElevationBands("6,5,4,3,2,1"), (std::vector<int>{1, 2, 3, 4, 5}));
  EXPECT_EQ(ParseElevationBands(" 300 , 1e3"), (std::vector<int>{300, 1000}));
  EXPECT_EQ(FormatElevationBands({2500, 5000}), "2500,5000");
  EXPECT_EQ(FormatElevationBands({}), "");
}

TEST(MapOptions, MapOptionsLeadsWithTheElevationPage) {
  fv::desk::FakeDesk fake;
  ASSERT_TRUE(fake.desk().commands().IsEnabled("map.options"));
  ASSERT_TRUE(fake.desk().Execute("map.options").ok());
  ASSERT_NE(fake.shell().map_options_shown, nullptr);
  const auto& pages = fake.shell().map_options_shown->pages();
  ASSERT_EQ(pages.size(), 6u);
  EXPECT_EQ(pages[0]->id(), "elevation");
  EXPECT_EQ(pages[0]->title(), "Elevation");
  ASSERT_EQ(pages[0]->sections().size(), 1u);
  EXPECT_EQ(pages[0]->sections()[0].keys, std::vector<std::string>{"elevation_bands_ft"});
}

TEST(MapOptions, TheFieldShowsTheBreaksThatWillBeDrawn) {
  fv::desk::FakeDesk fake;
  fake.settings().Set("dted.elevation_bands_ft", "300, 100");
  auto model = fake.desk().MapOptions();
  fv::desk::OptionsPage* page = model->Page("elevation");
  ASSERT_NE(page, nullptr);
  EXPECT_EQ(page->Field("elevation_bands_ft")->value.s, "100,300");
  ASSERT_TRUE(page->Set("elevation_bands_ft", PropertyValue::String("9; 7, x")).ok());
  EXPECT_EQ(page->Field("elevation_bands_ft")->value.s, "7,9");
  EXPECT_EQ(page->Set("elevation_bands_ft", PropertyValue::Int(3)).code, fv::kInvalidArg);
}

TEST(MapOptions, ApplyReachesSettingsUserSettingsAndTheRenderer) {
  BandsGuard guard;
  fv::desk::FakeDesk fake;
  fv::desk::UserSettings user;
  fake.desk().SetUserSettings(&user);
  auto model = fake.desk().MapOptions();
  ASSERT_TRUE(model->Page("elevation")
                  ->Set("elevation_bands_ft", PropertyValue::String("5000,2500"))
                  .ok());
  const uint64_t gen = fake.desk().MapStyleGeneration();
  const int invalidates = fake.shell().invalidate_calls;
  ASSERT_TRUE(fake.desk().ApplyMapOptions(*model).ok());
  EXPECT_FALSE(model->dirty());
  EXPECT_EQ(fake.settings().GetString("dted.elevation_bands_ft"), "2500,5000");
  EXPECT_EQ(user.Get("dted.elevation_bands_ft"), "2500,5000");
  EXPECT_EQ(fv::DtedShadedElevationBands(), (std::vector<int>{2500, 5000}));
  EXPECT_GT(fake.desk().MapStyleGeneration(), gen);
  EXPECT_GT(fake.shell().invalidate_calls, invalidates);

  // Nothing changed: no new base map.
  const uint64_t after = fake.desk().MapStyleGeneration();
  ASSERT_TRUE(fake.desk().ApplyMapOptions(*model).ok());
  EXPECT_EQ(fake.desk().MapStyleGeneration(), after);
}

TEST(MapOptions, SettingsLoadedPushesTheBreaksIntoTheRenderer) {
  BandsGuard guard;
  fv::desk::FakeDesk fake;
  fake.settings().Set("dted.elevation_bands_ft", "200,100");
  const uint64_t gen = fake.desk().MapStyleGeneration();
  fake.desk().SettingsLoaded();
  EXPECT_EQ(fv::DtedShadedElevationBands(), (std::vector<int>{100, 200}));
  EXPECT_GT(fake.desk().MapStyleGeneration(), gen);
}

TEST(MapOptions, ARegisteredSourceReplacesTheBuiltinForItsGroup) {
  fv::desk::FakeDesk fake;
  fv::desk::MapOptionsSource none;
  none.group_id = "elevation";
  fake.desk().RegisterMapOptions(none);
  EXPECT_EQ(fake.desk().MapOptions()->Page("elevation"), nullptr);
}

}  // namespace

TEST(MapOptions, TheDataPageComesLastAndPointsGeoTransAtItsDirectory) {
  const char* was = std::getenv("MSPCCS_DATA");
  const std::string saved = was != nullptr ? was : "";
  fv::desk::FakeDesk fake;
  auto model = fake.desk().MapOptions();
  ASSERT_FALSE(model->pages().empty());
  fv::desk::OptionsPage* data = model->pages().back().get();
  EXPECT_EQ(data->id(), "data");
  EXPECT_EQ(data->title(), "Data");
  ASSERT_TRUE(data->Set("geotrans.data_dir", fv::app::PropertyValue::Path("/opt/peregrine/geotrans")).ok());
  ASSERT_TRUE(fake.desk().ApplyMapOptions(*model).ok());
  EXPECT_EQ(fake.settings().GetString("geotrans.data_dir"), "/opt/peregrine/geotrans");
  ASSERT_NE(std::getenv("MSPCCS_DATA"), nullptr);
  EXPECT_STREQ(std::getenv("MSPCCS_DATA"), "/opt/peregrine/geotrans");
  // Empty leaves the environment alone.
  fv::desk::SetGeoTransDataDir("");
  EXPECT_STREQ(std::getenv("MSPCCS_DATA"), "/opt/peregrine/geotrans");
#ifdef _WIN32
  _putenv_s("MSPCCS_DATA", saved.c_str());
#else
  if (saved.empty()) unsetenv("MSPCCS_DATA");
  else setenv("MSPCCS_DATA", saved.c_str(), 1);
#endif
}

TEST(MapOptions, TheAppDataDirSuppliesTheDatumTablesTheOsmStyleAndTheRouteRules) {
  namespace fs = std::filesystem;
  const char* was = std::getenv("MSPCCS_DATA");
  const std::string saved = was != nullptr ? was : "";
  const fs::path dir = fs::temp_directory_path() / "fv_app_data_dir_test";
  fs::remove_all(dir);
  fs::create_directories(dir / "geotrans");
  fs::create_directories(dir / "osm-styles");
  std::ofstream(dir / "osm-styles" / "osm-bike-style.json") << "{}";
  fs::create_directories(dir / "pack-builder");
  std::ofstream(dir / "pack-builder" / "bike-weights-city.json") << "{}";

  fv::desk::SetAppDataDir("");
  EXPECT_EQ(fv::desk::DefaultOsmStyle(), "");
  EXPECT_EQ(fv::desk::DefaultRouteRules(), "");
  fv::desk::SetAppDataDir(dir.string());
  EXPECT_EQ(fv::desk::DefaultOsmStyle(), (dir / "osm-styles" / "osm-bike-style.json").string());
  EXPECT_EQ(fv::desk::DefaultRouteRules(),
            (dir / "pack-builder" / "bike-weights-city.json").string());

#ifndef _WIN32
  unsetenv("MSPCCS_DATA");
  fv::desk::SetGeoTransDataDir("");
  ASSERT_NE(std::getenv("MSPCCS_DATA"), nullptr);
  EXPECT_EQ(std::string(std::getenv("MSPCCS_DATA")), (dir / "geotrans").string());
  // A set environment wins over the shipped tables.
  setenv("MSPCCS_DATA", "/elsewhere", 1);
  fv::desk::SetGeoTransDataDir("");
  EXPECT_STREQ(std::getenv("MSPCCS_DATA"), "/elsewhere");
#endif

  // An empty osm.style draws with the shipped sheet; a set one is kept.
  {
    fv::desk::FakeDesk fake;
    fake.desk().SettingsLoaded();
    EXPECT_EQ(fv::desk::CurrentVectorMapConfig().osm_style, fv::desk::DefaultOsmStyle());
    fake.settings().Set("osm.style", "/data/style.json");
    fake.desk().SettingsLoaded();
    EXPECT_EQ(fv::desk::CurrentVectorMapConfig().osm_style, "/data/style.json");
  }

  fv::desk::SetAppDataDir("");
  fv::desk::SetVectorMapConfig(fv::desk::VectorMapConfig());
  fs::remove_all(dir);
#ifdef _WIN32
  _putenv_s("MSPCCS_DATA", saved.c_str());
#else
  if (saved.empty()) unsetenv("MSPCCS_DATA");
  else setenv("MSPCCS_DATA", saved.c_str(), 1);
#endif
}

namespace {

/// A GL style whose only layer is a background of `color`.
std::string BackgroundStyle(const std::string& color) {
  return R"({"version":8,"name":"t","layers":[{"id":"bg","type":"background",)"
         R"("paint":{"background-color":")" + color + R"("}}]})";
}

/// Restores an empty vector configuration at scope exit.
struct VectorConfigGuard {
  ~VectorConfigGuard() { fv::desk::SetVectorMapConfig(fv::desk::VectorMapConfig()); }
};

}  // namespace

TEST(MapOptions, TheOsmPageOffersReloadRightAfterTheStyleSheet) {
  fv::desk::FakeDesk fake;
  auto model = fake.desk().MapOptions();
  fv::desk::OptionsPage* osm = model->Page("osm");
  ASSERT_NE(osm, nullptr);
  ASSERT_GE(osm->fields().size(), 3u);
  EXPECT_EQ(osm->fields()[0].spec.key, "osm.style");
  const fv::desk::OptionsField& reload = osm->fields()[1];
  EXPECT_EQ(reload.spec.key, fv::desk::kOsmReloadStyleKey);
  EXPECT_EQ(reload.spec.type, fv::app::PropertyType::kAction);
  EXPECT_EQ(reload.spec.label, "Reload");
  ASSERT_FALSE(osm->sections().empty());
  const std::vector<std::string>& keys = osm->sections()[0].keys;
  ASSERT_GE(keys.size(), 2u);
  EXPECT_EQ(keys[0], "osm.style");
  EXPECT_EQ(keys[1], fv::desk::kOsmReloadStyleKey);
}

TEST(MapOptions, ReloadRereadsTheStyleOrReportsWhyItCannot) {
  VectorConfigGuard guard;
  fv::desk::test::Scratch dir;
  const std::string style = dir.Path("style.json");
  std::ofstream(style) << BackgroundStyle("#ff0000");
  fv::desk::FakeDesk fake;
  fake.settings().Set("osm.style", style);
  fake.desk().SettingsLoaded();
  auto model = fake.desk().MapOptions();
  fv::desk::OptionsPage* osm = model->Page("osm");
  ASSERT_NE(osm, nullptr);

  const uint64_t gen = fake.desk().MapStyleGeneration();
  const uint64_t style_gen = fv::desk::CurrentVectorMapConfig().osm_style_generation;
  const int invalidates = fake.shell().invalidate_calls;
  ASSERT_TRUE(osm->Set(fv::desk::kOsmReloadStyleKey, PropertyValue::Action()).ok());
  EXPECT_GT(fake.desk().MapStyleGeneration(), gen);
  EXPECT_GT(fv::desk::CurrentVectorMapConfig().osm_style_generation, style_gen);
  EXPECT_GT(fake.shell().invalidate_calls, invalidates);
  EXPECT_EQ(fv::desk::CurrentVectorMapConfig().osm_style, style);
  EXPECT_FALSE(model->dirty());

  // A sheet that no longer parses changes nothing and says why.
  std::ofstream(style) << "{ \"version\": 8, \"layers\": [";
  const uint64_t gen2 = fake.desk().MapStyleGeneration();
  const uint64_t style_gen2 = fv::desk::CurrentVectorMapConfig().osm_style_generation;
  const fv::Status broken = osm->Set(fv::desk::kOsmReloadStyleKey, PropertyValue::Action());
  EXPECT_FALSE(broken.ok());
  EXPECT_NE(broken.message.find("osm.style"), std::string::npos) << broken.message;
  EXPECT_EQ(fake.desk().MapStyleGeneration(), gen2);
  EXPECT_EQ(fv::desk::CurrentVectorMapConfig().osm_style_generation, style_gen2);

  // Restore Defaults and Apply neither run it nor write it.
  ASSERT_TRUE(osm->ResetToDefaults().ok());
  EXPECT_EQ(fake.desk().MapStyleGeneration(), gen2);
  ASSERT_TRUE(fake.desk().ApplyMapOptions(*model).ok());
  EXPECT_FALSE(fake.settings().Has(fv::desk::kOsmReloadStyleKey));
}
