// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

/// The per-format frame metadata readers (`describe_frame`), over fixtures
/// written here and over TestData where it is present.

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <unistd.h>
#include <vector>

#include "dem_fixture.h"
#include "fvkit/detail/sqlite.h"
#include "fvkit/formats/frame_metadata.h"
#include "fvkit/formats/registry.h"
#include "fvkit/store/tile_pack.h"

namespace fs = std::filesystem;
using fv::FrameMetadataRow;

namespace {

std::string TestDataDir() {
  const char* d = std::getenv("FVW_TESTDATA_DIR");
  return d ? d : "";
}

/// key -> value; a repeated key keeps its first value.
std::map<std::string, std::string> AsMap(const std::vector<FrameMetadataRow>& rows) {
  std::map<std::string, std::string> m;
  for (const FrameMetadataRow& r : rows) m.emplace(r.key, r.value);
  return m;
}

/// A fresh scratch directory, removed with the fixture.
class FrameMetadataTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() / ("fv_frame_metadata_" + std::to_string(::getpid()));
    fs::remove_all(dir_);
    fs::create_directories(dir_);
  }
  void TearDown() override { fs::remove_all(dir_); }
  fs::path dir_;
};

/// `text` left-justified in a field of `len` blanks.
std::string Pad(const std::string& text, size_t len) {
  std::string f(len, ' ');
  f.replace(0, std::min(len, text.size()), text.substr(0, len));
  return f;
}

/// UHL, DSI and ACC records with the fields DescribeDtedFrame reads, then a
/// few bytes standing in for the elevation data.
std::string SyntheticDtedHeader() {
  std::string uhl(80, ' ');
  uhl.replace(0, 4, "UHL1");
  uhl.replace(4, 8, "0820000W");
  uhl.replace(12, 8, "0300000N");
  uhl.replace(20, 8, "00300030");
  uhl.replace(28, 4, "0018");
  uhl.replace(32, 3, "U  ");
  uhl.replace(47, 8, "12011201");
  std::string dsi(648, ' ');
  dsi.replace(0, 4, "DSIU");
  dsi.replace(6, 27, Pad("DISTRIBUTION LIMITED", 27));
  dsi.replace(59, 5, "DTED1");
  dsi.replace(64, 15, Pad("H25 076", 15));
  dsi.replace(87, 2, "03");
  dsi.replace(89, 1, "A");
  dsi.replace(90, 8, "89090000");
  dsi.replace(102, 8, "US090078");
  dsi.replace(126, 9, "PRF89020B");
  dsi.replace(135, 2, "00");
  dsi.replace(137, 4, "0005");
  dsi.replace(141, 8, "MSLWGS84");
  dsi.replace(149, 10, Pad("AS11", 10));
  dsi.replace(159, 4, "8909");
  std::string acc(2700, ' ');
  acc.replace(0, 3, "ACC");
  acc.replace(3, 16, "0050001800300012");
  return uhl + dsi + acc + std::string(16, '\0');
}

}  // namespace

TEST(FrameMetadataRegistry, TheReadersAreRegisteredForTheirFormats) {
  fv::RegisterBuiltinFormats();
  for (const char* key : {"cadrg", "geotiff", "dted", "dted-shaded", "gpkg"}) {
    const fv::FormatFactories* f = fv::FindFormat(key);
    ASSERT_NE(f, nullptr) << key;
    EXPECT_TRUE(static_cast<bool>(f->describe_frame)) << key;
  }
  for (const char* key : {"vpf", "tiros", "lidar"}) {
    const fv::FormatFactories* f = fv::FindFormat(key);
    ASSERT_NE(f, nullptr) << key;
    EXPECT_FALSE(static_cast<bool>(f->describe_frame)) << key;
  }
}

