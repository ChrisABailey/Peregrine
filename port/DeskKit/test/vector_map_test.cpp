// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// The vector base map: DNC, ENC and OSM drawn by BaseMapRenderer from a
// catalog over testdata (skipped without it), the configuration errors that
// name their settings key, and the Map ▸ Options pages that set it.

#include "fv_desk_vector_map.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "fv_desk_base_map.h"
#include "fv_desk_fake.h"
#include "fv_desk_map_options.h"
#include "fv_enc_format.h"
#include "fv_osm_format.h"
#include "fv_osm_provenance.h"
#include "fv_desk_vector_map.h"
#include "fvkit/canvas/cpu_canvas.h"
#include "fvkit/catalog/catalog.h"
#include "fvkit/formats/registry.h"
#include "fvkit/vector/mariner.h"
#include "fvkit/tools/png_write.h"
#include "scratch.h"

using fv::app::PropertyValue;
using fv::desk::BaseMapRenderer;
using fv::desk::VectorMapConfig;
using fv::desk::test::Scratch;

namespace {

std::string TestData(const std::string& rel) {
  const char* root = std::getenv("FVW_TESTDATA_DIR");
  if (root == nullptr) return std::string();
  const std::string p = std::string(root) + "/" + rel;
  return std::filesystem::exists(p) ? p : std::string();
}

/// Restores an empty vector configuration at scope exit.
struct ConfigGuard {
  ~ConfigGuard() { fv::desk::SetVectorMapConfig(VectorMapConfig()); }
};

/// A catalog of `dir` scanned as `format`, and a view of one of its series.
struct VectorFixture {
  Scratch scratch;
  std::shared_ptr<fv::Catalog> catalog;
  fv::view::LadderProduct product;
  fv::GeoRect bounds;

  /// Catalogs `dir`; picks `series_key`, or the format's largest-scale
  /// series when it is empty.
  void Load(const std::string& dir, const std::string& format, const std::string& series_key) {
    fv::ClearFormatRegistryForTest();
    fv::RegisterBuiltinFormats();
    fv::RegisterEncFormat();
    fv::RegisterOsmFormat();
    catalog = std::make_shared<fv::Catalog>();
    ASSERT_TRUE(catalog->Open(scratch.Path("catalog.sqlite")).ok());
    int64_t src = 0;
    int added = 0;
    ASSERT_TRUE(catalog->AddDataSource(dir, format, 0, &src).ok());
    ASSERT_TRUE(catalog->Scan(src, &added).ok());
    ASSERT_GT(added, 0);
    std::vector<fv::SeriesRow> series;
    ASSERT_TRUE(catalog->Series(&series).ok());
    const fv::SeriesRow* pick = nullptr;
    for (const fv::SeriesRow& s : series) {
      if (s.format != format) continue;
      if (!series_key.empty() ? s.series_key == series_key
                              : pick == nullptr || (s.scale_denom > 0 && s.scale_denom < pick->scale_denom))
        pick = &s;
    }
    ASSERT_NE(pick, nullptr) << series_key;
    product.series_id = pick->id;
    product.format = pick->format;
    product.series_key = pick->series_key;
    product.scale_denom = pick->scale_denom > 0 ? pick->scale_denom : 50000;
    std::vector<fv::CoverageRow> rows;
    ASSERT_TRUE(catalog->SelectByGeoRect(fv::GeoRect::World(), &rows, pick->id).ok());
    ASSERT_FALSE(rows.empty());
    bounds = rows.front().bounds;
  }

  fv::view::Viewport ViewAt(const fv::GeoPoint& center, double scale) const {
    return fv::view::Viewport::Make(center, scale).WithSurface(200, 150, 2.0, 0.25);
  }

  fv::GeoPoint Middle() const {
    return {(bounds.ll.lat + bounds.ur.lat) / 2, (bounds.ll.lon + bounds.ur.lon) / 2};
  }

