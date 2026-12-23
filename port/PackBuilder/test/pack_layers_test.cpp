// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_layers.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <map>

#include "fvkit/feature/geojson.h"
#include "fvkit/feature/geopackage.h"
#include "fvkit/feature/style.h"
#include "fvkit/settings.h"
#include "pack_test_util.h"

namespace fv {
namespace pack {
namespace {

namespace fs = std::filesystem;
using test::Box;
using test::Kiawah;
using test::ScratchDir;
using test::WriteFile;

/** A non-default style, so a carried style cannot be mistaken for the default. */
std::string CustomStyle() {
  FeatureStyle style;
  style.symbol.marker = FeatureMarker::kSquare;
  style.symbol.marker_size_px = 14.0;
  style.symbol.marker_fill = FvColor{10, 120, 200, 255};
  std::string json;
  EXPECT_TRUE(WriteFeatureStyleJson(style, &json).ok());
  return json;
}

std::string DefaultStyle() {
  std::string json;
  EXPECT_TRUE(WriteFeatureStyleJson(FeatureStyle{}, &json).ok());
  return json;
}

/** Opens a pack layer file and returns its one table's layer, info and style. */
void OpenOutput(const std::string& path, GeoPackageLayerInfo* info,
                std::vector<Feature>* features, FeatureSchema* schema, std::string* style) {
  std::shared_ptr<GeoPackage> gpkg;
  ASSERT_TRUE(GeoPackage::Open(path, false, &gpkg).ok()) << path;
  std::vector<GeoPackageLayerInfo> infos;
  ASSERT_TRUE(gpkg->Layers(&infos).ok());
  ASSERT_EQ(infos.size(), 1u);
  *info = infos[0];
  std::shared_ptr<GeoPackageFeatureLayer> layer;
  ASSERT_TRUE(gpkg->OpenLayer(info->table, &layer).ok());
  ASSERT_TRUE(layer->All(features).ok());
  *schema = layer->Schema();
  ASSERT_TRUE(gpkg->ReadLayerStyle(info->table, style).ok());
}

std::map<int64_t, Feature> SourceFeatures(const std::string& path, const std::string& table,
                                          FeatureSchema* schema) {
  std::shared_ptr<GeoPackage> gpkg;
  std::shared_ptr<GeoPackageFeatureLayer> layer;
  std::vector<Feature> all;
  EXPECT_TRUE(GeoPackage::Open(path, false, &gpkg).ok());
  EXPECT_TRUE(gpkg->OpenLayer(table, &layer).ok());
  EXPECT_TRUE(layer->All(&all).ok());
  *schema = layer->Schema();
  std::map<int64_t, Feature> out;
  for (auto& f : all) out[f.id] = std::move(f);
  return out;
}

TEST(PackLayers, GeometryRectTestCoversEachType) {
  const GeoRect r = Kiawah().ToGeoRect();
  EXPECT_TRUE(GeometryIntersectsRect(Geometry::Point({32.67, -79.97}), r));  // NE corner
  EXPECT_FALSE(GeometryIntersectsRect(Geometry::Point({32.671, -79.97}), r));
  // A segment ending on the corner meets the box; one passing it does not.
  EXPECT_TRUE(GeometryIntersectsRect(Geometry::LineString({{32.67, -79.97}, {32.70, -79.90}}), r));
  EXPECT_FALSE(GeometryIntersectsRect(Geometry::LineString({{32.69, -79.98}, {32.66, -79.95}}), r));
  // A vertical line across the box with both ends outside.
  EXPECT_TRUE(GeometryIntersectsRect(Geometry::LineString({{32.0, -80.0}, {33.0, -80.0}}), r));
  EXPECT_TRUE(GeometryIntersectsRect(Geometry::Polygon({Box(-81, 32, -79, 33)}), r));
  EXPECT_TRUE(GeometryIntersectsRect(Geometry::Polygon({Box(-80.1, 32.6, -80.0, 32.62)}), r));
  EXPECT_FALSE(GeometryIntersectsRect(Geometry::Polygon({Box(-79.9, 32.6, -79.8, 32.62)}), r));
  // A triangle whose envelope meets the box's NE corner but whose area misses it.
  EXPECT_FALSE(GeometryIntersectsRect(
      Geometry::Polygon({{{32.68, -79.98}, {32.66, -79.90}, {32.70, -79.90}}}), r));
  EXPECT_FALSE(GeometryIntersectsRect(Geometry{}, r));
  EXPECT_FALSE(GeometryIntersectsRect(Geometry::Collection(GeometryType::kMultiLineString, {}), r));
}

TEST(PackLayers, ClipsTablesToTheAreaWithSchemaValuesAndStyleUnchanged) {
  ScratchDir dir;
  const std::string src = dir / "src/places.gpkg";
  test::WriteLayerFixture(src, CustomStyle());
  std::vector<LayerReport> rep;
  ASSERT_TRUE(BuildLayers({LayerSource{src, "", "", true}}, Kiawah(), dir / "pack", &rep).ok());

  // Two tables, two files, in gpkg_contents order, named by identifier, else table.
  ASSERT_EQ(rep.size(), 2u);
  EXPECT_EQ(rep[0].name, "Things to See");
  EXPECT_EQ(rep[0].file, "layers/things-to-see.gpkg");
  EXPECT_EQ(rep[0].kept, 10);
  EXPECT_EQ(rep[0].dropped, 6);
  EXPECT_TRUE(rep[0].style_carried);
  EXPECT_EQ(rep[1].name, "roads");
  EXPECT_EQ(rep[1].file, "layers/roads.gpkg");
  EXPECT_EQ(rep[1].kept, 1);
  EXPECT_EQ(rep[1].dropped, 1);
  EXPECT_FALSE(rep[1].style_carried);

  FeatureSchema source_schema;
  const auto source = SourceFeatures(src, "things", &source_schema);
  GeoPackageLayerInfo info;
  std::vector<Feature> out;
  FeatureSchema schema;
  std::string style;
  OpenOutput(dir / "pack/layers/things-to-see.gpkg", &info, &out, &schema, &style);
  EXPECT_EQ(info.table, "things");
  EXPECT_EQ(info.identifier, "Things to See");
  EXPECT_EQ(info.description, "fixture");
  EXPECT_EQ(schema, source_schema);  // types, titles, descriptions, bounds
  EXPECT_EQ(style, CustomStyle());
  std::vector<int64_t> ids;
  for (const Feature& f : out) {
    ids.push_back(f.id);
    const Feature& s = source.at(f.id);
    EXPECT_EQ(f.geometry, s.geometry) << f.id;  // whole, not cut
    EXPECT_EQ(f.values, s.values) << f.id;
  }
  EXPECT_EQ(ids, test::ThingsInsideKiawah());

  OpenOutput(dir / "pack/layers/roads.gpkg", &info, &out, &schema, &style);
  EXPECT_EQ(style, DefaultStyle());
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(std::get<std::string>(out[0].values[0]), "in");
}

TEST(PackLayers, TableFilterNameAndVisibilityPickOneLayer) {
  ScratchDir dir;
  const std::string src = dir / "src/places.gpkg";
  test::WriteLayerFixture(src, "");
  std::vector<LayerReport> rep;
  ASSERT_TRUE(BuildLayers({LayerSource{src, "things", "", false}}, Kiawah(), dir / "pack", &rep).ok());
  ASSERT_EQ(rep.size(), 1u);
  EXPECT_FALSE(rep[0].visible);
  EXPECT_FALSE(rep[0].style_carried);
  std::vector<std::string> files;
  for (const auto& e : fs::directory_iterator(dir / "pack/layers")) {
    files.push_back(e.path().filename().string());
  }
  EXPECT_EQ(files, std::vector<std::string>{"things-to-see.gpkg"});

  // Two layers given one display name get distinct files.
  ScratchDir dir2;
  ASSERT_TRUE(BuildLayers({LayerSource{src, "things", "Shops", true},
                           LayerSource{src, "roads", "Shops", true}},
                          Kiawah(), dir2 / "pack", &rep).ok());
  ASSERT_EQ(rep.size(), 2u);
  EXPECT_EQ(rep[0].file, "layers/shops.gpkg");
  EXPECT_EQ(rep[1].file, "layers/shops-2.gpkg");
  EXPECT_EQ(rep[1].name, "Shops");

  EXPECT_EQ(BuildLayers({LayerSource{src, "parks", "", true}}, Kiawah(), dir2 / "p2", &rep).code,
            kNotFound);
  Status st = BuildLayers({LayerSource{dir / "src/none.gpkg", "", "", true}}, Kiawah(), dir2 / "p3", &rep);
  EXPECT_EQ(st.code, kNotFound);
  EXPECT_NE(st.message.find("none.gpkg"), std::string::npos);
}

// A style given with the source wins over the one the file stores, and stays out of the .ppjob.
TEST(PackLayers, AGivenStyleReplacesTheStoredOne) {
  ScratchDir dir;
  const std::string src = dir / "src/places.gpkg";
  test::WriteLayerFixture(src, DefaultStyle());
  WriteFile(dir / "src/cafes.geojson", test::KiawahGeoJson());
  LayerSource things{src, "things", "", true};
  things.style_json = CustomStyle();
  LayerSource cafes{dir / "src/cafes.geojson", "", "Cafes", true};
  cafes.style_json = CustomStyle();
  std::vector<LayerReport> rep;
  ASSERT_TRUE(BuildLayers({things, cafes}, Kiawah(), dir / "pack", &rep).ok());
  ASSERT_EQ(rep.size(), 2u);
  for (const LayerReport& r : rep) {
    EXPECT_TRUE(r.style_carried) << r.file;
    GeoPackageLayerInfo info;
    std::vector<Feature> features;
    FeatureSchema schema;
    std::string style;
    OpenOutput((dir / "pack") + "/" + r.file, &info, &features, &schema, &style);
    EXPECT_EQ(style, CustomStyle()) << r.file;
  }

  PackJob job;
  job.name = "x";
  job.bounds = Kiawah();
  job.layers = {things};
  EXPECT_EQ(PackJobToJson(job).find("marker"), std::string::npos);
  EXPECT_EQ(PackJobToJson(job).find("style"), std::string::npos);
}

TEST(PackLayers, GeoJsonBecomesAGeoPackageWithInferredTypes) {
  ScratchDir dir;
  const std::string text = R"({"type":"FeatureCollection","features":[
    {"type":"Feature","properties":{"name":"Cafe","seats":12,"rating":4.5,"open":true},
     "geometry":{"type":"Point","coordinates":[-80.10,32.60]}},
    {"type":"Feature","properties":{"name":"Far","seats":3,"rating":2.0,"open":false},
     "geometry":{"type":"Point","coordinates":[-79.0,32.60]}},
    {"type":"Feature","properties":{"name":"Nowhere","seats":1,"rating":1.0,"open":false},
     "geometry":null}
  ]})";
  WriteFile(dir / "src/Cafés.geojson", text);
  std::shared_ptr<MemoryFeatureLayer> expect;
  ASSERT_TRUE(ReadGeoJson(text, "x", &expect).ok());