TEST_F(FrameMetadataTest, DtedHeaderRecordsReadAtTheirFixedOffsets) {
  const std::string path = (dir_ / "n30.dt1").string();
  std::ofstream(path, std::ios::binary) << SyntheticDtedHeader();
  std::vector<FrameMetadataRow> rows;
  const fv::Status s = fv::DescribeDtedFrame(path, &rows);
  ASSERT_TRUE(s.ok()) << s.message;
  const auto m = AsMap(rows);
  EXPECT_EQ(m.at("Origin longitude"), "82\xC2\xB0" "00'00\" W");
  EXPECT_EQ(m.at("Origin latitude"), "30\xC2\xB0" "00'00\" N");
  EXPECT_EQ(m.at("Latitude interval"), "3.0\"");
  EXPECT_EQ(m.at("Vertical accuracy (UHL)"), "18 m");
  EXPECT_EQ(m.at("Security (UHL)"), "Unclassified (U)");
  EXPECT_EQ(m.at("Longitude lines"), "1201");
  EXPECT_EQ(m.at("Handling"), "DISTRIBUTION LIMITED");
  EXPECT_EQ(m.at("Series"), "DTED1");
  EXPECT_EQ(m.at("Unique reference (DSI)"), "H25 076");
  EXPECT_EQ(m.at("Edition"), "03");
  EXPECT_EQ(m.at("Maintenance date"), "1989-09");
  EXPECT_EQ(m.count("Match/merge date"), 0u);  // 0000: never merged
  EXPECT_EQ(m.at("Producer"), "US090078");
  EXPECT_EQ(m.at("Product specification"), "PRF89020B change 00");
  EXPECT_EQ(m.at("Specification date"), "2000-05");
  EXPECT_EQ(m.at("Vertical datum"), "MSL");
  EXPECT_EQ(m.at("Horizontal datum"), "WGS84");
  EXPECT_EQ(m.at("Compilation date"), "1989-09");
  EXPECT_EQ(m.at("Absolute horizontal accuracy"), "50 m");
  EXPECT_EQ(m.at("Absolute vertical accuracy"), "18 m");
  EXPECT_EQ(m.at("Relative vertical accuracy"), "12 m");
}

TEST_F(FrameMetadataTest, DtedWithoutAUhlIsUnsupportedAndAMissingFileAnIoError) {
  const std::string path = (dir_ / "junk.dt1").string();
  std::ofstream(path, std::ios::binary) << std::string(200, 'x');
  std::vector<FrameMetadataRow> rows;
  EXPECT_EQ(fv::DescribeDtedFrame(path, &rows).code, fv::kUnsupported);
  EXPECT_EQ(fv::DescribeDtedFrame((dir_ / "absent.dt1").string(), &rows).code, fv::kIoError);
}

TEST_F(FrameMetadataTest, GeoTiffTagsAndGeoKeys) {
  fv::test_dem::DemSpec spec;
  spec.pcs_citation = "NAD83 / UTM zone 17N";
  spec.nodata = "-9999";
  const std::string path = (dir_ / "dem.tif").string();
  fv::test_dem::WriteDem(path, spec);
  std::vector<FrameMetadataRow> rows;
  const fv::Status s = fv::DescribeGeoTiffFrame(path, &rows);
  ASSERT_TRUE(s.ok()) << s.message;
  const auto m = AsMap(rows);
  EXPECT_EQ(m.at("Width"), "40 px");
  EXPECT_EQ(m.at("Height"), "30 px");
  EXPECT_EQ(m.at("Bits per sample"), "32");
  EXPECT_EQ(m.at("Samples per pixel"), "1");
  EXPECT_EQ(m.at("Sample format"), "Floating point");
  EXPECT_EQ(m.at("Compression"), "LZW (5)");
  EXPECT_EQ(m.at("Photometric"), "Min is black (1)");
  EXPECT_EQ(m.at("Planar configuration"), "Contiguous");
  EXPECT_EQ(m.at("Layout"), "Tiled, 16 x 16");
  EXPECT_EQ(m.at("Model type"), "Geographic (2)");
  EXPECT_EQ(m.at("Raster type"), "Pixel is area (1)");
  EXPECT_EQ(m.at("Geographic CS"), "4269");
  EXPECT_EQ(m.at("Projected citation"), "NAD83 / UTM zone 17N");
  EXPECT_EQ(m.at("Pixel scale"), "0.001 x 0.001");
  EXPECT_EQ(m.at("Tiepoint"), "(0, 0) -> (-80, 33)");
  EXPECT_EQ(m.at("No-data value"), "-9999");
  EXPECT_EQ(m.count("Software"), 0u);
}