  ~VectorFixture() { fv::ClearFormatRegistryForTest(); }
};

/// Pixels that differ from the top-left one, which is the ground colour
/// wherever nothing was drawn there.
int Inked(const fv::CpuCanvas& c) {
  if (const char* d = std::getenv("FV_DEBUG_PNG_DIR"))
    fv::WritePng(c.Buffer(), std::string(d) + "/" +
                                 ::testing::UnitTest::GetInstance()->current_test_info()->name() + ".png");
  const fv::PixelBuffer& b = c.Buffer();
  const unsigned char* px = b.Data();
  const size_t size = static_cast<size_t>(b.Width()) * b.Height() * 4;
  int n = 0;
  for (size_t i = 0; i < size; i += 4)
    n += px[i] != px[0] || px[i + 1] != px[1] || px[i + 2] != px[2];
  return n;
}

TEST(MarinerText, ParsesDepthsAndSwitches) {
  std::optional<double> d;
  EXPECT_TRUE(fv::desk::ParseMarinerDepth(" 12.5 ", &d));
  EXPECT_EQ(d, 12.5);
  EXPECT_TRUE(fv::desk::ParseMarinerDepth("", &d));
  EXPECT_FALSE(d.has_value());
  EXPECT_FALSE(fv::desk::ParseMarinerDepth("-1", &d));
  EXPECT_FALSE(fv::desk::ParseMarinerDepth("10m", &d));
  std::optional<bool> b;
  EXPECT_TRUE(fv::desk::ParseMarinerFlag("On", &b));
  EXPECT_EQ(b, true);
  EXPECT_TRUE(fv::desk::ParseMarinerFlag("0", &b));
  EXPECT_EQ(b, false);
  EXPECT_TRUE(fv::desk::ParseMarinerFlag(" ", &b));
  EXPECT_FALSE(b.has_value());
  EXPECT_FALSE(fv::desk::ParseMarinerFlag("maybe", &b));
}

TEST(MarinerText, UnsetKeysKeepTheProductDefault) {
  fv::desk::MarinerOverrides o;
  o.safety_contour = 12;
  o.two_shades = true;
  fv::MarinerSettings m;
  m.shallow_contour = 3;
  o.ApplyTo(&m);
  EXPECT_EQ(m.safety_contour, 12);
  EXPECT_EQ(m.shallow_contour, 3);
  EXPECT_TRUE(m.two_shades);
  EXPECT_FALSE(m.shallow_pattern);
}

TEST(VectorMapOptions, SettingsLoadReachesTheConfig) {
  ConfigGuard guard;
  fv::desk::FakeDesk fake;
  fake.settings().Set("geosym.data_dir", "/data/geosym");
  fake.settings().Set("geosym.contrast", "250");
  fake.settings().Set("enc.data_dir", "/data/enc");
  fake.settings().Set("enc.show_meta_objects", "true");
  fake.settings().Set("mariner.safety_contour", "8");
  fake.settings().Set("mariner.shallow_pattern", "off");
  fake.settings().Set("osm.style", "/data/style.json");
  fake.desk().SettingsLoaded();
  const VectorMapConfig c = fv::desk::CurrentVectorMapConfig();
  EXPECT_EQ(c.geosym_dir, "/data/geosym");
  EXPECT_EQ(c.geosym_contrast, 100);  // clamped
  EXPECT_EQ(c.enc_dir, "/data/enc");
  EXPECT_TRUE(c.enc_show_meta);
  EXPECT_EQ(c.mariner.safety_contour, 8.0);
  EXPECT_FALSE(c.mariner.deep_contour.has_value());
  EXPECT_EQ(c.mariner.shallow_pattern, false);
  EXPECT_EQ(c.osm_style, "/data/style.json");
}

TEST(VectorMapOptions, PagesFollowTheGroupTableAndRejectBadDepths) {
  ConfigGuard guard;
  fv::desk::FakeDesk fake;
  auto model = fake.desk().MapOptions();
  std::vector<std::string> ids;
  for (const auto& p : model->pages()) ids.push_back(p->id());
  EXPECT_EQ(ids, (std::vector<std::string>{"elevation", "osm", "enc", "dnc", "magnifier", "data"}));
  fv::desk::OptionsPage* enc = model->Page("enc");
  ASSERT_NE(enc, nullptr);
  EXPECT_EQ(enc->Set("mariner.safety_contour", PropertyValue::String("deep")).code,
            fv::kInvalidArg);
  ASSERT_TRUE(enc->Set("mariner.safety_contour", PropertyValue::String("15")).ok());
  ASSERT_TRUE(fake.desk().ApplyMapOptions(*model).ok());
  EXPECT_EQ(fake.settings().GetString("mariner.safety_contour"), "15");
  EXPECT_EQ(fv::desk::CurrentVectorMapConfig().mariner.safety_contour, 15.0);
}

TEST(VectorBaseMap, MissingAssetsNameTheirSettingsKey) {
  const std::string dir = TestData("vpf/dnc17");
  if (dir.empty()) GTEST_SKIP() << "no testdata/vpf/dnc17";
  ConfigGuard guard;
  VectorFixture f;
  ASSERT_NO_FATAL_FAILURE(f.Load(dir, "vpf", "h1707300"));
  BaseMapRenderer r;
  r.SetCatalog(f.catalog);
  const auto v = f.ViewAt(f.Middle(), 50000);
  fv::CpuCanvas canvas(v.PixelWidth(), v.PixelHeight());
  const fv::Status s = r.Render(v, f.product, canvas);
  EXPECT_FALSE(s.ok());
  EXPECT_NE(s.message.find("geosym.data_dir"), std::string::npos) << s.message;
}

TEST(VectorBaseMap, DrawsDncThroughGeoSym) {
  const std::string dir = TestData("vpf/dnc17");
  const std::string geosym = TestData("GeoSymbol");
  if (dir.empty() || geosym.empty()) GTEST_SKIP() << "no testdata/vpf/dnc17 or GeoSymbol";
  ConfigGuard guard;
  VectorMapConfig c;
  c.geosym_dir = std::filesystem::path(geosym).parent_path().string();
  fv::desk::SetVectorMapConfig(c);
  VectorFixture f;
  ASSERT_NO_FATAL_FAILURE(f.Load(dir, "vpf", "h1707300"));
  EXPECT_TRUE(BaseMapRenderer::CanDraw("vpf"));
  BaseMapRenderer r;
  r.SetCatalog(f.catalog);
  // Monomoy and the Cape Cod shore, the GeoSym golden's view.
  const auto v = f.ViewAt({41.70, -69.90}, 300000);
  fv::CpuCanvas canvas(v.PixelWidth(), v.PixelHeight());
  const fv::Status s = r.Render(v, f.product, canvas);
  ASSERT_TRUE(s.ok()) << s.message;
  EXPECT_GT(Inked(canvas), v.PixelWidth() * v.PixelHeight() / 20);
}

TEST(VectorBaseMap, DrawsAnEncBandThroughS52) {
  const std::string dir = TestData("enc");
  if (dir.empty()) GTEST_SKIP() << "no testdata/enc";
  ConfigGuard guard;
  VectorMapConfig c;
  c.enc_dir = dir;
  fv::desk::SetVectorMapConfig(c);
  VectorFixture f;
  ASSERT_NO_FATAL_FAILURE(f.Load(dir, "enc", ""));
  BaseMapRenderer r;
  r.SetCatalog(f.catalog);
  // Charleston harbour, in the harbour band.
  const auto v = f.ViewAt({32.765, -79.91}, 40000);
  fv::CpuCanvas canvas(v.PixelWidth(), v.PixelHeight());
  const fv::Status s = r.Render(v, f.product, canvas);
  ASSERT_TRUE(s.ok()) << s.message;
  EXPECT_GT(Inked(canvas), v.PixelWidth() * v.PixelHeight() / 20);
}

// A larger symbol scale redraws the same chart with its symbology bigger.
TEST(VectorBaseMap, SymbolScaleRedrawsTheSymbology) {
  const std::string dir = TestData("enc");
  if (dir.empty()) GTEST_SKIP() << "no testdata/enc";
  ConfigGuard guard;
  VectorMapConfig c;
  c.enc_dir = dir;
  fv::desk::SetVectorMapConfig(c);
  VectorFixture f;
  ASSERT_NO_FATAL_FAILURE(f.Load(dir, "enc", ""));
  BaseMapRenderer r;
  r.SetCatalog(f.catalog);
  const auto v = f.ViewAt({32.765, -79.91}, 40000);
  fv::CpuCanvas plain(v.PixelWidth(), v.PixelHeight());
  ASSERT_TRUE(r.Render(v, f.product, plain).ok());
  r.SetSymbolScale(2.0);
  fv::CpuCanvas large(v.PixelWidth(), v.PixelHeight());
  ASSERT_TRUE(r.Render(v, f.product, large).ok());
  const unsigned char* a = plain.Buffer().Data();
  const unsigned char* b = large.Buffer().Data();
  const size_t size = static_cast<size_t>(v.PixelWidth()) * v.PixelHeight() * 4;
  int changed = 0;
  for (size_t i = 0; i < size; i += 4) changed += std::memcmp(a + i, b + i, 4) != 0;
  EXPECT_GT(changed, v.PixelWidth() * v.PixelHeight() / 100);
  // Back to 1 draws the original pixels again.
  r.SetSymbolScale(1.0);
  fv::CpuCanvas again(v.PixelWidth(), v.PixelHeight());
  ASSERT_TRUE(r.Render(v, f.product, again).ok());
  EXPECT_EQ(std::memcmp(a, again.Buffer().Data(), size), 0);
}

/// Mean absolute channel difference between `one` and `two` box-shrunk by 2.
double ShrunkDifference(const fv::CpuCanvas& one, const fv::CpuCanvas& two) {
  const fv::PixelBuffer& a = one.Buffer();
  const fv::PixelBuffer& b = two.Buffer();
  const int w = a.Width(), h = a.Height();
  double sum = 0;
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x) {
      for (int c = 0; c < 3; ++c) {
        double box = 0;
        for (int dy = 0; dy < 2; ++dy)
          for (int dx = 0; dx < 2; ++dx)
            box += b.Data()[((2 * y + dy) * b.Width() + 2 * x + dx) * 4 + c];
        sum += std::fabs(box / 4 - a.Data()[(y * w + x) * 4 + c]);
      }
    }
  }
  return sum / (w * h * 3.0);
}