  std::vector<LayerReport> rep;
  ASSERT_TRUE(
      BuildLayers({LayerSource{dir / "src/Cafés.geojson", "", "", true}}, Kiawah(), dir / "pack", &rep).ok());
  ASSERT_EQ(rep.size(), 1u);
  EXPECT_EQ(rep[0].name, "Cafés");
  EXPECT_EQ(rep[0].file, "layers/caf-s.gpkg");
  EXPECT_EQ(rep[0].kept, 1);
  EXPECT_EQ(rep[0].dropped, 2);
  EXPECT_FALSE(rep[0].style_carried);

  GeoPackageLayerInfo info;
  std::vector<Feature> out;
  FeatureSchema schema;
  std::string style;
  OpenOutput(dir / "pack/layers/caf-s.gpkg", &info, &out, &schema, &style);
  EXPECT_EQ(info.identifier, "Cafés");
  EXPECT_EQ(schema.fields, expect->Schema().fields);
  EXPECT_EQ(schema.fields[1].type, FieldType::kInteger);
  EXPECT_EQ(schema.fields[2].type, FieldType::kReal);
  EXPECT_EQ(schema.fields[3].type, FieldType::kBoolean);
  EXPECT_EQ(style, DefaultStyle());
  ASSERT_EQ(out.size(), 1u);
  Feature cafe;
  ASSERT_TRUE(expect->Get(1, &cafe).ok());
  EXPECT_EQ(out[0].values, cafe.values);
  EXPECT_EQ(out[0].geometry, cafe.geometry);
}