TEST_F(FrameMetadataTest, TilePackContentsSrsAndZoomRange) {
  const std::string path = (dir_ / "pack.gpkg").string();
  {
    fv::TilePackWriter w;
    ASSERT_TRUE(w.Create(path, "kiawah", fv::GeoRect{{32.5, -80.2}, {32.7, -79.9}}).ok());
    ASSERT_TRUE(w.Close().ok());
    fv::detail::SqliteDb db;
    ASSERT_TRUE(db.Open(path).ok());
    ASSERT_TRUE(db.Exec("INSERT INTO gpkg_tile_matrix VALUES('kiawah',0,1,1,256,256,0.00117,0.00117);"
                        "INSERT INTO gpkg_tile_matrix VALUES('kiawah',1,2,2,256,256,0.000586,0.000586);"
                        "UPDATE gpkg_contents SET description='Kiawah test pack';")
                    .ok());
  }
  std::vector<FrameMetadataRow> rows;
  const fv::Status s = fv::DescribeTilePackFrame(path + "#z=1", &rows);
  ASSERT_TRUE(s.ok()) << s.message;
  const auto m = AsMap(rows);
  EXPECT_EQ(m.at("Table"), "kiawah");
  EXPECT_EQ(m.at("Identifier"), "kiawah");
  EXPECT_EQ(m.at("Description"), "Kiawah test pack");
  EXPECT_FALSE(m.at("Last change").empty());
  EXPECT_EQ(m.at("Declared bounds (W, S, E, N)"), "-80.200000, 32.500000, -79.900000, 32.700000");
  EXPECT_EQ(m.at("Spatial reference"), "WGS 84");
  EXPECT_EQ(m.at("SRS organization"), "EPSG 4326");
  EXPECT_EQ(m.at("SRS id"), "4326");
  EXPECT_EQ(m.at("Zoom levels"), "0-1 (2 levels)");
  EXPECT_EQ(m.at("Level"), "1");
  EXPECT_EQ(m.at("Level tiles"), "2 x 2 of 256 x 256 px");

  EXPECT_FALSE(fv::DescribeTilePackFrame((dir_ / "absent.gpkg").string(), &rows).ok());
}

TEST(FrameMetadataTestData, CadrgFrameHeaders) {
  const std::string path = TestDataDir() + "/rpf/cgnc/1/00024023.gn1";
  if (TestDataDir().empty() || !fs::exists(path)) GTEST_SKIP() << "no TestData rpf";
  std::vector<FrameMetadataRow> rows;
  const fv::Status s = fv::DescribeCadrgFrame(path, &rows);
  ASSERT_TRUE(s.ok()) << s.message;
  const auto m = AsMap(rows);
  EXPECT_EQ(m.at("NITF version"), "NITF02.00");
  EXPECT_EQ(m.at("Producer"), "DMA");
  EXPECT_EQ(m.at("File date"), "22142342ZJUN98");
  EXPECT_EQ(m.at("Security"), "Unclassified (U)");
  EXPECT_EQ(m.at("Data series"), "GNC (gn)");
  EXPECT_EQ(m.at("Scale"), "1:5,000,000");
  EXPECT_EQ(m.at("Zone"), "1");
  EXPECT_EQ(m.at("Edition"), "02");
  EXPECT_EQ(m.at("Specification"), "MIL-C-89038");
  EXPECT_EQ(m.count("Image date"), 0u);  // binary zero in this frame
  EXPECT_TRUE(m.count("Resolution (N-S x E-W)"));
}

TEST(FrameMetadataTestData, DtedCellHeaders) {
  const std::string path = TestDataDir() + "/dted/w082/n30.dt1";
  if (TestDataDir().empty() || !fs::exists(path)) GTEST_SKIP() << "no TestData dted";
  std::vector<FrameMetadataRow> rows;
  ASSERT_TRUE(fv::DescribeDtedFrame(path, &rows).ok());
  const auto m = AsMap(rows);
  EXPECT_EQ(m.at("Origin longitude"), "82\xC2\xB0" "00'00\" W");
  EXPECT_EQ(m.at("Series"), "DTED1");
  EXPECT_EQ(m.at("Producer"), "US090078");
  EXPECT_EQ(m.at("Horizontal datum"), "WGS84");
  EXPECT_EQ(m.at("Compilation date"), "1989-09");
}

TEST(FrameMetadataTestData, GeoTiffImagery) {
  const std::string path = TestDataDir() + "/geotiff/22370e2860n.tif";
  if (TestDataDir().empty() || !fs::exists(path)) GTEST_SKIP() << "no TestData geotiff";
  std::vector<FrameMetadataRow> rows;
  const fv::Status s = fv::DescribeGeoTiffFrame(path, &rows);
  ASSERT_TRUE(s.ok()) << s.message;
  const auto m = AsMap(rows);
  EXPECT_EQ(m.at("Width"), "5000 px");
  EXPECT_EQ(m.at("Photometric"), "RGB (2)");
  EXPECT_EQ(m.at("Layout"), "Striped, 1 row per strip");
  EXPECT_EQ(m.at("Model type"), "Projected (1)");
  EXPECT_EQ(m.at("Projected CS"), "32133");
  EXPECT_EQ(m.at("Linear units"), "foot (9002)");
  EXPECT_EQ(m.at("Tiepoint"), "(0, 0) -> (2237000, 291000)");
}