// On a 2x display a chart draws the 1x picture at twice the pixels: symbols
// and labels grow with the line widths rather than staying at 1x size.
TEST(VectorBaseMap, AnEncChartKeepsItsProportionsOnA2xDisplay) {
  const std::string dir = TestData("enc");
  if (dir.empty()) GTEST_SKIP() << "no testdata/enc";
  ConfigGuard guard;
  VectorMapConfig c;
  c.enc_dir = dir;
  fv::desk::SetVectorMapConfig(c);
  VectorFixture f;
  ASSERT_NO_FATAL_FAILURE(f.Load(dir, "enc", ""));
  BaseMapRenderer r;
  r.SetCatalog(f.catalog);
  const auto at = fv::view::Viewport::Make({32.765, -79.91}, 40000);
  const auto v1 = at.WithSurface(200, 150, 1.0, 0.25);
  const auto v2 = at.WithSurface(200, 150, 2.0, 0.25);
  fv::CpuCanvas one(v1.PixelWidth(), v1.PixelHeight());
  fv::CpuCanvas two(v2.PixelWidth(), v2.PixelHeight());
  ASSERT_TRUE(r.Render(v1, f.product, one).ok());
  ASSERT_TRUE(r.Render(v2, f.product, two).ok());
  // 2.9 with the symbols left at 1x size.
  EXPECT_LT(ShrunkDifference(one, two), 2.2);
}