TEST(PackLayers, CheckRefusesMissingTwoTableAndUnlistedHiddenFiles) {
  ScratchDir dir;
  const std::string src = dir / "src/places.gpkg";
  test::WriteLayerFixture(src, "");
  std::vector<LayerReport> rep;
  ASSERT_TRUE(BuildLayers({LayerSource{src, "roads", "", true}}, Kiawah(), dir / "pack", &rep).ok());
  // A copy of the two-table source posing as a layer.
  fs::copy_file(src, dir / "pack/layers/both.gpkg");

  auto problems_for = [&](const std::string& ini_text) {
    Settings ini;
    EXPECT_TRUE(ini.LoadFromString(ini_text).ok());
    std::vector<std::string> p;
    CheckPackLayers(dir / "pack", ini, &p);
    return p;
  };
  EXPECT_TRUE(problems_for("[layers]\nfiles = \"layers/roads.gpkg\"\nhidden = \"layers/roads.gpkg\"\n").empty());
  EXPECT_TRUE(problems_for("[pippin]\nmbtiles = \"a.mbtiles\"\n").empty());

  auto p = problems_for("[layers]\nfiles = \"layers/roads.gpkg, layers/gone.gpkg\"\n");
  ASSERT_EQ(p.size(), 1u);
  EXPECT_EQ(p[0], "layers.files names layers/gone.gpkg, not in the pack");

  p = problems_for("[layers]\nfiles = \"layers/both.gpkg\"\n");
  ASSERT_EQ(p.size(), 1u);
  EXPECT_EQ(p[0], "layers/both.gpkg holds 2 feature tables; a layer file holds one");

  p = problems_for("[layers]\nfiles = \"layers/roads.gpkg\"\nhidden = \"layers/cafes.gpkg\"\n");
  ASSERT_EQ(p.size(), 1u);
  EXPECT_EQ(p[0], "layers.hidden names layers/cafes.gpkg, not in layers.files");
}

