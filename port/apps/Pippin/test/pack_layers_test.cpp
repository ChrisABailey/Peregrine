// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

// pippin::PackLayers: a built pack's feature layers, listed, switched,
// searched and tapped.

#include "PPPackLayers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "fv_pack_build.h"
#include "fv_road_graph.h"
#include "fvkit/app/search.h"
#include "fvkit/canvas/cpu_canvas.h"
#include "fvkit/feature/geopackage.h"
#include "fvkit/overlay/manager.h"
#include "fvkit/settings.h"
#include "pack_test_util.h"

namespace {

namespace fs = std::filesystem;
using fv::pack::test::ScratchDir;
using fv::pack::test::WriteFile;

fv::pack::PackDefaults Defaults() {
  fv::pack::PackDefaults d;
  d.ini_template = FV_PIPPIN_INI_TEMPLATE;
  d.rules = FV_ROUTE_RULES_FILE;
  d.font = FV_PACK_FONT;
  d.font_licence = FV_PACK_FONT_LICENCE;
  return d;
}

/// A one-table GeoPackage named `identifier` with named points inside Kiawah.
void WritePlaces(const std::string& path, const std::string& identifier,
                 const std::vector<std::pair<std::string, fv::GeoPoint>>& places) {
  fs::create_directories(fs::path(path).parent_path());
  std::shared_ptr<fv::GeoPackage> gpkg;
  ASSERT_TRUE(fv::GeoPackage::Create(path, &gpkg).ok());
  fv::FeatureSchema schema;
  schema.geometry_type = fv::GeometryType::kPoint;
  fv::FieldDef name, phone, website, note;
  name.name = "name";
  phone.name = "phone";
  website.name = "website";
  note.name = "note";
  schema.fields = {name, phone, website, note};
  fv::GeoPackageLayerOptions options;
  options.identifier = identifier;
  std::shared_ptr<fv::GeoPackageFeatureLayer> layer;
  ASSERT_TRUE(gpkg->CreateLayer("places", schema, options, &layer).ok());
  for (const auto& [title, at] : places) {
    fv::Feature f{0, fv::Geometry::Point(at),
                  {title, std::string("+1 843 555 0100"), std::string("example.com/cafe"),
                   fv::FieldValue{}}};
    ASSERT_TRUE(layer->Insert(&f).ok());
  }
  ASSERT_TRUE(gpkg->Save().ok());
}

/// Writes a one-road graph to `path`; a pack job must name one.
void WriteTinyGraph(const std::string& path) {
  const std::string osm = path + ".osm";
  WriteFile(osm, R"(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
 <node id="1" lat="32.6000000" lon="-80.1000000"/>
 <node id="2" lat="32.6000000" lon="-80.0900000"/>
 <way id="1"><nd ref="1"/><nd ref="2"/><tag k="highway" v="residential"/></way>
</osm>
)");
  fv::routing::RoadGraph g;
  ASSERT_TRUE(fv::routing::BuildRoadGraph({osm}, {}, &g, nullptr).ok());
  ASSERT_TRUE(g.Save(path).ok());
}

/// Builds a Kiawah pack in `dir/out/k` with `layers`; returns its directory.
std::string BuildWithLayers(const ScratchDir& dir, std::vector<fv::pack::LayerSource> layers) {
  fv::pack::test::MakeMbtiles(dir / "src/region.mbtiles", fv::pack::test::Kiawah(), 10, 11);
  WriteTinyGraph(dir / "src/kiawah.fvroad");
  fv::pack::PackJob job;
  job.graph_sources = {dir / "src/kiawah.fvroad"};
  WriteFile(dir / "src/light.json", R"({"version":8,"layers":[]})");
  job.style_light = dir / "src/light.json";
  job.name = "Kiawah Island";
  job.bounds = fv::pack::test::Kiawah();
  job.tiles_source = dir / "src/region.mbtiles";
  job.layers = std::move(layers);
  fv::pack::PackReport rep;
  const fv::Status st =
      fv::pack::BuildPack(job, Defaults(), dir / "out/k", fv::pack::PackBuildOptions{}, &rep);
  for (const auto& p : rep.problems) ADD_FAILURE() << p;
  EXPECT_TRUE(st.ok()) << st.message;
  return dir / "out/k";
}

/// A Kiawah pack with "Cafes" (on) and "Parks" (hidden at first).
std::string BuildCafesAndParks(const ScratchDir& dir) {
  WritePlaces(dir / "src/cafes.gpkg", "Cafes",
              {{"Blue Heron Cafe", {32.610, -80.050}}, {"Marsh Coffee", {32.620, -80.080}}});
  WritePlaces(dir / "src/parks.gpkg", "Parks", {{"Heron Park", {32.600, -80.100}}});
  return BuildWithLayers(dir, {fv::pack::LayerSource{dir / "src/cafes.gpkg", "", "", true},
                               fv::pack::LayerSource{dir / "src/parks.gpkg", "", "", false}});
}

pippin::PackLayers OpenLayers(const std::string& pack) {
  fv::Settings ini;
  EXPECT_TRUE(ini.Load(pack + "/pippin.ini").ok());
  pippin::PackLayers layers;
  layers.Open(pack, ini);
  return layers;
}

std::vector<std::string> SearchTitles(const pippin::PackLayers& layers, const std::string& text) {
  fv::OverlayManager stack;
  for (const auto& layer : layers.layers()) EXPECT_TRUE(stack.Add(layer).ok());
  fv::app::SearchQuery q;
  q.text = text;
  std::vector<std::string> out;
  for (const auto& r : fv::app::SearchSession(stack).Search(q)) {
    const pippin::PackLayerOverlay* from = layers.Find(r.overlay);
    EXPECT_NE(from, nullptr) << r.title;
    out.push_back(r.title + " | " + (from ? from->Name() : ""));
  }
  std::sort(out.begin(), out.end());
  return out;
}

TEST(PackLayers, ListedFromTheIniInOrderWithNames) {
  ScratchDir dir;
  const pippin::PackLayers layers = OpenLayers(BuildCafesAndParks(dir));
  ASSERT_EQ(layers.layers().size(), 2u);
  EXPECT_EQ(layers.layers()[0]->file(), "layers/cafes.gpkg");
  EXPECT_EQ(layers.layers()[0]->Name(), "Cafes");
  EXPECT_TRUE(layers.layers()[0]->IsVisible());
  EXPECT_EQ(layers.layers()[1]->file(), "layers/parks.gpkg");
  EXPECT_EQ(layers.layers()[1]->Name(), "Parks");
  EXPECT_TRUE(layers.layers()[1]->hidden_by_default());
  EXPECT_FALSE(layers.layers()[1]->IsVisible());
}

TEST(PackLayers, UserChoicesOverrideTheDefaultOnlyWhereMade) {
  ScratchDir dir;
  pippin::PackLayers layers = OpenLayers(BuildCafesAndParks(dir));
  layers.ApplyChoices({"layers/cafes.gpkg"}, {});
  EXPECT_FALSE(layers.layers()[0]->IsVisible());
  EXPECT_FALSE(layers.layers()[1]->IsVisible());  // untouched: still the default
  layers.ApplyChoices({}, {"layers/parks.gpkg"});
  EXPECT_TRUE(layers.layers()[0]->IsVisible());
  EXPECT_TRUE(layers.layers()[1]->IsVisible());
  EXPECT_TRUE(layers.SetVisible("layers/parks.gpkg", false));
  EXPECT_FALSE(layers.layers()[1]->IsVisible());
  EXPECT_FALSE(layers.SetVisible("layers/none.gpkg", true));
}

TEST(PackLayers, AVisibleLayerIsSearchedAndAHiddenOneIsNot) {
  ScratchDir dir;
  pippin::PackLayers layers = OpenLayers(BuildCafesAndParks(dir));
  // "heron" names a cafe (on) and a park (hidden at first).
  EXPECT_EQ(SearchTitles(layers, "heron"),
            std::vector<std::string>{"Blue Heron Cafe | Cafes"});
  layers.SetVisible("layers/parks.gpkg", true);
  EXPECT_EQ(SearchTitles(layers, "heron"),
            (std::vector<std::string>{"Blue Heron Cafe | Cafes", "Heron Park | Parks"}));
  layers.SetVisible("layers/cafes.gpkg", false);
  EXPECT_EQ(SearchTitles(layers, "heron"), std::vector<std::string>{"Heron Park | Parks"});
}

TEST(PackLayers, AMissingOrBrokenLayerFileIsSkipped) {
  ScratchDir dir;
  const std::string pack = BuildCafesAndParks(dir);
  fs::remove(pack + "/layers/cafes.gpkg");
  WriteFile(pack + "/layers/parks.gpkg", "not a geopackage");
  // A third, good file listed after the two bad ones still opens.
  WritePlaces(pack + "/layers/shops.gpkg", "Shops", {{"Island Shop", {32.61, -80.06}}});
  std::string ini = fv::pack::test::ReadFile(pack + "/pippin.ini");
  const std::string files = "layers/cafes.gpkg, layers/parks.gpkg";
  ini.replace(ini.find(files), files.size(), files + ", layers/shops.gpkg");
  WriteFile(pack + "/pippin.ini", ini);

  const pippin::PackLayers layers = OpenLayers(pack);
  ASSERT_EQ(layers.layers().size(), 1u);
  EXPECT_EQ(layers.layers()[0]->Name(), "Shops");
}

TEST(PackLayers, DataWithoutLayersListsNone) {
  ScratchDir dir;
  const pippin::PackLayers layers = OpenLayers(BuildWithLayers(dir, {}));
  EXPECT_TRUE(layers.empty());
}

TEST(PackLayers, ATapOnAVisibleFeatureGivesItsFieldsReadOnly) {
  ScratchDir dir;
  pippin::PackLayers layers = OpenLayers(BuildCafesAndParks(dir));
  fv::MapProjection proj;
  proj.SetSurfaceSize(400, 400);
  proj.SetCenter({32.61, -80.05});
  proj.SetScale(20000.0);
  fv::OverlayManager stack;
  for (const auto& layer : layers.layers()) ASSERT_TRUE(stack.Add(layer).ok());
  fv::CpuCanvas canvas(400, 400);
  ASSERT_TRUE(stack.DrawAll(proj, canvas).ok());

  double x = 0, y = 0;
  ASSERT_TRUE(proj.GeoToSurface({32.610, -80.050}, &x, &y).ok());
  const auto info = layers.FeatureAt(fv::PixelPoint{int(x + 0.5), int(y + 0.5)}, 10.0);
  ASSERT_TRUE(info.has_value());
  EXPECT_EQ(info->layer, "Cafes");
  EXPECT_EQ(info->title, "Blue Heron Cafe");
  EXPECT_NEAR(info->position.lat, 32.610, 1e-9);
  // The null note is left out; phone and website are actionable by name.
  ASSERT_EQ(info->fields.size(), 3u);
  EXPECT_EQ(info->fields[0].name, "name");
  EXPECT_EQ(info->fields[0].action_url, "");
  EXPECT_EQ(info->fields[1].action_url, "tel:+18435550100");
  EXPECT_EQ(info->fields[2].action_url, "https://example.com/cafe");

  // Off the feature, and on it once the layer is hidden: nothing.
  EXPECT_FALSE(layers.FeatureAt(fv::PixelPoint{int(x + 60), int(y + 60)}, 10.0).has_value());
  layers.SetVisible("layers/cafes.gpkg", false);
  EXPECT_FALSE(layers.FeatureAt(fv::PixelPoint{int(x + 0.5), int(y + 0.5)}, 10.0).has_value());
}

}  // namespace