// The same for DNC, whose GeoSym line widths take the symbol scale and the
// DPI both.
TEST(VectorBaseMap, ADncChartKeepsItsProportionsOnA2xDisplay) {
  const std::string dir = TestData("vpf/dnc17");
  const std::string geosym = TestData("GeoSymbol");
  if (dir.empty() || geosym.empty()) GTEST_SKIP() << "no testdata/vpf/dnc17 or GeoSymbol";
  ConfigGuard guard;
  VectorMapConfig c;
  c.geosym_dir = std::filesystem::path(geosym).parent_path().string();
  fv::desk::SetVectorMapConfig(c);
  VectorFixture f;
  ASSERT_NO_FATAL_FAILURE(f.Load(dir, "vpf", "h1707300"));
  BaseMapRenderer r;
  r.SetCatalog(f.catalog);
  const auto at = fv::view::Viewport::Make({41.70, -69.90}, 300000);
  const auto v1 = at.WithSurface(200, 150, 1.0, 0.25);
  const auto v2 = at.WithSurface(200, 150, 2.0, 0.25);
  fv::CpuCanvas one(v1.PixelWidth(), v1.PixelHeight());
  fv::CpuCanvas two(v2.PixelWidth(), v2.PixelHeight());
  ASSERT_TRUE(r.Render(v1, f.product, one).ok());
  ASSERT_TRUE(r.Render(v2, f.product, two).ok());
  // 32.6 with the symbols left at 1x size; what remains is thin lines held
  // at one pixel at 1x.
  EXPECT_LT(ShrunkDifference(one, two), 20.0);
}