TEST(PackLayers, JobRoundTripsLayersAndOldJobsReadWithout) {
  ScratchDir dir;
  PackJob job;
  job.name = "Downtown";
  job.bounds = Kiawah();
  job.layers = {LayerSource{dir / "a.gpkg", "cafes", "Cafes", true},
                LayerSource{dir / "b.geojson", "", "", false}};
  const std::string text = PackJobToJson(job);
  EXPECT_NE(text.find(R"("layers": [)"), std::string::npos);
  // Defaults are left out: no table, name or visible on the second entry.
  EXPECT_NE(text.find("{\n      \"path\": \"" + (dir / "b.geojson") + "\",\n      \"visible\": false\n    }"),
            std::string::npos)
      << text;
  EXPECT_EQ(text.find("\"visible\": true"), std::string::npos);

  PackJob back;
  ASSERT_TRUE(ParsePackJob(text, "", &back).ok());
  ASSERT_EQ(back.layers.size(), 2u);
  EXPECT_EQ(back.layers[0].path, dir / "a.gpkg");
  EXPECT_EQ(back.layers[0].table, "cafes");
  EXPECT_EQ(back.layers[0].name, "Cafes");
  EXPECT_TRUE(back.layers[0].visible);
  EXPECT_EQ(back.layers[1].path, dir / "b.geojson");
  EXPECT_TRUE(back.layers[1].table.empty());
  EXPECT_FALSE(back.layers[1].visible);

  // Relative paths resolve against the job's folder.
  PackJob rel;
  ASSERT_TRUE(ParsePackJob(R"({"name":"x","bounds":[-80.17,32.55,-79.97,32.67],
                               "layers":[{"path":"layers/cafes.gpkg"}]})",
                           "/jobs", &rel).ok());
  ASSERT_EQ(rel.layers.size(), 1u);
  EXPECT_EQ(rel.layers[0].path, "/jobs/layers/cafes.gpkg");

  PackJob old;
  ASSERT_TRUE(ParsePackJob(R"({"name":"x","bounds":[-80.17,32.55,-79.97,32.67]})", "", &old).ok());
  EXPECT_TRUE(old.layers.empty());
  EXPECT_EQ(PackJobToJson(old).find("layers"), std::string::npos);
}

}  // namespace
}  // namespace pack
}  // namespace fv
