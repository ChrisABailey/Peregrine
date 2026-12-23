// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_points.h"

#include <gtest/gtest.h>

#include <algorithm>

#include "fvkit/feature/geopackage.h"
#include "fvkit/overlay/point_overlay.h"
#include "pack_test_util.h"

namespace fv {
namespace pack {
namespace {

using test::Kiawah;
using test::ScratchDir;

const MapPoint* ByName(const PointOverlay& o, const std::string& name) {
  for (const auto& p : o.points()) {
    if (p.name == name) return &p;
  }
  return nullptr;
}

TEST(PackPoints, TakesPointFeaturesInsideTheAreaFromGeoJson) {
  ScratchDir dir;
  test::WriteFile(dir / "pts.geojson", test::KiawahGeoJson());
  test::WriteFile(dir / "icons/beach.png", test::TinyPng());
  PointsReport rep;
  ASSERT_TRUE(BuildPoints({PointSource{dir / "pts.geojson", "", {}}}, Kiawah(), dir / "icons",
                          {"beach", "park"}, "Kiawah", dir / "out.fvpoints", &rep)
                  .ok());
  EXPECT_EQ(rep.points, 2);
  EXPECT_EQ(rep.symbols, 1);
  EXPECT_EQ(rep.missing_icons, std::vector<std::string>{"park"});
  ASSERT_EQ(rep.sources.size(), 1u);
  EXPECT_EQ(rep.sources[0].written, 2);
  EXPECT_EQ(rep.sources[0].outside, 1);
  EXPECT_EQ(rep.sources[0].not_point, 1);

  PointOverlay out;
  ASSERT_TRUE(out.FileOpen(dir / "out.fvpoints").ok());
  EXPECT_EQ(out.Name(), "Kiawah");
  const MapPoint* beach = ByName(out, "Beach Access 12");
  ASSERT_NE(beach, nullptr);
  EXPECT_EQ(beach->category, "beach");
  EXPECT_EQ(beach->phone, "+1 843-555-0100");
  EXPECT_DOUBLE_EQ(beach->size_px, kPackMarkerSizePx);
  ASSERT_NE(out.FindSymbol(beach->symbol_id), nullptr);
  EXPECT_EQ(out.FindSymbol(beach->symbol_id)->name, "beach");
  const MapPoint* park = ByName(out, "Night Heron Park");
  ASSERT_NE(park, nullptr);
  EXPECT_EQ(park->url, "https://example.invalid");
  EXPECT_EQ(park->symbol_id, 0);  // no park icon in the palette
  EXPECT_EQ(ByName(out, "Charleston"), nullptr);
}

TEST(PackPoints, MapsGeoPackageFieldsByAliasAndOverride) {
  ScratchDir dir;
  std::shared_ptr<GeoPackage> gpkg;
  ASSERT_TRUE(GeoPackage::Create(dir / "shops.gpkg", &gpkg).ok());
  FeatureSchema schema;
  schema.geometry_type = GeometryType::kPoint;
  FieldDef title, tel, blurb;
  title.name = "Title";
  tel.name = "Tel";
  blurb.name = "Blurb";
  schema.fields = {title, tel, blurb};
  std::shared_ptr<GeoPackageFeatureLayer> layer;
  ASSERT_TRUE(gpkg->CreateLayer("shops", schema, GeoPackageLayerOptions{}, &layer).ok());
  Feature f;
  f.geometry = Geometry::Point(GeoPoint{32.6071, -80.1482});
  f.values = {std::string("Freshfields"), std::string("+1 843-555-0142"), std::string("coffee")};
  ASSERT_TRUE(layer->Insert(&f).ok());
  Feature g;
  g.geometry = Geometry::Point(GeoPoint{33.75, -84.39});
  g.values = {std::string("Atlanta"), std::string(""), std::string("")};
  ASSERT_TRUE(layer->Insert(&g).ok());
  ASSERT_TRUE(gpkg->Save().ok());
  gpkg.reset();
  layer.reset();

  PointSource src{dir / "shops.gpkg", "shops", {{"remarks", "Blurb"}}};
  PointsReport rep;
  ASSERT_TRUE(BuildPoints({src}, Kiawah(), "", {}, "Shops", dir / "out.fvpoints", &rep).ok());
  EXPECT_EQ(rep.points, 1);
  PointOverlay out;
  ASSERT_TRUE(out.FileOpen(dir / "out.fvpoints").ok());
  ASSERT_EQ(out.points().size(), 1u);
  EXPECT_EQ(out.points()[0].name, "Freshfields");
  EXPECT_EQ(out.points()[0].phone, "+1 843-555-0142");
  EXPECT_EQ(out.points()[0].remarks, "coffee");

  EXPECT_EQ(BuildPoints({PointSource{dir / "shops.gpkg", "absent", {}}}, Kiawah(), "", {}, "x",
                        dir / "x.fvpoints", nullptr)
                .code,
            kNotFound);
}

TEST(PackPoints, CarriesFvpointsWithTheirSymbols) {
  ScratchDir dir;
  PointOverlay src("Seed");
  PointSymbol sym;
  sym.name = "golf";
  const std::string png = test::TinyPng();
  sym.image.assign(png.begin(), png.end());
  const int64_t sid = src.AddSymbol(sym);
  MapPoint in;
  in.name = "Ocean Course";
  in.position = GeoPoint{32.612, -80.023};
  in.symbol_id = sid;
  src.AddPoint(in);
  MapPoint out_of_box;
  out_of_box.name = "Far";
  out_of_box.position = GeoPoint{40.0, -75.0};
  src.AddPoint(out_of_box);
  ASSERT_TRUE(src.FileSaveAs(dir / "seed.fvpoints", 0).ok());

  PointsReport rep;
  ASSERT_TRUE(BuildPoints({PointSource{dir / "seed.fvpoints", "", {}}}, Kiawah(), "", {}, "Kiawah",
                          dir / "out.fvpoints", &rep)
                  .ok());
  PointOverlay out;
  ASSERT_TRUE(out.FileOpen(dir / "out.fvpoints").ok());
  ASSERT_EQ(out.points().size(), 1u);
  EXPECT_EQ(out.points()[0].name, "Ocean Course");
  const PointSymbol* s = out.FindSymbol(out.points()[0].symbol_id);
  ASSERT_NE(s, nullptr);
  EXPECT_EQ(s->name, "golf");
  EXPECT_EQ(rep.sources[0].outside, 1);
}

/// Source fields that match no fixed column become extra fields, in source order.
TEST(PackPoints, UnmatchedGeoJsonFieldsBecomeExtraFields) {
  ScratchDir dir;
  test::WriteFile(dir / "cafes.geojson", R"({"type":"FeatureCollection","features":[
    {"type":"Feature","properties":{"Name":"Java Joe","operating hours":"7-3","Wifi":"yes","Phone":"555"},
     "geometry":{"type":"Point","coordinates":[-80.1097,32.5957]}},
    {"type":"Feature","properties":{"Name":"Tea Hut","operating hours":"","Wifi":"no"},
     "geometry":{"type":"Point","coordinates":[-80.0999,32.6013]}}
  ]})");
  ASSERT_TRUE(BuildPoints({PointSource{dir / "cafes.geojson", "", {}}}, Kiawah(), "", {}, "Cafes",
                          dir / "out.fvpoints", nullptr)
                  .ok());
  PointOverlay out;
  ASSERT_TRUE(out.FileOpen(dir / "out.fvpoints").ok());
  ASSERT_EQ(out.fields().size(), 2u);
  EXPECT_EQ(out.fields()[0].key, "operating_hours");
  EXPECT_EQ(out.fields()[0].label, "Operating hours");
  EXPECT_EQ(out.fields()[0].type, PointFieldType::kText);
  EXPECT_EQ(out.fields()[1].key, "wifi");
  const MapPoint* joe = ByName(out, "Java Joe");
  ASSERT_NE(joe, nullptr);
  EXPECT_EQ(joe->phone, "555");
  EXPECT_EQ(joe->extra.at("operating_hours"), "7-3");
  EXPECT_EQ(joe->extra.at("wifi"), "yes");
  EXPECT_EQ(joe->extra.count("phone"), 0u);
  const MapPoint* hut = ByName(out, "Tea Hut");
  ASSERT_NE(hut, nullptr);
  EXPECT_EQ(hut->extra.count("operating_hours"), 0u);
}

/// GeoPackage field types and roles decide the extra field's type.
TEST(PackPoints, GeoPackageFieldTypesBecomeExtraFieldTypes) {
  ScratchDir dir;
  std::shared_ptr<GeoPackage> gpkg;
  ASSERT_TRUE(GeoPackage::Create(dir / "shops.gpkg", &gpkg).ok());
  FeatureSchema schema;
  schema.geometry_type = GeometryType::kPoint;
  FieldDef name, seats, opened, booking;
  name.name = "name";
  seats.name = "seats";
  seats.type = FieldType::kInteger;
  opened.name = "opened_on";
  opened.type = FieldType::kDate;
  booking.name = "booking";
  booking.role = FieldRole::kPhone;
  booking.title = "Book a table";
  schema.fields = {name, seats, opened, booking};
  std::shared_ptr<GeoPackageFeatureLayer> layer;
  ASSERT_TRUE(gpkg->CreateLayer("shops", schema, GeoPackageLayerOptions{}, &layer).ok());
  Feature f;
  f.geometry = Geometry::Point(GeoPoint{32.6071, -80.1482});
  f.values = {std::string("Freshfields"), int64_t{40}, std::string("2019-05-01"),
              std::string("555 0142")};
  ASSERT_TRUE(layer->Insert(&f).ok());
  ASSERT_TRUE(gpkg->Save().ok());
  gpkg.reset();
  layer.reset();

  ASSERT_TRUE(BuildPoints({PointSource{dir / "shops.gpkg", "shops", {}}}, Kiawah(), "", {},
                          "Shops", dir / "out.fvpoints", nullptr)
                  .ok());
  PointOverlay out;
  ASSERT_TRUE(out.FileOpen(dir / "out.fvpoints").ok());
  ASSERT_EQ(out.fields().size(), 3u);
  EXPECT_EQ(out.fields()[0].type, PointFieldType::kNumber);
  EXPECT_EQ(out.fields()[1].key, "opened_on");
  EXPECT_EQ(out.fields()[1].label, "Opened on");
  EXPECT_EQ(out.fields()[1].type, PointFieldType::kDate);
  EXPECT_EQ(out.fields()[2].label, "Book a table");
  EXPECT_EQ(out.fields()[2].type, PointFieldType::kPhone);
  ASSERT_EQ(out.points().size(), 1u);
  EXPECT_EQ(out.points()[0].extra.at("seats"), "40");
  EXPECT_EQ(out.points()[0].extra.at("booking"), "555 0142");
}

/// A `.fvpoints` source brings its field declarations and values.
TEST(PackPoints, FvpointsSourcesCarryTheirExtraFields) {
  ScratchDir dir;
  PointOverlay src("Seed");
  src.SetFields({{"hours", "Operating hours", PointFieldType::kText}});
  MapPoint p;
  p.name = "Ocean Course";
  p.position = GeoPoint{32.612, -80.023};
  p.extra = {{"hours", "dawn"}};
  src.AddPoint(p);
  ASSERT_TRUE(src.FileSaveAs(dir / "seed.fvpoints", 0).ok());
  ASSERT_TRUE(BuildPoints({PointSource{dir / "seed.fvpoints", "", {}}}, Kiawah(), "", {}, "K",
                          dir / "out.fvpoints", nullptr)
                  .ok());
  PointOverlay out;
  ASSERT_TRUE(out.FileOpen(dir / "out.fvpoints").ok());
  ASSERT_EQ(out.fields().size(), 1u);
  EXPECT_EQ(out.fields()[0].label, "Operating hours");
  ASSERT_EQ(out.points().size(), 1u);
  EXPECT_EQ(out.points()[0].extra.at("hours"), "dawn");
}

TEST(PackPoints, RefusesUnknownSourceTypes) {
  ScratchDir dir;
  test::WriteFile(dir / "points.csv", "a,b\n");
  EXPECT_EQ(BuildPoints({PointSource{dir / "points.csv", "", {}}}, Kiawah(), "", {}, "x",
                        dir / "x.fvpoints", nullptr)
                .code,
            kUnsupported);
  EXPECT_EQ(BuildPoints({PointSource{dir / "none.gpkg", "", {}}}, Kiawah(), "", {}, "x",
                        dir / "x.fvpoints", nullptr)
                .code,
            kNotFound);
}

}  // namespace
}  // namespace pack
}  // namespace fv