TEST(VectorBaseMap, DrawsOsmWithItsStyleSheet) {
  const std::string file = TestData("OSM/kiawah.mbtiles");
  if (file.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.mbtiles";
  ConfigGuard guard;
  VectorMapConfig c;
  c.osm_style = FV_OSM_STYLE_JSON;
  fv::desk::SetVectorMapConfig(c);
  VectorFixture f;
  ASSERT_NO_FATAL_FAILURE(f.Load(file, "osm", ""));
  BaseMapRenderer r;
  r.SetCatalog(f.catalog);
  const auto v = f.ViewAt(f.Middle(), 25000);
  fv::CpuCanvas canvas(v.PixelWidth(), v.PixelHeight());
  const fv::Status s = r.Render(v, f.product, canvas);
  ASSERT_TRUE(s.ok()) << s.message;
  EXPECT_GT(Inked(canvas), v.PixelWidth() * v.PixelHeight() / 20);
}

TEST(VectorBaseMap, HoverNamesWhatTheLastRenderDrew) {
  const std::string file = TestData("OSM/kiawah.mbtiles");
  if (file.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.mbtiles";
  ConfigGuard guard;
  VectorMapConfig c;
  c.osm_style = FV_OSM_STYLE_JSON;
  fv::desk::SetVectorMapConfig(c);
  VectorFixture f;
  ASSERT_NO_FATAL_FAILURE(f.Load(file, "osm", ""));
  BaseMapRenderer r;
  r.SetCatalog(f.catalog);
  EXPECT_TRUE(r.HintAt(fv::PixelPoint{10, 10}).empty());  // nothing drawn yet
  // Large enough for labels: OpenMapTiles names live on the label features.
  const auto v = fv::view::Viewport::Make(f.Middle(), 12000).WithSurface(600, 400, 2.0, 0.25);
  fv::CpuCanvas canvas(v.PixelWidth(), v.PixelHeight());
  ASSERT_TRUE(r.Render(v, f.product, canvas).ok());
  int named = 0, described = 0;
  for (int y = 0; y < v.PixelHeight(); y += 4) {
    for (int x = 0; x < v.PixelWidth(); x += 4) {
      const fv::app::HintText h = r.HintAt(fv::PixelPoint{x, y});
      described += !h.status.empty();
      if (h.tool_tip.empty()) continue;
      ++named;
      // A named hit's status line leads with the name.
      EXPECT_EQ(h.status.rfind(h.tool_tip, 0), 0u) << h.status;
    }
  }
  EXPECT_GT(named, 0);
  EXPECT_GE(described, named);
}

// Map Info lists the whole stack under a point, topmost first, with every tag
// the tile carries; somewhere on Kiawah a feature sits on top of another.
TEST(VectorBaseMap, FeaturesAtListsTheStackWithItsTags) {
  const std::string file = TestData("OSM/kiawah.mbtiles");
  if (file.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.mbtiles";
  ConfigGuard guard;
  VectorMapConfig c;
  c.osm_style = FV_OSM_STYLE_JSON;
  fv::desk::SetVectorMapConfig(c);
  VectorFixture f;
  ASSERT_NO_FATAL_FAILURE(f.Load(file, "osm", ""));
  BaseMapRenderer r;
  r.SetCatalog(f.catalog);
  EXPECT_TRUE(r.FeaturesAt(fv::PixelPoint{10, 10}, 8, 40).empty());  // nothing drawn yet
  const auto v = fv::view::Viewport::Make(f.Middle(), 12000).WithSurface(600, 400, 2.0, 0.25);
  fv::CpuCanvas canvas(v.PixelWidth(), v.PixelHeight());
  ASSERT_TRUE(r.Render(v, f.product, canvas).ok());
  size_t deepest = 0;
  bool tagged = false;
  for (int y = 0; y < v.PixelHeight(); y += 8) {
    for (int x = 0; x < v.PixelWidth(); x += 8) {
      const auto stack = r.FeaturesAt(fv::PixelPoint{x, y}, 8, 3);
      EXPECT_LE(stack.size(), 3u);
      deepest = std::max(deepest, stack.size());
      for (const fv::FeatureDescription& d : stack) {
        EXPECT_FALSE(d.layer_name.empty());
        EXPECT_FALSE(d.source_note.empty());
        tagged = tagged || !d.attributes.empty();
      }
    }
  }
  EXPECT_GE(deepest, 2u);
  EXPECT_TRUE(tagged);
}

/// The colour at the canvas's top-left pixel, where a background-only style shows.
fv::FvColor Corner(const fv::CpuCanvas& c) {
  const unsigned char* px = c.Buffer().Data();
  return fv::FvColor{px[0], px[1], px[2], px[3]};
}

/// Writes a GL style whose only layer is a background of `color`.
void WriteBackgroundStyle(const std::string& path, const std::string& color) {
  std::ofstream(path) << R"({"version":8,"name":"t","layers":[{"id":"bg","type":"background",)"
                         R"("paint":{"background-color":")"
                      << color << R"("}}]})";
}

