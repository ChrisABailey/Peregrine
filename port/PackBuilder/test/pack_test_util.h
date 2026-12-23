// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/** Shared fixtures for the PackBuilder tests: scratch directories and small source files. */
#ifndef FV_PACK_TEST_UTIL_H_
#define FV_PACK_TEST_UTIL_H_

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include "fv_pack_job.h"
#include "fv_pack_mbtiles_cut.h"
#include "fvkit/detail/sqlite.h"
#include "fvkit/feature/geopackage.h"

namespace fv {
namespace pack {
namespace test {

/** A fresh directory under the system temp dir, removed on destruction. */
class ScratchDir {
 public:
  ScratchDir() {
    std::random_device rd;
    path_ = std::filesystem::temp_directory_path() / ("fvpack-" + std::to_string(rd()));
    std::filesystem::create_directories(path_);
  }
  ~ScratchDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }
  std::string operator/(const std::string& rel) const { return (path_ / rel).string(); }
  std::string str() const { return path_.string(); }

 private:
  std::filesystem::path path_;
};

inline void WriteFile(const std::string& path, const std::string& text) {
  std::filesystem::create_directories(std::filesystem::path(path).parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

inline std::string ReadFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/** Kiawah Island, the box the shipping pack uses. */
inline PackBounds Kiawah() { return PackBounds{-80.17, 32.55, -79.97, 32.67}; }

/**
 * An MBTiles file holding, at each zoom in [zmin, zmax], every tile within two
 * of `around`'s covering range, each tile's data its own "z/x/y" text.
 */
inline void MakeMbtiles(const std::string& path, const PackBounds& around, int zmin, int zmax) {
  std::filesystem::create_directories(std::filesystem::path(path).parent_path());
  detail::SqliteDb db;
  ASSERT_TRUE(db.Open(path).ok());
  ASSERT_TRUE(db.Exec("CREATE TABLE metadata (name text, value text, UNIQUE (name));"
                      "CREATE TABLE tiles (zoom_level integer, tile_column integer, tile_row integer,"
                      " tile_data blob);"
                      "INSERT INTO metadata VALUES ('name','source'),('format','pbf'),"
                      "('json','{\"vector_layers\":[]}'),('bounds','-180,-85,180,85');")
                  .ok());
  detail::SqliteStmt ins;
  ASSERT_TRUE(ins.Prepare(db, "INSERT INTO tiles VALUES (?,?,?,?)").ok());
  for (int z = zmin; z <= zmax; ++z) {
    const TileRange t = TilesCovering(around, z);
    const int n = 1 << z;
    for (int x = std::max(0, t.x0 - 2); x <= std::min(n - 1, t.x1 + 2); ++x) {
      for (int y = std::max(0, t.y0 - 2); y <= std::min(n - 1, t.y1 + 2); ++y) {
        const std::string data = std::to_string(z) + "/" + std::to_string(x) + "/" + std::to_string(y);
        ins.Reset();
        ins.BindInt64(1, z);
        ins.BindInt64(2, x);
        ins.BindInt64(3, y);
        ins.BindBlob(4, data.data(), data.size());
        ins.Step();
      }
    }
  }
}

/** A 1x1 opaque PNG. */
inline std::string TinyPng() {
  static const unsigned char kPng[] = {
      0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44,
      0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f,
      0x15, 0xc4, 0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8,
      0xcf, 0xc0, 0xf0, 0x1f, 0x00, 0x05, 0x00, 0x01, 0xff, 0x89, 0x99, 0x3d, 0x1d, 0x00, 0x00,
      0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};
  return std::string(reinterpret_cast<const char*>(kPng), sizeof kPng);
}

/** A GeoJSON FeatureCollection: two points inside Kiawah, one outside, one line. */
inline std::string KiawahGeoJson() {
  return R"({"type":"FeatureCollection","features":[
    {"type":"Feature","properties":{"Name":"Beach Access 12","Category":"beach","Phone":"+1 843-555-0100"},
     "geometry":{"type":"Point","coordinates":[-80.1097,32.5957]}},
    {"type":"Feature","properties":{"Name":"Night Heron Park","Category":"park","Website":"https://example.invalid"},
     "geometry":{"type":"Point","coordinates":[-80.0999,32.6013]}},
    {"type":"Feature","properties":{"Name":"Charleston","Category":"city"},
     "geometry":{"type":"Point","coordinates":[-79.93,32.78]}},
    {"type":"Feature","properties":{"Name":"Beach Walker"},
     "geometry":{"type":"LineString","coordinates":[[-80.13,32.58],[-80.12,32.59]]}}
  ]})";
}

/** A rectangle ring from west, south, east, north. */
inline std::vector<GeoPoint> Box(double w, double s, double e, double n) {
  return {{s, w}, {s, e}, {n, e}, {n, w}};
}

/** Ids of the "things" features WriteLayerFixture places so that they meet the Kiawah box. */
inline std::vector<int64_t> ThingsInsideKiawah() { return {1, 3, 4, 5, 6, 8, 9, 10, 13, 15}; }

/**
 * A GeoPackage over Kiawah() with two feature tables. "things" (any geometry,
 * 16 features) holds points, lines and areas inside, outside, on and across
 * the box's edge, around it, and one without geometry; ids are listed in the
 * body. "roads" holds one line inside and one outside. A non-empty
 * `things_style` is stored as the "things" style.
 */
inline void WriteLayerFixture(const std::string& path, const std::string& things_style) {
  std::filesystem::create_directories(std::filesystem::path(path).parent_path());
  std::shared_ptr<GeoPackage> gpkg;
  ASSERT_TRUE(GeoPackage::Create(path, &gpkg).ok());

  FeatureSchema schema;
  FieldDef name;
  name.name = "name";
  name.title = "Place name";
  name.description = "What the place is called";
  FieldDef rank;
  rank.name = "rank";
  rank.type = FieldType::kInteger;
  rank.min = 0;
  rank.max = 100;
  FieldDef score;
  score.name = "score";
  score.type = FieldType::kReal;
  schema.fields = {name, rank, score};

  GeoPackageLayerOptions options;
  options.identifier = "Things to See";
  options.description = "fixture";
  std::shared_ptr<GeoPackageFeatureLayer> things;
  ASSERT_TRUE(gpkg->CreateLayer("things", schema, options, &things).ok());
  using G = Geometry;
  auto line = [](std::vector<GeoPoint> p) { return G::LineString(p); };
  const std::vector<Geometry> geometries = {
      G::Point({32.60, -80.10}),                                   // 1 inside
      G::Point({32.60, -79.90}),                                   // 2 outside
      G::Point({32.60, -80.17}),                                   // 3 on the west edge
      line({{32.58, -80.15}, {32.62, -80.10}}),                    // 4 inside
      line({{32.60, -80.00}, {32.60, -79.90}}),                    // 5 inside to outside
      line({{32.60, -80.20}, {32.60, -79.90}}),                    // 6 across, both ends outside
      line({{32.69, -79.98}, {32.66, -79.95}}),                    // 7 past the NE corner
      G::Polygon({Box(-80.12, 32.58, -80.08, 32.62)}),             // 8 inside
      G::Polygon({Box(-80.00, 32.60, -79.90, 32.62)}),             // 9 across the east edge
      G::Polygon({Box(-81.0, 32.0, -79.0, 33.0)}),                 // 10 around the box
      G::Polygon({Box(-79.90, 32.60, -79.80, 32.62)}),             // 11 outside
      // 12: an L whose envelope holds the box but whose area stays south and west of it.
      G::Polygon({{{32.40, -80.30}, {32.40, -79.80}, {32.45, -79.80}, {32.45, -80.25},
                   {32.80, -80.25}, {32.80, -80.30}}}),
      // 13: the box sits in the hole, which the test ignores.
      G::Polygon({Box(-81.0, 32.0, -79.0, 33.0), Box(-80.5, 32.3, -79.5, 32.9)}),
      G{},                                                         // 14 no geometry
      G::Collection(GeometryType::kMultiPoint,
                    {G::Point({32.60, -79.50}), G::Point({32.61, -80.05})}),  // 15 one part in
      G::Collection(GeometryType::kMultiPolygon,
                    {G::Polygon({Box(-79.9, 32.6, -79.8, 32.7)}),
                     G::Polygon({Box(-80.4, 32.6, -80.3, 32.7)})}),  // 16 both parts out
  };
  for (size_t i = 0; i < geometries.size(); ++i) {
    Feature f;
    f.id = static_cast<int64_t>(i + 1);
    f.geometry = geometries[i];
    f.values = {std::string("thing ") + std::to_string(i + 1), int64_t(i * 3), double(i) / 4.0};
    ASSERT_TRUE(things->InsertWithId(f).ok());
  }
  if (!things_style.empty()) ASSERT_TRUE(gpkg->WriteLayerStyle("things", things_style).ok());

  FeatureSchema road_schema;
  road_schema.geometry_type = GeometryType::kLineString;
  FieldDef ref;
  ref.name = "ref";
  road_schema.fields = {ref};
  std::shared_ptr<GeoPackageFeatureLayer> roads;
  ASSERT_TRUE(gpkg->CreateLayer("roads", road_schema, GeoPackageLayerOptions{}, &roads).ok());
  Feature in{0, line({{32.60, -80.10}, {32.61, -80.09}}), {std::string("in")}};
  Feature out{0, line({{32.80, -80.10}, {32.81, -80.09}}), {std::string("out")}};
  ASSERT_TRUE(roads->Insert(&in).ok());
  ASSERT_TRUE(roads->Insert(&out).ok());
  ASSERT_TRUE(gpkg->Save().ok());
}

}  // namespace test
}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_TEST_UTIL_H_