// The style is read once: a sheet rewritten on disk draws only after
// ReloadOsmStyle, and one that no longer parses leaves the last good one drawn.
TEST(VectorBaseMap, AnOsmStyleRewrittenOnDiskDrawsAfterReload) {
  const std::string file = TestData("OSM/kiawah.mbtiles");
  if (file.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.mbtiles";
  ConfigGuard guard;
  VectorFixture f;
  const std::string style = f.scratch.Path("style.json");
  WriteBackgroundStyle(style, "#ff0000");
  VectorMapConfig c;
  c.osm_style = style;
  fv::desk::SetVectorMapConfig(c);
  ASSERT_NO_FATAL_FAILURE(f.Load(file, "osm", ""));
  BaseMapRenderer r;
  r.SetCatalog(f.catalog);
  const auto v = f.ViewAt(f.Middle(), 25000);
  auto draw = [&]() {
    fv::CpuCanvas canvas(v.PixelWidth(), v.PixelHeight());
    const fv::Status s = r.Render(v, f.product, canvas);
    EXPECT_TRUE(s.ok()) << s.message;
    return Corner(canvas);
  };
  EXPECT_EQ(draw().r, 255);

  // Rewritten, and the renderer reset as any map option change does: still red.
  WriteBackgroundStyle(style, "#0000ff");
  r.SetCatalog(f.catalog);
  fv::FvColor px = draw();
  EXPECT_EQ(px.r, 255);
  EXPECT_EQ(px.b, 0);

  ASSERT_TRUE(fv::desk::ReloadOsmStyle().ok());
  r.SetCatalog(f.catalog);
  px = draw();
  EXPECT_EQ(px.r, 0);
  EXPECT_EQ(px.b, 255);

  // Broken: Reload refuses, and a reset at a newer generation still draws blue.
  std::ofstream(style) << "{\"version\":8,\"layers\":[";
  const fv::Status broken = fv::desk::ReloadOsmStyle();
  EXPECT_FALSE(broken.ok());
  EXPECT_NE(broken.message.find(style), std::string::npos) << broken.message;
  VectorMapConfig raced = fv::desk::CurrentVectorMapConfig();
  ++raced.osm_style_generation;
  fv::desk::SetVectorMapConfig(raced);
  r.SetCatalog(f.catalog);
  px = draw();
  EXPECT_EQ(px.r, 0);
  EXPECT_EQ(px.b, 255);
}

// A pbf whose tiles are not built has a catalog row but nothing to open; once
// derived tiles with provenance sit beside it, the same series draws them.
TEST(VectorBaseMap, AnOsmRowWithMissingTilesIsNotDrawn) {
  const std::string pbf = TestData("OSM/kiawah.osm.pbf");
  const std::string tiles = TestData("OSM/kiawah.mbtiles");
  if (pbf.empty() || tiles.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.{osm.pbf,mbtiles}";
  ConfigGuard guard;
  VectorMapConfig c;
  c.osm_style = FV_OSM_STYLE_JSON;
  fv::desk::SetVectorMapConfig(c);
  VectorFixture f;
  const std::string dir = f.scratch.Path("osm");
  std::filesystem::create_directories(dir);
  const std::string local_pbf = dir + "/kiawah.osm.pbf";
  std::filesystem::copy_file(pbf, local_pbf);

  ASSERT_NO_FATAL_FAILURE(f.Load(dir, "osm", "kiawah"));
  std::shared_ptr<fv::IVectorSource> source;
  EXPECT_EQ(fv::desk::OpenVectorProductSource(*f.catalog, f.product, "", &source).code, fv::kNotFound);
  BaseMapRenderer r;
  r.SetCatalog(f.catalog);
  const auto v = f.ViewAt(f.Middle(), 25000);
  fv::CpuCanvas blank(v.PixelWidth(), v.PixelHeight());
  EXPECT_FALSE(r.Render(v, f.product, blank).ok());

  const std::string local_tiles = dir + "/kiawah.mbtiles";
  std::filesystem::copy_file(tiles, local_tiles);
  fv::TileProvenance prov;
  ASSERT_TRUE(fv::MakeTileProvenance(local_pbf, "process-peregrine.lua", "", &prov).ok());
  ASSERT_TRUE(fv::WriteTileProvenance(local_tiles, prov).ok());
  ASSERT_NO_FATAL_FAILURE(f.Load(dir, "osm", "kiawah"));
  ASSERT_TRUE(fv::desk::OpenVectorProductSource(*f.catalog, f.product, "", &source).ok());
  BaseMapRenderer drawn;
  drawn.SetCatalog(f.catalog);
  fv::CpuCanvas canvas(v.PixelWidth(), v.PixelHeight());
  const fv::Status s = drawn.Render(v, f.product, canvas);
  ASSERT_TRUE(s.ok()) << s.message;
  EXPECT_GT(Inked(canvas), 0);
}

}  // namespace

TEST(TileZoomText, ShowsTheTileLevelOnlyWhenOverzoomed) {
  EXPECT_EQ(fv::desk::FormatTileZoom({13.6, 14}), "z13.6");
  EXPECT_EQ(fv::desk::FormatTileZoom({16.24, 14}), "z16.2 (tiles z14)");
}

TEST(VectorBaseMap, AnOsmRenderReportsItsTileZoom) {
  const std::string file = TestData("OSM/kiawah.mbtiles");
  if (file.empty()) GTEST_SKIP() << "no testdata/OSM/kiawah.mbtiles";
  ConfigGuard guard;
  VectorMapConfig c;
  c.osm_style = FV_OSM_STYLE_JSON;
  fv::desk::SetVectorMapConfig(c);
  VectorFixture f;
  ASSERT_NO_FATAL_FAILURE(f.Load(file, "osm", ""));
  BaseMapRenderer r;
  r.SetCatalog(f.catalog);
  EXPECT_FALSE(r.LastTileZoom().has_value());
  const auto coarse = f.ViewAt(f.Middle(), 50000);
  fv::CpuCanvas a(coarse.PixelWidth(), coarse.PixelHeight());
  ASSERT_TRUE(r.Render(coarse, f.product, a).ok());
  ASSERT_TRUE(r.LastTileZoom().has_value());
  const fv::desk::TileZoom z1 = *r.LastTileZoom();
  // Far past the pyramid's maxzoom the style keeps zooming and the tiles stop.
  const auto fine = f.ViewAt(f.Middle(), 500);
  fv::CpuCanvas b(fine.PixelWidth(), fine.PixelHeight());
  ASSERT_TRUE(r.Render(fine, f.product, b).ok());
  const fv::desk::TileZoom z2 = *r.LastTileZoom();
  EXPECT_GT(z2.style, z1.style + 5);
  EXPECT_LE(z2.tiles, 14);
  EXPECT_GT(z2.style, z2.tiles + 1);
}
